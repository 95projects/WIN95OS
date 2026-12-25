/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
#ifndef MONITORE_H
#define MONITORE_H

#include <stdint.h>
#include "../include/boot_info.h"

/*
 * Mehrere Bildschirme (Dez 2026) -- siehe MEHRSCHIRM_STATUS.md.
 *
 * Jeder Bildschirm ist ein eigener UEFI-Framebuffer (GOP); es gibt bewusst keinen GPU-Treiber. Alle
 * Bildschirme zusammen bilden EINEN erweiterten Desktop (ein grosser Zeichenpuffer, siehe framebuffer.c);
 * jeder Bildschirm zeigt seinen Ausschnitt. Koordinaten sind immer >= 0: der Desktop beginnt links oben
 * im umschliessenden Rechteck aller Bildschirme.
 */
struct monitor {
    uint64_t base;            /* physische Adresse des Framebuffers */
    uint32_t breite, hoehe;   /* Pixel */
    uint32_t pitch;           /* Bytes pro Zeile */
    int32_t  x, y;            /* linke obere Ecke im erweiterten Desktop */
};

void monitore_init(const struct boot_info* b);
int  monitore_zahl(void);                       /* 1 = ein Bildschirm (Normalfall) */
const struct monitor* monitor_hole(int i);      /* 0 = Hauptbildschirm */
void monitore_flaeche(uint32_t* w, uint32_t* h);/* umschliessendes Rechteck aller Bildschirme */
int  monitor_an_punkt(int32_t x, int32_t y);    /* Nummer des Bildschirms, auf dem der Punkt liegt; -1 = in keinem */
int  monitor_naechster(int32_t x, int32_t y);   /* Bildschirm, der dem Punkt am naechsten liegt */
void monitor_punkt_klammern(int32_t* x, int32_t* y);   /* Punkt in den naechstgelegenen Bildschirm schieben */

int  monitore_haupt_setzen(int phys);           /* Bildschirm phys (Nummer in Bootloader-Reihenfolge) wird Hauptbildschirm; 0 = ok */
int  monitore_haupt_lesen(void);                /* Nummer des Hauptbildschirms (Bootloader-Reihenfolge) */
int  monitor_platz_nummer(int platz);           /* Nummer (Bootloader-Reihenfolge) des Bildschirms an Platz platz im Desktop */
int  monitore_haupt_speichern(int phys);        /* in C:\\WIN95OS\\SYSTEM\\MONITORE.CFG; 0 = ok */
void monitore_haupt_laden(void);                /* beim Start: gespeicherten Hauptbildschirm anwenden */

#endif
