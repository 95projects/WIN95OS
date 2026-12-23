/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
#ifndef AML_FIELD_H
#define AML_FIELD_H

#include <stdint.h>

/*
 * Feldzugriff — Stufe 3 (siehe AML_STATUS.md und Chat-Verlauf). Baut
 * auf dem Regionen-/Felderkatalog aus Stufe 1 (aml.h) auf.
 *
 * Unterstuetzte Region-Adressraeume: SystemMemory, SystemIO,
 * EmbeddedControl, PCI_Config — das deckt praktisch alles ab, was fuer
 * Akku/Deckel/Netzteil/Thermik gebraucht wird, plus die auf echter
 * Hardware haeufigen Chipsatz-/LPC-Bruecken-Register. PCI_Config
 * leitet Bus/Device/Function aus dem _ADR des umschliessenden Geraets
 * ab (siehe aml_field.c) — mit der dort dokumentierten Vereinfachung,
 * dass die Busnummer immer 0 angenommen wird (keine PCI-zu-PCI-
 * Bruecken-Aufloesung). NICHT unterstuetzt: SMBus (kein SMBus-Host-
 * Controller-Treiber in diesem Projekt vorhanden), CMOS, PCIBarTarget,
 * IPMI, GenericSerialBus, GeneralPurposeIO, PCC — ein Zugriff auf ein
 * Feld in einer dieser Regionen liefert sauber "nicht gefunden" statt
 * falsch weiterzumachen.
 *
 * EMBEDDED CONTROLLER: Die beiden I/O-Ports fuer das EC-Protokoll
 * (Status/Kommando- und Datenport) sind auf 0x66/0x62 FEST verdrahtet
 * (siehe unten) statt aus dem echten EC-Geraet (_HID PNP0C09) und
 * dessen _CRS gelesen zu werden — das waere der spezifikationstreue
 * Weg, braucht aber Stufe 4 (_CRS-Auswertung). 0x66/0x62 sind
 * allerdings ein seit den fruehen 1990ern durchgehend eingehaltener
 * De-facto-Standard (jedes uns bekannte x86-Notebook nutzt genau
 * diese beiden Ports fuer den PRIMAEREN EC) — eine bewusste,
 * dokumentierte Vereinfachung, kein Rateversuch ins Blaue.
 *
 * Jede EC-Wartepolling-Schleife hat eine feste Versuchsobergrenze
 * (siehe aml_field.c) — nach der Heap-Deadlock-Lehre aus diesem
 * Projekt (siehe SMP_STATUS.md) wird hier NIRGENDS unbegrenzt auf
 * Hardware gewartet.
 */

/* Liest/schreibt den Wert eines per Stufe 1 katalogisierten
 * Field-Unit-Namens (aml_feld_suchen() in aml.h). Werte bis 64 Bit
 * Breite. Gibt 1 bei Erfolg zurueck (*wert_out gesetzt bzw. der neue
 * Wert geschrieben), 0 wenn das Feld nicht gefunden wurde, in einer
 * nicht unterstuetzten Region liegt, breiter als 64 Bit ist, oder ein
 * EC-Zugriff das Zeitlimit ueberschritten hat. */
int aml_feldwert_lesen(const char* pfad, uint64_t* wert_out);
int aml_feldwert_schreiben(const char* pfad, uint64_t wert);

#endif /* AML_FIELD_H */
