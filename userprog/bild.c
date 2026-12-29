/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
/*
 * bild.c — Bildbetrachter fuer Win95OS.
 *
 * Formate: BMP, PNG, JPEG (Baseline), GIF (erstes Bild) — siehe userlib/bilddec.h.
 * Anzeige: einpassen / Zoom / Verschieben (Maus ziehen oder Pfeile), Drehen, Spiegeln,
 * Blaettern im Ordner, Diashow, Info, Speichern als BMP (so wie angezeigt).
 *
 * Alle Tasten gibt es auch als Knoepfe in der Werkzeugleiste (userlib/leiste.h); ein Knopf ruft
 * dieselbe taste()-Funktion auf wie die Tastatur.
 *
 * Tasten:
 *   Strg+O          Bild oeffnen              Strg+S   als BMP speichern (wie angezeigt)
 *   Leertaste / Bild-ab / Pfeil rechts*   naechstes Bild
 *   Rueck / Bild-auf / Pfeil links*       voriges Bild     (*nur wenn das Bild ganz sichtbar ist)
 *   Pos1 / Ende     erstes / letztes Bild     Pfeile   verschieben (Shift = grosse Schritte)
 *   + / -           Zoom                      0 einpassen      1 = 100 %
 *   R / L           90 Grad rechts / links    H / V   waagerecht / senkrecht spiegeln
 *   I               Info ein/aus              S   Diashow (alle 3 s)     Esc  Diashow aus
 *   Maus: ziehen = verschieben, Doppelklick = einpassen <-> 100 %
 */
#include "w95lib.h"
#include "dateidialog.h"
#include "leiste.h"
#include "bilddec.h"

#define VW 760
#define VH 500
#define STAT_H 24
#define KLIENT_B VW
#define LH LK_H(1)              /* Hoehe der Werkzeugleiste (1 Zeile) */
#define KLIENT_H (LH + VH + STAT_H)
#define EXT_LISTE "BMP;PNG;JPG;JPEG;GIF"
#define MAXF 600

static int win;
static uint8_t* dat; static uint64_t dat_cap;
static uint8_t* arb; static uint64_t arb_cap;
static uint32_t* img; static uint64_t img_cap;
static uint32_t* vp;

static int iw, ih, geladen;
static const char* fmt_text;
static char fehler[96];
static char pfad[260];
static uint64_t datei_groesse;

static float zoom = 1.0f, cx, cy;
static int rot, flip_h, flip_v, fitmodus = 1, info, diashow;
static int dirty = 1;
static uint64_t dia_t0;

/* Ordnerliste */
static char liste[MAXF][48]; static int nliste, cur;

/* ───────────── kleine Hilfen ───────────── */
static int slen(const char* s) { int n = 0; while (s[n]) n++; return n; }
static void scopy(char* d, const char* s, int max) { int i = 0; while (s[i] && i < max - 1) { d[i] = s[i]; i++; } d[i] = 0; }
static void sapp(char* d, const char* s, int max) { int n = slen(d); int i = 0; while (s[i] && n < max - 1) d[n++] = s[i++]; d[n] = 0; }
static int utoa(char* b, uint64_t v) { char t[24]; int l = 0, p = 0; if (!v) t[l++] = '0'; while (v) { t[l++] = (char)('0' + v % 10); v /= 10; } while (l) b[p++] = t[--l]; b[p] = 0; return p; }
static char gross(char c) { return (c >= 'a' && c <= 'z') ? (char)(c - 32) : c; }
static int scmp_ci(const char* a, const char* b) { while (*a && gross(*a) == gross(*b)) { a++; b++; } return (unsigned char)gross(*a) - (unsigned char)gross(*b); }
static int dispw(void) { return (rot & 1) ? ih : iw; }
static int disph(void) { return (rot & 1) ? iw : ih; }
static int ifloor(float x) { int i = (int)x; return (float)i > x ? i - 1 : i; }

