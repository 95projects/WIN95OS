/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
/*
 * dashkern.h — Spielkern fuer "Block Dash" (header-only, ohne OS-Abhaengigkeit, am PC getestet).
 *
 * Ein Wuerfel laeuft automatisch nach rechts, der Spieler springt ueber Stacheln, Bloecke und Gruben.
 * Alles ganzzahlig (Festkomma 1/256 Pixel), die Schrittzeit ist fest (50 Schritte/s) -> deterministisch.
 * Deshalb kann der Rechner am PC (tools/dash_test.c) fuer jedes Level beweisen, dass es zu schaffen ist.
 *
 * Welt: Raster DK_R Zeilen x DK_WMAX Spalten, Kachel DK_T Pixel.
 *   Zeile 0 = Decke, Zeile DK_R-1 = Boden (beide durchgehend fest; Gruben = fehlende Bodenkacheln).
 *   Zeichen: ' ' leer  '#' fest  '^' Stachel nach oben  'v' Stachel nach unten
 *            'p' Sprungpad (Zeile R-2: Boden-Pad, Zeile 1: Decken-Pad)
 *            'G' Portal "Schwerkraft umdrehen"  'N' Portal "Schwerkraft normal" (Spaltenband, steht in Zeile 1)
 * Schwerkraft umgedreht: der Wuerfel steht an der Decke; alle Muster sind dort gespiegelt.
 */
#ifndef DASHKERN_H
#define DASHKERN_H
#include <stdint.h>

#define DK_R     10
#define DK_T     24
#define DK_WMAX  420
#define DK_PW    22              /* Wuerfel-Hitbox */
#define DK_PH    22
#define DK_G     148             /* Schwerkraft  (1/256 Pixel pro Schritt^2) */
#define DK_V0    2022            /* Sprunggeschwindigkeit */
#define DK_VPAD  2900            /* Pad-Absprung */
#define DK_VMAX  2800            /* Fallgeschwindigkeit begrenzt */
#define DK_TOL   4               /* So viele Pixel darf die Kante hoeher liegen: wird "hochgeschoben" statt Absturz */
#define DK_START_X (12 * DK_T)   /* der Wuerfel startet vor der ersten Spalte mit Inhalt */

typedef struct {
    char g[DK_R][DK_WMAX + 1];
    int w;                       /* Spalten */
    int speed;                   /* 1/256 Pixel pro Schritt */
    int name;
} dk_level_t;

typedef struct {
    int32_t x, y, vy;            /* linke obere Ecke der Hitbox, 1/256 Pixel */
    int8_t inv, grounded;
    int8_t pad_cd;
    int32_t luft;                /* Schritte in der Luft (fuer die Drehung) */
} dk_state_t;

/* ───────── Zufall ───────── */
static uint32_t dk_rs = 2463534242u;
static uint32_t dk_rnd(void) { dk_rs ^= dk_rs << 13; dk_rs ^= dk_rs >> 17; dk_rs ^= dk_rs << 5; return dk_rs; }
static void dk_seed(uint32_t s) { dk_rs = s ? s : 1; for (int i = 0; i < 8; i++) dk_rnd(); }
static int dk_zuf(int a, int b) { return a + (int)(dk_rnd() % (uint32_t)(b - a + 1)); }   /* a..b */

/* ───────── Zugriff ───────── */
static inline char dk_zelle(const dk_level_t* L, int r, int c) {
    if (r < 0 || r >= DK_R) return ' ';
    if (c < 0 || c >= L->w) return (r == 0 || r == DK_R - 1) ? '#' : ' ';
    return L->g[r][c];
}

static void dk_start(const dk_level_t* L, dk_state_t* s) {
    (void)L;
    s->x = DK_START_X * 256;
    s->y = ((DK_R - 1) * DK_T - DK_PH) * 256;
    s->vy = 0; s->inv = 0; s->grounded = 1; s->pad_cd = 0; s->luft = 0;
}

static inline int dk_fl(int32_t q) { return (int)(q >> 8); }

