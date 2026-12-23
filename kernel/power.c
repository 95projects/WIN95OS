/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
#include "hda.h"
#include "power.h"
#include "watchdog.h"
#include "io.h"
#include "aml.h"
#include "aml_exec.h"
#include "crc32.h"
#include "serial.h"
#include "../include/boot_info.h"

/*
 * Ausschalten und Neustarten
 *
 * Es gibt keinen einzelnen Weg, der ueberall funktioniert. Deshalb
 * werden mehrere Verfahren der Reihe nach probiert — vom saubersten
 * zum brachialsten. Klappt eines, kehrt die Funktion nie zurueck.
 *
 * Nov 2026 (Hardware-Befund, Intel-PC von 2018: Neustart haengt fuer immer; beim Ausschalten wird nur der Bildschirm
 * dunkel, Luefter laufen laut weiter): Die Reihenfolge folgt jetzt dem, was Linux/Windows tun bzw. was die Firmware
 * selbst anbietet:
 *  - Ausschalten: \_PTS(5) ausfuehren (falls vorhanden), PM1-Statusbits und GPE-Freigaben loeschen (sonst kann ein
 *    anstehendes Weckereignis den Rechner sofort wieder einschalten), dann der Ausschalt-Dienst der UEFI-Firmware
 *    (ResetSystem, kennt die eigenen Werte der Platine), danach ACPI S5 OHNE die uebrigen PM1-Bits zu loeschen
 *    (vorher wurde SCI_EN mit ueberschrieben) und SLP_TYP vor SLP_EN in getrennten Schreibzugriffen.
 *  - Neustart: Neustart-Dienst der UEFI-Firmware (Kaltstart), Reset-Register aus der FADT, Port 0xCF9 als VOLLER
 *    Reset (0x0E, wie Linux "reboot=pci" -- vorher 0x06, ein "harter" Reset, bei dem manche Platinen im Selbsttest
 *    haengen bleiben), Tastatur-Controller, Triple Fault.
 */

/* ACPI-Werte aus der FADT. 0 = unbekannt (noch kein ACPI-Parser). */
static uint32_t acpi_pm1a_ctrl = 0;
static uint32_t acpi_pm1b_ctrl = 0;
static uint16_t acpi_slp_typa  = 0;
static uint16_t acpi_slp_typb  = 0;
static uint32_t acpi_pm1a_evt = 0, acpi_pm1b_evt = 0;
static int      acpi_pm1_evt_len = 0;
static uint32_t acpi_gpe0 = 0;
static int      acpi_gpe0_len = 0;
static int      reset_reg_da = 0;
static uint8_t  reset_raum = 0;
static uint64_t reset_adresse = 0;
static uint8_t  reset_wert = 0;

#define ACPI_SLP_EN (1 << 13)   /* Sleep Enable — loest den Uebergang aus */
#define ACPI_SLP_TYP_MASKE (7u << 10)

void power_set_acpi(uint32_t pm1a_ctrl, uint32_t pm1b_ctrl,
                    uint16_t slp_typa, uint16_t slp_typb) {
    acpi_pm1a_ctrl = pm1a_ctrl;
    acpi_pm1b_ctrl = pm1b_ctrl;
    acpi_slp_typa  = slp_typa;
    acpi_slp_typb  = slp_typb;
}

void power_set_acpi_zusatz(uint32_t pm1a_evt, uint32_t pm1b_evt, int pm1_evt_len, uint32_t gpe0, int gpe0_len,
                           int reset_unterstuetzt, uint8_t raum, uint64_t adresse, uint8_t wert) {
    acpi_pm1a_evt = pm1a_evt; acpi_pm1b_evt = pm1b_evt; acpi_pm1_evt_len = pm1_evt_len;
    acpi_gpe0 = gpe0; acpi_gpe0_len = gpe0_len;
    reset_reg_da = reset_unterstuetzt && adresse != 0 && (raum == 0 || raum == 1);
    reset_raum = raum; reset_adresse = adresse; reset_wert = wert;
}

