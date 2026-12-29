/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
#include "spieleingabe.h"
#include "cursor.h"
#include "framebuffer.h"
#include "string.h"

/*
 * Mauszeiger als Software-Sprite. Jede Form hat Groesse, Hotspot (der Punkt, auf den es ankommt) und Pixel:
 * 0 = durchsichtig, 1 = schwarz, 2 = weiss. Der Standardpfeil steht als Tabelle da; die uebrigen Formen werden beim Start aus
 * einfachen Linien/Dreiecken erzeugt und bekommen automatisch einen weissen Rand (wie die Zeiger von Windows 95/98).
 * Die Zeigergroesse (Faktor 1..16) vergroessert jede Form gleich, auch den Hotspot.
 */

#define CM 32                       /* groesstes Raster einer Form */
struct fbmp { int w, h, hx, hy; uint8_t px[CM * CM]; const uint32_t* argb; };
static struct fbmp formen[CURSOR_ANZ + 1];   /* letzter Platz: Arbeitsform beim Zusammensetzen */
static int gebaut = 0;

static const char* const pfeil[19] = {
    "X...........", "XX..........", "XoX.........", "XooX........", "XoooX.......", "XooooX......", "XoooooX.....", "XooooooX....",
    "XoooooooX...", "XooooooooX..", "XoooooooooX.", "XooooooXXXXX", "XoooXooX....", "XooX.XooX...", "XoX..XooX...", "XX....XooX..",
    "X.....XooX..", ".......XoX..", "........XX..",
};
static const char* const hand[16] = {
    "....XX.........", "...XooX........", "...XooX........", "...XooX........", "...XooXXX......", "...XooXooXXX...", ".XXXooXooXooXX.", "XooXooooooooooX",
    "XoooooooooooooX", ".XooooooooooooX", "..XoooooooooooX", "..XoooooooooooX", "...XooooooooooX", "...XoooooooooX.", "....XooooooooX.", "....XXXXXXXXXX.",
};

static void leer(struct fbmp* f, int w, int h, int hx, int hy) { memset(f, 0, sizeof *f); f->argb = 0; f->w = w; f->h = h; f->hx = hx; f->hy = hy; }
static void pt(struct fbmp* f, int x, int y) { if (x >= 0 && y >= 0 && x < f->w && y < f->h) f->px[y * f->w + x] = 1; }
static void weiss(struct fbmp* f, int x, int y) { if (x >= 0 && y >= 0 && x < f->w && y < f->h) f->px[y * f->w + x] = 2; }
static void zeilen(struct fbmp* f, const char* const* r, int n, int ox, int oy) {
    for (int y = 0; y < n; y++) for (int x = 0; r[y][x]; x++) { char c = r[y][x]; if (c == 'X') pt(f, ox + x, oy + y); else if (c == 'o') weiss(f, ox + x, oy + y); }
}
/* Weisser Rand um alles Schwarze */
static void rand_weiss(struct fbmp* f) {
    uint8_t n[CM * CM]; memcpy(n, f->px, sizeof n);
    for (int y = 0; y < f->h; y++) for (int x = 0; x < f->w; x++) {
        if (f->px[y * f->w + x]) continue;
        for (int dy = -1; dy <= 1; dy++) for (int dx = -1; dx <= 1; dx++) {
            int xx = x + dx, yy = y + dy;
            if (xx >= 0 && yy >= 0 && xx < f->w && yy < f->h && f->px[yy * f->w + xx] == 1) n[y * f->w + x] = 2;
        }
    }
    memcpy(f->px, n, sizeof n);
}
static void stempel(struct fbmp* d, const struct fbmp* s, int ox, int oy) {
    for (int y = 0; y < s->h; y++) for (int x = 0; x < s->w; x++) {
        uint8_t v = s->px[y * s->w + x]; int xx = ox + x, yy = oy + y;
        if (v && xx >= 0 && yy >= 0 && xx < d->w && yy < d->h) d->px[yy * d->w + xx] = v;
    }
}
static int iabs(int a) { return a < 0 ? -a : a; }

