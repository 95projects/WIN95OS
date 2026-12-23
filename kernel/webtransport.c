/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
#include <stdint.h>
#include <string.h>
#include "webtransport.h"
#include "quic.h"
#include "dns.h"
#include "ip.h"
#include "netdev.h"
#include "timer.h"
#include "heap.h"
#include "serial.h"

#define WT_SITZUNGEN 2
#define WT_QS 16                      /* >= Stromplaetze von quic.c */

enum { K_FREI = 0, K_EIGEN_BIDI = 1, K_EIGEN_UNI = 2, K_WARTET_BIDI = 3, K_WARTET_UNI = 4, K_BEREIT_BIDI = 5, K_BEREIT_UNI = 6, K_GELIEFERT_BIDI = 7, K_GELIEFERT_UNI = 8, K_VERWERFEN = 9 };

struct wt {
    int belegt, q, zustand;           /* zustand: 0 wartet auf Antwort, 1 offen, 2 zu */
    int cs; uint64_t sid;             /* Anfragestrom (Sitzung) */
    uint8_t kind[WT_QS]; uint8_t pre[WT_QS][16]; uint8_t pn[WT_QS];
    /* Anfragestrom lesen: HTTP/3-Rahmen */
    uint8_t fh[16]; int fhn, fph; uint64_t ftyp, flen, fgel;
    uint8_t hb[256]; uint32_t hbn; int status;
    uint8_t cap[600]; uint32_t capn; uint64_t skip;
    uint32_t code; char grund[130]; int grund_n; int geschlossen_gemeldet;
};
static struct wt W[WT_SITZUNGEN];

static int vi_len(uint8_t b) { return 1 << (b >> 6); }
static uint8_t* vi_w(uint8_t* p, uint64_t v) {
    if (v < 64) *p++ = (uint8_t)v;
    else if (v < 16384) { *p++ = (uint8_t)(0x40 | (v >> 8)); *p++ = (uint8_t)v; }
    else if (v < 1073741824ull) { *p++ = (uint8_t)(0x80 | (v >> 24)); *p++ = (uint8_t)(v >> 16); *p++ = (uint8_t)(v >> 8); *p++ = (uint8_t)v; }
    else { *p++ = (uint8_t)(0xc0 | (v >> 56)); for (int i = 6; i >= 0; i--) *p++ = (uint8_t)(v >> (8 * i)); }
    return p;
}
static int vi_r(const uint8_t* p, uint32_t n, uint64_t* v) {
    if (n < 1) return -1; int l = vi_len(p[0]); if ((uint32_t)l > n) return -1;
    uint64_t x = p[0] & 0x3f; for (int i = 1; i < l; i++) x = (x << 8) | p[i]; *v = x; return l;
}

/* QPACK-Literal ohne Tabelle (wie h3.c) */
static uint8_t* qp_zahl(uint8_t* o, int bits, uint8_t erste, uint32_t v) {
    uint32_t mask = (1u << bits) - 1;
    if (v < mask) { *o++ = (uint8_t)(erste | v); return o; }
    *o++ = (uint8_t)(erste | mask); v -= mask;
    while (v >= 128) { *o++ = (uint8_t)(0x80 | (v & 127)); v >>= 7; }
    *o++ = (uint8_t)v; return o;
}
static uint8_t* qp_feld(uint8_t* o, const char* n, const char* v) {
    uint32_t nl = (uint32_t)strlen(n), vl = (uint32_t)strlen(v);
    o = qp_zahl(o, 3, 0x20, nl); memcpy(o, n, nl); o += nl;
    o = qp_zahl(o, 7, 0x00, vl); memcpy(o, v, vl); return o + vl;
}

static int uni_senden(int q, const uint8_t* d, uint32_t n) {
    int s = quic_strom_oeffnen(q, 1); if (s < 0) return -1;
    return quic_senden(q, s, d, n, 0) == (int)n ? s : -1;
}

