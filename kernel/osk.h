/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
#ifndef OSK_H
#define OSK_H

#include <stdint.h>

/*
 * Bildschirmtastatur (Overlay des Fenstermanagers, kein Fenster).
 *
 * Sie sieht aus wie eine Tastatur der 90er (Win95-Knoepfe, wg_knopf) und speist ihre Tasten ueber
 * keyboard_taste() in dieselbe Tastenschicht wie PS/2 und USB: Layout, Tot-Tasten, Feststelltaste und Strg-Kombinationen
 * verhalten sich wie bei einer echten Tastatur. Als Overlay (nicht als Fenster) nimmt sie nie den Eingabefokus:
 * ein Tippen auf eine Taste geht an das Fenster, das vorher den Fokus hatte.
 *
 * Wann sie sichtbar ist (osk_sichtbar()):
 *   - "komplett deaktiviert" (TASTATUR.CFG, Systemsteuerung > Tastatur): nie.
 *   - sonst, wenn der Nutzer sie von Hand eingeschaltet hat (Knopf in der Systemsteuerung oder Symbol in der Taskleiste): ja.
 *   - sonst, wenn der Nutzer sie von Hand ausgeblendet hat (X im Titel, Knopf, Symbol): nein, bis sich die Tastatur-
 *     Lage aendert (Tastatur wird ein-/ausgesteckt).
 *   - sonst automatisch: genau dann, wenn keine Tastatur erkannt ist (keyboard_physisch_da() == 0).
 */

void osk_zeichnen(void);                      /* aus wm_redraw_all(), ueber den Fenstern, unter Startmenue/Taskleiste */
int  osk_maus(int32_t mx, int32_t my, uint8_t tasten, uint8_t vorher);   /* 1 = Ereignis verbraucht */
void osk_tick(void);                          /* einmal pro Bild: Tastatur-Lage pruefen, ggf. neu zeichnen */

int  osk_sichtbar(void);
void osk_umschalten(void);                    /* von Hand ein-/ausblenden (Taskleistensymbol, Systemsteuerung) */

int  osk_deaktiviert(void);                   /* 1 = komplett deaktiviert */
void osk_deaktiviert_setzen(int aus);         /* wirkt sofort; Speichern: tastcfg_osk_speichern() */
int  osk_symbol_anzeigen(void);               /* Taskleistensymbol da? (nicht deaktiviert und keine Tastatur / OSK sichtbar) */

#endif /* OSK_H */