static int k_info(void) { return info; }
static int k_dia(void) { return diashow; }
static int k_bild(void) { return geladen; }
static int k_mehrere(void) { return nliste > 1; }
static int k_speichern(void) { return geladen; }
static int k_drucken(void) { return geladen; }
/* Drucken: das Bild so, wie es gedreht/gespiegelt angezeigt wird, an den Druckdialog des Systems geben */
static uint32_t* dr_puf; static uint64_t dr_cap;
static void drucken(void) {
    if (!geladen) return;
    int w = dispw(), h = disph();
    uint64_t bytes = (uint64_t)w * (uint64_t)h * 4;
    const uint32_t* q = img;
    if (rot || flip_h || flip_v) {
        if (dr_cap < bytes) { dr_puf = (uint32_t*)sys_alloc((bytes + 4095) / 4096); dr_cap = dr_puf ? ((bytes + 4095) / 4096) * 4096 : 0; }
        if (!dr_puf) { scopy(fehler, "Nicht genug Speicher zum Drucken.", 96); return; }
        for (int y = 0; y < h; y++) for (int x = 0; x < w; x++) {
            int u = flip_h ? w - 1 - x : x, v = flip_v ? h - 1 - y : y;
            int sx, sy;
            switch (rot & 3) { case 0: sx = u; sy = v; break; case 1: sx = v; sy = ih - 1 - u; break; case 2: sx = iw - 1 - u; sy = ih - 1 - v; break; default: sx = iw - 1 - v; sy = u; break; }
            dr_puf[(uint64_t)y * w + x] = img[(uint64_t)sy * iw + sx];
        }
        q = dr_puf;
    }
    const char* n = pfad; for (const char* t = pfad; *t; t++) if (*t == '\\' || *t == '/') n = t + 1;
    if (druck_bild(*n ? n : "Bild", q, w, h) != 0) scopy(fehler, "Drucken nicht moeglich.", 96);
}
/* Jeder Knopf = eine Taste (siehe Tastenliste oben) */
static const lk_t KNOEPFE[] = {
    { "Oeffnen", 'o', MOD_STRG, 0, 0 }, { "Speichern", 's', MOD_STRG, 0, k_speichern }, { "Drucken", 'p', MOD_STRG, 0, k_drucken },
    LK_TRENNER,
    { "|<", KEY_POS1, 0, 0, k_mehrere }, { "<", '\b', 0, 0, k_mehrere }, { ">", ' ', 0, 0, k_mehrere }, { ">|", KEY_ENDE, 0, 0, k_mehrere },
    LK_TRENNER,
    { "+", '+', 0, 0, k_bild }, { "-", '-', 0, 0, k_bild }, { "Einpassen", '0', 0, 0, k_bild }, { "100%", '1', 0, 0, k_bild },
    LK_TRENNER,
    { "Rechts", 'r', 0, 0, k_bild }, { "Links", 'l', 0, 0, k_bild }, { "Horiz.", 'h', 0, 0, k_bild }, { "Vert.", 'v', 0, 0, k_bild },
    LK_TRENNER,
    { "Info", 'i', 0, k_info, 0 }, { "Diashow", 's', 0, k_dia, k_bild },
};
#define NK LK_N(KNOEPFE)

/* ───────────── Ansicht ───────────── */
static void einpassen(void) {
    int dw = dispw(), dh = disph();
    float zx = (float)VW / (float)dw, zy = (float)VH / (float)dh;
    zoom = zx < zy ? zx : zy;
    if (zoom > 1.0f) zoom = 1.0f;
    cx = (float)dw / 2; cy = (float)dh / 2;
    fitmodus = 1;
}
static void pan_begrenzen(void) {
    float dw = (float)dispw(), dh = (float)disph();
    float hw = (float)VW / zoom / 2, hh = (float)VH / zoom / 2;
    if (dw <= 2 * hw) cx = dw / 2; else { if (cx < hw) cx = hw; if (cx > dw - hw) cx = dw - hw; }
    if (dh <= 2 * hh) cy = dh / 2; else { if (cy < hh) cy = hh; if (cy > dh - hh) cy = dh - hh; }
}
static void zoom_setzen(float z) {
    if (z < 1.0f / 32) z = 1.0f / 32;
    if (z > 32.0f) z = 32.0f;
    zoom = z; fitmodus = 0; pan_begrenzen();
}
static int ganz_sichtbar(void) { return (float)dispw() * zoom <= (float)VW + 0.5f && (float)disph() * zoom <= (float)VH + 0.5f; }

