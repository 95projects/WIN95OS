/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
#include <stdint.h>
#include "cpu_leistung.h"
#include "cpuid.h"
#include "apic.h"
#include "serial.h"

/* Siehe cpu_leistung.h. Nur MSRs anfassen, die CPUID zusagt. */

static void cpuid_(uint32_t leaf, uint32_t sub, uint32_t* a, uint32_t* b, uint32_t* c, uint32_t* d) {
    __asm__ volatile("cpuid" : "=a"(*a), "=b"(*b), "=c"(*c), "=d"(*d) : "a"(leaf), "c"(sub));
}
static uint64_t rdmsr_(uint32_t m) {
    uint32_t lo, hi;
    __asm__ volatile("rdmsr" : "=a"(lo), "=d"(hi) : "c"(m));
    return ((uint64_t)hi << 32) | lo;
}
static void wrmsr_(uint32_t m, uint64_t v) {
    __asm__ volatile("wrmsr" : : "c"(m), "a"((uint32_t)v), "d"((uint32_t)(v >> 32)));
}

static int g_erkannt = 0;
static enum cpu_leistung_art g_art = CPUL_KEINE;
static const char* g_grund = "noch nicht geprueft";
static int g_hat_epp = 0;          /* HWP: EPP-Feld vorhanden */
static int g_hat_epb = 0;          /* Intel: ENERGY_PERF_BIAS (0x1B0) */
/* Faehigkeiten (vom Startkern gelesen, gelten fuer alle Kerne als Rahmen) */
static uint32_t g_hoechst, g_nenn, g_effizient, g_niedrigst;

static volatile int g_stufe = CPU_AUSGEWOGEN;
static volatile uint32_t g_generation = 1;
/* angewandte Generation je Local-APIC-ID (0 = Kern nie gesehen) */
static volatile uint32_t g_kern_gen[256];

static int ist_amd(uint32_t b, uint32_t c, uint32_t d) { return b == 0x68747541u && d == 0x69746e65u && c == 0x444d4163u; }
static int ist_intel(uint32_t b, uint32_t c, uint32_t d) { return b == 0x756e6547u && d == 0x49656e69u && c == 0x6c65746eu; }

static void erkennen(void) {
    g_erkannt = 1;
    uint32_t a, b, c, d;
    cpuid_(0, 0, &a, &b, &c, &d);
    uint32_t max_leaf = a;
    int amd = ist_amd(b, c, d), intel = ist_intel(b, c, d);
    cpuid_(1, 0, &a, &b, &c, &d);
    uint32_t c1 = c;
    if ((c1 & (1u << 31)) || cpuid_umgebung() != UMG_ECHT) { g_grund = "virtuelle Maschine: Takt regelt der Gastgeber"; return; }
    uint32_t fam = (a >> 8) & 0xF, mod = (a >> 4) & 0xF;
    if (fam == 0xF) fam += (a >> 20) & 0xFF;
    if (fam == 0xF || fam == 6) mod |= ((a >> 16) & 0xF) << 4;
    cpuid_(0x80000000u, 0, &a, &b, &c, &d);
    uint32_t max_ext = a;

    if (amd) {
        if (max_ext >= 0x80000008u) {
            cpuid_(0x80000008u, 0, &a, &b, &c, &d);
            if (b & (1u << 27)) {
                uint64_t cap = rdmsr_(0xC00102B0u);
                g_hoechst   = (uint32_t)(cap >> 24) & 0xFF;
                g_nenn      = (uint32_t)(cap >> 16) & 0xFF;
                g_effizient = (uint32_t)(cap >> 8) & 0xFF;   /* lowest nonlinear */
                g_niedrigst = (uint32_t)cap & 0xFF;
                if (g_hoechst && g_niedrigst <= g_hoechst) { g_art = CPUL_AMD_CPPC; g_grund = "AMD CPPC"; return; }
            }
        }
        if (max_ext >= 0x80000007u && fam >= 0x10) {
            cpuid_(0x80000007u, 0, &a, &b, &c, &d);
            if (d & (1u << 7)) {
                uint64_t lim = rdmsr_(0xC0010061u);
                g_niedrigst = (uint32_t)(lim >> 4) & 7;       /* PstateMaxVal: langsamster Zustand */
                g_hoechst   = (uint32_t)lim & 7;              /* CurPstateLimit: schnellster erlaubter */
                if (g_niedrigst >= g_hoechst) { g_art = CPUL_AMD_PSTATE; g_grund = "AMD P-States"; return; }
            }
        }
        g_grund = "AMD: keine Taktschnittstelle gemeldet";
        return;
    }
    if (intel) {
        if (max_leaf >= 6) {
            cpuid_(6, 0, &a, &b, &c, &d);
            g_hat_epb = (c >> 3) & 1;
            if (a & (1u << 7)) {
                g_hat_epp = (a >> 10) & 1;
                wrmsr_(0x770, 1);   /* HWP an (bleibt bis zum Reset an, wie bei Linux/Windows) */
                uint64_t cap = rdmsr_(0x771);
                g_hoechst   = (uint32_t)cap & 0xFF;
                g_nenn      = (uint32_t)(cap >> 8) & 0xFF;    /* garantiert */
                g_effizient = (uint32_t)(cap >> 16) & 0xFF;
                g_niedrigst = (uint32_t)(cap >> 24) & 0xFF;
                if (g_hoechst) { g_art = CPUL_INTEL_HWP; g_grund = "Intel HWP (Speed Shift)"; return; }
            }
        }
        /* aelter: Enhanced SpeedStep, ab Sandy Bridge mit PLATFORM_INFO */
        /* nur Core-Modelle mit bekanntem PLATFORM_INFO/TURBO_RATIO_LIMIT (Sandy Bridge .. Comet Lake) */
        static const uint8_t core_modelle[] = { 0x2A, 0x2D, 0x3A, 0x3E, 0x3C, 0x3F, 0x45, 0x46, 0x3D, 0x47, 0x4F, 0x56,
                                                0x4E, 0x5E, 0x55, 0x8E, 0x9E, 0xA5, 0xA6 };
        int bekannt = 0;
        for (unsigned i = 0; i < sizeof core_modelle; i++) if (core_modelle[i] == mod) bekannt = 1;
        if (bekannt && (c1 & (1u << 7)) && fam == 6 && (rdmsr_(0x1A0) & (1u << 16))) {
            uint64_t pi = rdmsr_(0xCE);
            g_nenn      = (uint32_t)(pi >> 8) & 0xFF;
            g_niedrigst = (uint32_t)(pi >> 40) & 0xFF;
            g_hoechst   = g_nenn;
            if (max_leaf >= 6) { cpuid_(6, 0, &a, &b, &c, &d); if (a & 2) { uint32_t t = (uint32_t)rdmsr_(0x1AD) & 0xFF; if (t > g_nenn) g_hoechst = t; } }
            if (g_nenn && g_niedrigst && g_niedrigst <= g_nenn) { g_art = CPUL_INTEL_PERFCTL; g_grund = "Intel SpeedStep"; return; }
        }
        g_grund = "Intel: keine Taktschnittstelle gemeldet";
        return;
    }
    g_grund = "unbekannter Prozessorhersteller";
}

