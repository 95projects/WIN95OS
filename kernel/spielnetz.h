/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2027 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
#ifndef SPIELNETZ_H
#define SPIELNETZ_H
/* spielnetz.h — kleiner TCP-Server fuer Spiele im eigenen Netzwerk (SYS_SPIELNETZ). Ein Programm oeffnet einen Port,
 * nimmt bis zu SPN_PLAETZE Verbindungen an und spricht mit ihnen ohne zu warten. Es gibt im Kernel nur EINEN Listener:
 * benutzt ihn schon etwas anderes (Bildschirmfreigabe, Dateifreigabe), sagt SPN_OEFFNEN das (-2) und nimmt ihn nicht weg.
 * Beitreten geht mit den vorhandenen Aufrufen (netz_klartext_start, netz_senden, netz_lesen). */
#define SPN_OEFFNEN   1   /* a = Port (1024..65535) -> 0; -2 Listener belegt, -3 kein Netzwerk, -4 ein anderes Programm ist Gastgeber */
#define SPN_ANNEHMEN  2   /* -> Platz 0..SPN_PLAETZE-1; -1 niemand wartet; -2 der Listener wurde uns genommen */
#define SPN_SENDEN    3   /* a = Platz, b = Daten, c = Laenge -> uebernommene Bytes (auch 0); -1 Verbindung weg */
#define SPN_LESEN     4   /* a = Platz, b = Puffer, c = Groesse -> Bytes, 0 nichts, -1/-2 Verbindung weg */
#define SPN_TRENNEN   5   /* a = Platz */
#define SPN_ENDE      6   /* nicht mehr lauschen, alle trennen */
#define SPN_EIGENE_IP 7   /* b = 4 Byte -> 0; -3 noch keine Adresse */
#define SPN_PLAETZE   3
int spielnetz_aufruf(int task, int op, int a, void* b, int c);
void spielnetz_task_ende(int task);
void spielnetz_tick(void);
#endif
