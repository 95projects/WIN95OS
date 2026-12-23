/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
#ifndef SWCACHE_H
#define SWCACHE_H
/*
 * Cache-Speicher der Cache API (window.caches, im Service Worker und in Workern). Lebt im Kernel-Heap, ueberdauert also Seitenwechsel,
 * bis zum Abschalten des Rechners (nicht auf Platte). Je Eintrag: Anfrage (Adresse, Methode, Anfrage-Kopf fuer Vary) und Antwort
 * (Status, Text, Kopf, Koerper). Gesamtgroesse begrenzt (siehe SWC_GESAMT_MAX).
 */
#include <stdint.h>
#include <stddef.h>
#define SWC_MAX_CACHES 24
#define SWC_GESAMT_MAX (64u * 1024u * 1024u)
#define SWC_EINTRAG_MAX (16u * 1024u * 1024u)

struct swc_eintrag {
    struct swc_eintrag* next;
    char* url; char* methode; char* anfragekopf;
    int status; char* statustext; char* kopf; char* typ; char* antwort_url;
    uint8_t* koerper; uint32_t laenge;
};
int  swc_oeffnen(const char* name);                 /* legt an, falls noetig; Rueckgabe: Kennung (> 0) oder 0 */
int  swc_kennung(const char* name);                 /* 0 = gibt es nicht */
int  swc_loeschen(const char* name);                /* 1 = gab es */
int  swc_name(int index, char* out, int max);       /* Namen in Anlegereihenfolge; 0 = Ende */
int  swc_ablegen(int kennung, const char* url, const char* methode, const char* anfragekopf, int status, const char* statustext, const char* kopf,
                 const void* koerper, uint32_t laenge, const char* typ, const char* antwort_url);   /* 1 = ok, 0 = zu gross/kein Platz/unbekannt */
struct swc_eintrag* swc_suchen(int kennung, const char* url, const char* methode, const char* anfragekopf, int ohne_query, int ohne_methode, int ohne_vary);   /* kennung 0 = alle Caches der Reihe nach */
int  swc_eintrag_loeschen(int kennung, const char* url, const char* methode, int ohne_query, int ohne_methode);   /* Anzahl entfernter Eintraege */
struct swc_eintrag* swc_erster(int kennung);        /* fuer keys()/matchAll() */
int  swc_kennung_nach(int letzte);                  /* naechste Kennung (aufsteigend) oder 0 */
int  swc_trifft(const struct swc_eintrag* e, const char* url, const char* methode, const char* anfragekopf, int ohne_query, int ohne_methode, int ohne_vary);
uint32_t swc_gesamt(void);
#endif
