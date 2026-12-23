/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
#ifndef EBENENKERN_H
#define EBENENKERN_H

/*
 * ebenenkern.h — Rechenkern von "Paint mit Ebenen" (Header-only, reines C, keine Systemaufrufe).
 *
 * Alles, was Pixel, Ebenen und Rueckgaengig betrifft, liegt hier — getrennt von der
 * Oberflaeche (userprog/ebenen.c), damit es auf dem Entwicklungsrechner gegen Referenzwerte
 * getestet werden kann.
 *
 * Pixel: 0xAARRGGBB, NICHT vormultipliziert (straight alpha). Eine Ebene ist w*h Pixel.
 * Der Gesamtspeicher kommt in einem Stueck von aussen (eb_pool_init); Dokument-Speicher wird darin
 * bei eb_doc_neu() neu verteilt: Mischbild, Fuell-Maske, Fuell-Stapel, Zwischenablage,
 * Ebenen-Plaetze und Rueckgaengig-Puffer. Reicht der Speicher nicht fuer die Wunschgroesse,
 * gibt eb_doc_neu() -1 zurueck (kein stilles Verkleinern).
 *
 * Rueckgaengig/Wiederholen: jeder Eintrag haelt die Ebenen-Tabelle VOR der Aenderung (klein) und
 * optional die Pixel EINER Ebene. Rueckgaengig tauscht Zustand <-> Eintrag, Wiederholen ebenso.
 * Geloeschte Ebenen behalten ihren Pixelplatz, solange ein Verlaufseintrag darauf zeigt. Muss
 * trotzdem ein solcher Platz neu belegt werden (alle anderen sind voll), wird der Verlauf geleert.
 */

#include <stdint.h>
#pragma GCC diagnostic ignored "-Wmisleading-indentation"
#pragma GCC diagnostic ignored "-Wunused-function"

#define EB_LMAX 24
#define EB_UMAX 16
#define EB_MAXAREA 1310720u

typedef struct { char name[24]; uint8_t vis, opac, blend; } eb_lp_t;      /* opac 0..100 */
typedef struct { int n, act; int ord[EB_LMAX]; eb_lp_t p[EB_LMAX]; } eb_meta_t;
typedef struct { eb_meta_t m; int slot, buf; } eb_undo_t;

static uint8_t* eb_pool; static uint64_t eb_pool_n, eb_pool_pos;
static int eb_w, eb_h;
static uint32_t* eb_lay[EB_LMAX]; static int eb_nslots;
static uint32_t* eb_ubuf[EB_UMAX]; static int eb_nubuf;
static eb_meta_t eb_m;
static eb_undo_t eb_ust[EB_UMAX], eb_rst[EB_UMAX]; static int eb_nu, eb_nr;
static int eb_ufree[EB_UMAX], eb_nufree;
static uint32_t* eb_comp;           /* Mischbild (mit Alpha) */
static uint8_t* eb_mask;            /* Fuell-Maske w*h */
static uint32_t* eb_fst; static uint32_t eb_fst_cap;
static uint32_t* eb_clip; static int eb_clip_w, eb_clip_h;
static int eb_dx0, eb_dy0, eb_dx1, eb_dy1;   /* Schmutz-Rechteck (x1/y1 exklusiv) */

/* ───────────── Hilfen ───────────── */
static void eb_set(void* d, int v, uint64_t n) { uint8_t* p = (uint8_t*)d; for (uint64_t i = 0; i < n; i++) p[i] = (uint8_t)v; }
static void eb_cpy32(uint32_t* d, const uint32_t* s, uint64_t n) { for (uint64_t i = 0; i < n; i++) d[i] = s[i]; }
static void eb_fill32(uint32_t* d, uint32_t v, uint64_t n) { for (uint64_t i = 0; i < n; i++) d[i] = v; }
static int eb_min(int a, int b) { return a < b ? a : b; }
static int eb_max(int a, int b) { return a > b ? a : b; }
static int eb_abs(int a) { return a < 0 ? -a : a; }
static int eb_slen(const char* s) { int n = 0; while (s[n]) n++; return n; }
static void eb_scopy(char* d, const char* s, int max) { int i = 0; while (s[i] && i < max - 1) { d[i] = s[i]; i++; } d[i] = 0; }

static void eb_pool_init(void* base, uint64_t bytes) { eb_pool = (uint8_t*)base; eb_pool_n = bytes; eb_pool_pos = 0; }
static void* eb_bump(uint64_t n) {
    n = (n + 15) & ~15ULL;
    if (n > eb_pool_n || eb_pool_pos > eb_pool_n - n) return 0;
    void* p = eb_pool + eb_pool_pos; eb_pool_pos += n; return p;
}

static void eb_dirty_reset(void) { eb_dx0 = eb_w; eb_dy0 = eb_h; eb_dx1 = 0; eb_dy1 = 0; }
static void eb_dirty(int x0, int y0, int x1, int y1) {
    if (x0 < 0) x0 = 0; if (y0 < 0) y0 = 0; if (x1 > eb_w) x1 = eb_w; if (y1 > eb_h) y1 = eb_h;
    if (x0 >= x1 || y0 >= y1) return;
    if (x0 < eb_dx0) eb_dx0 = x0; if (y0 < eb_dy0) eb_dy0 = y0;
    if (x1 > eb_dx1) eb_dx1 = x1; if (y1 > eb_dy1) eb_dy1 = y1;
}
static void eb_dirty_alles(void) { eb_dirty(0, 0, eb_w, eb_h); }

/* ───────────── Mischen ───────────── */
/* Modi: 0 Normal, 1 Multiplizieren, 2 Negativ multiplizieren (Aufhellen), 3 Differenz */
#define EB_MODI 4
static const char* const EB_MODUS_NAME[EB_MODI] = { "Normal", "Multipliz.", "Aufhellen", "Differenz" };

static inline int eb_mischk(int mode, int cs, int cb) {
    switch (mode) {
        case 1: return (cs * cb + 127) / 255;
        case 2: return 255 - ((255 - cs) * (255 - cb) + 127) / 255;
        case 3: return cs > cb ? cs - cb : cb - cs;
        default: return cs;
    }
}

