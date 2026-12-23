/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
#ifndef BROTLI_H
#define BROTLI_H
#include <stdint.h>
/*
 * Win95OS - Brotli-Decoder (RFC 7932), von Grund auf geschrieben (brotli.c); die Spezifikationsdaten
 * (statisches Woerterbuch, Transformationen, Kontexttabelle) stehen in brotli_daten.c.
 *
 * Entpackt einen Strom in einem Zug in einen Puffer fester Groesse (kein Ringpuffer: Rueckverweise zeigen direkt in die Ausgabe).
 * Rueckgabe: 0 = vollstaendig und gueltig entpackt, -1 = Datenfehler, 1 = Ausgabepuffer zu klein. *aus_len = geschriebene Bytes.
 */
int brotli_entpacken(const uint8_t* ein, uint32_t ein_len, uint8_t* aus, uint32_t aus_cap, uint32_t* aus_len);

/* Daten (brotli_daten.c) */
extern const unsigned char br_size_bits[32];
extern const unsigned int br_offsets[32];
extern const unsigned char br_dict[122784];
extern const unsigned char br_prefsuf[217];
extern const unsigned short br_prefsuf_map[50];
extern const int br_ntrans;
extern const unsigned char br_trans[363];
extern const short br_cutoff[10];
extern const unsigned char br_ctx[2048];
#endif
