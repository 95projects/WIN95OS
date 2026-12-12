/* SPDX-License-Identifier: MPL-2.0
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
#ifndef AKKU_H
#define AKKU_H

#include <stdint.h>

/*
 * Akkustand (Phase 9.5, Abschnitt 3.2 "Laptop-Unterstuetzung") —
 * nutzt das ACPI-Grundgeruest aus Phase 8c (acpi.c/acpi_get_dsdt()).
 *
 * QEMU hat (Stand dieser Sitzung, Herbst 2026 recherchiert — siehe
 * AKKU_STATUS.md fuer Quellen/Unsicherheiten) eine optionale
 * ACPI-Batterie ("-device battery", PNP0C0A, \_SB.BAT0). Fuer echte
 * _BIF/_BST-Auswertung braeuchten wir einen vollstaendigen
 * AML-Interpreter (haben wir bewusst nicht, siehe
 * kernel/acpi.c:parse_dsdt_s5() fuer dieselbe Haltung beim
 * \_S5_-Paket) — stattdessen wird die zugrundeliegende rohe
 * I/O-Registerstruktur direkt gelesen (3 DWORDs: Zustand, Rate,
 * Ladung), deren Port wir per Byte-Suche nach der "DBST"-
 * OperationRegion im DSDT-AML finden (pragmatische Variante, exakt
 * dasselbe Prinzip wie beim \_S5_-Parser).
 *
 * WICHTIG — noch nie gegen eine echte laufende QEMU-Instanz mit
 * "-device battery" getestet (kein QEMU in dieser Sandbox
 * installierbar, kein Netzwerkzugriff). Siehe AKKU_STATUS.md fuer
 * alle offenen Unsicherheiten, bevor ihr euch darauf verlasst.
 */

/* Einmal NACH acpi_init() aufrufen. Sucht die Batterie-Register im
 * DSDT — kein Akku/kein "-device battery"? akku_vorhanden() bleibt
 * einfach 0, alles andere verhaelt sich wie auf einem Desktop-PC
 * (keine Akku-Anzeige). */
void akku_init(void);

int akku_vorhanden(void);   /* 1 = Batterie-Register gefunden */

/* Alles unten -1/0, falls akku_vorhanden() == 0. */
int akku_prozent(void);              /* 0-100, -1 = unbekannt (BATTERY_VAL_UNKNOWN) */
int akku_entlaedt(void);             /* 1 = Akkubetrieb (Batterie entlaedt sich); beim Laden oder voller Batterie am Netz 0 */
int akku_laedt(void);                /* 1 = laedt, 0 = entlaedt */
int akku_rate_promille(void);        /* Lade-/Entladerate, dieselbe 0-10000-Skala wie akku_prozent()*100, -1 = unbekannt */

/* Geschaetzte Restlaufzeit in Minuten (nur beim Entladen sinnvoll,
 * -1 wenn Laden/unbekannt/Rate 0). Grobe Schaetzung (aktuelle Rate
 * linear fortgeschrieben), keine Lastprognose. */
int akku_restlaufzeit_minuten(void);

/* Kurzer Statustext fuer Debug-/Systemsteuerungs-Anzeige. */
const char* akku_status_text(void);

#endif /* AKKU_H */