/* Pixel der Anzeige (u,v in angezeigten Bildkoordinaten) -> Quellpixel */
static int quell(float u, float v, uint32_t* out) {
    int dw = dispw(), dh = disph();
    if (flip_h) u = (float)dw - u;
    if (flip_v) v = (float)dh - v;
    float x, y;
    switch (rot & 3) {
        case 0: x = u; y = v; break;
        case 1: x = v; y = (float)ih - u; break;
        case 2: x = (float)iw - u; y = (float)ih - v; break;
        default: x = (float)iw - v; y = u; break;
    }
    if (x < 0 || y < 0) return 0;
    int ix = (int)x, iy = (int)y;
    if (ix >= iw || iy >= ih) return 0;
    *out = img[(uint64_t)iy * iw + ix];
    return 1;
}

static void bild_zeichnen(void) {
    const uint32_t BG = 0x00303030;
    if (!geladen) { for (int i = 0; i < VW * VH; i++) vp[i] = BG; return; }
    int k = 1;
    if (zoom < 1.0f) { k = (int)(1.0f / zoom + 0.999f); if (k > 4) k = 4; }
    float ox = cx - (float)VW / zoom / 2, oy = cy - (float)VH / zoom / 2;
    float inv = 1.0f / zoom;
    for (int py = 0; py < VH; py++) {
        for (int px = 0; px < VW; px++) {
            uint32_t chk = (((px >> 3) + (py >> 3)) & 1) ? 0xCC : 0x99;
            int bgr = 0x30, bgg = 0x30, bgb = 0x30;
            uint32_t col;
            int taps = k * k, sa = 0, sr = 0, sg = 0, sb = 0, inside = 0;
            for (int ty = 0; ty < k; ty++) for (int tx = 0; tx < k; tx++) {
                float u = ox + ((float)px + ((float)tx + 0.5f) / (float)k) * inv;
                float v = oy + ((float)py + ((float)ty + 0.5f) / (float)k) * inv;
                if (quell(u, v, &col)) {
                    int a = (int)(col >> 24);
                    sa += a; sr += (int)((col >> 16) & 255) * a; sg += (int)((col >> 8) & 255) * a; sb += (int)(col & 255) * a; inside++;
                }
            }
            if (!inside) { vp[py * VW + px] = BG; continue; }
            int tot = taps * 255;
            int fullcov = (sa == tot);
            int r, g, b;
            if (fullcov) { r = sr / tot; g = sg / tot; b = sb / tot; }
            else {
                /* teilweise transparent/ausserhalb: ueber Schachbrett (innen) bzw. Hintergrund (aussen) */
                int br = bgr, bg = bgg, bb = bgb;
                if (inside == taps) { br = bg = bb = (int)chk; }
                r = (br * (tot - sa) + sr) / tot; g = (bg * (tot - sa) + sg) / tot; b = (bb * (tot - sa) + sb) / tot;
            }
            vp[py * VW + px] = ((uint32_t)r << 16) | ((uint32_t)g << 8) | (uint32_t)b;
        }
    }
}

static void textbox(int x, int y, const char* t) {
    int w = slen(t) * 8 + 8;
    gfx_fill_rect(win, x, y, w, 20, 0x00FFFFE1);
    gfx_draw_rect(win, x, y, w, 20, COLOR_BLACK);
    gfx_draw_text(win, x + 4, y + 2, t, COLOR_BLACK);
}