/* Quelle s ueber Untergrund b, Deckkraft opac (0..100) */
static inline uint32_t eb_over(uint32_t b, uint32_t s, int opac, int mode) {
    uint32_t sa = (s >> 24) * (uint32_t)opac / 100;
    if (!sa) return b;
    uint32_t ba = b >> 24;
    if (ba == 0) return (sa << 24) | (s & 0xFFFFFFu);
    if (mode == 0 && ba == 255) {
        uint32_t r = (((s >> 16) & 255) * sa + ((b >> 16) & 255) * (255 - sa) + 127) / 255;
        uint32_t g = (((s >> 8) & 255) * sa + ((b >> 8) & 255) * (255 - sa) + 127) / 255;
        uint32_t bl = ((s & 255) * sa + (b & 255) * (255 - sa) + 127) / 255;
        return 0xFF000000u | (r << 16) | (g << 8) | bl;
    }
    uint32_t ao = sa + (ba * (255 - sa) + 127) / 255;
    uint32_t res = ao << 24;
    for (int sh = 16; sh >= 0; sh -= 8) {
        int cs = (int)((s >> sh) & 255), cb = (int)((b >> sh) & 255);
        int cm = eb_mischk(mode, cs, cb);
        int cs2 = ((255 - (int)ba) * cs + (int)ba * cm + 127) / 255;
        uint64_t num = (uint64_t)cs2 * sa * 255 + (uint64_t)cb * ba * (255 - sa);
        uint32_t c = (uint32_t)((num + (uint64_t)ao * 255 / 2) / ((uint64_t)ao * 255));
        if (c > 255) c = 255;
        res |= c << sh;
    }
    return res;
}

static void eb_comp_rect(int x0, int y0, int x1, int y1) {
    if (x0 < 0) x0 = 0; if (y0 < 0) y0 = 0; if (x1 > eb_w) x1 = eb_w; if (y1 > eb_h) y1 = eb_h;
    for (int y = y0; y < y1; y++) {
        uint32_t* row = eb_comp + (uint64_t)y * eb_w;
        for (int x = x0; x < x1; x++) {
            uint32_t px = 0;
            uint64_t idx = (uint64_t)y * eb_w + x;
            for (int i = 0; i < eb_m.n; i++) {
                int s = eb_m.ord[i];
                if (!eb_m.p[s].vis) continue;
                px = eb_over(px, eb_lay[s][idx], eb_m.p[s].opac, eb_m.p[s].blend);
            }
            row[x] = px;
        }
    }
}
/* Schmutz-Rechteck neu mischen und zuruecksetzen; liefert 1, wenn etwas zu tun war */
static int eb_comp_flush(void) {
    if (eb_dx0 >= eb_dx1 || eb_dy0 >= eb_dy1) return 0;
    eb_comp_rect(eb_dx0, eb_dy0, eb_dx1, eb_dy1);
    eb_dirty_reset();
    return 1;
}

/* ───────────── Dokument / Ebenen ───────────── */
static uint32_t* eb_act(void) { return eb_lay[eb_m.ord[eb_m.act]]; }
static eb_lp_t* eb_actp(void) { return &eb_m.p[eb_m.ord[eb_m.act]]; }

static void eb_ustack_leeren(void) {
    eb_nu = eb_nr = 0; eb_nufree = 0;
    for (int i = 0; i < eb_nubuf; i++) eb_ufree[eb_nufree++] = i;
}

static int eb_slot_benutzt_im_verlauf(int s) {
    for (int i = 0; i < eb_nu; i++) {
        if (eb_ust[i].slot == s) return 1;
        for (int k = 0; k < eb_ust[i].m.n; k++) if (eb_ust[i].m.ord[k] == s) return 1;
    }
    for (int i = 0; i < eb_nr; i++) {
        if (eb_rst[i].slot == s) return 1;
        for (int k = 0; k < eb_rst[i].m.n; k++) if (eb_rst[i].m.ord[k] == s) return 1;
    }
    return 0;
}
static int eb_slot_aktuell(int s) { for (int k = 0; k < eb_m.n; k++) if (eb_m.ord[k] == s) return 1; return 0; }

/* Neues Dokument; fuellt die unterste Ebene mit "hg" (0 = transparent). -1 = zu wenig Speicher. */
static int eb_doc_neu(int w, int h, uint32_t hg) {
    if (w < 1 || h < 1 || (uint64_t)w * (uint64_t)h > EB_MAXAREA) return -1;
    eb_pool_pos = 0;
    uint64_t px = (uint64_t)w * h, bpl = px * 4;
    eb_comp = (uint32_t*)eb_bump(bpl);
    eb_mask = (uint8_t*)eb_bump(px);
    eb_fst_cap = 1u << 18; eb_fst = (uint32_t*)eb_bump((uint64_t)eb_fst_cap * 4);
    eb_clip = (uint32_t*)eb_bump(bpl);
    if (!eb_comp || !eb_mask || !eb_fst || !eb_clip) return -1;
    uint64_t rem = eb_pool_n - eb_pool_pos;
    uint64_t ns = rem * 6 / 10 / bpl, nu = rem * 4 / 10 / bpl;
    if (ns > EB_LMAX) ns = EB_LMAX;
    if (nu > EB_UMAX) nu = EB_UMAX;
    if (ns < 2 || nu < 1) return -1;
    eb_w = w; eb_h = h; eb_nslots = (int)ns; eb_nubuf = (int)nu;
    for (int i = 0; i < eb_nslots; i++) { eb_lay[i] = (uint32_t*)eb_bump(bpl); if (!eb_lay[i]) return -1; }
    for (int i = 0; i < eb_nubuf; i++) { eb_ubuf[i] = (uint32_t*)eb_bump(bpl); if (!eb_ubuf[i]) return -1; }
    eb_set(&eb_m, 0, sizeof eb_m);
    eb_fill32(eb_lay[0], hg, px);
    eb_m.n = 1; eb_m.act = 0; eb_m.ord[0] = 0;
    eb_scopy(eb_m.p[0].name, "Hintergrund", 24); eb_m.p[0].vis = 1; eb_m.p[0].opac = 100; eb_m.p[0].blend = 0;
    eb_clip_w = eb_clip_h = 0;
    eb_ustack_leeren();
    eb_dirty_reset(); eb_dirty_alles(); eb_comp_flush();
    return 0;
}

