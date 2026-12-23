/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
#ifndef ENERGIE_H
#define ENERGIE_H
#include <stdint.h>

/*
 * Energieoptionen (Oktober 2026).
 *
 * Gilt fuer Desktop-PCs UND Laptops: jede Zeitregel gibt es einmal fuer
 * "Netzbetrieb" und einmal fuer "Akkubetrieb" (die Akku-Spalte erscheint
 * nur, wenn ein Akku erkannt wurde). Nur auf Laptops: Helligkeit bei Akku,
 * Warnschwelle, kritische Schwelle, Deckel.
 *
 * Was es gibt:
 *   - Bildschirm nach N Minuten Leerlauf ausschalten (Aktivitaet weckt ihn)
 *   - Nach N Minuten Leerlauf herunterfahren (30 s Countdown mit "Abbrechen")
 *   - Netzschalter: nichts / Beenden-Fenster / sofort herunterfahren
 *     (nur wenn das Board den Netzschalter als festen ACPI-Baustein meldet,
 *      sonst nicht abfragbar -- das steht ehrlich unter "Details >>")
 *   - Akku: Hinweis bei Warnschwelle, bei kritischer Schwelle Hinweis oder
 *     Countdown-Herunterfahren; Helligkeit senken bei Akkubetrieb
 *   - Prozessor-Temperatur (AMD Zen ueber SMN, Intel ueber den digitalen
 *     Sensor) -- nur lesen, nichts wird geregelt
 *
 * Standby (Ruhezustand, ACPI S3): Beenden-Fenster, Netzschalter, Deckel und
 * Leerlauf-Minuten (nur wenn die Plattform S3 anbietet, siehe s3.h und
 * RUHEZUSTAND_STATUS.md). Aufgeweckt wird per Netzschalter.
 *
 * Was es NICHT gibt (bewusst): Ruhezustand auf Platte (S4).
 * Luefterdrehzahl wird nicht angezeigt (nur ueber herstellerspezifische
 * ACPI-Methoden/EC erreichbar).
 *
 * Einstellungen: C:\WIN95OS\ENERGIE.DAT (SCHLUESSEL=WERT, wie TOENE.DAT).
 */

/* Nach dem Mounten von C: UND nach acpi_init()/akku_init()/deckel_init()/helligkeit_init(). */
void energie_init(void);

/* Einmal pro Hauptschleifen-Durchlauf (kernel.c, neben deckel_tick()). */
void energie_tick(void);

/* Prozessor-Temperatur in Zehntel Grad Celsius, -1000 = nicht lesbar. */
int energie_cpu_temperatur_zehntel(void);

#endif