static void alles_zeichnen(void) {
    bild_zeichnen();
    zeiger_bereich(0, LH, VW, VH, ZG_HAND);   /* Bild lässt sich ziehen */
    gfx_blit(win, 0, LH, VW, VH, vp);
    leiste_zeichnen(win, KNOEPFE, NK, KLIENT_B);
    if (!geladen) {
        const char* t = fehler[0] ? fehler : "Knopf Oeffnen oder Strg+O: Bild oeffnen (BMP, PNG, JPEG, GIF)";
        int w = slen(t) * 8;
        gfx_draw_text(win, (VW - w) / 2, LH + VH / 2 - 8, t, fehler[0] ? rgb(255, 120, 120) : COLOR_GREY);
    }
    if (geladen && info) {
        char t[96]; int y = LH + 8;
        scopy(t, "Datei:   ", 96); { int p = slen(pfad), q = p; while (q > 0 && pfad[q - 1] != '\\') q--; sapp(t, pfad + q, 96); } textbox(8, y, t); y += 22;
        scopy(t, "Format:  ", 96); sapp(t, fmt_text ? fmt_text : "?", 96); textbox(8, y, t); y += 22;
        scopy(t, "Groesse: ", 96); { char n[24]; utoa(n, (uint64_t)iw); sapp(t, n, 96); sapp(t, " x ", 96); utoa(n, (uint64_t)ih); sapp(t, n, 96); sapp(t, " Pixel", 96); } textbox(8, y, t); y += 22;
        scopy(t, "Datei:   ", 96); { char n[24]; utoa(n, (datei_groesse + 1023) / 1024); sapp(t, n, 96); sapp(t, " KB", 96); } textbox(8, y, t); y += 22;
        scopy(t, "Drehung: ", 96); { char n[24]; utoa(n, (uint64_t)(rot * 90)); sapp(t, n, 96); sapp(t, " Grad", 96); if (flip_h) sapp(t, ", H gespiegelt", 96); if (flip_v) sapp(t, ", V gespiegelt", 96); } textbox(8, y, t);
    }
    /* Statuszeile */
    gfx_fill_rect(win, 0, LH + VH, VW, STAT_H, COLOR_GREY);
    gfx_draw_bevel(win, 0, LH + VH, VW, STAT_H, 0);
    char s[160]; s[0] = 0;
    if (geladen) {
        int p = slen(pfad), q = p; while (q > 0 && pfad[q - 1] != '\\') q--;
        sapp(s, pfad + q, 160); sapp(s, "  |  ", 160);
        char n[24]; utoa(n, (uint64_t)iw); sapp(s, n, 160); sapp(s, "x", 160); utoa(n, (uint64_t)ih); sapp(s, n, 160);
        sapp(s, "  |  ", 160); utoa(n, (uint64_t)(zoom * 100.0f + 0.5f)); sapp(s, n, 160); sapp(s, "%", 160);
        if (nliste > 1) { sapp(s, "  |  ", 160); utoa(n, (uint64_t)(cur + 1)); sapp(s, n, 160); sapp(s, "/", 160); utoa(n, (uint64_t)nliste); sapp(s, n, 160); }
        if (diashow) sapp(s, "  |  Diashow", 160);
    } else sapp(s, "Kein Bild geladen", 160);
    gfx_draw_text(win, 8, LH + VH + 4, s, COLOR_BLACK);
}

/* ───────────── Ordnerliste ───────────── */
static void liste_bauen(void) {
    nliste = 0; cur = 0;
    int p = slen(pfad); while (p > 0 && pfad[p - 1] != '\\') p--;
    char ordner[260]; scopy(ordner, pfad, 260);
    if (p <= 3) ordner[p] = 0; else ordner[p - 1] = 0;
    int h = dir_open(ordner);
    if (h < 0) return;
    static struct dir_eintrag e;
    while (nliste < MAXF && dir_read(h, &e) == 0) {
        if (e.attribute & 0x10) continue;
        if (slen(e.name) >= 48) continue;
        if (!dd_endet_mit(e.name, EXT_LISTE)) continue;
        int pos = nliste;
        while (pos > 0 && scmp_ci(liste[pos - 1], e.name) > 0) { scopy(liste[pos], liste[pos - 1], 48); pos--; }
        scopy(liste[pos], e.name, 48); nliste++;
    }
    dir_close(h);
    for (int i = 0; i < nliste; i++) if (scmp_ci(liste[i], pfad + p) == 0) cur = i;
}

static void pfad_aus_liste(int i, char* out) {
    int p = slen(pfad); while (p > 0 && pfad[p - 1] != '\\') p--;
    scopy(out, pfad, 260); out[p] = 0; sapp(out, liste[i], 260);
}