/* ── UEFI-Laufzeitdienste ──
 * Der Bootloader reicht die Systemtabelle nicht weiter (und ein Kernel-Update kommt ohne neuen Bootloader), deshalb
 * sucht der Kernel sie selbst: Systemtabelle ("IBI SYST") liegt im Laufzeit-Datenspeicher der Firmware (Typ 6), ihre
 * Kopf-Pruefsumme (CRC32) wird nachgerechnet, die Laufzeitdienste-Tabelle ("RUNTSERV") ebenso. Benutzt wird nur
 * ResetSystem, und nur, wenn Tabelle und Funktion in Laufzeitspeicher unter 4 GB liegen (dort ist alles 1:1
 * abgebildet) und kein Laufzeitbereich darueber liegt. Kein SetVirtualAddressMap: die Firmware laeuft im
 * physischen Modus, wie vor ExitBootServices. */
#define EFI_RT_CODE 5
#define EFI_RT_DATA 6
typedef void (__attribute__((ms_abi)) *efi_reset_fn)(uint32_t typ, uint64_t status, uint64_t laenge, void* daten);
static efi_reset_fn g_efi_reset = 0;
static const char* g_efi_text = "nicht gesucht";

static int in_rt(const struct boot_info* b, uint64_t adr, uint64_t laenge, uint32_t typ) {
    for (uint32_t i = 0; i < b->memory_map_count && i < MAX_MEMORY_MAP_ENTRIES; i++) {
        const struct memory_map_entry* e = &b->memory_map[i];
        if (e->type != typ) continue;
        uint64_t s = e->physical_start, en = s + e->num_pages * 4096ull;
        if (adr >= s && adr + laenge <= en) return 1;
    }
    return 0;
}

static int kopf_crc_ok(const uint8_t* t, uint32_t groesse) {
    if (groesse < 24 || groesse > 4096) return 0;
    static uint8_t kopie[4096];
    for (uint32_t i = 0; i < groesse; i++) kopie[i] = t[i];
    uint32_t soll = *(const uint32_t*)(t + 16);
    kopie[16] = kopie[17] = kopie[18] = kopie[19] = 0;
    return crc32_berechnen(kopie, groesse) == soll;
}

void power_efi_suchen(const struct boot_info* b) {
    g_efi_reset = 0;
    if (!b) { g_efi_text = "keine Speicherkarte"; return; }
    for (uint32_t i = 0; i < b->memory_map_count && i < MAX_MEMORY_MAP_ENTRIES; i++) {
        const struct memory_map_entry* e = &b->memory_map[i];
        if ((e->type == EFI_RT_CODE || e->type == EFI_RT_DATA) && e->physical_start + e->num_pages * 4096ull > 0x100000000ull) {
            g_efi_text = "Laufzeitspeicher ueber 4 GB - nicht benutzt";
            return;
        }
    }
    for (uint32_t i = 0; i < b->memory_map_count && i < MAX_MEMORY_MAP_ENTRIES; i++) {
        const struct memory_map_entry* e = &b->memory_map[i];
        if (e->type != EFI_RT_DATA) continue;
        uint64_t s = e->physical_start, en = s + e->num_pages * 4096ull;
        for (uint64_t a = s; a + 120 <= en; a += 8) {
            const uint8_t* t = (const uint8_t*)(uintptr_t)a;
            if (*(const uint64_t*)t != 0x5453595320494249ull) continue;          /* "IBI SYST" */
            uint32_t rev = *(const uint32_t*)(t + 8), groesse = *(const uint32_t*)(t + 12);
            if ((rev >> 16) != 2 || groesse < 120 || a + groesse > en || !kopf_crc_ok(t, groesse)) continue;
            uint64_t rt = *(const uint64_t*)(t + 88);
            if (!rt || !in_rt(b, rt, 112, EFI_RT_DATA)) { g_efi_text = "Laufzeitdienste nicht im Laufzeitspeicher"; continue; }
            const uint8_t* r = (const uint8_t*)(uintptr_t)rt;
            uint32_t rgroesse = *(const uint32_t*)(r + 12);
            if (*(const uint64_t*)r != 0x56524553544E5552ull || rgroesse < 112 || !kopf_crc_ok(r, rgroesse)) {   /* "RUNTSERV" */
                g_efi_text = "Laufzeitdienste-Tabelle ungueltig"; continue;
            }
            uint64_t fn = *(const uint64_t*)(r + 104);                                /* ResetSystem */
            if (!fn || !in_rt(b, fn, 16, EFI_RT_CODE)) { g_efi_text = "ResetSystem nicht im Laufzeitcode"; continue; }
            g_efi_reset = (efi_reset_fn)(uintptr_t)fn;
            g_efi_text = "UEFI ResetSystem gefunden";
            serial_debug_print("[power] UEFI-Laufzeitdienst ResetSystem gefunden.\n");
            return;
        }
    }
    if (!g_efi_reset && g_efi_text[0] == 'n') g_efi_text = "UEFI-Systemtabelle nicht gefunden";
}

