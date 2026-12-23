/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
#ifndef CPU_LEISTUNG_H
#define CPU_LEISTUNG_H

/*
 * Win95OS - Prozessortakt (Nov 2026)
 *
 * Bisher lief der Prozessor mit dem, was die Firmware eingestellt hatte.
 * Ohne Betriebssystem-Steuerung bleiben viele Rechner dabei auf dem
 * Grundtakt oder im "Firmware-Notmodus" stehen. Hier wird dieselbe
 * Schnittstelle benutzt, die auch Linux (amd-pstate, intel_pstate) und
 * Windows ("Energiesparplan / Prozessorenergieverwaltung") verwenden:
 *
 *   AMD (Zen 2 und neuer):  CPPC  - MSR 0xC00102B1 an, 0xC00102B3 Wunsch
 *   Intel (ab Skylake):     HWP   - MSR 0x770 an, 0x774 Wunsch
 *   Intel aelter:           IA32_PERF_CTL 0x199 (hoechste Stufe ohne Turbo / mit Turbo)
 *   AMD aelter:             P-State-Register 0xC0010062
 *
 * Bei CPPC und HWP waehlt der Prozessor den Takt selbst (bis zum Boost);
 * das Betriebssystem setzt nur Grenzen und die "Energy Performance
 * Preference" (EPP). Die drei Stufen:
 *   Hoechstleistung  EPP 0x00   Ausbalanciert  EPP 0x80   Energiesparen  EPP 0xC0
 *
 * Jeder Kern hat eigene MSRs: der Startkern stellt beim Start ein, die
 * weiteren Kerne beim Hochfahren und danach in ihrer Leerlaufschleife,
 * sobald sich die Stufe geaendert hat (Generationszaehler). Nach dem
 * Ruhezustand (S3) setzt jeder Kern die Werte neu.
 *
 * In einer virtuellen Maschine (Hypervisor-Bit) wird nichts geschrieben.
 */

enum cpu_stufe { CPU_HOECHST = 0, CPU_AUSGEWOGEN = 1, CPU_SPAREN = 2 };

enum cpu_leistung_art {
    CPUL_KEINE = 0,      /* nichts steuerbar (oder VM) */
    CPUL_AMD_CPPC,
    CPUL_INTEL_HWP,
    CPUL_INTEL_PERFCTL,
    CPUL_AMD_PSTATE,
};

/* Auf jedem Kern einmal beim Start (BSP: nach fpu_kern_init, AP: ebenso)
 * und nach dem Aufwachen aus S3. Der erste Aufruf erkennt die Art. */
void cpu_leistung_kern_init(void);

/* Stufe fuer alle Kerne setzen (BSP wendet sofort an, APs beim naechsten Leerlauf). */
void cpu_leistung_stufe_setzen(enum cpu_stufe s);
enum cpu_stufe cpu_leistung_stufe(void);

/* Auf einem AP aus der Leerlaufschleife: neue Stufe uebernehmen, falls geaendert. */
void cpu_leistung_kern_pruefen(void);

enum cpu_leistung_art cpu_leistung_art(void);
int cpu_leistung_steuerbar(void);
const char* cpu_leistung_art_text(void);        /* z.B. "AMD CPPC (Boost bis Stufe 255)" */
const char* cpu_leistung_stufe_text(enum cpu_stufe s);
/* Zeile fuer Details/Hardware.log, z.B. "Takt: CPPC, Grenzen 18..255, Wunsch EPP 0x80, Kerne 16/16" */
void cpu_leistung_details(char* aus, int max);

#endif
