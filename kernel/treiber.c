/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
#include "treiber.h"
#include "string.h"

/*
 * Geräteverzeichnis. Siehe treiber.h für die Begründung.
 *
 * Die Texte werden kopiert, nicht nur der Zeiger gemerkt: Manche
 * Treiber setzen ihre Angaben aus lokalen Puffern zusammen, und
 * die sind nach der Rückkehr weg.
 */

struct eintrag {
    char name[16];
    char version[8];
    char info[48];
    enum treiber_status status;
    enum treiber_kategorie kategorie;
    int  belegt;
};

static struct eintrag liste[TREIBER_MAX];
static int anzahl = 0;

static void kopiere(char* ziel, const char* quelle, int max) {
    int i = 0;
    if (quelle) {
        while (quelle[i] && i < max - 1) {
            ziel[i] = quelle[i];
            i++;
        }
    }
    ziel[i] = 0;
}

static int suche(const char* name) {
    for (int i = 0; i < anzahl; i++) {
        if (!liste[i].belegt) continue;

        int gleich = 1;
        for (int k = 0; k < 16; k++) {
            if (liste[i].name[k] != name[k]) { gleich = 0; break; }
            if (name[k] == 0) break;
        }
        if (gleich) return i;
    }
    return -1;
}

void treiber_eintragen(const char* name, const char* version,
                       const char* info, enum treiber_status status,
                       enum treiber_kategorie kategorie) {
    if (!name) return;

    /* Schon vorhanden? Dann nur auffrischen (Kategorie bleibt vom
     * ersten Eintragen erhalten, siehe treiber_aktualisieren()). */
    int i = suche(name);
    if (i < 0) {
        if (anzahl >= TREIBER_MAX) return;
        i = anzahl++;
        liste[i].kategorie = kategorie;
    }

    kopiere(liste[i].name,    name,    sizeof(liste[i].name));
    kopiere(liste[i].version, version, sizeof(liste[i].version));
    kopiere(liste[i].info,    info,    sizeof(liste[i].info));
    liste[i].status = status;
    liste[i].belegt = 1;
}

void treiber_aktualisieren(const char* name, const char* info,
                           enum treiber_status status) {
    int i = suche(name);
    if (i < 0) return;

    if (info) kopiere(liste[i].info, info, sizeof(liste[i].info));
    liste[i].status = status;
}

int treiber_anzahl(void) { return anzahl; }

const char* treiber_name(int index) {
    if (index < 0 || index >= anzahl) return "";
    return liste[index].name;
}

const char* treiber_version(int index) {
    if (index < 0 || index >= anzahl) return "";
    return liste[index].version;
}

const char* treiber_info(int index) {
    if (index < 0 || index >= anzahl) return "";
    return liste[index].info;
}

enum treiber_status treiber_status_von(int index) {
    if (index < 0 || index >= anzahl) return TR_FEHLER;
    return liste[index].status;
}

enum treiber_kategorie treiber_kategorie_von(int index) {
    if (index < 0 || index >= anzahl) return TK_SYSTEMGERAETE;
    return liste[index].kategorie;
}

const char* treiber_status_text(enum treiber_status s) {
    switch (s) {
        case TR_LAEUFT:      return "OK";
        case TR_KEIN_GERAET: return "kein Geraet";
        case TR_FEHLER:      return "Fehler";
        case TR_AUS:         return "aus";
        case TR_KEIN_TREIBER: return "kein Treiber";
        default:             return "?";
    }
}

const char* treiber_kategorie_text(enum treiber_kategorie k) {
    switch (k) {
        case TK_SYSTEMGERAETE:     return "Systemgeraete";
        case TK_ANSCHLUESSE:       return "Anschluesse";
        case TK_TASTATUREN:        return "Tastaturen";
        case TK_MAEUSE:            return "Maeuse";
        case TK_GRAFIK:            return "Grafikkarten";
        case TK_NETZWERKADAPTER:   return "Netzwerkadapter";
        case TK_USB_CONTROLLER:    return "USB-Controller";
        case TK_LAUFWERKCONTROLLER: return "Laufwerkcontroller";
        case TK_LAUFWERKE:         return "Laufwerke";
        case TK_AUDIO:             return "Audiogeraete";
        case TK_EIGENE_TREIBER:    return "Eigene Treiber";
        case TK_UNBEKANNT:         return "Unbekannt";
        default:                   return "Sonstige Geraete";
    }
}

int treiber_anzahl_laufend(void) {
    int n = 0;
    for (int i = 0; i < anzahl; i++) {
        if (liste[i].belegt && liste[i].status == TR_LAEUFT) n++;
    }
    return n;
}

int treiber_anzahl_fehler(void) {
    int n = 0;
    for (int i = 0; i < anzahl; i++) {
        if (liste[i].belegt && liste[i].status == TR_FEHLER) n++;
    }
    return n;
}
