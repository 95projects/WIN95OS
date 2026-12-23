/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
#include "haenger.h"
#include "timer.h"
#include <stdint.h>
#include "smp_lock.h"

#define SCHWELLE_MS 200

static uint64_t letzte_ticks = 0;
static int      gestartet = 0;
static int      anzahl = 0;
static const char* ring_name[HAENGER_RING];
static unsigned    ring_ms[HAENGER_RING];
static int      ring_n = 0, ring_kopf = 0;
static const char* max_name = "";
static unsigned    max_ms_wert = 0;

/* ── Lastprofil der Hauptschleife ──────────────────────────────
 * Je Marke die TSC-Zeit, die seit der vorigen Marke verging (= Dauer der Funktion, die gerade fertig wurde). Alle 2 s wird ein
 * Schnappschuss gebildet: Durchlaeufe/s, aktive Zeit in Prozent und die fuenf groessten Posten in Mikrosekunden pro Sekunde.
 * Gedacht fuer "Kern 0 steht bei 97 %": zeigt auf echter Hardware, WELCHE Stufe der Schleife die Zeit braucht. */
#define PM 64
#define PM_TOP 5
static const char* pm_name[PM];
static unsigned long long pm_sum[PM];
static int pm_n = 0;
static unsigned long long pm_letzt = 0, pm_fenster = 0, pm_loops = 0, pm_gesamt = 0;
static unsigned pm_s_loops = 0, pm_s_aktiv = 0;
static const char* pm_s_name[PM_TOP];
static unsigned pm_s_us[PM_TOP];
static int pm_s_n = 0;
static volatile unsigned pm_nummer = 0;
unsigned haenger_profil_nummer(void) { return pm_nummer; }

int haenger_profil(unsigned* durchlaeufe_pro_s, unsigned* aktiv_prozent) {
    if (!pm_s_n && !pm_s_loops) return 0;
    if (durchlaeufe_pro_s) *durchlaeufe_pro_s = pm_s_loops;
    if (aktiv_prozent) *aktiv_prozent = pm_s_aktiv;
    return 1;
}
int haenger_profil_top(int i, const char** name, unsigned* us_pro_s) {
    if (i < 0 || i >= pm_s_n) return 0;
    *name = pm_s_name[i]; *us_pro_s = pm_s_us[i];
    return 1;
}

static void pm_schnappschuss(unsigned long long jetzt, unsigned long long us) {
    unsigned long long dauer_us = (jetzt - pm_fenster) / us;
    if (dauer_us == 0) return;
    pm_s_loops = (unsigned)(pm_loops * 1000000ULL / dauer_us);
    unsigned long long a = (pm_gesamt / us) * 100ULL / dauer_us;
    pm_s_aktiv = a > 100 ? 100 : (unsigned)a;
    pm_s_n = 0;
    for (int r = 0; r < PM_TOP; r++) {
        int b = -1; unsigned long long bs = 0;
        for (int i = 0; i < pm_n; i++) {
            int schon = 0;
            for (int q = 0; q < pm_s_n; q++) if (pm_s_name[q] == pm_name[i]) schon = 1;
            if (!schon && pm_sum[i] > bs) { bs = pm_sum[i]; b = i; }
        }
        if (b < 0) break;
        pm_s_name[pm_s_n] = pm_name[b];
        pm_s_us[pm_s_n] = (unsigned)((bs / us) * 1000000ULL / dauer_us);
        pm_s_n++;
    }
    for (int i = 0; i < pm_n; i++) pm_sum[i] = 0;
    pm_loops = 0; pm_gesamt = 0; pm_fenster = jetzt;
    pm_nummer++;
}

void haenger_schleife_beginn(void) {
    unsigned long long us = g_lock_stat.tsc_pro_us;
    if (us) {
        unsigned long long jetzt = smp_rdtsc();
        pm_letzt = jetzt;
        if (!pm_fenster) pm_fenster = jetzt;
        pm_loops++;
        if (jetzt - pm_fenster > 2000000ULL * us) pm_schnappschuss(jetzt, us);
    }
    letzte_ticks = timer_get_ticks();
    gestartet = 1;
}

const char* volatile g_haenger_letzte_marke = "";
void haenger_marke(const char* name) {
    g_haenger_letzte_marke = name;
    if (g_lock_stat.tsc_pro_us && pm_letzt) {
        unsigned long long j = smp_rdtsc(), d = j - pm_letzt;
        int f = -1;
        for (int i = 0; i < pm_n; i++) if (pm_name[i] == name) { f = i; break; }
        if (f < 0 && pm_n < PM) { f = pm_n++; pm_name[f] = name; pm_sum[f] = 0; }
        if (f >= 0) { pm_sum[f] += d; pm_gesamt += d; }
        pm_letzt = j;
    }
    uint64_t jetzt = timer_get_ticks();
    if (!gestartet) { letzte_ticks = jetzt; gestartet = 1; return; }
    uint64_t dt = jetzt - letzte_ticks;   /* 100 Hz -> je Tick 10 ms */
    letzte_ticks = jetzt;
    unsigned ms = (unsigned)(dt * 10);
    if (ms > max_ms_wert) { max_ms_wert = ms; max_name = name; }
    if (ms >= SCHWELLE_MS) {
        anzahl++;
        ring_name[ring_kopf] = name;
        ring_ms[ring_kopf] = ms;
        ring_kopf = (ring_kopf + 1) % HAENGER_RING;
        if (ring_n < HAENGER_RING) ring_n++;
    }
}

int haenger_anzahl(void) { return anzahl; }
int haenger_ring_anzahl(void) { return ring_n; }
const char* haenger_ring_name(int i) {
    if (i < 0 || i >= ring_n) return "";
    return ring_name[(ring_kopf - 1 - i + 2 * HAENGER_RING) % HAENGER_RING];
}
unsigned haenger_ring_ms(int i) {
    if (i < 0 || i >= ring_n) return 0;
    return ring_ms[(ring_kopf - 1 - i + 2 * HAENGER_RING) % HAENGER_RING];
}
const char* haenger_max_name(void) { return max_name; }
unsigned haenger_max_ms(void) { return max_ms_wert; }

void haenger_max_zuruecksetzen(void) { max_ms_wert = 0; max_name = 0; }