/* Status aus einem QPACK-Kopfblock ziehen (Indizes der statischen Tabelle fuer :status) */
static int status_aus_block(const uint8_t* p, uint32_t n) {
    if (n < 3) return 0; p += 2; n -= 2;
    static const int idx_status[] = { 103, 200, 304, 404, 503 };   /* Index 24..28 */
    static const int idx2[] = { 100, 204, 206, 302, 400, 403, 421, 425, 500 };   /* 63..71 */
    if (p[0] & 0x80) { if (!(p[0] & 0x40)) return 0; int i = p[0] & 0x3f; if (i >= 24 && i <= 28) return idx_status[i - 24]; if (i >= 63 && i <= 71) return idx2[i - 63]; return 0; }
    if ((p[0] & 0xc0) == 0x40) {   /* Literal mit Namensbezug: Wert als Text (nicht Huffman) */
        int i = p[0] & 0x0f; uint32_t k = 1;
        if (i == 15) { if (n < 2) return 0; i = 15 + p[1]; k = 2; }
        if (i < 24 || (i > 28 && (i < 63 || i > 71))) return 0;
        if (k >= n) return 0; uint8_t l = p[k]; if (l & 0x80) return 200;   /* Huffman: nicht ausgewertet, als Erfolg werten */
        int v = 0; for (uint32_t j = 0; j < (uint32_t)(l & 0x7f) && k + 1 + j < n; j++) v = v * 10 + (p[k + 1 + j] - '0');
        return v;
    }
    return 0;
}

static void capsules_lesen(struct wt* w) {
    for (;;) {
        if (w->skip) return;
        uint64_t t, l; int a = vi_r(w->cap, w->capn, &t); if (a < 0) return;
        int b = vi_r(w->cap + a, w->capn - (uint32_t)a, &l); if (b < 0) return;
        uint32_t kopf = (uint32_t)(a + b);
        if (l > sizeof w->cap - kopf) {   /* zu gross: ueberspringen */
            uint64_t da = w->capn - kopf; w->skip = l - da; w->capn = 0; return;
        }
        if (w->capn < kopf + l) return;
        if (t == 0x2843 && l >= 4) {   /* CLOSE_WEBTRANSPORT_SESSION */
            const uint8_t* v = w->cap + kopf; w->code = ((uint32_t)v[0] << 24) | ((uint32_t)v[1] << 16) | ((uint32_t)v[2] << 8) | v[3];
            uint32_t rl = (uint32_t)l - 4; if (rl > sizeof w->grund - 1) rl = sizeof w->grund - 1; memcpy(w->grund, v + 4, rl); w->grund_n = (int)rl;
            w->zustand = 2;
        }
        uint32_t rest = w->capn - kopf - (uint32_t)l; memmove(w->cap, w->cap + kopf + l, rest); w->capn = rest;
    }
}
static void kopf_byte(struct wt* w, uint8_t b) {
    if (w->fph == 0) {   /* Rahmenkopf sammeln */
        w->fh[w->fhn++] = b;
        int tl = vi_len(w->fh[0]); if (w->fhn < tl + 1) return;
        int ll = vi_len(w->fh[tl]); if (w->fhn < tl + ll) return;
        vi_r(w->fh, (uint32_t)tl, &w->ftyp); vi_r(w->fh + tl, (uint32_t)ll, &w->flen); w->fhn = 0; w->fgel = 0; w->hbn = 0;
        if (w->flen) w->fph = 1;
        return;
    }
    if (w->ftyp == 1) { if (w->hbn < sizeof w->hb) w->hb[w->hbn++] = b; }
    else if (w->ftyp == 0) {
        if (w->skip) w->skip--;
        else if (w->capn < sizeof w->cap) w->cap[w->capn++] = b;
    }
    if (++w->fgel >= w->flen) {
        w->fph = 0;
        if (w->ftyp == 1 && !w->status) { w->status = status_aus_block(w->hb, w->hbn); if (!w->status) w->status = 200; if (w->status >= 200 && w->status < 300) { if (w->zustand == 0) w->zustand = 1; } else w->zustand = 2; }
        if (w->ftyp == 0) capsules_lesen(w);
    }
}

