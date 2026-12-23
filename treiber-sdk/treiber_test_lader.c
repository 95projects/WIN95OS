/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
/*
 * treiber_test_lader — simuliert AUSSERHALB des Kernels exakt das,
 * was kernel/treiber_laden.c beim Booten tut: Header lesen, Blob in
 * ausfuehrbaren Speicher kopieren, Relocation-Tabelle anwenden,
 * init() aufrufen, poll() ein paar Mal aufrufen und pruefen, ob die
 * erwarteten mouse_inject()-Aufrufe tatsaechlich ankommen.
 *
 * Reiner Test/Diagnose — nicht Teil des Kernels oder der eigentlichen
 * Werkzeugkette, nur um die ganze Kette einmal wirklich durchzuspielen,
 * bevor sie im Kernel selbst (ohne interaktives Debugging) laeuft.
 *
 * Bauen: gcc -O0 -Wall -Wextra -o treiber_test_lader treiber_test_lader.c
 */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include <sys/mman.h>

#pragma pack(push, 1)
struct w95treiber_header {
    char     magic[8];
    uint32_t abi_version;
    uint32_t geraeteklasse;
    char     name[32];
    char     version[16];
    uint32_t einstiegspunkt;
    uint32_t reloc_tabelle_offset;
    uint32_t reloc_anzahl;
    uint32_t crc32;
};
struct w95treiber_reloc_eintrag {
    uint32_t offset;
};
#pragma pack(pop)

struct w95treiber_eingabe_funktionen {
    void (*mouse_inject)(int32_t dx, int32_t dy, uint8_t buttons);
    void (*keyboard_inject_char)(char c);
};
typedef void (*w95treiber_poll_fn)(void);
typedef int  (*w95treiber_init_fn)(const struct w95treiber_eingabe_funktionen*, w95treiber_poll_fn*);

struct w95treiber_block_funktionen {
    int reserviert;
};
struct w95treiber_block_geraet {
    int (*sektor_lesen)(uint32_t lba, void* puffer);
    int (*sektor_schreiben)(uint32_t lba, const void* puffer);
    uint32_t sektor_anzahl;
};
typedef int (*w95treiber_block_init_fn)(const struct w95treiber_block_funktionen*,
                                        struct w95treiber_block_geraet*);

#define TREIBERKLASSE_EINGABE 1u
#define TREIBERKLASSE_BLOCK   2u

static uint32_t crc32_berechnen(const unsigned char* daten, size_t laenge) {
    static uint32_t tabelle[256];
    static int bereit = 0;
    if (!bereit) {
        for (uint32_t i = 0; i < 256; i++) {
            uint32_t c = i;
            for (int bit = 0; bit < 8; bit++) c = (c & 1) ? (0xEDB88320u ^ (c >> 1)) : (c >> 1);
            tabelle[i] = c;
        }
        bereit = 1;
    }
    uint32_t crc = 0xFFFFFFFFu;
    for (size_t i = 0; i < laenge; i++) crc = tabelle[(crc ^ daten[i]) & 0xFF] ^ (crc >> 8);
    return crc ^ 0xFFFFFFFFu;
}

/* Zaehlt, wie oft/mit welchen Werten mouse_inject() waehrend des
 * Tests aufgerufen wird — steht hier fuer mouse_inject() aus mouse.h
 * im echten Kernel. */
static int aufrufe = 0;
static void test_mouse_inject(int32_t dx, int32_t dy, uint8_t buttons) {
    aufrufe++;
    printf("  mouse_inject(dx=%d, dy=%d, buttons=%u) aufgerufen\n", dx, dy, buttons);
}
static void test_keyboard_inject_char(char c) {
    printf("  keyboard_inject_char('%c') aufgerufen\n", c);
}

