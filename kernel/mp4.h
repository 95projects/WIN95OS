/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
#ifndef MP4_H
#define MP4_H

#include <stdint.h>

/*
 * Win95OS - MP4/MOV-Leser (ISO/IEC 14496-12), nur die Sample-Tabellen (moov/stbl).
 * Findet je eine Video- (avc1/avc3) und eine Audiospur (mp4a/AAC) und liefert Samples samt Zeitstempeln.
 * Fragmentiertes MP4 (moov mit mvex, danach moof/mdat): die Sample-Tabellen werden aus allen moof-Boxen gebaut.
 * mp4_weitere_fragmente() liest nach, was seit dem letzten Aufruf an Daten dazugekommen ist (Media Source).
 */

typedef int (*mp4_lese_fn)(void* ctx, uint64_t pos, void* buf, uint32_t n);   /* 0 = ok */

/* Konfiguration einer Videospur ab einem Sample. Wechselt die Aufloesung mitten im Strom (neues Init-Segment, Media Source),
 * kommt eine neue Epoche dazu. Der Speicher ist fest (kein Freigeben, damit der Player gefahrlos mitliest). */
#define MP4_EP_MAX 16
#define MP4_KONFIG_MAX 512
#define MP4_C_H264 1
#define MP4_C_AAC  2
#define MP4_C_VP9  3
#define MP4_C_OPUS 4
#define MP4_C_AV1  5
struct mp4_epoche {
    uint32_t ab;                  /* erstes Sample (logischer Index), fuer das diese Konfiguration gilt */
    uint32_t id;                  /* fortlaufende Nummer (steigt mit jeder neuen Epoche) */
    int breite, hoehe, konfig_len;
    uint8_t konfig[MP4_KONFIG_MAX];   /* avcC bzw. av1C */
};

struct mp4_spur {
    int vorhanden, typ;           /* 1 Video, 2 Audio */
    int codec;                    /* MP4_C_* */
    uint32_t zeitbasis;           /* Ticks pro Sekunde */
    uint32_t n, kap; int fest;    /* Anzahl Samples (logisch, wachsen nur), Platz in den Tabellen (fest = Live: Ringpuffer, nie umkopiert) */
    uint32_t erste;               /* Live: erstes noch vorhandenes Sample (davor mit remove() entfernt); sonst 0 */
    struct mp4_epoche ep[MP4_EP_MAX]; uint32_t ep_erste, ep_zaehler;   /* gueltig: Nummern ep_erste .. ep_zaehler-1, Platz = Nummer % MP4_EP_MAX */   /* Live-Video: Konfigurationen je Aufloesung */
    uint32_t dauer_ms;
    int breite, hoehe;            /* Video */
    int kanaele, abtastrate;      /* Audio */
    uint8_t* konfig; int konfig_len;   /* avcC bzw. av1C bzw. AudioSpecificConfig */
    int objekttyp;                /* Audio: MPEG-4 Audio Object Type */
    /* je Sample */
    uint32_t* groesse; uint32_t* pos; uint32_t* dts; int32_t* cto; uint8_t* sync;
};

struct mp4 {
    mp4_lese_fn lese; void* ctx;
    struct mp4_spur video, audio;
    uint32_t dauer_ms;
    int fragmentiert, live;
    uint64_t frag_pos, frag_pos_cur;            /* bis hierhin sind Fragmente eingelesen */
    uint32_t trk_id[2];           /* Spur-IDs (Video, Audio) */
    uint64_t base_dts[2];         /* naechste Dekodierzeit je Spur */
    uint32_t def_dur[2], def_size[2], def_flags[2];
    /* WebM/Matroska (webm.c): die Sample-Tabellen wachsen von Hand beim Lesen (webm_weitere), Zeitbasis immer 1000 */
    int webm; int wb_ende; uint32_t wb_tc, wb_ms, wb_skala_ns; int wb_trk[2]; uint32_t wb_dauer_ms;
    uint8_t* wb_fenster; uint64_t wb_fenster_pos; uint32_t wb_fenster_n;
    uint32_t tsz[2];              /* Zeitbasis der Spuren im zuletzt gelesenen Init-Segment (0 = wie die Spur) */
};

