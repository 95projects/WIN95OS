/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
#ifndef TREIBER_LADEN_H
#define TREIBER_LADEN_H

#include <stdint.h>

/*
 * Lader fuer eigene Treiber (Phase 8.6, C:\TREIBER) — siehe
 * PHASE8_6_PLAN.md und w95treiber.h fuer die volle Einordnung.
 *
 * Reihenfolge beim Boot (siehe kernel.c):
 *   1. treiber_eigene_laden_erlaubt() — prueft den Ein-Boot-Schalter
 *      (siehe dort) und loescht ihn sofort, egal wie das Ergebnis
 *      ausfaellt
 *   2. Falls erlaubt: treiber_verzeichnis_laden() — durchsucht
 *      C:\TREIBER\, prueft jede Datei, laedt gueltige Klasse-1-
 *      Treiber und traegt jede Datei (ob geladen oder abgelehnt) bei
 *      treiber_eintragen() ein
 *   3. In der Hauptschleife, direkt neben usb_hid_poll():
 *      treiber_eigene_poll() — ruft die poll_oder_irq()-Funktion
 *      jedes erfolgreich geladenen Treibers auf
 */

/* Systemsteuerung ruft das auf, wenn der Nutzer den Schalter "Eigene
 * Treiber beim naechsten Start laden" einschaltet — legt die
 * Flag-Datei an. Gibt 0 bei Erfolg zurueck. */
int treiber_eigene_fuer_naechsten_start_aktivieren(void);

/* Schalter wieder ausschalten (Flag-Datei entfernen, falls
 * vorhanden) — fuer den Fall, dass der Nutzer es sich noch vor dem
 * naechsten Neustart anders ueberlegt. */
void treiber_eigene_fuer_naechsten_start_deaktivieren(void);

/* Ist der Schalter GERADE (fuer den naechsten Start) aktiv? Rein
 * informativ fuer die Anzeige — die eigentliche Pruefung passiert
 * beim Booten selbst, siehe treiber_verzeichnis_laden(). */
int treiber_eigene_fuer_naechsten_start_aktiv(void);

/* Vom Boot-Code aufgerufen — siehe Reihenfolge oben. */
void treiber_verzeichnis_laden(void);

/* Von der Hauptschleife aufgerufen — siehe Reihenfolge oben. */
void treiber_eigene_poll(void);

/* Fuer ata.c — Dispatch-Ziel fuer eigene Blockgeraete-Treiber
 * (Klasse 2), analog zu ahci.h/nvme.h/usb_msc.h. */
int treiber_block_device_present(int drive);
int treiber_block_read_sectors(int drive, uint32_t lba, uint32_t count, void* buf);
int treiber_block_write_sectors(int drive, uint32_t lba, uint32_t count, const void* buf);

#endif /* TREIBER_LADEN_H */
