/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
/* blockdash.c — Block Dash fuer Win95OS: ein Rhythmus-Springspiel.
 * Der Wuerfel laeuft von allein nach rechts; Leertaste / Pfeil hoch / W / Mausklick (gehalten = immer wieder)
 * = springen. Ueber Stacheln, Bloecke und Gruben, Pads schleudern nach oben, Portale drehen die Schwerkraft um.
 * Drei Level, Uebungsmodus mit Checkpoints, Rekord (hoechster Fortschritt in %) je Level.
 * Spielregeln/Physik: userlib/dashkern.h (am PC geprueft, siehe tools/dash_test.c). Gezeichnet wird in einen
 * Zwischenpuffer, der mit EINEM Aufruf ins Fenster kopiert wird. */
#include "spiel.h"
#include "leiste.h"
#include "dashkern.h"
#include "spielton.h"

#define BB 480                       /* Spielflaeche (Pixel) */
#define BHH (DK_R * DK_T)            /* 240 */
#define KLIENT_B BB
#define PX 96                        /* Bildschirmspalte des Wuerfels */

enum { M_MENU, M_PLAY, M_TOT, M_WIN };

static int win, LH;
static uint32_t* vp;
static dk_level_t L;
static dk_state_t st;
static int modus = M_MENU, lv = 0, sel = 0, pause_an = 0, uebung = 0;
static int versuche = 1, steps = 0, jump_buf = 0, maus_spiel = 0, tot_timer = 0, win_timer = 0;
static int best[3];
static int dirty = 1;
static int ang16 = 0;                /* Drehwinkel, 1/16 von 1/256 Umdrehung */
static int rahmen = 0;               /* Animationszaehler */

#define CPMAX 16
static dk_state_t cp[CPMAX];
static int cpn = 0, letzter_cp = 0;

typedef struct { int x, y, vx, vy, leben; uint32_t farbe; } tl_t;
#define NTL 48
static tl_t tl[NTL];

typedef struct { uint32_t himmel_o, himmel_u, block, block_h, block_d, spike, spike_d, boden, boden_h, akzent, ferne; } theme_t;
static const theme_t TH[3] = {
    { 0x1B2E6B, 0x3A8DDE, 0x2D5BD0, 0x6F95F0, 0x1A367F, 0xEAF2FF, 0x1A2B55, 0x142458, 0x4F7BE0, 0xFFE14A, 0x2B4C99 },
    { 0x3B1260, 0xC04AA0, 0x8E3FD0, 0xC48AF5, 0x4A1F78, 0xFFF0FF, 0x3A1050, 0x2A0F45, 0xB070E8, 0x6CFFEA, 0x7A2A9A },
    { 0x4A0A0A, 0xE06A1A, 0xD0452A, 0xFF8F6F, 0x7A1E10, 0xFFF4E0, 0x4A1008, 0x3A0C08, 0xFF7A4A, 0x7CFF5A, 0x8F2A1A },
};
static const char* NAMEN[3] = { "Erste Schritte", "Zickzack", "Turbo-Tour" };
static const char* HI_NAME[3] = { "DASH1", "DASH2", "DASH3" };

/* ───────── Zwischenpuffer-Zeichnen ───────── */
static inline void pxl(int x, int y, uint32_t c) { if ((unsigned)x < BB && (unsigned)y < BHH) vp[y * BB + x] = c; }
static void rect(int x, int y, int w, int h, uint32_t c) {
    if (x < 0) { w += x; x = 0; }
    if (y < 0) { h += y; y = 0; }
    if (x + w > BB) w = BB - x;
    if (y + h > BHH) h = BHH - y;
    if (w <= 0 || h <= 0) return;
    for (int j = 0; j < h; j++) { uint32_t* z = vp + (y + j) * BB + x; for (int i = 0; i < w; i++) z[i] = c; }
}
static uint32_t mix(uint32_t a, uint32_t b, int t, int n) {      /* a nach b, t von n */
    int r = (int)((a >> 16) & 255) + ((int)((b >> 16) & 255) - (int)((a >> 16) & 255)) * t / n;
    int g = (int)((a >> 8) & 255) + ((int)((b >> 8) & 255) - (int)((a >> 8) & 255)) * t / n;
    int bl = (int)(a & 255) + ((int)(b & 255) - (int)(a & 255)) * t / n;
    return rgb(r, g, bl);
}

