/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
#ifndef DECKEL_H
#define DECKEL_H

/*
 * Deckel-Verhalten (Phase 9.5, Abschnitt 3.3) — ACPI-Lid-Geraet
 * (PNP0C0D, \_SB.LID0), genau wie akku.c fuer die Batterie: Suche
 * nach der zugehoerigen OperationRegion im DSDT-AML statt eines
 * vollstaendigen AML-Interpreters (siehe akku.h/AKKU_STATUS.md fuer
 * dieselbe Begruendung).
 *
 * QUELLE FUER DEN REGISTERNAMEN "LIDS": aus der QEMU-"button"-
 * Geraete-Dokumentation (dieselbe Patch-Serie wie die Batterie,
 * siehe akku.c) UND unabhaengig aus einem echten, veroeffentlichten
 * ASUS-DSDT bestaetigt (beide nennen das Feld im AML "LIDS") — ABER
 * unklar ist, ob das auch der Name der OperationRegion SELBST ist
 * (die Doku zeigt nur den Feldnamen) oder ob die Region anders heisst
 * und nur ein Feld darin "LIDS" ist. Wir suchen nach "LIDS" direkt
 * nach ExtOpPrefix+OpRegionOp (0x5B 0x80) — falls die Region anders
 * heisst, schlaegt die Suche einfach fehl (siehe deckel_vorhanden()),
 * KEIN Fehlverhalten, nur keine Erkennung. Genauso beim Touchpad
 * (TOUCHPAD_STATUS.md) schon einmal so gehandhabt.
 */

void deckel_init(void);   /* einmal NACH acpi_init() aufrufen */

int deckel_vorhanden(void);   /* 1 = Lid-Geraet erkannt */
int deckel_offen(void);       /* 1 = offen — IMMER 1, wenn kein Geraet erkannt (sicherer Default: nie ungefragt den Bildschirm abschalten) */

/* Konfigurierbare Reaktion beim Zuklappen (Systemsteuerung, siehe
 * programme.c). DECKEL_AKTION_STANDBY nur anbieten, wenn s3_verfuegbar()
 * (Ruhezustand, siehe s3.h). Aufgeweckt wird dann per Netzschalter. */
enum deckel_aktion {
    DECKEL_AKTION_NICHTS = 0,
    DECKEL_AKTION_BILDSCHIRM_AUS = 1,
    DECKEL_AKTION_STANDBY = 2,
};

void deckel_aktion_setzen(enum deckel_aktion aktion);
enum deckel_aktion deckel_aktion_get(void);

/* Einmal pro Hauptschleifen-Durchlauf aufrufen (siehe kernel.c,
 * neben touchpad_tick()) — erkennt Zuklappen/Aufklappen (Zustands-
 * WECHSEL, nicht der Rohzustand direkt) und loest die konfigurierte
 * Aktion aus. Ohne erkanntes Lid-Geraet ein no-op. */
void deckel_tick(void);

#endif /* DECKEL_H */