const char* power_efi_text(void) { return g_efi_text; }
const char* power_reset_text(void) {
    static char b[64]; static const char H[] = "0123456789ABCDEF"; int p = 0;
    const char* k = reset_reg_da ? (reset_raum == 1 ? "Reset-Register Port 0x" : "Reset-Register Speicher 0x") : "kein Reset-Register in der FADT";
    while (*k) b[p++] = *k++;
    if (reset_reg_da) {
        int st = reset_raum == 1 ? 4 : 8;
        for (int i = st - 1; i >= 0; i--) b[p++] = H[(reset_adresse >> (i * 4)) & 15];
        b[p++] = ' '; b[p++] = '='; b[p++] = ' '; b[p++] = '0'; b[p++] = 'x';
        b[p++] = H[reset_wert >> 4]; b[p++] = H[reset_wert & 15];
    }
    b[p] = 0; return b;
}

static void short_delay(void) {
    for (volatile int i = 0; i < 100000; i++);
}
/* ~1 ms ueber Port 0x80 (jeder Zugriff dauert auf PC-Hardware etwa 1 us, unabhaengig vom Prozessortakt). */
static void warte_ms(int ms) {
    for (int i = 0; i < ms * 1000; i++) outb(0x80, 0);
}

/* Weckereignisse wegraeumen: PM1-Statusbits (schreiben loescht), alle GPE-Freigaben aus, GPE-Status loeschen. */
static void weckquellen_loeschen(void) {
    if (acpi_pm1a_evt) outw((uint16_t)acpi_pm1a_evt, 0xFFFF);
    if (acpi_pm1b_evt) outw((uint16_t)acpi_pm1b_evt, 0xFFFF);
    if (acpi_gpe0 && acpi_gpe0_len >= 2) {
        int halb = acpi_gpe0_len / 2;
        for (int i = 0; i < halb; i++) outb((uint16_t)(acpi_gpe0 + halb + i), 0x00);   /* Freigaben */
        for (int i = 0; i < halb; i++) outb((uint16_t)(acpi_gpe0 + i), 0xFF);          /* Status */
    }
}

static void slp_schreiben(uint32_t port, uint16_t typ) {
    uint16_t v = inw((uint16_t)port);
    v = (uint16_t)((v & ~(ACPI_SLP_TYP_MASKE | ACPI_SLP_EN)) | ((typ & 7u) << 10));
    outw((uint16_t)port, v);
}
static void slp_ausloesen(uint32_t port) {
    outw((uint16_t)port, (uint16_t)(inw((uint16_t)port) | ACPI_SLP_EN));
}

void power_off(void) {
    watchdog_aus();
    hda_abschalten();   /* Audio-DMA stoppen/sperren, bevor die Maschine abgeschaltet wird */

    /* \_PTS(5): "Vorbereiten auf Schlafzustand 5" -- viele Platinen erledigen darin noch etwas (z. B. ueber die
     * Firmware/den Embedded Controller). Fehlt die Methode oder bricht der Interpreter ab, geht es trotzdem weiter. */
    {
        const uint8_t* a; uint32_t s, l; uint8_t ac;
        if (aml_methode_suchen("\\_PTS", &a, &s, &l, &ac)) {
            uint64_t arg = 5, erg = 0;
            int ok = aml_methode_aufrufen("\\_PTS", &arg, 1, &erg);
            serial_debug_print(ok ? "[power] \\_PTS(5) ausgefuehrt.\n" : "[power] \\_PTS(5) abgebrochen (Interpreter).\n");
        }
    }

    /* Interrupts aus — ab hier soll nichts mehr dazwischenfunken. */
    __asm__ volatile("cli");
    weckquellen_loeschen();

    /* ── 1. UEFI-Firmware: EfiResetShutdown (2) ── */
    if (g_efi_reset) {
        g_efi_reset(2, 0, 0, 0);
        warte_ms(500);
    }

    /* ── 2. ACPI S5 mit echten FADT-Werten ── */
    if (acpi_pm1a_ctrl != 0) {
        slp_schreiben(acpi_pm1a_ctrl, acpi_slp_typa);
        if (acpi_pm1b_ctrl != 0) slp_schreiben(acpi_pm1b_ctrl, acpi_slp_typb);
        slp_ausloesen(acpi_pm1a_ctrl);
        if (acpi_pm1b_ctrl != 0) slp_ausloesen(acpi_pm1b_ctrl);
        warte_ms(500);
    }

    /* ── 3. QEMU ──
     * Neuere Versionen (>= 2.0) hoeren auf Port 0x604. */
    outw(0x604, 0x2000);
    short_delay();

    /* ── 4. Bochs und aeltere QEMU-Versionen ── */
    outw(0xB004, 0x2000);
    short_delay();

    /* ── 5. VirtualBox ── */
    outw(0x4004, 0x3400);
    short_delay();

    /* ── 6. Cloud Hypervisor / einige VMMs ── */
    outb(0x3C0, 0x34);
    short_delay();

    /* Nichts hat gewirkt: CPU anhalten, damit der Nutzer gefahrlos den Netzschalter druecken kann. */
    power_halt();
}

