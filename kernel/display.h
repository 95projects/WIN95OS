/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
#ifndef DISPLAY_H
#define DISPLAY_H

#include <stdint.h>
#include "../include/boot_info.h"

/*
 * Bildschirmauflösung
 *
 * Ein Moduswechsel ist nur VOR ExitBootServices möglich — danach
 * ist UEFI GOP nicht mehr erreichbar. Die Systemsteuerung kann die
 * Auflösung deshalb nicht direkt umstellen. Sie schreibt den Wunsch
 * nach EFI\WIN95OS\ANZEIGE.CFG, der Bootloader liest ihn beim
 * nächsten Start.
 *
 * Genau wie bei Windows 95 damals: Auflösung ändern, Neustart.
 */

void display_init(struct boot_info* binfo);

/* Wie viele Auflösungen hat die Grafikkarte gemeldet? */
uint32_t display_mode_count(void);

/* Auflösung Nummer index abfragen. Rückgabe: 1 = ok, 0 = kein solcher Modus */
int display_get_mode(uint32_t index, uint32_t* width, uint32_t* height);

/* Welcher Modus läuft gerade? */
uint32_t display_active_mode(void);

/* Wunsch für den nächsten Start speichern.
 * Schreibt EFI\WIN95OS\ANZEIGE.CFG.
 * Rückgabe: 0 = ok, -1 = Fehler (z.B. Schreiben gesperrt). */
int display_set_mode(uint32_t index);

/* Aktuelle Auflösung als Text, z.B. "1024x768" */
void display_current_text(char* out, int max_len);

#endif /* DISPLAY_H */
