/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
#ifndef AAC_H
#define AAC_H

#include <stdint.h>

/*
 * Win95OS - AAC-LC-Decoder (eigene Umsetzung nach ISO/IEC 14496-3, Festkomma, keine Gleitkommazahlen).
 *
 * Umfang: AAC-LC (und Main ohne Praediktion), 1024er Bloecke, Lang-/Kurzfenster mit Fensterfolgen,
 * Sinus- und KBD-Fenster, Huffman-Buecher 1..11 inkl. Escape, Pulse, TNS, M/S, Intensity-Stereo,
 * PNS (Rauschersatz). Mono, Stereo und Mehrkanal (wird auf Stereo heruntergemischt).
 * Nicht enthalten (wird ehrlich als Fehler gemeldet): HE-AAC/SBR/PS, LTP, SSR/Gain-Control,
 * 960er Bloecke, Kopplungselemente.
 *
 * Ausgabe: 16 Bit, interleaved, 1 oder 2 Kanaele (aac_kanaele()).
 */

struct aac;

struct aac* aac_neu(void);
void aac_frei(struct aac* a);

/* AudioSpecificConfig (aus esds) setzen. 0 = ok, sonst Fehler (aac_fehlertext()). */
int aac_konfig(struct aac* a, const uint8_t* asc, int n);
/* Ein Rohdatenblock (ein MP4-Sample). Schreibt bis zu 1024 Bilder (je aac_kanaele() Werte) nach pcm.
 * Rueckgabe: Anzahl Bilder (>= 0) oder < 0 bei Fehler (der Zustand bleibt benutzbar). */
int aac_dekodieren(struct aac* a, const uint8_t* d, int n, int16_t* pcm);
/* Nach einem Sprung: Ueberlappungsspeicher leeren. */
void aac_zuruecksetzen(struct aac* a);

int aac_kanaele(const struct aac* a);        /* Ausgabekanaele (1 oder 2) */
uint32_t aac_abtastrate(const struct aac* a);
const char* aac_fehlertext(const struct aac* a);

#endif