/* ───────────── Laden ───────────── */
static int bild_laden(const char* p) {
    fehler[0] = 0;
    gfx_fill_rect(win, 0, LH + VH, VW, STAT_H, COLOR_GREY);
    gfx_draw_text(win, 8, LH + VH + 4, "Lade ...", COLOR_BLACK);
    gfx_flush();
    int fd = file_open(p);
    if (fd < 0) { geladen = 0; scopy(fehler, "Datei konnte nicht geoeffnet werden.", 96); return -1; }
    uint64_t n = 0;
    for (;;) {
        if (n >= dat_cap) { file_close(fd); geladen = 0; scopy(fehler, "Datei zu gross.", 96); return -1; }
        uint64_t c = dat_cap - n; if (c > 65536) c = 65536;
        int r = file_read(fd, dat + n, (size_t)c);
        if (r <= 0) break;
        n += (uint64_t)r;
    }
    file_close(fd);
    datei_groesse = n;
    bd_t c = { 0 };
    c.d = dat; c.n = n; c.arb = arb; c.arb_n = arb_cap; c.ziel = img; c.ziel_px = img_cap;
    int r = bild_dekodieren(&c);
    if (r) { geladen = 0; scopy(fehler, c.fehler ? c.fehler : "Dekodierfehler", 96); return -1; }
    iw = c.w; ih = c.h; fmt_text = c.format; geladen = 1;
    scopy(pfad, p, 260);
    rot = 0; flip_h = flip_v = 0;
    einpassen();
    return 0;
}

static void springen(int richtung) {      /* +1 / -1, mit Umlauf */
    if (nliste < 1) return;
    int i = (cur + richtung + nliste) % nliste;
    char p[260]; pfad_aus_liste(i, p);
    int alt = cur; cur = i;
    int rot_alt = rot, fh_alt = flip_h, fv_alt = flip_v; (void)rot_alt; (void)fh_alt; (void)fv_alt;
    if (bild_laden(p) != 0) { scopy(pfad, p, 260); (void)alt; }
}

/* ───────────── Speichern als BMP ───────────── */
static int als_bmp_speichern(const char* p) {
    int dw = dispw(), dh = disph();
    uint32_t stride = ((uint32_t)dw * 3 + 3) & ~3u;
    uint64_t gesamt = 54 + (uint64_t)stride * dh;
    file_delete(p);
    if (file_create(p) != 0) return -1;
    int fd = file_open(p);
    if (fd < 0) return -1;
    uint8_t kopf[54]; for (int i = 0; i < 54; i++) kopf[i] = 0;
    kopf[0] = 'B'; kopf[1] = 'M';
    kopf[2] = (uint8_t)gesamt; kopf[3] = (uint8_t)(gesamt >> 8); kopf[4] = (uint8_t)(gesamt >> 16); kopf[5] = (uint8_t)(gesamt >> 24);
    kopf[10] = 54; kopf[14] = 40;
    kopf[18] = (uint8_t)dw; kopf[19] = (uint8_t)(dw >> 8); kopf[20] = (uint8_t)(dw >> 16);
    kopf[22] = (uint8_t)dh; kopf[23] = (uint8_t)(dh >> 8); kopf[24] = (uint8_t)(dh >> 16);
    kopf[26] = 1; kopf[28] = 24;
    if (file_write(fd, kopf, 54) != 54) { file_close(fd); return -1; }
    uint8_t* zeile = (uint8_t*)vp;       /* Platz im Anzeigepuffer wiederverwenden (>= 64 KB) */
    for (int y = dh - 1; y >= 0; y--) {
        for (uint32_t i = 0; i < stride; i++) zeile[i] = 0;
        for (int x = 0; x < dw; x++) {
            uint32_t col; int in = quell((float)x + 0.5f, (float)y + 0.5f, &col);
            int a = in ? (int)(col >> 24) : 255;
            int r = in ? (int)((col >> 16) & 255) : 255, g = in ? (int)((col >> 8) & 255) : 255, b = in ? (int)(col & 255) : 255;
            zeile[x * 3] = (uint8_t)((b * a + 255 * (255 - a)) / 255);
            zeile[x * 3 + 1] = (uint8_t)((g * a + 255 * (255 - a)) / 255);
            zeile[x * 3 + 2] = (uint8_t)((r * a + 255 * (255 - a)) / 255);
        }
        if (file_write(fd, zeile, stride) != (int)stride) { file_close(fd); return -1; }
    }
    file_close(fd);
    return 0;
}

