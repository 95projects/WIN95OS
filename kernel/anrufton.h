/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
#ifndef ANRUFTON_H
#define ANRUFTON_H

/*
 * Gespraechston zwischen Mobilfunkmodem und Freisprecheinrichtung. Quectel-Module (EC2x/EG2x/EG9x, USB 2c7c:xxxx) geben
 * ihn als PCM (8000 Hz, 16 Bit, mono) ueber die serielle USB-Schnittstelle "NMEA" (Schnittstelle 1) aus, wenn
 * AT+QPCMV=1,0 gesetzt ist (Quectel "Voice over USB and UAC Application Note"). Gelaufen wird das nur, solange der
 * Sprachkanal (bt_sco) steht. NICHT an echter Hardware geprueft.
 */
void anrufton_tick(void);
void anrufton_dtmf(char ton);                 /* Wahlton ins laufende Gespraech (AT+VTS) */
int  anrufton_laeuft(void);                   /* 1 = Ton wird uebertragen */
const char* anrufton_fehlertext(void);        /* leer = kein Fehler */
void anrufton_zahlen(unsigned* vom_modem, unsigned* zum_modem);   /* Byte im laufenden Gespraech, fuer "Details >>" */

#endif
