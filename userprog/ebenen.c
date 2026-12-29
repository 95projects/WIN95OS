/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
/*
 * ebenen.c — "Paint mit Ebenen" fuer Win95OS (EBENEN.ELF).
 *
 * Mehrere Ebenen (Sichtbarkeit, Deckkraft, Mischmodus, Reihenfolge, Duplizieren, Vereinen),
 * Rueckgaengig/Wiederholen (bis 16 Schritte, auch fuer Ebenen-Aenderungen), Werkzeuge
 * (Stift, Pinsel, Radierer, Linie, Rechteck, Ellipse, Fuellen, Pipette, Auswahl, Verschieben,
 * Text, Hand), Filter, Zoom, eigenes Format .EBN (alle Ebenen), Export als PNG/BMP,
 * Oeffnen von BMP/PNG/JPEG/GIF, Bild als neue Ebene einfuegen.
 * Der Rechenkern steht in userlib/ebenenkern.h (am PC gegen Referenzwerte getestet).
 *
 * Jede Taste gibt es auch als Knopf in der Werkzeugleiste (userlib/leiste.h); ein Knopf ruft
 * dieselbe taste()-Funktion auf wie die Tastatur. Die Leiste wechselt im Texteingabe- und
 * im Neu-Dialog. Texteingabe (Textwerkzeug, Ebenenname) laeuft ueber die Tastatur.
 *
 * Tasten (mit Strg):
 *   N Neu   O Oeffnen   S Speichern   W Speichern unter   E Exportieren (PNG/BMP)   L Bild als Ebene
 *   Z Rueckgaengig   Y Wiederholen   C Kopieren   X Ausschneiden   V Einfuegen   A Alles   D Abwaehlen
 *   J Invertieren   G Graustufen   H Heller   K Dunkler   B Weichzeichnen   M Spiegeln H   F Spiegeln V
 * Werkzeuge:   P Stift  B Pinsel  E Radierer  L Linie  R Rechteck  O Ellipse  F Fuellen  I Pipette
 *              S Auswahl  M Verschieben  T Text  Y Hand
 * Optionen:    [ ]  Groesse   G  Gefuellt (Form)   9 0  Toleranz (Fuellen)   X  Farben tauschen
 * Ebenen:      N Neue  D Duplizieren  K Loeschen  V Nach unten vereinen  H Sichtbar  A Name  U Mischmodus
 *              < >  Deckkraft -/+   , .  tiefere/hoehere Ebene waehlen   Bild hoch/runter  Ebene verschieben
 * Ansicht:     + -  Zoom   1  100 %   2  einpassen   Pfeile  Ansicht verschieben (Shift: grosse Schritte)
 * Sonst:       Entf  Auswahl bzw. Ebene leeren     Esc  Auswahl aufheben / Eingabe abbrechen
 * Maus:        Zeichnen/Ziehen mit dem Werkzeug; Klick in die Ebenenliste waehlt, Klick aufs Auge schaltet;
 *              Klick in die Palette = Vordergrund, Shift+Klick = Hintergrund; Schieberegler R/G/B.
 */
#include "w95lib.h"
#include "dateidialog.h"
#include "leiste.h"
#include "bilddec.h"
#include "ebenenkern.h"
#include "font.h"

#define VPW 700
#define VPH 480
#define PW 300
#define PAL_H 52
#define STAT_H 24
#define LH LK_H(4)
#define KLIENT_B (VPW + PW)
#define KLIENT_H (LH + VPH + PAL_H + STAT_H)
#define BILD_EXT "EBN;BMP;PNG;JPG;JPEG;GIF"
#define IMG_EXT "BMP;PNG;JPG;JPEG;GIF"

static int win;

/* ───────────── Speicher ───────────── */
static uint32_t* vp;                   /* Anzeigepuffer VPW*VPH */
static uint8_t* dat; static uint64_t dat_cap;     /* Dateipuffer */
static uint8_t* arb; static uint64_t arb_cap;     /* Dekoder-Arbeitsspeicher */
static uint32_t* zielpx; static uint64_t ziel_cap;/* Dekoder-Ausgabe (Pixel) */

/* ───────────── Zustand ───────────── */
enum { T_STIFT, T_PINSEL, T_RADIERER, T_LINIE, T_RECHT, T_ELLIPSE, T_FUELL, T_PIPETTE, T_AUSW, T_VERSCH, T_TEXT, T_HAND, T_ANZ };
static const char* const T_NAME[T_ANZ] = { "Stift", "Pinsel", "Radierer", "Linie", "Rechteck", "Ellipse", "Fuellen", "Pipette", "Auswahl", "Verschieben", "Text", "Hand" };
static int tool = T_STIFT;
static uint32_t fg = 0xFF000000u, bg = 0xFFFFFFFFu;
static int groesse_nr = 3, gefuellt, tol = 24;
static const int GROESSEN[] = { 1, 2, 3, 4, 5, 6, 8, 10, 12, 16, 20, 24, 32, 48, 64 };
#define NGR ((int)(sizeof(GROESSEN) / sizeof(GROESSEN[0])))
static int groesse(void) { return GROESSEN[groesse_nr]; }

static const int ZN[] = { 1, 1, 1, 2, 4, 8 }, ZD[] = { 4, 2, 1, 1, 1, 1 };
#define NZ 6
static int zi = 2, ox, oy;
static int sel_on, sx0, sy0, sx1, sy1;            /* Auswahl: x1/y1 exklusiv */
static int modus;                                 /* 0 normal, 1 Texteingabe, 2 Neu-Dialog */
static int neu_transparent;
static char ptext[64]; static int ptn, ptx, pty, ptart;   /* ptart 1 = Text auf Leinwand, 2 = Ebenenname */
static char meldung[100];
static char pfad[260];
static int geaendert, schliessen_warnung, dirty = 1;
static int drag;                                  /* 0 aus, 1 zeichnen, 2 Form, 3 Auswahl, 4 verschieben, 5 Hand, 6..8 Regler R G B */
static int lx, ly, dsx, dsy, dcx, dcy;            /* letzte / Start / aktuelle Position (Leinwand), Bildschirm fuer Hand */
static int hand_x, hand_y, hand_ox, hand_oy;
static uint32_t* snap;                            /* Schnappschuss fuer Verschieben */

/* ───────────── kleine Hilfen ───────────── */
static int slen(const char* s) { int n = 0; while (s[n]) n++; return n; }
static void scopy(char* d, const char* s, int max) { int i = 0; while (s[i] && i < max - 1) { d[i] = s[i]; i++; } d[i] = 0; }
static void sapp(char* d, const char* s, int max) { int n = slen(d), i = 0; while (s[i] && n < max - 1) d[n++] = s[i++]; d[n] = 0; }
static void utoa_(char* b, uint64_t v) { char t[24]; int l = 0, p = 0; if (!v) t[l++] = '0'; while (v) { t[l++] = (char)('0' + v % 10); v /= 10; } while (l) b[p++] = t[--l]; b[p] = 0; }
static char gross(char c) { return (c >= 'a' && c <= 'z') ? (char)(c - 32) : c; }
static int endet(const char* s, const char* e) { int a = slen(s), b = slen(e); if (a < b) return 0; for (int i = 0; i < b; i++) if (gross(s[a - b + i]) != gross(e[i])) return 0; return 1; }
static void melde(const char* t) { scopy(meldung, t, 100); dirty = 1; }
static int clampi(int v, int a, int b) { return v < a ? a : v > b ? b : v; }