/* Verlaufseintrag loeschen (Puffer freigeben) */
static void eb_u_frei(eb_undo_t* e) { if (e->slot >= 0 && e->buf >= 0) eb_ufree[eb_nufree++] = e->buf; e->slot = -1; e->buf = -1; }
static void eb_u_oldest_drop(void) {
    if (eb_nu <= 0) return;
    eb_u_frei(&eb_ust[0]);
    for (int i = 1; i < eb_nu; i++) eb_ust[i - 1] = eb_ust[i];
    eb_nu--;
}
static void eb_redo_leeren(void) { for (int i = 0; i < eb_nr; i++) eb_u_frei(&eb_rst[i]); eb_nr = 0; }

/* Vor jeder Aenderung aufrufen. slot >= 0: Pixel dieser Ebene mit sichern, -1: nur die Tabelle.
 * Liefert den Pixelpuffer des Eintrags (oder 0). */
static uint32_t* eb_undo_push_s(int slot) {
    eb_redo_leeren();
    while (eb_nu >= EB_UMAX) eb_u_oldest_drop();
    if (slot >= 0) while (eb_nufree == 0 && eb_nu > 0) eb_u_oldest_drop();
    eb_undo_t* e = &eb_ust[eb_nu];
    e->m = eb_m; e->slot = -1; e->buf = -1;
    uint32_t* snap = 0;
    if (slot >= 0 && eb_nufree > 0) {
        e->buf = eb_ufree[--eb_nufree]; e->slot = slot;
        snap = eb_ubuf[e->buf];
        eb_cpy32(snap, eb_lay[slot], (uint64_t)eb_w * eb_h);
    }
    eb_nu++;
    return snap;
}
static uint32_t* eb_undo_push(int mitpix) { return eb_undo_push_s(mitpix ? eb_m.ord[eb_m.act] : -1); }
/* Letzten Push wieder zuruecknehmen (nichts wurde veraendert) */
static void eb_undo_pop(void) {
    if (eb_nu <= 0) return;
    eb_nu--; eb_u_frei(&eb_ust[eb_nu]);
}

static void eb_swap_pix(uint32_t* a, uint32_t* b, uint64_t n) { for (uint64_t i = 0; i < n; i++) { uint32_t t = a[i]; a[i] = b[i]; b[i] = t; } }
static int eb_undo_redo(int redo) {
    eb_undo_t* from = redo ? eb_rst : eb_ust; int* nfrom = redo ? &eb_nr : &eb_nu;
    eb_undo_t* to = redo ? eb_ust : eb_rst;   int* nto = redo ? &eb_nu : &eb_nr;
    if (*nfrom <= 0) return 0;
    eb_undo_t e = from[--(*nfrom)];
    eb_undo_t r; r.m = eb_m; r.slot = e.slot; r.buf = e.buf;
    if (e.slot >= 0 && e.buf >= 0) eb_swap_pix(eb_lay[e.slot], eb_ubuf[e.buf], (uint64_t)eb_w * eb_h);
    eb_m = e.m;
    if (*nto >= EB_UMAX) {                           /* aeltesten verwerfen */
        eb_u_frei(&to[0]);
        for (int i = 1; i < *nto; i++) to[i - 1] = to[i];
        (*nto)--;
    }
    to[(*nto)++] = r;
    eb_dirty_alles();
    return 1;
}

/* freien Pixelplatz suchen; -1 = keiner */
static int eb_slot_suchen(void) {
    for (int s = 0; s < eb_nslots; s++) if (!eb_slot_aktuell(s) && !eb_slot_benutzt_im_verlauf(s)) return s;
    for (int s = 0; s < eb_nslots; s++) if (!eb_slot_aktuell(s)) { eb_ustack_leeren(); return s; }
    return -1;
}
/* 1 = Verlauf musste geleert werden */
static int eb_verlauf_wuerde_geleert(void) {
    for (int s = 0; s < eb_nslots; s++) if (!eb_slot_aktuell(s) && !eb_slot_benutzt_im_verlauf(s)) return 0;
    for (int s = 0; s < eb_nslots; s++) if (!eb_slot_aktuell(s)) return 1;
    return 0;
}

static void eb_name_neu(char* out) {
    int num = 1;
    for (;;) {
        char t[24]; int p = 0;
        const char* pre = "Ebene "; while (*pre) t[p++] = *pre++;
        char d[12]; int l = 0, v = num; while (v) { d[l++] = (char)('0' + v % 10); v /= 10; }
        while (l) t[p++] = d[--l];
        t[p] = 0;
        int frei = 1;
        for (int k = 0; k < eb_m.n; k++) { const char* a = eb_m.p[eb_m.ord[k]].name; int i = 0; while (a[i] && a[i] == t[i]) i++; if (a[i] == 0 && t[i] == 0) frei = 0; }
        if (frei) { eb_scopy(out, t, 24); return; }
        num++;
    }
}

/* Ebene hinzufuegen ueber der aktiven. name 0 = automatisch. -1 = voll */
static int eb_ebene_neu(const char* name, int kopie) {
    if (eb_m.n >= eb_nslots) return -1;
    eb_undo_push(0);
    int s = eb_slot_suchen();
    if (s < 0) { eb_undo_pop(); return -1; }
    uint64_t px = (uint64_t)eb_w * eb_h;
    int quelle = eb_m.ord[eb_m.act];
    if (kopie) eb_cpy32(eb_lay[s], eb_lay[quelle], px); else eb_set(eb_lay[s], 0, px * 4);
    eb_lp_t np;
    if (kopie) np = eb_m.p[quelle]; else { np.vis = 1; np.opac = 100; np.blend = 0; }
    if (name) eb_scopy(np.name, name, 24);
    else if (kopie) { eb_scopy(np.name, eb_m.p[quelle].name, 24); int l = eb_slen(np.name); const char* suf = " Kopie"; if (l + 6 < 24) { for (int i = 0; suf[i]; i++) np.name[l + i] = suf[i]; np.name[l + 6] = 0; } }
    else eb_name_neu(np.name);
    eb_m.p[s] = np;
    for (int i = eb_m.n; i > eb_m.act + 1; i--) eb_m.ord[i] = eb_m.ord[i - 1];
    eb_m.ord[eb_m.act + 1] = s; eb_m.n++; eb_m.act++;
    eb_dirty_alles();
    return s;
}

