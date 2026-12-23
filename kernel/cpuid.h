/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
#ifndef CPUID_H
#define CPUID_H

#include <stdint.h>

/*
 * Prozessor abfragen
 *
 * CPUID verrät nicht nur Hersteller und Modell, sondern auch, ob
 * das System virtualisiert läuft — und worin. Praktisch beim
 * Testen: Das System sagt selbst, ob es gerade in QEMU, in
 * VirtualBox oder auf echter Hardware steckt.
 */

/* Umgebung, in der wir laufen */
enum umgebung {
    UMG_ECHT = 0,       /* keine Virtualisierung erkannt */
    UMG_QEMU_TCG,       /* QEMU ohne Beschleunigung */
    UMG_KVM,            /* QEMU mit KVM */
    UMG_VIRTUALBOX,
    UMG_VMWARE,
    UMG_HYPERV,
    UMG_XEN,
    UMG_UNBEKANNT       /* virtualisiert, aber Kennung unbekannt */
};

void cpuid_init(void);

/* Herstellername, z.B. "AuthenticAMD" oder "GenuineIntel" */
const char* cpuid_hersteller(void);

/* Modellbezeichnung, z.B. "AMD Ryzen 7 9800X3D".
 * Leer, wenn der Prozessor sie nicht liefert. */
const char* cpuid_modell(void);

/* Umgebung als Aufzählung und als Text */
enum umgebung cpuid_umgebung(void);
const char*   cpuid_umgebung_text(void);

/* Rohe Kennung des Hypervisors (12 Zeichen), leer wenn keiner */
const char* cpuid_hypervisor_kennung(void);

/* Anzahl logischer Prozessoren, die CPUID meldet.
 * 0 = keine Angabe. Achtung: Das ist die Angabe der CPU, nicht
 * die Zahl der Kerne, die dieses System tatsächlich nutzt —
 * Win95OS läuft bisher auf einem einzigen. */
uint32_t cpuid_kerne(void);

/* Unterstützte Befehlssätze als Text, z.B. "SSE2 AVX RDRAND" */
const char* cpuid_features(void);

/* Umgebungserkennung mit der ACPI-Herstellerkennung nachschärfen.
 * Nach acpi_init() aufrufen — CPUID allein erkennt VirtualBox
 * nicht, weil dort das Hypervisor-Bit standardmäßig fehlt. */
void cpuid_umgebung_verfeinern(const char* acpi_oem);

/* Einzelne Merkmale, die woanders gebraucht werden */
int cpuid_hat_rdrand(void);   /* für TLS in Phase 11 */

/* Liest einen echten 64-Bit-Hardware-Zufallswert — nur aufrufen,
 * wenn cpuid_hat_rdrand() zuvor 1 ergab. Gibt 0 zurueck, wenn RDRAND
 * (selten) gerade "kein Wert bereit" meldet, auch nach mehreren
 * Versuchen (siehe cpuid.c). */
int cpuid_rdrand64(uint64_t* out);
int cpuid_hat_nx(void);
int cpuid_hat_apic(void);

#endif /* CPUID_H */