/* ───────────── Ansicht ───────────── */
static int vwc(void) { return VPW * ZD[zi] / ZN[zi]; }
static int vhc(void) { return VPH * ZD[zi] / ZN[zi]; }
static void ansicht_begrenzen(void) {
    int w = vwc(), h = vhc();
    if (eb_w <= w) ox = -(w - eb_w) / 2; else ox = clampi(ox, 0, eb_w - w);
    if (eb_h <= h) oy = -(h - eb_h) / 2; else oy = clampi(oy, 0, eb_h - h);
}
static void zoom_setzen(int n) {
    n = clampi(n, 0, NZ - 1);
    int mx = ox + vwc() / 2, my = oy + vhc() / 2;
    zi = n; ox = mx - vwc() / 2; oy = my - vhc() / 2;
    ansicht_begrenzen(); dirty = 1;
}
static void einpassen(void) {
    int best = 0;
    for (int i = 0; i < NZ; i++) if (eb_w * ZN[i] <= VPW * ZD[i] && eb_h * ZN[i] <= VPH * ZD[i]) best = i;
    zi = best; ox = oy = 0; ansicht_begrenzen(); dirty = 1;
}
static int zu_leinwand_x(int vx) { return ox + vx * ZD[zi] / ZN[zi]; }
static int zu_leinwand_y(int vy) { return oy + vy * ZD[zi] / ZN[zi]; }
/* Leinwand -> Ansicht (Mitte des Pixels) */
static int zu_ansicht_x(int cx) { return (cx - ox) * ZN[zi] / ZD[zi] + (ZN[zi] > ZD[zi] ? ZN[zi] / 2 : 0); }
static int zu_ansicht_y(int cy) { return (cy - oy) * ZN[zi] / ZD[zi] + (ZN[zi] > ZD[zi] ? ZN[zi] / 2 : 0); }

/* ───────────── Rendern in den Anzeigepuffer ───────────── */
static int xm[VPW], ym[VPH];
static void vp_render(void) {
    for (int x = 0; x < VPW; x++) xm[x] = ox + x * ZD[zi] / ZN[zi];
    for (int y = 0; y < VPH; y++) ym[y] = oy + y * ZD[zi] / ZN[zi];
    const uint32_t GR = 0x00707070;
    for (int y = 0; y < VPH; y++) {
        uint32_t* row = vp + (uint64_t)y * VPW;
        int cy = ym[y];
        if (cy < 0 || cy >= eb_h) { for (int x = 0; x < VPW; x++) row[x] = GR; continue; }
        const uint32_t* src = eb_comp + (uint64_t)cy * eb_w;
        for (int x = 0; x < VPW; x++) {
            int cx = xm[x];
            if (cx < 0 || cx >= eb_w) { row[x] = GR; continue; }
            uint32_t p = src[cx], a = p >> 24;
            if (a == 255) { row[x] = p & 0xFFFFFFu; continue; }
            uint32_t chk = (((cx >> 3) + (cy >> 3)) & 1) ? 0xCC : 0x99;
            uint32_t r = (((p >> 16) & 255) * a + chk * (255 - a)) / 255, g = (((p >> 8) & 255) * a + chk * (255 - a)) / 255, b = ((p & 255) * a + chk * (255 - a)) / 255;
            row[x] = (r << 16) | (g << 8) | b;
        }
    }
}
static void vp_pix(int x, int y, uint32_t c) { if (x >= 0 && y >= 0 && x < VPW && y < VPH) vp[(uint64_t)y * VPW + x] = c; }
static void vp_linie(int x0, int y0, int x1, int y1, uint32_t c, int gestrichelt) {
    int dx = eb_abs(x1 - x0), dy = -eb_abs(y1 - y0), sx = x0 < x1 ? 1 : -1, sy = y0 < y1 ? 1 : -1, err = dx + dy, n = 0;
    for (;;) {
        if (!gestrichelt || ((n >> 2) & 1) == 0) vp_pix(x0, y0, c); else if (gestrichelt) vp_pix(x0, y0, 0x00FFFFFF ^ c);
        if (x0 == x1 && y0 == y1) break;
        int e2 = 2 * err;
        if (e2 >= dy) { err += dy; x0 += sx; }
        if (e2 <= dx) { err += dx; y0 += sy; }
        if (++n > 6000) break;
    }
}
static void vp_rechteck(int x0, int y0, int x1, int y1, uint32_t c, int gestrichelt) {
    vp_linie(x0, y0, x1, y0, c, gestrichelt); vp_linie(x1, y0, x1, y1, c, gestrichelt);
    vp_linie(x1, y1, x0, y1, c, gestrichelt); vp_linie(x0, y1, x0, y0, c, gestrichelt);
}
static int text_skala(void) { int s = 1 + (groesse() - 1) / 8; return s > 5 ? 5 : s; }
static void vp_text(int cx, int cy, const char* t, int skala, uint32_t col) {
    int px = cx;
    int z = ZN[zi], d = ZD[zi];
    for (; *t; t++) {
        const uint8_t* g = font_get_glyph(*t);
        if (g) for (int row = 0; row < 16; row++) for (int bit = 0; bit < 8; bit++) if (g[row] & (0x80 >> bit)) {
            for (int sy = 0; sy < skala; sy++) for (int sx = 0; sx < skala; sx++) {
                int X = px + bit * skala + sx, Y = cy + row * skala + sy;
                int vx = (X - ox) * z / d, vy = (Y - oy) * z / d;
                int w = z > d ? z / d : 1;
                for (int a = 0; a < w; a++) for (int b = 0; b < w; b++) vp_pix(vx + a, vy + b, col);
            }
        }
        px += 8 * skala;
    }
}
static void vp_overlays(void) {
    if (sel_on || drag == 3) {
        int a0 = sx0, b0 = sy0, a1 = sx1, b1 = sy1;
        if (drag == 3) { a0 = eb_min(dsx, dcx); b0 = eb_min(dsy, dcy); a1 = eb_max(dsx, dcx) + 1; b1 = eb_max(dsy, dcy) + 1; }
        vp_rechteck((a0 - ox) * ZN[zi] / ZD[zi], (b0 - oy) * ZN[zi] / ZD[zi], (a1 - ox) * ZN[zi] / ZD[zi] - 1, (b1 - oy) * ZN[zi] / ZD[zi] - 1, 0x00000000, 1);
    }
    if (drag == 2) {
        uint32_t c = 0x00FF00FF;
        int x0 = zu_ansicht_x(dsx), y0 = zu_ansicht_y(dsy), x1 = zu_ansicht_x(dcx), y1 = zu_ansicht_y(dcy);
        if (tool == T_LINIE) vp_linie(x0, y0, x1, y1, c, 0);
        else if (tool == T_RECHT) vp_rechteck(x0, y0, x1, y1, c, 0);
        else if (tool == T_ELLIPSE) {
            int ax = eb_min(x0, x1), bx = eb_max(x0, x1), ay = eb_min(y0, y1), by = eb_max(y0, y1);
            float cxm = (float)(ax + bx) * 0.5f, cym = (float)(ay + by) * 0.5f, ra = (float)(bx - ax) * 0.5f, rb = (float)(by - ay) * 0.5f;
            float dw = 6.2831853f / 72.0f, c1 = 1.0f - dw * dw * 0.5f + dw * dw * dw * dw / 24.0f, s1 = dw - dw * dw * dw / 6.0f + dw * dw * dw * dw * dw / 120.0f;
            float ux = 1, uy = 0; int px = 0, py = 0;
            for (int i = 0; i <= 72; i++) {
                int X = (int)(cxm + ra * ux + 1000000.5f) - 1000000, Y = (int)(cym + rb * uy + 1000000.5f) - 1000000;
                if (i) vp_linie(px, py, X, Y, c, 0);
                px = X; py = Y;
                float nx = ux * c1 - uy * s1, ny = ux * s1 + uy * c1; ux = nx; uy = ny;
            }
        }
    }
    if (modus == 1 && ptart == 1) {
        char t[70]; scopy(t, ptext, 64); sapp(t, "_", 70);
        vp_text(ptx, pty, t, text_skala(), fg & 0xFFFFFFu);
    }
}

