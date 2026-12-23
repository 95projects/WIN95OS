/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
#ifndef AV1_H
#define AV1_H
#include <stdint.h>

/*
 * Win95OS - AV1-Decoder (eigene Umsetzung nach der AV1-Bitstrom-Spezifikation von AOMedia, Verhalten bitgenau wie die Referenz).
 * Umfang: Profil 0/1/2 (8/10/12 Bit, 4:2:0/4:4:4/4:2:2/Mono), alle Werkzeuge der Spezifikation (Intra-Block-Copy, Palette,
 * Verbundvorhersage, Warp, OBMC, Skalierung der Referenzen, Super-Aufloesung, CDEF, Schleifenrestauration, Filmkorn).
 * Nicht enthalten: Large-Scale-Tile-Dekodierung und Tile-Listen (fuer Video im Browser nicht gebraucht), raeumliche
 * Skalierbarkeit (es wird die oberste gelieferte Ebene des Betriebspunkts 0 ausgegeben).
 * Keine Gleitkommazahlen, kein SSE (der Kernel baut mit -mno-sse).
 */

struct av1_ctx;

struct av1_bild {
    const uint16_t* plane[3];   /* Y, U, V (bei Mono: U und V zeigen auf Mittelgrau) */
    int stride[3];              /* in Elementen (nicht Bytes) */
    int breite, hoehe;          /* sichtbare Groesse (nach Super-Aufloesung) */
    int bits;                   /* 8, 10 oder 12 */
    int sub_x, sub_y;           /* Unterabtastung der Farbebenen */
    uint32_t serial;            /* laufende Nummer des gezeigten Bildes */
};

enum av1_fehler {
    AV1_OK = 0,
    AV1_F_SYNTAX = 1,           /* kaputter Datenstrom */
    AV1_F_NICHT_UNTERSTUETZT,   /* siehe av1_fehlertext() */
    AV1_F_SPEICHER,
};

struct av1_ctx* av1_neu(void);
void av1_frei(struct av1_ctx* c);
void av1_zuruecksetzen(struct av1_ctx* c);      /* z.B. nach einem Sprung: auf die naechste Sequenzkopfzeile/Schluesselbild warten */

/* Konfigurations-OBUs (aus 'av1C' bzw. CodecPrivate nach den 4 Kopfbytes); darf auch leer sein. */
int av1_konfig(struct av1_ctx* c, const uint8_t* d, int n);
/* Eine Zeiteinheit (eine Folge von OBUs im "Low overhead"-Format, wie in MP4/WebM). Rueckgabe 0 = ok. */
int av1_sample(struct av1_ctx* c, const uint8_t* d, int n);
/* Naechstes gezeigtes Bild (1 = ja). Der Zeiger bleibt bis zum naechsten av1_sample()/av1_ausgabe() gueltig. */
int av1_ausgabe(struct av1_ctx* c, struct av1_bild* out);

int av1_breite(const struct av1_ctx* c);
int av1_hoehe(const struct av1_ctx* c);
int av1_bits(const struct av1_ctx* c);
int av1_letzter_fehler(const struct av1_ctx* c);
const char* av1_fehlertext(const struct av1_ctx* c);
#endif
