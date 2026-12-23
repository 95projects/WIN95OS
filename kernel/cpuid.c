/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
#include "cpuid.h"
#include "string.h"

/*
 * Prozessor abfragen. Siehe cpuid.h für die Begründung.
 */

static char hersteller[16];
static char modell[64];
static char hv_kennung[16];
static char features[80];
static enum umgebung umg = UMG_ECHT;
static uint32_t kerne = 0;

static int f_rdrand = 0;
static int f_nx     = 0;
static int f_apic   = 0;

static inline void cpuid_ruf(uint32_t blatt, uint32_t unterblatt,
                             uint32_t* a, uint32_t* b,
                             uint32_t* c, uint32_t* d) {
    __asm__ volatile("cpuid"
                     : "=a"(*a), "=b"(*b), "=c"(*c), "=d"(*d)
                     : "a"(blatt), "c"(unterblatt));
}

/* Vier Bytes eines Registers in einen Puffer schreiben */
static void reg_an(char* ziel, uint32_t wert) {
    ziel[0] = (char)( wert        & 0xFF);
    ziel[1] = (char)((wert >>  8) & 0xFF);
    ziel[2] = (char)((wert >> 16) & 0xFF);
    ziel[3] = (char)((wert >> 24) & 0xFF);
}

static int text_gleich(const char* a, const char* b, int laenge) {
    for (int i = 0; i < laenge; i++) {
        if (a[i] != b[i]) return 0;
    }
    return 1;
}

static int text_an(char* ziel, int pos, const char* was, int max) {
    while (*was && pos < max - 1) ziel[pos++] = *was++;
    ziel[pos] = 0;
    return pos;
}

void cpuid_init(void) {
    uint32_t a, b, c, d;

    hersteller[0] = 0;
    modell[0]     = 0;
    hv_kennung[0] = 0;
    features[0]   = 0;

    /* ── Blatt 0: Herstellername ── */
    cpuid_ruf(0, 0, &a, &b, &c, &d);
    uint32_t hoechstes_blatt = a;

    reg_an(hersteller + 0, b);
    reg_an(hersteller + 4, d);
    reg_an(hersteller + 8, c);
    hersteller[12] = 0;

    /* ── Blatt 1: Merkmale ── */
    if (hoechstes_blatt >= 1) {
        cpuid_ruf(1, 0, &a, &b, &c, &d);

        f_apic   = (d & (1u << 9))  ? 1 : 0;
        f_rdrand = (c & (1u << 30)) ? 1 : 0;

        /* Logische Prozessoren: EBX Bits 16-23 */
        kerne = (b >> 16) & 0xFF;

        /* Hypervisor-Bit: ECX Bit 31.
         * Echte Prozessoren setzen es nie — es ist ausdruecklich
         * dafuer reserviert, dass eine Virtualisierung sich zu
         * erkennen gibt. */
        int virtualisiert = (c & (1u << 31)) ? 1 : 0;

        /* Merkmale als Text sammeln */
        int p = 0;
        if (d & (1u << 25)) p = text_an(features, p, "SSE ", sizeof(features));
        if (d & (1u << 26)) p = text_an(features, p, "SSE2 ", sizeof(features));
        if (c & (1u << 0))  p = text_an(features, p, "SSE3 ", sizeof(features));
        if (c & (1u << 19)) p = text_an(features, p, "SSE4.1 ", sizeof(features));
        if (c & (1u << 20)) p = text_an(features, p, "SSE4.2 ", sizeof(features));
        if (c & (1u << 28)) p = text_an(features, p, "AVX ", sizeof(features));
        if (f_rdrand)       p = text_an(features, p, "RDRAND ", sizeof(features));

        /* ── Umgebung bestimmen ── */
        if (virtualisiert) {
            umg = UMG_UNBEKANNT;

            /* Blatt 0x40000000 liefert die Kennung */
            cpuid_ruf(0x40000000, 0, &a, &b, &c, &d);
            reg_an(hv_kennung + 0, b);
            reg_an(hv_kennung + 4, c);
            reg_an(hv_kennung + 8, d);
            hv_kennung[12] = 0;

            if      (text_gleich(hv_kennung, "TCGTCGTCGTCG", 12)) umg = UMG_QEMU_TCG;
            else if (text_gleich(hv_kennung, "KVMKVMKVM",     9)) umg = UMG_KVM;
            else if (text_gleich(hv_kennung, "VBoxVBoxVBox", 12)) umg = UMG_VIRTUALBOX;
            else if (text_gleich(hv_kennung, "VMwareVMware", 12)) umg = UMG_VMWARE;
            else if (text_gleich(hv_kennung, "Microsoft Hv", 12)) umg = UMG_HYPERV;
            else if (text_gleich(hv_kennung, "XenVMMXenVMM", 12)) umg = UMG_XEN;
        } else {
            umg = UMG_ECHT;
        }
    }

    /* ── Erweiterte Blaetter: NX-Bit und Modellname ── */
    cpuid_ruf(0x80000000, 0, &a, &b, &c, &d);
    uint32_t hoechstes_erw = a;

    if (hoechstes_erw >= 0x80000001) {
        cpuid_ruf(0x80000001, 0, &a, &b, &c, &d);
        f_nx = (d & (1u << 20)) ? 1 : 0;
        if (f_nx) {
            int p = 0;
            while (features[p]) p++;
            text_an(features, p, "NX", sizeof(features));
        }
    }

    /* Modellname steht in drei Bloecken zu je 16 Zeichen */
    if (hoechstes_erw >= 0x80000004) {
        int p = 0;
        for (uint32_t blatt = 0x80000002; blatt <= 0x80000004; blatt++) {
            cpuid_ruf(blatt, 0, &a, &b, &c, &d);
            reg_an(modell + p, a); p += 4;
            reg_an(modell + p, b); p += 4;
            reg_an(modell + p, c); p += 4;
            reg_an(modell + p, d); p += 4;
        }
        modell[48] = 0;

        /* Fuehrende Leerzeichen entfernen — Intel fuellt damit auf */
        int start = 0;
        while (modell[start] == ' ') start++;
        if (start > 0) {
            int i = 0;
            while (modell[start + i]) { modell[i] = modell[start + i]; i++; }
            modell[i] = 0;
        }
    }
}