/* ───────────── Toolbars ───────────── */
static int an_t(int t) { return tool == t; }
static int an_stift(void) { return an_t(T_STIFT); } static int an_pinsel(void) { return an_t(T_PINSEL); }
static int an_rad(void) { return an_t(T_RADIERER); } static int an_linie(void) { return an_t(T_LINIE); }
static int an_recht(void) { return an_t(T_RECHT); } static int an_ell(void) { return an_t(T_ELLIPSE); }
static int an_fuell(void) { return an_t(T_FUELL); } static int an_pip(void) { return an_t(T_PIPETTE); }
static int an_ausw(void) { return an_t(T_AUSW); } static int an_versch(void) { return an_t(T_VERSCH); }
static int an_text(void) { return an_t(T_TEXT); } static int an_hand(void) { return an_t(T_HAND); }
static int an_gef(void) { return gefuellt; }
static int an_trans(void) { return neu_transparent; }
static int a_undo(void) { return eb_nu > 0; }
static int a_redo(void) { return eb_nr > 0; }
static int a_mehrere(void) { return eb_m.n > 1; }
static int a_nicht_unten(void) { return eb_m.act > 0; }
static int a_nicht_oben(void) { return eb_m.act < eb_m.n - 1; }
static int a_clip(void) { return eb_clip_w > 0; }
static int a_sel(void) { return sel_on; }

static const lk_t K_NORMAL[] = {
    { "Neu", 'n', MOD_STRG, 0, 0 }, { "Oeffnen", 'o', MOD_STRG, 0, 0 }, { "Speichern", 's', MOD_STRG, 0, 0 }, { "Unter...", 'w', MOD_STRG, 0, 0 },
    { "Export", 'e', MOD_STRG, 0, 0 }, { "Als Ebene", 'l', MOD_STRG, 0, 0 },
    LK_TRENNER,
    { "Undo", 'z', MOD_STRG, 0, a_undo }, { "Redo", 'y', MOD_STRG, 0, a_redo }, { "Kopieren", 'c', MOD_STRG, 0, 0 }, { "Ausschn.", 'x', MOD_STRG, 0, 0 },
    { "Einfuegen", 'v', MOD_STRG, 0, a_clip }, { "Alles", 'a', MOD_STRG, 0, 0 }, { "Abwaehlen", 'd', MOD_STRG, 0, a_sel }, { "Leeren", KEY_ENTF, 0, 0, 0 },
    LK_TRENNER,
    { "Stift", 'p', 0, an_stift, 0 }, { "Pinsel", 'b', 0, an_pinsel, 0 }, { "Radierer", 'e', 0, an_rad, 0 }, { "Linie", 'l', 0, an_linie, 0 },
    { "Rechteck", 'r', 0, an_recht, 0 }, { "Ellipse", 'o', 0, an_ell, 0 }, { "Fuellen", 'f', 0, an_fuell, 0 }, { "Pipette", 'i', 0, an_pip, 0 },
    { "Auswahl", 's', 0, an_ausw, 0 }, { "Versch.", 'm', 0, an_versch, 0 }, { "Text", 't', 0, an_text, 0 }, { "Hand", 'y', 0, an_hand, 0 },
    LK_TRENNER,
    { "Gr.-", '[', 0, 0, 0 }, { "Gr.+", ']', 0, 0, 0 }, { "Gefuellt", 'g', 0, an_gef, 0 }, { "Tol-", '9', 0, 0, 0 }, { "Tol+", '0', 0, 0, 0 }, { "Tausch", 'x', 0, 0, 0 },
    LK_TRENNER,
    { "E.Neu", 'n', 0, 0, 0 }, { "Dupl.", 'd', 0, 0, 0 }, { "E.Loesch.", 'k', 0, 0, a_mehrere }, { "E.Hoch", 0x0B, 0, 0, a_nicht_oben }, { "E.Runter", 0x0C, 0, 0, a_nicht_unten },
    { "Vereinen", 'v', 0, 0, a_nicht_unten }, { "Sichtbar", 'h', 0, 0, 0 }, { "Name", 'a', 0, 0, 0 }, { "Modus", 'u', 0, 0, 0 }, { "Dk-", '<', 0, 0, 0 }, { "Dk+", '>', 0, 0, 0 },
    { "Ebene^", '.', 0, 0, a_nicht_oben }, { "Ebenev", ',', 0, 0, a_nicht_unten },
    LK_TRENNER,
    { "Invert.", 'j', MOD_STRG, 0, 0 }, { "Grau", 'g', MOD_STRG, 0, 0 }, { "Heller", 'h', MOD_STRG, 0, 0 }, { "Dunkler", 'k', MOD_STRG, 0, 0 },
    { "Weich", 'b', MOD_STRG, 0, 0 }, { "Spiegel-H", 'm', MOD_STRG, 0, 0 }, { "Spiegel-V", 'f', MOD_STRG, 0, 0 },
    LK_TRENNER,
    { "Zoom+", '+', 0, 0, 0 }, { "Zoom-", '-', 0, 0, 0 }, { "100%", '1', 0, 0, 0 }, { "Einpass.", '2', 0, 0, 0 },
    { "<", KEY_LINKS, 0, 0, 0 }, { ">", KEY_RECHTS, 0, 0, 0 }, { "^", KEY_HOCH, 0, 0, 0 }, { "v", KEY_RUNTER, 0, 0, 0 },
};
static const lk_t K_TEXT[] = { { "OK", 10, 0, 0, 0 }, { "Abbruch", 27, 0, 0, 0 }, { "Rueck", 8, 0, 0, 0 } };
static const lk_t K_NEU[] = {
    { "320x240", '1', 0, 0, 0 }, { "640x480", '2', 0, 0, 0 }, { "800x600", '3', 0, 0, 0 }, { "1024x768", '4', 0, 0, 0 },
    LK_TRENNER,
    { "Transparent", 't', 0, an_trans, 0 },
    LK_TRENNER,
    { "Abbruch", 27, 0, 0, 0 },
};
static const lk_t* leiste_aktuell(int* n) {
    if (modus == 1) { *n = LK_N(K_TEXT); return K_TEXT; }
    if (modus == 2) { *n = LK_N(K_NEU); return K_NEU; }
    *n = LK_N(K_NORMAL); return K_NORMAL;
}

/* ───────────── Palette ───────────── */
#define PAL_X 8
#define PAL_SW 18
#define PAL_N 40
#define PAL_ZEILE 20
#define SL_X 440
#define SL_W 192
static const uint32_t PALETTE[PAL_N] = {
    0x000000, 0x808080, 0x800000, 0x808000, 0x008000, 0x008080, 0x000080, 0x800080, 0x808040, 0x004040, 0x0080FF, 0x004080, 0x8000FF, 0x804000, 0x400000, 0x202020,
    0xFFFFFF, 0xC0C0C0, 0xFF0000, 0xFFFF00, 0x00FF00, 0x00FFFF, 0x0000FF, 0xFF00FF, 0xFFFF80, 0x00FF80, 0x80FFFF, 0x8080FF, 0xFF0080, 0xFF8040, 0xFFC0C0, 0xE0E0E0,
    0x303030, 0x606060, 0xA0A0A0, 0xD0D0D0, 0x602020, 0xC08040, 0x40A040, 0x4080C0,
};