/* Ueberlappt die Hitbox (Q8) ein festes Feld? Liefert 1 und die Kachelzeile/-spalte des "tiefsten" Treffers. */
static int dk_fest_treffer(const dk_level_t* L, int32_t x, int32_t y, int* zr) {
    int c0 = dk_fl(x) / DK_T, c1 = dk_fl(x + DK_PW * 256 - 1) / DK_T;
    int r0 = dk_fl(y) / DK_T, r1 = dk_fl(y + DK_PH * 256 - 1) / DK_T;
    if (dk_fl(y) < 0) r0 = -1;
    for (int r = r0; r <= r1; r++)
        for (int c = c0; c <= c1; c++)
            if (dk_zelle(L, r, c) == '#' || (r < 0) || (r >= DK_R)) { if (zr) *zr = r; return 1; }
    return 0;
}

/* Gefaehrliche Stachel/Pad-Treffer */
static int dk_stachel(const dk_level_t* L, int32_t x, int32_t y) {
    int px0 = dk_fl(x), px1 = dk_fl(x + DK_PW * 256 - 1) + 1;
    int py0 = dk_fl(y), py1 = dk_fl(y + DK_PH * 256 - 1) + 1;
    int c0 = px0 / DK_T, c1 = (px1 - 1) / DK_T, r0 = py0 / DK_T, r1 = (py1 - 1) / DK_T;
    if (py0 < 0) r0 = 0;
    for (int r = r0; r <= r1; r++)
        for (int c = c0; c <= c1; c++) {
            char z = dk_zelle(L, r, c);
            if (z == '^') {
                int bx0 = c * DK_T + 7, bx1 = c * DK_T + 17, by0 = (r + 1) * DK_T - 14, by1 = (r + 1) * DK_T;
                if (px1 > bx0 && px0 < bx1 && py1 > by0 && py0 < by1) return 1;
            } else if (z == 'v') {
                int bx0 = c * DK_T + 7, bx1 = c * DK_T + 17, by0 = r * DK_T, by1 = r * DK_T + 14;
                if (px1 > bx0 && px0 < bx1 && py1 > by0 && py0 < by1) return 1;
            }
        }
    return 0;
}

static int dk_pad_treffer(const dk_level_t* L, int32_t x, int32_t y, int* richtung) {
    int px0 = dk_fl(x), px1 = dk_fl(x + DK_PW * 256 - 1) + 1;
    int py0 = dk_fl(y), py1 = dk_fl(y + DK_PH * 256 - 1) + 1;
    int c0 = px0 / DK_T, c1 = (px1 - 1) / DK_T, r0 = py0 / DK_T, r1 = (py1 - 1) / DK_T;
    if (py0 < 0) r0 = 0;
    for (int r = r0; r <= r1; r++)
        for (int c = c0; c <= c1; c++)
            if (dk_zelle(L, r, c) == 'p') {
                int by0, by1;
                if (r == 1) { by0 = r * DK_T; by1 = r * DK_T + 8; *richtung = 1; }
                else { by0 = (r + 1) * DK_T - 8; by1 = (r + 1) * DK_T; *richtung = -1; }
                if (px1 > c * DK_T && px0 < (c + 1) * DK_T && py1 > by0 && py0 < by1) return 1;
            }
    return 0;
}

/* Ein Schritt. jump = 1: Sprung gewuenscht (beim Aufsetzen sofort wieder, wenn gehalten).
 * Rueckgabe: 0 weiter, 1 abgestuerzt, 2 Ziel erreicht. */