/* ───────────── Bedienung ───────────── */
static void oeffnen_dialog(void) {
    char p[260]; scopy(p, pfad[0] ? pfad : eigene_ordner(), 260);
    int r = datei_dialog(win, KLIENT_B, KLIENT_H, 0, "Bild oeffnen", EXT_LISTE, p);
    if (r < 0) { win_destroy(win); sys_exit(); }
    if (r == 1) { scopy(pfad, p, 260); liste_bauen(); bild_laden(p); }
    dirty = 1;
}
static void speichern_dialog(void) {
    if (!geladen) return;
    char p[260]; scopy(p, pfad, 260);
    { int q = slen(p); while (q > 0 && p[q - 1] != '.' && p[q - 1] != '\\') q--; if (q > 0 && p[q - 1] == '.') { p[q] = 0; sapp(p, "BMP", 260); } }
    int r = datei_dialog(win, KLIENT_B, KLIENT_H, 1, "Als BMP speichern", "BMP", p);
    if (r < 0) { win_destroy(win); sys_exit(); }
    if (r == 1) { if (als_bmp_speichern(p) != 0) scopy(fehler, "Speichern fehlgeschlagen.", 96); }
    dirty = 1;
}

static void pan(float dx, float dy) { cx += dx / zoom; cy += dy / zoom; fitmodus = 0; pan_begrenzen(); }

static void taste(int c, int mod) {
    int strg = (mod & MOD_STRG) != 0, shift = (mod & MOD_SHIFT) != 0;
    int lc = (c >= 'A' && c <= 'Z') ? c + 32 : c;
    dirty = 1;
    if (strg) {
        if (lc == 'o') oeffnen_dialog();
        else if (lc == 's') speichern_dialog();
        else if (lc == 'p') drucken();
        return;
    }
    float schritt = shift ? 200.0f : 48.0f;
    switch (c) {
        case 27: diashow = 0; return;
        case ' ': case 0x0C: springen(1); return;
        case '\b': case 0x0B: springen(-1); return;
        case KEY_POS1: if (nliste) { cur = nliste - 1; springen(1); } return;
        case KEY_ENDE: if (nliste) { cur = 0; springen(-1); } return;
        case KEY_LINKS:  if (ganz_sichtbar()) springen(-1); else pan(-schritt, 0); return;
        case KEY_RECHTS: if (ganz_sichtbar()) springen(1); else pan(schritt, 0); return;
        case KEY_HOCH:   pan(0, -schritt); return;
        case KEY_RUNTER: pan(0, schritt); return;
    }
    if (!geladen) { if (lc == 'i') info = !info; return; }
    switch (lc) {
        case '+': case '=': zoom_setzen(zoom * 1.25f); break;
        case '-': case '_': zoom_setzen(zoom / 1.25f); break;
        case '0': einpassen(); break;
        case '1': zoom_setzen(1.0f); break;
        case 'r': rot = (rot + 1) & 3; if (fitmodus) einpassen(); else { float t = cx; cx = cy; cy = t; pan_begrenzen(); } break;
        case 'l': rot = (rot + 3) & 3; if (fitmodus) einpassen(); else { float t = cx; cx = cy; cy = t; pan_begrenzen(); } break;
        case 'h': flip_h = !flip_h; break;
        case 'v': flip_v = !flip_v; break;
        case 'i': info = !info; break;
        case 's': diashow = !diashow; dia_t0 = sys_get_ticks(); break;
    }
}

static int drag, drag_x, drag_y; static float drag_cx, drag_cy;
static uint64_t letzter_klick; static int letzt_x, letzt_y;

