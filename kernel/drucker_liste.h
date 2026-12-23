/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
#ifndef DRUCKER_LISTE_H
#define DRUCKER_LISTE_H
#include <stdint.h>
#include "drucker_ipp.h"

/*
 * Druckerliste, Suche im Netzwerk (mDNS/Bonjour) und Abfragen im Hintergrund (Nov 2026).
 *
 * Die Liste liegt in C:\WIN95OS\DRUCKER.LST (ANZAHL, STANDARD, Pn_NAME/_IP/_PORT/_PFAD/_TLS/_FORMAT/_PIN). Eine alte DRUCKER.DAT
 * (ein Drucker) wird beim ersten Laden uebernommen. Der USB-Drucker steht nicht in der Liste; er ist, wenn angeschlossen, ein
 * eigener Eintrag im Druckdialog (DV_ZIEL_USB).
 */
#define DV_MAX 8
#define DV_ZIEL_STANDARD (-1)
#define DV_ZIEL_USB      (-2)

enum { DV_FORMAT_AUTO = 0, DV_FORMAT_PDF, DV_FORMAT_PWG, DV_FORMAT_URF, DV_FORMAT_JPEG, DV_FORMAT_PCL9100 };

struct dv_drucker {
    char name[40];
    char ip[40];
    uint16_t port;
    char pfad[56];
    int tls;          /* 1 = IPPS */
    int format;       /* DV_FORMAT_* */
    char pin[65];     /* bestaetigter SHA-256-Fingerabdruck des Zertifikats (Hex), leer = keiner */
};

void dv_laden(void);                         /* einmal; weitere Aufrufe tun nichts */
int  dv_anzahl(void);
struct dv_drucker* dv_get(int i);            /* 0 bei ungueltigem Index */
int  dv_standard(void);                      /* Index oder -1 */
int  dv_hinzufuegen(const struct dv_drucker* d);   /* Index; gleicher Eintrag (IP, Port, Pfad, TLS) wird aktualisiert; -1 = voll */
void dv_entfernen(int i);
void dv_standard_setzen(int i);
int  dv_speichern(void);                     /* 0 = ok */
void dv_pin_anwenden(const struct dv_drucker* d);   /* Fingerabdruck fuer TLS-Anfragen bereitstellen (http_pin_setzen) */
int  dv_pin_holen(const char* ip, uint16_t port, uint8_t fp[32], char* fehler, int fehler_max);   /* Zertifikat des Druckers ansehen (blockiert kurz) */
void dv_pin_hex(const uint8_t fp[32], char hex[65]);

/* ─── Suche (mDNS, _ipp._tcp und _ipps._tcp) ─── */
struct dv_fund { char name[48]; char ip[16]; uint16_t port; char pfad[56]; int tls; char modell[48]; char formate[64]; int in_liste; };
void dv_suche_starten(void);                 /* sendet Anfragen; Antworten kommen im Hintergrund */
int  dv_suche_laeuft(void);
int  dv_fund_anzahl(void);
const struct dv_fund* dv_fund(int i);
int  dv_fund_uebernehmen(int i);             /* in die Liste aufnehmen; Index oder -1 */

/* ─── Abfragen im Hintergrund ─── */
enum { DV_AUFG_STATUS = 1, DV_AUFG_JOBS, DV_AUFG_ABBRECHEN };
int  dv_aufgabe(int art, int idx, int job_id);    /* 1 = gestartet, 0 = es laeuft noch etwas */
int  dv_aufgabe_laeuft(void);
const struct ipp_info* dv_info(int* idx);        /* letzte Statusabfrage (ok = 0: keine Antwort) */
const struct ipp_job* dv_jobs(int* n, int* idx); /* letzte Auftragsliste; n = -1: Abfrage fehlgeschlagen */
const char* dv_meldung(void);
/* aus der Hauptschleife: 1, wenn sich etwas geaendert hat (Fenster neu zeichnen) */
int  dv_tick(void);
#endif
