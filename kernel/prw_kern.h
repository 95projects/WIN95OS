/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
#ifndef PRW_KERN_H
#define PRW_KERN_H

#include <stdint.h>

/*
 * _PRW (Power Resources for Wake) eines PCI-Geraets aus rohem AML lesen -- reine Funktion, host-testbar.
 * Grundlage: ACPI 6.5, Kap. 20 (AML-Kodierung) und 7.3.13 (_PRW): Package { GPE-Nummer (Integer), tiefster Schlafzustand }.
 *
 * Gesucht wird in jedem Device()-Objekt der Tabelle: dessen _ADR muss `adr` sein ((Geraet << 16) | Funktion), danach wird _PRW in drei
 * Formen gelesen: Name(_PRW, Package(){...}), Method(_PRW) { Return (Package(){...}) } und Method(_PRW) { Return (XYZ(gpe, zustand)) }
 * (Aufruf eines Hilfsmethoden-Wrappers mit zwei Konstanten, wie ihn viele Intel-Firmwares benutzen; die Konstanten werden gelesen,
 * der Wrapper nicht ausgefuehrt). Verschachtelte Device()-Objekte werden uebersprungen.
 * Bewusst einfach: kein Interpreter. Findet nichts -> 0, und der Aufrufer meldet "kein Aufweckweg bekannt".
 */

static inline int prw_pkglen(const uint8_t* p, const uint8_t* ende, uint32_t* laenge, int* bytes) {
    if (p >= ende) return 0;
    int extra = p[0] >> 6;
    if (p + 1 + extra > ende) return 0;
    uint32_t l;
    if (extra == 0) l = p[0] & 0x3F;
    else {
        l = p[0] & 0x0F;
        for (int i = 0; i < extra; i++) l |= (uint32_t)p[1 + i] << (4 + 8 * i);
    }
    *laenge = l; *bytes = 1 + extra;
    return 1;
}

/* Integer-Konstante: Zero (00), One (01), Byte (0A), Word (0B), DWord (0C). Rueckgabe: Bytes verbraucht, 0 = keine Konstante. */
static inline int prw_int(const uint8_t* p, const uint8_t* ende, uint32_t* w) {
    if (p >= ende) return 0;
    if (p[0] == 0x00) { *w = 0; return 1; }
    if (p[0] == 0x01) { *w = 1; return 1; }
    if (p[0] == 0x0A && p + 2 <= ende) { *w = p[1]; return 2; }
    if (p[0] == 0x0B && p + 3 <= ende) { *w = (uint32_t)(p[1] | (p[2] << 8)); return 3; }
    if (p[0] == 0x0C && p + 5 <= ende) { *w = (uint32_t)p[1] | ((uint32_t)p[2] << 8) | ((uint32_t)p[3] << 16) | ((uint32_t)p[4] << 24); return 5; }
    return 0;
}

static inline int prw_paket_lesen(const uint8_t* p, const uint8_t* ende, uint32_t* gpe, uint32_t* zustand) {
    if (p >= ende || p[0] != 0x12) return 0;
    uint32_t pl; int pb;
    if (!prw_pkglen(p + 1, ende, &pl, &pb)) return 0;
    const uint8_t* q = p + 1 + pb;
    if (q >= ende || q[0] < 2) return 0;      /* Elementzahl */
    q++;
    int n = prw_int(q, ende, gpe);
    if (!n) return 0;                         /* z. B. Package {Geraet, GPE}: nicht unterstuetzt */
    q += n;
    n = prw_int(q, ende, zustand);
    return n != 0;
}

static inline int prw_im_geraet(const uint8_t* a, const uint8_t* ende, uint32_t adr, uint32_t* gpe, uint32_t* zustand) {
    int adr_ok = 0, prw_ok = 0;
    for (const uint8_t* p = a; p + 8 < ende; p++) {
        if (p[0] == 0x5B && p[1] == 0x82) {                       /* verschachteltes Device(): ueberspringen */
            uint32_t l; int b;
            if (prw_pkglen(p + 2, ende, &l, &b) && l >= 6) { p += 1 + l; }
            continue;
        }
        if (p[0] == 0x08 && p[1] == '_' && p[2] == 'A' && p[3] == 'D' && p[4] == 'R') {
            uint32_t w;
            if (prw_int(p + 5, ende, &w) && w == adr) adr_ok = 1;
            continue;
        }
        if (p[0] == 0x08 && p[1] == '_' && p[2] == 'P' && p[3] == 'R' && p[4] == 'W') {
            if (prw_paket_lesen(p + 5, ende, gpe, zustand)) prw_ok = 1;
            continue;
        }
        if (p[0] == 0x14) {                                       /* Method(_PRW) */
            uint32_t l; int b;
            if (!prw_pkglen(p + 1, ende, &l, &b)) continue;
            const uint8_t* n = p + 1 + b;
            if (n + 7 > ende || n[0] != '_' || n[1] != 'P' || n[2] != 'R' || n[3] != 'W') continue;
            const uint8_t* r = n + 5;                             /* hinter den Methodenflags */
            if (r + 1 > ende || r[0] != 0xA4) continue;           /* Return */
            r++;
            if (r < ende && r[0] == 0x12) { if (prw_paket_lesen(r, ende, gpe, zustand)) prw_ok = 1; }
            else if (r + 4 <= ende) {                             /* Wrapper(NameSeg) mit zwei Konstanten */
                const uint8_t* q = r + 4;
                int n1 = prw_int(q, ende, gpe);
                if (n1) { int n2 = prw_int(q + n1, ende, zustand); if (n2) prw_ok = 1; }
            }
            continue;
        }
    }
    return adr_ok && prw_ok;
}

/* 1 = gefunden: *gpe = GPE-Nummer, *zustand = tiefster Schlafzustand, aus dem das Geraet wecken kann */
static inline int prw_fuer_pci(const uint8_t* aml, uint32_t len, uint32_t adr, uint32_t* gpe, uint32_t* zustand) {
    const uint8_t* ende = aml + len;
    for (const uint8_t* p = aml; p + 8 < ende; p++) {
        if (p[0] != 0x5B || p[1] != 0x82) continue;
        uint32_t l; int b;
        if (!prw_pkglen(p + 2, ende, &l, &b) || l < 6) continue;
        const uint8_t* start = p + 2 + b + 4;
        const uint8_t* e = p + 2 + l; if (e > ende) e = ende;
        if (start >= e) continue;
        if (prw_im_geraet(start, e, adr, gpe, zustand)) return 1;
    }
    return 0;
}

#endif
