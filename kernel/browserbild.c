/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
#include "svg.h"
#include "webp.h"
#include "avif.h"
#include "browserbild.h"
#include "pmm.h"
#include "heap.h"
#include "string.h"

#include "timer.h"
#include "netdev.h"
#include "smp_lock.h"
#define BD_OHNE_FLOAT 1
#define BD_TICK() netdev_bg_schritt()
#include "../userlib/bilddec.h"

void* browserbild_puffer(uint64_t bytes, uint64_t* seiten_out) {
    uint64_t seiten = (bytes + PAGE_SIZE - 1) / PAGE_SIZE;
    if (seiten == 0) seiten = 1;
    void* p = pmm_alloc_pages(seiten);
    if (!p) return 0;
    if (seiten_out) *seiten_out = seiten;
    return p;
}

void browserbild_puffer_frei(void* p, uint64_t seiten) {
    if (p && seiten) pmm_free_pages_range(p, seiten);
}

int browserbild_anim_zahl;

void browserbild_freigeben(struct browser_bild* b) {
    if (!b) return;
    if (b->nf > 1) browserbild_anim_zahl--;
    browserbild_puffer_frei(b->alle ? b->alle : b->px, b->seiten);
    if (b->dauer) kfree(b->dauer);
    kfree(b);
}

int browserbild_weiter(struct browser_bild* b, uint64_t ms) {
    if (!b || b->nf < 2 || !b->alle) return 0;
    if (!b->t_ms) { b->t_ms = ms + b->dauer[b->cur]; return 0; }
    if (ms < b->t_ms) return 0;
    b->cur = (b->cur + 1) % b->nf;
    b->px = b->alle + (uint64_t)b->cur * (uint64_t)b->w * (uint64_t)b->h;
    b->t_ms += b->dauer[b->cur];
    if (b->t_ms <= ms) b->t_ms = ms + b->dauer[b->cur];
    return 1;
}

/* Breite/Hoehe aus dem Dateikopf, OHNE zu dekodieren -- damit der Arbeitsspeicher
 * vorher bemessen und zu grosse/nicht unterstuetzte Bilder abgelehnt werden. */
static int bb_masse(const uint8_t* d, uint32_t n, int* w, int* h, int* fmt, const char** fehler) {
    if (n >= 26 && d[0] == 'B' && d[1] == 'M') {
        int32_t bw = (int32_t)bd_le32(d + 18), bh = (int32_t)bd_le32(d + 22);
        *w = bw < 0 ? -bw : bw; *h = bh < 0 ? -bh : bh; *fmt = 0; return 1;
    }
    if (n >= 24 && d[0] == 0x89 && d[1] == 'P' && d[2] == 'N' && d[3] == 'G') {
        *w = (int)bd_be32(d + 16); *h = (int)bd_be32(d + 20); *fmt = 1; return 1;
    }
    if (n >= 30 && d[0] == 'R' && d[1] == 'I' && d[2] == 'F' && d[3] == 'F' && d[8] == 'W' && d[9] == 'E' && d[10] == 'B' && d[11] == 'P') {
        int an = 0; if (!webp_kopf(d, n, w, h, &an)) { *fehler = "WebP: Kopf ungueltig oder nicht unterstuetzt"; return 0; }
        *fmt = 5; return 1;
    }
    if (avif_erkennen(d, n)) {
        int an = 0; if (!avif_kopf(d, n, w, h, &an)) { *fehler = avif_fehler()[0] ? avif_fehler() : "AVIF: Kopf ungueltig"; return 0; }
        *fmt = 6; return 1;
    }
    if (n >= 10 && d[0] == 'G' && d[1] == 'I' && d[2] == 'F') {
        *w = (int)bd_le16(d + 6); *h = (int)bd_le16(d + 8); *fmt = 3; return 1;
    }
    if (n >= 4 && d[0] == 0xFF && d[1] == 0xD8) {
        uint32_t pos = 2;
        while (pos + 9 < n) {
            if (d[pos] != 0xFF) { pos++; continue; }
            uint8_t m = d[pos + 1];
            if (m == 0xFF) { pos++; continue; }
            if (m == 0x00 || m == 0x01 || (m >= 0xD0 && m <= 0xD8)) { pos += 2; continue; }
            if (m == 0xC6 || m == 0xCA || m == 0xCE) { *fehler = "JPEG-Kodierungsart wird nicht unterstuetzt"; return 0; }
            if (m >= 0xC0 && m <= 0xCF && m != 0xC4 && m != 0xC8 && m != 0xCC) {
                *h = (int)bd_be16(d + pos + 5); *w = (int)bd_be16(d + pos + 7); *fmt = (m == 0xC2) ? 4 : 2; return 1;
            }
            uint32_t len = bd_be16(d + pos + 2);
            pos += 2 + len;
        }
        *fehler = "JPEG ohne Kopfdaten"; return 0;
    }
    *fehler = "Bildformat nicht unterstuetzt";
    return 0;
}