/* ───────────── Zeichnen der Oberflaeche ───────────── */
static void panel_zeichnen(void) {
    int x0 = VPW, y0 = LH, h = VPH + PAL_H;
    gfx_fill_rect(win, x0, y0, PW, h, COLOR_GREY);
    gfx_draw_bevel(win, x0, y0, PW, h, 0);
    gfx_draw_text(win, x0 + 8, y0 + 4, "Ebenen", COLOR_NAVY);
    int y = y0 + 22;
    for (int i = 0; i < eb_m.n; i++) {
        int li = eb_m.n - 1 - i, s = eb_m.ord[li];
        int akt = li == eb_m.act;
        gfx_fill_rect(win, x0 + 4, y, PW - 8, 20, akt ? COLOR_NAVY : COLOR_WHITE);
        gfx_draw_rect(win, x0 + 6, y + 2, 16, 16, akt ? COLOR_WHITE : COLOR_BLACK);
        if (eb_m.p[s].vis) { gfx_draw_line(win, x0 + 8, y + 4, x0 + 19, y + 15, akt ? COLOR_WHITE : COLOR_BLACK); gfx_draw_line(win, x0 + 19, y + 4, x0 + 8, y + 15, akt ? COLOR_WHITE : COLOR_BLACK); }
        char t[48]; t[0] = 0; scopy(t, eb_m.p[s].name, 16);
        gfx_draw_text(win, x0 + 28, y + 2, t, akt ? COLOR_WHITE : COLOR_BLACK);
        char r[16]; utoa_(r, eb_m.p[s].opac); sapp(r, "%", 16);
        if (eb_m.p[s].blend) sapp(r, " M", 16);
        gfx_draw_text(win, x0 + PW - 8 - slen(r) * 8 - 6, y + 2, r, akt ? COLOR_WHITE : COLOR_DARK_GREY);
        y += 22;
    }
    int iy = y0 + 22 + 16 * 22 + 6;       /* Infobereich unter 16 Zeilen */
    if (iy > y0 + h - 100) iy = y0 + h - 100;
    gfx_draw_line(win, x0 + 6, iy - 4, x0 + PW - 7, iy - 4, COLOR_DARK_GREY);
    char t[96];
    scopy(t, "Modus: ", 96); sapp(t, EB_MODUS_NAME[eb_actp()->blend], 96); gfx_draw_text(win, x0 + 8, iy, t, COLOR_BLACK); iy += 16;
    scopy(t, "Werkzeug: ", 96); sapp(t, T_NAME[tool], 96); gfx_draw_text(win, x0 + 8, iy, t, COLOR_BLACK); iy += 16;
    { char n[24]; scopy(t, "Groesse: ", 96); utoa_(n, groesse()); sapp(t, n, 96); sapp(t, "  Tol.: ", 96); utoa_(n, tol); sapp(t, n, 96); gfx_draw_text(win, x0 + 8, iy, t, COLOR_BLACK); iy += 16; }
    scopy(t, gefuellt ? "Formen: gefuellt" : "Formen: Umriss", 96); gfx_draw_text(win, x0 + 8, iy, t, COLOR_BLACK); iy += 16;
    { char n[24]; scopy(t, "Ebenen: ", 96); utoa_(n, eb_m.n); sapp(t, n, 96); sapp(t, " / ", 96); utoa_(n, eb_nslots); sapp(t, n, 96);
      sapp(t, "  Undo: ", 96); utoa_(n, eb_nu); sapp(t, n, 96); gfx_draw_text(win, x0 + 8, iy, t, COLOR_DARK_GREY); }
}

static void palette_zeichnen(void) {
    int y0 = LH + VPH;
    gfx_fill_rect(win, 0, y0, VPW, PAL_H, COLOR_GREY);
    gfx_draw_line(win, 0, y0, VPW - 1, y0, COLOR_DARK_GREY);
    for (int i = 0; i < PAL_N; i++) {
        int x = PAL_X + (i % 20) * PAL_SW, y = y0 + 6 + (i / 20) * PAL_ZEILE;
        gfx_fill_rect(win, x, y, PAL_SW - 2, PAL_ZEILE - 2, PALETTE[i]);
        gfx_draw_rect(win, x - 1, y - 1, PAL_SW, PAL_ZEILE, COLOR_DARK_GREY);
    }
    /* FG / BG */
    gfx_fill_rect(win, 392, y0 + 20, 26, 26, bg & 0xFFFFFFu); gfx_draw_rect(win, 392, y0 + 20, 26, 26, COLOR_BLACK);
    gfx_fill_rect(win, 380, y0 + 6, 26, 26, fg & 0xFFFFFFu); gfx_draw_rect(win, 380, y0 + 6, 26, 26, COLOR_BLACK);
    const char* nm[3] = { "R", "G", "B" };
    for (int k = 0; k < 3; k++) {
        int y = y0 + 3 + k * 16, v = (int)((fg >> (16 - 8 * k)) & 255);
        gfx_draw_text(win, SL_X - 14, y - 1, nm[k], COLOR_BLACK);
        gfx_fill_rect(win, SL_X, y + 2, SL_W, 8, COLOR_WHITE); gfx_draw_rect(win, SL_X, y + 2, SL_W, 8, COLOR_BLACK);
        int px = SL_X + v * (SL_W - 1) / 255;
        gfx_fill_rect(win, px - 2, y, 5, 12, COLOR_GREY); gfx_draw_bevel(win, px - 2, y, 5, 12, 1);
        char n[8]; utoa_(n, v); gfx_draw_text(win, SL_X + SL_W + 6, y - 1, n, COLOR_BLACK);
    }
}

static void status_zeichnen(void) {
    int y = LH + VPH + PAL_H;
    gfx_fill_rect(win, 0, y, KLIENT_B, STAT_H, COLOR_GREY);
    gfx_draw_bevel(win, 0, y, KLIENT_B, STAT_H, 0);
    char s[200]; s[0] = 0; char n[24];
    if (meldung[0]) { gfx_draw_text(win, 8, y + 4, meldung, rgb(160, 0, 0)); return; }
    if (modus == 1) { scopy(s, ptart == 2 ? "Ebenenname: " : "Text: ", 200); sapp(s, ptext, 200); sapp(s, "_    (Enter = fertig, Esc = Abbruch)", 200); gfx_draw_text(win, 8, y + 4, s, COLOR_BLACK); return; }
    if (modus == 2) { gfx_draw_text(win, 8, y + 4, "Neues Bild: Groesse waehlen (1-4), T = transparent, Esc = Abbruch", COLOR_BLACK); return; }
    { int p = slen(pfad), q = p; while (q > 0 && pfad[q - 1] != '\\') q--; scopy(s, pfad[0] ? pfad + q : "(unbenannt)", 200); }
    if (geaendert) sapp(s, " *", 200);
    sapp(s, "  |  ", 200);
    utoa_(n, eb_w); sapp(s, n, 200); sapp(s, "x", 200); utoa_(n, eb_h); sapp(s, n, 200);
    sapp(s, "  |  Zoom ", 200); utoa_(n, 100 * ZN[zi] / ZD[zi]); sapp(s, n, 200); sapp(s, "%", 200);
    sapp(s, "  |  ", 200); sapp(s, T_NAME[tool], 200);
    gfx_draw_text(win, 8, y + 4, s, COLOR_BLACK);
}

static void zeichnen(void) {
    eb_comp_flush();
    vp_render();
    vp_overlays();
    zeiger_bereich(0, LH, VPW, VPH, ZG_FADENKREUZ);
    gfx_blit(win, 0, LH, VPW, VPH, vp);
    { int n; const lk_t* k = leiste_aktuell(&n); leiste_zeichnen(win, k, n, KLIENT_B); }
    panel_zeichnen();
    palette_zeichnen();
    status_zeichnen();
    gfx_flush();
}

/* ───────────── Dateien ───────────── */
static int rd_all(const char* p, uint64_t* n) {
    int fd = file_open(p);
    if (fd < 0) return -1;
    uint64_t t = 0;
    for (;;) {
        if (t >= dat_cap) { file_close(fd); return -2; }
        uint64_t c = dat_cap - t; if (c > 65536) c = 65536;
        int r = file_read(fd, dat + t, (size_t)c);
        if (r <= 0) break;
        t += (uint64_t)r;
    }
    file_close(fd); *n = t; return 0;
}
static const char* bild_lesen(const char* p, bd_t* c) {
    uint64_t n;
    int r = rd_all(p, &n);
    if (r == -1) return "Datei konnte nicht geoeffnet werden.";
    if (r == -2) return "Datei zu gross.";
    bd_t z = { 0 }; *c = z;
    c->d = dat; c->n = n; c->arb = arb; c->arb_n = arb_cap; c->ziel = zielpx; c->ziel_px = ziel_cap;
    if (bild_dekodieren(c)) return c->fehler ? c->fehler : "Dekodierfehler";
    return 0;
}
static const char* dateiname_von(const char* p) { int q = slen(p); while (q > 0 && p[q - 1] != '\\') q--; return p + q; }
static void ansicht_neu(void) { sel_on = 0; drag = 0; modus = 0; einpassen(); }