/* aktive Ebene loeschen (mind. eine bleibt). 0 = ok */
static int eb_ebene_loeschen(void) {
    if (eb_m.n <= 1) return -1;
    eb_undo_push(0);
    for (int i = eb_m.act; i + 1 < eb_m.n; i++) eb_m.ord[i] = eb_m.ord[i + 1];
    eb_m.n--; if (eb_m.act >= eb_m.n) eb_m.act = eb_m.n - 1;
    eb_dirty_alles();
    return 0;
}
/* richtung +1 = nach oben, -1 = nach unten. 0 = ok */
static int eb_ebene_schieben(int richtung) {
    int j = eb_m.act + richtung;
    if (j < 0 || j >= eb_m.n) return -1;
    eb_undo_push(0);
    int t = eb_m.ord[eb_m.act]; eb_m.ord[eb_m.act] = eb_m.ord[j]; eb_m.ord[j] = t;
    eb_m.act = j; eb_dirty_alles();
    return 0;
}
/* Nach unten vereinen: aktive Ebene wird in die darunter gemischt. 0 = ok */
static int eb_ebene_vereinen(void) {
    if (eb_m.act <= 0) return -1;
    int so = eb_m.ord[eb_m.act], su = eb_m.ord[eb_m.act - 1];
    eb_undo_push_s(su);                         /* Tabelle vorher + Pixel der unteren Ebene */
    uint64_t px = (uint64_t)eb_w * eb_h;
    int op = eb_m.p[so].opac, md = eb_m.p[so].blend;
    if (eb_m.p[so].vis) for (uint64_t i = 0; i < px; i++) eb_lay[su][i] = eb_over(eb_lay[su][i], eb_lay[so][i], op, md);
    for (int i = eb_m.act; i + 1 < eb_m.n; i++) eb_m.ord[i] = eb_m.ord[i + 1];
    eb_m.n--; eb_m.act--;
    eb_dirty_alles();
    return 0;
}
/* Eigenschaften (alle mit Verlauf) */
static void eb_prop_sichtbar(int idx) { eb_undo_push(0); eb_m.p[eb_m.ord[idx]].vis ^= 1; eb_dirty_alles(); }
static void eb_prop_deckkraft(int delta) {
    int v = (int)eb_actp()->opac + delta; if (v < 0) v = 0; if (v > 100) v = 100;
    if (v == eb_actp()->opac) return;
    eb_undo_push(0); eb_actp()->opac = (uint8_t)v; eb_dirty_alles();
}
static void eb_prop_modus(void) { eb_undo_push(0); eb_actp()->blend = (uint8_t)((eb_actp()->blend + 1) % EB_MODI); eb_dirty_alles(); }
static void eb_prop_name(const char* n) { eb_undo_push(0); eb_scopy(eb_actp()->name, n, 24); }

/* ───────────── Zeichnen auf eine Ebene ───────────── */
static inline void eb_px_over(uint32_t* L, int x, int y, uint32_t col, int a) {
    if (x < 0 || y < 0 || x >= eb_w || y >= eb_h) return;
    uint32_t* p = &L[(uint64_t)y * eb_w + x];
    uint32_t ca = (col >> 24) * (uint32_t)a / 255;
    *p = eb_over(*p, (ca << 24) | (col & 0xFFFFFFu), 100, 0);
}
static inline void eb_px_radiere(uint32_t* L, int x, int y, int a) {
    if (x < 0 || y < 0 || x >= eb_w || y >= eb_h) return;
    uint32_t* p = &L[(uint64_t)y * eb_w + x];
    uint32_t pa = *p >> 24;
    pa = pa * (uint32_t)(255 - a) / 255;
    *p = (pa << 24) | (*p & 0xFFFFFFu);
}

static float eb_sqrt(float v) { return __builtin_sqrtf(v); }

