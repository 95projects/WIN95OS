/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
#include "monitore.h"

static struct monitor g_mon[MAX_MONITORS];
static struct monitor g_orig[MAX_MONITORS];   /* Reihenfolge des Bootloaders (feste Nummern) */
static int g_zahl = 1;
static int g_haupt = 0;                         /* Nummer (Bootloader-Reihenfolge) des Bildschirms an Platz 0 */
static int g_slot_phys[MAX_MONITORS];           /* Platz -> Nummer in der Bootloader-Reihenfolge */

/* Bildschirm i anlegen. Erste Anordnung: Hauptbildschirm links (0,0), die weiteren nebeneinander rechts davon,
 * Oberkanten bei y = 0 (die Systemsteuerung kann das spaeter aendern). */
void monitore_init(const struct boot_info* b) {
    g_zahl = 0;
    /* Ein alter Bootloader kennt die Felder monitor_count/monitors nicht: sie liegen dann hinter der kleineren Struktur
     * und enthalten Zufallswerte. Sie gelten nur, wenn Bildschirm 0 genau zum Hauptframebuffer (b->fb) passt. */
    if (b && b->monitor_count >= 1 && b->monitor_count <= MAX_MONITORS &&
        b->monitors[0].base_addr == b->fb.base_addr && b->monitors[0].width == b->fb.width &&
        b->monitors[0].height == b->fb.height) {
        int32_t x = 0;
        for (uint32_t i = 0; i < b->monitor_count && i < MAX_MONITORS; i++) {
            const struct monitor_info* m = &b->monitors[i];
            if (m->width < 640 || m->height < 480 || !m->base_addr) continue;
            /* Bildschirme mit anderer Byte-Reihenfolge als der Hauptbildschirm werden nicht benutzt
             * (ein gemeinsamer Zeichenpuffer hat nur eine Farbreihenfolge) */
            if (g_zahl > 0 && m->pixel_format != b->monitors[0].pixel_format) continue;
            g_mon[g_zahl].base   = m->base_addr;
            g_mon[g_zahl].breite = m->width;
            g_mon[g_zahl].hoehe  = m->height;
            g_mon[g_zahl].pitch  = m->pitch;
            g_mon[g_zahl].x = x; g_mon[g_zahl].y = 0;
            x += (int32_t)m->width;
            g_zahl++;
        }
    }
    for (int i = 0; i < g_zahl; i++) { g_orig[i] = g_mon[i]; g_slot_phys[i] = i; }
    if (g_zahl == 0) {                                    /* alter Bootloader: nur der eine Bildschirm aus fb */
        g_mon[0].base = b ? b->fb.base_addr : 0; g_mon[0].breite = b ? b->fb.width : 0;
        g_mon[0].hoehe = b ? b->fb.height : 0;   g_mon[0].pitch = b ? b->fb.pitch : 0;
        g_mon[0].x = g_mon[0].y = 0;
        g_zahl = 1;
        g_orig[0] = g_mon[0]; g_slot_phys[0] = 0;
    }
    g_haupt = 0;
}

int monitore_zahl(void) { return g_zahl; }
const struct monitor* monitor_hole(int i) { return (i >= 0 && i < g_zahl) ? &g_mon[i] : &g_mon[0]; }

void monitore_flaeche(uint32_t* w, uint32_t* h) {
    int32_t rechts = 0, unten = 0;
    for (int i = 0; i < g_zahl; i++) {
        int32_t r = g_mon[i].x + (int32_t)g_mon[i].breite, u = g_mon[i].y + (int32_t)g_mon[i].hoehe;
        if (r > rechts) rechts = r;
        if (u > unten) unten = u;
    }
    if (w) *w = (uint32_t)rechts;
    if (h) *h = (uint32_t)unten;
}

int monitor_an_punkt(int32_t x, int32_t y) {
    for (int i = 0; i < g_zahl; i++)
        if (x >= g_mon[i].x && y >= g_mon[i].y && x < g_mon[i].x + (int32_t)g_mon[i].breite && y < g_mon[i].y + (int32_t)g_mon[i].hoehe)
            return i;
    return -1;
}

/* Abstand (zum Quadrat) des Punktes zum Rechteck des Bildschirms i */
static int64_t abstand2(int i, int32_t x, int32_t y) {
    int32_t l = g_mon[i].x, o = g_mon[i].y, r = l + (int32_t)g_mon[i].breite - 1, u = o + (int32_t)g_mon[i].hoehe - 1;
    int64_t dx = x < l ? l - x : (x > r ? x - r : 0), dy = y < o ? o - y : (y > u ? y - u : 0);
    return dx * dx + dy * dy;
}

int monitor_naechster(int32_t x, int32_t y) {
    int best = 0; int64_t bd = abstand2(0, x, y);
    for (int i = 1; i < g_zahl; i++) { int64_t d = abstand2(i, x, y); if (d < bd) { bd = d; best = i; } }
    return best;
}

void monitor_punkt_klammern(int32_t* x, int32_t* y) {
    int i = monitor_naechster(*x, *y);
    int32_t l = g_mon[i].x, o = g_mon[i].y, r = l + (int32_t)g_mon[i].breite - 1, u = o + (int32_t)g_mon[i].hoehe - 1;
    if (*x < l) *x = l; else if (*x > r) *x = r;
    if (*y < o) *y = o; else if (*y > u) *y = u;
}

/* Hauptbildschirm waehlen: der Bildschirm mit der Nummer phys (Bootloader-Reihenfolge) kommt an Platz 0 bei (0,0), die
 * anderen folgen in ihrer alten Reihenfolge rechts daneben. 0 = ok, -1 = es gibt keinen solchen Bildschirm. */
int monitore_haupt_setzen(int phys) {
    if (phys < 0 || phys >= g_zahl) return -1;
    int32_t x = 0; int k = 0;
    g_mon[k] = g_orig[phys]; g_mon[k].x = 0; g_mon[k].y = 0; g_slot_phys[k] = phys; x += (int32_t)g_mon[k].breite; k++;
    for (int i = 0; i < g_zahl; i++) {
        if (i == phys) continue;
        g_mon[k] = g_orig[i]; g_mon[k].x = x; g_mon[k].y = 0; g_slot_phys[k] = i; x += (int32_t)g_mon[k].breite; k++;
    }
    g_haupt = phys;
    return 0;
}
int monitore_haupt_lesen(void) { return g_haupt; }
int monitor_platz_nummer(int platz) { return (platz >= 0 && platz < g_zahl) ? g_slot_phys[platz] : 0; }
