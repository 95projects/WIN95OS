/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
#ifndef HELLIGKEIT_H
#define HELLIGKEIT_H

/*
 * Bildschirmhelligkeit — Stufe 5 des AML-Interpreters (siehe
 * AML_STATUS.md und Chat-Verlauf). Baut komplett auf Stufe 1+2 auf
 * (Katalog + Methodenausfuehrung inkl. Paket-Rueckgabe) — braucht
 * KEINE neue Bytestrom-Ebene wie Stufe 3/4.
 *
 * _BCL/_BCM/_BQC sind laut ACPI 6.5 Anhang B ("Video Extensions")
 * NICHT an ein bestimmtes _HID gebunden (anders als Akku/Deckel) --
 * sie haengen an einem "Display Output Device" innerhalb eines
 * Video-Adapter-Geraets, ueblicherweise per _ADR statt _HID
 * identifiziert. Deshalb sucht helligkeit_init() nicht nach einer ID,
 * sondern nach dem ERSTEN katalogisierten Geraet, das alle drei
 * Methoden gleichzeitig besitzt.
 *
 * _BCL gibt laut Spezifikation eine Liste von Helligkeitsstufen
 * zurueck, deren ERSTE ZWEI Elemente die vom Hersteller empfohlenen
 * Werte fuer Akku- bzw. Netzbetrieb sind (die auch nochmal spaeter in
 * der Liste auftauchen) — wir ueberspringen diese beiden und
 * behandeln den Rest als die eigentliche Stufenliste.
 */

void helligkeit_init(void);
int  helligkeit_vorhanden(void);

/* Aktuelle Helligkeit in Prozent (0-100), -1 bei Fehler/nicht
 * vorhanden. _BQC liefert laut Konvention direkt einen Prozentwert
 * aus der _BCL-Liste. */
int helligkeit_prozent(void);

/* Setzt die Helligkeit auf die NAECHSTGELEGENE von der Hardware
 * tatsaechlich unterstuetzte Stufe (aus _BCL) — viele Bildschirme
 * lehnen beliebige Zwischenwerte ab, deshalb wird hier NICHT einfach
 * der angeforderte Wert durchgereicht. Gibt 1 bei Erfolg zurueck. */
int helligkeit_setzen(int prozent);

#endif /* HELLIGKEIT_H */