/* Pinselabdruck. size = Durchmesser 1..64, hart = 1 (Stift) oder weicher Rand (Pinsel), radiere = 1 */
static void eb_stempel(uint32_t* L, int cx, int cy, int size, uint32_t col, int hart, int radiere) {
    int r = size / 2 + 1;
    int s2 = size * size;
    for (int dy = -r; dy <= r; dy++) {
        for (int dx = -r; dx <= r; dx++) {
            int d4 = 4 * (dx * dx + dy * dy);
            if (d4 > s2) continue;
            int a = 255;
            if (!hart && size > 2) {
                float R = (float)size * 0.5f, d = eb_sqrt((float)(dx * dx + dy * dy));
                float inner = R * 0.45f;
                if (d > inner) { a = (int)(255.0f * (R - d) / (R - inner)); if (a < 0) a = 0; if (a > 255) a = 255; }
            }
            if (!a) continue;
            if (radiere) eb_px_radiere(L, cx + dx, cy + dy, a); else eb_px_over(L, cx + dx, cy + dy, col, a);
        }
    }
    eb_dirty(cx - r, cy - r, cx + r + 1, cy + r + 1);
}
/* Strich von (x0,y0) nach (x1,y1) */
static void eb_strich(uint32_t* L, int x0, int y0, int x1, int y1, int size, uint32_t col, int hart, int radiere) {
    int dx = x1 - x0, dy = y1 - y0;
    int dist = eb_max(eb_abs(dx), eb_abs(dy));
    int step = hart ? 1 : eb_max(1, size / 4);
    if (dist == 0) { eb_stempel(L, x0, y0, size, col, hart, radiere); return; }
    int n = dist / step;
    for (int i = 0; i <= n; i++) {
        int t = i * step;
        int x = x0 + (int)(((int64_t)dx * t + (dx >= 0 ? dist / 2 : -dist / 2)) / dist);
        int y = y0 + (int)(((int64_t)dy * t + (dy >= 0 ? dist / 2 : -dist / 2)) / dist);
        eb_stempel(L, x, y, size, col, hart, radiere);
    }
    if (n * step != dist) eb_stempel(L, x1, y1, size, col, hart, radiere);
}
/* gefuelltes Rechteck [x0,x1] x [y0,y1] inklusive */
static void eb_rechteck_f(uint32_t* L, int x0, int y0, int x1, int y1, uint32_t col) {
    if (x0 > x1) { int t = x0; x0 = x1; x1 = t; } if (y0 > y1) { int t = y0; y0 = y1; y1 = t; }
    int a0 = eb_max(x0, 0), b0 = eb_max(y0, 0), a1 = eb_min(x1, eb_w - 1), b1 = eb_min(y1, eb_h - 1);
    for (int y = b0; y <= b1; y++) for (int x = a0; x <= a1; x++) eb_px_over(L, x, y, col, 255);
    eb_dirty(a0, b0, a1 + 1, b1 + 1);
}
static void eb_rechteck_u(uint32_t* L, int x0, int y0, int x1, int y1, int size, uint32_t col) {
    eb_strich(L, x0, y0, x1, y0, size, col, 1, 0); eb_strich(L, x1, y0, x1, y1, size, col, 1, 0);
    eb_strich(L, x1, y1, x0, y1, size, col, 1, 0); eb_strich(L, x0, y1, x0, y0, size, col, 1, 0);
}
/* Ellipse in der Box (x0,y0)-(x1,y1) */
static void eb_ellipse(uint32_t* L, int x0, int y0, int x1, int y1, int size, uint32_t col, int gefuellt) {
    if (x0 > x1) { int t = x0; x0 = x1; x1 = t; } if (y0 > y1) { int t = y0; y0 = y1; y1 = t; }
    float cx = (float)(x0 + x1) * 0.5f, cy = (float)(y0 + y1) * 0.5f;
    if (gefuellt) {
        float a = (float)(x1 - x0) * 0.5f + 0.5f, b = (float)(y1 - y0) * 0.5f + 0.5f;
        for (int y = y0; y <= y1; y++) {
            float t = ((float)y - cy) / b; float q = 1.0f - t * t;
            if (q < 0) continue;
            float w = a * eb_sqrt(q);
            int xa = (int)(cx - w + 0.5f), xb = (int)(cx + w - 0.5f);
            if (xa > xb) { xa = xb = (int)(cx + 0.5f); }
            for (int x = xa; x <= xb; x++) eb_px_over(L, x, y, col, 255);
        }
        eb_dirty(x0, y0, x1 + 1, y1 + 1);
        return;
    }
    float ra = (float)(x1 - x0) * 0.5f, rb = (float)(y1 - y0) * 0.5f;
    int n = 2 * (eb_max(x1 - x0, y1 - y0) + 8); if (n < 24) n = 24; if (n > 2000) n = 2000;
    /* Winkel ohne trigonometrische Bibliothek: Drehung um dw je Schritt (Reihenentwicklung genuegt) */
    float dw = 6.2831853f / (float)n;
    float c = 1.0f - dw * dw * 0.5f + dw * dw * dw * dw / 24.0f, sn = dw - dw * dw * dw / 6.0f + dw * dw * dw * dw * dw / 120.0f;
    float ux = 1.0f, uy = 0.0f;
    int px = 0, py = 0, fx = 0, fy = 0;
    for (int i = 0; i <= n; i++) {
        int X = (int)(cx + ra * ux + 1000000.5f) - 1000000, Y = (int)(cy + rb * uy + 1000000.5f) - 1000000;
        if (i == 0) { fx = px = X; fy = py = Y; }
        else { eb_strich(L, px, py, X, Y, size, col, 1, 0); px = X; py = Y; }
        float nx = ux * c - uy * sn, ny = ux * sn + uy * c; ux = nx; uy = ny;
    }
    eb_strich(L, px, py, fx, fy, size, col, 1, 0);
}

/* Fuellen mit Toleranz (Kanalabstand, 0..255) auf einer Ebene. Rueckgabe: 0 = ok, -1 = Stapel voll, -2 = nichts zu tun */
static int eb_fuellen(uint32_t* L, int sx, int sy, uint32_t col, int tol) {
    if (sx < 0 || sy < 0 || sx >= eb_w || sy >= eb_h) return -2;
    uint32_t zielc = L[(uint64_t)sy * eb_w + sx];
    eb_set(eb_mask, 0, (uint64_t)eb_w * eb_h);
    #define EB_NAH(p) ({ uint32_t q_ = (p); int da_ = eb_abs((int)(q_ >> 24) - (int)(zielc >> 24)), dr_ = eb_abs((int)((q_ >> 16) & 255) - (int)((zielc >> 16) & 255)); \
        int dg_ = eb_abs((int)((q_ >> 8) & 255) - (int)((zielc >> 8) & 255)), db_ = eb_abs((int)(q_ & 255) - (int)(zielc & 255)); \
        (da_ <= tol && dr_ <= tol && dg_ <= tol && db_ <= tol); })
    uint32_t sp = 0;
    eb_fst[sp++] = (uint32_t)sy * eb_w + (uint32_t)sx;
    int minx = sx, maxx = sx, miny = sy, maxy = sy;
    while (sp) {
        uint32_t idx = eb_fst[--sp];
        int y = (int)(idx / eb_w), x = (int)(idx % eb_w);
        if (eb_mask[idx]) continue;
        if (!EB_NAH(L[idx])) continue;
        int xl = x, xr = x;
        while (xl > 0 && !eb_mask[(uint64_t)y * eb_w + xl - 1] && EB_NAH(L[(uint64_t)y * eb_w + xl - 1])) xl--;
        while (xr < eb_w - 1 && !eb_mask[(uint64_t)y * eb_w + xr + 1] && EB_NAH(L[(uint64_t)y * eb_w + xr + 1])) xr++;
        for (int i = xl; i <= xr; i++) eb_mask[(uint64_t)y * eb_w + i] = 1;
        if (xl < minx) minx = xl; if (xr > maxx) maxx = xr; if (y < miny) miny = y; if (y > maxy) maxy = y;
        for (int dy = -1; dy <= 1; dy += 2) {
            int yy = y + dy; if (yy < 0 || yy >= eb_h) continue;
            int in = 0;
            for (int i = xl; i <= xr; i++) {
                uint64_t k = (uint64_t)yy * eb_w + i;
                int ok = !eb_mask[k] && EB_NAH(L[k]);
                if (ok && !in) { if (sp >= eb_fst_cap) return -1; eb_fst[sp++] = (uint32_t)k; }
                in = ok;
            }
        }
    }
    #undef EB_NAH
    for (int y = miny; y <= maxy; y++) for (int x = minx; x <= maxx; x++) {
        uint64_t k = (uint64_t)y * eb_w + x;
        if (eb_mask[k]) L[k] = col;     /* ersetzen, nicht mischen: Fuellfarbe gilt vollstaendig */
    }
    eb_dirty(minx, miny, maxx + 1, maxy + 1);
    return 0;
}

