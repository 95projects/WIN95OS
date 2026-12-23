/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
#include "h3.h"
#include "quic.h"
#include "heap.h"
#include "string.h"
#include "serial.h"
#include "timer.h"

/* Siehe h3.h. Stromnummern fuer die Aufrufer: h2.c reicht Verbindung 100 + i und Strom 1000 + i weiter. */

#define H3_S_MAX 32
#define H3_RING 131072u
#define H3_KOPF_MAX 24576
#define H3_HB_MAX 65536
#define H3_LEERLAUF_TICKS 3000
#define H3_WARTE_TICKS 500
#define H3_QS 16                  /* >= Stromplaetze von quic.c */

extern int h2_huffman(const uint8_t* p, uint32_t n, uint8_t* aus, uint32_t cap);   /* Huffman-Tabelle von HPACK, in QPACK dieselbe */

#include "qpack_tabelle.inc"

/* ───────── Alt-Svc ───────── */
#define ALT_N 24
struct h3_alt { int belegt; char host[96]; uint16_t port, alt_port; uint64_t ablauf, gesperrt_bis; };
static struct h3_alt g_alt[ALT_N];

static struct h3_alt* alt_finden(const char* host, uint16_t port) {
    for (int i = 0; i < ALT_N; i++) if (g_alt[i].belegt && g_alt[i].port == port && strcmp(g_alt[i].host, host) == 0) return &g_alt[i];
    return 0;
}
static struct h3_alt* alt_neu(const char* host, uint16_t port) {
    struct h3_alt* a = alt_finden(host, port);
    if (a) return a;
    uint64_t jz = timer_get_ticks();
    for (int i = 0; i < ALT_N; i++) if (!g_alt[i].belegt || g_alt[i].ablauf < jz) { a = &g_alt[i]; break; }
    if (!a) a = &g_alt[0];
    memset(a, 0, sizeof *a);
    size_t l = strlen(host); if (l >= sizeof a->host) return 0;
    memcpy(a->host, host, l + 1); a->port = port; a->belegt = 1;
    return a;
}
void h3_alt_lernen(const char* host, uint16_t port, const char* w, int n) {
    if (!host || !w || n <= 0 || n > 600) return;
    char z[640]; memcpy(z, w, (size_t)n); z[n] = 0;
    if (memcmp(z, "clear", 5) == 0) { struct h3_alt* a = alt_finden(host, port); if (a) a->belegt = 0; return; }
    /* Eintraege durch Komma trennen; Anfuehrungszeichen schuetzen Kommas nicht noetig (Werte enthalten keine) */
    char* p = z;
    while (*p) {
        while (*p == ' ' || *p == ',') p++;
        if (!*p) break;
        char* ende = p; int q = 0; while (*ende && (*ende != ',' || q)) { if (*ende == '"') q = !q; ende++; }
        char sv = *ende; *ende = 0;
        if (p[0] == 'h' && p[1] == '3' && p[2] == '=') {
            char* a = p + 3; if (*a == '"') a++;
            char* dp = a; while (*dp && *dp != '"' && *dp != ':') dp++;
            if (*dp == ':' && dp == a) {   /* nur "gleicher Host": ":port" */
                uint32_t ap = 0; char* t = dp + 1; while (*t >= '0' && *t <= '9') { ap = ap * 10 + (uint32_t)(*t - '0'); t++; if (ap > 65535) break; }
                if (ap > 0 && ap <= 65535) {
                    uint32_t ma = 86400; char* m = strstr(p, "ma=");
                    if (m) { ma = 0; m += 3; while (*m >= '0' && *m <= '9') { ma = ma * 10 + (uint32_t)(*m - '0'); m++; if (ma > 86400) { ma = 86400; break; } } }
                    struct h3_alt* e = alt_neu(host, port);
                    if (e) { e->alt_port = (uint16_t)ap; e->ablauf = timer_get_ticks() + (uint64_t)ma * 100; if (ma == 0) e->belegt = 0; }
                    return;
                }
            }
        }
        if (!sv) break;
        p = ende + 1;
    }
}
int h3_alt_bekannt(const char* host, uint16_t port, uint16_t* alt_port) {
    struct h3_alt* a = alt_finden(host, port);
    uint64_t jz = timer_get_ticks();
    if (!a || a->ablauf < jz || a->gesperrt_bis > jz) return 0;
    if (alt_port) *alt_port = a->alt_port;
    return 1;
}
static void alt_gescheitert(const char* host, uint16_t port) {
    struct h3_alt* a = alt_finden(host, port);
    if (a) a->gesperrt_bis = timer_get_ticks() + 30000;
}