static const int16_t SIN65[65] = { 0,6,13,19,25,31,38,44,50,56,62,68,74,80,86,92,98,104,109,115,121,126,132,137,142,147,152,157,162,167,172,177,181,185,190,194,198,202,206,209,213,216,220,223,226,229,231,234,237,239,241,243,245,247,248,250,251,252,253,254,255,255,256,256,256 };
static int sin8(int a) {
    a &= 255;
    if (a <= 64) return SIN65[a];
    if (a <= 128) return SIN65[128 - a];
    if (a <= 192) return -SIN65[a - 128];
    return -SIN65[256 - a];
}
static int cos8(int a) { return sin8(a + 64); }
static int fdiv_(int a, int b) { int q = a / b; if ((a % b) != 0 && ((a < 0) != (b < 0))) q--; return q; }
static int cdiv_(int a, int b) { return -fdiv_(-a, b); }
/* a*dx in [lo,hi] -> schneidet [*x0,*x1]; 0 = leer */
static int schr(int a, int lo, int hi, int* x0, int* x1) {
    if (a == 0) return lo <= 0 && 0 <= hi;
    int l, h;
    if (a > 0) { l = cdiv_(lo, a); h = fdiv_(hi, a); } else { l = cdiv_(-hi, -a); h = fdiv_(-lo, -a); }
    if (l > *x0) *x0 = l;
    if (h < *x1) *x1 = h;
    return *x0 <= *x1;
}
/* gedrehtes Quadrat (Halbkante hh) um (cx,cy), Winkel ang (0..255 = volle Umdrehung) */
static void quadrat_dreh(int cx, int cy, int hh, int ang, uint32_t col) {
    int c = cos8(ang), s = sin8(ang);
    int rr = hh * 3 / 2 + 1;
    for (int dy = -rr; dy <= rr; dy++) {
        int x0 = -hh * 2, x1 = hh * 2;
        if (!schr(c, -hh * 256 - dy * s, hh * 256 - dy * s, &x0, &x1)) continue;
        if (!schr(-s, -hh * 256 - dy * c, hh * 256 - dy * c, &x0, &x1)) continue;
        rect(cx + x0, cy + dy, x1 - x0 + 1, 1, col);
    }
}

/* Grosse Buchstaben (5x7) */
static const char* GLYPH(char ch) {
    switch (ch) {
    case 'A': return "01110""10001""10001""11111""10001""10001""10001";
    case 'B': return "11110""10001""10001""11110""10001""10001""11110";
    case 'C': return "01110""10001""10000""10000""10000""10001""01110";
    case 'D': return "11110""10001""10001""10001""10001""10001""11110";
    case 'E': return "11111""10000""10000""11110""10000""10000""11111";
    case 'F': return "11111""10000""10000""11110""10000""10000""10000";
    case 'G': return "01110""10001""10000""10111""10001""10001""01111";
    case 'H': return "10001""10001""10001""11111""10001""10001""10001";
    case 'K': return "10001""10010""10100""11000""10100""10010""10001";
    case 'L': return "10000""10000""10000""10000""10000""10000""11111";
    case 'O': return "01110""10001""10001""10001""10001""10001""01110";
    case 'P': return "11110""10001""10001""11110""10000""10000""10000";
    case 'S': return "01111""10000""10000""01110""00001""00001""11110";
    case 'T': return "11111""00100""00100""00100""00100""00100""00100";
    case 'U': return "10001""10001""10001""10001""10001""10001""01110";
    case '!': return "00100""00100""00100""00100""00100""00000""00100";
    }
    return 0;
}
static void gross_text(int cx, int y, const char* t, int sk, uint32_t farbe, uint32_t schatten) {
    int n = 0; while (t[n]) n++;
    int x0 = cx - (n * 6 * sk - sk) / 2;
    for (int pass = 0; pass < 2; pass++) {
        int off = pass == 0 ? sk : 0; uint32_t col = pass == 0 ? schatten : farbe;
        for (int i = 0; i < n; i++) {
            const char* g = GLYPH(t[i]);
            if (!g) continue;
            for (int r = 0; r < 7; r++) for (int cc = 0; cc < 5; cc++)
                if (g[r * 5 + cc] == '1') rect(x0 + i * 6 * sk + cc * sk + off, y + r * sk + off, sk, sk, col);
        }
    }
}