void power_reboot(void) {
    watchdog_aus();
    hda_abschalten();   /* Audio-DMA stoppen/sperren, bevor der Reset kommt */
    __asm__ volatile("cli");

    /* ── 1. UEFI-Firmware: EfiResetCold (0) -- die Firmware kennt den richtigen Weg fuer ihre Platine ── */
    if (g_efi_reset) {
        g_efi_reset(0, 0, 0, 0);
        warte_ms(500);
    }

    /* ── 2. Reset-Register aus der FADT (ACPI 2.0+, Flag RESET_REG_SUP) ── */
    if (reset_reg_da) {
        if (reset_raum == 1) outb((uint16_t)reset_adresse, reset_wert);
        else *(volatile uint8_t*)(uintptr_t)reset_adresse = reset_wert;
        warte_ms(500);
    }

    /* ── 3. Port 0xCF9: voller Reset (FULL_RST|RST_CPU|SYS_RST = 0x0E), wie Linux standardmaessig ── */
    outb(0xCF9, 0x02);
    warte_ms(1);
    outb(0xCF9, 0x0E);
    warte_ms(500);

    /* ── 4. Ueber den PS/2-Controller (klassisch) ──
     * Pulse-Ausgangsleitung 0 loest einen CPU-Reset aus. */
    uint8_t good = 0x02;
    int timeout = 100000;
    while ((good & 0x02) && --timeout > 0) {
        good = inb(0x64);
    }
    outb(0x64, 0xFE);
    warte_ms(500);

    /* ── 5. Triple Fault ──
     * Eine leere IDT laden und einen Interrupt ausloesen. Die CPU
     * findet keinen Handler, faellt dreifach und startet neu. */
    struct {
        uint16_t limit;
        uint64_t base;
    } __attribute__((packed)) null_idt = { 0, 0 };

    __asm__ volatile("lidt %0" : : "m"(null_idt));
    __asm__ volatile("int $0x03");

    power_halt();
}

void power_halt(void) {
    __asm__ volatile("cli");
    for (;;) {
        __asm__ volatile("hlt");
    }
}

/* GPE-Nummer als Weckquelle ein-/ausschalten (GPE0-Block der FADT). Beim Einschalten wird ein altes Statusbit zuerst geloescht.
 * *war_gesetzt (optional): beim Ausschalten, ob das Statusbit gesetzt war (= das Ereignis hat aufgeweckt).
 * Rueckgabe 0 = ok, -1 = GPE liegt ausserhalb des GPE0-Blocks (GPE1 ist nicht umgesetzt) oder die FADT meldet keinen Block. */
int power_gpe_wecken(int gpe, int an, int* war_gesetzt) {
    if (war_gesetzt) *war_gesetzt = 0;
    if (!acpi_gpe0 || acpi_gpe0_len < 2 || gpe < 0) return -1;
    int halb = acpi_gpe0_len / 2;
    if (gpe / 8 >= halb) return -1;
    uint16_t sts = (uint16_t)(acpi_gpe0 + gpe / 8), en = (uint16_t)(acpi_gpe0 + halb + gpe / 8);
    uint8_t bit = (uint8_t)(1u << (gpe & 7));
    if (an) {
        outb(sts, bit);                         /* Status loeschen (schreiben einer 1) */
        outb(en, (uint8_t)(inb(en) | bit));
    } else {
        outb(en, (uint8_t)(inb(en) & ~bit));
        if (war_gesetzt) *war_gesetzt = (inb(sts) & bit) != 0;
        outb(sts, bit);
    }
    return 0;
}