/* ───────── Zustand ───────── */
struct h3fh { uint8_t b[16]; int n; };
static int fh_byte(struct h3fh* f, uint8_t c, uint64_t* typ, uint64_t* len) {
    f->b[f->n++] = c;
    int tl = 1 << (f->b[0] >> 6);
    if (f->n < tl + 1) return 0;
    int ll = 1 << (f->b[tl] >> 6);
    if (f->n < tl + ll) return 0;
    uint64_t t = f->b[0] & 0x3f; for (int i = 1; i < tl; i++) t = (t << 8) | f->b[i];
    uint64_t l = f->b[tl] & 0x3f; for (int i = 1; i < ll; i++) l = (l << 8) | f->b[tl + i];
    *typ = t; *len = l; f->n = 0; return 1;
}

struct h3_verb {
    int belegt, q; char host[128]; uint16_t port;
    int tot, goaway; uint64_t zuletzt; int nstr; uint32_t gesamt;
    struct { uint8_t art; struct h3fh fh; } us[H3_QS];   /* Zustand je Uni-Strom des Servers: art 0xff = Typ noch unbekannt, 0 Kontrolle, 2/3 QPACK, 9 sonstige */
    int cph; struct h3fh cfh; uint64_t ctyp, clen, cgel; uint8_t cpl[8]; int cpn;   /* Kontrollstrom: Rahmenleser */
};
struct h3_strom {
    int belegt, v, qs;
    int ph; struct h3fh fh; uint64_t ftyp, flen, fgel; int qfin;
    int status, kopf_fertig, ende, reset, lokal_zu;
    char* kopf; uint32_t kopf_len, kopf_pos;
    uint8_t* hb; uint32_t hb_n;
    uint8_t* ring; uint32_t rpos, rlen;
};
static struct h3_verb g_v[H3_V_MAX];
static struct h3_strom g_s[H3_S_MAX];
static int g_gesamt = 0;

