/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
#include "acpi_power.h"
#include "aml.h"
#include "aml_exec.h"
#include "string.h"
#include "serial.h"
#include "timer.h"

#define PFAD_MAX AML_MAX_PFAD_LAENGE

static void cat(char* d, const char* s) { strcpy(d + strlen(d), s); }

static const struct aml_geraet* geraet_nach_pfad(const char* pfad) {
    int n = aml_geraet_anzahl();
    for (int i = 0; i < n; i++) {
        const struct aml_geraet* g = aml_geraet_get(i);
        if (g && strcmp(g->pfad, pfad) == 0) return g;
    }
    return NULL;
}

static int methode_da(const char* pfad_mit_methode) {
    const uint8_t* a; uint32_t s, l; uint8_t ac;
    return aml_methode_suchen(pfad_mit_methode, &a, &s, &l, &ac);
}

static void pfad_kuerzen(char* pfad) {   /* "\_SB.PCI0.GPP1" -> "\_SB.PCI0" */
    size_t n = strlen(pfad);
    while (n > 0 && pfad[n - 1] != '.') n--;
    if (n > 0) pfad[n - 1] = 0;
    else pfad[0] = 0;
}

/* Eine NameString (ACPI 6.5, 20.2.2) aus dem _PR0-Package lesen und gegen
 * den Geraetepfad aufloesen. Ergebnis: voller Pfad der PowerResource, bei
 * der "<pfad>._ON" existiert. Gibt die neue Position zurueck, 0 bei Fehler. */
static uint32_t namestring_aufloesen(const uint8_t* d, uint32_t len, uint32_t pos,
                                     const char* geraetepfad, char* aus) {
    int absolut = 0, hoch = 0;
    if (pos < len && d[pos] == '\\') { absolut = 1; pos++; }
    else while (pos < len && d[pos] == '^') { hoch++; pos++; }
    if (pos >= len) return 0;

    int segs = 1;
    if (d[pos] == 0x00) { return 0; }                       /* NullName: nichts zu tun */
    else if (d[pos] == 0x2E) { segs = 2; pos++; }           /* DualNamePrefix */
    else if (d[pos] == 0x2F) { if (pos + 1 >= len) return 0; segs = d[pos + 1]; pos += 2; }
    if (segs < 1 || segs > 8 || pos + (uint32_t)segs * 4 > len) return 0;

    char name[48]; int np = 0;
    for (int i = 0; i < segs; i++) {
        if (i) name[np++] = '.';
        for (int k = 0; k < 4; k++) name[np++] = (char)d[pos + i * 4 + k];
    }
    name[np] = 0;
    pos += (uint32_t)segs * 4;

    char basis[PFAD_MAX];
    if (absolut) {
        basis[0] = 0;
    } else {
        strcpy(basis, geraetepfad);
        for (int h = 0; h < hoch; h++) pfad_kuerzen(basis);
    }

    /* Absolute Namen und ^-Namen: genau ein Kandidat. Sonst Suchregel
     * (ACPI 6.5, 5.3): vom Geraet aus aufwaerts in den Eltern suchen. */
    for (;;) {
        char kand[PFAD_MAX + 52];
        if (absolut) { kand[0] = '\\'; strcpy(kand + 1, name); }
        else if (basis[0]) { strcpy(kand, basis); cat(kand, "."); cat(kand, name); }
        else { kand[0] = '\\'; strcpy(kand + 1, name); }

        char probe[PFAD_MAX + 60];
        strcpy(probe, kand); cat(probe, "._ON");
        if (strlen(kand) < PFAD_MAX && methode_da(probe)) { strcpy(aus, kand); return pos; }

        if (absolut || hoch || basis[0] == 0) break;
        pfad_kuerzen(basis);
    }
    aus[0] = 0;
    return pos;   /* weitergelesen, aber keine _ON-Methode gefunden */
}

int acpi_power_pr0_einschalten(const char* geraetepfad) {
    const struct aml_geraet* g = geraet_nach_pfad(geraetepfad);
    if (!g || !g->pr0_daten || g->pr0_laenge == 0) return 0;

    int geschaltet = 0, fehler = 0;
    uint32_t pos = 0;
    for (uint8_t i = 0; i < g->pr0_anzahl && pos < g->pr0_laenge; i++) {
        char res[PFAD_MAX];
        uint32_t np = namestring_aufloesen(g->pr0_daten, g->pr0_laenge, pos, geraetepfad, res);
        if (np == 0) break;   /* unbekanntes Element -- Rest aufgeben */
        pos = np;
        if (!res[0]) {
            serial_debug_print("[acpi-power] _PR0-Verweis von ");
            serial_debug_print(geraetepfad);
            serial_debug_print(" ohne auffindbare _ON-Methode.\n");
            continue;
        }

        /* _STA der Resource: Bit 0 = an. Ist sie schon an, nichts tun. */
        char m[PFAD_MAX + 8];
        strcpy(m, res); cat(m, "._STA");
        uint64_t sta = 0;
        if (methode_da(m) && aml_methode_aufrufen(m, NULL, 0, &sta) && (sta & 1)) {
            serial_debug_print("[acpi-power] ");
            serial_debug_print(res);
            serial_debug_print(" ist schon an.\n");
            continue;
        }

        strcpy(m, res); cat(m, "._ON");
        uint64_t erg;
        if (aml_methode_aufrufen(m, NULL, 0, &erg)) {
            geschaltet++;
            serial_debug_print("[acpi-power] ");
            serial_debug_print(res);
            serial_debug_print("._ON ausgefuehrt.\n");
        } else {
            fehler++;
            serial_debug_print("[acpi-power] ");
            serial_debug_print(res);
            serial_debug_print("._ON FEHLGESCHLAGEN (Interpreter).\n");
        }
    }
    return fehler ? -1 : geschaltet;
}

int acpi_power_kette_d0(const char* geraetepfad) {
    /* Pfadpraefixe von der Wurzel her: "\_SB", "\_SB.PCI0", ... */
    char pfad[PFAD_MAX];
    int gesamt = 0;
    size_t n = strlen(geraetepfad);
    if (n == 0 || n >= PFAD_MAX) return 0;

    for (size_t i = 1; i <= n; i++) {
        if (geraetepfad[i] != '.' && geraetepfad[i] != 0) continue;
        memcpy(pfad, geraetepfad, i);
        pfad[i] = 0;
        const struct aml_geraet* g = geraet_nach_pfad(pfad);
        if (!g) continue;                       /* Scope ohne Device(): nichts zu schalten */

        int r = acpi_power_pr0_einschalten(pfad);
        if (r > 0) gesamt += r;

        int ist_ziel = (i == n);
        if (!ist_ziel) {
            /* Eltern: auch _PS0 (wie Linux). Das Ziel selbst macht der Aufrufer. */
            char m[PFAD_MAX + 8];
            strcpy(m, pfad); cat(m, "._PS0");
            uint64_t erg;
            if (methode_da(m) && aml_methode_aufrufen(m, NULL, 0, &erg)) {
                serial_debug_print("[acpi-power] _PS0 ausgefuehrt: ");
                serial_debug_print(pfad);
                serial_debug_print("\n");
            }
        }
    }
    if (gesamt > 0) {
        /* Resources brauchen Zeit (ON-Zeit + PCIe-Link-Training). */
        timer_busy_delay_ms(150);
    }
    return gesamt;
}
