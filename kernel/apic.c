/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
#include "apic.h"
#include "acpi.h"
#include "vmm.h"
#include "pic.h"
#include "serial.h"
#include "string.h"

/*
 * Siehe apic.h fuer die Einordnung.
 */

/* ─── Local-APIC-Register (Offsets ab der MMIO-Basis) ─── */
#define LAPIC_ID      0x020
#define LAPIC_VERSION 0x030
#define LAPIC_TPR     0x080
#define LAPIC_EOI     0x0B0
#define LAPIC_SVR     0x0F0   /* Spurious Interrupt Vector Register */
#define LAPIC_LVT_TIMER 0x320
#define LAPIC_LVT_LINT0 0x350
#define LAPIC_LVT_LINT1 0x360
#define LAPIC_LVT_ERROR 0x370
#define LAPIC_ICR_LOW   0x300
#define LAPIC_ICR_HIGH  0x310
#define LAPIC_TIMER_INITIAL_COUNT 0x380
#define LAPIC_TIMER_DIVIDE        0x3E0

#define ICR_DELIVERY_INIT    (5u << 8)
#define ICR_DELIVERY_STARTUP (6u << 8)
#define ICR_LEVEL_ASSERT     (1u << 14)
#define ICR_TRIGGER_LEVEL    (1u << 15)
#define ICR_DELIVERY_STATUS_BUSY (1u << 12)

#define LAPIC_SVR_ENABLE (1u << 8)

/* IA32_APIC_BASE MSR (0x1B) — Bits 12-51 physische Basisadresse,
 * Bit 11 Global Enable. */
#define MSR_APIC_BASE 0x1B

/* ─── I/O-APIC-Register (indirekter Zugriff: Index -> IOREGSEL,
 * Wert -> IOWIN) ─── */
#define IOAPIC_IOREGSEL 0x00
#define IOAPIC_IOWIN    0x10
#define IOAPIC_REG_VER  0x01
#define IOAPIC_REG_REDTBL_BASE 0x10   /* + 2*GSI fuer Low-Dword, +1 fuer High */

/* ─── MADT-Strukturen (gepackt, wie in der Spezifikation) ─── */
struct madt_header {
    char     signature[4];   /* "APIC" */
    uint32_t length;
    uint8_t  revision;
    uint8_t  checksum;
    char     oem_id[6];
    char     oem_table_id[8];
    uint32_t oem_revision;
    uint32_t creator_id;
    uint32_t creator_revision;
    uint32_t local_apic_address;
    uint32_t flags;
} __attribute__((packed));

struct madt_entry_header {
    uint8_t type;
    uint8_t length;
} __attribute__((packed));

struct madt_io_apic {
    struct madt_entry_header hdr;   /* type = 1 */
    uint8_t  io_apic_id;
    uint8_t  reserved;
    uint32_t io_apic_address;
    uint32_t global_system_interrupt_base;
} __attribute__((packed));

struct madt_int_override {
    struct madt_entry_header hdr;   /* type = 2 */
    uint8_t  bus_source;
    uint8_t  irq_source;
    uint32_t global_system_interrupt;
    uint16_t flags;
} __attribute__((packed));

struct madt_local_apic {
    struct madt_entry_header hdr;   /* type = 0 */
    uint8_t  acpi_processor_id;
    uint8_t  apic_id;
    uint32_t flags;                 /* Bit 0 = Enabled */
} __attribute__((packed));
#define MADT_LOCAL_APIC_ENABLED (1u << 0)

struct madt_x2apic {
    struct madt_entry_header hdr;   /* type = 9 */
    uint16_t reserved;
    uint32_t x2apic_id;
    uint32_t flags;                 /* Bit 0 = Enabled */
    uint32_t acpi_uid;
} __attribute__((packed));

/* Kerne, die die MADT meldet, die wir aber NICHT starten (Phase 1, SMP_PLAN.md): kein stilles Abschneiden mehr. */
static int g_madt_zu_viele = 0;     /* Grenze APIC_MAX_KERNE erreicht */
static int g_madt_id_zu_gross = 0;  /* x2APIC-ID >= 255: im xAPIC-Modus (8-Bit-ID) nicht ansprechbar */
void apic_kerne_nicht_genutzt(int* zu_viele, int* id_zu_gross) { *zu_viele = g_madt_zu_viele; *id_zu_gross = g_madt_id_zu_gross; }