/* Sperre gehalten */
static void pumpen(struct wt* w) {
    quic_pumpen(w->q);
    if (quic_tot(w->q)) { if (w->zustand != 2) { w->zustand = 2; } return; }
    /* Antwort-/Capsule-Strom */
    for (int g = 0; g < 32; g++) {
        uint8_t b[256]; int fin = 0; int r = quic_lesen(w->q, w->cs, b, sizeof b, &fin);
        for (int i = 0; i < r; i++) kopf_byte(w, b[i]);
        if (fin) { if (w->zustand != 2) w->zustand = 2; break; }
        if (r <= 0) break;
    }
    if (w->zustand == 0) return;
    int nmax = quic_strom_max(); if (nmax > WT_QS) nmax = WT_QS;
    for (int s = 0; s < nmax; s++) {
        int art = quic_strom_art(w->q, s);
        if (s == w->cs) continue;
        if (art < 0) { if (w->kind[s] != K_EIGEN_BIDI && w->kind[s] != K_EIGEN_UNI) { w->kind[s] = K_FREI; } w->pn[s] = 0; continue; }
        if (w->kind[s] == K_FREI && (art == 2 || art == 3)) { w->kind[s] = art == 3 ? K_WARTET_BIDI : K_WARTET_UNI; w->pn[s] = 0; }
        if (w->kind[s] == K_WARTET_BIDI || w->kind[s] == K_WARTET_UNI) {
            for (int g = 0; g < 16; g++) {
                uint8_t b; int fin = 0; int r = quic_lesen(w->q, s, &b, 1, &fin);
                if (r <= 0) break;
                w->pre[s][w->pn[s]++] = b;
                int tl = vi_len(w->pre[s][0]);
                if (w->pn[s] < tl + 1) continue;
                int sl = vi_len(w->pre[s][tl]);
                if (w->pn[s] < tl + sl) continue;
                uint64_t typ, sid; vi_r(w->pre[s], (uint32_t)tl, &typ); vi_r(w->pre[s] + tl, (uint32_t)sl, &sid);
                if (w->kind[s] == K_WARTET_BIDI) w->kind[s] = (typ == 0x41 && sid == w->sid) ? K_BEREIT_BIDI : K_VERWERFEN;
                else if (typ == 0x54) w->kind[s] = sid == w->sid ? K_BEREIT_UNI : K_VERWERFEN;
                else w->kind[s] = K_VERWERFEN;   /* Kontrollstrom, QPACK-Strome (und Unbekanntes): lesen und verwerfen */
                break;
            }
            /* Kontroll-/QPACK-Strome des Servers tragen nur ein Byte Typ (0, 2, 3): sofort als verworfen werten */
            if (w->kind[s] == K_WARTET_UNI && w->pn[s] == 1 && (w->pre[s][0] == 0x00 || w->pre[s][0] == 0x02 || w->pre[s][0] == 0x03)) w->kind[s] = K_VERWERFEN;
        }
        if (w->kind[s] == K_VERWERFEN) { uint8_t b[256]; int fin; for (int g = 0; g < 8; g++) { if (quic_lesen(w->q, s, b, sizeof b, &fin) <= 0) break; } }
    }
}

static struct wt* hole(int a) { if (a < 0 || a >= WT_SITZUNGEN || !W[a].belegt) return 0; return &W[a]; }