const char* cpuid_hersteller(void) { return hersteller; }
const char* cpuid_modell(void)     { return modell; }
const char* cpuid_features(void)   { return features; }
const char* cpuid_hypervisor_kennung(void) { return hv_kennung; }
enum umgebung cpuid_umgebung(void) { return umg; }
uint32_t cpuid_kerne(void)         { return kerne; }

int cpuid_hat_rdrand(void) { return f_rdrand; }

/* RDRAND auslesen — ehemals lokal (static) in konten.c, jetzt hier,
 * weil Phase 11 (TLS) denselben Baustein braucht (siehe
 * kernel/mbedtls_anbindung.c) und ein Zufallszahlen-Ausleser klar
 * neben die Erkennung gehoert, nicht in ein Konten-spezifisches
 * Modul. Unveraendert uebernommen (Wiederholungsversuche laut
 * Intel-Doku, siehe dort). */
int cpuid_rdrand64(uint64_t* out) {
    uint8_t ok;
    for (int versuch = 0; versuch < 10; versuch++) {
        __asm__ volatile(
            "rdrand %0\n\t"
            "setc %1"
            : "=r"(*out), "=qm"(ok)
        );
        if (ok) return 1;
    }
    return 0;
}
int cpuid_hat_nx(void)     { return f_nx; }
int cpuid_hat_apic(void)   { return f_apic; }

const char* cpuid_umgebung_text(void) {
    switch (umg) {
        case UMG_ECHT:       return "Echte Hardware";
        case UMG_QEMU_TCG:   return "QEMU (ohne Beschleunigung)";
        case UMG_KVM:        return "QEMU mit KVM";
        case UMG_VIRTUALBOX: return "VirtualBox";
        case UMG_VMWARE:     return "VMware";
        case UMG_HYPERV:     return "Hyper-V";
        case UMG_XEN:        return "Xen";
        default:             return "Virtualisiert (unbekannt)";
    }
}


/*
 * Umgebungserkennung nachschärfen.
 *
 * CPUID allein reicht nicht: VirtualBox setzt das Hypervisor-Bit
 * nur, wenn in den VM-Einstellungen eine Paravirtualisierungs-
 * Schnittstelle gewählt ist — standardmäßig ist sie es nicht.
 * Ohne dieses Bit wirkt VirtualBox wie echte Hardware.
 *
 * Die ACPI-Tabellen tragen aber eine Herstellerkennung, und die
 * ist eindeutig: VirtualBox schreibt "VBOX", QEMU "BOCHS", echte
 * Boards den Namen ihres Herstellers.
 *
 * Wird nach acpi_init() aufgerufen — vorher gibt es die Kennung
 * noch nicht.
 */
void cpuid_umgebung_verfeinern(const char* acpi_oem) {
    if (!acpi_oem || !acpi_oem[0]) return;

    /* Hat CPUID schon etwas Genaues gemeldet, bleibt es dabei */
    if (umg != UMG_ECHT && umg != UMG_UNBEKANNT) return;

    if (text_gleich(acpi_oem, "VBOX", 4)) {
        umg = UMG_VIRTUALBOX;
        if (!hv_kennung[0]) {
            text_an(hv_kennung, 0, "VBOX (ACPI)", sizeof(hv_kennung));
        }
    } else if (text_gleich(acpi_oem, "BOCHS", 5)) {
        umg = UMG_QEMU_TCG;
        if (!hv_kennung[0]) {
            text_an(hv_kennung, 0, "BOCHS (ACPI)", sizeof(hv_kennung));
        }
    } else if (text_gleich(acpi_oem, "VMWARE", 6)) {
        umg = UMG_VMWARE;
    }
    /* Alles andere bleibt "echte Hardware" — dort steht der
     * Board-Hersteller, und der beweist nichts Gegenteiliges. */
}