static uint8_t lokale_apic_ids[APIC_MAX_KERNE];
static int lokale_apic_anzahl;

static void madt_kern_eintragen(uint32_t apic_id) {
    if (apic_id >= 255) { g_madt_id_zu_gross++; return; }   /* 255 = Broadcast, ab 256 passt es nicht in die 8-Bit-ID */
    for (int i = 0; i < lokale_apic_anzahl; i++) if (lokale_apic_ids[i] == (uint8_t)apic_id) return;   /* nicht doppelt (Typ 0 und Typ 9) */
    if (lokale_apic_anzahl >= APIC_MAX_KERNE) { g_madt_zu_viele++; return; }
    lokale_apic_ids[lokale_apic_anzahl++] = (uint8_t)apic_id;
}

static uint8_t* lapic_basis = 0;
static uint8_t* ioapic_basis = 0;
static uint32_t ioapic_gsi_basis = 0;   /* GSI-Nummer des ersten Redirection-Table-Eintrags */
static int aktiv = 0;

/* ISA-IRQ (0-15) -> tatsaechliche Global-System-Interrupt-Nummer.
 * Ohne Ueberschreibung durch die MADT ist GSI == IRQ (Identitaet) —
 * manche Chipsaetze verdrahten aber z.B. den PIT (IRQ0) intern auf
 * einen anderen GSI (haeufig GSI 2), das steht dann als "Interrupt
 * Source Override"-Eintrag in der MADT. */
static uint32_t isa_irq_zu_gsi[16];

static uint8_t lokale_apic_ids[APIC_MAX_KERNE];
static int lokale_apic_anzahl = 0;

static uint32_t lapic_r32(uint32_t offset) {
    return *(volatile uint32_t*)(lapic_basis + offset);
}
static void lapic_w32(uint32_t offset, uint32_t wert) {
    *(volatile uint32_t*)(lapic_basis + offset) = wert;
}

static uint32_t ioapic_r32(uint32_t reg) {
    *(volatile uint32_t*)(ioapic_basis + IOAPIC_IOREGSEL) = reg;
    return *(volatile uint32_t*)(ioapic_basis + IOAPIC_IOWIN);
}
static void ioapic_w32(uint32_t reg, uint32_t wert) {
    *(volatile uint32_t*)(ioapic_basis + IOAPIC_IOREGSEL) = reg;
    *(volatile uint32_t*)(ioapic_basis + IOAPIC_IOWIN) = wert;
}

/* Dieselbe robuste NOCACHE-Behandlung wie bei xHCI/AHCI/NVMe (siehe
 * dort, XHCI_REAL_HARDWARE_BUG.md) — kleine Dopplung statt
 * gemeinsamer Funktion, passt zum bisherigen Projektstil. */
static void mmio_seite_mappen(uint64_t phys) {
    uint64_t seite = phys & ~0xFFFULL;
    vmm_map_page(seite, seite, PTE_PRESENT | PTE_WRITABLE | PTE_NOCACHE | PTE_WRITETHROUGH);
}

/* Ein Redirection-Table-Entry im I/O APIC fuer GSI setzen — Vektor,
 * Ziel-APIC-ID (die des BSP, siehe unten),
 * unmaskiert, Fixed-Delivery, physische Zieladressierung,
 * Active-High/Edge-Triggered (Standard fuer ISA-IRQs). */
static void redirection_setzen(uint32_t gsi, uint8_t vektor) {
    uint32_t index = gsi - ioapic_gsi_basis;
    uint32_t low = (uint32_t)vektor;          /* Bits 0-7 Vektor, Rest 0 =
                                               * Fixed/Physical/Active-High/
                                               * Edge/nicht maskiert */
    uint32_t high = (uint32_t)apic_eigene_id() << 24;   /* Ziel: der Kern, der apic_init() ausfuehrt (BSP). Nicht fest 0: die BSP-ID muss nicht 0 sein. */
    ioapic_w32(IOAPIC_REG_REDTBL_BASE + 2 * index + 1, high);
    ioapic_w32(IOAPIC_REG_REDTBL_BASE + 2 * index, low);
}