/* Mittelwert-Verkleinerung (bei Vergroesserung: naechster Nachbar), Alpha auf Weiss. */
static void bb_skalieren(const uint32_t* q, int qw, int qh, uint32_t* z, int zw, int zh) {
    for (int y = 0; y < zh; y++) {
        netdev_bg_schritt();
        int y0 = (int)((int64_t)y * qh / zh);
        int y1 = (int)((int64_t)(y + 1) * qh / zh);
        if (y1 <= y0) y1 = y0 + 1;
        if (y1 > qh) y1 = qh;
        for (int x = 0; x < zw; x++) {
            int x0 = (int)((int64_t)x * qw / zw);
            int x1 = (int)((int64_t)(x + 1) * qw / zw);
            if (x1 <= x0) x1 = x0 + 1;
            if (x1 > qw) x1 = qw;
            uint32_t sr = 0, sg = 0, sb = 0, cnt = 0;
            for (int yy = y0; yy < y1; yy++) {
                const uint32_t* row = q + (uint64_t)yy * qw;
                for (int xx = x0; xx < x1; xx++) {
                    uint32_t p = row[xx];
                    uint32_t a = p >> 24, r = (p >> 16) & 255, g = (p >> 8) & 255, b = p & 255;
                    if (a != 255) {
                        r = (r * a + 255 * (255 - a)) / 255;
                        g = (g * a + 255 * (255 - a)) / 255;
                        b = (b * a + 255 * (255 - a)) / 255;
                    }
                    sr += r; sg += g; sb += b; cnt++;
                }
            }
            if (!cnt) cnt = 1;
            z[(uint64_t)y * zw + x] = ((sr / cnt) << 16) | ((sg / cnt) << 8) | (sb / cnt);
        }
    }
}

/* Anzeigegroesse aus HTML-Attributen / Originalgroesse, nie breiter als die Seite */
static void bb_anzeige(int w, int h, int ziel_w, int ziel_h, int max_w, int* pdw, int* pdh) {
    int dw = w, dh = h;
    if (ziel_w > 0 && ziel_h > 0) { dw = ziel_w; dh = ziel_h; }
    else if (ziel_w > 0) { dw = ziel_w; dh = (int)((int64_t)h * ziel_w / w); }
    else if (ziel_h > 0) { dh = ziel_h; dw = (int)((int64_t)w * ziel_h / h); }
    if (max_w > 0 && dw > max_w) { dh = (int)((int64_t)dh * max_w / dw); dw = max_w; }
    if (dw < 1) dw = 1;
    if (dh < 1) dh = 1;
    if (dw > 4096) dw = 4096;
    if (dh > 8192) dh = 8192;
    *pdw = dw; *pdh = dh;
}

