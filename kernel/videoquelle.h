/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
#ifndef VIDEOQUELLE_H
#define VIDEOQUELLE_H

#include <stdint.h>

/*
 * Win95OS - Videoquelle: aus der Adresse einer Videoseite die direkte Adresse einer abspielbaren Datei holen
 * ("werbefreier Player", Ansicht -> Video werbefrei oeffnen). Die Seite des Anbieters mit ihrem Player und ihrer Werbung wird dabei
 * nicht geladen; der vorhandene Videoplayer des Browsers (H.264/VP9/AV1, AAC/Opus, HTTP-Range) spielt die Datei.
 *
 *  - YouTube (youtube.com/watch, /shorts, /embed, /live, youtu.be): Abfrage der Player-Schnittstelle (youtubei/v1/player) mit der
 *    Kennung eines App-Clients. Genommen wird die beste Datei mit Bild UND Ton in einer Datei (progressives MP4/WebM, meist 360p).
 *    Getrennte Video-/Tonspuren (DASH) und HLS kann der Player nicht. Verschluesselte Adressen (signatureCipher) werden nicht entschluesselt.
 *    Die Schnittstelle gehoert YouTube und aendert sich; deshalb stehen Client-Kennung und -Version in C:\WIN95OS\VIDEOQUELLE.CFG
 *    (Zeilen "name=wert": client_name, client_version, client_id, user_agent, client_extra) und lassen sich ohne neues System aendern.
 *  - Jede andere Seite: es wird nach og:video, <video src>, <source src> und JSON-LD contentUrl gesucht (mp4/webm/m4v/mov).
 *  - Eine Adresse, die selbst auf eine Videodatei zeigt, wird unveraendert genommen.
 */

struct vq_ergebnis {
    char url[3072];        /* direkte Adresse der Datei */
    char titel[200];       /* UTF-8, kann leer sein */
    char kanal[100];
    char quelle[40];       /* "YouTube", Host oder "Direkt" */
    char format[48];       /* z.B. "MP4 (H.264/AAC)" */
    int  hoehe;            /* 0 = unbekannt */
    int  dauer_s;          /* 0 = unbekannt */
};

/* Reine Funktionen (am Rechner testbar) */
int vq_youtube_id(const char* url, char* id, int max);                                   /* 1 = ID gefunden (11 Zeichen) */
int vq_json_streams(const char* json, unsigned n, struct vq_ergebnis* e, char* fehler, int fmax);   /* 0 = ok, sonst Grund in fehler */
int vq_html_video(const char* html, unsigned n, const char* basis, struct vq_ergebnis* e);   /* 1 = gefunden */
int vq_ist_mediendatei(const char* url);                                                  /* Endung .mp4 .webm .m4v .mov .mkv vor ? oder # */
void vq_url_aufloesen(const char* basis, const char* ref, char* out, int max);

#ifndef VQ_HOST_TEST
struct netdev;
/* Mit Netz: 0 = ok, sonst Grund in fehler. arbeit/cap: Arbeitspuffer fuer Antworten (mind. 256 KB). */
int vq_aufloesen(struct netdev* dev, const char* seiten_url, struct vq_ergebnis* e, char* fehler, int fmax, char* arbeit, uint32_t cap);
#endif

/* Die zuletzt fuer den Browser aufgeloeste Datei (die Seite zeigt sie als <video src="player:strom">). */
const char* vq_strom_url(void);
void vq_strom_setzen(const char* url);
/* Kennung, mit der die Datei abgerufen werden soll (App-Clients von YouTube verlangen ihre eigene); "" = Standard */
const char* vq_strom_ua(const char* url);

/* Seite fuer "player:<adresse>" erzeugen (UTF-8-HTML nach out). Rueckgabe: Laenge. Bei Fehlern steht der Grund auf der Seite. */
#ifndef VQ_HOST_TEST
unsigned vq_seite_erzeugen(struct netdev* dev, const char* ziel, char* out, uint32_t cap);
#endif
unsigned vq_seite_html(const struct vq_ergebnis* e, const char* original, const char* fehler, char* out, uint32_t cap);

#endif
