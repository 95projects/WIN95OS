/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
#ifndef VMPC_APIC_H
#define VMPC_APIC_H
/*
 * vmpc_apic.h - Local-APIC (ein Prozessor), IO-APIC (24 Eingaenge), ACPI-Festregister (Zeitgeber, Ein/Aus) und die ACPI-Tabellen
 * (RSDP, XSDT/RSDT, FADT, FACS, MADT, DSDT). Die Zeitbasis ist der Befehlszaehler c->tsc (100 MHz Gastzeit, siehe pit_je_befehl_16).
 */
#define VM_LAPIC_BASIS  0xFEE00000u
#define VM_IOAPIC_BASIS 0xFEC00000u
#define VM_ACPI_BASIS   0xE0000u
#define VM_PM1_EVT 0x600
#define VM_PM1_CNT 0x604
#define VM_PM_TMR  0x608
#define VM_TSC_HZ  100000000ull

enum { LVT_CMCI = 0, LVT_TIMER, LVT_THERM, LVT_PERF, LVT_LINT0, LVT_LINT1, LVT_ERR };
static const int vm_lvt_off[7] = { 0x2F0, 0x320, 0x330, 0x340, 0x350, 0x360, 0x370 };

static void vm_apic_zurueck(vm_pc* pc) {
    vm_nullen(&pc->apic, sizeof pc->apic); vm_nullen(&pc->apic2, sizeof pc->apic2);
    for (int k = 0; k < 2; k++) {
        vm_lapic* l = k ? &pc->apic2 : &pc->apic;
        for (int i = 0; i < 7; i++) l->lvt[i] = 0x10000u;
        l->svr = 0xFFu; l->dfr = 0xFFFFFFFFu; l->base_en = 1; l->id = (uint32_t)k;
    }
    pc->cur = 0; pc->ap_zustand = 0;
    vm_nullen(&pc->ioapic, sizeof pc->ioapic);
    for (int i = 0; i < 24; i++) pc->ioapic.red[i] = 0x10000u;
    pc->irq_lvl = 0; pc->pm_sts = 0; pc->pm_en = 0;
}
static int vm_apic_an_c(vm_pc* pc) { return LA(pc)->base_en && (LA(pc)->svr & 0x100u); }

static int vm_apic_hoechster(const uint32_t* r) {
    for (int w = 7; w >= 0; w--) if (r[w]) return w * 32 + 31 - __builtin_clz(r[w]);
    return -1;
}
/* 1 = der Prozessor soll einen Interrupt vom Local-APIC annehmen */
static int vm_apic_bereit_c(vm_pc* pc) {
    if (!vm_apic_an_c(pc)) return 0;
    int v = vm_apic_hoechster(LA(pc)->irr);
    if (v < 0) return 0;
    int s = vm_apic_hoechster(LA(pc)->isr);
    if (s >= 0 && (v & 0xF0) <= (s & 0xF0)) return 0;
    return (v & 0xF0) > (int)(LA(pc)->tpr & 0xF0);
}
static int vm_apic_ack_c(vm_pc* pc) {
    int v = vm_apic_hoechster(LA(pc)->irr);
    if (v < 0) return -1;
    LA(pc)->irr[v >> 5] &= ~(1u << (v & 31));
    LA(pc)->isr[v >> 5] |= 1u << (v & 31);
    return v;
}
static int vm_apic_pic_erlaubt_c(vm_pc* pc) { return !vm_apic_an_c(pc) || !(LA(pc)->lvt[LVT_LINT0] & 0x10000u); }

static void vm_apic_irr_c(vm_pc* pc, int vec, int pegel) {
    if (vec < 16) { LA(pc)->esr |= 0x40; return; }
    LA(pc)->irr[vec >> 5] |= 1u << (vec & 31);
    if (pegel) LA(pc)->tmr[vec >> 5] |= 1u << (vec & 31); else LA(pc)->tmr[vec >> 5] &= ~(1u << (vec & 31));
    vm_pic_aktualisieren(pc);
}

