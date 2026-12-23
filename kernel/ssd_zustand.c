/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
#include <stdint.h>
#include "ssd_zustand.h"
#include "nvme.h"
#include "treiber.h"
#include "timer.h"
#include "serial.h"
#include "string.h"

/* Siehe ssd_zustand.h. */

static struct nvme_gesundheit g_zustand[NVME_MAX_LAUFWERKE];
static uint8_t g_gemeldet[NVME_MAX_LAUFWERKE];      /* schon angezeigte Warnbits je Laufwerk */
static uint8_t g_abnutzung_gemeldet[NVME_MAX_LAUFWERKE];
static int g_eingetragen = 0;
static uint64_t g_naechster = 0;

static int an(char* b, int p, int max, const char* s) { while (*s && p < max - 1) b[p++] = *s++; b[p] = 0; return p; }
static int zahl(char* b, int p, int max, uint64_t v) {
    char r[24]; int n = 0;
    if (!v) r[n++] = '0';
    while (v && n < 23) { r[n++] = (char)('0' + v % 10); v /= 10; }
    while (n && p < max - 1) b[p++] = r[--n];
    b[p] = 0; return p;
}
static int vzahl(char* b, int p, int max, int v) {
    if (v < 0) { p = an(b, p, max, "-"); v = -v; }
    return zahl(b, p, max, (uint64_t)v);
}

const char* ssd_warnung_text(uint8_t w) {
    if (w & 0x08) return "nur noch lesbar (Schreiben gesperrt)";
    if (w & 0x04) return "Zuverlaessigkeit gesunken (Speicherfehler)";
    if (w & 0x01) return "Reservebereich unter der Schwelle";
    if (w & 0x10) return "Pufferspeicher-Sicherung defekt";
    if (w & 0x20) return "Speicherbereich nur noch lesbar";
    if (w & 0x02) return "Temperatur ausserhalb des Bereichs";
    return "";
}

int ssd_zustand_get(int nr, const struct nvme_gesundheit** g) {
    if (nr < 0 || nr >= NVME_MAX_LAUFWERKE || !nvme_device_present(NVME_DRIVE_BASIS + nr)) return 0;
    if (!g_zustand[nr].gueltig) nvme_gesundheit_lesen(NVME_DRIVE_BASIS + nr, &g_zustand[nr]);
    *g = &g_zustand[nr];
    return g_zustand[nr].gueltig;
}

/* Kurztext fuer den Geraete-Manager (passt in 48 Zeichen). */
static void kurztext(const struct nvme_gesundheit* g, char* b, int max) {
    int p = an(b, 0, max, "NVMe-SSD: ");
    p = an(b, p, max, g->warnung & ~0x02 ? "WARNUNG" : g->warnung & 0x02 ? "zu warm" : "in Ordnung");
    if (g->temperatur_c > -1000) { p = an(b, p, max, ", "); p = vzahl(b, p, max, g->temperatur_c); p = an(b, p, max, " C"); }
    p = an(b, p, max, ", "); p = zahl(b, p, max, g->abnutzung); an(b, p, max, "% abgenutzt");
}