/* ───────── QPACK entpacken (statische Tabelle) ───────── */
static int qp_int(const uint8_t** p, const uint8_t* e, int bits, uint32_t* out) {
    if (*p >= e) return -1;
    uint32_t mask = (1u << bits) - 1, v = **p & mask; (*p)++;
    if (v < mask) { *out = v; return 0; }
    uint32_t m = 0;
    for (;;) {
        if (*p >= e) return -1;
        uint8_t b = **p; (*p)++;
        v += (uint32_t)(b & 0x7f) << m; m += 7;
        if (!(b & 0x80)) break;
        if (m > 28) return -1;
    }
    *out = v; return 0;
}
/* Zeichenkette mit H-Bit an Position hbit (0x80 bei 7-Bit-Praefix, 0x08 bei 3-Bit-Praefix) */
static int qp_string(const uint8_t** p, const uint8_t* e, int bits, uint8_t hmask, uint8_t* buf, uint32_t cap, uint32_t* len) {
    if (*p >= e) return -1;
    int huff = (**p & hmask) != 0; uint32_t n;
    if (qp_int(p, e, bits, &n) < 0 || n > (uint32_t)(e - *p)) return -1;
    if (huff) { int r = h2_huffman(*p, n, buf, cap); if (r < 0) return -1; *len = (uint32_t)r; }
    else { if (n > cap) return -1; memcpy(buf, *p, n); *len = n; }
    *p += n; return 0;
}
static void kopf_an(struct h3_strom* st, const char* s, uint32_t n) {
    if (!st->kopf || st->kopf_len + n >= H3_KOPF_MAX - 4) return;
    memcpy(st->kopf + st->kopf_len, s, n); st->kopf_len += n;
}
static void feld(struct h3_strom* st, const uint8_t* nm, uint32_t nl, const uint8_t* v, uint32_t vl) {
    if (nl == 7 && !memcmp(nm, ":status", 7)) {
        int s = 0; for (uint32_t i = 0; i < vl && i < 3; i++) s = s * 10 + (v[i] - '0');
        st->status = s; st->kopf_len = 0;
        kopf_an(st, "HTTP/1.1 ", 9); kopf_an(st, (const char*)v, vl > 3 ? 3 : vl); kopf_an(st, " \r\n", 3);
        return;
    }
    if (nl == 0 || nm[0] == ':' || st->status == 0) return;
    if ((nl == 10 && !memcmp(nm, "connection", 10)) || (nl == 10 && !memcmp(nm, "keep-alive", 10)) || (nl == 17 && !memcmp(nm, "transfer-encoding", 17)) ||
        (nl == 16 && !memcmp(nm, "proxy-connection", 16)) || (nl == 7 && !memcmp(nm, "upgrade", 7))) return;
    kopf_an(st, (const char*)nm, nl); kopf_an(st, ": ", 2);
    for (uint32_t i = 0; i < vl; i++) { char ch = (char)v[i]; if (ch == '\r' || ch == '\n') ch = ' '; kopf_an(st, &ch, 1); }
    kopf_an(st, "\r\n", 2);
}
static int qp_block(struct h3_strom* st, const uint8_t* p, uint32_t n) {
    const uint8_t* e = p + n; uint32_t x;
    if (qp_int(&p, e, 8, &x) < 0 || x != 0) return -1;   /* benoetigte Tabelleneintraege: keine (Kapazitaet 0) */
    if (qp_int(&p, e, 7, &x) < 0) return -1;
    uint8_t* vb = (uint8_t*)kmalloc(16384); if (!vb) return -1;
    uint8_t nb[256];
    int r = 0;
    while (p < e) {
        uint8_t b = *p; uint32_t idx, nl = 0, vl = 0; const uint8_t* nm; const uint8_t* val;
        if (b & 0x80) {   /* indiziert */
            if (!(b & 0x40) || qp_int(&p, e, 6, &idx) < 0 || idx >= 99) { r = -1; break; }
            feld(st, (const uint8_t*)q3_static[idx].n, (uint32_t)strlen(q3_static[idx].n), (const uint8_t*)q3_static[idx].v, (uint32_t)strlen(q3_static[idx].v));
        } else if (b & 0x40) {   /* Literal mit Namensbezug */
            if (!(b & 0x10) || qp_int(&p, e, 4, &idx) < 0 || idx >= 99) { r = -1; break; }
            if (qp_string(&p, e, 7, 0x80, vb, 16384, &vl) < 0) { r = -1; break; }
            feld(st, (const uint8_t*)q3_static[idx].n, (uint32_t)strlen(q3_static[idx].n), vb, vl);
        } else if (b & 0x20) {   /* Literal mit Literalname */
            if (qp_string(&p, e, 3, 0x08, nb, sizeof nb, &nl) < 0) { r = -1; break; }
            nm = nb;
            if (qp_string(&p, e, 7, 0x80, vb, 16384, &vl) < 0) { r = -1; break; }
            val = vb;
            feld(st, nm, nl, val, vl);
        } else { r = -1; break; }   /* Post-Base-Formen setzen die dynamische Tabelle voraus */
    }
    kfree(vb);
    return r;
}