#define BB_FOLGE_BYTES (24u * 1024u * 1024u)     /* Obergrenze fuer alle Bilder einer Folge (skalierte Groesse) */
#define BB_FOLGE_MAX 400
/* Speicher fuer eine Bildfolge von bis zu nf Bildern; bei Platzmangel weniger Bilder (b->nf gibt die tatsaechliche Zahl) */
static struct browser_bild* bb_folge_neu(int dw, int dh, int nf, const char** fehler) {
    uint64_t eins = (uint64_t)dw * (uint64_t)dh * 4;
    if (nf < 1) nf = 1;
    if (nf > BB_FOLGE_MAX) nf = BB_FOLGE_MAX;
    if (nf > 1 && eins * (uint64_t)nf > BB_FOLGE_BYTES) { nf = (int)(BB_FOLGE_BYTES / eins); if (nf < 2) nf = 1; }
    struct browser_bild* b = (struct browser_bild*)kmalloc(sizeof(*b));
    if (!b) { *fehler = "Zu wenig Speicher fuer das Bild"; return 0; }
    memset(b, 0, sizeof(*b));
    uint64_t seiten = 0;
    uint32_t* alle = (uint32_t*)browserbild_puffer(eins * (uint64_t)nf, &seiten);
    if (nf > 1) b->dauer = (uint32_t*)kmalloc((uint64_t)nf * 4);
    if (!alle || (nf > 1 && !b->dauer)) {
        if (alle) browserbild_puffer_frei(alle, seiten);
        if (b->dauer) kfree(b->dauer);
        kfree(b); *fehler = "Zu wenig Speicher fuer das Bild"; return 0;
    }
    b->w = dw; b->h = dh; b->px = alle; b->seiten = seiten; b->nf = nf;
    if (nf > 1) { b->alle = alle; browserbild_anim_zahl++; }
    return b;
}
/* Folge abschliessen: nf = tatsaechlich gefuellte Bilder */
static struct browser_bild* bb_folge_fertig(struct browser_bild* b, int gefuellt) {
    if (gefuellt < 2) { if (b->nf > 1) browserbild_anim_zahl--; b->nf = 1; b->alle = 0; if (b->dauer) { kfree(b->dauer); b->dauer = 0; } return b; }
    b->nf = gefuellt; return b;
}
static uint32_t bb_dauer(int ms) { return ms <= 10 ? 100u : (uint32_t)ms; }   /* wie die Browser: 0/10 ms werden zu 100 ms */

static struct browser_bild* bb_webp(const uint8_t* d, uint32_t n, int ziel_w, int ziel_h, int max_w, const char** fehler) {
    webp_t* wp = webp_neu(d, n);
    if (!wp) { *fehler = "WebP: beschaedigt oder nicht unterstuetzt"; return 0; }
    int w, h, an, nf; webp_masse(wp, &w, &h, &an, &nf);
    if ((uint64_t)w * (uint64_t)h > BROWSERBILD_MAX_PIXEL) { webp_frei(wp); *fehler = "Bild zu gross"; return 0; }
    int dw, dh; bb_anzeige(w, h, ziel_w, ziel_h, max_w, &dw, &dh);
    struct browser_bild* b = bb_folge_neu(dw, dh, an ? nf : 1, fehler);
    uint64_t cs = 0; uint32_t* cv = b ? (uint32_t*)browserbild_puffer((uint64_t)w * (uint64_t)h * 4, &cs) : 0;
    if (!b || !cv) { if (b) { browserbild_freigeben(b); *fehler = "Zu wenig Speicher fuer das Bild"; } webp_frei(wp); return 0; }
    int fuell = 0;
    for (int i = 0; i < b->nf; i++) {
        int dau = 0;
        if (!webp_naechstes(wp, cv, &dau)) break;
        bb_skalieren(cv, w, h, b->px + (uint64_t)i * (uint64_t)dw * (uint64_t)dh, dw, dh);
        if (b->dauer) b->dauer[i] = bb_dauer(dau);
        fuell++;
    }
    browserbild_puffer_frei(cv, cs); webp_frei(wp);
    if (!fuell) { browserbild_freigeben(b); *fehler = "WebP: Dekodierfehler"; return 0; }
    return bb_folge_fertig(b, fuell);
}

static struct browser_bild* bb_avif(const uint8_t* d, uint32_t n, int ziel_w, int ziel_h, int max_w, const char** fehler) {
    avif_t* av = avif_neu(d, n);
    if (!av) { *fehler = avif_fehler()[0] ? avif_fehler() : "AVIF: beschaedigt oder nicht unterstuetzt"; return 0; }
    int w, h, an, nf; avif_masse(av, &w, &h, &an, &nf);
    if ((uint64_t)w * (uint64_t)h > BROWSERBILD_MAX_PIXEL) { avif_frei(av); *fehler = "Bild zu gross"; return 0; }
    int dw, dh; bb_anzeige(w, h, ziel_w, ziel_h, max_w, &dw, &dh);
    struct browser_bild* b = bb_folge_neu(dw, dh, an ? nf : 1, fehler);
    uint64_t cs = 0; uint32_t* cv = b ? (uint32_t*)browserbild_puffer((uint64_t)w * (uint64_t)h * 4, &cs) : 0;
    if (!b || !cv) { if (b) { browserbild_freigeben(b); *fehler = "Zu wenig Speicher fuer das Bild"; } avif_frei(av); return 0; }
    int fuell = 0;
    for (int i = 0; i < b->nf; i++) {
        int dau = 0;
        if (!avif_naechstes(av, cv, &dau)) { if (!fuell) *fehler = avif_fehler()[0] ? avif_fehler() : "AVIF: Dekodierfehler"; break; }
        bb_skalieren(cv, w, h, b->px + (uint64_t)i * (uint64_t)dw * (uint64_t)dh, dw, dh);
        if (b->dauer) b->dauer[i] = bb_dauer(dau);
        fuell++;
    }
    browserbild_puffer_frei(cv, cs); avif_frei(av);
    if (!fuell) { browserbild_freigeben(b); return 0; }
    return bb_folge_fertig(b, fuell);
}

