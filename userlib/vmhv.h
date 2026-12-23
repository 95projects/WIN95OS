/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
#ifndef VMHV_H
#define VMHV_H
/*
 * vmhv.h - Programmseite der Hardware-Virtualisierung (AMD-V, Stufe 2).
 *
 * Der Gast laeuft auf dem echten Prozessor (Kernel: kernel/hv.c). Sein Speicher ist der RAM-Block der virtuellen Maschine;
 * ueber verschachtelte Seitentabellen sieht er ihn als Adressen 0 ... RAM. Alles, was Geraete betrifft, behandelt DIESES
 * Programm mit dem vorhandenen Interpreter: jeder Befehl, der einen Austritt ausloest (Port-Zugriff, Zugriff auf den Bildspeicher
 * A0000-BFFFF, CPUID, MSR, ein BIOS-Dienst), wird einmal im Interpreter ausgefuehrt -- mit denselben Geraetemodellen, derselben
 * BIOS-Nachbildung und denselben Rueckrufen wie ohne Hardware-Virtualisierung. Dazwischen laeuft der Gast mit voller Geschwindigkeit.
 *
 * Unterbrechungen der Geraete (PIT, Tastatur, Platte ...) werden zwischen den Laeufen in den Gast eingespeist.
 * Zeit: der Gast bekommt die echte Zeit (PIT-Takte aus den Systemticks), nicht mehr Zeit je Befehl.
 *
 * Stufe 3: auch UEFI-Firmware und Linux laufen so. Die Firmware ist Programm-Code: ihre Dienste sind kleine Stummel im Gast-RAM
 * (mov al,n / out 0xE9,al / ret); der OUT loest einen Austritt aus, das Programm fuehrt ihn im Interpreter aus und ruft damit
 * dieselben Firmware-Dienste auf wie ohne Hardware. Alles ausserhalb des RAMs (APIC, I/O-APIC, PCI-Fenster) ist unabgebildet
 * und geht ebenso an die Geraetemodelle. Die Uhr kommt aus dem Zeitstempelzaehler des echten Prozessors (feiner als 10 ms),
 * weil Linux den PIT/APIC/TSC gegeneinander eicht.
 *
 * Grenzen (ehrlich): A20 immer an, keine
 * Debug-Haltepunkte (DR0-3), FPU-/SSE-Befehle, die einen Austritt ausloesen, laufen im Interpreter mit dessen eigenem FPU-Zustand,
 * zwei Gast-Prozessoren werden abwechselnd ausgefuehrt. Auf echter AMD-Hardware noch nicht erprobt.
 */
#include <stdint.h>

static int  g_hv_da;                       /* 1 = Gast im Kernel angelegt */
static uint64_t g_hv_n_emul, g_hv_n_hlt, g_hv_n_zeit, g_hv_n_runden;   /* Zaehler (Anzeige) */
static char g_hv_meld[120];                /* nicht leer = Gast angehalten, Text fuer den Nutzer */

static void hvs_von_cpu(const vm_seg* s, struct hv_seg* h) {
    uint32_t lim = s->limit;
    h->sel = s->sel; h->base = s->base; h->limit = lim;
    uint16_t a = s->acc;
    if (s->big) a |= 0x400;
    if (s->lng) a |= 0x200;
    if (lim >= 0x100000u && (lim & 0xFFF) == 0xFFF) a |= 0x800;
    h->attr = a;
}
static void hvs_nach_cpu(const struct hv_seg* h, vm_seg* s) {
    s->sel = h->sel; s->base = h->base; s->limit = h->limit;
    s->acc = (uint8_t)(h->attr & 0xFF); s->big = (h->attr >> 10) & 1; s->lng = (h->attr >> 9) & 1;
    uint8_t t = s->acc, fl = 0;
    if (t & 0x10) {
        if (t & 8) { fl = VM_FL_CODE; if (t & 2) fl |= VM_FL_R; if (t & 4) fl |= VM_FL_CONF; }
        else { fl = VM_FL_R; if (t & 2) fl |= VM_FL_W; if (t & 4) fl |= VM_FL_ED; }
    }
    s->fl = fl;
}

