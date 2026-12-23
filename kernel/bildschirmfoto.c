/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
#include "richtlinien.h"
#include "bildschirmfoto.h"
#include "framebuffer.h"
#include "font.h"
#include "heap.h"
#include "string.h"
#include "vfs.h"
#include "wm.h"
#include "cursor.h"
#include "clipboard.h"
#include "programme.h"
#include "konten.h"
#include "profil.h"

static volatile int angefordert = 0;
static int aktiv = 0, zieht = 0;
static uint32_t* snap = 0;           /* 0x00RRGGBB, Breite*Hoehe */
static uint32_t* zeile = 0;
static int32_t W, H, ax, ay, bx, by; /* Ankerpunkt und aktueller Punkt */
static int32_t mx_alt, my_alt;
static char meldung[96];

void bildschirmfoto_anfordern(void) { angefordert = 1; }
int bildschirmfoto_aktiv(void) { return aktiv; }

static void freigeben(void) { cursor_form_setzen(CURSOR_PFEIL);
    aktiv = 0; zieht = 0;
    if (snap) kfree(snap); snap = 0;
    if (zeile) kfree(zeile); zeile = 0;
    wm_mark_dirty();
}

void bildschirmfoto_tick(void) {
    if (!angefordert) return;
    angefordert = 0;
    if (aktiv) return;
    if (!richtlinie_erlaubt(RL_KEINE_BILDSCHIRMFOTOS)) return;   /* hier, nicht in der Tastatur-Unterbrechung */
    W = (int32_t)fb_desk_width(); H = (int32_t)fb_desk_height();
    snap = (uint32_t*)kmalloc((size_t)W * (size_t)H * 4); zeile = (uint32_t*)kmalloc((size_t)W * 4);
    if (!snap || !zeile) {
        if (snap) kfree(snap); if (zeile) kfree(zeile); snap = 0; zeile = 0;
        programm_hinweis_open("Bildschirmfoto", "Zu wenig Arbeitsspeicher fuer ein Bildschirmfoto.", "", "");
        return;
    }
    cursor_hide();
    wm_update();                         /* sauberes Bild ohne Zeiger im Zeichenpuffer */
    int swap = fb_get_swap_rb();
    for (int32_t y = 0; y < H; y++) for (int32_t x = 0; x < W; x++) {
        uint32_t p = fb_get_pixel((uint32_t)x, (uint32_t)y) & 0x00FFFFFF;
        if (swap) p = ((p & 0xFF) << 16) | (p & 0xFF00) | ((p >> 16) & 0xFF);
        snap[(size_t)y * (size_t)W + (size_t)x] = p;
    }
    aktiv = 1; zieht = 0; ax = ay = bx = by = 0; mx_alt = my_alt = -1;
    cursor_form_setzen(CURSOR_FADENKREUZ);
    wm_mark_dirty();
}

static void zahl(char* d, int* p, int v) { char t[12]; int l = 0; if (v <= 0) t[l++] = '0'; while (v > 0) { t[l++] = (char)('0' + v % 10); v /= 10; } while (l) d[(*p)++] = t[--l]; }
static void text_an(char* d, int* p, const char* s) { while (*s) d[(*p)++] = *s++; }

static void rechteck(int32_t* x0, int32_t* y0, int32_t* x1, int32_t* y1) {
    *x0 = ax < bx ? ax : bx; *x1 = ax < bx ? bx : ax; *y0 = ay < by ? ay : by; *y1 = ay < by ? by : ay;
}

/* Zielordner: der Bilderordner des angemeldeten Benutzers (C:\BENUTZER\<Name>\EIGENE\BILDER, wird bei Bedarf angelegt);
 * ohne angemeldeten Benutzer (oder wenn der Ordner nicht angelegt werden kann) C:\BILDER wie bisher. Rueckgabe: Pfad mit Backslash am Ende. */
static void foto_ordner(char* out, int max) {
    const char* wer = konten_aktueller_benutzer();
    if (wer && wer[0]) {
        char o[260]; profil_ordner_sicherstellen(wer); profil_ordner_pfad(wer, o, sizeof o);
        int l = (int)strlen(o); text_an(o, &l, "EIGENE"); o[l] = 0;
        if (!vfs_exists(o)) vfs_mkdir(o);
        text_an(o, &l, "\\BILDER"); o[l] = 0;
        if (!vfs_exists(o)) vfs_mkdir(o);
        if (vfs_exists(o) && l + 2 < max) { memcpy(out, o, (size_t)l); out[l] = '\\'; out[l + 1] = 0; return; }
    }
    vfs_mkdir("C:\\BILDER");
    memcpy(out, "C:\\BILDER\\", 10);
}

