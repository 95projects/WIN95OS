/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
/* fz3mod.h — Fahrzeug-Mods fuer "Fahrzeug 3D": eigene Fahrzeuge als Textdatei (*.FZG) im Ordner MOD.
 * Der Leser (f3_mod_lesen) ist reiner Text -> Werte und kennt keine Dateien; er ist am PC geprueft (tools/fz3_mod_test.c).
 * Format: je Zeile "Schluessel=Wert"; Zeilen mit # oder ; am Anfang sind Kommentare; Gross-/Kleinschreibung egal;
 * Dezimalzahlen mit Punkt oder Komma. Fehlende Schluessel uebernehmen die Werte des Kleinwagens.
 * Jeder Wert wird auf einen Bereich begrenzt, in dem die Physik stabil bleibt (siehe f3_mod_grenzen) —
 * ein Mod kann das Programm also nicht zum Absturz bringen, aber ein extremes Fahrzeug kann sich seltsam fahren.
 * Ehrlich: Karosserieform bleibt das feste 5-Querschnitte-Gitter; ein Mod veraendert Proportionen, Gewicht, Antrieb,
 * Federung, Farbe, Fensterlage — keine frei modellierten Karosserien. */
#ifndef FZ3MOD_H
#define FZ3MOD_H
#include "fz3kern.h"

#define F3_MOD_NAME 28

static inline char f3m_klein(char c) { return (c >= 'A' && c <= 'Z') ? (char)(c + 32) : c; }

/* Zeile "wert" ab s als Zahl; *ende hinter die Zahl. Akzeptiert [+-]ziffern[.,ziffern] */
static int f3m_liste = 0;       /* 1 = in Listen (Komma trennt, nur Punkt ist Dezimalzeichen) */
static inline float f3m_zahl(const char* s, const char** ende) {
    while (*s == ' ' || *s == '\t') s++;
    int neg = 0; if (*s == '-') { neg = 1; s++; } else if (*s == '+') s++;
    float v = 0; int n = 0;
    while (*s >= '0' && *s <= '9') { v = v * 10 + (*s - '0'); s++; n++; }
    if (*s == '.' || (*s == ',' && !f3m_liste)) {
        s++; float f = 0.1f;
        while (*s >= '0' && *s <= '9') { v += (*s - '0') * f; f *= 0.1f; s++; n++; }
    }
    if (ende) *ende = n ? s : 0;
    return neg ? -v : v;
}

static inline float f3m_kl(float v, float lo, float hi) { return v < lo ? lo : (v > hi ? hi : v); }

static inline int f3m_schluessel(const char* z, const char* name) {
    int i = 0;
    while (name[i]) { if (f3m_klein(z[i]) != name[i]) return 0; i++; }
    while (z[i] == ' ' || z[i] == '\t') i++;
    return z[i] == '=' ? i + 1 : 0;       /* Index des Werts oder 0 */
}

/* Liest einen Mod aus text[0..len). namebuf (F3_MOD_NAME Byte) bekommt den Namen.
 * Rueckgabe 0 = ok, -1 = kein Name oder leer. *hinweise = Anzahl unbekannter/unlesbarer Zeilen (nur zur Info). */
