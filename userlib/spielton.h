/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
#ifndef SPIELTON_H
#define SPIELTON_H

/*
 * spielton.h — Klaenge fuer die Win95OS-Spiele (Header-only, Dez 2026).
 *
 * Alle Klaenge werden beim ersten Gebrauch selbst erzeugt (Sinus/Rechteck/Rauschen mit Huellkurve, 22050 Hz Mono) -
 * keine fremden Sounddateien. Abgespielt wird ueber ton_puffer_abspielen(): kehrt sofort zurueck, der Kernel mischt.
 * Hat das Spiel schon 4 Klaenge gleichzeitig laufen, faellt ein weiterer kurzer Effekt einfach weg.
 *
 * Ein- und Ausschalten gilt fuer alle Spiele gemeinsam (Registrierung HKCU\Software\Win95OS\Spiele, Wert "Ton").
 * Jedes Spiel zeigt dafuer einen Knopf (st_knopf_text) und eine Taste (F9).
 */

#include "w95lib.h"
#include "widgets.h"
#include "framebuffer_user.h"

enum {
    ST_KLICK = 0,     /* Karte/Feld angeklickt, Stein bewegt */
    ST_ABLEGEN,       /* Karte abgelegt, Stein gelandet */
    ST_PUNKT,         /* Punkte, Futter, Treffer */
    ST_REIHE,         /* Reihe voll, Kombination, Stich gewonnen */
    ST_FEHLER,        /* ungueltiger Zug */
    ST_GEWONNEN,
    ST_VERLOREN,
    ST_EXPLOSION,     /* Mine, Absturz */
    ST_PRALL,         /* Ball prallt ab */
    ST_MISCHEN,       /* Karten geben / neues Spiel */
    ST_ANZAHL
};

#define ST_RATE 22050
#define ST_MAX_WERTE ST_RATE                /* hoechstens 1 s je Klang */
#define ST_FN static __attribute__((unused))
#define ST_REG_PFAD "HKCU\\Software\\Win95OS\\Spiele"

static int16_t st_puffer[ST_ANZAHL][ST_MAX_WERTE];
static int st_laenge[ST_ANZAHL];
static int st_erzeugt = 0;
static int st_ein = -1;                       /* -1 = noch nicht gelesen */
static uint32_t st_rauschen = 0x1234567u;

/* Grundformen ohne Gleitkomma-Bibliothek: Phase 0..65535 */
ST_FN int st_sinus(uint32_t ph) {            /* -32767..32767, Parabel-Naeherung (klingt sauber genug) */
    int x = (int)(ph & 0xFFFF);
    int h = x < 32768 ? x : x - 32768;        /* Halbwelle */
    int64_t t = (int64_t)h * (32768 - h);     /* 0 .. 2^28 */
    int v = (int)(t >> 13);                   /* 0 .. 32768 */
    if (v > 32767) v = 32767;
    return x < 32768 ? v : -v;
}
ST_FN int st_rechteck(uint32_t ph) { return (ph & 0x8000) ? -20000 : 20000; }
ST_FN int st_noise(void) { st_rauschen ^= st_rauschen << 13; st_rauschen ^= st_rauschen >> 17; st_rauschen ^= st_rauschen << 5; return (int)(st_rauschen & 0xFFFF) - 32768; }

/* Einen Ton an den Klang k anhaengen: form 0 Sinus, 1 Rechteck, 2 Rauschen; f1 -> f2 gleitend (Hz); ms; laut 0-100;
 * Huellkurve: kurzer Anschlag, dann linear ausklingend (abkl=1) oder gleichbleibend mit kurzem Ende (abkl=0). */
ST_FN void st_ton(int k, int form, int f1, int f2, int ms, int laut, int abkl) {
    int n = ST_RATE * ms / 1000, an = ST_RATE / 400;   /* 2,5 ms Anschlag, gegen Knacken */
    uint32_t ph = 0;
    for (int i = 0; i < n && st_laenge[k] < ST_MAX_WERTE; i++) {
        int f = f1 + (int)((int64_t)(f2 - f1) * i / (n ? n : 1));
        ph += (uint32_t)((int64_t)f * 65536 / ST_RATE);
        int v = form == 0 ? st_sinus(ph) : form == 1 ? st_rechteck(ph) : st_noise();
        int env = 1000;
        if (i < an) env = 1000 * i / an;
        if (abkl) env = env * (n - i) / n;
        else if (n - i < an) env = env * (n - i) / an;
        int w = st_puffer[k][st_laenge[k]] + v * laut / 100 * env / 1000;
        if (w > 32767) w = 32767;
        if (w < -32767) w = -32767;
        st_puffer[k][st_laenge[k]++] = (int16_t)w;
    }
}
/* wie st_ton, aber vom Anfang des Klangs an darueber gelegt (zwei Schichten gleichzeitig) */
ST_FN void st_ueberlagern(int k, int form, int f1, int f2, int ms, int laut, int abkl) {
    int alt = st_laenge[k]; st_laenge[k] = 0;
    st_ton(k, form, f1, f2, ms, laut, abkl);
    if (st_laenge[k] < alt) st_laenge[k] = alt;
}
ST_FN void st_pause(int k, int ms) { int n = ST_RATE * ms / 1000; while (n-- > 0 && st_laenge[k] < ST_MAX_WERTE) st_puffer[k][st_laenge[k]++] = 0; }