int apic_aktiv(void) { return aktiv; }

void apic_send_eoi(void) {
    lapic_w32(LAPIC_EOI, 0);
}

int apic_init(void) {
    aktiv = 0;

    uint64_t madt_addr = acpi_find_table("APIC");
    if (!madt_addr) {
        serial_debug_print("[apic] Keine MADT gefunden - bleibe beim PIC.\n");
        return 0;
    }

    struct madt_header* madt = (struct madt_header*)(uintptr_t)madt_addr;
    uint64_t lapic_phys = madt->local_apic_address;

    /* Fuer jede ISA-IRQ zunaechst Identitaet annehmen (GSI == IRQ),
     * Interrupt-Source-Override-Eintraege korrigieren das gleich. */
    for (int i = 0; i < 16; i++) isa_irq_zu_gsi[i] = (uint32_t)i;

    uint32_t ioapic_phys = 0;
    int ioapic_gefunden = 0;

    uint8_t* eintraege = (uint8_t*)(madt + 1);
    uint32_t gesamt_laenge = madt->length - sizeof(struct madt_header);
    uint32_t pos = 0;

    while (pos + sizeof(struct madt_entry_header) <= gesamt_laenge) {
        struct madt_entry_header* eh = (struct madt_entry_header*)(eintraege + pos);
        if (eh->length == 0) break;   /* kaputter Eintrag — nicht endlos weiterlaufen */

        if (eh->type == 1 && !ioapic_gefunden) {   /* I/O APIC */
            struct madt_io_apic* io = (struct madt_io_apic*)eh;
            ioapic_phys = io->io_apic_address;
            ioapic_gsi_basis = io->global_system_interrupt_base;
            ioapic_gefunden = 1;
        } else if (eh->type == 0) {   /* Processor Local APIC — ein Eintrag pro logischem Kern */
            struct madt_local_apic* cpu = (struct madt_local_apic*)eh;
            if (cpu->flags & MADT_LOCAL_APIC_ENABLED) madt_kern_eintragen(cpu->apic_id);
        } else if (eh->type == 9) {   /* Processor Local x2APIC (Rechner mit APIC-IDs ueber 254 oder Firmware, die nur diesen Typ liefert) */
            struct madt_x2apic* cpu2 = (struct madt_x2apic*)eh;
            if (cpu2->flags & MADT_LOCAL_APIC_ENABLED) madt_kern_eintragen(cpu2->x2apic_id);
        } else if (eh->type == 2) {   /* Interrupt Source Override */
            struct madt_int_override* ov = (struct madt_int_override*)eh;
            if (ov->irq_source < 16) {
                isa_irq_zu_gsi[ov->irq_source] = ov->global_system_interrupt;
            }
        } else if (eh->type == 5) {   /* Local APIC Address Override (64-Bit) */
            uint64_t* addr64 = (uint64_t*)(eh + 1);
            lapic_phys = *addr64;
        }

        pos += eh->length;
    }

    if (!ioapic_gefunden) {
        serial_debug_print("[apic] MADT ohne I/O-APIC-Eintrag - bleibe beim PIC.\n");
        return 0;
    }

    /* Local APIC einrichten. */
    mmio_seite_mappen(lapic_phys);
    lapic_basis = (uint8_t*)(uintptr_t)lapic_phys;

    /* IA32_APIC_BASE-MSR: sicherstellen, dass Bit 11 (Global Enable)
     * gesetzt ist — sollte es auf jedem System seit ~1997 schon sein,
     * aber kostet nichts, es defensiv nochmal zu setzen. */
    {
        uint32_t lo, hi;
        __asm__ volatile("rdmsr" : "=a"(lo), "=d"(hi) : "c"(MSR_APIC_BASE));
        lo |= (1u << 11);
        __asm__ volatile("wrmsr" : : "a"(lo), "d"(hi), "c"(MSR_APIC_BASE));
    }

    /* Spurious Interrupt Vector Register: APIC softwareseitig
     * aktivieren (Bit 8), Spurious-Vektor auf 0xFF (ungenutzt,
     * reserviert fuer genau diesen Zweck). */
    lapic_w32(LAPIC_SVR, 0xFFu | LAPIC_SVR_ENABLE);
    lapic_w32(LAPIC_TPR, 0);   /* Prioritaetsschwelle: alle Vektoren durchlassen */

    /* I/O APIC einrichten. */
    mmio_seite_mappen(ioapic_phys);
    ioapic_basis = (uint8_t*)(uintptr_t)ioapic_phys;

    /* Alten PIC komplett maskieren — der I/O APIC uebernimmt jetzt
     * dieselben Leitungen. Kein vollstaendiges PIC-Remap/-Disable
     * (waere bei einer spaeteren Rueckkehr zum PIC ohnehin nochmal
     * noetig), einfaches Maskieren aller 16 Leitungen reicht: ein
     * maskierter PIC erzeugt keine eigenen Interrupts mehr. */
    for (int i = 0; i < 16; i++) pic_mask((uint8_t)i);

    /* Dieselben ISA-IRQs wie bisher (siehe idt.c) auf DENSELBEN
     * Vektor wie zuvor (32+IRQ) umleiten — der IRQ-Dispatch in
     * idt.c (switch ueber int_no-32) bleibt dadurch unveraendert,
     * nur woher der Interrupt tatsaechlich kommt (PIC vs. I/O APIC)
     * ist jetzt anders. */
    static const uint8_t genutzte_irqs[] = { 0, 1, 3, 4, 12 };
    for (uint32_t i = 0; i < sizeof(genutzte_irqs); i++) {
        uint8_t irq = genutzte_irqs[i];
        uint32_t gsi = isa_irq_zu_gsi[irq];
        redirection_setzen(gsi, (uint8_t)(32 + irq));
    }

    aktiv = 1;
    serial_debug_print("[apic] Local APIC + I/O APIC aktiv, PIC maskiert.\n");
    return 1;
}

