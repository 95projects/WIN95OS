/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
/*
 * textanzeige.c — Vorlage fuer ein eigenes Win95OS-Programm (programm-sdk).
 *
 * Zeigt eine Textdatei an. Klein gehalten, aber vollstaendig: alles, was ein
 * Programm fuer Win95OS braucht, kommt einmal vor.
 *
 *   - Fenster anlegen, Ereignisschleife, sauber beenden      (_start)
 *   - Werkzeugleiste: jede Taste gibt es auch als Knopf     (KNOEPFE, taste)
 *   - Datei oeffnen mit dem Dialog des Systems              (oeffnen)
 *   - Start per Doppelklick im Explorer (Startargument)     (_start)
 *   - Mausrad, Pfeiltasten, Bild hoch/runter                (taste, EVT_SCROLL)
 *   - eigener Datenordner, wenn installiert (Paket)         (zuletzt_merken)
 *
 * Bauen:   cd programm-sdk && make                 -> build/TEXTANZEIGE.ELF
 * Paket:   cd programm-sdk && make paket           -> build/TEXTANZEIGE.PKG
 * Eigenes: cd programm-sdk && make neu NAME=meinprog   (Kopie dieser Vorlage)
 */

#include "w95lib.h"
#include "leiste.h"
#include "dateidialog.h"

/* Zeichenflaeche (Leinwand). Der Fenstermanager skaliert sie, wenn das Fenster
 * groesser oder kleiner gezogen wird; das Programm merkt davon nichts. */
#define KLIENT_B 520
#define KLIENT_H 360

#define MAX_DATEI  (256 * 1024)      /* groesste Datei, die angezeigt wird */
#define MAX_ZEILEN 8192
#define SPALTEN    ((KLIENT_B - 12) / 8)

static int win = -1;
static char* text;                   /* Dateiinhalt (sys_alloc) */
static int laenge;
static int zeile_start[MAX_ZEILEN];  /* Anfang jeder (umgebrochenen) Zeile */
static int zeilen;
static int oben;                     /* erste sichtbare Zeile */
static char pfad[264];
static char meldung[160];

/* ───────────── Text in Zeilen zerlegen ───────────── */
static void zeilen_bauen(void) {
    zeilen = 0;
    int i = 0;
    while (i <= laenge && zeilen < MAX_ZEILEN) {
        zeile_start[zeilen++] = i;
        int sp = 0;
        while (i < laenge && text[i] != '\n' && sp < SPALTEN) { i++; sp++; }
        if (i < laenge && text[i] == '\n') i++;
        else if (i >= laenge) break;
    }
    oben = 0;
}

static void kopie(char* d, const char* s, int max) {
    int i = 0; while (s[i] && i < max - 1) { d[i] = s[i]; i++; } d[i] = 0;
}

/* ───────────── Datei laden ───────────── */
static void zuletzt_merken(void);

static void laden(const char* p) {
    int fd = file_open(p);
    if (fd < 0) { kopie(meldung, "Datei konnte nicht geoeffnet werden.", sizeof meldung); return; }
    laenge = file_read(fd, text, MAX_DATEI);
    file_close(fd);
    if (laenge < 0) { laenge = 0; kopie(meldung, "Datei konnte nicht gelesen werden.", sizeof meldung); return; }
    for (int i = 0; i < laenge; i++) if (text[i] == '\r') text[i] = ' ';
    kopie(pfad, p, sizeof pfad);
    win_set_title(win, pfad);
    zeilen_bauen();
    meldung[0] = 0;
    if (laenge == MAX_DATEI) kopie(meldung, "Nur die ersten 256 KB werden angezeigt.", sizeof meldung);
    zuletzt_merken();
}

/* Installierte Programme (Paket) haben einen eigenen Datenordner C:\DATEN\<Name>.
 * Portable Programme (.ELF in \Programme) haben keinen: dann wird nichts gemerkt. */
static void zuletzt_merken(void) {
    char ordner[264], datei[300];
    if (programm_datenordner(ordner, sizeof ordner) <= 0) return;
    int n = 0; while (ordner[n]) { datei[n] = ordner[n]; n++; }
    kopie(datei + n, "\\ZULETZT.TXT", (int)sizeof datei - n);
    file_delete(datei);                       /* Schreiben ueberschreibt nur ab Position 0 */
    if (file_create(datei) != 0) return;
    int fd = file_open(datei);
    if (fd < 0) return;
    file_write(fd, pfad, w95_strlen(pfad));
    file_close(fd);
}

static void oeffnen(void) {
    char p[264];
    kopie(p, pfad[0] ? pfad : "C:\\", sizeof p);
    int r = datei_dialog(win, KLIENT_B, KLIENT_H, 0, "Textdatei oeffnen", "TXT;INI;CFG;MD;LOG;C;H", p);
    if (r < 0) { win_destroy(win); sys_exit(); }   /* Fenster wurde im Dialog geschlossen */
    if (r == 1) laden(p);
}

/* ───────────── Werkzeugleiste ─────────────
 * Ein Knopf ist nur "diese Taste mit diesen Modifikatoren". Er ruft dieselbe
 * taste()-Funktion auf wie die Tastatur, also verhalten sich beide gleich. */
static int scrollbar(void) { return zeilen > 1; }

static const lk_t KNOEPFE[] = {
    { "Oeffnen (Strg+O)", 'o',        MOD_STRG, 0, 0 },
    LK_TRENNER,
    { "Anfang (Pos1)",    KEY_POS1,   0,        0, scrollbar },
    { "Hoch",             KEY_HOCH,   0,        0, scrollbar },
    { "Runter",           KEY_RUNTER, 0,        0, scrollbar },
    { "Ende",             KEY_ENDE,   0,        0, scrollbar },
    LK_TRENNER,
    { "Info (F1)",        KEY_F1,     0,        0, 0 },
};