int main(int argc, char** argv) {
    if (argc < 2) {
        fprintf(stderr, "Verwendung: %s <treiberdatei.W95D>\n", argv[0]);
        return 1;
    }

    FILE* f = fopen(argv[1], "rb");
    if (!f) { perror(argv[1]); return 1; }
    fseek(f, 0, SEEK_END);
    long dateigroesse = ftell(f);
    fseek(f, 0, SEEK_SET);
    unsigned char* datei = malloc((size_t)dateigroesse);
    if (fread(datei, 1, (size_t)dateigroesse, f) != (size_t)dateigroesse) {
        fprintf(stderr, "Lesefehler\n");
        return 1;
    }
    fclose(f);

    struct w95treiber_header* hdr = (struct w95treiber_header*)datei;

    printf("=== Kopf-Pruefung (genau wie einzelnen_treiber_laden()) ===\n");
    if (memcmp(hdr->magic, "W95TRB1", 7) != 0) {
        printf("FEHLGESCHLAGEN: falsches Magic\n");
        return 1;
    }
    printf("Magic OK, ABI=%u, Klasse=%u, Name=%.32s, Version=%.16s\n",
          hdr->abi_version, hdr->geraeteklasse, hdr->name, hdr->version);

    unsigned char* rest = datei + sizeof(struct w95treiber_header);
    uint32_t rest_groesse = (uint32_t)dateigroesse - (uint32_t)sizeof(struct w95treiber_header);

    uint32_t echte_crc = crc32_berechnen(rest, rest_groesse);
    printf("CRC32: Datei=0x%08x, berechnet=0x%08x -> %s\n",
          hdr->crc32, echte_crc, (echte_crc == hdr->crc32) ? "OK" : "FEHLGESCHLAGEN");
    if (echte_crc != hdr->crc32) return 1;

    /* Ausfuehrbaren Speicher besorgen — im echten Kernel ist das
     * kmalloc() (siehe treiber_laden.c-Kommentar: Kernel-Heap ist
     * dort schon ausfuehrbar), hier per mmap() mit PROT_EXEC, um
     * dieselbe Grundbedingung nachzustellen (nicht nur "Speicher",
     * sondern Speicher, von dem aus Code laufen darf). */
    void* puffer = mmap(NULL, rest_groesse, PROT_READ | PROT_WRITE | PROT_EXEC,
                        MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    if (puffer == MAP_FAILED) { perror("mmap"); return 1; }
    memcpy(puffer, rest, rest_groesse);

    printf("\n=== Relocation-Verarbeitung ===\n");
    printf("Ladeadresse (zufaellig, vom Betriebssystem vergeben): %p\n", puffer);
    printf("Eintraege: %u\n", hdr->reloc_anzahl);

    struct w95treiber_reloc_eintrag* tabelle =
        (struct w95treiber_reloc_eintrag*)((unsigned char*)puffer + hdr->reloc_tabelle_offset);
    for (uint32_t i = 0; i < hdr->reloc_anzahl; i++) {
        uint64_t* ziel = (uint64_t*)((unsigned char*)puffer + tabelle[i].offset);
        uint64_t vorher = *ziel;
        *ziel += (uint64_t)(uintptr_t)puffer;
        printf("  Eintrag %u: Offset 0x%x, Wert 0x%lx -> 0x%lx\n",
              i, tabelle[i].offset, vorher, *ziel);
    }

    printf("\n=== init() aufrufen ===\n");

    if (hdr->geraeteklasse == TREIBERKLASSE_EINGABE) {
        w95treiber_init_fn init_fn =
            (w95treiber_init_fn)(void*)((unsigned char*)puffer + hdr->einstiegspunkt);

        struct w95treiber_eingabe_funktionen kernel_funktionen = {
            .mouse_inject = test_mouse_inject,
            .keyboard_inject_char = test_keyboard_inject_char,
        };
        w95treiber_poll_fn poll = 0;
        int ergebnis = init_fn(&kernel_funktionen, &poll);
        printf("init() Rueckgabewert: %d, poll-Zeiger: %p\n", ergebnis, (void*)poll);

        if (ergebnis != 0 || !poll) {
            printf("FEHLGESCHLAGEN: init() meldet kein Geraet oder keine poll-Funktion\n");
            return 1;
        }

        printf("\n=== poll() mehrfach aufrufen (sollte alle 4 Aufrufe eine\n");
        printf("    Mausbewegung ausloesen, siehe tick_zaehler im Treiber) ===\n");
        for (int i = 0; i < 12; i++) poll();

        printf("\n=== Ergebnis ===\n");
        if (aufrufe == 3) {   /* 12 poll()-Aufrufe / alle 4 = 3 Bewegungen */
            printf("BESTANDEN: %d Mausbewegungen wie erwartet.\n", aufrufe);
            return 0;
        }
        printf("FEHLGESCHLAGEN: %d Mausbewegungen, 3 erwartet.\n", aufrufe);
        return 1;
    }

    if (hdr->geraeteklasse == TREIBERKLASSE_BLOCK) {
        w95treiber_block_init_fn init_fn =
            (w95treiber_block_init_fn)(void*)((unsigned char*)puffer + hdr->einstiegspunkt);

        struct w95treiber_block_funktionen kernel_funktionen = { .reserviert = 0 };
        struct w95treiber_block_geraet geraet;
        memset(&geraet, 0, sizeof(geraet));

        int ergebnis = init_fn(&kernel_funktionen, &geraet);
        printf("init() Rueckgabewert: %d, sektor_anzahl=%u, lesen=%p, schreiben=%p\n",
              ergebnis, geraet.sektor_anzahl, (void*)geraet.sektor_lesen, (void*)geraet.sektor_schreiben);

        if (ergebnis != 0 || !geraet.sektor_lesen || !geraet.sektor_schreiben || !geraet.sektor_anzahl) {
            printf("FEHLGESCHLAGEN: init() meldet kein Geraet oder unvollstaendige Angaben\n");
            return 1;
        }

        printf("\n=== Schreiben + Zurücklesen von Sektor 0 und Sektor %u (letzter) ===\n",
              geraet.sektor_anzahl - 1);
        unsigned char schreib_puffer[512], lese_puffer[512];
        memset(schreib_puffer, 0xAB, sizeof(schreib_puffer));

        int fehler = 0;
        uint32_t test_lbas[2] = { 0, geraet.sektor_anzahl - 1 };
        for (int i = 0; i < 2; i++) {
            if (geraet.sektor_schreiben(test_lbas[i], schreib_puffer) != 0) {
                printf("FEHLGESCHLAGEN: Schreiben von Sektor %u fehlgeschlagen\n", test_lbas[i]);
                fehler = 1;
                continue;
            }
            memset(lese_puffer, 0, sizeof(lese_puffer));
            if (geraet.sektor_lesen(test_lbas[i], lese_puffer) != 0) {
                printf("FEHLGESCHLAGEN: Lesen von Sektor %u fehlgeschlagen\n", test_lbas[i]);
                fehler = 1;
                continue;
            }
            if (memcmp(schreib_puffer, lese_puffer, 512) != 0) {
                printf("FEHLGESCHLAGEN: Sektor %u liest andere Daten zurueck als geschrieben\n", test_lbas[i]);
                fehler = 1;
                continue;
            }
            printf("  Sektor %u: geschrieben und identisch zurueckgelesen — OK\n", test_lbas[i]);
        }

        /* Aus dem Bereich lesen/schreiben sollte sauber fehlschlagen,
         * nicht abstuerzen oder stillschweigend irgendwas tun. */
        if (geraet.sektor_lesen(geraet.sektor_anzahl, lese_puffer) == 0) {
            printf("FEHLGESCHLAGEN: Lesen ausserhalb des Bereichs haette fehlschlagen muessen\n");
            fehler = 1;
        } else {
            printf("  Lesen ausserhalb des Bereichs schlaegt korrekt fehl — OK\n");
        }

        printf("\n=== Ergebnis ===\n");
        if (!fehler) {
            printf("BESTANDEN\n");
            return 0;
        }
        return 1;
    }

    printf("FEHLGESCHLAGEN: unbekannte Geraeteklasse %u\n", hdr->geraeteklasse);
    return 1;
}