/* Werte fuer die aktuelle Stufe auf DIESEM Kern schreiben. */
static void anwenden(void) {
    int s = g_stufe;
    switch (g_art) {
    case CPUL_AMD_CPPC: {
        static const uint32_t epp[3] = { 0x00, 0x80, 0xC0 };
        /* Grenzen dieses Kerns (Kerne koennen verschieden hoch boosten) */
        uint64_t cap = rdmsr_(0xC00102B0u);
        uint32_t g_hoechst = (uint32_t)(cap >> 24) & 0xFF, g_nenn = (uint32_t)(cap >> 16) & 0xFF;
        uint32_t g_effizient = (uint32_t)(cap >> 8) & 0xFF, g_niedrigst = (uint32_t)cap & 0xFF;
        if (!g_hoechst) break;
        uint32_t lo = s == CPU_HOECHST ? (g_nenn ? g_nenn : g_effizient) : s == CPU_AUSGEWOGEN ? g_effizient : g_niedrigst;
        uint32_t hi = s == CPU_SPAREN && g_nenn ? g_nenn : g_hoechst;   /* Energiesparen: ohne Boost */
        if (lo > hi) lo = hi;
        wrmsr_(0xC00102B1u, 1);   /* CPPC an (pro Kern) */
        wrmsr_(0xC00102B3u, (uint64_t)hi | ((uint64_t)lo << 8) | (0ull << 16) | ((uint64_t)epp[s] << 24));
        break;
    }
    case CPUL_INTEL_HWP: {
        static const uint32_t epp[3] = { 0x00, 0x80, 0xC0 };
        static const uint32_t epb[3] = { 0, 6, 15 };
        wrmsr_(0x770, 1);
        /* Grenzen dieses Kerns (Hybrid-Prozessoren: P- und E-Kerne verschieden) */
        uint64_t cap = rdmsr_(0x771);
        uint32_t g_hoechst = (uint32_t)cap & 0xFF, g_nenn = (uint32_t)(cap >> 8) & 0xFF;
        uint32_t g_effizient = (uint32_t)(cap >> 16) & 0xFF, g_niedrigst = (uint32_t)(cap >> 24) & 0xFF;
        if (!g_hoechst) break;
        uint32_t lo = s == CPU_HOECHST ? g_nenn : s == CPU_AUSGEWOGEN ? g_effizient : g_niedrigst;
        uint32_t hi = s == CPU_SPAREN && g_nenn ? g_nenn : g_hoechst;
        if (lo > hi) lo = hi;
        uint64_t r = (uint64_t)lo | ((uint64_t)hi << 8);
        if (g_hat_epp) r |= (uint64_t)epp[s] << 24;
        wrmsr_(0x774, r);
        if (!g_hat_epp && g_hat_epb) wrmsr_(0x1B0, epb[s]);
        break;
    }
    case CPUL_INTEL_PERFCTL: {
        uint32_t ratio = s == CPU_HOECHST ? g_hoechst : s == CPU_AUSGEWOGEN ? g_nenn : g_niedrigst;
        if (g_hat_epb) { static const uint32_t epb[3] = { 0, 6, 15 }; wrmsr_(0x1B0, epb[s]); }
        wrmsr_(0x199, (uint64_t)ratio << 8);
        break;
    }
    case CPUL_AMD_PSTATE: {
        uint32_t p = s == CPU_HOECHST ? g_hoechst : s == CPU_AUSGEWOGEN ? (g_hoechst + 1 <= g_niedrigst ? g_hoechst + 1 : g_niedrigst) : g_niedrigst;
        wrmsr_(0xC0010062u, p);
        break;
    }
    default: break;
    }
}

