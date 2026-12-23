/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
#ifndef ZEICHENSATZ_H
#define ZEICHENSATZ_H
/* Zeichensaetze fuer den Browser (zeichensatz.c): alles wird zu UTF-8. */

/* Puffer b (kmalloc, NUL-beendet, len Byte) nach UTF-8 bringen. charset: Wert aus dem Content-Type (oder 0);
 * html = 1: auch <meta charset> beachten. Rueckgabe: b selbst oder ein neuer Puffer (b ist dann freigegeben). */
char* zs_nach_utf8(char* b, int len, int* nlen, const char* charset, int html);
/* charset=... aus einem Kopfblock (Zeilen "Name: Wert"); 1 = gefunden */
int zs_aus_kopf(const char* kopf, char* out, int max);
/* Grenze zum System (Bitmap-Schrift, Zwischenablage): Latin-1 <-> UTF-8 (verlustbehaftet in Richtung Latin-1) */
int zs_latin1_nach_utf8(const char* s, char* o, int max);
int zs_utf8_nach_latin1(const char* s, char* o, int max);
/* Gueltiges UTF-8 mit mindestens einem Mehrbyte-Zeichen? */
int zs_ist_utf8_mehrbyte(const char* s);
#endif