static void klick(int x, int y) {
    if (y < LH) {                                   /* Werkzeugleiste */
        int c, m;
        if (leiste_klick(KNOEPFE, NK, KLIENT_B, x, y, &c, &m)) taste(c, m);
        dirty = 1; return;
    }
    y -= LH;
    if (y >= VH || !geladen) return;
    uint64_t t = sys_get_ticks();
    if (t - letzter_klick < 40 && x - letzt_x < 6 && letzt_x - x < 6 && y - letzt_y < 6 && letzt_y - y < 6) {
        if (fitmodus || zoom < 1.0f) {   /* auf 100 % an der Klickstelle */
            float u = cx + ((float)x - VW / 2) / zoom, v = cy + ((float)y - VH / 2) / zoom;
            zoom_setzen(1.0f); cx = u; cy = v; pan_begrenzen();
        } else einpassen();
        letzter_klick = 0; dirty = 1; return;
    }
    letzter_klick = t; letzt_x = x; letzt_y = y;
    drag = 1; drag_x = x; drag_y = y; drag_cx = cx; drag_cy = cy;
}
static void bewegung(int x, int y) {
    if (!drag) return;
    if (!mouse_left_held()) { drag = 0; return; }
    cx = drag_cx - (float)(x - drag_x) / zoom; cy = drag_cy - (float)(y - drag_y) / zoom;
    fitmodus = 0; pan_begrenzen(); dirty = 1;
}

/* ───────────── Start ───────────── */
void _start(void) {
    win = win_create("Bildbetrachter", 20, 8, KLIENT_B + 6, KLIENT_H + 24);
    if (win < 0) sys_exit();
    uint64_t versuche[3] = { 92ULL << 20, 48ULL << 20, 20ULL << 20 };
    uint8_t* mem = 0; uint64_t total = 0;
    for (int i = 0; i < 3 && !mem; i++) { total = versuche[i]; mem = (uint8_t*)sys_alloc(total / 4096); }
    if (!mem) {
        gfx_fill_rect(win, 0, 0, KLIENT_B, KLIENT_H, COLOR_GREY);
        gfx_draw_text(win, 10, 10, "Kein Speicher fuer den Bildbetrachter.", COLOR_RED);
        gfx_flush();
        struct event e; while (evt_wait(&e)) if (e.type == EVT_CLOSE) break;
        win_destroy(win); sys_exit();
    }
    uint64_t vpb = (uint64_t)VW * VH * 4;
    dat_cap = (total / 8) & ~4095ULL;
    img_cap = ((total * 4 / 10) & ~4095ULL) / 4;
    arb_cap = total - dat_cap - img_cap * 4 - vpb - 4096;
    dat = mem; arb = mem + dat_cap; img = (uint32_t*)(mem + dat_cap + arb_cap); vp = (uint32_t*)((uint8_t*)img + img_cap * 4);

    {   char a[264];
        if (start_arg(a, 264) > 0) {
            int dr = (a[0] == '*' && a[1] == 'P' && a[2] == ' ');   /* Explorer: "Drucken" */
            scopy(pfad, dr ? a + 3 : a, 260); liste_bauen(); bild_laden(pfad);
            if (dr && geladen) drucken();
        }
    }
    struct event e;
    int laeuft = 1;
    while (laeuft) {
        evt_wait(&e);
        do {
            if (e.type == EVT_CLOSE) laeuft = 0;
            else if (e.type == EVT_REDRAW) {
                dirty = 1;
                if (diashow && sys_get_ticks() - dia_t0 >= 300) { dia_t0 = sys_get_ticks(); springen(1); }
            }
            else if (e.type == EVT_KEY) taste(e.param1, e.param2);
            else if (e.type == EVT_CLICK) klick(e.param1, e.param2);
            else if (e.type == EVT_MOVE) bewegung(e.param1, e.param2);
            else if (e.type == EVT_SCROLL && geladen) {   /* Mausrad = Zoom (hoch = vergroessern) */
                for (int d = e.param1; d < 0; d++) zoom_setzen(zoom * 1.25f);
                for (int d = e.param1; d > 0; d--) zoom_setzen(zoom / 1.25f);
                dirty = 1;
            }
        } while (laeuft && evt_poll(&e));
        if (dirty && laeuft) { alles_zeichnen(); dirty = 0; }
    }
    win_destroy(win);
    sys_exit();
}