/* ───────── Partikel ───────── */
static void tl_neu(int x, int y, int vx, int vy, int leben, uint32_t f) {
    for (int i = 0; i < NTL; i++) if (tl[i].leben <= 0) { tl[i].x = x; tl[i].y = y; tl[i].vx = vx; tl[i].vy = vy; tl[i].leben = leben; tl[i].farbe = f; return; }
}
static void tl_schritt(void) {
    for (int i = 0; i < NTL; i++) if (tl[i].leben > 0) {
        tl[i].x += tl[i].vx; tl[i].y += tl[i].vy; tl[i].vy += 6; tl[i].leben--;      /* Koordinaten in 1/16 Pixel */
    }
}

static int cam(void) { return dk_fl(st.x) - PX; }

/* ───────── Spielablauf ───────── */
static int prozent(void) {
    int lang = L.w * DK_T - DK_START_X;
    int pos = dk_fl(st.x) - DK_START_X;
    if (pos < 0) pos = 0;
    int p = (int)((int64_t)pos * 100 / lang);
    return p > 100 ? 100 : p;
}

static void rekord_pruefen(void) {
    if (uebung) return;
    int p = prozent();
    if (p > best[lv]) { best[lv] = p; sp_hi_speichern(HI_NAME[lv], p); }
}

static void respawn(void) {
    if (uebung && cpn > 0) st = cp[cpn - 1]; else dk_start(&L, &st);
    steps = 0; letzter_cp = 0; jump_buf = 0; maus_spiel = 0; ang16 = 0; modus = M_PLAY;
}

static void level_starten(int n) {
    lv = n; sel = n;
    dk_erzeugen(&L, &DK_SPECS[n]);
    cpn = 0; versuche = 1; pause_an = 0;
    for (int i = 0; i < NTL; i++) tl[i].leben = 0;
    dk_start(&L, &st);
    steps = 0; letzter_cp = 0; jump_buf = 0; maus_spiel = 0; ang16 = 0; modus = M_PLAY;
    dirty = 1;
}

static void cp_setzen(void) {
    if (!uebung || modus != M_PLAY) return;
    if (cpn >= CPMAX) { for (int i = 1; i < CPMAX; i++) cp[i - 1] = cp[i]; cpn = CPMAX - 1; }
    cp[cpn++] = st; letzter_cp = steps;
}

static void abgestuerzt(void) {
    rekord_pruefen();
    modus = M_TOT; tot_timer = 38; versuche++;
    int cx = (dk_fl(st.x) + 11) * 16, cy = (dk_fl(st.y) + 11) * 16;
    const theme_t* t = &TH[lv];
    for (int i = 0; i < 26; i++) {
        int vx = (int)(sp_zufall() % 90) - 40, vy = (int)(sp_zufall() % 100) - 80;
        tl_neu(cx, cy, vx, vy, 30 + (int)(sp_zufall() % 14), (i & 1) ? t->akzent : mix(t->akzent, 0x000000, 1, 3));
    }
}

static void geschafft(void) {
    modus = M_WIN; win_timer = 0;
    st_spielen(ST_GEWONNEN);
    if (!uebung) { best[lv] = 100; sp_hi_speichern(HI_NAME[lv], 100); }
}

