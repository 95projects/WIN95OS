/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
#ifndef DRUCK_SPOOL_H
#define DRUCK_SPOOL_H
#include <stdint.h>
/* Druckseiten aus Programmen im Benutzerraum (siehe syscall_gui.h: SYS_DRUCK_*) */
int  druck_spool_beginnen(const char* titel, int w, int h, int seiten_max);
int  druck_spool_seite(const uint32_t* px, int zeilen);   /* w Pixel breit, zeilen <= h */
int  druck_spool_breite(void);                            /* Breite der laufenden Abgabe, 0 = keine */
int  druck_spool_original(const uint8_t* daten, uint32_t n);
int  druck_spool_oeffnen(void);                            /* Druckdialog; der Spool gehoert danach dem Dialog */
void druck_spool_abbrechen(void);
#endif
