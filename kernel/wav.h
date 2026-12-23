/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
#ifndef WAV_H
#define WAV_H

#include <stdint.h>
#include "audio.h"

/*
 * Win95OS — WAV-Wiedergabe (Phase 10a, PHASE10_PLAN.md Abschnitt 4)
 *
 * WAV ist unkomprimiertes PCM in einem simplen RIFF-Container — Kopf
 * lesen, Daten unveraendert an audio.c durchreichen, kein Decoder
 * noetig. Bewusst NUR PCM (fmt-Tag 1) und 16-Bit — andere Formate
 * (MP3, ADPCM, Float-PCM) werden ehrlich abgelehnt statt als
 * Rauschen abgespielt (Design-Regel 5).
 */

enum wav_fehler {
    WAV_OK = 0,
    WAV_FEHLER_DATEI,          /* Datei nicht gefunden/nicht lesbar */
    WAV_FEHLER_FORMAT,         /* kein gueltiger RIFF/WAVE-Header */
    WAV_FEHLER_NICHT_PCM,      /* fmt-Tag != 1 (z.B. komprimiert) */
    WAV_FEHLER_BITTIEFE,       /* nicht 16 Bit */
    WAV_FEHLER_HARDWARE,       /* keine Audio-Hardware / audio_open() fehlgeschlagen */
};

/* Spielt die WAV-Datei unter `pfad` vollstaendig ab (blockierend, per
 * task_yield() kooperativ). Gibt WAV_OK bei Erfolg zurueck, sonst
 * einen der Fehlercodes oben — der Aufrufer MUSS das auswerten und
 * dem Nutzer sagen, welcher Fall vorlag (Design-Regel 5: nicht nur
 * "ging nicht"). */
enum wav_fehler wav_abspielen(const char* pfad);

/* Wie wav_abspielen(), liefert zusaetzlich die Gesamtdauer in
 * Millisekunden zurueck (fuer die Fortschrittsanzeige der
 * Medienwiedergabe) — 0 bei einem Fehler. */
enum wav_fehler wav_info(const char* pfad, uint32_t* dauer_ms_out);

/*
 * Steuerbare Wiedergabe in kleinen Schritten (fuer die Medienwiedergabe,
 * Schritt 8) — wav_abspielen() oben ist absichtlich EIN blockierender
 * Aufruf ohne Pause/Stopp/Fortschritt, passend fuer kurze Systemklaenge.
 * Ein echtes Abspielprogramm braucht dagegen Pause/Stopp waehrend des
 * Abspielens UND darf dabei nicht die ganze Oberflaeche einfrieren —
 * deshalb hier ein Zustand, den ein Aufrufer (typischerweise eine
 * eigene Hintergrund-Task, siehe medienwiedergabe.c) in kleinen
 * Haeppchen selbst weiterdreht, statt dass wav.c selbst eine
 * Endlosschleife mit task_yield() faehrt. */
struct wav_wiedergabe {
    int      fd;
    struct audio_stream stream;
    uint32_t bytes_pro_sekunde;
    uint32_t rest_bytes;
    uint32_t gesamt_bytes;
    uint8_t* lesepuffer;   /* von wav_wiedergabe_oeffnen() angelegt, WAV_LESE_PUFFER Byte gross */
    int      offen;        /* Datei+Stream erfolgreich geoeffnet? */
};

/* Oeffnet Datei und Audio-Stream, spielt aber noch NICHTS ab — der
 * Aufrufer ruft danach wiederholt wav_wiedergabe_schritt() auf (z.B.
 * einmal pro Hintergrund-Task-Durchlauf). */
enum wav_fehler wav_wiedergabe_oeffnen(struct wav_wiedergabe* wg, const char* pfad);

/* Spielt ein Stueck (WAV_LESE_PUFFER Bytes, siehe wav.c) ab und kehrt
 * zurueck — blockiert dabei hoechstens so lange, wie audio_write()
 * braucht, um dieses eine Stueck im Ringpuffer unterzubringen (siehe
 * ac97.c/hda.c: das ist per Konstruktion kurz, kein ganzer Song).
 * Rueckgabe: 1 = weiter Daten uebrig, 0 = Ende der Datei erreicht
 * (Aufrufer soll dann wav_wiedergabe_schliessen() rufen), -1 = Fehler
 * beim Lesen. Macht NICHTS, wenn wg nicht offen ist (0 zurueck). */
int wav_wiedergabe_schritt(struct wav_wiedergabe* wg);

/* Schliesst Datei und Audio-Stream. Gefahrlos mehrfach aufrufbar. */
void wav_wiedergabe_schliessen(struct wav_wiedergabe* wg);

/* Bereits abgespielte Zeit in Millisekunden, aus gesamt_bytes-rest_bytes
 * berechnet (kein separater Zaehler noetig). 0 wenn nicht offen. */
uint32_t wav_wiedergabe_position_ms(const struct wav_wiedergabe* wg);

/* Gesamtdauer in Millisekunden. 0 wenn nicht offen. */
uint32_t wav_wiedergabe_dauer_ms(const struct wav_wiedergabe* wg);

#endif /* WAV_H */