static int sichtbar(void) {
    int lh = leiste_hoehe(KNOEPFE, LK_N(KNOEPFE), KLIENT_B);
    return (KLIENT_H - lh - 22) / 16;
}

static void scrollen(int delta) {
    int mx = zeilen - sichtbar(); if (mx < 0) mx = 0;
    oben += delta;
    if (oben > mx) oben = mx;
    if (oben < 0) oben = 0;
}

static void taste(int c, int mod) {
    if (c == 'o' && (mod & MOD_STRG)) { oeffnen(); return; }
    if (c == KEY_HOCH)   scrollen(-1);
    if (c == KEY_RUNTER) scrollen(1);
    if (c == KEY_POS1)   scrollen(-zeilen);
    if (c == KEY_ENDE)   scrollen(zeilen);
    if (c == KEY_F1)
        kopie(meldung, "Textanzeige - Vorlage aus dem Win95OS-Programm-SDK.", sizeof meldung);
}

/* ───────────── Zeichnen ───────────── */
static void zeichnen(void) {
    int lh = leiste_hoehe(KNOEPFE, LK_N(KNOEPFE), KLIENT_B);
    leiste_zeichnen(win, KNOEPFE, LK_N(KNOEPFE), KLIENT_B);

    int y0 = lh + 2, h = KLIENT_H - lh - 24;
    gfx_fill_rect(win, 0, lh, KLIENT_B, KLIENT_H - lh, COLOR_GREY);
    gfx_fill_rect(win, 4, y0, KLIENT_B - 8, h, COLOR_WHITE);
    gfx_draw_bevel(win, 3, y0 - 1, KLIENT_B - 6, h + 2, 0);
    zeiger_bereich(4, y0, KLIENT_B - 8, h, ZG_TEXT);

    if (!laenge && !pfad[0]) {
        gfx_draw_text(win, 12, y0 + 8, "Keine Datei geoeffnet.", COLOR_DARK_GREY);
    }
    char zeile[SPALTEN + 1];
    for (int z = 0; z < sichtbar() && oben + z < zeilen; z++) {
        int a = zeile_start[oben + z], n = 0;
        while (a + n < laenge && text[a + n] != '\n' && n < SPALTEN) { zeile[n] = text[a + n]; n++; }
        zeile[n] = 0;
        gfx_draw_text(win, 8, y0 + 2 + z * 16, zeile, COLOR_BLACK);
    }

    /* Statuszeile */
    int sy = KLIENT_H - 20;
    gfx_draw_bevel(win, 2, sy, KLIENT_B - 4, 18, 0);
    if (meldung[0]) gfx_draw_text(win, 6, sy + 1, meldung, COLOR_BLACK);
    else if (zeilen) {
        char s[64]; int n = 0;
        const char* t = "Zeile "; while (*t) s[n++] = *t++;
        int v = oben + 1, st[12], k = 0; do { st[k++] = v % 10; v /= 10; } while (v);
        while (k) s[n++] = (char)('0' + st[--k]);
        t = " von "; while (*t) s[n++] = *t++;
        v = zeilen; k = 0; do { st[k++] = v % 10; v /= 10; } while (v);
        while (k) s[n++] = (char)('0' + st[--k]);
        s[n] = 0;
        gfx_draw_text(win, 6, sy + 1, s, COLOR_BLACK);
    }
    gfx_flush();
}

/* ───────────── Start ───────────── */
void _start(void) {
    /* Fenstergroesse = Zeichenflaeche + Rahmen (6) und Titelleiste (24) */
    win = win_create("Textanzeige", 40, 30, KLIENT_B + 6, KLIENT_H + 24);
    if (win < 0) sys_exit();

    text = (char*)sys_alloc((MAX_DATEI + 4095) / 4096);
    if (!text) {
        gfx_fill_rect(win, 0, 0, KLIENT_B, KLIENT_H, COLOR_GREY);
        gfx_draw_text(win, 10, 10, "Kein Speicher frei.", COLOR_RED);
        gfx_flush();
        struct event e; while (evt_wait(&e)) if (e.type == EVT_CLOSE) break;
        win_destroy(win); sys_exit();
    }

    /* Doppelklick im Explorer: der Pfad der Datei kommt als Startargument */
    char arg[264];
    if (start_arg(arg, sizeof arg) > 0) laden(arg);

    zeichnen();
    struct event e;
    int laeuft = 1;
    while (laeuft) {
        evt_wait(&e);
        int neu = 0;
        do {    /* alle wartenden Ereignisse abarbeiten, dann einmal zeichnen */
            switch (e.type) {
            case EVT_CLOSE:  laeuft = 0; break;
            case EVT_REDRAW: neu = 1; break;
            case EVT_KEY:    meldung[0] = 0; taste(e.param1, e.param2); neu = 1; break;
            case EVT_SCROLL: scrollen(e.param1 * 3); neu = 1; break;   /* positiv = nach unten */
            case EVT_CLICK: {
                int c, m;
                if (leiste_klick(KNOEPFE, LK_N(KNOEPFE), KLIENT_B, e.param1, e.param2, &c, &m)) {
                    meldung[0] = 0; taste(c, m); neu = 1;
                }
                break;
            }
            }
        } while (laeuft && evt_poll(&e));
        if (laeuft && neu) zeichnen();
    }
    win_destroy(win);
    sys_exit();
}