static int dk_schritt(const dk_level_t* L, dk_state_t* s, int jump) {
    int g = s->inv ? -1 : 1;
    if (s->pad_cd > 0) s->pad_cd--;
    if (jump && s->grounded) { s->vy = -g * DK_V0; s->grounded = 0; }
    s->vy += g * DK_G;
    if (s->vy > DK_VMAX) s->vy = DK_VMAX;
    if (s->vy < -DK_VMAX) s->vy = -DK_VMAX;

    /* waagerecht */
    s->x += L->speed;
    int zr = 0;
    if (dk_fest_treffer(L, s->x, s->y, &zr)) {
        /* Kante nur knapp hoeher als der Fuss? Dann hochschieben statt abstuerzen. */
        int pen;
        if (g > 0) pen = dk_fl(s->y + DK_PH * 256) - zr * DK_T;
        else pen = (zr + 1) * DK_T - dk_fl(s->y);
        if (pen > 0 && pen <= DK_TOL) {
            if (g > 0) s->y = (int32_t)(zr * DK_T - DK_PH) * 256; else s->y = (int32_t)((zr + 1) * DK_T) * 256;
            s->vy = 0; s->grounded = 1;
            if (dk_fest_treffer(L, s->x, s->y, 0)) return 1;
        } else return 1;
    }

    /* senkrecht */
    s->y += s->vy;
    s->grounded = 0;
    if (dk_fest_treffer(L, s->x, s->y, &zr)) {
        if ((s->vy > 0 && g > 0) || (s->vy < 0 && g < 0)) {          /* in Richtung Boden: landen */
            if (g > 0) s->y = (int32_t)(zr * DK_T - DK_PH) * 256; else s->y = (int32_t)((zr + 1) * DK_T) * 256;
            s->vy = 0; s->grounded = 1;
            if (dk_fest_treffer(L, s->x, s->y, 0)) return 1;
        } else return 1;                                              /* von unten/oben gegen einen Block */
    }
    if (s->grounded) s->luft = 0; else s->luft++;

    /* ausserhalb der Welt (Grube) */
    int top = dk_fl(s->y), bot = dk_fl(s->y + DK_PH * 256);
    if (bot > DK_R * DK_T + 30 || top < -30) return 1;

    if (dk_stachel(L, s->x, s->y)) return 1;

    int richt = 0;
    if (s->pad_cd == 0 && dk_pad_treffer(L, s->x, s->y, &richt)) {
        s->vy = richt * DK_VPAD; s->grounded = 0; s->pad_cd = 8;
    }

    /* Portale: Spaltenband */
    int cm = dk_fl(s->x + (DK_PW / 2) * 256) / DK_T;
    char pz = dk_zelle(L, 1, cm);
    if (pz == 'G' && !s->inv) { s->inv = 1; s->vy = 0; s->grounded = 0; }
    else if (pz == 'N' && s->inv) { s->inv = 0; s->vy = 0; s->grounded = 0; }

    if (dk_fl(s->x) >= L->w * DK_T) return 2;
    return 0;
}

/* ───────── Messung: wie weit/hoch springt der Wuerfel? ───────── */
static void dk_messen(int speed, int* luft_schritte, int* weite_px, int* hoehe_px, int pad, int* pad_weite_px, int* pad_hoehe_px) {
    static dk_level_t L;
    for (int r = 0; r < DK_R; r++) for (int c = 0; c < DK_WMAX; c++) L.g[r][c] = (r == 0 || r == DK_R - 1) ? '#' : ' ';
    L.w = 100; L.speed = speed;
    dk_state_t s; dk_start(&L, &s);
    dk_schritt(&L, &s, 0);
    int x0 = dk_fl(s.x), y0 = dk_fl(s.y), n = 0, hoch = 0;
    int j = 1;
    for (n = 0; n < 400; n++) {
        dk_schritt(&L, &s, j); j = 0;
        if (y0 - dk_fl(s.y) > hoch) hoch = y0 - dk_fl(s.y);
        if (s.grounded) break;
    }
    *luft_schritte = n; *weite_px = dk_fl(s.x) - x0; *hoehe_px = hoch;
    (void)pad;
    /* Pad: Pad in die Spalte direkt vor dem Wuerfel setzen */
    L.g[DK_R - 2][DK_START_X / DK_T + 2] = 'p';
    dk_start(&L, &s);
    x0 = dk_fl(s.x); hoch = 0;
    int gestartet = 0;
    for (n = 0; n < 400; n++) {
        dk_schritt(&L, &s, 0);
        if (y0 - dk_fl(s.y) > hoch) hoch = y0 - dk_fl(s.y);
        if (!s.grounded) gestartet = 1;
        if (gestartet && s.grounded) break;
    }
    *pad_weite_px = dk_fl(s.x) - x0; *pad_hoehe_px = hoch;
}

