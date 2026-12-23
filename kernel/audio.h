/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
#ifndef AUDIO_H
#define AUDIO_H

#include <stdint.h>

/*
 * Win95OS — Audio-Zwischenschicht (Phase 10a, siehe PHASE10_PLAN.md
 * Abschnitt 3)
 *
 * Programme (Systemklaenge, Medienwiedergabe, spaeter Sound Recorder)
 * reden NIE direkt mit ac97.c/hda.c — nur mit dieser Schicht hier. Der
 * Grund ist derselbe wie bei blockdev.c fuer Laufwerke: das aufrufende
 * Programm soll nicht wissen muessen, ob am Ende ein AC'97- oder ein
 * HDA-Controller haengt (oder gar keiner).
 *
 * Rueckwaertskompatibel zum Plan: der Plan sah NUR HDA vor
 * ("Entscheidung: direkt Intel HDA"). Auf Nutzerwunsch wurde
 * zusaetzlich AC'97 gebaut (in QEMU deutlich einfacher testbar als
 * HDA, siehe ac97.c) — beide registrieren sich hier ueber dieselbe
 * audio_backend_registrieren()-Schnittstelle. Ist BEIDE Hardware
 * vorhanden (in der Praxis nur in QEMU denkbar, ein echtes Board hat
 * nie beides), gewinnt HDA — das ist der Pfad fuers echte Board, siehe
 * audio_backend_registrieren() in audio.c fuer die Prioritaetsregel.
 *
 * Mischen: urspruenglich gab es genau einen Stream. Heute mischt audio.c
 * bis zu 16 Stroeme (eigene Rate je Strom, siehe KLAENGE_STATUS.md);
 * audio_open() scheitert mit -2 erst, wenn alle Plaetze belegt sind.
 * Programme bekommen ihre Stroeme ueber tonkanal.c (je Programm eigene
 * Kanaele, Freigabe beim Programmende).
 */

struct audio_stream {
    uint32_t sample_rate;   /* z.B. 44100, 48000 */
    uint8_t  channels;      /* 1 = Mono, 2 = Stereo */
    uint8_t  bits;          /* nur 16 unterstuetzt (siehe audio.c) */
    /* Rest ist Zustand der Zwischenschicht, siehe audio.c — Aufrufer
     * fasst hier nichts direkt an. */
    uint8_t  _offen;
    uint8_t  _id;           /* Platz in der Stream-Tabelle (audio.c) */
    uint16_t _gen;          /* Erkennung wiederverwendeter Plaetze */
};

/* Von ac97.c/hda.c beim Erkennen ihrer Hardware aufgerufen. prioritaet
 * ist hoeher = wird bevorzugt, wenn schon ein anderer Backend aktiv
 * ist (siehe audio.c: HDA registriert sich mit hoeherer Prioritaet als
 * AC'97). Gibt 0 zurueck, wenn dieses Backend jetzt aktiv ist
 * (entweder weil es das erste ist, oder weil es das bisherige mit
 * hoeherer Prioritaet ersetzt hat), -1 wenn ein bereits aktives
 * Backend mit gleicher oder hoeherer Prioritaet vorhanden ist (dann
 * bleibt das alte Backend aktiv — kein Fehler, nur "wird nicht
 * benutzt"). */
struct audio_backend {
    const char* name;   /* fuer Geraete-Manager/Fehlermeldungen, z.B. "AC'97" */
    int  (*stream_konfigurieren)(uint32_t sample_rate, uint8_t channels, uint8_t bits);
    /* Blockierend genug: kehrt zurueck, sobald `data` vollstaendig in
     * die Hardware-Ringpuffer uebernommen wurde (intern per
     * task_yield()-Warteschleife auf freie Puffer, siehe ac97.c/hda.c) —
     * der Aufrufer braucht sich um Pufferfuellstand nicht zu kuemmern. */
    int  (*schreiben)(const void* data, uint32_t laenge);
    void (*lautstaerke_setzen)(uint8_t prozent);   /* 0-100 */
    void (*stille)(void);   /* Stream anhalten (fuer audio_close()) */
    /* Aufnahme (optional, NULL = dieses Backend kann nicht aufnehmen). lesen() blockiert nie. */
    int  (*aufnahme_verfuegbar)(void);
    int  (*aufnahme_oeffnen)(uint32_t sample_rate, uint8_t channels);   /* 16 Bit */
    int  (*aufnahme_lesen)(void* ziel, uint32_t max);                   /* Bytes, 0 = noch nichts, <0 Fehler */
    void (*aufnahme_schliessen)(void);
    const char* (*aufnahme_quelle)(void);                               /* "Mikrofon" / "Line-In" */
};