/* Zahl der Bilder eines GIF (ohne Dekodieren) */
static int bb_gif_zaehlen(const uint8_t* d, uint32_t n) {
    uint64_t pos = 13; int cnt = 0;
    if (n < 14) return 0;
    if (d[10] & 0x80) pos += 3ull * (2u << (d[10] & 7));
    while (pos < n) {
        int b = d[pos++];
        if (b == 0x21) { pos++; while (pos < n) { int l = d[pos++]; if (!l) break; pos += (uint64_t)l; } }
        else if (b == 0x2C) {
            if (pos + 9 > n) break;
            int pk = d[pos + 8]; pos += 9;
            if (pk & 0x80) pos += 3ull * (2u << (pk & 7));
            pos++;
            while (pos < n) { int l = d[pos++]; if (!l) break; pos += (uint64_t)l; }
            cnt++;
        } else break;
    }
    return cnt;
}
static struct browser_bild* bb_gif_folge(const uint8_t* d, uint32_t n, int nf, int ziel_w, int ziel_h, int max_w, const char** fehler) {
    int w = (int)bd_le16(d + 6), h = (int)bd_le16(d + 8);
    int dw, dh; bb_anzeige(w, h, ziel_w, ziel_h, max_w, &dw, &dh);
    uint64_t px = (uint64_t)w * (uint64_t)h;
    struct browser_bild* b = bb_folge_neu(dw, dh, nf, fehler);
    if (!b) return 0;
    uint64_t as = 0, cs = 0, vs = 0;
    uint8_t* arb = (uint8_t*)browserbild_puffer(px + 70000, &as);
    uint32_t* cv = (uint32_t*)browserbild_puffer(px * 4, &cs);
    uint32_t* vor = (uint32_t*)browserbild_puffer(px * 4, &vs);
    if (!arb || !cv || !vor) {
        if (arb) browserbild_puffer_frei(arb, as);
        if (cv) browserbild_puffer_frei(cv, cs);
        if (vor) browserbild_puffer_frei(vor, vs);
        browserbild_freigeben(b); *fehler = "Zu wenig Speicher fuer das Bild"; return 0;
    }
    memset(cv, 0, px * 4); memset(vor, 0, px * 4);
    bd_t c; memset(&c, 0, sizeof(c));
    c.d = d; c.n = n; c.arb = arb; c.arb_n = as * PAGE_SIZE; c.ziel = cv; c.ziel_px = px; c.gif_anim = 1; c.gif_vor = vor;
    int fuell = 0;
    for (int i = 0; i < b->nf; i++) {
        if (bild_dekodieren(&c)) break;
        bb_skalieren(cv, w, h, b->px + (uint64_t)i * (uint64_t)dw * (uint64_t)dh, dw, dh);
        if (b->dauer) b->dauer[i] = bb_dauer(c.gif_dauer);
        fuell++;
    }
    browserbild_puffer_frei(arb, as); browserbild_puffer_frei(cv, cs); browserbild_puffer_frei(vor, vs);
    if (!fuell) { browserbild_freigeben(b); *fehler = c.fehler ? c.fehler : "GIF: Dekodierfehler"; return 0; }
    return bb_folge_fertig(b, fuell);
}