/* ───────── Level-Erzeuger ─────────
 * Muster werden aus Sicht des "Bodens" gebaut (k = Kacheln ueber dem Boden); bei umgedrehter Schwerkraft
 * spiegelt put() sie an die Decke. */
typedef struct { dk_level_t* L; int o; int speed; int lj; int lp; } dk_gen_t;      /* lj/lp: Sprungweite / Pad-Weite in Spalten (aufgerundet) */

static void dk_put(dk_gen_t* G, int k, int c, char z) {
    if (c < 0 || c >= DK_WMAX) return;
    int r = G->o ? 1 + k : DK_R - 2 - k;
    if (r < 1 || r > DK_R - 2) return;
    if (G->o) { if (z == '^') z = 'v'; }
    G->L->g[r][c] = z;
}
static void dk_grube(dk_gen_t* G, int c, int n) {
    int r = G->o ? 0 : DK_R - 1;
    for (int i = 0; i < n; i++) if (c + i < DK_WMAX) G->L->g[r][c + i] = ' ';
}

static int dk_seg_stachel(dk_gen_t* G, int c, int n) { for (int i = 0; i < n; i++) dk_put(G, 0, c + i, '^'); return n; }
static int dk_seg_block(dk_gen_t* G, int c, int h, int w, int stachel_am_ende) {
    for (int i = 0; i < w; i++) for (int k = 0; k < h; k++) dk_put(G, k, c + i, '#');
    if (stachel_am_ende) dk_put(G, 0, c + w + 1, '^');
    return w + (stachel_am_ende ? 2 : 0);
}
static int dk_seg_treppe(dk_gen_t* G, int c, int stufen, int breite) {
    int x = c;
    for (int s = 1; s <= stufen; s++) { for (int i = 0; i < breite; i++) for (int k = 0; k < s; k++) dk_put(G, k, x + i, '#'); x += breite; }
    return x - c;
}
static int dk_seg_grube(dk_gen_t* G, int c, int n) { dk_grube(G, c, n); return n; }
static int dk_seg_insel(dk_gen_t* G, int c, int a, int ins, int b) {
    dk_grube(G, c, a); dk_grube(G, c + a + ins, b); return a + ins + b;
}
static int dk_seg_pad(dk_gen_t* G, int c, int abstand, int stachel_n) {
    dk_put(G, 0, c, 'p');
    for (int i = 0; i < stachel_n; i++) dk_put(G, 0, c + abstand + i, '^');
    return abstand + stachel_n;
}
static int dk_seg_pad_turm(dk_gen_t* G, int c, int abstand, int h, int w) {
    dk_put(G, 0, c, 'p');
    for (int i = 0; i < w; i++) for (int k = 0; k < h; k++) dk_put(G, k, c + abstand + i, '#');
    return abstand + w;
}
/* Block-Plattform mit Stachel oben: aufspringen, dann ueber den Stachel */
static int dk_seg_plattform(dk_gen_t* G, int c, int w) {
    for (int i = 0; i < w; i++) dk_put(G, 0, c + i, '#');
    dk_put(G, 1, c + w / 2, '^');
    return w;
}

typedef struct { int speed; int laenge; uint32_t seed; int stufe; int portale; int dreier; } dk_spec_t;

/* Die ausgelieferten Level. Die Startwerte (seed) wurden mit tools/dash_test.c ausgesucht: jedes Level ist auch
 * dann zu schaffen, wenn man nur alle 6 Schritte (120 ms) entscheidet. */