/* Pfeilspitze: Spitze (x,y), Richtung 0 oben, 1 rechts, 2 unten, 3 links, Tiefe t */
static void spitze(struct fbmp* f, int x, int y, int rich, int t) {
    for (int r = 0; r < t; r++) for (int q = -r; q <= r; q++) {
        if (rich == 0) pt(f, x + q, y + r); else if (rich == 2) pt(f, x + q, y - r);
        else if (rich == 3) pt(f, x + r, y + q); else pt(f, x - r, y + q);
    }
}
static void sanduhr(struct fbmp* f, int ox, int oy, int bw, int bh) {
    int half = (bw - 1) / 2, mid = (bh - 1) / 2, c = ox + half;
    for (int x = 0; x < bw; x++) { pt(f, ox + x, oy); pt(f, ox + x, oy + bh - 1); }
    for (int r = 1; r < bh - 1; r++) {
        int dist = r <= mid ? mid - r : r - (bh - 1 - mid); if (dist < 0) dist = 0;
        int hw = mid > 1 ? half * dist / (mid - 1) : 0; if (hw > half) hw = half;
        int sand = r <= 2 || r >= bh - 3;
        for (int x = -hw; x <= hw; x++) { if (x == -hw || x == hw) pt(f, c + x, oy + r); else if (sand) pt(f, c + x, oy + r); else weiss(f, c + x, oy + r); }
    }
}

static void bauen(void) {
    if (gebaut) return; gebaut = 1;
    struct fbmp* f; struct fbmp* t = &formen[CURSOR_ANZ];
    f = &formen[CURSOR_PFEIL]; leer(f, 12, 19, 0, 0); zeilen(f, pfeil, 19, 0, 0);

    f = &formen[CURSOR_GROESSE_H]; leer(f, 21, 11, 10, 5);
    for (int x = 4; x <= 16; x++) pt(f, 1 + x, 5); spitze(f, 2, 5, 3, 4); spitze(f, 18, 5, 1, 4); rand_weiss(f);
    f = &formen[CURSOR_GROESSE_V]; leer(f, 11, 21, 5, 10);
    for (int y = 4; y <= 16; y++) pt(f, 5, 1 + y); spitze(f, 5, 2, 0, 4); spitze(f, 5, 18, 2, 4); rand_weiss(f);
    f = &formen[CURSOR_GROESSE_NWSE]; leer(f, 17, 17, 8, 8);
    for (int i = 3; i <= 11; i++) pt(f, 1 + i, 1 + i);
    for (int x = 0; x < 5; x++) for (int y = 0; x + y <= 4; y++) { pt(f, 1 + x, 1 + y); pt(f, 15 - x, 15 - y); }
    rand_weiss(f);
    f = &formen[CURSOR_GROESSE_NESW]; leer(f, 17, 17, 8, 8);
    for (int i = 3; i <= 11; i++) pt(f, 15 - i, 1 + i);
    for (int x = 0; x < 5; x++) for (int y = 0; x + y <= 4; y++) { pt(f, 15 - x, 1 + y); pt(f, 1 + x, 15 - y); }
    rand_weiss(f);

    f = &formen[CURSOR_FADENKREUZ]; leer(f, 17, 17, 8, 8);
    for (int i = 0; i < 15; i++) if (i < 6 || i > 8) { pt(f, 1 + 7, 1 + i); pt(f, 1 + i, 1 + 7); }
    rand_weiss(f);
    f = &formen[CURSOR_TEXT]; leer(f, 9, 18, 4, 9);
    for (int x = 1; x <= 5; x++) { pt(f, 1 + x, 1); pt(f, 1 + x, 16); }
    for (int y = 2; y <= 15; y++) pt(f, 4, y);
    rand_weiss(f);
    f = &formen[CURSOR_VERBOTEN]; leer(f, 17, 17, 8, 8);
    for (int y = 0; y < 15; y++) for (int x = 0; x < 15; x++) {
        int dx = x - 7, dy = y - 7, d2 = dx * dx + dy * dy;
        if (d2 > 55) continue;
        if (iabs(dx - dy) <= 1) pt(f, 1 + x, 1 + y);
        else if (d2 >= 27) pt(f, 1 + x, 1 + y);
        else weiss(f, 1 + x, 1 + y);
    }
    rand_weiss(f);
    f = &formen[CURSOR_VERSCHIEBEN]; leer(f, 21, 21, 10, 10);
    for (int i = 4; i <= 14; i++) { pt(f, 10, 1 + i); pt(f, 1 + i, 10); }
    spitze(f, 10, 1, 0, 4); spitze(f, 10, 19, 2, 4); spitze(f, 1, 10, 3, 4); spitze(f, 19, 10, 1, 4); rand_weiss(f);
    f = &formen[CURSOR_ALTERNATIV]; leer(f, 11, 18, 5, 1);
    spitze(f, 5, 1, 0, 5); for (int y = 6; y <= 16; y++) for (int x = 4; x <= 6; x++) pt(f, x, y);
    rand_weiss(f);
    f = &formen[CURSOR_WARTEN]; leer(f, 13, 20, 6, 10); sanduhr(f, 1, 1, 11, 18); rand_weiss(f);
    f = &formen[CURSOR_HAND]; leer(f, 15, 16, 4, 0); zeilen(f, hand, 16, 0, 0);

    f = &formen[CURSOR_ARBEIT]; leer(f, 22, 20, 0, 0); zeilen(f, pfeil, 19, 0, 0);
    leer(t, 11, 15, 0, 0); sanduhr(t, 1, 1, 9, 13); rand_weiss(t); stempel(f, t, 11, 5);
    f = &formen[CURSOR_HILFE]; leer(f, 20, 19, 0, 0); zeilen(f, pfeil, 19, 0, 0);
    {
        static const char* const fz[10] = { ".XXXXX.", "XX...XX", "XX...XX", ".....XX", "....XX.", "...XX..", "...XX..", ".......", "...XX..", "...XX.." };
        leer(t, 9, 12, 0, 0); zeilen(t, fz, 10, 1, 1); rand_weiss(t); stempel(f, t, 11, 2);
    }
}