static void sim_schritt(void) {
    rahmen++;
    if (ang16 > 100000 || ang16 < -100000) ang16 %= 4096;
    if (modus == M_PLAY) {
        int held = maus_spiel && mouse_left_held();
        if (maus_spiel && !held) maus_spiel = 0;
        int want = jump_buf > 0 || held;
        if (jump_buf > 0) jump_buf--;
        int war_am_boden = st.grounded;
        int r = dk_schritt(&L, &st, want);
        if (war_am_boden && !st.grounded && want && r == 0) st_spielen(ST_KLICK);   /* abgesprungen */
        steps++;
        /* Drehung: in der Luft ein Viertel pro Sprung, am Boden zum naechsten Vielfachen von 90 Grad */
        int richt = st.inv ? -1 : 1;
        if (!st.grounded) ang16 += richt * 40;
        else {
            int basis = 1024 * 1000;
            int ziel = ((ang16 + basis + 512) / 1024) * 1024 - basis;            /* naechstes Vielfaches von 64 Einheiten (= 90 Grad) */
            int d = ziel - ang16;
            if (d > 90) d = 90;
            if (d < -90) d = -90;
            ang16 += d;
        }
        if (st.grounded && (rahmen % 3) == 0) {
            int cx = (dk_fl(st.x)) * 16, cy = (st.inv ? dk_fl(st.y) : dk_fl(st.y) + DK_PH) * 16;
            tl_neu(cx, cy, -20, st.inv ? 6 : -6, 12, TH[lv].akzent);
        }
        if (uebung && st.grounded && steps - letzter_cp >= 100) cp_setzen();
        if (r == 1) { st_spielen(ST_EXPLOSION); abgestuerzt(); }
        else if (r == 2) geschafft();
    } else if (modus == M_TOT) {
        if (--tot_timer <= 0) respawn();
    } else if (modus == M_WIN) {
        win_timer++;
        if ((win_timer % 6) == 0) {
            int cx = (cam() + 100 + (int)(sp_zufall() % 280)) * 16, cy = (40 + (int)(sp_zufall() % 90)) * 16;
            uint32_t f = (sp_zufall() & 1) ? TH[lv].akzent : 0xFFFFFF;
            for (int i = 0; i < 10; i++) tl_neu(cx, cy, (int)(sp_zufall() % 80) - 40, (int)(sp_zufall() % 80) - 60, 24, f);
        }
    }
    tl_schritt();
}

/* ───────── Zeichnen ───────── */

static void spike_zeichnen(int sx, int sy_basis, int nach_oben, const theme_t* t) {
    /* Dreieck: Basis 20 breit, Hoehe 20; sy_basis = Y der Grundlinie */
    for (int i = 0; i < 20; i++) {
        int halb = (20 - i) / 2;                 /* Halbbreite in dieser Reihe */
        int y = nach_oben ? sy_basis - 1 - i : sy_basis + i;
        int x0 = sx + 12 - halb - (halb == 0 ? 0 : 0);
        rect(x0, y, halb * 2 + 1, 1, t->spike);
        pxl(x0, y, t->spike_d); pxl(x0 + halb * 2, y, t->spike_d);
    }
    if (nach_oben) rect(sx + 2, sy_basis - 1, 21, 1, t->spike_d); else rect(sx + 2, sy_basis, 21, 1, t->spike_d);
}

static void block_zeichnen(int x, int y, const theme_t* t) {
    rect(x, y, DK_T, DK_T, t->block);
    rect(x, y, DK_T, 2, t->block_h); rect(x, y, 2, DK_T, t->block_h);
    rect(x, y + DK_T - 2, DK_T, 2, t->block_d); rect(x + DK_T - 2, y, 2, DK_T, t->block_d);
    rect(x + 7, y + 7, DK_T - 14, DK_T - 14, t->block_d);
    rect(x + 8, y + 8, DK_T - 16, DK_T - 16, t->block_h);
}

