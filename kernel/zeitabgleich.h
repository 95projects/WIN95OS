/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
#ifndef ZEITABGLEICH_H
#define ZEITABGLEICH_H
#include <stdint.h>

/*
 * Win95OS - Uhrzeit ueber das Netz stellen (SNTP, RFC 4330), Nov 2026
 *
 * Optional: Haekchen im Uhr-Applet (Datum/Uhrzeit), Vorgabe AUS. Ist es an,
 * fragt eine kurze Hintergrund-Task beim Start (sobald eine IP-Adresse da ist)
 * und danach alle 6 Stunden einen Zeitserver (pool.ntp.org) und stellt die
 * CMOS-Uhr. Die Uhr zeigt wie bisher Ortszeit; die Umrechnung von UTC nimmt
 * ZEITZONE aus SYSTEM.DAT: leer oder "MEZ" = Mitteleuropa mit Sommerzeit
 * (EU-Regel: letzter Sonntag im Maerz bis letzter Sonntag im Oktober, je
 * 01:00 UTC), sonst "UTC+1", "UTC-5", "UTC+5:30" (fest, ohne Sommerzeit).
 *
 * Einstellung: C:\WIN95OS\ZEIT.CFG (AUTOMATISCH=0/1, SERVER=...).
 * Die Antwort wird geprueft (Server-Modus, Stratum 1..15, nicht "unsynchronisiert",
 * unsere Anfragekennung kommt zurueck, Jahr plausibel); sonst bleibt die Uhr unberuehrt.
 */

void zeitabgleich_tick(void);           /* aus der Hauptschleife */
int  zeitabgleich_an(void);
void zeitabgleich_setzen(int an);       /* speichert; beim Einschalten sofort ein Abgleich */
int  zeitabgleich_laeuft(void);
int  uhr_sekunden_an(void);             /* Sekunden in der Taskleisten-Uhr (ZEIT.CFG: SEKUNDEN=0/1) */
void uhr_sekunden_setzen(int an);
const char* zeitabgleich_status(void);  /* z.B. "Zuletzt gestellt: 2026-11-15 13:20:05 (um +3 s)" */
const char* zeitabgleich_server(void);
void zeit_jetzt_utc(uint32_t* unix_s, int* versatz_min);   /* jetzt als UTC-Sekunden seit 1970 und Zeitzonenversatz in Minuten (Retro Watch) */

#endif
