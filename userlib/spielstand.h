/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2027 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
/* spielstand.h - Spielstaende fuer die Spiele (ab v0.3.5): eine Datei je Stand, gewaehlt im Dateidialog.
 * Ordner: installiertes Paket -> sein Datenordner (C:\DATEN\<Name> bzw. beim Benutzer), lose .elf ->
 * C:\BENUTZER\<Name>\EIGENE\SPIELSTAENDE. Die Datei traegt Kennung, Groessen und Pruefsumme: ein fremder,
 * beschaedigter oder veralteter Stand wird abgewiesen, das laufende Spiel bleibt dann unveraendert. */
#ifndef SPIELSTAND_H
#define SPIELSTAND_H
#include "w95lib.h"
#include "dateidialog.h"

enum { SPST_OK = 0, SPST_FEHLT = -1, SPST_FREMD = -2, SPST_KAPUTT = -3 };

typedef struct { char kennung[4]; uint32_t n_welt, n_mehr, summe; } spst_kopf;

static uint32_t spst_summe(uint32_t h, const uint8_t* p, uint32_t n) {
    for (uint32_t i = 0; i < n; i++) h = (h ^ p[i]) * 16777619u;
    return h;
}
static void spst_ordner(char* p) {
    int n = programm_datenordner(p, 160);
    if (n > 0) return;
    const char* rest = "EIGENE";                    /* mobil_profil: 0 = gut, "C:\BENUTZER\<Name>\" */
    n = 0;
    if (mobil_profil(p, 160) == 0) while (n < 120 && p[n]) n++;
    if (n == 0 || n >= 120) { n = 0; rest = "C:\\WIN95OS\\SYSTEM"; }
    while (*rest) p[n++] = *rest++;
    p[n] = 0;
    dir_create(p);
    if (p[3] != 'W') {                              /* im Profil: eigener Unterordner */
        const char* u = "\\SPIELSTAENDE";
        while (*u) p[n++] = *u++;
        p[n] = 0;
        dir_create(p);
    }
}
/* Dateidialog im Spielstand-Ordner: 1 = gewaehlt, 0 = abgebrochen, -1 = Fenster geschlossen */
static int spst_waehlen(int win, int bw, int bh, int speichern, const char* ext, char* pfad) {
    spst_ordner(pfad);
    if (speichern) {
        int n = 0; while (pfad[n]) n++;
        const char* v = "\\SPIEL.";
        while (*v) pfad[n++] = *v++;
        for (int i = 0; ext[i]; i++) pfad[n++] = ext[i];
        pfad[n] = 0;
    }
    return datei_dialog(win, bw, bh, speichern, speichern ? "Spielstand speichern" : "Spielstand laden", ext, pfad);
}
static int spst_schreiben(const char* pfad, const char* kennung, const void* welt, uint32_t n_welt, const void* mehr, uint32_t n_mehr) {
    spst_kopf k;
    for (int i = 0; i < 4; i++) k.kennung[i] = kennung[i];
    k.n_welt = n_welt; k.n_mehr = n_mehr;
    k.summe = spst_summe(spst_summe(2166136261u, (const uint8_t*)welt, n_welt), (const uint8_t*)mehr, n_mehr);
    file_delete(pfad);                              /* Schreiben kuerzt nicht: alte Datei weg */
    if (file_create(pfad) != 0) return -1;
    int fd = file_open(pfad);
    if (fd < 0) return -1;
    int ok = file_write(fd, &k, sizeof k) == (int)sizeof k && file_write(fd, welt, n_welt) == (int)n_welt
          && file_write(fd, mehr, n_mehr) == (int)n_mehr;
    file_close(fd);
    return ok ? 0 : -1;
}
static int spst_alles(int fd, void* ziel, uint32_t n) {
    uint32_t da = 0;
    while (da < n) {
        int r = file_read(fd, (uint8_t*)ziel + da, n - da > 32768 ? 32768 : n - da);
        if (r <= 0) return 0;
        da += (uint32_t)r;
    }
    return 1;
}
/* welt und mehr werden nur bei SPST_OK veraendert */
static int spst_lesen(const char* pfad, const char* kennung, void* welt, uint32_t n_welt, void* mehr, uint32_t n_mehr) {
    static uint8_t* zw;
    static uint32_t zw_n;
    if (zw_n < n_welt + n_mehr) {
        zw = (uint8_t*)sys_alloc(((uint64_t)n_welt + n_mehr + 4095) / 4096);
        if (!zw) return SPST_KAPUTT;
        zw_n = n_welt + n_mehr;
    }
    int fd = file_open(pfad);
    if (fd < 0) return SPST_FEHLT;
    spst_kopf k;
    int r = SPST_OK;
    if (!spst_alles(fd, &k, sizeof k) || k.kennung[0] != kennung[0] || k.kennung[1] != kennung[1] ||
        k.kennung[2] != kennung[2] || k.kennung[3] != kennung[3] || k.n_welt != n_welt || k.n_mehr != n_mehr) r = SPST_FREMD;
    else if (!spst_alles(fd, zw, n_welt + n_mehr) || spst_summe(2166136261u, zw, n_welt + n_mehr) != k.summe) r = SPST_KAPUTT;
    file_close(fd);
    if (r != SPST_OK) return r;
    for (uint32_t i = 0; i < n_welt; i++) ((uint8_t*)welt)[i] = zw[i];
    for (uint32_t i = 0; i < n_mehr; i++) ((uint8_t*)mehr)[i] = zw[n_welt + i];
    return SPST_OK;
}
static const char* spst_text(int r) {
    return r == SPST_FEHLT ? "Datei nicht gefunden" : r == SPST_FREMD ? "Kein Spielstand dieses Spiels (oder andere Version)"
                                                                      : "Spielstand ist beschaedigt";
}
/* Meldefenster im Spielfenster, auch im Menue sichtbar */
static void spst_melden(int win, int bw, int bh, const char* text) {
    struct event ev;
    int neu = 1;
    int x = bw / 2 - 220, y = bh / 2 - 50;
    if (x < 0) x = 0;
    for (;;) {
        while (evt_poll(&ev)) {
            if (ev.type == EVT_CLOSE) { win_destroy(win); sys_exit(); }
            if (ev.type == EVT_KEY && (ev.param1 == '\n' || ev.param1 == '\r' || ev.param1 == 27)) return;
            if (ev.type == EVT_CLICK && ev.param1 >= x + 175 && ev.param1 < x + 265 && ev.param2 >= y + 60 && ev.param2 < y + 84) return;
            if (ev.type == EVT_REDRAW) neu = 1;
        }
        if (neu) {
            wg_fenster_setzen(win);
            gfx_fill_rect(win, x, y, 440, 100, COLOR_GREY);
            gfx_draw_bevel(win, x, y, 440, 100, 1);
            gfx_draw_text(win, x + 16, y + 22, text, COLOR_BLACK);
            wg_knopf(x + 175, y + 60, 90, 24, "OK", 0, 1);
            gfx_flush();
            neu = 0;
        }
        sys_sleep(30);
    }
}
#endif
