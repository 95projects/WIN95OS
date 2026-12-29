/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2027 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
#ifndef SPIELEINGABE_H
#define SPIELEINGABE_H
#include <stdint.h>
/* Eingabe fuer Spiele (SYS_SPIEL_EINGABE): gehaltene Tasten und "gefangene" Maus (nur Bewegung, Zeiger unsichtbar).
 * Beides gibt es nur fuer das Fenster mit dem Eingabefokus. Die Maus wird wieder frei bei Esc, Windows-Taste, Fokuswechsel,
 * Minimieren, oder wenn das Programm eine Sekunde lang nicht mehr nachfragt (haengt). */
struct spiel_eingabe {             /* muss zu userlib/w95lib.h passen */
    uint8_t tasten[32];            /* Bit je Taste: Set-1-Code, erweiterte Tasten + 128 */
    int32_t dx, dy;                /* Mausweg seit der letzten Abfrage, nur solange gefangen */
    int32_t maus;                  /* Bit0 linke, Bit1 rechte Taste */
    int32_t fokus, gefangen;
};
void spiel_taste_merken(int key, int down);
void spiel_tasten_vergessen(void);
int  spiel_maus_gefangen(void);
void spiel_maus_bewegung(int32_t dx, int32_t dy);
void spiel_eingabe_holen(int win_id, int fangen, struct spiel_eingabe* e);
#endif
