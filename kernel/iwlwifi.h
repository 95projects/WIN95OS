/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
#ifndef IWLWIFI_H
#define IWLWIFI_H

/*
 * Intel-WLAN (iwlwifi-Familie: AX200/AX201/AX210/AX211)
 *
 * Stufe 0: Karte erkennen, in den Zustand "bereit" bringen, Hardware-Revision und RF-Kennung lesen
 * und daraus den Namen der passenden Firmware-Datei ableiten (wie iwl_drv_get_fwname_pre()).
 * Stufe 1/2a: die eingebundene Firmware (firmware/iwlwifi-*, seit 26.11.2026 echte Dateien aus
 * linux-firmware) starten, auf ALIVE warten, Init-Ablauf, NVM und MAC-Adresse lesen.
 * NOCH NICHT: Suchen, Verbinden, Daten (Stufe 2b) - die Karte taucht im WLAN-Fenster nicht als
 * nutzbare Karte auf. Alles ungetestet auf echter Hardware.
 */

int iwlwifi_init(void);                 /* Anzahl gefundener Intel-WLAN-Karten */
int iwlwifi_anzahl(void);

/* Diagnosezeile n (0..3) der ersten Karte. 1 = Zeile geschrieben, 0 = keine. */
int iwlwifi_zeile(int n, char* buf, int max);

#endif