static void titel_setzen(void) {
    char t[120]; scopy(t, "Paint mit Ebenen - ", 120); sapp(t, pfad[0] ? dateiname_von(pfad) : "(unbenannt)", 120);
    win_set_title(win, t);
}

static int doc_neu(int w, int h, uint32_t hg) {
    int r = eb_doc_neu(w, h, hg);
    if (r) return r;
    ansicht_neu(); geaendert = 0; schliessen_warnung = 0; pfad[0] = 0; meldung[0] = 0; titel_setzen(); dirty = 1;
    return 0;
}

static const char* ebn_laden(const char* p) {
    uint64_t n; int r = rd_all(p, &n);
    if (r == -1) return "Datei konnte nicht geoeffnet werden.";
    if (r == -2) return "Datei zu gross.";
    static const char magic[8] = { 'W', '9', '5', 'E', 'B', 'N', '1', 0 };
    if (n < 24) return "Keine gueltige EBN-Datei.";
    for (int i = 0; i < 8; i++) if (dat[i] != (uint8_t)magic[i]) return "Keine gueltige EBN-Datei.";
    uint32_t w = eb_rd32(dat + 8), h = eb_rd32(dat + 12), ne = eb_rd32(dat + 16), act = eb_rd32(dat + 20);
    if (w < 1 || h < 1 || (uint64_t)w * h > EB_MAXAREA || ne < 1 || ne > EB_LMAX) return "Ungueltige Groesse oder Ebenenzahl.";
    if (eb_doc_neu((int)w, (int)h, 0)) return "Zu wenig Speicher fuer dieses Bild.";
    if ((int)ne > eb_nslots) return "Zu wenig Speicher fuer so viele Ebenen.";
    uint64_t pos = 24, px = (uint64_t)w * h;
    eb_m.n = (int)ne;
    for (uint32_t i = 0; i < ne; i++) {
        if (pos + 28 > n) return "Datei ist abgeschnitten.";
        eb_lp_t* lp = &eb_m.p[i]; eb_m.ord[i] = (int)i;
        for (int k = 0; k < 23; k++) lp->name[k] = (char)dat[pos + k]; lp->name[23] = 0;
        lp->vis = dat[pos + 24] ? 1 : 0; lp->opac = dat[pos + 25] > 100 ? 100 : dat[pos + 25]; lp->blend = dat[pos + 26] % EB_MODI;
        pos += 28;
        uint64_t used;
        if (eb_rle_dec2(dat + pos, n - pos, eb_lay[i], px, &used)) return "Ebenendaten beschaedigt.";
        pos += used;
    }
    eb_m.act = (int)(act < ne ? act : ne - 1);
    eb_dirty_alles();
    return 0;
}
static const char* bild_als_dokument(const char* p) {
    bd_t c; const char* f = bild_lesen(p, &c);
    if (f) return f;
    if (eb_doc_neu(c.w, c.h, 0)) return "Bild zu gross fuer den verfuegbaren Speicher.";
    eb_cpy32(eb_lay[0], zielpx, (uint64_t)c.w * c.h);
    eb_scopy(eb_m.p[0].name, dateiname_von(p), 24);
    eb_dirty_alles();
    return 0;
}
static int oeffnen_pfad(const char* p) {
    const char* f = endet(p, ".EBN") ? ebn_laden(p) : bild_als_dokument(p);
    if (f) { melde(f); if (eb_w == 0) doc_neu(640, 480, 0xFFFFFFFFu); return -1; }
    ansicht_neu(); geaendert = 0; schliessen_warnung = 0;
    if (endet(p, ".EBN")) scopy(pfad, p, 260); else pfad[0] = 0;
    titel_setzen(); meldung[0] = 0; dirty = 1;
    return 0;
}

static uint8_t wbuf[65536 + 4096]; static int wfd;
static int wr(const void* d, uint64_t n) { return file_write(wfd, d, (size_t)n) == (int)n ? 0 : -1; }
static int ebn_speichern(const char* p) {
    file_delete(p);
    if (file_create(p) != 0) return -1;
    wfd = file_open(p); if (wfd < 0) return -1;
    uint8_t h[24] = { 'W', '9', '5', 'E', 'B', 'N', '1', 0 };
    eb_le32(h + 8, (uint32_t)eb_w); eb_le32(h + 12, (uint32_t)eb_h); eb_le32(h + 16, (uint32_t)eb_m.n); eb_le32(h + 20, (uint32_t)eb_m.act);
    if (wr(h, 24)) { file_close(wfd); return -1; }
    uint64_t px = (uint64_t)eb_w * eb_h;
    for (int i = 0; i < eb_m.n; i++) {
        int s = eb_m.ord[i];
        uint8_t k[28]; for (int j = 0; j < 28; j++) k[j] = 0;
        for (int j = 0; j < 23 && eb_m.p[s].name[j]; j++) k[j] = (uint8_t)eb_m.p[s].name[j];
        k[24] = eb_m.p[s].vis; k[25] = eb_m.p[s].opac; k[26] = eb_m.p[s].blend;
        if (wr(k, 28)) { file_close(wfd); return -1; }
        for (uint64_t o = 0; o < px; o += 8192) {
            uint64_t c = px - o < 8192 ? px - o : 8192;
            uint64_t l = eb_rle_enc(eb_lay[s] + o, c, wbuf);
            if (wr(wbuf, l)) { file_close(wfd); return -1; }
        }
    }
    file_close(wfd);
    return 0;
}
static int export_pfad(const char* p) {
    int bmp = endet(p, ".BMP");
    eb_dirty_alles(); eb_comp_flush();
    uint64_t need = bmp ? 54 + (uint64_t)(((uint32_t)eb_w * 3 + 3) & ~3u) * eb_h : eb_png_groesse();
    if (need > dat_cap) { melde("Bild zu gross zum Exportieren (Speicher)."); return -1; }
    uint64_t n = bmp ? eb_bmp_bauen(dat) : eb_png_bauen(dat);
    file_delete(p);
    if (file_create(p) != 0) { melde("Export: Datei konnte nicht angelegt werden."); return -1; }
    wfd = file_open(p); if (wfd < 0) { melde("Export: Datei konnte nicht geoeffnet werden."); return -1; }
    for (uint64_t o = 0; o < n; o += 32768) { uint64_t c = n - o < 32768 ? n - o : 32768; if (wr(dat + o, c)) { file_close(wfd); melde("Export: Schreibfehler."); return -1; } }
    file_close(wfd);
    return 0;
}
static void bild_als_ebene(const char* p) {
    bd_t c; const char* f = bild_lesen(p, &c);
    if (f) { melde(f); return; }
    if (eb_m.n >= eb_nslots) { melde("Keine weitere Ebene moeglich (Speicher)."); return; }
    int leert = eb_verlauf_wuerde_geleert();
    int s = eb_ebene_neu(dateiname_von(p), 0);
    if (s < 0) { melde("Keine weitere Ebene moeglich."); return; }
    for (int y = 0; y < c.h && y < eb_h; y++) for (int x = 0; x < c.w && x < eb_w; x++) eb_lay[s][(uint64_t)y * eb_w + x] = zielpx[(uint64_t)y * c.w + x];
    eb_dirty_alles(); geaendert = 1;
    melde(leert ? "Bild als Ebene eingefuegt (Rueckgaengig-Liste wurde geleert)." : "Bild als Ebene eingefuegt.");
}

static int bestaetigen_verwerfen(void) {
    if (!geaendert || schliessen_warnung) return 1;
    schliessen_warnung = 1;
    melde("Ungespeicherte Aenderungen! Dasselbe nochmal = verwerfen.");
    return 0;
}