/* ───────── Anfrage ───────── */
static uint8_t* qp_zahl(uint8_t* o, int bits, uint8_t erste, uint32_t v) {
    uint32_t mask = (1u << bits) - 1;
    if (v < mask) { *o++ = (uint8_t)(erste | v); return o; }
    *o++ = (uint8_t)(erste | mask); v -= mask;
    while (v >= 128) { *o++ = (uint8_t)(0x80 | (v & 127)); v >>= 7; }
    *o++ = (uint8_t)v; return o;
}
static int qp_roh(uint8_t* q, int p, int max, const char* n, int nl, const char* v, int vl) {
    if (p + 8 + nl + 8 + vl > max) return -1;
    uint8_t* o = q + p;
    o = qp_zahl(o, 3, 0x20, (uint32_t)nl); memcpy(o, n, (size_t)nl); o += nl;
    o = qp_zahl(o, 7, 0x00, (uint32_t)vl); memcpy(o, v, (size_t)vl); o += vl;
    return (int)(o - q);
}
static uint8_t* vi_w(uint8_t* p, uint64_t v) {
    if (v < 64) { *p++ = (uint8_t)v; }
    else if (v < 16384) { *p++ = (uint8_t)(0x40 | (v >> 8)); *p++ = (uint8_t)v; }
    else { *p++ = (uint8_t)(0x80 | (v >> 24)); *p++ = (uint8_t)(v >> 16); *p++ = (uint8_t)(v >> 8); *p++ = (uint8_t)v; }
    return p;
}
static int gleich_ci(const char* a, int n, const char* klein) { int k = 0; while (klein[k]) { if (k >= n) return 0; char ch = a[k]; if (ch >= 'A' && ch <= 'Z') ch = (char)(ch + 32); if (ch != klein[k]) return 0; k++; } return k == n; }

/* ───────── Verbindungen ───────── */
static void verb_schliessen(struct h3_verb* v) {
    if (!v->belegt) return;
    v->tot = 1;
    for (int i = 0; i < H3_S_MAX; i++) if (g_s[i].belegt && g_s[i].v == (int)(v - g_v)) { g_s[i].ende = 1; g_s[i].reset = 1; }
    int q = v->q;
    v->belegt = 0;
    quic_schliessen(q);
}
void h3_alle_schliessen(void) { for (int i = 0; i < H3_V_MAX; i++) if (g_v[i].belegt) verb_schliessen(&g_v[i]); }
void h3_aufraeumen(void) {
    uint64_t jz = timer_get_ticks();
    for (int i = 0; i < H3_V_MAX; i++) {
        struct h3_verb* v = &g_v[i];
        if (!v->belegt || v->nstr > 0) continue;
        if (v->tot || v->goaway || quic_tot(v->q) || jz - v->zuletzt >= H3_LEERLAUF_TICKS) verb_schliessen(v);
    }
}

/* Kontrollstrom des Servers: SETTINGS ignorieren, GOAWAY merken */
static void kontroll_byte(struct h3_verb* v, uint8_t b) {
    if (v->cph == 0) {
        if (fh_byte(&v->cfh, b, &v->ctyp, &v->clen)) { v->cgel = 0; v->cpn = 0; if (v->clen > 0) v->cph = 1; else if (v->ctyp == 7) v->goaway = 1; }
    } else {
        if (v->ctyp == 7 && v->cpn < 8) v->cpl[v->cpn++] = b;
        v->cgel++;
        if (v->cgel >= v->clen) { v->cph = 0; if (v->ctyp == 7) v->goaway = 1; }
    }
}
/* Sperre gehalten */
static void verb_pumpen(struct h3_verb* v) {
    quic_pumpen(v->q);
    if (quic_tot(v->q)) { v->tot = 1; return; }
    int nmax = quic_strom_max(); if (nmax > H3_QS) nmax = H3_QS;
    for (int s = 0; s < nmax; s++) {
        if (quic_strom_art(v->q, s) != 2) { v->us[s].art = 0xff; v->us[s].fh.n = 0; continue; }
        for (int g = 0; g < 64; g++) {
            uint8_t b[256]; int fin = 0;
            int unbekannt = v->us[s].art == 0xff;
            int r = quic_lesen(v->q, s, b, unbekannt ? 1 : (uint32_t)sizeof b, &fin);
            if (r <= 0) break;
            if (unbekannt) {
                struct h3fh* f = &v->us[s].fh; f->b[f->n++] = b[0];
                int l = 1 << (f->b[0] >> 6);
                if (f->n >= l) { uint64_t t = f->b[0] & 0x3f; for (int i = 1; i < l; i++) t = (t << 8) | f->b[i]; v->us[s].art = t == 0 ? 0 : t == 2 ? 2 : t == 3 ? 3 : 9; f->n = 0; }
                continue;
            }
            if (v->us[s].art == 0) for (int i = 0; i < r; i++) kontroll_byte(v, b[i]);
        }
    }
}