static const char* const namen[CURSOR_ANZ] = { "Normale Auswahl", "Groesse horizontal", "Groesse vertikal", "Groesse diagonal 1", "Groesse diagonal 2", "Hilfeauswahl",
    "Hintergrundaktivitaet", "Ausgelastet", "Genauigkeitsauswahl", "Textauswahl", "Nicht verfuegbar", "Verschieben", "Alternativauswahl", "Verweisauswahl" };
const char* cursor_form_name(enum cursor_form f) { return (unsigned)f < CURSOR_ANZ ? namen[f] : ""; }

static enum cursor_form aktuelle_form = CURSOR_PFEIL;
static int skala = 1;            /* Zeigergroesse (1..CURSOR_SKALA_MAX) */
static int letzte_skala = 1;     /* Groesse, mit der der Zeiger zuletzt gezeichnet wurde */

void cursor_groesse_setzen(int faktor) {
    if (faktor < 1) faktor = 1;
    if (faktor > CURSOR_SKALA_MAX) faktor = CURSOR_SKALA_MAX;
    skala = faktor;
}
int cursor_groesse_lesen(void) { return skala; }

static struct fbmp eigen_f; static uint32_t eigen_px[CM * CM]; static int eigen_da = 0;
static void hintergrund_zurueck(void);
void cursor_eigen_setzen(const uint32_t* argb, int w, int h, int hx, int hy) {
    if (!argb || w < 1 || h < 1 || w > CM || h > CM) { eigen_da = 0; return; }
    if (eigen_da && eigen_f.w == w && eigen_f.h == h && eigen_f.hx == hx && eigen_f.hy == hy && !memcmp(eigen_px, argb, (size_t)w * h * 4)) return;
    hintergrund_zurueck();       /* alten Zeiger mit seinen alten Massen entfernen */
    memcpy(eigen_px, argb, (size_t)w * h * 4);
    memset(&eigen_f, 0, sizeof eigen_f); eigen_f.w = w; eigen_f.h = h; eigen_f.hx = hx < 0 ? 0 : hx >= w ? w - 1 : hx; eigen_f.hy = hy < 0 ? 0 : hy >= h ? h - 1 : hy; eigen_f.argb = eigen_px;
    eigen_da = 1;
}
void cursor_form_setzen(enum cursor_form form) { aktuelle_form = (unsigned)form < CURSOR_ANZ || (int)form == CURSOR_UNSICHTBAR || ((int)form == CURSOR_EIGEN && eigen_da) ? form : CURSOR_PFEIL; }

