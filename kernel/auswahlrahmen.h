/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
#ifndef AUSWAHLRAHMEN_H
#define AUSWAHLRAHMEN_H

/*
 * Win95OS - Auswahlrechteck ("Gummiband") wie in Windows: Taste druecken, ziehen, alles, was das Rechteck beruehrt, wird markiert.
 *
 * Reine Geometrie ohne Abhaengigkeiten (nur Ganzzahlen), damit derselbe Code im Kernel (Desktop, Explorer) und in
 * ELF-Programmen (userlib/w95lib.h: gummi_*) laeuft. Gezeichnet wird vom jeweiligen Aufrufer (Kernel: fb_*, ELF: gfx_*).
 *
 * Ablauf:
 *   ar_druecken(&r, x, y, strg)   Taste unten auf leerer Flaeche ("scharf", noch kein Rechteck)
 *   ar_bewegen(&r, x, y)          Maus bewegt: liefert 1, sobald sich die Maus um mindestens AR_SCHWELLE Pixel bewegt hat
 *                                 (ab dann ist ein Rechteck aktiv; ein einfacher Klick bleibt ein Klick)
 *   ar_rechteck(&r, ...)          aktuelles Rechteck (x, y, Breite, Hoehe, immer positiv)
 *   ar_trifft(&r, x, y, w, h)     beruehrt das Rechteck diesen Eintrag?
 *   ar_loslassen(&r)              Taste los: liefert 1, wenn ein Rechteck aktiv war (dann war es KEIN einfacher Klick)
 *   ar_abbrechen(&r)              ohne Ergebnis beenden
 * Mit "strg" (beim Druecken gemerkt) bleibt die bisherige Markierung bestehen und wird ergaenzt; ohne Strg ersetzt das Rechteck sie.
 */

#define AR_SCHWELLE 4

struct auswahlrahmen {
    int scharf;     /* Taste gedrueckt, Rechteck noch nicht begonnen */
    int aktiv;      /* Rechteck wird aufgezogen */
    int ax, ay;     /* Ankerpunkt (wo gedrueckt wurde) */
    int mx, my;     /* aktuelle Mausposition */
    int strg;       /* Strg war beim Druecken gehalten: Markierung ergaenzen statt ersetzen */
};

static inline void ar_abbrechen(struct auswahlrahmen* r) { r->scharf = 0; r->aktiv = 0; }

static inline void ar_druecken(struct auswahlrahmen* r, int x, int y, int strg) {
    r->scharf = 1; r->aktiv = 0; r->ax = r->mx = x; r->ay = r->my = y; r->strg = strg ? 1 : 0;
}

static inline int ar_bewegen(struct auswahlrahmen* r, int x, int y) {
    if (!r->scharf && !r->aktiv) return 0;
    r->mx = x; r->my = y;
    if (!r->aktiv) {
        int dx = x - r->ax, dy = y - r->ay;
        if (dx < 0) dx = -dx;
        if (dy < 0) dy = -dy;
        if (dx >= AR_SCHWELLE || dy >= AR_SCHWELLE) { r->aktiv = 1; r->scharf = 0; }
    }
    return r->aktiv;
}

static inline int ar_loslassen(struct auswahlrahmen* r) {
    int war = r->aktiv;
    r->scharf = 0; r->aktiv = 0;
    return war;
}

static inline void ar_rechteck(const struct auswahlrahmen* r, int* x, int* y, int* w, int* h) {
    int x0 = r->ax < r->mx ? r->ax : r->mx, x1 = r->ax < r->mx ? r->mx : r->ax;
    int y0 = r->ay < r->my ? r->ay : r->my, y1 = r->ay < r->my ? r->my : r->ay;
    *x = x0; *y = y0; *w = x1 - x0 + 1; *h = y1 - y0 + 1;
}

/* 1, wenn das Rechteck den Bereich (x, y, w, h) beruehrt */
static inline int ar_trifft(const struct auswahlrahmen* r, int x, int y, int w, int h) {
    int rx, ry, rw, rh;
    ar_rechteck(r, &rx, &ry, &rw, &rh);
    return rx < x + w && x < rx + rw && ry < y + h && y < ry + rh;
}

#endif