struct browser_bild* browserbild_dekodieren(const uint8_t* daten, uint32_t n,
                                            int ziel_w, int ziel_h, int max_w,
                                            const char** fehler) {
    static const char* f_leer;
    if (!fehler) fehler = &f_leer;
    *fehler = 0;

    if (svg_erkennen(daten, n)) return svg_bild(daten, n, ziel_w, ziel_h, max_w, fehler);

    int w = 0, h = 0, fmt = 0;
    if (!bb_masse(daten, n, &w, &h, &fmt, fehler)) return 0;
    if (w < 1 || h < 1) { *fehler = "Ungueltige Bildgroesse"; return 0; }
    if ((uint64_t)w * (uint64_t)h > BROWSERBILD_MAX_PIXEL) { *fehler = "Bild zu gross"; return 0; }
    if (fmt == 5) return bb_webp(daten, n, ziel_w, ziel_h, max_w, fehler);
    if (fmt == 6) return bb_avif(daten, n, ziel_w, ziel_h, max_w, fehler);
    if (fmt == 3) { int gz = bb_gif_zaehlen(daten, n); if (gz > 1) return bb_gif_folge(daten, n, gz, ziel_w, ziel_h, max_w, fehler); }

    /* Arbeitsspeicher grosszuegig nach Format bemessen (siehe bilddec.h, Kopfkommentar). */
    uint64_t px = (uint64_t)w * (uint64_t)h;
    uint64_t arb_bytes = (fmt == 1) ? px * 9 + 65536
                       : (fmt == 2) ? ((uint64_t)w + 32) * ((uint64_t)h + 32) * 5 + 262144
                       : (fmt == 4) ? ((uint64_t)w + 32) * ((uint64_t)h + 32) * 10 + 262144
                                    : px * 4 + 65536;
    uint64_t arb_seiten = 0, voll_seiten = 0;
    uint8_t* arb = (uint8_t*)browserbild_puffer(arb_bytes, &arb_seiten);
    uint32_t* voll = (uint32_t*)browserbild_puffer(px * 4, &voll_seiten);
    if (!arb || !voll) {
        browserbild_puffer_frei(arb, arb_seiten); browserbild_puffer_frei(voll, voll_seiten);
        *fehler = "Zu wenig Speicher fuer das Bild";
        return 0;
    }

    bd_t c; memset(&c, 0, sizeof(c));
    c.d = daten; c.n = n; c.arb = arb; c.arb_n = arb_seiten * PAGE_SIZE; c.ziel = voll; c.ziel_px = px;
    int r = bild_dekodieren(&c);
    browserbild_puffer_frei(arb, arb_seiten);
    if (r) {
        browserbild_puffer_frei(voll, voll_seiten);
        *fehler = c.fehler ? c.fehler : "Dekodierfehler";
        return 0;
    }

    /* Anzeigegroesse: HTML-Attribute, sonst Originalgroesse; nie breiter als die Seite. */
    int dw, dh; bb_anzeige(c.w, c.h, ziel_w, ziel_h, max_w, &dw, &dh);

    struct browser_bild* b = (struct browser_bild*)kmalloc(sizeof(*b));
    uint64_t seiten = 0;
    uint32_t* ausgabe = b ? (uint32_t*)browserbild_puffer((uint64_t)dw * (uint64_t)dh * 4, &seiten) : 0;
    if (!b || !ausgabe) {
        if (b) kfree(b);
        browserbild_puffer_frei(voll, voll_seiten);
        *fehler = "Zu wenig Speicher fuer das Bild";
        return 0;
    }
    bb_skalieren(voll, c.w, c.h, ausgabe, dw, dh);
    browserbild_puffer_frei(voll, voll_seiten);
    memset(b, 0, sizeof(*b));
    b->w = dw; b->h = dh; b->px = ausgabe; b->seiten = seiten;
    return b;
}

/* Wie browserbild_dekodieren(), aber in voller Groesse und MIT Alpha (gerades ARGB, 0xAARRGGBB) -- fuer SVG <image>.
 * Rueckgabe: Seitenpuffer (mit browserbild_puffer_frei(p, *seiten) freigeben) oder 0. */