/* Zugriffe auf einen bestimmten Prozessor k (0 = BSP, 1 = zweiter Kern) */
static int vm_apic_bereit_k(vm_pc* pc, int k) { int s = pc->cur; pc->cur = k; int r = vm_apic_bereit_c(pc); pc->cur = s; return r; }
static int vm_apic_ack_k(vm_pc* pc, int k) { int s = pc->cur; pc->cur = k; int r = vm_apic_ack_c(pc); pc->cur = s; return r; }
static void vm_apic_irr_k(vm_pc* pc, int k, int vec, int pegel) { int s = pc->cur; pc->cur = k; vm_apic_irr_c(pc, vec, pegel); pc->cur = s; }
static int vm_apic_an_k(vm_pc* pc, int k) { int s = pc->cur; pc->cur = k; int r = vm_apic_an_c(pc); pc->cur = s; return r; }
static int vm_ap_laeuft(vm_pc* pc) { return pc->smp && pc->ap_zustand == 2; }
static void vm_ap_start(vm_pc* pc, uint32_t vec);
static int vm_apic_bereit(vm_pc* pc) { return vm_apic_bereit_k(pc, 0); }
static int vm_apic_ack(vm_pc* pc) { return vm_apic_ack_k(pc, 0); }
static int vm_apic_pic_erlaubt(vm_pc* pc) { int s = pc->cur; pc->cur = 0; int r = vm_apic_pic_erlaubt_c(pc); pc->cur = s; return r; }

/* ---- IO-APIC ---- */
static int vm_ioapic_ziel(vm_pc* pc, uint64_t e) {                 /* Ziel-Prozessor eines Eintrags: 0 = BSP, 1 = zweiter Kern */
    if (!vm_ap_laeuft(pc)) return 0;
    uint32_t dest = (uint32_t)(e >> 56);
    for (int k = 0; k < 2; k++) {
        vm_lapic* l = k ? &pc->apic2 : &pc->apic;
        if ((e & 0x800u) ? ((dest & (l->ldr >> 24)) != 0) : (dest == l->id || dest == 0xFF)) return k;
    }
    return 0;
}
static void vm_ioapic_zustellen(vm_pc* pc, int pin) {
    uint64_t e = pc->ioapic.red[pin];
    if (e & 0x10000u) return;
    int modus = (int)((e >> 8) & 7), vec = (int)(e & 0xFF);
    if (modus == 7) return;                                   /* ExtINT: laeuft ueber den 8259 */
    int k = vm_ioapic_ziel(pc, e);
    if (!vm_apic_an_k(pc, k)) return;
    if (e & 0x8000u) { pc->ioapic.remote |= 1u << pin; vm_apic_irr_k(pc, k, vec, 1); }
    else vm_apic_irr_k(pc, k, vec, 0);
}
static void vm_ioapic_puls(vm_pc* pc, int pin) {
    if (pin < 0 || pin >= 24) return;
    uint64_t e = pc->ioapic.red[pin];
    if (e & 0x8000u) { if (pc->ioapic.remote & (1u << pin)) return; }
    vm_ioapic_zustellen(pc, pin);
}
static void vm_ioapic_pegel(vm_pc* pc, int pin, int lvl) {
    if (pin < 0 || pin >= 24) return;
    uint32_t alt = pc->irq_lvl;
    if (lvl) pc->irq_lvl |= 1u << pin; else pc->irq_lvl &= ~(1u << pin);
    if (lvl && !(alt & (1u << pin))) vm_ioapic_puls(pc, pin);
}
static void vm_ioapic_eoi(vm_pc* pc, int vec) {
    for (int p = 0; p < 24; p++) {
        uint64_t e = pc->ioapic.red[p];
        if ((e & 0xFF) == (uint64_t)vec && (e & 0x8000u) && (pc->ioapic.remote & (1u << p))) {
            pc->ioapic.remote &= ~(1u << p);
            if ((pc->irq_lvl & (1u << p)) && !(e & 0x10000u)) vm_ioapic_zustellen(pc, p);
        }
    }
}
static uint32_t vm_ioapic_lesen(vm_pc* pc, uint32_t off) {
    if (off == 0x00) return pc->ioapic.idx;
    if (off != 0x10) return 0;
    uint32_t i = pc->ioapic.idx;
    if (i == 0) return pc->ioapic.id << 24;
    if (i == 1) return (23u << 16) | 0x11u;
    if (i == 2) return pc->ioapic.id << 24;
    if (i >= 0x10 && i < 0x40) {
        uint64_t e = pc->ioapic.red[(i - 0x10) >> 1];
        if (!((i - 0x10) & 1) && (pc->ioapic.remote & (1u << ((i - 0x10) >> 1)))) e |= 0x4000u;
        return (i & 1) ? (uint32_t)(e >> 32) : (uint32_t)e;
    }
    return 0;
}
static void vm_ioapic_schreiben(vm_pc* pc, uint32_t off, uint32_t v) {
    if (off == 0x00) { pc->ioapic.idx = v & 0xFF; return; }
    if (off != 0x10) return;
    uint32_t i = pc->ioapic.idx;
    if (i == 0) { pc->ioapic.id = (v >> 24) & 15; return; }
    if (i >= 0x10 && i < 0x40) {
        int p = (int)((i - 0x10) >> 1);
        uint64_t* e = &pc->ioapic.red[p];
        if (i & 1) *e = (*e & 0xFFFFFFFFull) | ((uint64_t)v << 32);
        else {
            *e = (*e & 0xFFFFFFFF00000000ull) | (uint64_t)(v & ~0x5000u);        /* Remote-IRR und Lieferstatus sind nur lesbar */
            if (!(*e & 0x8000u)) pc->ioapic.remote &= ~(1u << p);
            if ((*e & 0x8000u) && (pc->irq_lvl & (1u << p)) && !(*e & 0x10000u) && !(pc->ioapic.remote & (1u << p))) vm_ioapic_zustellen(pc, p);
        }
    }
}

