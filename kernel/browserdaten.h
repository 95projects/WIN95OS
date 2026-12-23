/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
#ifndef BROWSERDATEN_H
#define BROWSERDATEN_H

#include <stdint.h>

/*
 * Dauerhafte Browserdaten fuer die internen Seiten (about:verlauf, about:downloads, about:favoriten, about:speicher ...) und Operationen >= 100 von
 * D.geraet (webgeraete.c leitet sie hierher). Verlauf: C:\WIN95OS\VERLAUF.DAT (hoechstens 300 Eintraege, neueste zuletzt), Download-Protokoll:
 * C:\WIN95OS\DOWNLOADS.DAT (hoechstens 100). Beide Dateien sind Text, eine Zeile je Eintrag, Felder durch '|'.
 */
enum {
    BD_VERL_LISTE = 100,      /* out = Zeilen "idx|zeit|titel|url", neueste zuerst */
    BD_VERL_LOESCHEN = 101,   /* a = idx, -1 = alles */
    BD_DL_LISTE = 110,        /* out = Zeilen "idx|ok|bytes|name|pfad|url|zeit", neueste zuerst */
    BD_DL_LOESCHEN = 111,     /* a = idx, -1 = alles */
    BD_DL_OEFFNEN = 112,      /* a = idx: im zugeordneten Programm oeffnen ; Rueckgabe 1 = gestartet */
    BD_FAV_LISTE = 120,       /* out = Zeilen "idx|adresse" */
    BD_FAV_LOESCHEN = 121,    /* a = idx */
    BD_FAV_BEWEGEN = 122,     /* a = idx, b = -1 nach oben / 1 nach unten */
    BD_SP_LISTE = 130,        /* out = Zeilen "dauerhaft|herkunft|bytes" (localStorage/sessionStorage) */
    BD_SP_LOESCHEN = 131,     /* a = dauerhaft (0/1) ; in = Herkunft */
    BD_WD_LESEN = 150,        /* in = Art ('i' IndexedDB, 'o' OPFS) + Herkunft ; out = Dateiinhalt (bis 32 MB) ; Rueckgabe Laenge, -1 = keiner */
    BD_WD_SCHREIBEN = 151,    /* in = Art + Herkunft + '\n' + Daten ; Rueckgabe 1 = ok */
    BD_WD_LISTE = 152,        /* out = Zeilen "art|herkunft|bytes" */
    BD_WD_LOESCHEN = 153,     /* a = 1: nur Art in[0] dieser Herkunft (in = Art + Herkunft), a = 2: alles dieser Herkunft (in = Herkunft), a = 3: alle Dateien */
    BD_SEITE_TITEL = 140      /* in = Titel der aktuellen Seite (vom Browser gesetzt, nur Zwischenspeicher) */
};

int  bd_aufruf(int op, int a, int b, const uint8_t* in, uint32_t in_len, uint8_t* out, uint32_t out_max);
void bd_verlauf_eintragen(const char* url, const char* titel);                 /* aufgerufen, wenn eine Seite fertig geladen ist */
void bd_download_eintragen(int ok, uint64_t bytes, const char* name, const char* pfad, const char* url);
/* Interne Seiten: "about:<name>" -> HTML. Rueckgabe Laenge, 0 = unbekannte Seite */
unsigned bd_seite_erzeugen(const char* name, char* out, unsigned max);

#endif