uint32_t* browserbild_argb(const uint8_t* daten, uint32_t n, int* ow, int* oh, uint64_t* seiten_out, const char** fehler) {
    static const char* f_leer;
    if (!fehler) fehler = &f_leer;
    *fehler = 0;
    int w = 0, h = 0, fmt = 0;
    if (!bb_masse(daten, n, &w, &h, &fmt, fehler)) return 0;
    if (w < 1 || h < 1) { *fehler = "Ungueltige Bildgroesse"; return 0; }
    if ((uint64_t)w * (uint64_t)h > BROWSERBILD_MAX_PIXEL) { *fehler = "Bild zu gross"; return 0; }
    uint64_t px = (uint64_t)w * (uint64_t)h;
    if (fmt == 5) {
        webp_t* wp = webp_neu(daten, n);
        if (!wp) { *fehler = "WebP: beschaedigt oder nicht unterstuetzt"; return 0; }
        uint64_t ws = 0; uint32_t* o = (uint32_t*)browserbild_puffer(px * 4, &ws);
        int ok = o && webp_naechstes(wp, o, 0);
        webp_frei(wp);
        if (!ok) { if (o) browserbild_puffer_frei(o, ws); *fehler = "WebP: Dekodierfehler"; return 0; }
        *ow = w; *oh = h; *seiten_out = ws; return o;
    }
    if (fmt == 6) {
        avif_t* av = avif_neu(daten, n);
        if (!av) { *fehler = avif_fehler()[0] ? avif_fehler() : "AVIF: beschaedigt oder nicht unterstuetzt"; return 0; }
        uint64_t ws = 0; uint32_t* o = (uint32_t*)browserbild_puffer(px * 4, &ws);
        int ok = o && avif_naechstes(av, o, 0);
        avif_frei(av);
        if (!ok) { if (o) browserbild_puffer_frei(o, ws); *fehler = "AVIF: Dekodierfehler"; return 0; }
        *ow = w; *oh = h; *seiten_out = ws; return o;
    }
    uint64_t arb_bytes = (fmt == 1) ? px * 9 + 65536
                       : (fmt == 2) ? ((uint64_t)w + 32) * ((uint64_t)h + 32) * 5 + 262144
                       : (fmt == 4) ? ((uint64_t)w + 32) * ((uint64_t)h + 32) * 10 + 262144
                                    : px * 4 + 65536;
    uint64_t arb_seiten = 0, voll_seiten = 0;
    uint8_t* arb = (uint8_t*)browserbild_puffer(arb_bytes, &arb_seiten);
    uint32_t* voll = (uint32_t*)browserbild_puffer(px * 4, &voll_seiten);
    if (!arb || !voll) { browserbild_puffer_frei(arb, arb_seiten); browserbild_puffer_frei(voll, voll_seiten); *fehler = "Zu wenig Speicher fuer das Bild"; return 0; }
    bd_t c; memset(&c, 0, sizeof(c));
    c.d = daten; c.n = n; c.arb = arb; c.arb_n = arb_seiten * PAGE_SIZE; c.ziel = voll; c.ziel_px = px;
    int r = bild_dekodieren(&c);
    browserbild_puffer_frei(arb, arb_seiten);
    if (r) { browserbild_puffer_frei(voll, voll_seiten); *fehler = c.fehler ? c.fehler : "Dekodierfehler"; return 0; }
    *ow = c.w; *oh = c.h; *seiten_out = voll_seiten;
    return voll;
}

/* SMP-Phase 4 ("Rechenfenster"): wie browserbild_dekodieren(), aber OHNE Kernel-Sperre. Das Dekodieren (PNG/JPEG: Inflate, Huffman, IDCT, Skalieren)
 * rechnet nur auf dem uebergebenen Puffer und einem neu angelegten Bitmap; kmalloc/PMM haben seit Phase 2 eigene Locks. Dadurch laeuft es echt
 * parallel zu Hauptschleife und Syscalls auf anderen Kernen. Nur aus einem Task aufrufen, der die Sperre haelt (Hintergrund-Task); NICHT aus der
 * Hauptschleife. SVG bleibt unter der Sperre (svg.c und der HTML-Parser benutzen statische Puffer, nicht wiederbetretbar). */
struct browser_bild* browserbild_dekodieren_ohne_sperre(const uint8_t* daten, uint32_t n, int ziel_w, int ziel_h, int max_w, const char** fehler) {
    if (svg_erkennen(daten, n)) return browserbild_dekodieren(daten, n, ziel_w, ziel_h, max_w, fehler);
    int lt = kernel_lock_ganz_freigeben();
    struct browser_bild* b = browserbild_dekodieren(daten, n, ziel_w, ziel_h, max_w, fehler);
    kernel_lock_wieder_holen(lt);
    return b;
}