/* ---- Local-APIC ---- */
static uint32_t vm_apic_teiler(vm_pc* pc) {
    uint32_t b = LA(pc)->tdiv, v = (b & 3) | ((b & 8) >> 1);
    return v == 7 ? 1u : 2u << v;
}
static uint32_t vm_apic_aktuell(vm_pc* pc) {
    if (!LA(pc)->tinit) return 0;
    uint64_t dt = (CPUK(pc)->tsc - LA(pc)->tstart) / vm_apic_teiler(pc);
    int per = ((LA(pc)->lvt[LVT_TIMER] >> 17) & 3) == 1;
    if (per) return (uint32_t)(LA(pc)->tinit - (dt % LA(pc)->tinit));
    return dt >= LA(pc)->tinit ? 0 : (uint32_t)(LA(pc)->tinit - dt);
}
static void vm_apic_zeit_c(vm_pc* pc) {
    if (!LA(pc)->tinit || !LA(pc)->tlaeuft) return;
    uint64_t t = vm_apic_teiler(pc);
    uint64_t dt = (CPUK(pc)->tsc - LA(pc)->tstart) / t;
    if (dt < LA(pc)->tinit) return;
    uint32_t lvt = LA(pc)->lvt[LVT_TIMER];
    if (!(lvt & 0x10000u) && vm_apic_an_c(pc)) vm_apic_irr_c(pc, (int)(lvt & 0xFF), 0);
    if (((lvt >> 17) & 3) == 1) LA(pc)->tstart += (dt / LA(pc)->tinit) * LA(pc)->tinit * t;
    else LA(pc)->tlaeuft = 0;
}
static void vm_apic_zeit(vm_pc* pc) {
    int s = pc->cur;
    pc->cur = 0; vm_apic_zeit_c(pc);
    if (pc->smp) { pc->cur = 1; vm_apic_zeit_c(pc); }
    pc->cur = s;
}
static uint32_t vm_apic_lesen(vm_pc* pc, uint32_t off) {
    off &= 0xFF0;
    switch (off) {
    case 0x20: return LA(pc)->id << 24;
    case 0x30: return 0x00060014u;
    case 0x80: return LA(pc)->tpr;
    case 0xA0: return LA(pc)->tpr;
    case 0xD0: return LA(pc)->ldr;
    case 0xE0: return LA(pc)->dfr;
    case 0xF0: return LA(pc)->svr;
    case 0x280: return LA(pc)->esr;
    case 0x300: return LA(pc)->icr_lo;
    case 0x310: return LA(pc)->icr_hi;
    case 0x380: return LA(pc)->tinit;
    case 0x390: return vm_apic_aktuell(pc);
    case 0x3E0: return LA(pc)->tdiv;
    }
    if (off >= 0x100 && off < 0x180) return LA(pc)->isr[(off - 0x100) >> 4];
    if (off >= 0x180 && off < 0x200) return LA(pc)->tmr[(off - 0x180) >> 4];
    if (off >= 0x200 && off < 0x280) return LA(pc)->irr[(off - 0x200) >> 4];
    for (int i = 0; i < 7; i++) if (off == (uint32_t)vm_lvt_off[i]) return LA(pc)->lvt[i];
    return 0;
}
static void vm_apic_schreiben(vm_pc* pc, uint32_t off, uint32_t v) {
    off &= 0xFF0;
    switch (off) {
    case 0x20: LA(pc)->id = (v >> 24) & 0xFF; return;
    case 0x80: LA(pc)->tpr = v & 0xFF; vm_pic_aktualisieren(pc); return;
    case 0xB0: {                                              /* EOI */
        int s = vm_apic_hoechster(LA(pc)->isr);
        if (s >= 0) {
            LA(pc)->isr[s >> 5] &= ~(1u << (s & 31));
            if (LA(pc)->tmr[s >> 5] & (1u << (s & 31))) vm_ioapic_eoi(pc, s);
        }
        vm_pic_aktualisieren(pc); return; }
    case 0xD0: LA(pc)->ldr = v; return;
    case 0xE0: LA(pc)->dfr = v | 0x0FFFFFFFu; return;
    case 0xF0: LA(pc)->svr = v & 0x3FF; vm_pic_aktualisieren(pc); return;
    case 0x280: LA(pc)->esr = 0; return;
    case 0x310: LA(pc)->icr_hi = v; return;
    case 0x300: {                                             /* ICR: Zwischenprozessor-Interrupts (IPI), INIT und Start-IPI */
        LA(pc)->icr_lo = v & ~0x1000u;
        int ziel = (v >> 18) & 3, modus = (v >> 8) & 7, von = pc->cur, vec = (int)(v & 0xFF);
        uint32_t dest = LA(pc)->icr_hi >> 24;
        int anz = pc->smp ? 2 : 1;
        for (int t = 0; t < anz; t++) {
            vm_lapic* l = t ? &pc->apic2 : &pc->apic;
            int trifft;
            if (ziel == 1) trifft = t == von; else if (ziel == 2) trifft = 1; else if (ziel == 3) trifft = t != von;
            else if (v & 0x800u) trifft = (dest & (l->ldr >> 24)) != 0 || dest == 0xFF;
            else trifft = dest == l->id || dest == 0xFF;
            if (!trifft) continue;
            if (modus == 0 || modus == 1) { if (t == 0 || vm_ap_laeuft(pc)) vm_apic_irr_k(pc, t, vec, (v >> 15) & 1); }
            else if (modus == 5 && t == 1 && (v & 0x4000u)) { pc->ap_zustand = 1; pc->cpu2.halted = 1; pc->cpu2.irq_pending = 0; }      /* INIT: wartet auf Start-IPI */
            else if (modus == 6 && t == 1 && pc->ap_zustand == 1) vm_ap_start(pc, (uint32_t)vec);
        }
        return; }
    case 0x380: LA(pc)->tinit = v; LA(pc)->tstart = CPUK(pc)->tsc; LA(pc)->tlaeuft = v != 0; return;
    case 0x3E0: LA(pc)->tdiv = v & 0xB; return;
    }
    for (int i = 0; i < 7; i++) if (off == (uint32_t)vm_lvt_off[i]) {
        LA(pc)->lvt[i] = v & (i == LVT_TIMER ? 0x700FFu : 0x1F7FFu);
        vm_pic_aktualisieren(pc); return;
    }
}