static void welt_zeichnen(int cx0) {
    const theme_t* t = &TH[lv];
    for (int y = 0; y < BHH; y++) rect(0, y, BB, 1, mix(t->himmel_o, t->himmel_u, y, BHH));
    /* ferne Stadt: zwei Ebenen mit Parallaxe */
    for (int ebene = 0; ebene < 2; ebene++) {
        int teiler = ebene ? 2 : 4, breite = ebene ? 52 : 70;
        uint32_t f = ebene ? mix(t->ferne, 0x000000, 1, 4) : t->ferne;
        int basis = cx0 / teiler;
        for (int i = basis / breite - 1; i <= (basis + BB) / breite + 1; i++) {
            int h = 40 + (int)(((uint32_t)(i * 2654435761u + ebene * 97) >> 12) % (ebene ? 70 : 90));
            rect(i * breite - basis + 4, BHH - DK_T - h, breite - 10, h, f);
        }
    }
    int c0 = cx0 / DK_T, c1 = (cx0 + BB) / DK_T + 1;
    /* Boden und Decke */
    for (int c = c0; c <= c1; c++) {
        int x = c * DK_T - cx0;
        if (dk_zelle(&L, DK_R - 1, c) == '#') {
            rect(x, (DK_R - 1) * DK_T, DK_T, DK_T, t->boden);
            rect(x, (DK_R - 1) * DK_T, DK_T, 3, t->boden_h);
            rect(x + 10, (DK_R - 1) * DK_T + 10, 4, 4, t->block_d);
        }
        if (dk_zelle(&L, 0, c) == '#') {
            rect(x, 0, DK_T, DK_T, t->boden);
            rect(x, DK_T - 3, DK_T, 3, t->boden_h);
        }
    }
    for (int c = c0; c <= c1; c++) {
        int x = c * DK_T - cx0;
        for (int r = 1; r < DK_R - 1; r++) {
            char z = dk_zelle(&L, r, c);
            int y = r * DK_T;
            if (z == '#') block_zeichnen(x, y, t);
            else if (z == '^') spike_zeichnen(x, y + DK_T, 1, t);
            else if (z == 'v') spike_zeichnen(x, y, 0, t);
            else if (z == 'p') {
                int oben = (r == 1);
                int py = oben ? y : y + DK_T - 7;
                rect(x + 2, py, DK_T - 4, 7, 0xFFD020);
                rect(x + 2, oben ? py + 5 : py, DK_T - 4, 2, 0xFFF080);
                rect(x + 6, oben ? py + 1 : py + 3, DK_T - 12, 3, 0xFF8800);
            } else if (z == 'G' || z == 'N') {
                uint32_t a = (z == 'G') ? 0xFF40D0 : 0x40E0FF, b = (z == 'G') ? 0x802070 : 0x1070A0;
                for (int yy = DK_T; yy < (DK_R - 1) * DK_T; yy += 8) {
                    int ph = ((yy + rahmen * 2) / 8) & 1;
                    rect(x + 9, yy, 6, 8, ph ? a : b);
                }
                rect(x + 7, DK_T, 2, (DK_R - 2) * DK_T, a); rect(x + 15, DK_T, 2, (DK_R - 2) * DK_T, a);
            }
        }
    }
    /* Ziellinie */
    {
        int x = L.w * DK_T - cx0;
        if (x > -16 && x < BB) {
            for (int yy = DK_T; yy < (DK_R - 1) * DK_T; yy += 8)
                for (int k = 0; k < 2; k++) rect(x + k * 8, yy, 8, 8, (((yy / 8) + k) & 1) ? 0xFFFFFF : 0x101010);
        }
    }
    /* Checkpoints (Uebung) */
    if (uebung) for (int i = 0; i < cpn; i++) {
        int x = dk_fl(cp[i].x) - cx0 + 11, y = cp[i].inv ? DK_T + 6 : (DK_R - 1) * DK_T - 6;
        for (int d = 0; d < 6; d++) { rect(x - d, y - 6 + d, d * 2 + 1, 1, 0x40FF60); rect(x - d, y + 6 - d, d * 2 + 1, 1, 0x40FF60); }
    }
}