ST_FN void st_erzeugen(void) {
    if (st_erzeugt) return;
    st_erzeugt = 1;
    st_ton(ST_KLICK, 1, 1800, 1200, 18, 25, 1);
    st_ton(ST_ABLEGEN, 0, 220, 140, 60, 55, 1); st_ueberlagern(ST_ABLEGEN, 2, 0, 0, 25, 18, 1);   /* dumpfer Ton + kurzes Rascheln */
    st_ton(ST_PUNKT, 0, 880, 880, 50, 45, 0); st_ton(ST_PUNKT, 0, 1320, 1320, 80, 45, 1);
    st_ton(ST_REIHE, 0, 523, 523, 70, 45, 0); st_ton(ST_REIHE, 0, 659, 659, 70, 45, 0); st_ton(ST_REIHE, 0, 784, 784, 70, 45, 0);
    st_ton(ST_REIHE, 0, 1047, 1047, 160, 45, 1);
    st_ton(ST_FEHLER, 1, 180, 150, 140, 22, 0);
    { static const int g[5] = { 523, 659, 784, 1047, 1319 };
      for (int i = 0; i < 4; i++) st_ton(ST_GEWONNEN, 0, g[i], g[i], 110, 45, 0);
      st_ton(ST_GEWONNEN, 0, g[4], g[4], 420, 45, 1); }
    st_ton(ST_VERLOREN, 0, 392, 392, 180, 45, 0); st_ton(ST_VERLOREN, 0, 330, 330, 180, 45, 0); st_ton(ST_VERLOREN, 0, 262, 200, 420, 45, 1);
    st_ton(ST_EXPLOSION, 2, 0, 0, 600, 55, 1); st_ueberlagern(ST_EXPLOSION, 0, 90, 40, 500, 45, 1);
    st_ton(ST_PRALL, 0, 660, 600, 35, 40, 1);
    for (int i = 0; i < 6; i++) { st_ton(ST_MISCHEN, 2, 0, 0, 22, 20, 1); st_pause(ST_MISCHEN, 28); }
}

ST_FN int st_aktiv(void) {
    if (st_ein < 0) st_ein = reg_dword_lesen(ST_REG_PFAD, "Ton", 1) ? 1 : 0;
    return st_ein;
}
ST_FN void st_umschalten(void) {
    st_ein = st_aktiv() ? 0 : 1;
    reg_key_erstellen(ST_REG_PFAD);
    uint32_t v = (uint32_t)st_ein;
    reg_wert_setzen(ST_REG_PFAD, "Ton", REG_DWORD, &v, 4);
}
/* Knopf "Ton (F9)": eingerastet = Ton an. In Spielen mit Werkzeugleiste als Eintrag ST_LEISTE, sonst frei platziert. */
#define ST_TASTE (KEY_F1 + 8)
#define ST_KNOPF_TEXT "Ton (F9)"
#define ST_KNOPF_B 72
#define ST_LEISTE { ST_KNOPF_TEXT, ST_TASTE, 0, st_aktiv, 0 }
ST_FN void st_knopf(int win, int x, int y) { wg_fenster_setzen(win); wg_knopf(x, y, ST_KNOPF_B, WG_KNOPF_H, ST_KNOPF_TEXT, st_aktiv(), 1); }
ST_FN int  st_knopf_getroffen(int x, int y, int mx, int my) { return wg_knopf_getroffen(x, y, ST_KNOPF_B, WG_KNOPF_H, mx, my); }
/* Taste auswerten: 1 = war F9 (Ton umgeschaltet, neu zeichnen) */
ST_FN int  st_taste(int c) { if (c != ST_TASTE) return 0; st_umschalten(); return 1; }

ST_FN void st_spielen(int klang) {
    if (klang < 0 || klang >= ST_ANZAHL || !st_aktiv()) return;
    st_erzeugen();
    if (st_laenge[klang] > 0) ton_puffer_abspielen(st_puffer[klang], st_laenge[klang] * 2, ST_RATE, 1, 100, 0);
}

#endif
