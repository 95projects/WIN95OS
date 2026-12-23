/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
#include "config.h"
#include "vfs.h"
#include "string.h"

/* Kopiert src nach dest, hoechstens max-1 Zeichen plus Nullterminierung.
 * strcpy() aus string.h prueft keine Grenzen — hier brauchen wir das,
 * weil Schluessel/Wert aus einer Datei kommen koennen, die von Hand
 * bearbeitet wurde (Notepad-reparierbar heisst auch: jemand kann
 * Unsinn reinschreiben). Eine zu lange Zeile soll abgeschnitten
 * werden, nicht den Puffer daneben ueberschreiben. */
static void config_kopiere_begrenzt(char* dest, const char* src, int max) {
    int i = 0;
    while (src[i] && i < max - 1) {
        dest[i] = src[i];
        i++;
    }
    dest[i] = 0;
}

/* Manuelles Parsen einer vorzeichenbehafteten Ganzzahl — string.h
 * hat kein atoll(). Bricht bei erstem Nicht-Ziffern-Zeichen ab. */
static int64_t config_parse_zahl(const char* s) {
    int64_t wert = 0;
    int negativ = 0;
    int i = 0;

    if (s[0] == '-') { negativ = 1; i = 1; }

    for (; s[i] >= '0' && s[i] <= '9'; i++) {
        wert = wert * 10 + (s[i] - '0');
    }

    return negativ ? -wert : wert;
}

/* Manuelles Formatieren einer Ganzzahl in einen Puffer.
 * Gibt die Anzahl geschriebener Zeichen zurueck (ohne Nullbyte). */
static int config_format_zahl(char* buf, int64_t wert) {
    if (wert == 0) { buf[0] = '0'; buf[1] = 0; return 1; }

    int negativ = 0;
    uint64_t uwert;
    if (wert < 0) { negativ = 1; uwert = (uint64_t)(-wert); }
    else          { uwert = (uint64_t)wert; }

    char tmp[24];
    int n = 0;
    while (uwert > 0) {
        tmp[n++] = '0' + (uwert % 10);
        uwert /= 10;
    }

    int pos = 0;
    if (negativ) buf[pos++] = '-';
    while (n > 0) buf[pos++] = tmp[--n];
    buf[pos] = 0;
    return pos;
}

int config_laden(const char* pfad, struct config_datei* cfg) {
    cfg->anzahl = 0;

    int fd = vfs_open(pfad);
    if (fd < 0) return -1;

    /* Ganze Datei in einen Puffer lesen. 4 KB reichen fuer die
     * Groessenordnung, um die es hier geht (SYSTEM.DAT, WARNUNG.DAT
     * usw. — ein paar Dutzend kurze Zeilen). */
    static char puffer[4096];
    int gesamt = 0;
    int bytes;
    while (gesamt < (int)sizeof(puffer) - 1 &&
           (bytes = vfs_read(fd, puffer + gesamt,
                             sizeof(puffer) - 1 - gesamt)) > 0) {
        gesamt += bytes;
    }
    puffer[gesamt] = 0;
    vfs_close(fd);

    /* Zeilenweise parsen */
    int i = 0;
    while (i < gesamt && cfg->anzahl < CONFIG_MAX_ZEILEN) {
        int zeilen_start = i;
        while (i < gesamt && puffer[i] != '\n') i++;
        int zeilen_ende = i;   /* exklusiv */
        if (i < gesamt) i++;   /* '\n' ueberspringen fuer naechste Runde */

        /* Gleichheitszeichen in der Zeile suchen */
        int gleich = -1;
        for (int j = zeilen_start; j < zeilen_ende; j++) {
            if (puffer[j] == '=') { gleich = j; break; }
        }
        /* Keine Gleichheitszeichen, oder leere Zeile: ueberspringen.
         * Eine kaputte Zeile darf das Laden nicht zum Absturz
         * bringen — genau der Grund, warum die Datei ueberhaupt als
         * Klartext statt Binaerformat existiert. */
        if (gleich < 0 || gleich == zeilen_start) continue;

        struct config_eintrag* e = &cfg->eintraege[cfg->anzahl];

        int slen = gleich - zeilen_start;
        if (slen >= CONFIG_MAX_SCHLUESSEL) slen = CONFIG_MAX_SCHLUESSEL - 1;
        memcpy(e->schluessel, puffer + zeilen_start, slen);
        e->schluessel[slen] = 0;

        int wlen = zeilen_ende - (gleich + 1);
        if (wlen < 0) wlen = 0;
        if (wlen >= CONFIG_MAX_WERT) wlen = CONFIG_MAX_WERT - 1;
        memcpy(e->wert, puffer + gleich + 1, wlen);
        e->wert[wlen] = 0;

        cfg->anzahl++;
    }

    return 0;
}