static inline int f3_mod_lesen(const char* text, int len, f3_typ* t, char* namebuf, int* hinweise) {
    *t = F3_TYP[0];
    int hw = 0, hat_name = 0;
    namebuf[0] = 0; t->name = namebuf;
    int i = 0;
    while (i < len) {
        char z[160]; int n = 0;
        while (i < len && text[i] != '\n') { if (n < 159 && text[i] != '\r') z[n++] = text[i]; i++; }
        i++; z[n] = 0;
        const char* p = z; while (*p == ' ' || *p == '\t') p++;
        if (!*p || *p == '#' || *p == ';') continue;
        int w; const char* e; float v;
        if ((w = f3m_schluessel(p, "name"))) {
            const char* q = p + w; while (*q == ' ') q++;
            int k = 0;
            while (*q && k < F3_MOD_NAME - 1) { unsigned char c = (unsigned char)*q++; namebuf[k++] = (c >= 32 && c < 127) ? (char)c : '?'; }
            while (k > 0 && namebuf[k - 1] == ' ') k--;
            namebuf[k] = 0; hat_name = k > 0;
        }
        else if ((w = f3m_schluessel(p, "laenge")))      { v = f3m_zahl(p + w, &e); if (e) t->sx = f3m_kl(v, 0.70f, 1.50f); else hw++; }
        else if ((w = f3m_schluessel(p, "hoehe")))       { v = f3m_zahl(p + w, &e); if (e) t->sy = f3m_kl(v, 0.70f, 1.40f); else hw++; }
        else if ((w = f3m_schluessel(p, "breite")))      { v = f3m_zahl(p + w, &e); if (e) t->sz = f3m_kl(v, 0.70f, 1.60f); else hw++; }
        else if ((w = f3m_schluessel(p, "masse")))       { v = f3m_zahl(p + w, &e); if (e) t->masse = f3m_kl(v, 600.0f, 2500.0f); else hw++; }
        else if ((w = f3m_schluessel(p, "moment")))      { v = f3m_zahl(p + w, &e); if (e) t->moment = f3m_kl(v, 300.0f, 1100.0f); else hw++; }
        else if ((w = f3m_schluessel(p, "allrad")))      { v = f3m_zahl(p + w, &e); if (e) t->allrad = v >= 0.5f; else hw++; }
        else if ((w = f3m_schluessel(p, "radradius")))   { v = f3m_zahl(p + w, &e); if (e) t->radr = f3m_kl(v, 0.22f, 0.55f); else hw++; }
        else if ((w = f3m_schluessel(p, "bodenhoehe")))  { v = f3m_zahl(p + w, &e); if (e) t->bodenh = f3m_kl(v, 0.25f, 0.65f); else hw++; }
        else if ((w = f3m_schluessel(p, "feder")))       { v = f3m_zahl(p + w, &e); if (e) t->feder = f3m_kl(v, 25000.0f, 100000.0f); else hw++; }
        else if ((w = f3m_schluessel(p, "daempfung")))   { v = f3m_zahl(p + w, &e); if (e) t->daempf = f3m_kl(v, 1000.0f, 9000.0f); else hw++; }
        else if ((w = f3m_schluessel(p, "bremse")))      { v = f3m_zahl(p + w, &e); if (e) t->bremse = f3m_kl(v, 400.0f, 2500.0f); else hw++; }
        else if ((w = f3m_schluessel(p, "spitze")))      { v = f3m_zahl(p + w, &e); if (e) t->vmax = f3m_kl(v, 40.0f, 180.0f) / 3.6f; else hw++; }   /* km/h */
        else if ((w = f3m_schluessel(p, "steife")))      { v = f3m_zahl(p + w, &e); if (e) t->steif = f3m_kl(v, 0.60f, 1.80f); else hw++; }
        else if ((w = f3m_schluessel(p, "farbe"))) {
            const char* q = p + w; while (*q == ' ' || *q == '#') q++;
            uint32_t c = 0; int k = 0;
            while (k < 6) {
                char h = f3m_klein(q[k]); int d;
                if (h >= '0' && h <= '9') d = h - '0'; else if (h >= 'a' && h <= 'f') d = h - 'a' + 10; else break;
                c = c * 16 + (uint32_t)d; k++;
            }
            if (k == 6) t->lack = c; else hw++;
        }
        else if ((w = f3m_schluessel(p, "oberkante"))) {     /* 5 Hoehen, vorn nach hinten: Haube, Frontscheibe, Dach, Heckscheibe, Heck */
            const char* q = p + w; float u[5]; int k = 0; f3m_liste = 1;
            while (k < 5) {
                while (*q == ' ' || *q == ',' || *q == ';') q++;
                v = f3m_zahl(q, &e); if (!e) break; u[k++] = f3m_kl(v, 0.80f, 2.00f); q = e;
            }
            f3m_liste = 0;
            if (k == 5) for (int j = 0; j < 5; j++) t->uh[j] = u[j]; else hw++;
        }
        else if ((w = f3m_schluessel(p, "fenster"))) {       /* seite, front, heck: Zwischenraum 0..3 oder -1 */
            const char* q = p + w; int g[3]; int k = 0; f3m_liste = 1;
            while (k < 3) {
                while (*q == ' ' || *q == ',' || *q == ';') q++;
                v = f3m_zahl(q, &e); if (!e) break; g[k++] = (int)(f3m_kl(v, -1.0f, 3.0f) + (v < 0 ? -0.5f : 0.5f)); q = e;
            }
            f3m_liste = 0;
            if (k == 3) { t->gl_seite = g[0]; t->gl_front = g[1]; t->gl_heck = g[2]; } else hw++;
        }
        else hw++;
    }
    if (hinweise) *hinweise = hw;
    if (!hat_name) return -1;
    return 0;
}

/* Name bereits vergeben? (Gross/Klein egal) */
static inline int f3_mod_name_belegt(const char* name) {
    for (int i = 0; i < F3_TYPEN; i++) {
        const char* a = F3_TYP[i].name; const char* b = name; int j = 0;
        while (a[j] && f3m_klein(a[j]) == f3m_klein(b[j])) j++;
        if (!a[j] && !b[j]) return 1;
    }
    return 0;
}
#endif