static void wuerfel_zeichnen(int cx0) {
    const theme_t* t = &TH[lv];
    int cx = dk_fl(st.x) - cx0 + 11, cy = dk_fl(st.y) + 11;
    int ang = (ang16 / 16) & 255;
    quadrat_dreh(cx, cy, 12, ang, 0x101010);
    quadrat_dreh(cx, cy, 10, ang, t->akzent);
    quadrat_dreh(cx, cy, 5, ang, mix(t->akzent, 0x000000, 1, 3));
    int c = cos8(ang), s = sin8(ang);
    for (int e = -1; e <= 1; e += 2) {
        int lx = e * 5, ly = -3;
        int ex = (lx * c - ly * s) / 256, ey = (lx * s + ly * c) / 256;
        rect(cx + ex - 2, cy + ey - 2, 4, 4, 0xFFFFFF);
        rect(cx + ex - 1, cy + ey - 1, 2, 2, 0x000000);
    }
}

static void teilchen_zeichnen(int cx0) {
    for (int i = 0; i < NTL; i++) if (tl[i].leben > 0) {
        int x = tl[i].x / 16 - cx0, y = tl[i].y / 16;          /* Weltkoordinaten (1/16 Pixel) -> Bildschirm */
        int sz = tl[i].leben > 14 ? 5 : (tl[i].leben > 6 ? 3 : 2);
        rect(x, y, sz, sz, tl[i].farbe);
    }
}

static void menue_zeichnen(void) {
    const theme_t* t = &TH[sel];
    for (int y = 0; y < BHH; y++) rect(0, y, BB, 1, mix(t->himmel_o, t->himmel_u, y, BHH));
    for (int i = 0; i < BB / DK_T + 2; i++) {
        int x = i * DK_T - (rahmen * 2) % DK_T;
        rect(x, (DK_R - 1) * DK_T, DK_T, DK_T, t->boden); rect(x, (DK_R - 1) * DK_T, DK_T, 3, t->boden_h);
    }
    gross_text(BB / 2, 12, "BLOCK DASH", 5, t->akzent, t->block_d);
    for (int i = 0; i < 3; i++) {
        int y = 66 + i * 34;
        uint32_t f = (i == sel) ? t->block_h : t->block_d;
        rect(90, y, 300, 28, 0x101010);
        rect(92, y + 2, 296, 24, f);
        if (i == sel) rect(92, y + 2, 296, 3, 0xFFFFFF);
    }
    /* huepfender Wuerfel neben der Auswahl */
    int hup = (rahmen % 40); hup = hup < 20 ? hup : 40 - hup;
    quadrat_dreh(60, 66 + sel * 34 + 14 - hup / 2, 10, ((rahmen * 3) & 255) / 64 * 64, t->akzent);
}

static void spielbild_zeichnen(void) {
    int cx0 = cam();
    welt_zeichnen(cx0);
    if (modus != M_TOT) wuerfel_zeichnen(cx0);
    teilchen_zeichnen(cx0);
    /* Fortschrittsbalken */
    {
        int p = prozent();
        rect(150, 5, 250, 8, 0x101010);
        rect(151, 6, 248, 6, 0x404060);
        rect(151, 6, 248 * p / 100, 6, TH[lv].akzent);
    }
    if (modus == M_TOT) { rect(0, 0, BB, 3, 0xFF2020); rect(0, BHH - 3, BB, 3, 0xFF2020); }
}

static void text_u(int x, int y, const char* s, uint32_t f) { gfx_draw_text(win, x, LH + y, s, f); }
static void text_mitte(int cx, int y, const char* s, uint32_t f) { sp_mitte(win, cx, LH + y, s, f); }

static int an_pause(void) { return pause_an; }
static int an_uebung(void) { return uebung; }
static int an_lv1(void) { return modus != M_MENU && lv == 0; }
static int an_lv2(void) { return modus != M_MENU && lv == 1; }
static int an_lv3(void) { return modus != M_MENU && lv == 2; }
static int ak_check(void) { return uebung && modus == M_PLAY; }
static int ak_zurueck(void) { return uebung && cpn > 0; }
static int ak_pause(void) { return modus == M_PLAY; }

