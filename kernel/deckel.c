/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
#include "timer.h"
#include "deckel.h"
#include "acpi.h"
#include "io.h"
#include "wm.h"
#include "aml.h"
#include "aml_exec.h"
#include "string.h"
#include "serial.h"

/*
 * NEU (siehe akku.c fuer dasselbe Prinzip ausfuehrlicher erklaert):
 * der Deckelschalter wird zuerst ueber den generischen AML-Weg
 * gesucht (_HID "PNP0C0D" = Lid-Geraet, ACPI 6.5 9.19, mit einer
 * "_LID"-Methode, die Zero/Ones bzw. False/True zurueckgibt) — erst
 * bei Fehlschlag die alte "LIDS"-Notloesung unten.
 */

/* Duplikat von acpi.c:struct sdt_header — siehe akku.c fuer dieselbe
 * bewusste Duplizierung (unabhaengig lesbare Module, nur die Groesse
 * wird gebraucht). */
struct sdt_header_kopie2 {
    char     signature[4];
    uint32_t length;
    uint8_t  revision;
    uint8_t  checksum;
    char     oem_id[6];
    char     oem_table_id[8];
    uint32_t oem_revision;
    uint32_t creator_id;
    uint32_t creator_revision;
} __attribute__((packed));

static int g_vorhanden = 0;
static uint16_t g_port = 0;
static enum deckel_aktion g_aktion = DECKEL_AKTION_NICHTS;
static int g_letzter_zustand_offen = 1;   /* Annahme: offen, bis wir Gegenteiliges lesen */

/* ─── AML-Weg (neu) ─── */
static int  g_aml_aktiv = 0;
static char g_aml_lid_pfad[AML_MAX_PFAD_LAENGE];   /* voller Pfad der _LID-Methode, z.B. "\_SB.LID0._LID" */

static void deckel_aml_versuchen(void) {
    const struct aml_geraet* g = aml_geraet_nach_id_suchen("PNP0C0D");   /* Lid-Geraet, ACPI 6.5 9.19 */
    if (!g) return;

    size_t n = strlen(g->pfad);
    if (n >= sizeof(g_aml_lid_pfad)) n = sizeof(g_aml_lid_pfad) - 1;
    memcpy(g_aml_lid_pfad, g->pfad, n);
    const char* suffix = "._LID";
    size_t m = strlen(suffix);
    if (n + m >= sizeof(g_aml_lid_pfad)) m = sizeof(g_aml_lid_pfad) - 1 - n;
    memcpy(g_aml_lid_pfad + n, suffix, m);
    g_aml_lid_pfad[n + m] = 0;

    uint64_t ergebnis;
    if (!aml_methode_aufrufen(g_aml_lid_pfad, NULL, 0, &ergebnis)) {
        serial_debug_print("[deckel] AML-Geraet (PNP0C0D) gefunden, aber _LID schlug fehl -- falle auf LIDS-Notloesung zurueck.\n");
        return;
    }

    g_aml_aktiv = 1;
    g_vorhanden = 1;
    g_letzter_zustand_offen = (ergebnis != 0);
}

/* Dieselbe AML-Integer-TermArg-Logik wie akku.c — bewusst nochmal
 * hier hingeschrieben statt geteilt, siehe dortiger Kommentar. NUR
 * noch fuer den LIDS-Fallback-Pfad gebraucht. */
static int aml_termarg_int(const uint8_t* aml, uint32_t aml_len, uint32_t* p, uint32_t* wert_out) {
    if (*p >= aml_len) return 0;
    uint8_t op = aml[*p];

    if (op == 0x00) { *wert_out = 0; (*p) += 1; return 1; }
    if (op == 0x01) { *wert_out = 1; (*p) += 1; return 1; }

    if (op == 0x0A) {
        if (*p + 1 >= aml_len) return 0;
        *wert_out = aml[*p + 1];
        *p += 2;
        return 1;
    }
    if (op == 0x0B) {
        if (*p + 2 >= aml_len) return 0;
        *wert_out = (uint32_t)aml[*p + 1] | ((uint32_t)aml[*p + 2] << 8);
        *p += 3;
        return 1;
    }
    if (op == 0x0C) {
        if (*p + 4 >= aml_len) return 0;
        *wert_out = (uint32_t)aml[*p + 1] | ((uint32_t)aml[*p + 2] << 8) |
                    ((uint32_t)aml[*p + 3] << 16) | ((uint32_t)aml[*p + 4] << 24);
        *p += 5;
        return 1;
    }

    return 0;
}

