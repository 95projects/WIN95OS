/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
#ifndef BILDSCHIRMFOTO_H
#define BILDSCHIRMFOTO_H
#include <stdint.h>
/*
 * Bildschirmfoto: Windows-Taste + S, Druck-Taste oder Startmenue > Bildschirmfoto. Der Bildschirm wird abgedunkelt eingefroren, mit gedrueckter
 * Maustaste wird ein Auswahlrechteck aufgezogen; Loslassen speichert den Ausschnitt als 24-Bit-BMP in C:\BENUTZER\<Name>\EIGENE\BILDER\FOTOnnnn.BMP (ohne angemeldeten Benutzer C:\BILDER) und legt ihn in die
 * Zwischenablage (in Paint einfuegbar). Eingabetaste = ganzer Bildschirm, Esc = abbrechen. Ein Mauszeiger ist im Foto nicht enthalten.
 */
void bildschirmfoto_anfordern(void);   /* aus Tastatur-Interrupt/Menue: startet beim naechsten Durchlauf der Hauptschleife */
void bildschirmfoto_tick(void);        /* Hauptschleife: Anforderung abarbeiten */
int  bildschirmfoto_aktiv(void);
void bildschirmfoto_maus(int32_t mx, int32_t my, uint8_t buttons, uint8_t prev);
void bildschirmfoto_taste(char c);
void bildschirmfoto_zeichnen(void);    /* am Ende von wm_update(): Abdunklung und Rahmen */
#endif