static const struct fbmp* form_von(enum cursor_form f) { static struct fbmp leerform; bauen(); if ((int)f == CURSOR_UNSICHTBAR) { leerform.w = leerform.h = 1; return &leerform; } if ((int)f == CURSOR_EIGEN && eigen_da) return &eigen_f; return &formen[(unsigned)f < CURSOR_ANZ ? f : CURSOR_PFEIL]; }

void cursor_init(void) { bauen(); aktuelle_form = CURSOR_PFEIL; }

uint32_t cursor_max_hotspot(void) { int k = skala > letzte_skala ? skala : letzte_skala; return (uint32_t)(CM * k); }

static uint32_t hintergrund[CM * CURSOR_SKALA_MAX + CURSOR_SCHATTEN_MAX][CM * CURSOR_SKALA_MAX + CURSOR_SCHATTEN_MAX];
static int schatten_an = 1, letzte_schatten = 0;
void cursor_schatten_setzen(int an) { schatten_an = an ? 1 : 0; }
int  cursor_schatten_lesen(void) { return schatten_an; }
/* Schattenversatz in Pixeln je Zeigergroesse: 1x -> 2, 3x -> 3, 6x -> 4, 10x -> 6, 16x -> 9 */
static int schatten_versatz(int k) { return (k + 3) / 2; }
/* Art des Pixels (cx,cy): 0 nichts, 1 schwarz, 2 weiss, 3 Schatten */
static int pixel_art(const struct fbmp* f, int k, int off, int cx, int cy) {
    if (f->argb) {
        if (cx >= 0 && cy >= 0 && cx < f->w * k && cy < f->h * k && (f->argb[(cy / k) * f->w + (cx / k)] >> 24) >= 8) return 4;
        if (off > 0) { int sx = cx - off, sy = cy - off; if (sx >= 0 && sy >= 0 && sx < f->w * k && sy < f->h * k && (f->argb[(sy / k) * f->w + (sx / k)] >> 24) >= 128) return 3; }
        return 0;
    }
    if (cx >= 0 && cy >= 0 && cx < f->w * k && cy < f->h * k) {
        uint8_t v = f->px[(cy / k) * f->w + (cx / k)];
        if (v == 1) return 1;
        if (v == 2) return 2;
    }
    if (off > 0) {
        int sx = cx - off, sy = cy - off;
        if (sx >= 0 && sy >= 0 && sx < f->w * k && sy < f->h * k && f->px[(sy / k) * f->w + (sx / k)] != 0) return 3;
    }
    return 0;
}
static int32_t  letzte_x = 0, letzte_y = 0;      /* Mausposition (Hotspot) beim letzten Zeichnen */
static int32_t  letzte_ox = 0, letzte_oy = 0;    /* linke obere Ecke des Sprites */
static int      sichtbar = 0;
static enum cursor_form letzte_form = CURSOR_PFEIL;