static const dk_spec_t DK_SPECS[3] = {
    {  896, 170,  7919u, 0, 0, 0 },     /* Erste Schritte */
    { 1000, 230,  7920u, 1, 1, 0 },     /* Zickzack */
    { 1130, 280, 47516u, 2, 1, 1 },     /* Turbo-Tour */
};

/* Flache Strecke, auf der nichts steht (Boden + Decke vorhanden) */
static void dk_basis(dk_level_t* L, int w, int speed) {
    L->w = w; L->speed = speed;
    for (int r = 0; r < DK_R; r++) {
        for (int c = 0; c < DK_WMAX; c++) L->g[r][c] = (r == 0 || r == DK_R - 1) ? '#' : ' ';
        L->g[r][DK_WMAX] = 0;
    }
}

static void dk_erzeugen(dk_level_t* L, const dk_spec_t* sp) {
    dk_basis(L, sp->laenge, sp->speed);
    dk_seed(sp->seed);
    int lj, lj_px, hoehe, lp_px, lphoehe, luft;
    dk_messen(sp->speed, &luft, &lj_px, &hoehe, 1, &lp_px, &lphoehe);
    dk_gen_t G; G.L = L; G.o = 0; G.speed = sp->speed;
    lj = (lj_px + DK_T - 1) / DK_T; G.lj = lj; G.lp = (lp_px + DK_T - 1) / DK_T;
    int c = 14;
    int inv_bis = -1;          /* in einem umgedrehten Abschnitt bis zu dieser Spalte */
    int naechstes_portal = sp->portale ? dk_zuf(30, 50) : 100000;
    while (c < sp->laenge - 16) {
        int gap_min = lj - 1; if (gap_min < 3) gap_min = 3;
        /* Portal? */
        if (!G.o && c >= naechstes_portal && c < sp->laenge - 60) {
            int len = dk_zuf(26, 40);
            L->g[1][c + 3] = 'G';
            G.o = 1; inv_bis = c + 3 + len;
            c += 9;
            naechstes_portal = c + len + dk_zuf(40, 60);
            continue;
        }
        if (G.o && c >= inv_bis) {
            L->g[1][c + 3] = 'N';
            G.o = 0;
            c += 9;
            continue;
        }
        int art = dk_zuf(0, 99);
        int st = sp->stufe;
        int breite = 1;
        if (art < 30) breite = dk_seg_stachel(&G, c, (sp->dreier && dk_zuf(0, 99) < 25 && !G.o) ? 3 : dk_zuf(1, 2));
        else if (art < 45) breite = dk_seg_block(&G, c, dk_zuf(1, 2), dk_zuf(1, 3), st >= 2 && dk_zuf(0, 99) < 40);
        else if (art < 58) breite = dk_seg_treppe(&G, c, dk_zuf(2, 2 + (st >= 2 ? 1 : 0)), dk_zuf(2, 3));
        else if (art < 70) { if (!G.o || st >= 2) breite = dk_seg_grube(&G, c, dk_zuf(2, lj > 4 ? 3 : 2)); else breite = dk_seg_stachel(&G, c, 2); }
        else if (art < 78 && st >= 1) breite = dk_seg_insel(&G, c, 2, dk_zuf(1, 2), 2);
        else if (art < 88 && st >= 1 && !G.o) { int sn = dk_zuf(3, (G.lp > 7 ? 5 : 4)); breite = dk_seg_pad(&G, c, 3, sn); }
        else if (art < 94 && st >= 1 && !G.o) breite = dk_seg_pad_turm(&G, c, 3, 3, dk_zuf(2, 3));
        else if (st >= 2) breite = dk_seg_plattform(&G, c, dk_zuf(4, 5));
        else breite = dk_seg_stachel(&G, c, 1);
        c += breite + gap_min + dk_zuf(0, 4 - st);
    }
    /* Ziellinie: freie Strecke bis zum Ende; Boden/Decke durchgehend ausser den schon gesetzten Gruben davor */
    if (G.o) { L->g[1][c + 3] = 'N'; G.o = 0; }
}

#endif