int h3_verbindung_finden(struct netdev* dev, const char* host, uint16_t port) {
    h3_aufraeumen();
    for (int i = 0; i < H3_V_MAX; i++) {
        struct h3_verb* v = &g_v[i];
        if (!v->belegt || v->tot || v->goaway || quic_dev(v->q) != dev || v->port != port || strcmp(v->host, host) != 0) continue;
        if (v->nstr >= H3_STROEME_JE_VERB) continue;
        if (quic_sperre_versuch(v->q)) { if (quic_belegt(v->q)) verb_pumpen(v); quic_sperre_frei(v->q); }
        if (v->tot || v->goaway || quic_tot(v->q)) continue;
        return i;
    }
    return -1;
}

static int uni_senden(int q, const uint8_t* d, uint32_t n) {
    int s = quic_strom_oeffnen(q, 1);
    if (s < 0) return -1;
    return quic_senden(q, s, d, n, 0) == (int)n ? s : -1;
}

int h3_verbindung_neu(struct netdev* dev, const uint8_t ip[4], const char* host, uint16_t port) {
    uint16_t ap;
    if (!h3_alt_bekannt(host, port, &ap)) return -1;
    int vi = -1;
    for (int i = 0; i < H3_V_MAX; i++) if (!g_v[i].belegt) { vi = i; break; }
    if (vi < 0) { h3_aufraeumen(); for (int i = 0; i < H3_V_MAX; i++) if (!g_v[i].belegt) { vi = i; break; } }
    if (vi < 0) return -1;
    int q = quic_verbinden(dev, ip, ap, host, 250);
    if (q < 0) {
        serial_debug_print("[h3] QUIC-Aufbau fehlgeschlagen, weiter ueber TCP.\n");
        alt_gescheitert(host, port);
        return -1;
    }
    struct h3_verb* v = &g_v[vi];
    memset(v, 0, sizeof *v);
    v->q = q; v->port = port; v->zuletzt = timer_get_ticks();
    { size_t k = strlen(host); if (k >= sizeof v->host) k = sizeof v->host - 1; memcpy(v->host, host, k); v->host[k] = 0; }
    for (int i = 0; i < H3_QS; i++) v->us[i].art = 0xff;
    /* Kontrollstrom (Typ 0) mit SETTINGS, QPACK-Encoder (2) und -Decoder (3): Tabellenkapazitaet 0, keine blockierten Strome, Kopfliste 64 KB */
    static const uint8_t ctl[] = { 0x00, 0x04, 0x09, 0x01, 0x00, 0x06, 0x80, 0x01, 0x00, 0x00, 0x07, 0x00 };
    static const uint8_t enc[] = { 0x02 }, dec[] = { 0x03 };
    quic_sperre_nehmen(q);
    int ok = quic_belegt(q) && uni_senden(q, ctl, sizeof ctl) >= 0 && uni_senden(q, enc, 1) >= 0 && uni_senden(q, dec, 1) >= 0;
    if (ok) quic_pumpen(q);
    quic_sperre_frei(q);
    if (!ok) { quic_schliessen(q); alt_gescheitert(host, port); serial_debug_print("[h3] Kontrollstroeme konnten nicht geoeffnet werden.\n"); return -1; }
    v->belegt = 1;
    return vi;
}

