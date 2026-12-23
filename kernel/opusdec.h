/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
#ifndef OPUSDEC_H
#define OPUSDEC_H
/* Duenner Wrapper um das gebundelte libopus (Festkomma, nur Decoder). Ausgabe: 16-Bit interleaved, 48 kHz. */
struct opusdec;
struct opusdec* opusdec_neu(int kanaele);                  /* 1 oder 2 */
void opusdec_frei(struct opusdec* d);
/* Ein Paket dekodieren. Rueckgabe: Samples je Kanal (>0) oder <0 bei Fehler. n==0 / data==0 = Paketverlust (PLC). */
int opusdec_paket(struct opusdec* d, const unsigned char* data, int n, short* pcm, int max_samples);
void opusdec_zuruecksetzen(struct opusdec* d);
#endif