int apic_lokale_kerne(uint8_t* apic_ids_out, int max) {
    int n = lokale_apic_anzahl < max ? lokale_apic_anzahl : max;
    for (int i = 0; i < n; i++) apic_ids_out[i] = lokale_apic_ids[i];
    return n;
}

uint8_t apic_eigene_id(void) {
    /* LAPIC_ID-Register: Bits 24-31 (xAPIC-Modus) enthalten die ID —
     * jeder Kern liest hier physisch sein EIGENES Register, obwohl
     * alle Kerne dieselbe MMIO-Basisadresse benutzen (das ist genau
     * die Eigenschaft, die den Local APIC "lokal" macht). */
    return (uint8_t)(lapic_r32(LAPIC_ID) >> 24);
}

static void icr_schreiben(uint8_t ziel_apic_id, uint32_t low) {
    lapic_w32(LAPIC_ICR_HIGH, (uint32_t)ziel_apic_id << 24);
    lapic_w32(LAPIC_ICR_LOW, low);
    /* Auf Zustellung warten (Delivery-Status-Bit im ICR) — laut
     * Intel-Handbuch vor dem naechsten ICR-Schreibvorgang noetig. */
    uint32_t versuche = 100000;
    while ((lapic_r32(LAPIC_ICR_LOW) & ICR_DELIVERY_STATUS_BUSY) && versuche--) { }
}

/* Fester Interrupt (Delivery-Mode Fixed) an einen anderen Kern -- SMP-Phase 2 (Aufwecken, TLB-Shootdown). */
void apic_ipi_senden(uint8_t ziel_apic_id, uint8_t vektor) {
    icr_schreiben(ziel_apic_id, (uint32_t)vektor | ICR_LEVEL_ASSERT);
}

void apic_init_ipi_senden(uint8_t ziel_apic_id) {
    icr_schreiben(ziel_apic_id, ICR_DELIVERY_INIT | ICR_LEVEL_ASSERT | ICR_TRIGGER_LEVEL);
}

void apic_startup_ipi_senden(uint8_t ziel_apic_id, uint8_t vektor_seite) {
    icr_schreiben(ziel_apic_id, ICR_DELIVERY_STARTUP | (uint32_t)vektor_seite);
}