static void hv_von_cpu(vm_cpu* c, struct hv_zustand* z) {
    for (int i = 0; i < 16; i++) z->r[i] = c->r[i];
    z->rip = c->eip; z->rflags = c->eflags;
    hvs_von_cpu(&c->s[VM_ES], &z->es); hvs_von_cpu(&c->s[VM_CS], &z->cs); hvs_von_cpu(&c->s[VM_SS], &z->ss);
    hvs_von_cpu(&c->s[VM_DS], &z->ds); hvs_von_cpu(&c->s[VM_FS], &z->fs); hvs_von_cpu(&c->s[VM_GS], &z->gs);
    hvs_von_cpu(&c->ldt, &z->ldtr); hvs_von_cpu(&c->tr, &z->tr);
    if (!(z->ldtr.attr & 0xFF)) { z->ldtr.attr = 0x82; z->ldtr.limit = 0xFFFF; }
    if (!(z->tr.attr & 0xFF)) { z->tr.attr = 0x8B; z->tr.limit = 0xFFFF; }
    z->gdtr.base = c->gdt_base; z->gdtr.limit = c->gdt_limit; z->gdtr.sel = 0; z->gdtr.attr = 0;
    z->idtr.base = c->idt_base; z->idtr.limit = c->idt_limit; z->idtr.sel = 0; z->idtr.attr = 0;
    z->cr0 = (c->cr0 & ~0x60000000ull) | 0x10;       /* Cache-Sperre/Write-Through des Gastes nicht uebernehmen */
    z->cr2 = c->cr2; z->cr3 = c->cr3; z->cr4 = c->cr4;
    z->efer = (c->efer & ~VM_EFER_LMA) | (c->lma ? VM_EFER_LMA : 0);
    z->dr6 = c->dr[6] ? c->dr[6] : 0xFFFF0FF0ull; z->dr7 = c->dr[7] | 0x400; z->gpat = 0x0007040600070406ull;
    z->star = c->star; z->lstar = c->lstar; z->cstar = c->cstar; z->sfmask = c->sfmask; z->kgsbase = c->kgsbase;
    z->sysenter_cs = c->sysenter_cs; z->sysenter_esp = c->sysenter_esp; z->sysenter_eip = c->sysenter_eip;
    z->cpl = (uint32_t)c->cpl; z->int_shadow = (uint32_t)(c->int_shadow ? 1 : 0);
    z->inj = 0; z->inj_fehlercode = 0; z->irq_fenster = 0;
}
static void hv_nach_cpu(const struct hv_zustand* z, vm_cpu* c) {
    for (int i = 0; i < 16; i++) c->r[i] = z->r[i];
    c->eip = z->rip; c->eflags = (uint32_t)z->rflags;
    hvs_nach_cpu(&z->es, &c->s[VM_ES]); hvs_nach_cpu(&z->cs, &c->s[VM_CS]); hvs_nach_cpu(&z->ss, &c->s[VM_SS]);
    hvs_nach_cpu(&z->ds, &c->s[VM_DS]); hvs_nach_cpu(&z->fs, &c->s[VM_FS]); hvs_nach_cpu(&z->gs, &c->s[VM_GS]);
    hvs_nach_cpu(&z->ldtr, &c->ldt); hvs_nach_cpu(&z->tr, &c->tr);
    if (!(z->cr0 & 1) || (z->rflags & VMF_VM))   /* Real Mode / V86: alle Segmente lesbar und beschreibbar (wie vm_cpu_seg_real), CS zusaetzlich Code */
        for (int i = 0; i < 6; i++) c->s[i].fl = (uint8_t)(VM_FL_R | VM_FL_W | (i == VM_CS ? VM_FL_CODE : 0));
    c->gdt_base = z->gdtr.base; c->gdt_limit = z->gdtr.limit; c->idt_base = z->idtr.base; c->idt_limit = z->idtr.limit;
    c->cr0 = (z->cr0 & ~0x60000000ull) | (c->cr0 & 0x60000000ull);
    c->cr2 = z->cr2; c->cr3 = z->cr3; c->cr4 = z->cr4;
    c->efer = z->efer; c->lma = (z->efer & VM_EFER_LMA) != 0; c->l64 = c->lma && c->s[VM_CS].lng;
    c->dr[6] = z->dr6; c->dr[7] = z->dr7;
    c->star = z->star; c->lstar = z->lstar; c->cstar = z->cstar; c->sfmask = z->sfmask; c->kgsbase = z->kgsbase;
    c->sysenter_cs = z->sysenter_cs; c->sysenter_esp = z->sysenter_esp; c->sysenter_eip = z->sysenter_eip;
    c->cpl = (int)z->cpl; c->int_shadow = (int)z->int_shadow;
    for (int i = 0; i < VM_TLB_N; i++) c->tlb_tag[i] = 0;   /* der Gast hat Seitentabellen/CR3/INVLPG ohne Wissen des Interpreters benutzt */
}