int config_speichern(const char* pfad, const struct config_datei* cfg) {
    /* Bestehende Datei komplett ersetzen statt zu ueberschreiben —
     * vfs_write() kuerzt eine laengere alte Datei nicht automatisch
     * auf die neue, evtl. kuerzere Laenge. Neu anlegen vermeidet
     * genau den stillen "Rest der alten Datei bleibt haengen"-Bug. */
    if (vfs_exists(pfad)) {
        vfs_delete(pfad);
    }
    if (vfs_create(pfad) != 0) return -1;

    int fd = vfs_open(pfad);
    if (fd < 0) return -1;

    char zeile[256];
    for (int i = 0; i < cfg->anzahl; i++) {
        int pos = 0;
        const char* s = cfg->eintraege[i].schluessel;
        while (*s && pos < (int)sizeof(zeile) - 1) zeile[pos++] = *s++;
        if (pos < (int)sizeof(zeile) - 1) zeile[pos++] = '=';
        const char* w = cfg->eintraege[i].wert;
        while (*w && pos < (int)sizeof(zeile) - 1) zeile[pos++] = *w++;
        if (pos < (int)sizeof(zeile) - 1) zeile[pos++] = '\n';

        vfs_write(fd, zeile, pos);
    }

    vfs_close(fd);
    return 0;
}

const char* config_wert(const struct config_datei* cfg, const char* schluessel) {
    for (int i = 0; i < cfg->anzahl; i++) {
        if (strcmp(cfg->eintraege[i].schluessel, schluessel) == 0) {
            return cfg->eintraege[i].wert;
        }
    }
    return 0;
}

void config_setzen(struct config_datei* cfg, const char* schluessel,
                   const char* wert) {
    for (int i = 0; i < cfg->anzahl; i++) {
        if (strcmp(cfg->eintraege[i].schluessel, schluessel) == 0) {
            config_kopiere_begrenzt(cfg->eintraege[i].wert, wert,
                                    CONFIG_MAX_WERT);
            return;
        }
    }

    if (cfg->anzahl >= CONFIG_MAX_ZEILEN) return;  /* voll — stillschweigend verworfen */

    struct config_eintrag* e = &cfg->eintraege[cfg->anzahl];
    config_kopiere_begrenzt(e->schluessel, schluessel, CONFIG_MAX_SCHLUESSEL);
    config_kopiere_begrenzt(e->wert, wert, CONFIG_MAX_WERT);
    cfg->anzahl++;
}

int64_t config_wert_zahl(const struct config_datei* cfg,
                         const char* schluessel, int64_t standard) {
    const char* w = config_wert(cfg, schluessel);
    if (!w) return standard;
    return config_parse_zahl(w);
}

void config_setzen_zahl(struct config_datei* cfg, const char* schluessel,
                        int64_t wert) {
    char buf[24];
    config_format_zahl(buf, wert);
    config_setzen(cfg, schluessel, buf);
}

int config_laden_verlegt(const char* neu, const char* alt, struct config_datei* cfg) {
    if (config_laden(neu, cfg) == 0) return 0;
    return config_laden(alt, cfg);
}

int config_speichern_verlegt(const char* neu, const char* alt, const struct config_datei* cfg) {
    vfs_mkdir("C:\\WIN95OS");
    int r = config_speichern(neu, cfg);
    if (r == 0 && alt && alt[0]) {
        struct vfs_dirent info;
        if (vfs_stat(alt, &info) == 0) vfs_delete(alt);
    }
    return r;
}

/* Verlegt eine Einstellungsdatei von ihrem alten Ort an den neuen (Inhalt byteweise, danach wird die alte geloescht).
 * Tut nichts, wenn es die alte Datei nicht gibt oder die neue schon da ist. Wird vor jedem Zugriff aufgerufen. */
void config_datei_verlegen(const char* neu, const char* alt) {
    struct vfs_dirent info;
    if (vfs_stat(alt, &info) != 0) return;
    if (vfs_stat(neu, &info) == 0) { vfs_delete(alt); return; }   /* neue Datei gilt; die alte ist ueberholt */
    int in = vfs_open(alt);
    if (in < 0) return;
    vfs_mkdir("C:\\WIN95OS");
    if (vfs_create(neu) != 0) { vfs_close(in); return; }
    int out = vfs_open(neu);
    if (out < 0) { vfs_close(in); return; }
    uint8_t puf[512]; int ok = 1;
    for (;;) {
        int n = vfs_read(in, puf, sizeof puf);
        if (n < 0) { ok = 0; break; }
        if (n == 0) break;
        if (vfs_write(out, puf, n) != n) { ok = 0; break; }
    }
    vfs_close(in); vfs_close(out);
    if (ok) vfs_delete(alt); else vfs_delete(neu);
}
