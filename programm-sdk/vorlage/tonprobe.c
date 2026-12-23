/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
/*
 * tonprobe.c — Vorlage fuer Ton in eigenen Win95OS-Programmen (programm-sdk).
 *
 * Zeigt die drei Wege, mit denen ein Programm Ton ausgibt:
 *
 *   1. Datei abspielen    ton_datei_abspielen()   WAV/MP3/FLAC/OGG/M4A, kehrt sofort zurueck   (Strg+O)
 *   2. Klang abspielen    ton_puffer_abspielen()  selbst erzeugter Klang, kehrt sofort zurueck (T, A)
 *   3. Eigener Strom      ton_kanal_oeffnen() + ton_kanal_schreiben(), fuer Ton, der laufend
 *                         berechnet wird (Synthesizer, Emulator). Hier mit ton_kanal_frei(), damit
 *                         das Fenster nie auf den Ton warten muss.                             (S)
 *
 * Jedes Programm hat bis zu 4 Kanaele; das System mischt sie mit allen anderen Programmen.
 * Kanaele gehoeren dem Programm und werden beim Beenden (auch Absturz) freigegeben - aufraeumen
 * ist trotzdem guter Stil (siehe Ende von _start).
 *
 * Bauen:   cd programm-sdk && make PROG=vorlage/tonprobe
 * Paket:   cd programm-sdk && make paket PROG=vorlage/tonprobe
 */

#include "w95lib.h"
#include "leiste.h"
#include "dateidialog.h"

#define KLIENT_B 560
#define KLIENT_H 230
#define RATE     22050

static int win = -1;
static char meldung[160];
static char pfad[264];

static int h_datei = 0;     /* Handle der laufenden Datei (0 = keine) */
static int h_strom = 0;     /* Handle des eigenen Stroms */
static int lautstaerke = 80;
static int endlos = 0;
static int pause_an = 0;

static int16_t klang[RATE];                 /* 1 s Mono fuer T und A */
static uint32_t strom_phase = 0, strom_freq = 220;

static void kopie(char* d, const char* s, int max) { int i = 0; while (s[i] && i < max - 1) { d[i] = s[i]; i++; } d[i] = 0; }

/* Sinus ohne Mathe-Bibliothek (Parabel-Naeherung), Phase 0..65535 -> -32767..32767 */
static int sinus(uint32_t ph) {
    int x = (int)(ph & 0xFFFF), h = x < 32768 ? x : x - 32768;
    int v = (int)(((int64_t)h * (32768 - h)) >> 13); if (v > 32767) v = 32767;
    return x < 32768 ? v : -v;
}

/* Ton mit weichem Ein- und Ausklingen in einen Puffer rechnen */
static int ton_rechnen(int16_t* p, int freq, int ms, int laut) {
    int n = RATE * ms / 1000; uint32_t ph = 0;
    for (int i = 0; i < n; i++) {
        ph += (uint32_t)(freq * 65536 / RATE);
        int env = i < 200 ? i * 1000 / 200 : (n - i) * 1000 / n;
        p[i] = (int16_t)(sinus(ph) * laut / 100 * env / 1000);
    }
    return n;
}

static void fehler_zeigen(int r) {
    char t[120];
    ton_fehlertext(t, sizeof t);
    if (!t[0]) kopie(t, r == TON_E_BELEGT ? "Alle 4 Kanaele dieses Programms sind belegt." : "Ton nicht moeglich.", sizeof t);
    kopie(meldung, t, sizeof meldung);
}

/* ───────────── 1. Datei ───────────── */
static void datei_waehlen(void) {
    char p[264];
    kopie(p, pfad[0] ? pfad : "C:\\", sizeof p);
    int r = datei_dialog(win, KLIENT_B, KLIENT_H, 0, "Tondatei abspielen", "WAV;MP3;FLAC;OGG;OPUS;M4A;AAC", p);
    if (r < 0) { win_destroy(win); sys_exit(); }
    if (r != 1) return;
    kopie(pfad, p, sizeof pfad);
    if (h_datei) ton_kanal_schliessen(h_datei, 1);          /* die vorige Datei sofort beenden */
    h_datei = ton_datei_abspielen(pfad, lautstaerke, endlos ? TON_SCHLEIFE : 0);
    pause_an = 0;
    if (h_datei <= 0) { fehler_zeigen(h_datei); h_datei = 0; }
    else kopie(meldung, "Wird geladen und abgespielt ...", sizeof meldung);
}

