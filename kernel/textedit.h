/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
#ifndef TEXTEDIT_H
#define TEXTEDIT_H
#include <stdint.h>
/*
 * Mehrzeiliges Textbearbeiten ohne Zeichnen (Editor, spaeter weitere Programme): Schreibmarke, Markierung, Pfeiltasten,
 * Pos1/Ende, Entf, Rueckwaerts, Strg+A/C/X/V mit der systemweiten Zwischenablage.
 * Anordnung wie im Editor: Zeilenumbruch bei "cols" Zeichen und bei '\n'; eine Zeile hat keine Tabulatorbreite.
 */
struct te_zustand {
    char* buf;     /* Text (muss cap Bytes haben, wird mit 0 abgeschlossen) */
    int*  len;
    int   cap;     /* Puffergroesse inkl. 0-Byte */
    int*  cur;     /* Schreibmarke 0..len */
    int*  anker;   /* anderes Ende der Markierung (== *cur: keine Markierung) */
    int   cols;    /* Spalten je Bildschirmzeile (>= 1) */
    int*  wunschspalte;   /* fuer Auf/Ab: gemerkte Spalte, -1 = neu aus der Schreibmarke */
    /* Optional (WordPad): Format je Zeichen und je Absatz. attr (oder 0) wird mit dem Text verschoben, neue Zeichen bekommen attr_neu;
     * absatz (oder 0, absatz_n Eintraege) wird mit den Zeilenumbruechen verschoben; mehr als absatz_n Absaetze werden abgelehnt. */
    uint8_t* attr; uint8_t attr_neu;
    uint8_t* absatz; int absatz_n;
};
/* Zeile/Spalte der Textstelle idx (0..len) */
void te_position(const char* buf, int len, int cols, int idx, int* zeile, int* spalte);
/* Textstelle, die der Bildschirmstelle (zeile, spalte) am naechsten liegt */
int  te_index(const char* buf, int len, int cols, int zeile, int spalte);
int  te_markiert(const struct te_zustand* t, int* von, int* bis);   /* 1 = es ist etwas markiert */
/* Taste verarbeiten (c = Zeichen/Tastencode wie WM_EVENT_KEY, strg/umsch = Modifier). Rueckgabe: 1 = Text geaendert,
 * 2 = nur Schreibmarke/Markierung bewegt (neu zeichnen), 0 = nichts */
int  te_taste(struct te_zustand* t, int c, int strg, int umsch);
/* Maus: Stelle setzen (erweitern = 1 behaelt den Anker, sonst Markierung aufloesen) */
void te_maus(struct te_zustand* t, int zeile, int spalte, int erweitern);
#endif