/* ---- ACPI-Festregister ---- */
static uint32_t vm_pmtimer(vm_pc* pc) { return (uint32_t)((pc->cpu.tsc * 3579545ull / VM_TSC_HZ) & 0xFFFFFFu); }
static uint8_t vm_acpi_io_lesen(vm_pc* pc, uint16_t p) {
    if (p >= VM_PM1_EVT && p < VM_PM1_EVT + 4) { uint32_t v = (uint32_t)pc->pm_sts | ((uint32_t)pc->pm_en << 16); return (uint8_t)(v >> (8 * (p - VM_PM1_EVT))); }
    if (p >= VM_PM1_CNT && p < VM_PM1_CNT + 2) return (uint8_t)((1u >> (8 * (p - VM_PM1_CNT))) & 0xFF);       /* SCI_EN immer gesetzt */
    if (p >= VM_PM_TMR && p < VM_PM_TMR + 4) return (uint8_t)(vm_pmtimer(pc) >> (8 * (p - VM_PM_TMR)));
    return 0xFF;
}
static void vm_acpi_io_schreiben(vm_pc* pc, uint16_t p, uint8_t v) {
    if (p == VM_PM1_EVT) pc->pm_sts &= (uint16_t)~v;
    else if (p == VM_PM1_EVT + 1) pc->pm_sts &= (uint16_t)~((uint16_t)v << 8);
    else if (p == VM_PM1_EVT + 2) pc->pm_en = (uint16_t)((pc->pm_en & 0xFF00) | v);
    else if (p == VM_PM1_EVT + 3) pc->pm_en = (uint16_t)((pc->pm_en & 0xFF) | ((uint16_t)v << 8));
    else if (p == VM_PM1_CNT + 1) { if ((v & 0x20) && ((v >> 2) & 7) == 5) pc->aus_angefordert = 1; }      /* SLP_EN + SLP_TYP S5 */
}