#define LAPIC_LVT_TIMER_PERIODIC (1u << 17)
#define LAPIC_TIMER_DIVIDE_BY_16 0x3   /* Bitmuster 0b0011, siehe Intel SDM Vol.3 10.5.4 */
#define APIC_TIMER_ANFANGSZAEHLER 0x00100000u   /* grosszuegig, unkalibriert — siehe apic.h */

/* Local APIC DIESES Kerns software-aktivieren (SVR, Bit 8). Der BSP tut
 * das in apic_init(); ein per INIT/SIPI gestarteter AP hat seinen
 * eigenen SVR, der nach dem Reset auf "software-deaktiviert" steht —
 * ein deaktivierter Local APIC liefert keine Timer-Interrupts, der AP
 * wuerde in hlt dauerhaft schlafen und nie eine Task annehmen. */
void apic_lokal_aktivieren(void) {
    {
        uint32_t lo, hi;
        __asm__ volatile("rdmsr" : "=a"(lo), "=d"(hi) : "c"(MSR_APIC_BASE));
        lo |= (1u << 11);
        __asm__ volatile("wrmsr" : : "a"(lo), "d"(hi), "c"(MSR_APIC_BASE));
    }
    lapic_w32(LAPIC_SVR, 0xFFu | LAPIC_SVR_ENABLE);
    lapic_w32(LAPIC_TPR, 0);
}

/* Gemessene LAPIC-Timer-Zaehlschritte (bei Teiler 16) pro Verdraengungs-
 * Takt. 0 = noch nicht kalibriert -> alter fester Wert. Der alte Wert
 * 0x100000 war "grosszuegig, unkalibriert": in QEMU ~16 ms, auf echter
 * Hardware (LAPIC-Takt ~100 MHz / 16) rund 170 ms pro Takt — und jede
 * Warterunde eines Programms auf einem Zusatzkern kostet einen Takt:
 * Fenster blieben nach jedem Klick Sekunden lang weiss. */
static uint32_t g_ap_timer_zaehler = 0;
#define AP_TAKT_MS 2

/* Auf dem BSP aufrufen, VOR dem Start der Zusatzkerne-Timer. Misst mit
 * dem PIT (timer_busy_delay_ms) wie viele LAPIC-Zaehlschritte in 10 ms
 * vergehen. Der LAPIC-Takt ist auf allen Kernen derselbe. Rueckgabe:
 * Zaehlschritte pro AP_TAKT_MS (0 = Messung unbrauchbar, Fallback). */
uint32_t apic_timer_kalibrieren(void) {
    lapic_w32(LAPIC_TIMER_DIVIDE, LAPIC_TIMER_DIVIDE_BY_16);
    lapic_w32(LAPIC_LVT_TIMER, (1u << 16));            /* maskiert, einmalig */
    lapic_w32(LAPIC_TIMER_INITIAL_COUNT, 0xFFFFFFFFu);
    extern void timer_busy_delay_ms(uint32_t ms);
    timer_busy_delay_ms(10);
    uint32_t rest = lapic_r32(0x390);                  /* Current Count */
    lapic_w32(LAPIC_TIMER_INITIAL_COUNT, 0);           /* stoppen */
    uint32_t pro_10ms = 0xFFFFFFFFu - rest;
    uint32_t pro_takt = pro_10ms / (10 / AP_TAKT_MS);
    if (pro_takt < 1000 || pro_takt > 0x10000000u) { g_ap_timer_zaehler = 0; return 0; }
    g_ap_timer_zaehler = pro_takt;
    return pro_takt;
}

void apic_timer_lokal_starten(uint8_t vektor) {
    /* Lauft IMMER auf DEM Kern, der diese Funktion aufruft — der
     * Local APIC ist named genau deswegen "lokal" (siehe
     * apic_eigene_id()-Kommentar). Jeder Kern, der verdraengend
     * geplante Tasks ausfuehren soll, ruft dies fuer sich selbst auf. */
    lapic_w32(LAPIC_TIMER_DIVIDE, LAPIC_TIMER_DIVIDE_BY_16);
    lapic_w32(LAPIC_LVT_TIMER, (uint32_t)vektor | LAPIC_LVT_TIMER_PERIODIC);
    lapic_w32(LAPIC_TIMER_INITIAL_COUNT, g_ap_timer_zaehler ? g_ap_timer_zaehler : APIC_TIMER_ANFANGSZAEHLER);
}

