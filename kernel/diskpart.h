/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
#ifndef DISKPART_H
#define DISKPART_H

/*
 * diskpart — Partitionswerkzeug (Kernel-Shell UND Bootmanager-Shell, gleicher Kern).
 *
 * Zeilenweise bedient, ohne selbst zu warten (wichtig fuer die ereignisgesteuerte Kernel-Shell):
 *   dp_start();                       // Sitzung beginnen
 *   Prompt anzeigen: dp_prompt()
 *   Zeile lesen -> if (!dp_zeile(z)) beenden;
 * Bestaetigungen ("JA") laufen ueber den Zustand im Kern: die naechste Zeile ist die Antwort.
 * Befehle siehe 'help' im Werkzeug bzw. DISKPART_STATUS.md.
 */
void        dp_start(void);
const char* dp_prompt(void);
int         dp_zeile(const char* zeile);     /* 0 = Werkzeug beenden */

#endif
