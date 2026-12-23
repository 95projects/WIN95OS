/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
#include "helligkeit.h"
#include "aml.h"
#include "aml_exec.h"
#include "string.h"
#include "serial.h"

#define HELLIGKEIT_MAX_STUFEN 32

static int      g_vorhanden = 0;
static char     g_pfad[AML_MAX_PFAD_LAENGE];   /* Geraetepfad, z.B. "\_SB.PCI0.GFX0.LCD0" */
static uint64_t g_stufen[HELLIGKEIT_MAX_STUFEN];
static int      g_stufen_anzahl = 0;

static void pfad_mit_suffix(char* ziel, uint32_t kap, const char* geraet_pfad, const char* suffix) {
    size_t n = strlen(geraet_pfad);
    if (n >= kap) n = kap - 1;
    memcpy(ziel, geraet_pfad, n);
    size_t m = strlen(suffix);
    if (n + m >= kap) m = kap - 1 - n;
    memcpy(ziel + n, suffix, m);
    ziel[n + m] = 0;
}

void helligkeit_init(void) {
    g_vorhanden = 0;
    g_stufen_anzahl = 0;

    int anzahl = aml_geraet_anzahl();
    for (int i = 0; i < anzahl; i++) {
        const struct aml_geraet* g = aml_geraet_get(i);
        if (!g) continue;

        char bcl[AML_MAX_PFAD_LAENGE], bqc[AML_MAX_PFAD_LAENGE], bcm[AML_MAX_PFAD_LAENGE];
        pfad_mit_suffix(bcl, sizeof(bcl), g->pfad, "._BCL");
        pfad_mit_suffix(bqc, sizeof(bqc), g->pfad, "._BQC");
        pfad_mit_suffix(bcm, sizeof(bcm), g->pfad, "._BCM");

        const uint8_t* dummy_aml; uint32_t dummy_start, dummy_laenge; uint8_t dummy_argc;
        if (!aml_methode_suchen(bcl, &dummy_aml, &dummy_start, &dummy_laenge, &dummy_argc)) continue;
        if (!aml_methode_suchen(bqc, &dummy_aml, &dummy_start, &dummy_laenge, &dummy_argc)) continue;
        if (!aml_methode_suchen(bcm, &dummy_aml, &dummy_start, &dummy_laenge, &dummy_argc)) continue;

        uint64_t werte[HELLIGKEIT_MAX_STUFEN];
        int wanzahl;
        if (!aml_methode_aufrufen_mehrfach(bcl, NULL, 0, werte, HELLIGKEIT_MAX_STUFEN, &wanzahl) || wanzahl < 3) {
            continue;   /* _BCL selbst nicht ausfuehrbar/zu kurz -- naechstes Geraet probieren */
        }

        uint64_t aktuell;
        if (!aml_methode_aufrufen(bqc, NULL, 0, &aktuell)) {
            continue;   /* _BQC selbst nicht ausfuehrbar -- naechstes Geraet probieren */
        }

        /* Die ersten beiden _BCL-Elemente sind die empfohlenen Werte
         * fuer Akku-/Netzbetrieb (siehe helligkeit.h) -- der Rest ist
         * die eigentliche Stufenliste. */
        g_stufen_anzahl = wanzahl - 2;
        if (g_stufen_anzahl > HELLIGKEIT_MAX_STUFEN) g_stufen_anzahl = HELLIGKEIT_MAX_STUFEN;
        for (int k = 0; k < g_stufen_anzahl; k++) g_stufen[k] = werte[k + 2];

        size_t n = strlen(g->pfad);
        if (n >= sizeof(g_pfad)) n = sizeof(g_pfad) - 1;
        memcpy(g_pfad, g->pfad, n);
        g_pfad[n] = 0;

        g_vorhanden = 1;
        serial_debug_print("[helligkeit] Display-Geraet mit _BCL/_BCM/_BQC gefunden.\n");
        break;
    }

    if (!g_vorhanden) {
        serial_debug_print("[helligkeit] Kein Geraet mit _BCL/_BCM/_BQC im AML-Katalog gefunden.\n");
    }
}

int helligkeit_vorhanden(void) { return g_vorhanden; }

int helligkeit_prozent(void) {
    if (!g_vorhanden) return -1;
    char bqc[AML_MAX_PFAD_LAENGE];
    pfad_mit_suffix(bqc, sizeof(bqc), g_pfad, "._BQC");
    uint64_t wert;
    if (!aml_methode_aufrufen(bqc, NULL, 0, &wert)) return -1;
    if (wert > 100) wert = 100;
    return (int)wert;
}

int helligkeit_setzen(int prozent) {
    if (!g_vorhanden || g_stufen_anzahl == 0) return 0;
    if (prozent < 0) prozent = 0;
    if (prozent > 100) prozent = 100;

    /* Naechstgelegene tatsaechlich unterstuetzte Stufe suchen (siehe
     * helligkeit.h -- nicht einfach den Rohwert durchreichen). */
    uint64_t beste_stufe = g_stufen[0];
    int beste_differenz = (int)((prozent > (int)g_stufen[0]) ? (prozent - (int)g_stufen[0]) : ((int)g_stufen[0] - prozent));
    for (int i = 1; i < g_stufen_anzahl; i++) {
        int differenz = (prozent > (int)g_stufen[i]) ? (prozent - (int)g_stufen[i]) : ((int)g_stufen[i] - prozent);
        if (differenz < beste_differenz) {
            beste_differenz = differenz;
            beste_stufe = g_stufen[i];
        }
    }

    char bcm[AML_MAX_PFAD_LAENGE];
    pfad_mit_suffix(bcm, sizeof(bcm), g_pfad, "._BCM");
    uint64_t ergebnis;
    uint64_t arg = beste_stufe;
    return aml_methode_aufrufen(bcm, &arg, 1, &ergebnis);
}
