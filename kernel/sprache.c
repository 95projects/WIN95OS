/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
#include "sprache.h"
#include "sprache_tab.h"
#include "config.h"
#include "string.h"
#include "serial.h"
#include "vfs.h"

#define SPRACHE_PFAD "C:\\WIN95OS\\SYSTEM\\SPRACHE.CFG"
#define SPRACHE_PFAD_ALT "C:\\SYSTEM\\SPRACHE.CFG"   /* bis 23.10.2026 */

/* Standardsprache: English (International). Eine gespeicherte Wahl (SPRACHE.CFG) hat Vorrang, auch "DE". */
static int g_en = 1;

int sprache_englisch(void) { return g_en; }
void sprache_setzen(int englisch) { g_en = englisch ? 1 : 0; }

/* Fehlende Eintraege einmalig auf COM1 melden (nur Entwicklung, nicht sichtbar). */
static uint32_t gemeldet[256];     /* Bitfeld (8192 Bits): einmal gemeldet = nie wieder (kein Verdraengen) */
static uint32_t gemeldet_gesamt;
static void fehlt_melden(const char* t) {
    /* Jede Zeile kostet auf echter Hardware Millisekunden (serielle Ausgabe) und wird beim Zeichnen sehr oft
     * aufgerufen: nur wenige, einmalige Meldungen; Texte mit Ziffern sind veraenderlich und werden nie gemeldet. */
    if (gemeldet_gesamt >= 64) return;
    if (!t[0] || !t[1] || !t[2]) return;
    int buch = 0;
    for (const char* p = t; *p; p++) {
        if ((*p >= 'A' && *p <= 'Z') || (*p >= 'a' && *p <= 'z')) buch++;
        else if (*p >= '0' && *p <= '9') return;
    }
    if (buch < 3) return;
    uint32_t h = 2166136261u;
    for (const char* p = t; *p; p++) h = (h ^ (uint8_t)*p) * 16777619u;
    uint32_t bit = h & 8191;
    if (gemeldet[bit >> 5] & (1u << (bit & 31))) return;
    gemeldet[bit >> 5] |= 1u << (bit & 31);
    gemeldet_gesamt++;
    serial_debug_print("[sprache] fehlt: ");
    serial_debug_print(t);
    serial_debug_print("\n");
}

/* Zusammengesetzte Texte ("Punkte: " + Zahl, Zahl + " Termine"): Schluessel, die auf ':' oder Leerzeichen enden,
 * gelten als Vorsatz, Schluessel mit fuehrendem Leerzeichen als Nachsatz; der veraenderliche Teil bleibt unveraendert. */
#define SPR_PUFFER 8
#define SPR_PUFFER_LEN 200
static char g_puffer[SPR_PUFFER][SPR_PUFFER_LEN];
static uint32_t g_puffer_idx;
static short g_vor[600], g_nach[600];
static int g_vor_n = -1, g_nach_n;

static int sp_len(const char* s) { int n = 0; while (s[n]) n++; return n; }

static void praefix_init(void) {
    g_vor_n = 0; g_nach_n = 0;
    for (int i = 0; i < sprache_tab_anzahl; i++) {
        const char* k = sprache_tab[i].de;
        int n = sp_len(k);
        if (n >= 4 && (k[n - 1] == ':' || k[n - 1] == ' ') && g_vor_n < 600) g_vor[g_vor_n++] = (short)i;
        if (n >= 4 && k[0] == ' ' && g_nach_n < 600) g_nach[g_nach_n++] = (short)i;
    }
}

static const char* zusammengesetzt(const char* de) {
    if (g_vor_n < 0) praefix_init();
    int dl = sp_len(de);
    /* Nov 2026: Vorsatz UND Nachsatz zugleich ("Neue Bezeichnung: " + Name + ". Nicht rueckgaengig ..."),
     * jeweils der laengste passende; sie duerfen sich nicht ueberlappen. */
    const struct sprache_eintrag* vor = 0; int vl = 0;
    for (int j = 0; j < g_vor_n; j++) {
        const struct sprache_eintrag* e = &sprache_tab[g_vor[j]];
        int kl = sp_len(e->de);
        if (kl >= dl || kl <= vl) continue;
        int ok = 1;
        for (int c = 0; c < kl; c++) if (de[c] != e->de[c]) { ok = 0; break; }
        if (ok) { vor = e; vl = kl; }
    }
    const struct sprache_eintrag* nach = 0; int nl = 0;
    for (int j = 0; j < g_nach_n; j++) {
        const struct sprache_eintrag* e = &sprache_tab[g_nach[j]];
        int kl = sp_len(e->de);
        if (kl >= dl || kl <= nl || kl + vl > dl) continue;
        int ok = 1;
        for (int c = 0; c < kl; c++) if (de[dl - kl + c] != e->de[c]) { ok = 0; break; }
        if (ok) { nach = e; nl = kl; }
    }
    if (!vor && !nach) return 0;
    char* out = g_puffer[__atomic_fetch_add(&g_puffer_idx, 1, __ATOMIC_RELAXED) % SPR_PUFFER];
    int p = 0;
    if (vor) for (const char* q = vor->en; *q && p < SPR_PUFFER_LEN - 1; q++) out[p++] = *q;
    for (int c = vl; c < dl - nl && p < SPR_PUFFER_LEN - 1; c++) out[p++] = de[c];
    if (nach) for (const char* q = nach->en; *q && p < SPR_PUFFER_LEN - 1; q++) out[p++] = *q;
    out[p] = 0;
    return out;
}

const char* tr(const char* de) {
    if (!g_en || !de || !de[0]) return de;
    int lo = 0, hi = sprache_tab_anzahl - 1;
    while (lo <= hi) {
        int mid = (lo + hi) / 2;
        int c = strcmp(de, sprache_tab[mid].de);
        if (c == 0) return sprache_tab[mid].en;
        if (c < 0) hi = mid - 1; else lo = mid + 1;
    }
    const char* z = zusammengesetzt(de);
    if (z) return z;
    fehlt_melden(de);
    return de;
}

void sprache_laden(void) {
    struct config_datei cfg;
    if (config_laden_verlegt(SPRACHE_PFAD, SPRACHE_PFAD_ALT, &cfg) != 0) return;
    const char* w = config_wert(&cfg, "SPRACHE");
    if (w && w[0] == 'E' && w[1] == 'N') g_en = 1;
    else if (w && w[0] == 'D' && w[1] == 'E') g_en = 0;
}

int sprache_speichern(void) {
    struct config_datei cfg;
    config_laden_verlegt(SPRACHE_PFAD, SPRACHE_PFAD_ALT, &cfg);
    config_setzen(&cfg, "SPRACHE", g_en ? "EN" : "DE");
    return config_speichern_verlegt(SPRACHE_PFAD, SPRACHE_PFAD_ALT, &cfg);
}

const char* tr_schwach(const char* de) { return tr(de); }