/* ---- ACPI-Tabellen ---- */
static void vm_acpi_sum(uint8_t* t, uint32_t len, uint32_t pos) { t[pos] = 0; uint8_t s = 0; for (uint32_t i = 0; i < len; i++) s = (uint8_t)(s + t[i]); t[pos] = (uint8_t)(0 - s); }
static void vm_acpi_kopf(uint8_t* t, const char* sig, uint32_t len, uint8_t rev) {
    for (int i = 0; i < 4; i++) t[i] = (uint8_t)sig[i];
    __builtin_memcpy(t + 4, &len, 4); t[8] = rev;
    static const char oem[] = "W95OS "; static const char tab[] = "VMTABLE ";
    for (int i = 0; i < 6; i++) t[10 + i] = (uint8_t)oem[i];
    for (int i = 0; i < 8; i++) t[16 + i] = (uint8_t)tab[i];
    t[24] = 1; t[28] = 'W'; t[29] = '9'; t[30] = '5'; t[31] = 'O'; t[32] = 1;
}
static void vm_acpi_gas(uint8_t* g, int raum, int breite, uint64_t adr) { g[0] = (uint8_t)raum; g[1] = (uint8_t)breite; g[2] = 0; g[3] = (uint8_t)(breite == 8 ? 1 : breite == 16 ? 2 : 3); __builtin_memcpy(g + 4, &adr, 8); }
static void vm_acpi_aufbauen(vm_pc* pc) {
    if (pc->ram_groesse < 0x100000) return;
    uint8_t* r = pc->ram;
    uint32_t a_rsdp = VM_ACPI_BASIS, a_xsdt = 0xE1000, a_rsdt = 0xE1100, a_fadt = 0xE1200, a_facs = 0xE1400, a_madt = 0xE1500, a_tpm2 = 0xE1800, a_dsdt = 0xE2000;
    vm_nullen(r + VM_ACPI_BASIS, 0x10000);
    /* DSDT */
    uint32_t dl = (uint32_t)sizeof vm_dsdt_aml;
    __builtin_memcpy(r + a_dsdt, vm_dsdt_aml, dl);
    /* FACS */
    __builtin_memcpy(r + a_facs, "FACS", 4); r[a_facs + 4] = 64; r[a_facs + 32] = 1;
    /* FADT (Revision 3) */
    uint8_t* f = r + a_fadt; uint32_t fl = 244;
    vm_acpi_kopf(f, "FACP", fl, 3);
    __builtin_memcpy(f + 36, &a_facs, 4); __builtin_memcpy(f + 40, &a_dsdt, 4);
    f[44] = 0; f[45] = 1;                                         /* Profil: Desktop */
    f[46] = 9;                                                    /* SCI_INT */
    { uint32_t v = VM_PM1_EVT; __builtin_memcpy(f + 56, &v, 4); v = VM_PM1_CNT; __builtin_memcpy(f + 64, &v, 4); v = VM_PM_TMR; __builtin_memcpy(f + 76, &v, 4); }
    f[88] = 4; f[89] = 2; f[91] = 4;
    f[96] = 0x65; f[98] = 0x03E9 & 0xFF; f[99] = 0x03E9 >> 8; f[97] = 0;       /* P_LVL2_LAT = 101 us, P_LVL3_LAT = 1001 us (nicht unterstuetzt) */
    f[109] = 3;                                                   /* IAPC_BOOT_ARCH: alte Geraete + 8042 */
    { uint32_t fg = 0x35; __builtin_memcpy(f + 112, &fg, 4); }    /* WBINVD, PROC_C1, kein Ein-Aus-/Schlaf-Taster */
    vm_acpi_gas(f + 116, 1, 8, 0xCF9); f[128] = 0x06;             /* RESET_REG */
    { uint64_t v = a_facs; __builtin_memcpy(f + 132, &v, 8); v = a_dsdt; __builtin_memcpy(f + 140, &v, 8); }
    vm_acpi_gas(f + 148, 1, 32, VM_PM1_EVT); vm_acpi_gas(f + 172, 1, 16, VM_PM1_CNT); vm_acpi_gas(f + 208, 1, 32, VM_PM_TMR);
    vm_acpi_sum(f, fl, 9);
    /* MADT */
    uint8_t* m = r + a_madt; uint32_t ml = 44;
    { uint32_t v = VM_LAPIC_BASIS; __builtin_memcpy(m + 36, &v, 4); v = 1; __builtin_memcpy(m + 40, &v, 4); }
    m[ml++] = 0; m[ml++] = 8; m[ml++] = 0; m[ml++] = 0; m[ml++] = 1; m[ml++] = 0; m[ml++] = 0; m[ml++] = 0;         /* Local-APIC 0 */
    if (pc->smp) { m[ml++] = 0; m[ml++] = 8; m[ml++] = 1; m[ml++] = 1; m[ml++] = 1; m[ml++] = 0; m[ml++] = 0; m[ml++] = 0; }   /* Local-APIC 1 (zweiter Kern) */
    m[ml++] = 1; m[ml++] = 12; m[ml++] = 1; m[ml++] = 0;                                                            /* IO-APIC 1 */
    { uint32_t v = VM_IOAPIC_BASIS; __builtin_memcpy(m + ml, &v, 4); ml += 4; v = 0; __builtin_memcpy(m + ml, &v, 4); ml += 4; }
    m[ml++] = 2; m[ml++] = 10; m[ml++] = 0; m[ml++] = 0; { uint32_t v = 2; __builtin_memcpy(m + ml, &v, 4); ml += 4; } m[ml++] = 0; m[ml++] = 0;   /* IRQ0 -> GSI2 */
    m[ml++] = 2; m[ml++] = 10; m[ml++] = 0; m[ml++] = 9; { uint32_t v = 9; __builtin_memcpy(m + ml, &v, 4); ml += 4; } m[ml++] = 0x0D; m[ml++] = 0; /* SCI: IRQ9, Pegel, aktiv hoch */
    vm_acpi_kopf(m, "APIC", ml, 3);
    vm_acpi_sum(m, ml, 9);
    /* DSDT-Kopf pruefen (Pruefsumme steht schon richtig) */
    /* TPM2 (TCG-ACPI): Plattformklasse Client, Startmethode 6 = Speicher-FIFO (TIS) */
    if (pc->tpm_an) {
        uint8_t* tp = r + a_tpm2; uint32_t tl = 52;
        vm_acpi_kopf(tp, "TPM2", tl, 3);
        tp[36] = 0; tp[37] = 0;                                   /* PlatformClass: Client */
        { uint32_t sm = 6; __builtin_memcpy(tp + 48, &sm, 4); }   /* StartMethod */
        vm_acpi_sum(tp, tl, 9);
    }
    /* XSDT / RSDT */
    uint8_t* x = r + a_xsdt; uint32_t xl = 36 + 16 + (pc->tpm_an ? 8 : 0);
    vm_acpi_kopf(x, "XSDT", xl, 1); { uint64_t v = a_fadt; __builtin_memcpy(x + 36, &v, 8); v = a_madt; __builtin_memcpy(x + 44, &v, 8); if (pc->tpm_an) { v = a_tpm2; __builtin_memcpy(x + 52, &v, 8); } }
    vm_acpi_sum(x, xl, 9);
    uint8_t* rs = r + a_rsdt; uint32_t rl = 36 + 8 + (pc->tpm_an ? 4 : 0);
    vm_acpi_kopf(rs, "RSDT", rl, 1); { uint32_t v = a_fadt; __builtin_memcpy(rs + 36, &v, 4); v = a_madt; __builtin_memcpy(rs + 40, &v, 4); if (pc->tpm_an) { v = a_tpm2; __builtin_memcpy(rs + 44, &v, 4); } }
    vm_acpi_sum(rs, rl, 9);
    /* RSDP (Revision 2) */
    uint8_t* p = r + a_rsdp;
    __builtin_memcpy(p, "RSD PTR ", 8); __builtin_memcpy(p + 9, "W95OS ", 6); p[15] = 2;
    __builtin_memcpy(p + 16, &a_rsdt, 4); { uint32_t l = 36; __builtin_memcpy(p + 20, &l, 4); uint64_t v = a_xsdt; __builtin_memcpy(p + 24, &v, 8); }
    vm_acpi_sum(p, 20, 8); vm_acpi_sum(p, 36, 32);
}
#endif