/* ───────────── 2. Klaenge ───────────── */
static void ton_440(void) {
    int n = ton_rechnen(klang, 440, 400, 60);
    int r = ton_puffer_abspielen(klang, n * 2, RATE, 1, lautstaerke, 0);
    if (r <= 0) fehler_zeigen(r); else kopie(meldung, "440 Hz (der Puffer ist schon kopiert und frei).", sizeof meldung);
}
static void akkord(void) {
    /* drei Puffer gleichzeitig: drei Kanaele, das System mischt */
    static const int f[3] = { 262, 330, 392 };
    for (int i = 0; i < 3; i++) {
        int n = ton_rechnen(klang, f[i], 900, 35);
        int r = ton_puffer_abspielen(klang, n * 2, RATE, 1, lautstaerke, 0);
        if (r <= 0) { fehler_zeigen(r); return; }
    }
    kopie(meldung, "C-Dur: drei Kanaele gleichzeitig.", sizeof meldung);
}

/* ───────────── 3. Eigener Strom ───────────── */
static void strom_umschalten(void) {
    if (h_strom) { ton_kanal_schliessen(h_strom, 0); h_strom = 0; kopie(meldung, "Strom geschlossen.", sizeof meldung); return; }
    h_strom = ton_kanal_oeffnen(RATE, 1);
    if (h_strom <= 0) { fehler_zeigen(h_strom); h_strom = 0; return; }
    ton_kanal_lautstaerke(h_strom, lautstaerke);
    kopie(meldung, "Strom offen: das Programm rechnet den Ton laufend selbst (Sirene).", sizeof meldung);
}
/* Wird in der Ereignisschleife aufgerufen: schreibt nur so viel, wie ohne Warten passt */
static void strom_fuettern(void) {
    if (!h_strom) return;
    int frei = ton_kanal_frei(h_strom);
    if (frei < 0) { h_strom = 0; kopie(meldung, "Der Strom wurde beendet (Tonhardware weg?).", sizeof meldung); return; }
    static int16_t stueck[1024];
    while (frei >= (int)sizeof stueck) {
        for (int i = 0; i < 1024; i++) {
            strom_phase += strom_freq * 65536 / RATE;
            stueck[i] = (int16_t)(sinus(strom_phase) / 4);
        }
        strom_freq += 3; if (strom_freq > 880) strom_freq = 220;   /* langsam steigender Ton */
        ton_kanal_schreiben(h_strom, stueck, sizeof stueck);
        frei -= (int)sizeof stueck;
    }
}

/* ───────────── Lautstaerke, Pause, Stopp ───────────── */
static void lauter(int d) {
    lautstaerke += d;
    if (lautstaerke < 0) lautstaerke = 0;
    if (lautstaerke > 100) lautstaerke = 100;
    if (h_datei) ton_kanal_lautstaerke(h_datei, lautstaerke);   /* nur dieser Kanal, nicht das ganze System */
    if (h_strom) ton_kanal_lautstaerke(h_strom, lautstaerke);
}
static void stopp(void) {
    if (h_datei) { ton_kanal_schliessen(h_datei, 1); h_datei = 0; }
    if (h_strom) { ton_kanal_schliessen(h_strom, 1); h_strom = 0; }
    pause_an = 0;
    kopie(meldung, "Gestoppt.", sizeof meldung);
}

/* ───────────── Werkzeugleiste ───────────── */
static int an_endlos(void) { return endlos; }
static int an_pause(void) { return pause_an; }
static int an_strom(void) { return h_strom != 0; }
static int hat_datei(void) { return h_datei != 0; }

static const lk_t KNOEPFE[] = {
    { "Datei (Strg+O)", 'o', MOD_STRG, 0, 0 },
    { "Endlos (L)", 'l', 0, an_endlos, 0 },
    { "Pause (P)", 'p', 0, an_pause, hat_datei },
    LK_TRENNER,
    { "440 Hz (T)", 't', 0, 0, 0 },
    { "Akkord (A)", 'a', 0, 0, 0 },
    { "Strom (S)", 's', 0, an_strom, 0 },
    LK_TRENNER,
    { "Leiser (-)", '-', 0, 0, 0 },
    { "Lauter (+)", '+', 0, 0, 0 },
    { "Stopp (Esc)", 27, 0, 0, 0 },
};

