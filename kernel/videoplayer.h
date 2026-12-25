/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
#ifndef VIDEOPLAYER_H
#define VIDEOPLAYER_H

#include <stdint.h>

/*
 * Win95OS - Videoplayer: spielt H.264-Videos aus MP4-Dateien (.MP4 .M4V .MOV), WebM/MKV
 * und AVI mit MJPEG-Bild und PCM-Ton (wie das Programm Kamera sie schreibt).
 * Decoder: h264.c, Container: mp4.c. Laeuft als eigene Hintergrund-Task (wie die Medienwiedergabe),
 * damit die Oberflaeche waehrend der Wiedergabe bedienbar bleibt.
 */

void programm_videoplayer_open(void);
void programm_videoplayer_open_pfad(const char* pfad);
void programm_videoplayer_spielen_pfad(const char* pfad);   /* oeffnen und sofort abspielen */
/* Steuerung durch den Browser (MediaSource). Siehe mse.h. */
int  programm_videoplayer_mse_laeuft(void);
int  programm_videoplayer_mse_start(void);                 /* 1 = laeuft/gestartet, 0 = Player belegt */
void programm_videoplayer_mse_stop(void);
uint32_t programm_videoplayer_pos_ms(void);
int  programm_videoplayer_zustand(void);                    /* 0 aus, 1 wartet auf Daten, 2 spielt, 3 angehalten, 4 zu Ende, 5 Fehler */
void programm_videoplayer_pause_setzen(int pause);
void programm_videoplayer_springen(uint32_t ms);
const char* programm_videoplayer_fehler(void);
int  programm_videoplayer_seite_spielen_pfad(const char* pfad);   /* Wiedergabe im Browserfenster (ohne Playerfenster); 0 = belegt */
int  programm_videoplayer_seite_aktiv(void);
extern void (*videoplayer_seite_neu_fn)(void);     /* Browser: neues Bild fuer das <video> der Seite (statt ganzes Fenster neu zeichnen) */
void programm_videoplayer_seite_stop(void);
int  programm_videoplayer_seite_umschalten(void);                 /* Pause/weiter/neu starten */
const uint32_t* programm_videoplayer_bild(int* w, int* h);        /* aktuelles Bild 0x00RRGGBB oder 0 */
uint32_t programm_videoplayer_dauer_ms(void);
void programm_videoplayer_schleife_setzen(int an);   /* <video loop>: nahtlos von vorn */
void programm_videoplayer_lautstaerke_setzen(int prozent, int stumm);   /* 0..100, Stumm; gilt fuer die laufende und folgende Wiedergabe */
void programm_videoplayer_tick(void);   /* aus der Hauptschleife: Bild neu zeichnen, wenn ein neues Bild da ist */

#endif