static void oeffnen_dialog(void) {
    if (!bestaetigen_verwerfen()) return;
    char p[260]; scopy(p, pfad[0] ? pfad : eigene_ordner(), 260);
    int r = datei_dialog(win, KLIENT_B, KLIENT_H, 0, "Oeffnen (EBN, BMP, PNG, JPG, GIF)", BILD_EXT, p);
    if (r < 0) { win_destroy(win); sys_exit(); }
    if (r == 1) oeffnen_pfad(p);
    dirty = 1;
}
static void speichern_unter(void) {
    char p[260]; scopy(p, pfad[0] ? pfad : eigene_ordner(), 260);
    int r = datei_dialog(win, KLIENT_B, KLIENT_H, 1, "Speichern unter (.EBN, alle Ebenen)", "EBN", p);
    if (r < 0) { win_destroy(win); sys_exit(); }
    if (r == 1) {
        if (ebn_speichern(p) == 0) { scopy(pfad, p, 260); geaendert = 0; schliessen_warnung = 0; titel_setzen(); melde("Gespeichert."); }
        else melde("Speichern fehlgeschlagen - Daten noch im Speicher!");
    }
    dirty = 1;
}
static void speichern(void) {
    if (!pfad[0]) { speichern_unter(); return; }
    if (ebn_speichern(pfad) == 0) { geaendert = 0; schliessen_warnung = 0; melde("Gespeichert."); }
    else melde("Speichern fehlgeschlagen - Daten noch im Speicher!");
}
static void exportieren(void) {
    char p[260];
    if (pfad[0]) { scopy(p, pfad, 260); int q = slen(p); while (q > 0 && p[q - 1] != '.' && p[q - 1] != '\\') q--; if (q > 0 && p[q - 1] == '.') { p[q] = 0; sapp(p, "PNG", 260); } }
    else scopy(p, eigene_ordner(), 260);
    int r = datei_dialog(win, KLIENT_B, KLIENT_H, 1, "Exportieren (PNG oder BMP, alle sichtbaren Ebenen)", "PNG;BMP", p);
    if (r < 0) { win_destroy(win); sys_exit(); }
    if (r == 1 && export_pfad(p) == 0) melde("Exportiert.");
    dirty = 1;
}
static void als_ebene_dialog(void) {
    char p[260]; scopy(p, eigene_ordner(), 260);
    int r = datei_dialog(win, KLIENT_B, KLIENT_H, 0, "Bild als neue Ebene einfuegen", IMG_EXT, p);
    if (r < 0) { win_destroy(win); sys_exit(); }
    if (r == 1) bild_als_ebene(p);
    dirty = 1;
}

/* ───────────── Bearbeiten ───────────── */
static void auswahl_rect(int* a, int* b, int* c, int* d) {
    if (sel_on) { *a = sx0; *b = sy0; *c = sx1; *d = sy1; } else { *a = 0; *b = 0; *c = eb_w; *d = eb_h; }
}
static void filter_anwenden(int kind) {
    int a, b, c, d; auswahl_rect(&a, &b, &c, &d);
    eb_undo_push(1);
    eb_filter(eb_act(), kind, a, b, c, d, zielpx);          /* zielpx = Zwischenpuffer fuer Weichzeichnen */
    geaendert = 1; dirty = 1;
}
static void auswahl_alles(void) { sel_on = 1; sx0 = sy0 = 0; sx1 = eb_w; sy1 = eb_h; dirty = 1; }
static void kopieren(int ausschneiden) {
    int a, b, c, d; auswahl_rect(&a, &b, &c, &d);
    eb_kopieren(eb_act(), a, b, c, d);
    if (eb_clip_w == 0) { melde("Nichts zu kopieren."); return; }
    if (ausschneiden) { eb_undo_push(1); eb_leeren(eb_act(), a, b, c, d); geaendert = 1; melde("Ausgeschnitten."); }
    else melde(sel_on ? "Kopiert." : "Ganze Ebene kopiert (keine Auswahl).");
    dirty = 1;
}
static void einfuegen(void) {
    if (eb_clip_w == 0) { melde("Zwischenablage leer."); return; }
    int x = sel_on ? sx0 : clampi(ox, 0, eb_w - 1), y = sel_on ? sy0 : clampi(oy, 0, eb_h - 1);
    eb_undo_push(1);
    eb_einfuegen(eb_act(), x, y);
    sel_on = 1; sx0 = x; sy0 = y; sx1 = eb_min(x + eb_clip_w, eb_w); sy1 = eb_min(y + eb_clip_h, eb_h);
    tool = T_VERSCH; geaendert = 1; melde("Eingefuegt - mit dem Verschieben-Werkzeug platzieren."); dirty = 1;
}
static void leeren(void) {
    int a, b, c, d; auswahl_rect(&a, &b, &c, &d);
    eb_undo_push(1); eb_leeren(eb_act(), a, b, c, d); geaendert = 1; dirty = 1;
}
static void rueckgaengig(int redo) {
    if (!eb_undo_redo(redo)) { melde(redo ? "Nichts zu wiederholen." : "Nichts rueckgaengig zu machen."); return; }
    geaendert = 1; schliessen_warnung = 0; melde(redo ? "Wiederholt." : "Rueckgaengig."); dirty = 1;
}
static void farben_tauschen(void) { uint32_t t = fg; fg = bg; bg = t; dirty = 1; }

/* Text auf die Leinwand setzen bzw. Ebene umbenennen */
static void eingabe_ok(void) {
    if (ptart == 2) { if (ptext[0]) { eb_prop_name(ptext); geaendert = 1; } }
    else if (ptext[0]) { eb_undo_push(1); eb_text(eb_act(), ptx, pty, ptext, text_skala(), fg, font_get_glyph); geaendert = 1; }
    modus = 0; ptext[0] = 0; ptn = 0; dirty = 1;
}
static void eingabe_abbruch(void) { modus = 0; ptext[0] = 0; ptn = 0; dirty = 1; }
static void eingabe_taste(int c) {
    if (c == 27) { eingabe_abbruch(); return; }
    if (c == '\n' || c == '\r') { eingabe_ok(); return; }
    if (c == '\b') { if (ptn) ptext[--ptn] = 0; dirty = 1; return; }
    if (c >= 32 && c < 127 && ptn < (ptart == 2 ? 22 : 60)) { ptext[ptn++] = (char)c; ptext[ptn] = 0; dirty = 1; }
}
static void neu_taste(int c) {
    int k = (c >= 'A' && c <= 'Z') ? c + 32 : c;
    if (c == 27) { modus = 0; dirty = 1; return; }
    if (k == 't') { neu_transparent = !neu_transparent; dirty = 1; return; }
    int w = 0, h = 0;
    if (c == '1') { w = 320; h = 240; } else if (c == '2') { w = 640; h = 480; } else if (c == '3') { w = 800; h = 600; } else if (c == '4') { w = 1024; h = 768; }
    if (!w) return;
    if (doc_neu(w, h, neu_transparent ? 0 : 0xFFFFFFFFu) != 0) { melde("Zu wenig Speicher fuer diese Groesse."); return; }
    modus = 0; dirty = 1;
}

static void ebene_waehlen(int d) { int j = eb_m.act + d; if (j >= 0 && j < eb_m.n) { eb_m.act = j; dirty = 1; } }
static void ebene_neu(int kopie) {
    int leert = eb_verlauf_wuerde_geleert();
    if (eb_ebene_neu(0, kopie) < 0) { melde("Keine weitere Ebene moeglich (Speicher)."); return; }
    geaendert = 1; melde(leert ? "Neue Ebene (Rueckgaengig-Liste wurde geleert)." : "Neue Ebene."); dirty = 1;
}
static void eingabe_start(int art) {
    modus = 1; ptart = art; ptext[0] = 0; ptn = 0;
    if (art == 2) { scopy(ptext, eb_actp()->name, 24); ptn = slen(ptext); }
    dirty = 1;
}

static void groesse_aendern(int d) { groesse_nr = clampi(groesse_nr + d, 0, NGR - 1); dirty = 1; }
static void pan(int dx, int dy) { ox += dx * ZD[zi] / ZN[zi]; oy += dy * ZD[zi] / ZN[zi]; ansicht_begrenzen(); dirty = 1; }