/* Feine Uhr: echter Zeitstempelzaehler, einmal gegen die Systemticks geeicht */
static uint64_t g_hv_tsc_je_takt16;        /* TSC-Schritte je PIT-Takt, 16.16 */
static uint64_t g_hv_tsc_letzt;
static inline uint64_t hv_rdtsc(void) { uint32_t lo, hi; __asm__ volatile("rdtsc" : "=a"(lo), "=d"(hi)); return ((uint64_t)hi << 32) | lo; }
static void hv_uhr_eichen(void) {
    uint64_t t = sys_get_ticks(); while (sys_get_ticks() == t) { }                 /* auf eine Tick-Kante warten */
    uint64_t t0 = sys_get_ticks(), c0 = hv_rdtsc();
    while (sys_get_ticks() < t0 + 5) { }                                            /* 50 ms */
    uint64_t t1 = sys_get_ticks(), c1 = hv_rdtsc();
    uint64_t dt = t1 - t0; if (dt == 0) dt = 1;
    uint64_t takte = dt * 11932ull;                                                 /* 10 ms = 11931.8 PIT-Takte */
    uint64_t je = ((c1 - c0) << 16) / takte;
    if (je < (1ull << 16)) je = 1ull << 16;                                         /* nie schneller als 1 Takt je TSC-Schritt */
    g_hv_tsc_je_takt16 = je; g_hv_tsc_letzt = hv_rdtsc();
}
static void hv_zeit_nachziehen(vm_pc* pc) {
    uint64_t jetzt = hv_rdtsc(), d = jetzt - g_hv_tsc_letzt;
    g_hv_tsc_letzt = jetzt;
    if (!g_hv_tsc_je_takt16) return;
    uint64_t max = (g_hv_tsc_je_takt16 * 119318ull) >> 16;                          /* hoechstens 100 ms auf einmal (Fenster verschoben, Pause ...) */
    if (d > max) d = max;
    uint64_t takte = (d << 16) / g_hv_tsc_je_takt16;
    if (takte) vm_pc_zeit_vor(pc, takte);
}

/* Gast im Kernel anlegen: RAM = der Block der Maschine (muss aus alloc() stammen). Bildspeicher und BIOS-Dienststellen sind Loecher. */
static int vm_hv_start(vm_pc* pc, int ohne_bios) {
    if (g_hv_da) { hv_aufruf(HV_BEFEHL_ENDEN, 0, 0); g_hv_da = 0; }
    struct hv_erzeugen e; uint8_t* z = (uint8_t*)&e; for (unsigned i = 0; i < sizeof e; i++) z[i] = 0;
    e.ram_adresse = (uint64_t)(uintptr_t)pc->ram; e.ram_groesse = pc->ram_groesse & ~4095ull;
    e.anzahl_loecher = ohne_bios ? 1 : 2;                                      /* UEFI/Linux: keine BIOS-Dienststellen */
    e.loecher[0].von = 0xA0000; e.loecher[0].bis = 0xC0000;                    /* VGA */
    e.loecher[1].von = (BIOS_SEG << 4) + (BIOS_STUB & ~0xFFFu); e.loecher[1].bis = e.loecher[1].von + 0x1000;   /* BIOS-Dienststellen (F000:E200 ...) */
    if (pc->cpu.mmio2_hi) { e.loecher[e.anzahl_loecher].von = pc->cpu.mmio2_lo; e.loecher[e.anzahl_loecher].bis = pc->cpu.mmio2_hi; e.anzahl_loecher++; }   /* PCI-/Geraetefenster unter 4 GB */
    int r = hv_aufruf(HV_BEFEHL_ERZEUGEN, &e, 0);
    if (r == 0) { hv_uhr_eichen(); g_hv_da = 1; g_hv_n_emul = g_hv_n_hlt = g_hv_n_zeit = g_hv_n_runden = 0; g_hv_meld[0] = 0; }
    return r;
}
static void vm_hv_ende(void) { if (g_hv_da) { hv_aufruf(HV_BEFEHL_ENDEN, 0, 0); g_hv_da = 0; } }

static void hv_meld(const char* t) { int i = 0; while (t[i] && i < (int)sizeof g_hv_meld - 1) { g_hv_meld[i] = t[i]; i++; } g_hv_meld[i] = 0; }

/* Eine Zeitscheibe des Gastes: dt_ticks = verstrichene Systemticks (10 ms) seit dem letzten Aufruf. */
/* Eine Runde fuer einen Gast-Prozessor (idx 0 = BSP, 1 = zweiter Kern).
 * Rueckgabe: 0 weiter, 1 Schleife beenden (Zeitpunkt, Warten, Fehler, Ausschalten), 2 dieser Kern hat nichts zu tun (HLT). */