int  audio_backend_registrieren(int prioritaet, const struct audio_backend* backend);
/* Ein Backend verschwindet (USB-Audio abgezogen): der beste verbliebene wird aktiv. */
void audio_backend_entfernen(const struct audio_backend* backend);

/* 1 = irgendein Backend (AC'97 oder HDA) wurde erkannt, 0 = keine
 * Audio-Hardware gefunden — Aufrufer (Systemklaenge, Medienwiedergabe)
 * MUESSEN das pruefen und es dem Nutzer sagen, statt stumm nichts zu
 * tun (Design-Regel 5). */
int  audio_verfuegbar(void);
const char* audio_backend_name(void);   /* "" wenn audio_verfuegbar()==0 */

/* 0 bei Erfolg, -1 wenn keine Hardware da ist, -2 wenn bereits ein
 * anderer Stream offen ist (siehe Vereinfachung oben). */
int  audio_open(struct audio_stream* s, uint32_t sample_rate, uint8_t channels, uint8_t bits);
/* 0 bei Erfolg, -1 bei ungueltigem/nicht offenem Stream. */
int  audio_write(struct audio_stream* s, const void* data, uint32_t laenge);
void audio_close(struct audio_stream* s);

/* Fuer Tonkanaele der Programme (tonkanal.c):
 *  audio_frei_frames      - so viele Frames passen ohne Warten in den Ring (-1 = Strom nicht offen)
 *  audio_aktiv            - 1 = Strom spielt noch (auch nach audio_schliessen_ohne_warten, bis der Rest gespielt ist)
 *  audio_stream_lautstaerke - Lautstaerke nur dieses Stroms (0-100), wirkt auf alles danach Geschriebene
 *  audio_schliessen_ohne_warten - wie audio_close, aber ohne auf das Ausklingen zu warten
 *  audio_abbrechen        - sofort still, ohne Rest; darf nicht blockieren (Aufraeumen beim Programmende) */
int  audio_frei_frames(const struct audio_stream* s);
int  audio_aktiv(const struct audio_stream* s);
void audio_stream_lautstaerke(struct audio_stream* s, uint8_t prozent);
void audio_schliessen_ohne_warten(struct audio_stream* s);
void audio_abbrechen(struct audio_stream* s);

/* Systemweite Lautstaerke (0-100), unabhaengig von einem offenen
 * Stream — wirkt auch auf noch kommende Streams. Keine Wirkung ohne
 * Hardware (audio_verfuegbar()==0). */
void audio_set_volume(uint8_t prozent);
uint8_t audio_get_volume(void);

/* Zusaetzliche reine Aufnahmequelle (USB-Kamera-Mikrofon): wird nur benutzt, wenn der aktive Backend keinen Eingang hat. 0 = entfernen. */
void audio_aufnahme_zusatz_setzen(const struct audio_backend* b);

/* Aufnahme: 16 Bit, Mono oder Stereo. Nie blockierend (audio_record_read liefert 0, wenn noch nichts da ist). */
int  audio_record_verfuegbar(void);                 /* 1 = ein Eingang (Mikrofon/Line-In) ist nutzbar */
const char* audio_record_quelle(void);              /* "" wenn keiner */
int  audio_record_open(uint32_t sample_rate, uint8_t channels);   /* 0 ok, -1 nicht moeglich, -2 schon offen */
int  audio_record_read(void* ziel, uint32_t max);
void audio_record_close(void);

#endif /* AUDIO_H */