/* ───────── Antwortstrom ───────── */
static void kopfblock_fertig(struct h3_strom* st) {
    if (st->kopf_fertig) { st->hb_n = 0; return; }   /* Nachspann: verwerfen */
    int r = qp_block(st, st->hb, st->hb_n);
    st->hb_n = 0;
    if (r < 0) { st->ende = 1; st->reset = 1; return; }
    if (st->status >= 200 || (st->status == 0)) {
        if (st->status == 0) { st->kopf_len = 0; kopf_an(st, "HTTP/1.1 502 \r\n", 15); st->status = 502; }
        kopf_an(st, "\r\n", 2); st->kopf_fertig = 1;
    } else { st->kopf_len = 0; st->status = 0; }   /* 1xx: Zwischenantwort verwerfen */
}
static void strom_pumpen(struct h3_strom* st) {
    struct h3_verb* v = &g_v[st->v];
    uint8_t tmp[2048];
    for (int g = 0; g < 512 && !st->ende; g++) {
        if (st->ph == 0) {
            uint8_t b; int fin = 0;
            int r = quic_lesen(v->q, st->qs, &b, 1, &fin);
            if (r < 0) { st->reset = 1; st->ende = 1; return; }
            if (fin) st->qfin = 1;
            if (r == 1) {
                if (fh_byte(&st->fh, b, &st->ftyp, &st->flen)) {
                    st->fgel = 0;
                    if (st->flen == 0) { if (st->ftyp == 1) { st->hb_n = 0; kopfblock_fertig(st); } }
                    else st->ph = st->ftyp == 1 ? 1 : st->ftyp == 0 ? 2 : 3;
                }
            }
            if (st->qfin && st->ph == 0) { if (st->fh.n == 0) st->ende = 1; else { st->reset = 1; st->ende = 1; } return; }
            if (r == 0) return;
            continue;
        }
        uint64_t rest = st->flen - st->fgel;
        uint32_t k = rest < sizeof tmp ? (uint32_t)rest : (uint32_t)sizeof tmp;
        if (st->ph == 2) { uint32_t frei = H3_RING - st->rlen; if (!frei) return; if (k > frei) k = frei; }
        if (st->ph == 1) { if (st->hb_n + k > H3_HB_MAX) { st->reset = 1; st->ende = 1; return; } if (!st->hb) { st->hb = (uint8_t*)kmalloc(H3_HB_MAX); if (!st->hb) { st->reset = 1; st->ende = 1; return; } } }
        int fin = 0;
        int r = quic_lesen(v->q, st->qs, tmp, k, &fin);
        if (r < 0) { st->reset = 1; st->ende = 1; return; }
        if (fin) st->qfin = 1;
        if (r == 0) { if (st->qfin) { st->reset = 1; st->ende = 1; } return; }
        st->fgel += (uint64_t)r;
        if (st->ph == 1) { memcpy(st->hb + st->hb_n, tmp, (size_t)r); st->hb_n += (uint32_t)r; }
        else if (st->ph == 2) {
            uint32_t w = (st->rpos + st->rlen) % H3_RING, k1 = H3_RING - w; if (k1 > (uint32_t)r) k1 = (uint32_t)r;
            memcpy(st->ring + w, tmp, k1); if ((uint32_t)r > k1) memcpy(st->ring, tmp + k1, (uint32_t)r - k1);
            st->rlen += (uint32_t)r;
        }
        if (st->fgel >= st->flen) {
            if (st->ph == 1) kopfblock_fertig(st);
            st->ph = 0;
            if (st->qfin && st->fh.n == 0) { st->ende = 1; return; }
        }
    }
}