static int hv_cpu_runde(vm_pc* pc, vm_cpu* c, int idx, uint64_t t0) {
    struct hv_zustand z;
    int inj = -1, fenster = 0;
    if (c->irq_pending) {
        if ((c->eflags & VMF_IF) && !c->int_shadow) { inj = c->irq_ack(c->ctx); if (inj >= 0) c->halted = 0; }
        else fenster = 1;
    }
    if (c->halted && inj < 0) { g_hv_n_hlt++; return 2; }             /* HLT ohne anstehende Unterbrechung */
    hv_von_cpu(c, &z);
    z.rsv1 = (uint32_t)idx;                                          /* Gast-Prozessor fuer den Kern (eigener FPU-Zustand, eigene Wiederholung) */
    if (inj >= 0) z.inj = 0x80000000u | (uint32_t)inj;               /* Art 0: externe Unterbrechung */
    z.irq_fenster = (uint32_t)fenster;
    int g = hv_aufruf(HV_BEFEHL_LAUFEN, &z, 0);
    g_hv_n_runden++;
    if (g < 0) { hv_meld("Hardware-Virtualisierung: Der Lauf wurde vom System abgelehnt."); return 1; }
    hv_nach_cpu(&z, c);
    if (inj >= 0 && !z.rsv2) c->irq_pending = 1;                     /* nicht angenommen: spaeter weiter */
    switch (g) {
    case HV_G_EMULIEREN:
        g_hv_n_emul++;
        c->irq_pending = 0;                                          /* der Interpreter stellt hier nichts selbst zu */
        hv_zeit_nachziehen(pc);
        pc->cur = idx; vm_cpu_schritt(c); pc->cur = 0;
        if (idx == 0 && pc->warte) return 1;                         /* BIOS wartet auf Taste/Zeit */
        break;
    case HV_G_HLT: c->halted = 1; g_hv_n_hlt++; break;
    case HV_G_ZEIT: g_hv_n_zeit++; return 1;
    case HV_G_IRQFENSTER: break;
    case HV_G_SHUTDOWN: c->shutdown = 1; return 1;
    default: {
        char t[120]; int n = 0; const char* p = (z.exit_code & 0xF0000000u) == 0xE0000000u ? "Hardware-Virtualisierung: Eintritt fehlgeschlagen, Code 0x" : "Hardware-Virtualisierung: unerwarteter Austritt, Code 0x";
        while (*p) t[n++] = *p++;
        for (int i = 7; i >= 0; i--) t[n++] = "0123456789ABCDEF"[(z.exit_code >> (4 * i)) & 15];
        p = ", Info 0x"; while (*p) t[n++] = *p++;
        for (int i = 7; i >= 0; i--) t[n++] = "0123456789ABCDEF"[(z.info1 >> (4 * i)) & 15];
        p = " 0x"; while (*p) t[n++] = *p++;
        for (int i = 7; i >= 0; i--) t[n++] = "0123456789ABCDEF"[(z.info2 >> (4 * i)) & 15];
        t[n++] = '.'; t[n] = 0; hv_meld(t); return 1; }
    }
    (void)t0;
    return 0;
}

static void vm_hv_laufen(vm_pc* pc, uint32_t dt_ticks) {
    vm_cpu* c = &pc->cpu;
    if (!g_hv_da) return;
    pc->warte = 0;
    (void)dt_ticks;
    hv_zeit_nachziehen(pc);                                          /* echte Zeit aus dem Zeitstempelzaehler */
    uint64_t t0 = sys_get_ticks();
    for (int runde = 0; runde < 4000; runde++) {
        if (pc->aus_angefordert || c->shutdown) return;
        if (pc->neustart_angefordert) { pc->neustart_angefordert = 0; if (pc->lx_modus) { pc->aus_angefordert = 2; return; } vm_pc_neustart(pc); }   /* Gast hat zurueckgesetzt */
        int r0 = hv_cpu_runde(pc, c, 0, t0);
        if (r0 == 1) return;
        int r1 = 2;
        if (pc->smp && pc->ap_zustand == 2) {                        /* zweiter Kern: abwechselnd mit dem ersten */
            r1 = hv_cpu_runde(pc, &pc->cpu2, 1, t0);
            if (pc->cpu2.shutdown) { pc->ap_zustand = 0; pc->cpu2.shutdown = 0; }
            if (r1 == 1) return;
        }
        if (r0 == 2 && r1 == 2) return;                              /* beide Kerne warten: Zeit laeuft, spaeter wieder */
        if (sys_get_ticks() != t0) return;
    }
}
#endif
