/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
#ifndef H264_H
#define H264_H

#include <stdint.h>

/*
 * Win95OS - H.264/AVC-Decoder (eigene Umsetzung nach ITU-T H.264)
 *
 * Umfang: Progressive 4:2:0, 8 Bit; Baseline/Main/High; I-, P- und B-Bilder;
 * CABAC und CAVLC; Transformation 4x4 und 8x8; mehrere Referenzen, Umsortierung,
 * gewichtete Vorhersage (explizit und implizit); raeumliche Direkt-Vorhersage;
 * Deblocking. Nicht enthalten (wird ehrlich als Fehler gemeldet): Zeilensprung
 * (Field/MBAFF), zeitliche Direkt-Vorhersage, Skalierungslisten, mehrere Slice-Gruppen,
 * 4:2:2/4:4:4, mehr als 8 Bit.
 *
 * Keine Gleitkommazahlen, kein SSE (der Kernel baut mit -mno-sse).
 */

struct h264_ctx;

struct h264_bild {
    const uint8_t* y; const uint8_t* u; const uint8_t* v;   /* bereits auf den sichtbaren Ausschnitt gesetzt */
    int breite, hoehe;          /* sichtbare Groesse */
    int stride_y, stride_c;
    int poc;
    uint32_t serial;            /* laufende Nummer in Decodierreihenfolge (fuer den Aufrufer) */
};

enum h264_fehler {
    H264_OK = 0,
    H264_F_SYNTAX = 1,          /* kaputter Datenstrom */
    H264_F_NICHT_UNTERSTUETZT,  /* siehe h264_fehlertext() */
    H264_F_SPEICHER,
};

struct h264_ctx* h264_neu(void);
void h264_frei(struct h264_ctx* c);
void h264_zuruecksetzen(struct h264_ctx* c);   /* z.B. nach einem Sprung: Bildspeicher leeren */

/* avcC-Block aus einem MP4 (Konfiguration mit SPS/PPS, Laengenfeldgroesse). */
int h264_avcc(struct h264_ctx* c, const uint8_t* d, int n);
/* Ein MP4-Sample (Laengenpraefix-NALUs) oder, wenn laengenfeld==0, Annex-B (Startcodes). */
int h264_sample(struct h264_ctx* c, const uint8_t* d, int n);
/* Ein einzelnes NAL ohne Startcode. */
int h264_nal(struct h264_ctx* c, const uint8_t* d, int n);
/* Restliche Bilder ausgeben (Ende des Stroms / vor einem Sprung). */
void h264_leeren(struct h264_ctx* c);

/* Naechstes ausgabebereites Bild in Anzeigereihenfolge (1 = ja). Der Zeiger bleibt bis zum naechsten
 * h264_sample()/h264_nal()/h264_ausgabe() gueltig. */
int h264_ausgabe(struct h264_ctx* c, struct h264_bild* out);

int h264_breite(const struct h264_ctx* c);   /* 0 bis ein SPS gelesen wurde */
int h264_hoehe(const struct h264_ctx* c);
int h264_letzter_fehler(const struct h264_ctx* c);
const char* h264_fehlertext(const struct h264_ctx* c);
/* VUI-Zeitangaben (num_units_in_tick / time_scale), 0 wenn nicht vorhanden */
void h264_zeitbasis(const struct h264_ctx* c, uint32_t* num_units, uint32_t* time_scale);
uint32_t h264_serial(const struct h264_ctx* c);   /* Seriennummer des zuletzt begonnenen Bildes */

#endif