int wt_aufruf(int op, int a, int b, const uint8_t* in, uint32_t in_len, uint8_t* out, uint32_t out_max) {
    switch (op) {
    case WT_NEU: {
        char host[128]; const char* pfad = "/"; uint32_t hl = 0;
        while (hl < in_len && in[hl] != '\n') hl++;
        if (hl == 0 || hl >= sizeof host) return -1;
        memcpy(host, in, hl); host[hl] = 0;
        char pf[512]; if (hl + 1 < in_len) { uint32_t pl = in_len - hl - 1; if (pl >= sizeof pf) return -1; memcpy(pf, in + hl + 1, pl); pf[pl] = 0; pfad = pf; }
        int wi = -1; for (int i = 0; i < WT_SITZUNGEN; i++) if (!W[i].belegt) { wi = i; break; }
        if (wi < 0 || a <= 0 || a > 65535) return -1;
        struct netdev* dev = netdev_default(); if (!dev) return -1;
        uint8_t ip[4];
        if (!ip_aus_string(host, ip) && !dns_aufloesen(dev, host, ip)) { serial_debug_print("[wt] Adresse\n"); return -1; }
        int q = quic_verbinden(dev, ip, (uint16_t)a, host, 300);
        if (q < 0) { char z[48] = "[wt] QUIC fehler "; int k = 17, f = quic_fehler(); char t[8]; int n = 0; do { t[n++] = (char)('0' + f % 10); f /= 10; } while (f); while (n) z[k++] = t[--n]; z[k++] = '\n'; z[k] = 0; serial_debug_print(z); return -1; }
        struct wt* w = &W[wi]; memset(w, 0, sizeof *w); w->q = q;
        /* Kontrollstrom mit SETTINGS (QPACK 0/0, Kopfliste 64 KB, H3_DATAGRAM, ENABLE_WEBTRANSPORT, WT_MAX_SESSIONS), QPACK-Strome */
        static const uint8_t ctl[] = { 0x00, 0x04, 0x15, 0x01, 0x00, 0x07, 0x00, 0x06, 0x80, 0x01, 0x00, 0x00, 0x33, 0x01,
                                       0xab, 0x60, 0x37, 0x42, 0x01, 0x94, 0xe9, 0xcd, 0x29, 0x01 };
        static const uint8_t enc[] = { 0x02 }, dec[] = { 0x03 };
        quic_sperre_nehmen(q);
        int ok = quic_belegt(q) && uni_senden(q, ctl, sizeof ctl) >= 0 && uni_senden(q, enc, 1) >= 0 && uni_senden(q, dec, 1) >= 0;
        int cs = ok ? quic_strom_oeffnen(q, 0) : -1;
        if (cs >= 0) {
            char auth[160]; uint32_t k = 0; for (const char* t = host; *t && k < 140; t++) auth[k++] = *t;
            if (a != 443) { auth[k++] = ':'; char z[8]; int zn = 0; int v = a; while (v) { z[zn++] = (char)('0' + v % 10); v /= 10; } while (zn) auth[k++] = z[--zn]; }
            auth[k] = 0;
            uint8_t* blk = (uint8_t*)kmalloc(1024);
            if (blk) {
                uint8_t* o = blk + 16; uint8_t* start = o; *o++ = 0; *o++ = 0;
                o = qp_feld(o, ":method", "CONNECT"); o = qp_feld(o, ":scheme", "https"); o = qp_feld(o, ":authority", auth);
                o = qp_feld(o, ":path", pfad); o = qp_feld(o, ":protocol", "webtransport"); o = qp_feld(o, "sec-webtransport-http3-draft02", "1");
                uint32_t bl = (uint32_t)(o - start);
                uint8_t kf[16]; uint8_t* ke = kf; *ke++ = 0x01; ke = vi_w(ke, bl); uint32_t kl = (uint32_t)(ke - kf);
                memcpy(start - kl, kf, kl);
                ok = quic_senden(q, cs, start - kl, kl + bl, 0) == (int)(kl + bl);
                kfree(blk);
            } else ok = 0;
        } else ok = 0;
        if (ok) { w->cs = cs; w->sid = quic_strom_id(q, cs); w->belegt = 1; quic_pumpen(q); }
        quic_sperre_frei(q);
        if (!ok) { serial_debug_print("[wt] Anfrage\n"); quic_schliessen(q); return -1; }
        return wi;
    }
    case WT_STAND: {
        struct wt* w = hole(a); if (!w) return 2;
        quic_sperre_nehmen(w->q); pumpen(w); quic_sperre_frei(w->q);
        return w->zustand;
    }
    case WT_SCHLUSS: {
        struct wt* w = hole(a); if (!w || out_max < 4) return 0;
        out[0] = (uint8_t)(w->code >> 24); out[1] = (uint8_t)(w->code >> 16); out[2] = (uint8_t)(w->code >> 8); out[3] = (uint8_t)w->code;
        uint32_t n = (uint32_t)w->grund_n; if (n > out_max - 4) n = out_max - 4; memcpy(out + 4, w->grund, n);
        return (int)(4 + n);
    }
    case WT_STROM_NEU: {
        struct wt* w = hole(a); if (!w || w->zustand != 1) return -1;
        quic_sperre_nehmen(w->q);
        int s = quic_strom_oeffnen(w->q, b ? 0 : 1);
        if (s >= 0) {
            uint8_t pre[16]; uint8_t* o = pre; o = vi_w(o, b ? 0x41 : 0x54); o = vi_w(o, w->sid); uint32_t n = (uint32_t)(o - pre);
            if (quic_senden(w->q, s, pre, n, 0) != (int)n) { quic_strom_freigeben(w->q, s); s = -1; }
            else { if (s < WT_QS) w->kind[s] = b ? K_EIGEN_BIDI : K_EIGEN_UNI; quic_pumpen(w->q); }
        }
        quic_sperre_frei(w->q);
        return s < WT_QS ? s : -1;
    }
    case WT_SENDEN: {
        struct wt* w = hole(a); if (!w || w->zustand != 1) return -1;
        int s = b & 0xff, ende = (b >> 8) & 1; if (s < 0 || s >= WT_QS || (w->kind[s] != K_EIGEN_BIDI && w->kind[s] != K_EIGEN_UNI && w->kind[s] != K_GELIEFERT_BIDI)) return -1;
        quic_sperre_nehmen(w->q);
        int r = quic_senden(w->q, s, in, in_len, ende);
        quic_pumpen(w->q);
        quic_sperre_frei(w->q);
        return r;
    }
    case WT_LESEN: {
        struct wt* w = hole(a); if (!w) return -2;
        int s = b & 0xff; if (s < 0 || s >= WT_QS) return -2;
        if (w->kind[s] != K_EIGEN_BIDI && w->kind[s] != K_GELIEFERT_BIDI && w->kind[s] != K_GELIEFERT_UNI) return -2;
        quic_sperre_nehmen(w->q); pumpen(w);
        int fin = 0; int r = quic_lesen(w->q, s, out, out_max > 16384 ? 16384 : out_max, &fin);
        quic_pumpen(w->q);
        quic_sperre_frei(w->q);
        if (r < 0) return -2;
        if (r == 0) return fin ? -1 : 0;
        return r;
    }
    case WT_NEUER_STROM: {
        struct wt* w = hole(a); if (!w) return -1;
        quic_sperre_nehmen(w->q); pumpen(w); quic_sperre_frei(w->q);
        for (int s = 0; s < WT_QS; s++) {
            if (w->kind[s] == K_BEREIT_BIDI) { w->kind[s] = K_GELIEFERT_BIDI; return s * 2 + 1; }
            if (w->kind[s] == K_BEREIT_UNI) { w->kind[s] = K_GELIEFERT_UNI; return s * 2; }
        }
        return -1;
    }
    case WT_DG_SENDEN: {
        struct wt* w = hole(a); if (!w || w->zustand != 1 || in_len > 1100) return -1;
        uint8_t d[1200]; uint8_t* o = vi_w(d, w->sid / 4); uint32_t pn = (uint32_t)(o - d);
        if (in_len + pn > sizeof d) return -1; memcpy(o, in, in_len);
        quic_sperre_nehmen(w->q); int r = quic_dg_senden(w->q, d, pn + in_len); quic_pumpen(w->q); quic_sperre_frei(w->q);
        return r;
    }
    case WT_DG_LESEN: {
        struct wt* w = hole(a); if (!w) return 0;
        quic_sperre_nehmen(w->q); quic_pumpen(w->q);
        uint8_t d[1200]; int n = -1;
        for (int g = 0; g < 16; g++) {
            int r = quic_dg_empfangen(w->q, d, sizeof d); if (r < 0) break;
            uint64_t qid; int l = vi_r(d, (uint32_t)r, &qid); if (l < 0 || qid != w->sid / 4) continue;
            uint32_t m = (uint32_t)r - (uint32_t)l; if (m == 0) continue; if (m > out_max) m = out_max; memcpy(out, d + l, m); n = (int)m; break;
        }
        quic_sperre_frei(w->q);
        return n < 0 ? 0 : n;
    }
    case WT_SCHLIESSEN: {
        struct wt* w = hole(a); if (!w) return 0;
        quic_sperre_nehmen(w->q);
        if (!quic_tot(w->q)) {
            uint8_t cp[160]; uint32_t rl = in_len > 120 ? 120 : in_len;
            uint8_t* o = cp; *o++ = 0x00; *o++ = (uint8_t)(rl + 7); *o++ = 0x68; *o++ = 0x43; *o++ = (uint8_t)(rl + 4);
            *o++ = (uint8_t)((uint32_t)b >> 24); *o++ = (uint8_t)((uint32_t)b >> 16); *o++ = (uint8_t)((uint32_t)b >> 8); *o++ = (uint8_t)b; memcpy(o, in, rl); o += rl;
            quic_senden(w->q, w->cs, cp, (uint32_t)(o - cp), 1);
            uint64_t t0 = timer_get_ticks();
            while (timer_get_ticks() - t0 < 30 && !quic_tot(w->q)) { quic_pumpen(w->q); if (quic_senden_fertig(w->q, w->cs)) break; quic_sperre_frei(w->q); netdev_poll_alle(); quic_sperre_nehmen(w->q); }
        }
        quic_sperre_frei(w->q);
        quic_schliessen(w->q);
        memset(w, 0, sizeof *w);
        return 0;
    }
    case WT_STROM_ABBRECHEN: {
        struct wt* w = hole(a); if (!w) return -1; int s = b & 0xff; if (s < 0 || s >= WT_QS) return -1;
        quic_sperre_nehmen(w->q); quic_strom_abbrechen(w->q, s, (uint32_t)b >> 8); quic_pumpen(w->q); quic_sperre_frei(w->q); return 0;
    }
    case WT_STROM_FREI: {
        struct wt* w = hole(a); if (!w) return -1; int s = b & 0xff; if (s < 0 || s >= WT_QS) return -1;
        quic_sperre_nehmen(w->q); quic_strom_freigeben(w->q, s); quic_sperre_frei(w->q); w->kind[s] = K_FREI; return 0;
    }
    case WT_INFO: {
        struct wt* w = hole(a); if (!w) return 0;
        uint8_t tmp[8]; int ql = (int)(vi_w(tmp, w->sid / 4) - tmp); int m = quic_dg_max(w->q) - ql; return m < 0 ? 0 : m;
    }
    }
    return -1;
}
