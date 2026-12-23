/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
#ifndef MEDIENZUGRIFF_H
#define MEDIENZUGRIFF_H
#include <stdint.h>
/*
 * Kamera und Mikrofon fuer Webseiten (getUserMedia). Eine Seite bekommt Zugriff erst, nachdem der Nutzer im Fenster
 * "Erlauben" gedrueckt hat; die Entscheidung gilt nur bis die Seite beendet wird. Kamera = UVC-Kamera (uvc.c), Mikrofon = Audio-Eingang (audio.c).
 */
/* Was ist da? Bit 0 = Kamera, Bit 1 = Mikrofon. Namen (oder "") */
int  mz_verfuegbar(void);
const char* mz_kamera_name(void);
const char* mz_mikro_name(void);
/* Rueckfrage. maske: Bit 0 Kamera, Bit 1 Mikrofon; host = Anzeigename der Seite. 0 = gestartet, -1 = es laeuft schon eine. */
int  mz_fragen(int maske, const char* host);
/* Stand: -1 offen, 0 blockiert, 1 erlaubt (danach ist die Rueckfrage frei). */
int  mz_stand(void);
int  mz_erlaubt(void);                 /* Maske der in dieser Seite erlaubten Geraete */
/* Kamera: Wunschgroesse -> (w << 16 | h) oder <0 */
int  mz_kam_oeffnen(int wunsch_w, int wunsch_h);
/* Neues Bild als RGBA (Bytes R,G,B,255) in ziel (max_px Pixel). 1 = neues Bild (*w,*h gesetzt), 0 = nichts Neues, <0 Fehler */
int  mz_kam_bild(uint8_t* ziel, uint32_t max_px, int* w, int* h);
void mz_kam_schliessen(void);
/* Mikrofon: 16 Bit Mono */
int  mz_mik_oeffnen(uint32_t rate);
int  mz_mik_lesen(void* ziel, uint32_t max);
void mz_mik_schliessen(void);
void mz_seitenende(void);              /* alles schliessen, Erlaubnis vergessen */
#endif
