/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
#ifndef TRESOR_H
#define TRESOR_H
#include <stdint.h>
/*
 * Tresor: verschluesselter Container auf dem Systemlaufwerk (C:\TRESOR.W95), als virtuelles Laufwerk TRESOR_DRIVE.
 * C: ist die ESP und bleibt unberuehrt (Firmware muss sie lesen); der Tresor ist eine normale Datei darauf.
 * Der Inhalt wird von der Geraeteverschluesselung (geraetekrypto.c) geschuetzt wie jede andere Partition.
 * Optional: ohne Datei C:\TRESOR.W95 passiert nichts.
 */
#define TRESOR_DRIVE 64
#define TRESOR_PFAD  "C:\\TRESOR.W95"

enum { TR_OK = 0, TR_E_KEINE = -1, TR_E_C = -2, TR_E_PLATZ = -3, TR_E_ANLEGEN = -4, TR_E_ZERSTUECKELT = -5, TR_E_FORMAT = -6, TR_E_ZU_GROSS = -7 };

int  tresor_vorhanden(void);                 /* Datei existiert */
int  tresor_binden(uint64_t* sektoren);      /* Lage der Datei lesen, Laufwerk TRESOR_DRIVE bereit machen. 0 = ok */
int  tresor_anlegen(uint32_t mb);            /* Datei erzeugen, binden, FAT32 darin anlegen. 0 = ok */
int  tresor_read(uint32_t lba, uint32_t n, void* buf);
int  tresor_write(uint32_t lba, uint32_t n, const void* buf);
void tresor_tick(void);                      /* Hauptschleife: prueft, dass die Datei unveraendert an ihrem Platz liegt */
const char* tresor_fehler(int r);
int  tresor_bereit(void);
uint64_t tresor_sektoren(void);
#endif