/* ───────────── Tastatur ───────────── */
static void taste(int c, int mod) {
    int strg = (mod & MOD_STRG) != 0, shift = (mod & MOD_SHIFT) != 0;
    int k = (c >= 'A' && c <= 'Z') ? c + 32 : c;
    meldung[0] = 0; dirty = 1;
    if (modus == 1) { eingabe_taste(c); return; }
    if (modus == 2) { neu_taste(c); return; }
    if (strg) {
        switch (k) {
            case 'n': if (bestaetigen_verwerfen()) { schliessen_warnung = 0; modus = 2; } return;
            case 'o': oeffnen_dialog(); return;
            case 's': speichern(); return;
            case 'w': speichern_unter(); return;
            case 'e': exportieren(); return;
            case 'l': als_ebene_dialog(); return;
            case 'z': rueckgaengig(0); return;
            case 'y': rueckgaengig(1); return;
            case 'c': kopieren(0); return;
            case 'x': kopieren(1); return;
            case 'v': einfuegen(); return;
            case 'a': auswahl_alles(); return;
            case 'd': sel_on = 0; return;
            case 'j': filter_anwenden(EB_F_INVERT); return;
            case 'g': filter_anwenden(EB_F_GRAU); return;
            case 'h': filter_anwenden(EB_F_HELLER); return;
            case 'k': filter_anwenden(EB_F_DUNKLER); return;
            case 'b': filter_anwenden(EB_F_WEICH); return;
            case 'm': filter_anwenden(EB_F_SPIEGEL_H); return;
            case 'f': filter_anwenden(EB_F_SPIEGEL_V); return;
        }
        return;
    }
    switch (c) {
        case 27: sel_on = 0; drag = 0; return;
        case KEY_ENTF: leeren(); return;
        case 0x0B: if (eb_ebene_schieben(1) == 0) geaendert = 1; return;
        case 0x0C: if (eb_ebene_schieben(-1) == 0) geaendert = 1; return;
        case KEY_LINKS: pan(shift ? -200 : -32, 0); return;
        case KEY_RECHTS: pan(shift ? 200 : 32, 0); return;
        case KEY_HOCH: pan(0, shift ? -200 : -32); return;
        case KEY_RUNTER: pan(0, shift ? 200 : 32); return;
        case '+': case '=': zoom_setzen(zi + 1); return;
        case '-': case '_': zoom_setzen(zi - 1); return;
        case '[': groesse_aendern(-1); return;
        case ']': groesse_aendern(1); return;
        case '<': eb_prop_deckkraft(-10); geaendert = 1; return;
        case '>': eb_prop_deckkraft(10); geaendert = 1; return;
        case ',': ebene_waehlen(-1); return;
        case '.': ebene_waehlen(1); return;
        case '1': zoom_setzen(2); return;
        case '2': einpassen(); return;
        case '9': tol = clampi(tol - 8, 0, 248); return;
        case '0': tol = clampi(tol + 8, 0, 248); return;
    }
    switch (k) {
        case 'p': tool = T_STIFT; return;
        case 'b': tool = T_PINSEL; return;
        case 'e': tool = T_RADIERER; return;
        case 'l': tool = T_LINIE; return;
        case 'r': tool = T_RECHT; return;
        case 'o': tool = T_ELLIPSE; return;
        case 'f': tool = T_FUELL; return;
        case 'i': tool = T_PIPETTE; return;
        case 's': tool = T_AUSW; return;
        case 'm': tool = T_VERSCH; return;
        case 't': tool = T_TEXT; return;
        case 'y': tool = T_HAND; return;
        case 'g': gefuellt = !gefuellt; return;
        case 'x': farben_tauschen(); return;
        case 'n': ebene_neu(0); return;
        case 'd': ebene_neu(1); return;
        case 'k': if (eb_ebene_loeschen() == 0) { geaendert = 1; melde("Ebene geloescht (Rueckgaengig moeglich)."); } else melde("Die letzte Ebene kann nicht geloescht werden."); return;
        case 'v': if (eb_ebene_vereinen() == 0) { geaendert = 1; melde("Nach unten vereint."); } else melde("Keine Ebene darunter."); return;
        case 'h': eb_prop_sichtbar(eb_m.act); geaendert = 1; return;
        case 'a': eingabe_start(2); return;
        case 'u': eb_prop_modus(); geaendert = 1; return;
    }
}

/* ───────────── Maus ───────────── */
static void farbe_aus_regler(int k, int x) {
    int v = clampi((x - SL_X) * 255 / (SL_W - 1), 0, 255);
    int sh = 16 - 8 * k;
    fg = (fg & ~(0xFFu << sh)) | ((uint32_t)v << sh) | 0xFF000000u;
    dirty = 1;
}
static void pinsel_punkt(int x0, int y0, int x1, int y1) {
    int rad = tool == T_RADIERER;
    uint32_t col = fg;
    eb_strich(eb_act(), x0, y0, x1, y1, groesse(), col, tool == T_STIFT || rad, rad);
}

static void leinwand_klick(int vx, int vy, int mod) {
    (void)mod;
    int cx = zu_leinwand_x(vx), cy = zu_leinwand_y(vy);
    lx = cx; ly = cy; dsx = dcx = cx; dsy = dcy = cy;
    if (tool != T_HAND && tool != T_PIPETTE && tool != T_AUSW && !eb_actp()->vis) melde("Hinweis: Die aktive Ebene ist unsichtbar.");
    switch (tool) {
        case T_STIFT: case T_PINSEL: case T_RADIERER:
            eb_undo_push(1); pinsel_punkt(cx, cy, cx, cy); geaendert = 1; drag = 1; break;
        case T_LINIE: case T_RECHT: case T_ELLIPSE: drag = 2; break;
        case T_FUELL: {
            if (cx < 0 || cy < 0 || cx >= eb_w || cy >= eb_h) break;
            eb_undo_push(1);
            int r = eb_fuellen(eb_act(), cx, cy, fg, tol);
            if (r == -1) melde("Fuellung zu komplex - abgebrochen (Rueckgaengig moeglich).");
            geaendert = 1; break;
        }
        case T_PIPETTE:
            if (cx >= 0 && cy >= 0 && cx < eb_w && cy < eb_h) {
                eb_comp_flush();
                uint32_t p = eb_comp[(uint64_t)cy * eb_w + cx], a = p >> 24;
                uint32_t r = (((p >> 16) & 255) * a + 255 * (255 - a)) / 255, g = (((p >> 8) & 255) * a + 255 * (255 - a)) / 255, b = ((p & 255) * a + 255 * (255 - a)) / 255;
                fg = 0xFF000000u | (r << 16) | (g << 8) | b;
            }
            break;
        case T_AUSW: drag = 3; break;
        case T_VERSCH: snap = eb_undo_push(1); drag = snap ? 4 : 0; if (!snap) melde("Kein Speicher fuer Verschieben-Schnappschuss."); break;
        case T_TEXT: ptx = cx; pty = cy; eingabe_start(1); break;
        case T_HAND: drag = 5; hand_x = vx; hand_y = vy; hand_ox = ox; hand_oy = oy; break;
    }
    dirty = 1;
}

static void klick(int x, int y) {
    schliessen_warnung = 0;
    if (y < LH) {
        int c, m, n; const lk_t* k = leiste_aktuell(&n);
        if (leiste_klick(k, n, KLIENT_B, x, y, &c, &m)) taste(c, m);
        dirty = 1; return;
    }
    if (modus != 0) return;
    int py = y - LH;
    if (x < VPW && py < VPH) { leinwand_klick(x, py, modifiers()); return; }
    if (x >= VPW) {                                        /* Ebenenliste */
        int row = (py - 22) / 22;
        if (py >= 22 && row >= 0 && row < eb_m.n) {
            int li = eb_m.n - 1 - row;
            if (x < VPW + 26) { eb_prop_sichtbar(li); geaendert = 1; } else eb_m.act = li;
            dirty = 1;
        }
        return;
    }
    /* Palette */
    int py2 = py - VPH;
    for (int i = 0; i < PAL_N; i++) {
        int sx = PAL_X + (i % 20) * PAL_SW, sy = 6 + (i / 20) * PAL_ZEILE;
        if (x >= sx && x < sx + PAL_SW - 2 && py2 >= sy && py2 < sy + PAL_ZEILE - 2) {
            uint32_t c = 0xFF000000u | PALETTE[i];
            if (modifiers() & MOD_SHIFT) bg = c; else fg = c;
            dirty = 1; return;
        }
    }
    for (int k = 0; k < 3; k++) {
        int sy = 3 + k * 16;
        if (x >= SL_X - 4 && x < SL_X + SL_W + 4 && py2 >= sy && py2 < sy + 14) { drag = 6 + k; farbe_aus_regler(k, x); return; }
    }
}