static int speichern(int32_t x0, int32_t y0, int32_t w, int32_t h, char* pfad_out) {
    char ordner[300]; foto_ordner(ordner, (int)sizeof ordner);
    int n = 1;
    for (; n < 10000; n++) {
        char p[330]; int l = 0; text_an(p, &l, ordner); text_an(p, &l, "FOTO");
        p[l++] = (char)('0' + n / 1000 % 10); p[l++] = (char)('0' + n / 100 % 10); p[l++] = (char)('0' + n / 10 % 10); p[l++] = (char)('0' + n % 10);
        text_an(p, &l, ".BMP"); p[l] = 0;
        struct vfs_dirent info; if (vfs_stat(p, &info) != 0) { memcpy(pfad_out, p, (size_t)l + 1); break; }
    }
    if (n >= 10000) return 0;
    if (vfs_create(pfad_out) != 0) return 0;
    int fd = vfs_open(pfad_out); if (fd < 0) return 0;
    uint32_t zl = (uint32_t)((w * 3 + 3) & ~3), groesse = 54 + zl * (uint32_t)h;
    uint8_t kopf[54]; memset(kopf, 0, sizeof kopf);
    kopf[0] = 'B'; kopf[1] = 'M';
    kopf[2] = (uint8_t)groesse; kopf[3] = (uint8_t)(groesse >> 8); kopf[4] = (uint8_t)(groesse >> 16); kopf[5] = (uint8_t)(groesse >> 24);
    kopf[10] = 54; kopf[14] = 40;
    kopf[18] = (uint8_t)w; kopf[19] = (uint8_t)(w >> 8); kopf[20] = (uint8_t)(w >> 16);
    kopf[22] = (uint8_t)h; kopf[23] = (uint8_t)(h >> 8); kopf[24] = (uint8_t)(h >> 16);
    kopf[26] = 1; kopf[28] = 24;
    uint32_t bild = zl * (uint32_t)h; kopf[34] = (uint8_t)bild; kopf[35] = (uint8_t)(bild >> 8); kopf[36] = (uint8_t)(bild >> 16); kopf[37] = (uint8_t)(bild >> 24);
    int ok = vfs_write(fd, kopf, 54) == 54;
    /* mehrere Zeilen je Schreibaufruf (ca. 64 KB) */
    int zeilen_je = (int)(65536 / zl); if (zeilen_je < 1) zeilen_je = 1;
    uint8_t* puf = (uint8_t*)kmalloc((size_t)zl * (size_t)zeilen_je);
    if (!puf) ok = 0;
    for (int32_t y = h - 1; ok && y >= 0;) {
        int k = 0;
        while (k < zeilen_je && y >= 0) {
            uint8_t* d = puf + (size_t)k * zl; const uint32_t* s = snap + (size_t)(y0 + y) * (size_t)W + (size_t)x0;
            for (int32_t x = 0; x < w; x++) { uint32_t p = s[x]; d[x * 3] = (uint8_t)p; d[x * 3 + 1] = (uint8_t)(p >> 8); d[x * 3 + 2] = (uint8_t)(p >> 16); }
            for (uint32_t q = (uint32_t)w * 3; q < zl; q++) d[q] = 0;
            k++; y--;
        }
        ok = vfs_write(fd, puf, (size_t)zl * (size_t)k) == (int)(zl * (uint32_t)k);
    }
    if (puf) kfree(puf);
    vfs_close(fd);
    return ok;
}

static void aufnehmen(int32_t x0, int32_t y0, int32_t x1, int32_t y1) {
    int32_t w = x1 - x0, h = y1 - y0;
    if (w < 1 || h < 1) return;
    char pfad[330]; int ok = speichern(x0, y0, w, h, pfad);
    clipboard_bild_setzen(snap, W, x0, y0, w, h);
    char z2[96]; int p = 0; text_an(z2, &p, "Ausschnitt "); zahl(z2, &p, w); text_an(z2, &p, " x "); zahl(z2, &p, h); text_an(z2, &p, " Punkte"); z2[p] = 0;
    freigeben();
    if (ok) {
        char z1[360]; int q = 0; text_an(z1, &q, "Gespeichert: "); text_an(z1, &q, pfad); z1[q] = 0;
        programm_hinweis_open("Bildschirmfoto", z1, z2, "Auch in der Zwischenablage.");
    } else {
        programm_hinweis_open("Bildschirmfoto", "Die Datei liess sich nicht speichern.", z2, "Er liegt trotzdem in der Zwischenablage.");
    }
}