/* ───────────── Filter (aktive Ebene, Rechteck [x0,x1) x [y0,y1)) ───────────── */
enum { EB_F_INVERT, EB_F_GRAU, EB_F_HELLER, EB_F_DUNKLER, EB_F_WEICH, EB_F_SPIEGEL_H, EB_F_SPIEGEL_V };
static inline int eb_cl(int v) { return v < 0 ? 0 : v > 255 ? 255 : v; }
static void eb_filter(uint32_t* L, int kind, int x0, int y0, int x1, int y1, uint32_t* tmp) {
    if (x0 < 0) x0 = 0; if (y0 < 0) y0 = 0; if (x1 > eb_w) x1 = eb_w; if (y1 > eb_h) y1 = eb_h;
    if (x0 >= x1 || y0 >= y1) return;
    if (kind == EB_F_SPIEGEL_H) {
        for (int y = y0; y < y1; y++) for (int x = x0; x < (x0 + x1) / 2; x++) {
            int xr = x0 + x1 - 1 - x; uint32_t t = L[(uint64_t)y * eb_w + x]; L[(uint64_t)y * eb_w + x] = L[(uint64_t)y * eb_w + xr]; L[(uint64_t)y * eb_w + xr] = t;
        }
    } else if (kind == EB_F_SPIEGEL_V) {
        for (int y = y0; y < (y0 + y1) / 2; y++) { int yr = y0 + y1 - 1 - y; for (int x = x0; x < x1; x++) { uint32_t t = L[(uint64_t)y * eb_w + x]; L[(uint64_t)y * eb_w + x] = L[(uint64_t)yr * eb_w + x]; L[(uint64_t)yr * eb_w + x] = t; } }
    } else if (kind == EB_F_WEICH) {
        for (int y = y0; y < y1; y++) for (int x = x0; x < x1; x++) tmp[(uint64_t)y * eb_w + x] = L[(uint64_t)y * eb_w + x];
        for (int y = y0; y < y1; y++) for (int x = x0; x < x1; x++) {
            uint32_t sa = 0, sr = 0, sg = 0, sb = 0, wsum = 0;     /* Farben nach Alpha gewichtet */
            for (int dy = -1; dy <= 1; dy++) for (int dx = -1; dx <= 1; dx++) {
                int xx = x + dx, yy = y + dy;
                if (xx < x0 || xx >= x1 || yy < y0 || yy >= y1) continue;
                uint32_t p = tmp[(uint64_t)yy * eb_w + xx]; uint32_t a = p >> 24;
                sa += a; sr += ((p >> 16) & 255) * a; sg += ((p >> 8) & 255) * a; sb += (p & 255) * a; wsum++;
            }
            uint32_t a = sa / wsum;
            uint32_t r = sa ? sr / sa : 0, g = sa ? sg / sa : 0, b = sa ? sb / sa : 0;
            L[(uint64_t)y * eb_w + x] = (a << 24) | (r << 16) | (g << 8) | b;
        }
    } else {
        for (int y = y0; y < y1; y++) for (int x = x0; x < x1; x++) {
            uint32_t p = L[(uint64_t)y * eb_w + x];
            int a = (int)(p >> 24), r = (int)((p >> 16) & 255), g = (int)((p >> 8) & 255), b = (int)(p & 255);
            switch (kind) {
                case EB_F_INVERT: r = 255 - r; g = 255 - g; b = 255 - b; break;
                case EB_F_GRAU: { int l = (r * 77 + g * 151 + b * 28) >> 8; r = g = b = l; } break;
                case EB_F_HELLER: r = eb_cl(r + 24); g = eb_cl(g + 24); b = eb_cl(b + 24); break;
                case EB_F_DUNKLER: r = eb_cl(r - 24); g = eb_cl(g - 24); b = eb_cl(b - 24); break;
            }
            L[(uint64_t)y * eb_w + x] = ((uint32_t)a << 24) | ((uint32_t)r << 16) | ((uint32_t)g << 8) | (uint32_t)b;
        }
    }
    eb_dirty(x0, y0, x1, y1);
}

/* ───────────── Text (8x16-Font, ganzzahlig skaliert) ───────────── */
/* glyph: 16 Byte je Zeichen, MSB links. Liefert Breite in Pixeln. */
static int eb_text(uint32_t* L, int x, int y, const char* t, int skala, uint32_t col, const uint8_t* (*glyph)(char)) {
    int px = x;
    for (; *t; t++) {
        const uint8_t* g = glyph(*t);
        if (g) for (int row = 0; row < 16; row++) for (int bit = 0; bit < 8; bit++) if (g[row] & (0x80 >> bit))
            for (int sy = 0; sy < skala; sy++) for (int sx = 0; sx < skala; sx++) eb_px_over(L, px + bit * skala + sx, y + row * skala + sy, col, 255);
        px += 8 * skala;
    }
    eb_dirty(x, y, px, y + 16 * skala);
    return px - x;
}