void cpu_leistung_kern_init(void) {
    if (!g_erkannt) {
        erkennen();
        serial_debug_print("[takt] ");
        serial_debug_print(g_grund);
        serial_debug_print("\n");
    }
    uint32_t gen = g_generation;
    if (g_art != CPUL_KEINE) anwenden();
    g_kern_gen[apic_eigene_id()] = gen;
}

void cpu_leistung_kern_pruefen(void) {
    uint32_t gen = g_generation;
    uint8_t id = apic_eigene_id();
    if (g_kern_gen[id] == gen) return;
    if (g_art != CPUL_KEINE) anwenden();
    g_kern_gen[id] = gen;
}

void cpu_leistung_stufe_setzen(enum cpu_stufe s) {
    if ((int)s < 0 || s > CPU_SPAREN) s = CPU_AUSGEWOGEN;
    if (g_stufe == (int)s && g_kern_gen[apic_eigene_id()] == g_generation) return;
    g_stufe = (int)s;
    __atomic_add_fetch(&g_generation, 1, __ATOMIC_SEQ_CST);
    cpu_leistung_kern_pruefen();   /* dieser Kern sofort, die anderen im Leerlauf */
}

enum cpu_stufe cpu_leistung_stufe(void) { return (enum cpu_stufe)g_stufe; }
enum cpu_leistung_art cpu_leistung_art(void) { return g_art; }
int cpu_leistung_steuerbar(void) { return g_art != CPUL_KEINE; }

const char* cpu_leistung_stufe_text(enum cpu_stufe s) {
    return s == CPU_HOECHST ? "Hoechstleistung" : s == CPU_SPAREN ? "Energiesparen" : "Ausbalanciert";
}

const char* cpu_leistung_art_text(void) { return g_grund; }

static int t_an(char* b, int p, int max, const char* s) { while (*s && p < max - 1) b[p++] = *s++; b[p] = 0; return p; }
static int z_an(char* b, int p, int max, uint32_t v) {
    char t[12]; int n = 0;
    if (v == 0) t[n++] = '0';
    while (v > 0 && n < 11) { t[n++] = (char)('0' + v % 10); v /= 10; }
    while (n > 0 && p < max - 1) b[p++] = t[--n];
    b[p] = 0; return p;
}

void cpu_leistung_details(char* aus, int max) {
    int p = t_an(aus, 0, max, "Takt: ");
    p = t_an(aus, p, max, g_grund);
    if (g_art == CPUL_KEINE) return;
    uint32_t gen = g_generation, kerne = 0, aktuell = 0;
    for (int i = 0; i < 256; i++) if (g_kern_gen[i]) { kerne++; if (g_kern_gen[i] == gen) aktuell++; }
    if (g_art == CPUL_AMD_PSTATE) {
        p = t_an(aus, p, max, ", P"); p = z_an(aus, p, max, g_hoechst);
        p = t_an(aus, p, max, "..P"); p = z_an(aus, p, max, g_niedrigst);
    } else {
        p = t_an(aus, p, max, g_art == CPUL_INTEL_PERFCTL ? ", Multiplikator " : ", Stufen ");
        p = z_an(aus, p, max, g_niedrigst); p = t_an(aus, p, max, "..");
        p = z_an(aus, p, max, g_hoechst);
        if (g_nenn) { p = t_an(aus, p, max, " (Nenn "); p = z_an(aus, p, max, g_nenn); p = t_an(aus, p, max, ")"); }
    }
    p = t_an(aus, p, max, ", "); p = t_an(aus, p, max, cpu_leistung_stufe_text((enum cpu_stufe)g_stufe));
    p = t_an(aus, p, max, ", Kerne "); p = z_an(aus, p, max, aktuell);
    p = t_an(aus, p, max, "/"); z_an(aus, p, max, kerne);
}