void deckel_init(void) {
    g_vorhanden = 0;
    g_port = 0;
    g_aml_aktiv = 0;
    g_letzter_zustand_offen = 1;

    deckel_aml_versuchen();
    if (g_aml_aktiv) return;   /* AML-Weg erfolgreich -- LIDS-Notloesung nicht noetig */

    uint64_t dsdt_addr = acpi_get_dsdt();
    if (!dsdt_addr) return;

    struct sdt_header_kopie2* dsdt = (struct sdt_header_kopie2*)dsdt_addr;
    if (!(dsdt->signature[0] == 'D' && dsdt->signature[1] == 'S' &&
          dsdt->signature[2] == 'D' && dsdt->signature[3] == 'T')) {
        return;
    }

    uint8_t* aml = (uint8_t*)(dsdt_addr + sizeof(struct sdt_header_kopie2));
    uint32_t aml_len = dsdt->length - sizeof(struct sdt_header_kopie2);

    for (uint32_t i = 0; i + 6 < aml_len; i++) {
        /* ExtOpPrefix(0x5B) OpRegionOp(0x80) "LIDS" — siehe deckel.h
         * fuer die Unsicherheit, ob das wirklich der Regionsname ist. */
        if (!(aml[i] == 0x5B && aml[i + 1] == 0x80 &&
              aml[i + 2] == 'L' && aml[i + 3] == 'I' &&
              aml[i + 4] == 'D' && aml[i + 5] == 'S')) {
            continue;
        }

        uint32_t p = i + 6;
        if (p >= aml_len) continue;
        uint8_t region_space = aml[p];
        p += 1;
        if (region_space != 0x01) continue;   /* SystemIO erwartet */

        uint32_t offset, laenge;
        if (!aml_termarg_int(aml, aml_len, &p, &offset)) continue;
        if (!aml_termarg_int(aml, aml_len, &p, &laenge)) continue;
        if (offset == 0 || offset > 0xFFFF || laenge < 1) continue;

        g_port = (uint16_t)offset;
        g_vorhanden = 1;
        g_letzter_zustand_offen = (inb(g_port) & 0x01) != 0;
        break;
    }
}

int deckel_vorhanden(void) { return g_vorhanden; }

int deckel_offen(void) {
    if (!g_vorhanden) return 1;   /* sicherer Default, siehe deckel.h */
    if (g_aml_aktiv) {
        uint64_t ergebnis;
        if (!aml_methode_aufrufen(g_aml_lid_pfad, NULL, 0, &ergebnis)) return g_letzter_zustand_offen;
        return ergebnis != 0;
    }
    return (inb(g_port) & 0x01) != 0;
}

void deckel_aktion_setzen(enum deckel_aktion aktion) { g_aktion = aktion; }
enum deckel_aktion deckel_aktion_get(void) { return g_aktion; }

void deckel_tick(void) {
    if (!g_vorhanden) return;

    /* Nicht bei jedem Schleifendurchlauf: Der AML-Weg fuehrt jedes Mal die ACPI-Methode _LID aus (Interpreter, ggf. Embedded-Controller-
     * Zugriffe) -- auf echter Hardware viel Zeit im Dauerbetrieb. Alle 250 ms genuegt fuer "Deckel zu/auf". */
    {
        static uint64_t naechste = 0;
        uint64_t t = timer_get_ticks();
        if (t < naechste) return;
        naechste = t + 25;
    }

    int jetzt_offen = deckel_offen();
    if (jetzt_offen == g_letzter_zustand_offen) return;   /* kein Wechsel */
    g_letzter_zustand_offen = jetzt_offen;

    if (!jetzt_offen) {
        /* Gerade zugeklappt */
        if (g_aktion == DECKEL_AKTION_BILDSCHIRM_AUS) {
            wm_bildschirm_aus_setzen(1);
        } else if (g_aktion == DECKEL_AKTION_STANDBY) {
            extern void programm_standby_jetzt(void);
            programm_standby_jetzt();
        }
    } else {
        /* Gerade aufgeklappt — Bildschirm in jedem Fall wieder an,
         * unabhaengig von der aktuell konfigurierten Aktion (falls
         * sie zwischenzeitlich geaendert wurde, waehrend zu). */
        wm_bildschirm_aus_setzen(0);
    }
}
