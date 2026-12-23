/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
#ifndef BIDI_H
#define BIDI_H
#include <stdint.h>
/* Bidirektionaler Text und arabische Kontextformen (bidi.c) */
enum { BIDI_L = 0, BIDI_R = 1, BIDI_AL = 2, BIDI_EN = 3, BIDI_AN = 4, BIDI_NSM = 5, BIDI_N = 6 };
int bidi_klasse(uint32_t c);
int bidi_ist_rtl_cp(uint32_t c);
/* erstes starkes Zeichen eines Bereichs: BIDI_L, BIDI_R (auch AL; *hat_al gesetzt), BIDI_EN (nur Zahlen), BIDI_N */
int bidi_stark(const char* t, int start, int len, int* hat_al);
/* enthaelt der Bereich RTL-Zeichen (Hebraeisch, Arabisch ...)? */
int bidi_hat_rtl(const char* t, int start, int len);
/* gespiegeltes Zeichen in RTL-Text: ( -> ) usw. */
uint32_t bidi_spiegel(uint32_t c);
/* Arabische Kontextform des Zeichens c an Byte i von t (t NUL-beendet, Nachbarn werden in t gesucht);
 * *lamalef_l > 0: Lam-Alef-Ligatur, die naechsten *lamalef_l Byte ab i (Lam + Alef) sind damit verbraucht */
uint32_t arab_form(const char* t, int i, uint32_t c, int* lamalef_l);
int arab_braucht_formung(uint32_t c);
#endif
