/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
#ifndef WEBCODECS_H
#define WEBCODECS_H

#include <stdint.h>

/*
 * Unterbau fuer WebCodecs (VideoDecoder/AudioDecoder): nutzt die vorhandenen Decoder des Browsers (H.264, VP9, AV1, Opus, AAC, MP3). Operationen >= 70
 * (D.geraet reicht sie hierher durch). Bilder kommen als RGBA (8 Byte Kopf: Breite, Hoehe als 32-Bit LE) und Ton als 16-Bit-PCM (8 Byte Kopf: Kanaele, Rate).
 */
enum {
    WC_VDEC_NEU = 70,       /* a = Codec (1 H.264, 2 VP9, 3 AV1) ; in = Beschreibung (avcC/av1C), darf leer sein ; Rueckgabe Slot (0..3) oder -1 */
    WC_VDEC_DATEN = 71,     /* a = Slot, b = Format (0 = Laengenpraefix/AVCC bzw. rohe Einheit, 1 = Annex B) ; in = Chunk ; Rueckgabe 0 ok, <0 Fehler */
    WC_VDEC_BILD = 72,      /* a = Slot ; out = Kopf + RGBA ; Rueckgabe Laenge, 0 = kein Bild mehr */
    WC_VDEC_ENDE = 73,      /* a = Slot */
    WC_VDEC_LEEREN = 74,    /* a = Slot: Bildspeicher ausgeben/verwerfen */
    WC_ADEC_NEU = 75,       /* a = Codec (1 Opus, 2 AAC, 3 MP3), b = Kanaele ; in = Beschreibung (AudioSpecificConfig) ; Rueckgabe Slot oder -1 */
    WC_ADEC_DATEN = 76,     /* a = Slot ; in = Chunk ; out = Kopf + PCM ; Rueckgabe Laenge, 0 = nichts, <0 Fehler */
    WC_ADEC_ENDE = 77,
    WC_IMG_DEKOD = 78       /* in = Bilddatei ; out = Kopf (w,h) + RGBA ; Rueckgabe Laenge, 0 = Fehler */
};

int wcod_aufruf(int op, int a, int b, const uint8_t* in, uint32_t in_len, uint8_t* out, uint32_t out_max);

#endif