/* ───────────── Auswahl / Zwischenablage ───────────── */
static void eb_kopieren(const uint32_t* L, int x0, int y0, int x1, int y1) {
    if (x0 < 0) x0 = 0; if (y0 < 0) y0 = 0; if (x1 > eb_w) x1 = eb_w; if (y1 > eb_h) y1 = eb_h;
    if (x0 >= x1 || y0 >= y1) { eb_clip_w = eb_clip_h = 0; return; }
    eb_clip_w = x1 - x0; eb_clip_h = y1 - y0;
    for (int y = 0; y < eb_clip_h; y++) for (int x = 0; x < eb_clip_w; x++) eb_clip[(uint64_t)y * eb_clip_w + x] = L[(uint64_t)(y0 + y) * eb_w + x0 + x];
}
static void eb_leeren(uint32_t* L, int x0, int y0, int x1, int y1) {
    if (x0 < 0) x0 = 0; if (y0 < 0) y0 = 0; if (x1 > eb_w) x1 = eb_w; if (y1 > eb_h) y1 = eb_h;
    for (int y = y0; y < y1; y++) for (int x = x0; x < x1; x++) L[(uint64_t)y * eb_w + x] = 0;
    eb_dirty(x0, y0, x1, y1);
}
static void eb_einfuegen(uint32_t* L, int x, int y) {
    for (int j = 0; j < eb_clip_h; j++) for (int i = 0; i < eb_clip_w; i++) {
        int X = x + i, Y = y + j; if (X < 0 || Y < 0 || X >= eb_w || Y >= eb_h) continue;
        uint32_t s = eb_clip[(uint64_t)j * eb_clip_w + i];
        uint32_t* p = &L[(uint64_t)Y * eb_w + X];
        *p = eb_over(*p, s, 100, 0);
    }
    eb_dirty(x, y, x + eb_clip_w, y + eb_clip_h);
}
/* Verschieben aus Schnappschuss: ganze Ebene (sel = 0) oder Auswahl um (dx,dy) */
static void eb_verschieben(uint32_t* L, const uint32_t* snap, int dx, int dy, int hat_sel, int sx0, int sy0, int sx1, int sy1) {
    uint64_t px = (uint64_t)eb_w * eb_h;
    if (!hat_sel) {
        for (int y = 0; y < eb_h; y++) for (int x = 0; x < eb_w; x++) {
            int xs = x - dx, ys = y - dy;
            L[(uint64_t)y * eb_w + x] = (xs < 0 || ys < 0 || xs >= eb_w || ys >= eb_h) ? 0 : snap[(uint64_t)ys * eb_w + xs];
        }
    } else {
        eb_cpy32(L, snap, px);
        if (sx0 < 0) sx0 = 0; if (sy0 < 0) sy0 = 0; if (sx1 > eb_w) sx1 = eb_w; if (sy1 > eb_h) sy1 = eb_h;
        for (int y = sy0; y < sy1; y++) for (int x = sx0; x < sx1; x++) L[(uint64_t)y * eb_w + x] = 0;
        for (int y = sy0; y < sy1; y++) for (int x = sx0; x < sx1; x++) {
            int X = x + dx, Y = y + dy; if (X < 0 || Y < 0 || X >= eb_w || Y >= eb_h) continue;
            uint32_t* p = &L[(uint64_t)Y * eb_w + X];
            *p = eb_over(*p, snap[(uint64_t)y * eb_w + x], 100, 0);
        }
    }
    eb_dirty_alles();
}

/* ───────────── Dateiformat .EBN (RLE) ───────────── */
/*
 * "W95EBN1\0" u32 w, u32 h, u32 n, u32 aktiv; dann je Ebene (unten -> oben):
 *   char name[24]; u8 sichtbar, deckkraft, modus, 0; dann Daten = Folge (u16 Anzahl, u32 Pixel) bis w*h Pixel da sind
 */
static void eb_le32(uint8_t* p, uint32_t v) { p[0] = (uint8_t)v; p[1] = (uint8_t)(v >> 8); p[2] = (uint8_t)(v >> 16); p[3] = (uint8_t)(v >> 24); }
static uint32_t eb_rd32(const uint8_t* p) { return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24); }
static uint64_t eb_rle_enc(const uint32_t* p, uint64_t n, uint8_t* out) {
    uint64_t o = 0, i = 0;
    while (i < n) {
        uint64_t j = i + 1; while (j < n && p[j] == p[i] && j - i < 65535) j++;
        uint32_t c = (uint32_t)(j - i);
        out[o++] = (uint8_t)c; out[o++] = (uint8_t)(c >> 8); eb_le32(out + o, p[i]); o += 4;
        i = j;
    }
    return o;
}
static int eb_rle_dec(const uint8_t* in, uint64_t len, uint32_t* p, uint64_t n) {
    uint64_t o = 0, i = 0;
    while (i + 6 <= len) {
        uint32_t c = (uint32_t)in[i] | ((uint32_t)in[i + 1] << 8); uint32_t v = eb_rd32(in + i + 2); i += 6;
        if (c == 0 || o + c > n) return -1;
        for (uint32_t k = 0; k < c; k++) p[o++] = v;
    }
    return o == n ? 0 : -1;
}

/* wie eb_rle_dec, aber liest nur so viele Laeufe, bis n Pixel da sind; *used = verbrauchte Bytes. 0 = ok */
static int eb_rle_dec2(const uint8_t* in, uint64_t len, uint32_t* p, uint64_t n, uint64_t* used) {
    uint64_t o = 0, i = 0;
    while (o < n) {
        if (i + 6 > len) return -1;
        uint32_t c = (uint32_t)in[i] | ((uint32_t)in[i + 1] << 8); uint32_t v = eb_rd32(in + i + 2); i += 6;
        if (c == 0 || o + c > n) return -1;
        for (uint32_t k = 0; k < c; k++) p[o++] = v;
    }
    *used = i;
    return 0;
}