static const lk_t K[] = {
    { "Neu", 'n', 0, 0, 0 }, { "Pause", 'p', 0, an_pause, ak_pause }, { "Menue", 'm', 0, 0, 0 },
    LK_TRENNER,
    { "Lv1", '1', 0, an_lv1, 0 }, { "Lv2", '2', 0, an_lv2, 0 }, { "Lv3", '3', 0, an_lv3, 0 },
    LK_TRENNER,
    { "Uebung", 'u', 0, an_uebung, 0 }, { "Check", 'c', 0, 0, ak_check }, { "Zurueck", 'x', 0, 0, ak_zurueck },
    LK_TRENNER,
    { "Sprung", ' ', 0, 0, 0 },
    LK_TRENNER, ST_LEISTE,
};

static void zeichnen(void) {
    if (modus == M_MENU) menue_zeichnen(); else spielbild_zeichnen();
    if (modus == M_WIN) {
        gross_text(BB / 2, 70, "GESCHAFFT!", 5, TH[lv].akzent, 0x101010);
    } else if (pause_an && modus == M_PLAY) {
        gross_text(BB / 2, 90, "PAUSE", 6, 0xFFFFFF, 0x101010);
    }
    gfx_blit(win, 0, LH, BB, BHH, vp);
    /* Text darueber */
    if (modus == M_MENU) {
        for (int i = 0; i < 3; i++) {
            char z[64]; int p = 0;
            z[p++] = (char)('1' + i); z[p++] = ' '; z[p++] = ' ';
            for (int k = 0; NAMEN[i][k]; k++) z[p++] = NAMEN[i][k];
            z[p] = 0;
            text_u(100, 66 + i * 34 + 6, z, COLOR_WHITE);
            char r[24]; int q = 0; const char* a = "Rekord "; while (*a) r[q++] = *a++;
            q += sp_zahl(r + q, best[i]); r[q++] = '%'; r[q] = 0;
            text_u(390 - 8 * q - 6, 66 + i * 34 + 6, r, best[i] >= 100 ? COLOR_YELLOW : COLOR_WHITE);
        }
        text_mitte(BB / 2, 178, "Pfeil hoch/runter: Level waehlen   Leertaste: Start", COLOR_WHITE);
        text_mitte(BB / 2, 194, "Springen: Leertaste, Pfeil hoch, W oder Maustaste (halten)", COLOR_WHITE);
        text_mitte(BB / 2, 210, "Uebung (U): Checkpoints setzen mit C, entfernen mit X", COLOR_WHITE);
    } else {
        char z[40]; int p = 0;
        p += sp_zahl(z + p, prozent()); z[p++] = '%'; z[p] = 0;
        text_u(408, 3, z, COLOR_WHITE);
        char a[40]; int q = 0; const char* v = "Versuch "; while (*v) a[q++] = *v++;
        q += sp_zahl(a + q, versuche); a[q] = 0;
        int sx = (DK_START_X + 30) - cam();
        if (sx > -120 && sx < BB) text_u(sx, 44, a, COLOR_WHITE);
        if (uebung) {
            char u[40]; int w2 = 0; const char* s0 = "UEBUNG  Check: "; while (*s0) u[w2++] = *s0++;
            w2 += sp_zahl(u + w2, cpn); u[w2] = 0;
            text_u(4, 3, u, 0x80FF80);
        } else { char r[30]; int w2 = 0; const char* s0 = "Rekord "; while (*s0) r[w2++] = *s0++; w2 += sp_zahl(r + w2, best[lv]); r[w2++] = '%'; r[w2] = 0; text_u(4, 3, r, COLOR_WHITE); }
        if (modus == M_WIN) {
            char s[60]; int w2 = 0; const char* s0 = uebung ? "Uebung geschafft  -  Versuche: " : "Versuche: "; while (*s0) s[w2++] = *s0++;
            w2 += sp_zahl(s + w2, versuche); s[w2] = 0;
            text_mitte(BB / 2, 128, s, COLOR_WHITE);
            text_mitte(BB / 2, 148, "Leertaste oder N: weiter", COLOR_WHITE);
        }
    }
    leiste_zeichnen(win, K, LK_N(K), KLIENT_B);
}

