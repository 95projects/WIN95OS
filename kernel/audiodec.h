/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
#ifndef AUDIODEC_H
#define AUDIODEC_H
#include <stdint.h>
#include <stddef.h>
/*
 * Ganze Audiodatei im Speicher -> PCM (fuer Web Audio decodeAudioData). Erkannt wird am Inhalt:
 *   Ogg mit Opus, WebM/Matroska und MP4/M4A mit Opus oder AAC-LC, roher AAC (ADTS), MP3 (mpa.c), FLAC (flac.c, 1-2 Kanaele).
 * Nicht unterstuetzt (ehrliche Fehlertexte): Vorbis, HE-AAC, mehr als 2 Opus-/FLAC-Kanaele.
 * Rueckgabe 0 = ok: *pcm (kmalloc, vom Aufrufer mit audiodec_frei) enthaelt frames*kan 16-Bit-Werte, verschraenkt.
 * Rueckgabe <0: *fehler zeigt auf einen festen Text.
 */
#define AUDIODEC_MAX_WERTE (16u * 1024u * 1024u)    /* 32 MB PCM: etwa 2,9 Minuten Stereo bei 48 kHz */
int audiodec_dekodieren(const uint8_t* daten, size_t n, int16_t** pcm, uint32_t* frames, int* kan, int* rate, const char** fehler);
/* Wie oben, aber mit eigener Obergrenze (Werte = Frames x Kanaele); die Medienwiedergabe erlaubt laengere Stuecke.
 * Rueckgabe 1 = Obergrenze erreicht, *pcm enthaelt nur den Anfang (der Rest fehlt). */
int audiodec_dekodieren_max(const uint8_t* daten, size_t n, int16_t** pcm, uint32_t* frames, int* kan, int* rate, const char** fehler, uint32_t max_werte);
void audiodec_frei(int16_t* pcm);
#endif