static void taste(int c, int mod) {
    if (c == 'o' && (mod & MOD_STRG)) { datei_waehlen(); return; }
    if (c >= 'A' && c <= 'Z') c += 32;
    switch (c) {
        case 'l': endlos = !endlos; break;
        case 'p': if (h_datei) { pause_an = !pause_an; ton_kanal_pause(h_datei, pause_an); } break;
        case 't': ton_440(); break;
        case 'a': akkord(); break;
        case 's': strom_umschalten(); break;
        case '-': lauter(-10); break;
        case '+': lauter(10); break;
        case 27:  stopp(); break;
    }
}

/* ───────────── Zeichnen ───────────── */
static void zeile(int y, const char* a, const char* b) {
    gfx_draw_text(win, 12, y, a, COLOR_BLACK);
    gfx_draw_text(win, 200, y, b, COLOR_BLACK);
}
static void zeichnen(void) {
    int lh = leiste_hoehe(KNOEPFE, LK_N(KNOEPFE), KLIENT_B);
    gfx_fill_rect(win, 0, 0, KLIENT_B, KLIENT_H, COLOR_GREY);
    leiste_zeichnen(win, KNOEPFE, LK_N(KNOEPFE), KLIENT_B);
    int y = lh + 12;
    if (!ton_aus_info()) { gfx_draw_text(win, 12, y, "Keine Tonhardware gefunden.", COLOR_RED); y += 24; }
    const char* zd = "keine";
    if (h_datei) {
        int l = ton_kanal_laeuft(h_datei);
        zd = l == 1 ? (pause_an ? "angehalten" : "laeuft") : l == 0 ? "fertig" : "nicht abspielbar";
        if (l < 0) { ton_fehlertext(meldung, sizeof meldung); ton_kanal_schliessen(h_datei, 1); h_datei = 0; }   /* Grund zeigen, Kanal freigeben */
    }
    zeile(y, "Datei:", zd); y += 20;
    zeile(y, "Strom:", h_strom ? "offen" : "geschlossen"); y += 20;
    char t[16]; int n = 0, v = lautstaerke, st[4], k = 0;
    do { st[k++] = v % 10; v /= 10; } while (v);
    while (k) t[n++] = (char)('0' + st[--k]);
    t[n++] = ' '; t[n++] = '%'; t[n] = 0;
    zeile(y, "Lautstaerke:", t); y += 20;
    if (pfad[0]) zeile(y, "Zuletzt:", pfad);

    int sy = KLIENT_H - 20;
    gfx_draw_bevel(win, 2, sy, KLIENT_B - 4, 18, 0);
    gfx_draw_text(win, 6, sy + 1, meldung, COLOR_BLACK);
    gfx_flush();
}

/* ───────────── Start ───────────── */
void _start(void) {
    win = win_create("Tonprobe", 60, 40, KLIENT_B + 6, KLIENT_H + 24);
    if (win < 0) sys_exit();
    char arg[264];
    if (start_arg(arg, sizeof arg) > 0) {          /* Doppelklick auf eine Tondatei (Endung im .inf eintragen) */
        kopie(pfad, arg, sizeof pfad);
        h_datei = ton_datei_abspielen(pfad, lautstaerke, 0);
        if (h_datei <= 0) { fehler_zeigen(h_datei); h_datei = 0; }
    }
    zeichnen();
    struct event e;
    int laeuft = 1, takt = 0;
    while (laeuft) {
        /* kein evt_wait: der Strom muss auch ohne Eingaben weiterlaufen */
        int neu = 0;
        while (evt_poll(&e)) {
            switch (e.type) {
            case EVT_CLOSE:  laeuft = 0; break;
            case EVT_REDRAW: neu = 1; break;
            case EVT_KEY:    meldung[0] = 0; taste(e.param1, e.param2); neu = 1; break;
            case EVT_CLICK: {
                int c, m;
                if (leiste_klick(KNOEPFE, LK_N(KNOEPFE), KLIENT_B, e.param1, e.param2, &c, &m)) { meldung[0] = 0; taste(c, m); neu = 1; }
                break;
            }
            }
        }
        strom_fuettern();
        if (++takt >= 25) { takt = 0; neu = 1; }      /* Zustand der Datei etwa viermal je Sekunde neu zeigen */
        if (laeuft && neu) zeichnen();
        sys_sleep(10);
    }
    stopp();
    win_destroy(win);
    sys_exit();
}