/* ─── Ruhezustand (S3, siehe s3.c) ──────────────────────────────────── */

/* NMI an einen anderen Kern (Zielkern parkt dann, siehe s3.c). */
void apic_nmi_ipi_senden(uint8_t ziel_apic_id) {
    icr_schreiben(ziel_apic_id, 0x4400u);   /* Delivery-Mode NMI (100b), Level-Assert */
}

static struct {
    int gueltig;
    uint32_t svr, tpr, lvt_timer, lint0, lint1, lvt_err, t_div, t_init;
    uint32_t io_eintraege;
    uint32_t io_low[64], io_high[64];
} g_apic_s3;

/* Zustand von Local APIC und I/O APIC des BSP merken. Das Firmware-Wiedereinschalten
 * setzt beides zurueck; ohne diese Sicherung kaeme nach dem Aufwachen kein Interrupt an. */
void apic_s3_sichern(void) {
    g_apic_s3.gueltig = 0;
    if (!aktiv) return;
    g_apic_s3.svr = lapic_r32(LAPIC_SVR);
    g_apic_s3.tpr = lapic_r32(LAPIC_TPR);
    g_apic_s3.lvt_timer = lapic_r32(LAPIC_LVT_TIMER);
    g_apic_s3.lint0 = lapic_r32(LAPIC_LVT_LINT0);
    g_apic_s3.lint1 = lapic_r32(LAPIC_LVT_LINT1);
    g_apic_s3.lvt_err = lapic_r32(LAPIC_LVT_ERROR);
    g_apic_s3.t_div = lapic_r32(LAPIC_TIMER_DIVIDE);
    g_apic_s3.t_init = lapic_r32(LAPIC_TIMER_INITIAL_COUNT);
    uint32_t n = ((ioapic_r32(IOAPIC_REG_VER) >> 16) & 0xFF) + 1;
    if (n > 64) n = 64;
    g_apic_s3.io_eintraege = n;
    for (uint32_t i = 0; i < n; i++) {
        g_apic_s3.io_low[i]  = ioapic_r32(IOAPIC_REG_REDTBL_BASE + 2 * i);
        g_apic_s3.io_high[i] = ioapic_r32(IOAPIC_REG_REDTBL_BASE + 2 * i + 1);
    }
    g_apic_s3.gueltig = 1;
}

void apic_s3_wiederherstellen(void) {
    if (!aktiv || !g_apic_s3.gueltig) return;
    apic_lokal_aktivieren();   /* IA32_APIC_BASE.EN + SVR */
    lapic_w32(LAPIC_TPR, g_apic_s3.tpr);
    lapic_w32(LAPIC_LVT_LINT0, g_apic_s3.lint0);
    lapic_w32(LAPIC_LVT_LINT1, g_apic_s3.lint1);
    lapic_w32(LAPIC_LVT_ERROR, g_apic_s3.lvt_err);
    lapic_w32(LAPIC_TIMER_DIVIDE, g_apic_s3.t_div);
    lapic_w32(LAPIC_LVT_TIMER, g_apic_s3.lvt_timer);
    lapic_w32(LAPIC_TIMER_INITIAL_COUNT, g_apic_s3.t_init);
    lapic_w32(LAPIC_SVR, g_apic_s3.svr);
    for (uint32_t i = 0; i < g_apic_s3.io_eintraege; i++) {
        /* erst maskiert hoch-/niederschreiben, dann der gemerkte Wert: kein Zufallsinterrupt dazwischen */
        ioapic_w32(IOAPIC_REG_REDTBL_BASE + 2 * i, g_apic_s3.io_low[i] | (1u << 16));
        ioapic_w32(IOAPIC_REG_REDTBL_BASE + 2 * i + 1, g_apic_s3.io_high[i]);
        ioapic_w32(IOAPIC_REG_REDTBL_BASE + 2 * i, g_apic_s3.io_low[i]);
    }
}