static void bewegung(int x, int y) {
    if (!drag) return;
    int py = y - LH;
    if (drag >= 6) { farbe_aus_regler(drag - 6, x); return; }
    int cx = zu_leinwand_x(x), cy = zu_leinwand_y(py);
    if (drag == 1) { pinsel_punkt(lx, ly, cx, cy); lx = cx; ly = cy; dirty = 1; }
    else if (drag == 2 || drag == 3) {
        if (modifiers() & MOD_SHIFT && drag == 2) {          /* Shift: Linie 45 Grad bzw. Quadrat/Kreis */
            int dx = cx - dsx, dy = cy - dsy;
            if (tool == T_LINIE) { if (eb_abs(dx) > 2 * eb_abs(dy)) dy = 0; else if (eb_abs(dy) > 2 * eb_abs(dx)) dx = 0; else { int m = eb_max(eb_abs(dx), eb_abs(dy)); dx = dx < 0 ? -m : m; dy = dy < 0 ? -m : m; } }
            else { int m = eb_max(eb_abs(dx), eb_abs(dy)); dx = dx < 0 ? -m : m; dy = dy < 0 ? -m : m; }
            cx = dsx + dx; cy = dsy + dy;
        }
        dcx = cx; dcy = cy; dirty = 1;
    }
    else if (drag == 4 && snap) {
        int dx = cx - dsx, dy = cy - dsy;
        eb_verschieben(eb_act(), snap, dx, dy, sel_on, sx0, sy0, sx1, sy1);
        dcx = cx; dcy = cy; dirty = 1;
    }
    else if (drag == 5) {
        ox = hand_ox - (x - hand_x) * ZD[zi] / ZN[zi]; oy = hand_oy - (py - hand_y) * ZD[zi] / ZN[zi];
        ansicht_begrenzen(); dirty = 1;
    }
}

static void loslassen(void) {
    int d = drag; drag = 0;
    if (d == 2) {
        eb_undo_push(1);
        uint32_t* L = eb_act();
        if (tool == T_LINIE) eb_strich(L, dsx, dsy, dcx, dcy, groesse(), fg, 1, 0);
        else if (tool == T_RECHT) { if (gefuellt) eb_rechteck_f(L, dsx, dsy, dcx, dcy, fg); else eb_rechteck_u(L, dsx, dsy, dcx, dcy, groesse(), fg); }
        else if (tool == T_ELLIPSE) eb_ellipse(L, dsx, dsy, dcx, dcy, groesse(), fg, gefuellt);
        geaendert = 1;
    } else if (d == 3) {
        int a0 = eb_min(dsx, dcx), b0 = eb_min(dsy, dcy), a1 = eb_max(dsx, dcx) + 1, b1 = eb_max(dsy, dcy) + 1;
        if (a1 - a0 < 2 && b1 - b0 < 2) sel_on = 0;
        else { sel_on = 1; sx0 = clampi(a0, 0, eb_w); sy0 = clampi(b0, 0, eb_h); sx1 = clampi(a1, 0, eb_w); sy1 = clampi(b1, 0, eb_h); if (sx1 <= sx0 || sy1 <= sy0) sel_on = 0; }
    } else if (d == 4) {
        int dx = dcx - dsx, dy = dcy - dsy;
        if (dx == 0 && dy == 0) eb_undo_pop();
        else { if (sel_on) { sx0 += dx; sx1 += dx; sy0 += dy; sy1 += dy; } geaendert = 1; }
        snap = 0;
    }
    dirty = 1;
}

/* ───────────── Start ───────────── */
void _start(void) {
    win = win_create("Paint mit Ebenen", 4, 4, KLIENT_B + 6, KLIENT_H + 24);
    if (win < 0) sys_exit();
    uint64_t tiers[3] = { 92ULL << 20, 48ULL << 20, 24ULL << 20 };
    uint8_t* mem = 0; uint64_t total = 0;
    for (int i = 0; i < 3 && !mem; i++) { total = tiers[i]; mem = (uint8_t*)sys_alloc(total / 4096); }
    if (!mem) {
        gfx_fill_rect(win, 0, 0, KLIENT_B, KLIENT_H, COLOR_GREY);
        gfx_draw_text(win, 10, 10, "Kein Speicher fuer Paint mit Ebenen.", COLOR_RED);
        gfx_flush();
        struct event e; while (evt_wait(&e)) if (e.type == EVT_CLOSE) break;
        win_destroy(win); sys_exit();
    }
    /* Aufteilung: Anzeigepuffer | Dateipuffer | Dekoder-Arbeitsspeicher | Dekoder-Ausgabe | Dokument-Pool */
    uint64_t vpb = (uint64_t)VPW * VPH * 4;
    ziel_cap = EB_MAXAREA;
    dat_cap = total >= (80ULL << 20) ? (8ULL << 20) : total >= (40ULL << 20) ? (4ULL << 20) : (2ULL << 20);
    arb_cap = total >= (80ULL << 20) ? (20ULL << 20) : total >= (40ULL << 20) ? (10ULL << 20) : (5ULL << 20);
    uint64_t pos = 0;
    vp = (uint32_t*)(mem + pos); pos += vpb;
    dat = mem + pos; pos += dat_cap;
    arb = mem + pos; pos += arb_cap;
    zielpx = (uint32_t*)(mem + pos); pos += ziel_cap * 4;
    pos = (pos + 4095) & ~4095ULL;
    eb_pool_init(mem + pos, total - pos - 4096);

    if (doc_neu(640, 480, 0xFFFFFFFFu) != 0) {
        gfx_fill_rect(win, 0, 0, KLIENT_B, KLIENT_H, COLOR_GREY);
        gfx_draw_text(win, 10, 10, "Zu wenig Speicher fuer ein Dokument.", COLOR_RED);
        gfx_flush();
        struct event e; while (evt_wait(&e)) if (e.type == EVT_CLOSE) break;
        win_destroy(win); sys_exit();
    }
    {   char a[264];
        if (start_arg(a, 264) > 0) oeffnen_pfad(a);          /* Doppelklick im Explorer */
    }
    struct event e;
    int laeuft = 1;
    while (laeuft) {
        if (drag) {
            if (!evt_poll(&e)) {
                if (!mouse_left_held()) loslassen();
                if (dirty) { zeichnen(); dirty = 0; }
                sys_sleep(8);
                continue;
            }
        } else evt_wait(&e);
        do {
            if (e.type == EVT_CLOSE) {
                if (geaendert && !schliessen_warnung) { schliessen_warnung = 1; melde("Ungespeichert! Fenster nochmal schliessen = verwerfen."); }
                else laeuft = 0;
            }
            else if (e.type == EVT_REDRAW) dirty = 1;
            else if (e.type == EVT_KEY) taste(e.param1, e.param2);
            else if (e.type == EVT_CLICK) klick(e.param1, e.param2);
            else if (e.type == EVT_MOVE) bewegung(e.param1, e.param2);
            else if (e.type == EVT_SCROLL) {   /* Mausrad = Zoom (hoch = vergroessern) */
                for (int d = e.param1; d < 0; d++) zoom_setzen(zi + 1);
                for (int d = e.param1; d > 0; d--) zoom_setzen(zi - 1);
                dirty = 1;
            }
        } while (laeuft && evt_poll(&e));
        if (drag && !mouse_left_held()) loslassen();
        if (dirty && laeuft) { zeichnen(); dirty = 0; }
    }
    win_destroy(win);
    sys_exit();
}