/* 0 = ok, sonst Fehlertext ueber mp4_fehlertext() */
int mp4_oeffnen(struct mp4* m, mp4_lese_fn lese, void* ctx, uint64_t dateigroesse);
/* Fuer Media Source: auch reine Tonspur erlaubt, Sample-Tabellen fest reserviert (MP4_LIVE_*_MAX Samples), so dass ein
 * anderer Task waehrend mp4_weitere_fragmente() sicher mitlesen kann. */
#define MP4_LIVE_VIDEO_MAX 90000u
#define MP4_LIVE_AUDIO_MAX 160000u
int mp4_oeffnen_live(struct mp4* m, mp4_lese_fn lese, void* ctx, uint64_t dateigroesse);
void mp4_schliessen(struct mp4* m);
/* Fragmentiert: neue moof-Boxen bis dateigroesse einlesen. Rueckgabe: Anzahl neuer Samples (Video+Audio) (>=0) oder <0. */
int mp4_weitere_fragmente(struct mp4* m, uint64_t dateigroesse);
const char* mp4_fehlertext(int rc);
/* intern, fuer webm.c */
int mp4_spur_add(struct mp4_spur* s, uint32_t gr, uint32_t pos, uint32_t dts, int32_t cto, uint8_t sync);
int mp4_spur_reservieren(struct mp4_spur* s, uint32_t cap);
int mp4_ep_neu(struct mp4_spur* s, uint32_t ab, int w, int h, const uint8_t* k, int kl);
/* WebM/Matroska: 0 = ok. webm_weitere liest weitere Elemente bis dateigroesse, hoechstens bis ein Cluster ab stop_ms
 * (0xFFFFFFFF = alles); Rueckgabe: neue Samples oder <0 */
int webm_oeffnen(struct mp4* m, mp4_lese_fn lese, void* ctx, uint64_t dateigroesse, int live);
int webm_weitere(struct mp4* m, uint64_t dateigroesse, uint32_t stop_ms);
void webm_schliessen(struct mp4* m);
/* Groesse eines Samples (Live: Ringtabelle, daher nicht direkt indizieren) */
uint32_t mp4_sample_groesse(const struct mp4_spur* s, uint32_t idx);
/* Live: Epoche (Konfiguration), die fuer das Sample idx gilt */
const struct mp4_epoche* mp4_epoche(const struct mp4_spur* s, uint32_t idx);
/* Live (Media Source remove()): Samples mit Dekodierzeit < bis_ms vorne entfernen (Video: nur bis zum letzten Sync-Sample davor).
 * Rueckgabe: Anzahl entfernter Samples. Danach ist s->erste das neue erste Sample. */
uint32_t mp4_vorn_entfernen(struct mp4_spur* s, uint32_t bis_ms);
/* Live: Samples mit Dekodierzeit >= ab_ms hinten entfernen. Rueckgabe: Anzahl. */
uint32_t mp4_hinten_entfernen(struct mp4* m, struct mp4_spur* s, uint32_t ab_ms);
/* Sample einlesen. buf muss groesse[idx] Byte fassen. */
int mp4_sample(struct mp4* m, struct mp4_spur* s, uint32_t idx, void* buf);
/* Zeit in Millisekunden (Anzeigezeit = dts + cto) */
uint32_t mp4_pts_ms(const struct mp4_spur* s, uint32_t idx);
uint32_t mp4_dts_ms(const struct mp4_spur* s, uint32_t idx);
/* Letztes Sync-Sample mit dts <= ms (Video) */
uint32_t mp4_suche_sync(const struct mp4_spur* s, uint32_t ms);
/* Audio: erstes Sample mit dts >= ms */
uint32_t mp4_suche_zeit(const struct mp4_spur* s, uint32_t ms);

#endif