/* Kamerabild (MJPEG): viele Kameras lassen die Huffman-Tabellen weg (DHT) -> die Standardtabellen einfuegen, dann wie ein JPEG dekodieren. */
static int bb_hat_dht(const uint8_t* d, uint32_t n) {
    uint32_t pos = 2;
    while (pos + 4 <= n) {
        if (d[pos] != 0xFF) return 0;
        int m = d[pos + 1];
        if (m == 0xDA) return 0;
        if (m == 0xC4) return 1;
        pos += 2 + ((uint32_t)d[pos + 2] << 8 | d[pos + 3]);
    }
    return 0;
}
static int bb_dht_bauen(uint8_t* o) {
    int p = 4;
    const uint8_t* bits[4] = { bd_std_dc_l_b, bd_std_ac_l_b, bd_std_dc_c_b, bd_std_ac_c_b };
    const uint8_t* val[4] = { bd_std_dc_v, bd_std_ac_l_v, bd_std_dc_v, bd_std_ac_c_v };
    int cls[4] = { 0x00, 0x10, 0x01, 0x11 };
    for (int t = 0; t < 4; t++) {
        o[p++] = (uint8_t)cls[t]; int tot = 0;
        for (int l = 1; l <= 16; l++) { o[p++] = bits[t][l]; tot += bits[t][l]; }
        for (int k = 0; k < tot; k++) o[p++] = val[t][k];
    }
    o[0] = 0xFF; o[1] = 0xC4; o[2] = (uint8_t)((p - 2) >> 8); o[3] = (uint8_t)(p - 2);
    return p;
}
uint32_t* browserbild_mjpeg_argb(const uint8_t* d, uint32_t n, int* w, int* h, uint64_t* seiten, const char** fehler) {
    if (n < 4 || d[0] != 0xFF || d[1] != 0xD8) { if (fehler) *fehler = "Kein JPEG"; return 0; }
    if (bb_hat_dht(d, n)) return browserbild_argb(d, n, w, h, seiten, fehler);
    uint8_t* t = (uint8_t*)kmalloc(n + 1024);
    if (!t) { if (fehler) *fehler = "Zu wenig Speicher"; return 0; }
    t[0] = d[0]; t[1] = d[1];
    int dl = bb_dht_bauen(t + 2);
    memcpy(t + 2 + dl, d + 2, n - 2);
    uint32_t* r = browserbild_argb(t, n + (uint32_t)dl, w, h, seiten, fehler);
    kfree(t);
    return r;
}

struct browser_bild* browserbild_zeiger(const uint8_t* daten, uint32_t n, const char** fehler) {
    static const char* f_leer; if (!fehler) fehler = &f_leer;
    int w = 0, h = 0; uint64_t vs = 0;
    uint32_t* voll = browserbild_argb(daten, n, &w, &h, &vs, fehler);
    if (!voll) return 0;
    int dw = w, dh = h;
    if (dw > 32 || dh > 32) { if (w >= h) { dw = 32; dh = (h * 32 + w / 2) / w; } else { dh = 32; dw = (w * 32 + h / 2) / h; } if (dw < 1) dw = 1; if (dh < 1) dh = 1; }
    struct browser_bild* b = (struct browser_bild*)kmalloc(sizeof(*b));
    uint64_t seiten = 0;
    uint32_t* o = b ? (uint32_t*)browserbild_puffer((uint64_t)dw * (uint64_t)dh * 4, &seiten) : 0;
    if (!b || !o) { if (b) kfree(b); browserbild_puffer_frei(voll, vs); *fehler = "Zu wenig Speicher fuer das Bild"; return 0; }
    for (int y = 0; y < dh; y++) for (int x = 0; x < dw; x++) {   /* Mittelwert ueber den Quellblock (vormultipliziert) */
        int x0 = x * w / dw, x1 = (x + 1) * w / dw, y0 = y * h / dh, y1 = (y + 1) * h / dh; if (x1 <= x0) x1 = x0 + 1; if (y1 <= y0) y1 = y0 + 1;
        uint32_t a = 0, r = 0, g = 0, bl = 0, c = 0;
        for (int yy = y0; yy < y1 && yy < h; yy++) for (int xx = x0; xx < x1 && xx < w; xx++) {
            uint32_t p = voll[(long)yy * w + xx], pa = p >> 24; a += pa; r += ((p >> 16) & 255) * pa; g += ((p >> 8) & 255) * pa; bl += (p & 255) * pa; c++;
        }
        uint32_t oa = c ? a / c : 0; if (a) { r /= a; g /= a; bl /= a; } else r = g = bl = 0;
        o[y * dw + x] = (oa << 24) | (r << 16) | (g << 8) | bl;
    }
    browserbild_puffer_frei(voll, vs);
    memset(b, 0, sizeof *b);
    b->w = dw; b->h = dh; b->px = o; b->seiten = seiten;
    return b;
}