static void hintergrund_zurueck(void) {
    if (!sichtbar) return;
    const struct fbmp* f = form_von(letzte_form);   /* die Form von damals, nicht die aktuelle */
    int k = letzte_skala, off = letzte_schatten ? schatten_versatz(k) : 0;
    for (int cy = 0; cy < f->h * k + off; cy++) {
        for (int cx = 0; cx < f->w * k + off; cx++) {
            if (pixel_art(f, k, off, cx, cy) == 0) continue;
            int32_t px = letzte_ox + cx, py = letzte_oy + cy;
            if (px < 0 || py < 0) continue;
            if ((uint32_t)px >= fb_desk_width() || (uint32_t)py >= fb_desk_height()) continue;
            fb_put_pixel_raw(px, py, hintergrund[cy][cx]);
        }
    }
    sichtbar = 0;
}

void cursor_hide(void) { hintergrund_zurueck(); }

void cursor_letzte_pos(int32_t* x, int32_t* y) { if (x) *x = letzte_x; if (y) *y = letzte_y; }

uint32_t cursor_max_sprite_hoehe(void) {
    int k = skala > letzte_skala ? skala : letzte_skala;
    return (uint32_t)(CM * k + CURSOR_SCHATTEN_MAX);
}

static unsigned gezeichnete_form;
int cursor_form_geaendert(void) { return (unsigned)aktuelle_form != gezeichnete_form; }

void cursor_draw(int32_t x, int32_t y) {
    hintergrund_zurueck();
    if (spiel_maus_gefangen()) return;
    gezeichnete_form = (unsigned)aktuelle_form;
    const struct fbmp* f = form_von(aktuelle_form);
    int k = skala, off = schatten_an ? schatten_versatz(k) : 0;
    int32_t ox = x - f->hx * k, oy = y - f->hy * k;
    for (int cy = 0; cy < f->h * k + off; cy++) {
        for (int cx = 0; cx < f->w * k + off; cx++) {
            int art = pixel_art(f, k, off, cx, cy);
            if (art == 0) continue;
            int32_t px = ox + cx, py = oy + cy;
            if (px < 0 || py < 0) continue;
            if ((uint32_t)px >= fb_desk_width() || (uint32_t)py >= fb_desk_height()) continue;
            uint32_t alt = fb_get_pixel(px, py);
            hintergrund[cy][cx] = alt;
            if (art == 3) fb_put_pixel_raw(px, py, (alt >> 1) & 0x007F7F7F);   /* Schatten: Hintergrund halb so hell */
            else if (art == 4) {
                uint32_t c = f->argb[(cy / k) * f->w + (cx / k)], a = c >> 24;
                uint32_t r = (c >> 16) & 255, g = (c >> 8) & 255, b = c & 255;
                if (a < 255) { r = (r * a + ((alt >> 16) & 255) * (255 - a)) / 255; g = (g * a + ((alt >> 8) & 255) * (255 - a)) / 255; b = (b * a + (alt & 255) * (255 - a)) / 255; }
                fb_put_pixel(px, py, (r << 16) | (g << 8) | b);
            }
            else fb_put_pixel(px, py, art == 1 ? 0x00000000 : 0x00FFFFFF);
        }
    }
    letzte_x = x; letzte_y = y; letzte_ox = ox; letzte_oy = oy;
    letzte_form = aktuelle_form; letzte_skala = k; letzte_schatten = schatten_an; sichtbar = 1;
}

void cursor_vorschau(int32_t x, int32_t y, int32_t w, int32_t h, enum cursor_form form, int faktor) {
    const struct fbmp* f = form_von(form);
    if (faktor < 1) faktor = 1;
    while (faktor > 1 && (f->w * faktor > w || f->h * faktor > h)) faktor--;   /* passt in das Feld */
    int32_t ox = x + (w - f->w * faktor) / 2, oy = y + (h - f->h * faktor) / 2;
    for (int cy = 0; cy < f->h * faktor; cy++) for (int cx = 0; cx < f->w * faktor; cx++) {
        if (f->argb) continue;
        uint8_t v = f->px[(cy / faktor) * f->w + (cx / faktor)];
        if (v) fb_put_pixel(ox + cx, oy + cy, v == 1 ? 0x00000000 : 0x00FFFFFF);
    }
}
