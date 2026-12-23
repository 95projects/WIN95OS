/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
#include "dma.h"
#include "pmm.h"
#include "vmm.h"

/*
 * Siehe dma.h. Bump-Allokator: aktuelle Seite wird von vorne nach
 * hinten aufgebraucht, bei Bedarf wird automatisch eine neue Seite
 * geholt. Der ungenutzte Rest einer alten Seite beim Wechsel geht
 * verloren (kein Free) — bei 4096 Byte Seitengroesse und typischen
 * 16-32-Byte-Deskriptoren maximal ein paar Prozent Verschnitt,
 * unbedeutend.
 */

#define DMA_SEITENGROESSE 4096
#define DMA_4GB_GRENZE 0xFFFFFFFFULL

static uint8_t* aktuelle_seite = 0;
static size_t   aktuelle_seite_rest = 0;

void dma_init(void) {
    aktuelle_seite = 0;
    aktuelle_seite_rest = 0;
}

void* dma_alloc_page(void) {
    void* seite = pmm_alloc_page();
    if (!seite) return 0;

    uint64_t ende = (uint64_t)(uintptr_t)seite + DMA_SEITENGROESSE - 1;
    if (ende > DMA_4GB_GRENZE) {
        /* Oberhalb 4 GB — fuer UHCI unbrauchbar, siehe Einschraenkung
         * in dma.h. Seite direkt zurueckgeben statt sie zu verschwenden. */
        pmm_free_page(seite);
        return 0;
    }
    return seite;
}

void* dma_alloc(size_t groesse, size_t ausrichtung) {
    if (groesse == 0) return 0;
    if (ausrichtung == 0) ausrichtung = 1;

    /* Anfragen groesser als eine Seite kann der Bump-Pfad unten
     * grundsaetzlich NIE bedienen — er holt bei Bedarf immer nur
     * genau eine einzelne Seite nach (dma_alloc_page()). Echter Bug,
     * gefunden beim ersten RTL8139-Testlauf auf echter Hardware: die
     * Karte wurde erkannt, aber "DMA-Speicher fuer RX-Puffer
     * fehlgeschlagen" kam bei JEDEM Versuch, weil der ~9,8-KB-
     * Ringpuffer nie in eine einzelne 4-KB-Seite passt und der
     * Bump-Allokator das still als "kein Platz mehr auf dieser
     * Seite" behandelte, statt eine groessere Anfrage ueberhaupt zu
     * erkennen. Fuer diesen Fall: direkt mehrere ZUSAMMENHAENGENDE
     * Seiten vom PMM holen (pmm_alloc_pages()), unabhaengig vom
     * Bump-Zustand — dieser Speicher wird (wie alles ueber diese
     * Funktion Geholte) nie einzeln wieder freigegeben, siehe
     * Dateikommentar oben. */
    if (groesse + ausrichtung - 1 > DMA_SEITENGROESSE) {
        uint64_t seiten = (uint64_t)((groesse + ausrichtung - 1 + DMA_SEITENGROESSE - 1) / DMA_SEITENGROESSE);
        void* block = pmm_alloc_pages(seiten);
        if (!block) return 0;

        uint64_t ende = (uint64_t)(uintptr_t)block + seiten * DMA_SEITENGROESSE - 1;
        if (ende > DMA_4GB_GRENZE) {
            /* Oberhalb 4 GB — siehe dma_alloc_page()-Kommentar,
             * dieselbe Einschraenkung gilt hier genauso. */
            pmm_free_pages_range(block, seiten);
            return 0;
        }

        uintptr_t roh = (uintptr_t)block;
        uintptr_t ausgerichtet = (roh + (ausrichtung - 1)) & ~(uintptr_t)(ausrichtung - 1);
        return (void*)ausgerichtet;
    }

    if (aktuelle_seite) {
        uintptr_t akt = (uintptr_t)aktuelle_seite;
        uintptr_t ausgerichtet = (akt + (ausrichtung - 1)) & ~(uintptr_t)(ausrichtung - 1);
        size_t polster = (size_t)(ausgerichtet - akt);

        if (polster + groesse <= aktuelle_seite_rest) {
            void* ergebnis = (void*)ausgerichtet;
            size_t verbraucht = polster + groesse;
            aktuelle_seite += verbraucht;
            aktuelle_seite_rest -= verbraucht;
            return ergebnis;
        }
    }

    /* Aktuelle Seite hat nicht (mehr) genug Platz — neue holen. */
    void* neue_seite = dma_alloc_page();
    if (!neue_seite) return 0;

    aktuelle_seite = (uint8_t*)neue_seite;
    aktuelle_seite_rest = DMA_SEITENGROESSE;

    uintptr_t akt = (uintptr_t)aktuelle_seite;
    uintptr_t ausgerichtet = (akt + (ausrichtung - 1)) & ~(uintptr_t)(ausrichtung - 1);
    size_t polster = (size_t)(ausgerichtet - akt);

    if (polster + groesse > aktuelle_seite_rest) {
        /* Ausrichtung selbst schon groesser als eine Seite — bei den
         * hier tatsaechlich gebrauchten Werten (4 KB Frame Liste,
         * 16 Byte TD/QH) kann das nicht vorkommen, aber ehrlich
         * pruefen statt stillschweigend falschen Speicher zurueckzugeben. */
        return 0;
    }

    void* ergebnis = (void*)ausgerichtet;
    size_t verbraucht = polster + groesse;
    aktuelle_seite += verbraucht;
    aktuelle_seite_rest -= verbraucht;
    return ergebnis;
}

uint64_t dma_phys(const void* virt_adresse) {
    uint64_t virt = (uint64_t)(uintptr_t)virt_adresse;

    /* Schneller Pfad: virt liegt schon im Identity-Bereich (< 4 GB) —
     * trifft auf ALLES zu, was ueber dma_alloc()/dma_alloc_page()
     * geholt wurde (der Regelfall, virt == phys per Definition). */
    if (virt < 0x100000000ULL) {
        return virt;
    }

    /* Langsamer, aber korrekter Pfad: "normale" Kernel-Zeiger (z.B.
     * ein gewoehnliches static-Array wie puffer[] in usb.c) liegen im
     * Higher-Half-Adressraum (0xFFFFFFFF80000000+) und muessen ueber
     * die echten Seitentabellen aufgeloest werden — ein einfacher
     * Cast wuerde nur die unteren 32 Bit abschneiden und eine
     * voellig falsche, zufaellige "physische" Adresse liefern.
     *
     * Genau DAS war ein echter Bug, gefunden beim ersten Testlauf mit
     * xHCI: das Geraet schrieb echte Daten an die (falsche)
     * abgeschnittene Adresse, waehrend die CPU an der RICHTIGEN
     * (aber von der Hardware nie beschriebenen) Adresse las — der
     * Transfer meldete "erfolgreich", der Puffer blieb aber komplett
     * auf Null stehen. Betraf nicht nur xHCI: derselbe Aufrufmuster
     * (dma_phys() auf ein normales Kernel-Array statt auf via
     * dma_alloc() geholten Speicher) haette UHCI genauso getroffen,
     * sobald dort ein Transfer je erfolgreich durchgelaufen waere. */
    return vmm_virt_to_phys(virt);   /* 0 = nicht gemappt; ECHTE 64-Bit-
                                      * Adresse, siehe Kommentar in
                                      * dma.h — NICHT mehr auf 32 Bit
                                      * gekappt (das war der Bug: eine
                                      * reale physische Adresse >= 4 GB
                                      * wurde damit zu einer falschen,
                                      * zufaelligen 32-Bit-Adresse). */
}