/* ───────── Eingabe ───────── */
static void springen(void) {
    if (modus == M_MENU) { level_starten(sel); return; }
    if (modus == M_WIN) { modus = M_MENU; return; }
    if (modus == M_PLAY && !pause_an) jump_buf = 6;
}

static void taste(int c, int m) {
    (void)m;
    if (st_taste(c)) { dirty = 1; return; }
    if (c >= 'A' && c <= 'Z') c += 32;
    if (c == ' ' || c == 'w' || c == 13 || c == 10 || (c == KEY_HOCH && modus != M_MENU)) { springen(); dirty = 1; return; }
    if (modus == M_MENU) {
        if (c == KEY_HOCH) { sel = (sel + 2) % 3; dirty = 1; return; }
        if (c == KEY_RUNTER || c == 's') { sel = (sel + 1) % 3; dirty = 1; return; }
    }
    if (c >= '1' && c <= '3') { level_starten(c - '1'); dirty = 1; return; }
    if (c == 'n') { if (modus == M_MENU) level_starten(sel); else level_starten(lv); dirty = 1; return; }
    if (c == 'p') { if (modus == M_PLAY) { pause_an = !pause_an; dirty = 1; } return; }
    if (c == 'm' || c == 27) { rekord_pruefen(); modus = M_MENU; sel = lv; pause_an = 0; dirty = 1; return; }
    if (c == 'u') { uebung = !uebung; if (modus != M_MENU) level_starten(lv); dirty = 1; return; }
    if (c == 'c') { if (uebung && modus == M_PLAY) { cp_setzen(); dirty = 1; } return; }
    if (c == 'x') { if (uebung && cpn > 0) { cpn--; dirty = 1; } return; }
}

static void klick(int x, int y) {
    if (y < LH) { int c, m; if (leiste_klick(K, LK_N(K), KLIENT_B, x, y, &c, &m)) taste(c, m); return; }
    y -= LH;
    if (modus == M_MENU) {
        for (int i = 0; i < 3; i++) if (x >= 90 && x < 390 && y >= 66 + i * 34 && y < 66 + i * 34 + 28) { level_starten(i); dirty = 1; return; }
        return;
    }
    if (modus == M_WIN) { modus = M_MENU; dirty = 1; return; }
    if (modus == M_PLAY && !pause_an) { jump_buf = 6; maus_spiel = 1; }
}

void _start(void) {
    LH = leiste_hoehe(K, LK_N(K), KLIENT_B);
    win = win_create("Block Dash", 80, 20, KLIENT_B + 6, LH + BHH + 24);
    if (win < 0) sys_exit();
    vp = (uint32_t*)sys_alloc(((uint64_t)BB * BHH * 4 + 4095) / 4096);
    if (!vp) sys_exit();
    sp_seed();
    for (int i = 0; i < 3; i++) best[i] = sp_hi_laden(HI_NAME[i]);
    sel = 0; lv = 0;
    uint64_t next = sys_get_ticks();
    struct event e;
    int laeuft = 1;
    while (laeuft) {
        while (evt_poll(&e)) {
            if (e.type == EVT_CLOSE) laeuft = 0;
            else if (e.type == EVT_REDRAW) dirty = 1;
            else if (e.type == EVT_KEY) taste(e.param1, e.param2);
            else if (e.type == EVT_CLICK) klick(e.param1, e.param2);
        }
        uint64_t jetzt = sys_get_ticks();
        if (pause_an) next = jetzt;
        int n = 0;
        while (jetzt >= next && n < 4) { sim_schritt(); next += 2; n++; dirty = 1; }
        if (jetzt > next + 20) next = jetzt;
        if (dirty) { zeichnen(); dirty = 0; }
        sys_sleep(6);
    }
    rekord_pruefen();
    win_destroy(win);
    sys_exit();
}
