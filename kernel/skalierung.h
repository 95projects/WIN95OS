/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
#ifndef SKALIERUNG_H
#define SKALIERUNG_H

#include <stdint.h>

/*
 * UI-Skalierung (100-400 %, Standard 100 %).
 *
 * Der Bildschirm wird in einer kleineren "logischen" Aufloesung gezeichnet (physisch / Skalierung) und beim Anzeigen
 * vergroessert (Nachbarwert, keine Glaettung; siehe framebuffer.c). Fenster, Programme, Mauszeiger und Bildschirmtastatur
 * wachsen dadurch gleichmaessig mit. Die logische Aufloesung bleibt mindestens 640x480, die hoechste Stufe haengt also vom
 * Bildschirm ab (fb_skalierung_max()).
 *
 * Drehung (nur von Hand, Systemsteuerung > Anzeige): 0/90/180/270 Grad im Uhrzeigersinn; Touchscreens folgen der Drehung
 * (fb_beruehrung_abbilden()). Gespeichert in C:\WIN95OS\SKALIERUNG.CFG ("PROZENT=150", "DREHUNG=90"), geladen beim Start (kernel.c).
 */

extern const uint16_t skalierung_stufen[];
extern const int skalierung_stufen_anzahl;

int  skalierung_anwenden(uint32_t prozent);    /* sofort; 0 = ok, -1 = nicht moeglich */
int  skalierung_drehung_anwenden(uint32_t drehung);   /* 0..3 = 0/90/180/270 Grad im Uhrzeigersinn; sofort */
int  skalierung_speichern(void);                /* aktuelle Stufe und Drehung; 0 = ok */
void skalierung_laden(void);                   /* beim Start: gespeicherte Stufe anwenden (zu hohe Stufe wird auf das Maximum gekuerzt) */

#endif