int h3_strom_anfrage(int vi, const char* text, int len, const void* body, uint32_t body_len) {
    if (vi < 0 || vi >= H3_V_MAX) return -1;
    struct h3_verb* v = &g_v[vi];
    if (!v->belegt || v->tot || v->goaway) return -1;
    int i = 0; const char* m = text; while (i < len && text[i] != ' ') i++;
    int ml = i; i++; const char* pf = text + i; int ps = i; while (i < len && text[i] != ' ') i++;
    int pl = i - ps;
    while (i + 1 < len && !(text[i] == '\r' && text[i + 1] == '\n')) i++;
    i += 2;
    if (ml <= 0 || pl <= 0 || i > len) return -1;
    const int max = 16000;
    uint8_t* q0 = (uint8_t*)kmalloc(16384); if (!q0) return -1;
    uint8_t* q = q0 + 16;   /* Platz fuer Rahmenkopf */
    int qn = 0;
    q[0] = 0; q[1] = 0; qn = 2;   /* Praefix: benoetigte Eintraege 0, Basis 0 */
    const char* host = 0; int hl = 0;
    for (int a = i; a < len; ) {
        int e = a; while (e + 1 < len && !(text[e] == '\r' && text[e + 1] == '\n')) e++;
        if (e == a) break;
        int d = a; while (d < e && text[d] != ':') d++;
        if (d < e && gleich_ci(text + a, d - a, "host")) { int vs = d + 1; while (vs < e && text[vs] == ' ') vs++; host = text + vs; hl = e - vs; break; }
        a = e + 2;
    }
    if (!host) { host = v->host; hl = (int)strlen(v->host); }
    qn = qp_roh(q, qn, max, ":method", 7, m, ml); if (qn < 0) { kfree(q0); return -1; }
    qn = qp_roh(q, qn, max, ":scheme", 7, "https", 5); if (qn < 0) { kfree(q0); return -1; }
    qn = qp_roh(q, qn, max, ":authority", 10, host, hl); if (qn < 0) { kfree(q0); return -1; }
    qn = qp_roh(q, qn, max, ":path", 5, pf, pl); if (qn < 0) { kfree(q0); return -1; }
    for (int a = i; a < len; ) {
        int e = a; while (e + 1 < len && !(text[e] == '\r' && text[e + 1] == '\n')) e++;
        if (e == a) break;
        int d = a; while (d < e && text[d] != ':') d++;
        if (d < e) {
            int nl = d - a; int vs = d + 1; while (vs < e && text[vs] == ' ') vs++;
            if (!(gleich_ci(text + a, nl, "host") || gleich_ci(text + a, nl, "connection") || gleich_ci(text + a, nl, "keep-alive") || gleich_ci(text + a, nl, "transfer-encoding") ||
                  gleich_ci(text + a, nl, "proxy-connection") || gleich_ci(text + a, nl, "upgrade") || gleich_ci(text + a, nl, "te"))) {
                char nm[64]; if (nl > 63) nl = 63;
                for (int k = 0; k < nl; k++) { char ch = text[a + k]; nm[k] = (ch >= 'A' && ch <= 'Z') ? (char)(ch + 32) : ch; }
                qn = qp_roh(q, qn, max, nm, nl, text + vs, e - vs); if (qn < 0) { kfree(q0); return -1; }
            }
        }
        a = e + 2;
    }
    /* HEADERS-Rahmen: Typ 1, Laenge */
    uint8_t kf[16]; uint8_t* kfe = kf; *kfe++ = 0x01; kfe = vi_w(kfe, (uint64_t)qn);
    int kfl = (int)(kfe - kf);
    memcpy(q - kfl, kf, (size_t)kfl);
    const uint8_t* frame = q - kfl; uint32_t framel = (uint32_t)(kfl + qn);
    int hat_body = body && body_len > 0;

    int si = -1;
    quic_sperre_nehmen(v->q);
    if (v->tot || v->goaway || !quic_belegt(v->q) || quic_tot(v->q)) { quic_sperre_frei(v->q); kfree(q0); return -1; }
    for (int k = 0; k < H3_S_MAX; k++) if (!g_s[k].belegt) { si = k; break; }
    if (si < 0) { quic_sperre_frei(v->q); kfree(q0); return -1; }
    struct h3_strom* st = &g_s[si];
    memset(st, 0, sizeof *st);
    st->kopf = (char*)kmalloc(H3_KOPF_MAX); st->ring = (uint8_t*)kmalloc(H3_RING);
    int qs = quic_strom_oeffnen(v->q, 0);
    if (!st->kopf || !st->ring || qs < 0) {
        if (st->kopf) kfree(st->kopf); if (st->ring) kfree(st->ring); memset(st, 0, sizeof *st);
        if (qs >= 0) quic_strom_freigeben(v->q, qs);
        quic_sperre_frei(v->q); kfree(q0); return -1;
    }
    st->v = vi; st->qs = qs; st->belegt = 1;
    v->nstr++; v->gesamt++; g_gesamt++; v->zuletzt = timer_get_ticks();
    int r = quic_senden(v->q, qs, frame, framel, !hat_body);
    if (r != (int)framel) { quic_sperre_frei(v->q); kfree(q0); h3_strom_fertig(si); return -1; }
    if (!hat_body) st->lokal_zu = 1;
    quic_pumpen(v->q);
    quic_sperre_frei(v->q);
    kfree(q0);
    /* Koerper in DATA-Rahmen, soweit der Sendepuffer es zulaesst */
    uint32_t off = 0; uint64_t fortschritt = timer_get_ticks();
    while (hat_body && off < body_len) {
        quic_sperre_nehmen(v->q);
        if (v->tot || quic_tot(v->q)) { quic_sperre_frei(v->q); h3_strom_fertig(si); return -1; }
        int frei = quic_sende_frei(v->q, qs);
        if (frei < 64) {
            quic_pumpen(v->q); quic_sperre_frei(v->q);
            if (timer_get_ticks() - fortschritt >= H3_WARTE_TICKS) { serial_debug_print("[h3] Senden: Fortschritt blieb aus\n"); h3_strom_fertig(si); return -1; }
            netdev_poll_alle(); timer_lebenszeichen();
            continue;
        }
        uint32_t n = body_len - off; if (n > (uint32_t)frei - 16) n = (uint32_t)frei - 16; if (n > 16000) n = 16000;
        uint8_t kh[16]; uint8_t* o = kh; *o++ = 0x00; o = vi_w(o, n);
        int khl = (int)(o - kh);
        quic_senden(v->q, qs, kh, (uint32_t)khl, 0);
        int ende = (off + n == body_len);
        int w = quic_senden(v->q, qs, (const uint8_t*)body + off, n, ende);
        if (w != (int)n) { quic_sperre_frei(v->q); h3_strom_fertig(si); return -1; }
        off += n; fortschritt = timer_get_ticks();
        if (ende) st->lokal_zu = 1;
        quic_pumpen(v->q);
        quic_sperre_frei(v->q);
        netdev_poll_alle();
    }
    return si;
}