/* ───────────── Export: BMP und PNG ───────────── */
/* BMP 24 Bit aus dem Mischbild ueber Weiss; Rueckgabe Groesse. out >= 54 + stride*h */
static uint64_t eb_bmp_bauen(uint8_t* out) {
    uint32_t stride = ((uint32_t)eb_w * 3 + 3) & ~3u;
    uint64_t gesamt = 54 + (uint64_t)stride * eb_h;
    eb_set(out, 0, 54);
    out[0] = 'B'; out[1] = 'M'; eb_le32(out + 2, (uint32_t)gesamt); eb_le32(out + 10, 54); eb_le32(out + 14, 40);
    eb_le32(out + 18, (uint32_t)eb_w); eb_le32(out + 22, (uint32_t)eb_h); out[26] = 1; out[28] = 24;
    uint64_t o = 54;
    for (int y = eb_h - 1; y >= 0; y--) {
        for (int x = 0; x < eb_w; x++) {
            uint32_t p = eb_comp[(uint64_t)y * eb_w + x]; uint32_t a = p >> 24;
            uint32_t r = (((p >> 16) & 255) * a + 255 * (255 - a) + 127) / 255, g = (((p >> 8) & 255) * a + 255 * (255 - a) + 127) / 255, b = ((p & 255) * a + 255 * (255 - a) + 127) / 255;
            out[o++] = (uint8_t)b; out[o++] = (uint8_t)g; out[o++] = (uint8_t)r;
        }
        while ((o - 54) % stride) out[o++] = 0;
    }
    return gesamt;
}
static uint32_t eb_crc_tab[256]; static int eb_crc_init;
static uint32_t eb_crc(uint32_t c, const uint8_t* d, uint64_t n) {
    if (!eb_crc_init) { for (uint32_t i = 0; i < 256; i++) { uint32_t v = i; for (int k = 0; k < 8; k++) v = (v & 1) ? 0xEDB88320u ^ (v >> 1) : v >> 1; eb_crc_tab[i] = v; } eb_crc_init = 1; }
    c = ~c; for (uint64_t i = 0; i < n; i++) c = eb_crc_tab[(c ^ d[i]) & 255] ^ (c >> 8); return ~c;
}
static void eb_be32(uint8_t* p, uint32_t v) { p[0] = (uint8_t)(v >> 24); p[1] = (uint8_t)(v >> 16); p[2] = (uint8_t)(v >> 8); p[3] = (uint8_t)v; }
/* Groesse der PNG-Datei (unkomprimiert, "stored"-Bloecke) */
static uint64_t eb_png_groesse(void) {
    uint64_t raw = ((uint64_t)eb_w * 4 + 1) * eb_h;
    uint64_t bloecke = (raw + 65534) / 65535;
    return 8 + 25 + (12 + 2 + raw + bloecke * 5 + 4) + 12;
}
/* PNG RGBA 8 Bit aus dem Mischbild (mit Alpha). out >= eb_png_groesse(). Rueckgabe Groesse. */
static uint64_t eb_png_bauen(uint8_t* out) {
    static const uint8_t sig[8] = { 137, 80, 78, 71, 13, 10, 26, 10 };
    uint64_t o = 0;
    for (int i = 0; i < 8; i++) out[o++] = sig[i];
    /* IHDR */
    eb_be32(out + o, 13); o += 4;
    uint64_t c0 = o; out[o++] = 'I'; out[o++] = 'H'; out[o++] = 'D'; out[o++] = 'R';
    eb_be32(out + o, (uint32_t)eb_w); o += 4; eb_be32(out + o, (uint32_t)eb_h); o += 4;
    out[o++] = 8; out[o++] = 6; out[o++] = 0; out[o++] = 0; out[o++] = 0;
    eb_be32(out + o, eb_crc(0, out + c0, o - c0)); o += 4;
    /* IDAT */
    uint64_t raw = ((uint64_t)eb_w * 4 + 1) * eb_h;
    uint64_t bloecke = (raw + 65534) / 65535;
    uint32_t idat_len = (uint32_t)(2 + raw + bloecke * 5 + 4);
    eb_be32(out + o, idat_len); o += 4;
    uint64_t c1 = o; out[o++] = 'I'; out[o++] = 'D'; out[o++] = 'A'; out[o++] = 'T';
    out[o++] = 0x78; out[o++] = 0x01;
    uint32_t a1 = 1, a2 = 0;
    uint64_t rest = raw, rowlen = (uint64_t)eb_w * 4 + 1;
    uint64_t y = 0, xb = 0;                     /* aktuelle Zeile / Byte in der Zeile */
    for (;;) {
        uint32_t n = rest > 65535 ? 65535 : (uint32_t)rest;
        out[o++] = rest <= 65535 ? 1 : 0;
        out[o++] = (uint8_t)n; out[o++] = (uint8_t)(n >> 8); out[o++] = (uint8_t)~n; out[o++] = (uint8_t)(~n >> 8);
        for (uint32_t i = 0; i < n; i++) {
            uint8_t b;
            if (xb == 0) b = 0;
            else { uint32_t px = eb_comp[y * eb_w + (xb - 1) / 4]; int k = (int)((xb - 1) & 3); b = k == 0 ? (uint8_t)(px >> 16) : k == 1 ? (uint8_t)(px >> 8) : k == 2 ? (uint8_t)px : (uint8_t)(px >> 24); }
            out[o++] = b; a1 += b; if (a1 >= 65521u) a1 -= 65521u; a2 += a1; if (a2 >= 65521u) a2 -= 65521u;
            if (++xb == rowlen) { xb = 0; y++; }
        }
        rest -= n;
        if (rest == 0) break;
    }
    eb_be32(out + o, (a2 << 16) | a1); o += 4;
    eb_be32(out + o, eb_crc(0, out + c1, o - c1)); o += 4;
    /* IEND */
    eb_be32(out + o, 0); o += 4;
    uint64_t c2 = o; out[o++] = 'I'; out[o++] = 'E'; out[o++] = 'N'; out[o++] = 'D';
    eb_be32(out + o, eb_crc(0, out + c2, 4)); o += 4;
    return o;
}

#endif
