/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
/* Ton fuer Windows-Programme (Dez 2026): gemeinsame Teile von ton.c (Mischer, WASAPI) und ton2.c (waveOut, PlaySound,
 * DirectSound, XAudio2). Siehe ton.c fuer den Ueberblick. */
#ifndef W95_TON_H
#define W95_TON_H
#include <windows.h>
#include <stdint.h>

#define TON_RATE     48000   /* Mischer der DLL: 48 kHz Stereo */
#define TON_BLOCK    480     /* 10 ms je Mischdurchgang */

/* Kernel (kernel/windows_ton.c) */
__declspec(dllimport) intptr_t w95k_Ton(int op, intptr_t a, intptr_t b, intptr_t c);
enum { TK_DA = 0, TK_AUF = 1, TK_SCHREIB = 2, TK_WARTET = 3, TK_LAUT = 4, TK_ZU = 5, TK_SYSLAUT = 6, TK_NAME = 7, TK_KLANG = 8 };
enum { KLANG_START = 0, KLANG_ENDE = 1, KLANG_FEHLER = 2, KLANG_WARNUNG = 3, KLANG_PAPIERKORB = 4, KLANG_MENUE = 5 };
int ton_hardware(void);   /* 1 = Tonhardware da */

/* Format einer Quelle: PCM 8/16/24/32 Bit oder Float 32 Bit, 1-8 Kanaele, beliebige Rate. */
typedef struct {
    int flt;            /* 1 = IEEE-Float */
    int bits;           /* Bits je Wert im Speicher (8, 16, 24, 32) */
    int kan, rate, block;
    float wl[8], wr[8]; /* Gewichte je Kanal fuer links/rechts (Abmischung auf Stereo) */
} ton_fmt;
int  ton_fmt_lesen(const WAVEFORMATEX* w, ton_fmt* f);       /* 1 = abspielbar */
void ton_frame(const ton_fmt* f, const BYTE* p, float* l, float* r);
float ton_wert(const ton_fmt* f, const BYTE* p, int k);       /* ein Wert, -1..1 */
void ton_mischformat(WAVEFORMATEXTENSIBLE* x);                /* 48 kHz, Stereo, Float */

/* Mischer: Quellen addieren ihren Anteil (Stereo, 48 kHz, Float) in mix. Laeuft im Ton-Thread mit gehaltener Sperre.
 * Rueckgabe: 0 = weiter, 1 = Quelle ist fertig und wird aus der Liste genommen (die Quelle raeumt selbst auf). */
typedef struct ton_quelle ton_quelle;
struct ton_quelle {
    int (*mische)(ton_quelle* q, float* mix, int frames);
    void (*durchgang)(ton_quelle* q);   /* optional: vor jedem Durchgang (XAudio2: OnVoiceProcessingPassStart) */
    ton_quelle* next;
    int drin;
};
void ton_sperre(void);
void ton_frei(void);
void ton_quelle_dazu(ton_quelle* q);     /* mit gehaltener Sperre */
void ton_quelle_weg(ton_quelle* q);      /* mit gehaltener Sperre */
void ton_thread_starten(void);
int ton_latenz_ms(void);              /* Vorrat im Kernel-Mischer: so viel spaeter ist der Ton zu hoeren */
/* Rueckruf an das Programm: wird nach dem Durchgang ohne Sperre ausgefuehrt (das Programm darf dabei wieder aufrufen) */
typedef void (*ton_rr_fn)(void* a, void* b, void* c, void* d);
void ton_rueckruf(ton_rr_fn fn, void* a, void* b, void* c, void* d);
/* Lautstaerke in Prozent je Durchgang (Systemlautstaerke wirkt im Kernel) */

/* Ton-Thread ruft je Durchgang auch WASAPI (ton.c) und den Mischer. Zusatz-Pumpen (z. B. fuer Wartefunktionen): */
extern volatile LONG ton_durchgaenge;

/* WAV-Datei lesen (PlaySound, sndPlaySound): Formatkopf + Daten im Speicher. 1 = ok */
int ton_wav_lesen(const BYTE* d, DWORD n, WAVEFORMATEX* fmt_aus, const BYTE** daten, DWORD* laenge);

#endif
