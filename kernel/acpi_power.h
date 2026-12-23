/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
#ifndef ACPI_POWER_H
#define ACPI_POWER_H

/*
 * ACPI-Stromversorgung eines Geraets (ACPI 6.5, Kapitel 7): vor D0 muessen
 * die in _PR0 genannten Power Resources eingeschaltet sein (ihre _ON-
 * Methode), erst danach wirkt _PS0 -- so macht es auch Linux
 * (acpi_device_set_power(D0)), und zwar zuerst fuer die ELTERN (Bruecken/
 * Root Ports), dann das Geraet selbst.
 *
 * Hintergrund (Hardware-Befund 24.-01.10.): auf dem B850 Pro-A lesen die
 * weiteren xHCI-Controller (Rueckseite) nur Einsen -- bis zu diesem Modul
 * fuehrte der Kernel nur _PS0 des Geraets selbst aus, nie _PR0 und nie
 * die Eltern. Der AML-Interpreter fuehrt Package nicht als Wert, deshalb
 * liest dieses Modul _PR0 direkt aus den Bytes (aml.c merkt sie).
 */

/* Schaltet die _PR0-Power-Resources EINES Geraets ein. Gibt die Anzahl
 * tatsaechlich per _ON eingeschalteter Resources zurueck (0 = keine noetig/
 * keine gefunden), -1 wenn mindestens ein _ON fehlschlug. */
int acpi_power_pr0_einschalten(const char* geraetepfad);

/* Bringt Eltern (von der Wurzel her) UND das Geraet in D0: je Ebene _PR0
 * einschalten, danach _PS0. Gibt die Gesamtzahl eingeschalteter Resources
 * zurueck; wartet danach, wenn etwas geschaltet wurde. */
int acpi_power_kette_d0(const char* geraetepfad);

#endif