void ssd_zustand_zeilen(int nr, void (*zeile)(const char*)) {
    const struct nvme_gesundheit* g;
    if (!ssd_zustand_get(nr, &g)) return;
    char b[120]; int p;
    p = an(b, 0, sizeof b, "NVMe-SSD "); p = zahl(b, p, sizeof b, (uint64_t)nr + 1); p = an(b, p, sizeof b, ": ");
    an(b, p, sizeof b, nvme_modell(NVME_DRIVE_BASIS + nr)[0] ? nvme_modell(NVME_DRIVE_BASIS + nr) : "(Modell unbekannt)");
    zeile(b);
    p = an(b, 0, sizeof b, "  Zustand: ");
    an(b, p, sizeof b, g->warnung ? ssd_warnung_text(g->warnung) : "keine Warnung gemeldet");
    zeile(b);
    p = an(b, 0, sizeof b, "  Temperatur: ");
    if (g->temperatur_c > -1000) { p = vzahl(b, p, sizeof b, g->temperatur_c); an(b, p, sizeof b, " Grad C"); }
    else an(b, p, sizeof b, "nicht gemeldet");
    zeile(b);
    p = an(b, 0, sizeof b, "  Abnutzung: "); p = zahl(b, p, sizeof b, g->abnutzung);
    p = an(b, p, sizeof b, " % der vom Hersteller angegebenen Lebensdauer");
    zeile(b);
    p = an(b, 0, sizeof b, "  Reservebereich: "); p = zahl(b, p, sizeof b, g->reserve);
    p = an(b, p, sizeof b, " % (Warnschwelle "); p = zahl(b, p, sizeof b, g->reserve_schwelle); an(b, p, sizeof b, " %)");
    zeile(b);
    /* Dateneinheiten zu 512000 Byte -> GB (1e9) */
    p = an(b, 0, sizeof b, "  Geschrieben: "); p = zahl(b, p, sizeof b, g->geschrieben_einheiten * 512ULL / 1000000ULL);
    p = an(b, p, sizeof b, " GB, gelesen: "); p = zahl(b, p, sizeof b, g->gelesen_einheiten * 512ULL / 1000000ULL); an(b, p, sizeof b, " GB");
    zeile(b);
    p = an(b, 0, sizeof b, "  Betriebsstunden: "); p = zahl(b, p, sizeof b, g->betriebsstunden);
    p = an(b, p, sizeof b, ", Einschaltvorgaenge: "); zahl(b, p, sizeof b, g->einschaltvorgaenge);
    zeile(b);
    p = an(b, 0, sizeof b, "  Unsichere Abschaltungen: "); p = zahl(b, p, sizeof b, g->unsicher_aus);
    p = an(b, p, sizeof b, ", Medien-/Datenfehler: "); zahl(b, p, sizeof b, g->medienfehler);
    zeile(b);
}

static void pruefen(void) {
    for (int nr = 0; nr < NVME_MAX_LAUFWERKE; nr++) {
        int drive = NVME_DRIVE_BASIS + nr;
        if (!nvme_device_present(drive)) continue;
        struct nvme_gesundheit* g = &g_zustand[nr];
        if (nvme_gesundheit_lesen(drive, g) != 0) continue;

        if (nr == 0) {
            static char info[48];
            kurztext(g, info, sizeof info);
            if (!g_eingetragen) { treiber_eintragen("nvme-ssd", "1.0", info, TR_LAEUFT, TK_LAUFWERKE); g_eingetragen = 1; }
            else treiber_aktualisieren("nvme-ssd", info, TR_LAEUFT);
        }

        /* Warnung: einmal je neu gesetztem Bit (nicht bei jeder Abfrage erneut). Nur Fakten, keine Ratschlaege. */
        uint8_t neu = (uint8_t)(g->warnung & ~g_gemeldet[nr]);
        int abgenutzt_neu = g->abnutzung >= 100 && !g_abnutzung_gemeldet[nr];
        if (neu || abgenutzt_neu) {
            static char z1[80], z2[64];
            int p = an(z1, 0, sizeof z1, "Die NVMe-SSD ");
            p = an(z1, p, sizeof z1, nvme_modell(drive)[0] ? nvme_modell(drive) : "");
            an(z1, p, sizeof z1, " meldet:");
            if (neu) an(z2, 0, sizeof z2, ssd_warnung_text(neu));
            else an(z2, 0, sizeof z2, "angegebene Lebensdauer erreicht (100 %)");
            const char* z3 = (neu & ~0x02) ? "Solche Meldungen gehen einem Ausfall oft voraus."
                           : (neu & 0x02) ? "Bei Hitze bremst die SSD sich selbst."
                           : "Die SSD arbeitet weiter; Ausfaelle werden wahrscheinlicher.";
            extern void programm_hinweis_open(const char*, const char*, const char*, const char*);
            programm_hinweis_open("SSD-Zustand", z1, z2, z3);
            serial_debug_print("[ssd] Warnung: "); serial_debug_print(z2); serial_debug_print("\n");
            g_gemeldet[nr] |= g->warnung;
            if (abgenutzt_neu) g_abnutzung_gemeldet[nr] = 1;
        }
    }
}

void ssd_zustand_tick(void) {
    uint64_t jetzt = timer_get_ticks();
    if (g_naechster == 0) { if (jetzt < 1500) return; }   /* erste Abfrage ~15 s nach dem Start */
    else if (jetzt < g_naechster) return;
    g_naechster = jetzt + 10ULL * 60ULL * 100ULL;          /* danach alle 10 Minuten */
    pruefen();
}
