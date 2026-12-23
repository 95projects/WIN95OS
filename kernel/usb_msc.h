/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
#ifndef USB_MSC_H
#define USB_MSC_H

#include <stdint.h>

struct usb_geraet;   /* siehe usb.h — Vorwaertsdeklaration, gleiches
                       * Muster wie usb_hub.h */

/*
 * USB-Mass-Storage-Klassentreiber (Phase 8a, Plan-Abschnitt 7)
 *
 * Unterstuetzt nur Bulk-Only Transport (Interface-Protokoll 0x50) mit
 * SCSI-Transparent-Befehlssatz (Interface-Subklasse 0x06) — mit
 * Abstand die haeufigste Kombination bei echten USB-Sticks. Andere
 * Subklassen (RBC, UFI, ATAPI-8070i, ...) und CBI-Transport werden
 * bewusst nicht unterstuetzt.
 *
 * Ordnet jedem gefundenen Laufwerk eine "Drive"-Nummer ab
 * USB_MSC_DRIVE_BASIS zu (siehe ata.h) — ata_read_sectors()/
 * ata_write_sectors() reichen Anfragen fuer diese Nummern automatisch
 * hierher durch, FAT32 (fat32.c) merkt den Unterschied nicht.
 *
 * Wird automatisch von usb.c aufgerufen, sobald ein enumeriertes
 * Geraet die passende Interface-Klasse/-Subklasse/-Protokoll meldet
 * — kein manueller Aufruf noetig.
 *
 * Bewusste Vereinfachung: keine Bulk-Only-Mass-Storage-Reset-
 * Wiederherstellung bei einem fehlgeschlagenen Kommando (CSW-Status
 * "Failed"/"Phase Error" oder Signatur-Fehler) — es wird nur einmal
 * REQUEST SENSE zur Diagnose nachgefragt und der Aufruf als
 * fehlgeschlagen gemeldet. Ein cleverer Wiederherstellungsversuch
 * (Bulk-Only-Reset-Klassenanfrage + Clear-Halt auf beiden Bulk-
 * Endpunkten) waere der naechste Ausbauschritt, sollte sich das in
 * der Praxis als noetig erweisen.
 */
void usb_msc_geraet_gefunden(struct usb_geraet* g);

/* Geraet wurde abgezogen: Laufwerk aus der Liste, Buchstaben aushaengen (fuer Hot-Plug). */
void usb_msc_geraet_entfernt(struct usb_geraet* g);

/* Kartenleser: leere Einschuebe auf neue Karten, belegte auf entnommene pruefen (Hauptschleife, ~1/s). */
void usb_msc_tick(void);

/* Fuer ata.c — siehe dort. */
int usb_msc_device_present(int drive);
/* 1 = ein Laufwerk laeuft ueber USB Attached SCSI; aus = kurze Beschreibung (z.B. "UAS mit Streams, bis 7 Befehle gleichzeitig") */
int usb_msc_uas_info(char* aus, int max);
int usb_msc_read_sectors(int drive, uint64_t lba, uint32_t count, void* buf);
int usb_msc_write_sectors(int drive, uint64_t lba, uint32_t count, const void* buf);
uint32_t usb_msc_sektor_groesse(int drive);

#endif /* USB_MSC_H */