int h3_lesen(int si, void* puf, uint16_t max) {
    if (si < 0 || si >= H3_S_MAX || !g_s[si].belegt) return -1;
    struct h3_strom* st = &g_s[si]; struct h3_verb* v = &g_v[st->v];
    if (v->belegt && quic_sperre_versuch(v->q)) { if (quic_belegt(v->q)) verb_pumpen(v); quic_sperre_frei(v->q); }
    if (!st->ende && v->belegt) strom_pumpen(st);
    uint8_t* o = (uint8_t*)puf;
    if (st->kopf_fertig && st->kopf_pos < st->kopf_len) {
        uint32_t k = st->kopf_len - st->kopf_pos; if (k > max) k = max;
        memcpy(o, st->kopf + st->kopf_pos, k); st->kopf_pos += k;
        return (int)k;
    }
    if (st->kopf_fertig && st->rlen) {
        uint32_t k = st->rlen < max ? st->rlen : max;
        { uint32_t k1 = H3_RING - st->rpos; if (k1 > k) k1 = k; memcpy(o, st->ring + st->rpos, k1); if (k > k1) memcpy(o + k1, st->ring, k - k1); }
        st->rpos = (st->rpos + k) % H3_RING; st->rlen -= k;
        return (int)k;
    }
    if (st->ende) return st->reset ? -1 : -2;
    if (!v->belegt || v->tot) return -1;
    return 0;
}

void h3_strom_fertig(int si) {
    if (si < 0 || si >= H3_S_MAX || !g_s[si].belegt) return;
    struct h3_strom* st = &g_s[si]; struct h3_verb* v = &g_v[st->v];
    int sauber = st->ende && !st->reset && st->rlen == 0 && st->kopf_pos >= st->kopf_len && st->lokal_zu;
    if (v->belegt) {
        quic_sperre_nehmen(v->q);
        if (quic_belegt(v->q)) {
            if (!sauber && !quic_tot(v->q)) quic_strom_abbrechen(v->q, st->qs, 0x10c);   /* H3_REQUEST_CANCELLED */
            quic_strom_freigeben(v->q, st->qs);
        }
        quic_sperre_frei(v->q);
    }
    if (st->kopf) kfree(st->kopf); if (st->ring) kfree(st->ring); if (st->hb) kfree(st->hb);
    st->kopf = 0; st->ring = 0; st->hb = 0; st->belegt = 0;
    if (v->nstr > 0) v->nstr--;
    v->zuletzt = timer_get_ticks();
}

int h3_statistik(int* verbindungen, int* stroeme, int* gesamt) {
    int a = 0, b = 0;
    for (int i = 0; i < H3_V_MAX; i++) if (g_v[i].belegt) a++;
    for (int i = 0; i < H3_S_MAX; i++) if (g_s[i].belegt) b++;
    if (verbindungen) *verbindungen = a; if (stroeme) *stroeme = b; if (gesamt) *gesamt = g_gesamt;
    return a;
}