void bildschirmfoto_maus(int32_t mx, int32_t my, uint8_t buttons, uint8_t prev) {
    if (!aktiv) return;
    cursor_form_setzen(CURSOR_FADENKREUZ);
    if (mx < 0) mx = 0; if (my < 0) my = 0; if (mx > W) mx = W; if (my > H) my = H;
    int links = buttons & 1, war = prev & 1;
    if (links && !war) { zieht = 1; ax = bx = mx; ay = by = my; }
    else if (links && zieht) { bx = mx; by = my; }
    else if (!links && war && zieht) {
        zieht = 0; bx = mx; by = my;
        int32_t x0, y0, x1, y1; rechteck(&x0, &y0, &x1, &y1);
        if (x1 - x0 >= 4 && y1 - y0 >= 4) { aufnehmen(x0, y0, x1, y1); return; }   /* zu klein = Versehen: weiter auswaehlen */
    }
    if (mx != mx_alt || my != my_alt || links != war) { mx_alt = mx; my_alt = my; wm_mark_dirty(); }
}

void bildschirmfoto_taste(char c) {
    if (!aktiv) return;
    if (c == 27) freigeben();                                      /* Esc */
    else if (c == '\n' || c == '\r') aufnehmen(0, 0, W, H);        /* Eingabetaste: ganzer Bildschirm */
}

static void beschriften(int32_t x, int32_t y, const char* t) {
    int n = (int)strlen(t);
    fb_fill_rect((uint32_t)x, (uint32_t)y, (uint32_t)(n * FONT_WIDTH + 8), FONT_HEIGHT + 4, 0x00FFFFE1);
    fb_draw_rect((uint32_t)x, (uint32_t)y, (uint32_t)(n * FONT_WIDTH + 8), FONT_HEIGHT + 4, 0x00000000);
    for (int i = 0; i < n; i++) {
        const uint8_t* g = font_get_glyph(t[i]); if (!g) continue;
        for (int gy = 0; gy < FONT_HEIGHT; gy++) for (int gx = 0; gx < FONT_WIDTH; gx++)
            if (g[gy] & (0x80 >> gx)) fb_put_pixel((uint32_t)(x + 4 + i * FONT_WIDTH + gx), (uint32_t)(y + 2 + gy), 0x00000000);
    }
}

void bildschirmfoto_zeichnen(void) {
    if (!aktiv || !snap || !zeile) return;
    int32_t x0 = 0, y0 = 0, x1 = 0, y1 = 0; if (zieht) rechteck(&x0, &y0, &x1, &y1);
    for (int32_t y = 0; y < H; y++) {
        const uint32_t* s = snap + (size_t)y * (size_t)W;
        int innen_y = zieht && y >= y0 && y < y1;
        for (int32_t x = 0; x < W; x++) {
            uint32_t p = s[x];
            zeile[x] = (innen_y && x >= x0 && x < x1) ? p : ((p >> 1) & 0x007F7F7F);
        }
        fb_blit_rgb(0, y, zeile, (uint32_t)W, 1);
    }
    if (zieht && x1 > x0 && y1 > y0) {
        fb_draw_rect((uint32_t)x0, (uint32_t)y0, (uint32_t)(x1 - x0), (uint32_t)(y1 - y0), 0x00FFFFFF);
        if (x0 > 0 && y0 > 0) fb_draw_rect((uint32_t)(x0 - 1), (uint32_t)(y0 - 1), (uint32_t)(x1 - x0 + 2), (uint32_t)(y1 - y0 + 2), 0x00000000);
        char t[32]; int p = 0; zahl(t, &p, x1 - x0); text_an(t, &p, " x "); zahl(t, &p, y1 - y0); t[p] = 0;
        int32_t ty = y1 + 4 + FONT_HEIGHT + 4 < H ? y1 + 4 : (y0 - FONT_HEIGHT - 8 > 0 ? y0 - FONT_HEIGHT - 8 : y0 + 4);
        int32_t tx = x0 + (int32_t)strlen(t) * FONT_WIDTH + 8 < W ? x0 : W - (int32_t)strlen(t) * FONT_WIDTH - 8;
        beschriften(tx, ty, t);
    } else {
        beschriften(W / 2 - 230, 20, "Bereich mit der Maus aufziehen   Eingabetaste: ganzer Bildschirm   Esc: abbrechen");
    }
}
