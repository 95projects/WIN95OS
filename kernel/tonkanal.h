/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
#ifndef TONKANAL_H
#define TONKANAL_H
#include <stdint.h>

/*
 * tonkanal.c — Tonkanaele fuer Programme (Dez 2026)
 *
 * Jedes Programm (= Adressraum, also auch alle seine Threads) bekommt bis zu TK_JE_PROGRAMM eigene Kanaele, die der
 * Mischer in audio.c zusammenmischt. Ein Kanal gehoert dem Programm, das ihn geoeffnet hat: andere Programme koennen
 * ihn weder beschreiben noch schliessen, und beim Programmende (auch Absturz oder Task-Manager) wird er sofort frei.
 *
 * Drei Arten:
 *   Strom  - das Programm schreibt selbst PCM (16 Bit, Mono/Stereo, 4-96 kHz), wie bisher ton_aus_*.
 *   Datei  - der Kernel laedt und dekodiert WAV, MP3, FLAC, OGG/Opus, M4A/AAC und spielt im Hintergrund ab.
 *   Puffer - das Programm uebergibt einen fertigen Klang (z. B. selbst erzeugt), der Kernel spielt ihn im Hintergrund.
 * Datei und Puffer kehren sofort zurueck; Kanaele dieser Art geben sich nach dem Abspielen selbst frei.
 * Die alten Aufrufe ton_aus_* benutzen einen "Standardkanal" des Programms (ein Strom) - sie laufen unveraendert.
 */

#define TK_MAX          12     /* Kanaele aller Programme zusammen (der Mischer hat 16 Plaetze, der Rest bleibt dem System) */
#define TK_JE_PROGRAMM  4
#define TK_SCHLEIFE     1      /* Flag fuer Datei/Puffer: endlos wiederholen, bis das Programm schliesst */
#define TK_DATEI_MAX_WERTE (24u * 1024u * 1024u)   /* 48 MB PCM: gut 4 Minuten Stereo bei 48 kHz; laengeres wird abgeschnitten */
#define TK_PUFFER_MAX   (16u * 1024u * 1024u)      /* Bytes je Puffer-Klang */

/* Fehlercodes (negativ): */
#define TK_E_KEINE_HW   -1     /* keine Tonhardware / ungueltige Angaben */
#define TK_E_BELEGT     -2     /* alle Kanaele dieses Programms oder des Systems belegt */
#define TK_E_SPEICHER   -3
#define TK_E_DATEI      -4     /* Datei fehlt, nicht lesbar oder Format nicht abspielbar (Text: tonkanal_fehlertext) */
#define TK_E_HANDLE     -5     /* kein Kanal dieses Programms */

int  tonkanal_oeffnen(uint32_t rate, int kanaele);
int  tonkanal_schreiben(int h, const void* kpuffer, uint32_t bytes);   /* blockiert, bis alles im Ring ist; kpuffer im Kernel */
int  tonkanal_frei(int h);                                            /* Bytes, die ohne Warten passen */
int  tonkanal_lautstaerke(int h, int prozent);
int  tonkanal_pause(int h, int an);                                   /* nur Datei/Puffer */
int  tonkanal_schliessen(int h, int sofort);                          /* sofort=0: Rest ausklingen lassen */
int  tonkanal_laeuft(int h);                                          /* 1 laeuft/laedt, 0 fertig, <0 Fehler */
int  tonkanal_datei(const char* pfad, int prozent, int flags);        /* pfad im Kernel, Recht schon geprueft */
int  tonkanal_puffer(const void* kpcm, uint32_t bytes, uint32_t rate, int kanaele, int prozent, int flags);
int  tonkanal_fehlertext(int h, char* out, int max);                  /* letzter Fehler dieses Programms */

/* Standardkanal fuer die alten ton_aus_*-Aufrufe */
int  tonkanal_std_oeffnen(uint32_t rate, int kanaele);
int  tonkanal_std(void);
int  tonkanal_format(int h, uint32_t* rate, int* kanaele);           /* 0 ok */                                              /* Handle oder 0 */

/* Aus task.c: das letzte Task eines Adressraums ist weg. Blockiert nicht. */
void tonkanal_prozess_ende(uint64_t cr3);
/* Fuer den Task-Manager / Details: belegte Kanaele insgesamt */
int  tonkanal_belegt(void);

#endif
