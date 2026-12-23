/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
#ifndef VMCPU_H
#define VMCPU_H
/*
 * vmcpu.h - x86-Prozessor fuer die virtuelle Maschine (80386 bis x86-64).
 *
 * Reiner Interpreter ohne Abhaengigkeit von Betriebssystem oder libc: laeuft im Programm "Virtuelle Maschine" und in
 * Host-Tests (tools/vmcpu_test.c gegen die Hardware-Testvektoren SingleStepTests/80386, tools/vmcpu_diff.c gegen den
 * echten Prozessor des Hosts, tools/vmcpu_pm_test.c und tools/vmcpu_fpu_test.c).
 *
 * Stand: Real Mode, geschuetzter 32-Bit-Modus mit Paging und V86 (vmcpu_pm.h), Long Mode mit 64-Bit-Registern und
 * 4-stufigem Paging, x87 (vmcpu_fpu.h), 486/Pentium-Befehle. SSE folgt (vmcpu_sse.h).
 *
 * Ausnahmen werden ueber __builtin_longjmp aus dem Befehl heraus geworfen und in vm_cpu_schritt() zugestellt;
 * Befehle schreiben Register erst, nachdem alle Speicherzugriffe gelungen sind (Ausnahme: ESP/EIP werden gesichert).
 */
#include <stdint.h>

enum { VM_ES = 0, VM_CS, VM_SS, VM_DS, VM_FS, VM_GS };
enum { VM_EAX = 0, VM_ECX, VM_EDX, VM_EBX, VM_ESP, VM_EBP, VM_ESI, VM_EDI };
#define VM_RAX 0
#define VM_RCX 1
#define VM_RDX 2
#define VM_RBX 3
#define VM_RSP 4
#define VM_RBP 5
#define VM_RSI 6
#define VM_RDI 7

#define VMF_CF 0x0001u
#define VMF_PF 0x0004u
#define VMF_AF 0x0010u
#define VMF_ZF 0x0040u
#define VMF_SF 0x0080u
#define VMF_TF 0x0100u
#define VMF_IF 0x0200u
#define VMF_DF 0x0400u
#define VMF_OF 0x0800u
#define VMF_IOPL 0x3000u
#define VMF_NT 0x4000u
#define VMF_RF 0x10000u
#define VMF_VM 0x20000u
#define VMF_AC 0x40000u

#define VM_EFER_SCE 0x001ull
#define VM_EFER_LME 0x100ull
#define VM_EFER_LMA 0x400ull
#define VM_EFER_NXE 0x800ull

typedef struct {
    uint64_t base;
    uint32_t limit;            /* limit in Bytes (Granularitaet schon eingerechnet) */
    uint16_t sel;
    uint8_t  acc;              /* Zugriffsbyte des Deskriptors (P, DPL, S, Typ) */
    uint8_t  big;              /* D/B-Bit: 1 = 32 Bit */
    uint8_t  fl;               /* VM_FL_*: Lesen/Schreiben erlaubt, Expand-Down, Code, konformierend */
    uint8_t  lng;              /* L-Bit (nur Code-Segmente): 64-Bit-Code */
} vm_seg;
#define VM_FL_R    1
#define VM_FL_W    2
#define VM_FL_ED   4
#define VM_FL_CODE 8
#define VM_FL_CONF 16
#define VM_TLB_N   1024
#define VM_PHYS_A20 0x000FFFFFFFFFFFFFull   /* A20 an: physische Adressen bis 52 Bit (RAM oberhalb 4 GB) */

typedef struct vm_cpu vm_cpu;
struct vm_cpu {
    uint64_t r[16];
    vm_seg   s[6];
    uint64_t eip;                    /* RIP */
    uint32_t eflags;
    uint64_t cr0, cr2, cr3, cr4;
    uint64_t dr[8];
    uint32_t dr6_pend;               /* waehrend des Befehls getroffene Datenhaltepunkte (Bit i = DRi) */
    uint8_t  dr7_akt;                /* mindestens ein Haltepunkt in DR7 freigegeben */
    uint64_t gdt_base, idt_base;
    uint32_t gdt_limit, idt_limit;
    vm_seg   ldt, tr;
    int      cpl;
    int      halted;
    int      gen;                    /* 3 = 386, 4 = 486, 5 = Pentium, 6 = Pentium Pro und neuer (schaltet Befehle frei) */
    int      int_shadow;             /* 1 = naechster Befehl nach MOV SS / STI laesst keinen Interrupt zu */
    int      a20;                    /* 1 = A20 an */
    uint64_t phys_mask;              /* Adressmaske nach der Uebersetzung (A20) */

    /* Speicher: ein RAM-Block ab 0; Zugriffe ausserhalb oder im Loch [mmio_lo, mmio_hi) gehen an die Rueckrufe */
    uint8_t* ram;
    uint64_t ram_size;
    uint64_t mmio_lo, mmio_hi;
    uint64_t mmio2_lo, mmio2_hi;     /* zweites Loch (PCI-Fenster unterhalb 4 GB, wenn mehr als 3 GB RAM da sind); 0/0 = keins */
    void*    ctx;
    uint32_t (*mmio_r)(void* ctx, uint32_t phys, int sz);
    void     (*mmio_w)(void* ctx, uint32_t phys, uint32_t v, int sz);
    uint32_t (*io_r)(void* ctx, uint16_t port, int sz);
    void     (*io_w)(void* ctx, uint16_t port, uint32_t v, int sz);
    int      (*irq_ack)(void* ctx);  /* liefert Vektor des anstehenden Hardware-Interrupts, -1 = keiner (nur bei IF=1 gefragt) */
    int      irq_pending;            /* 1 = es koennte etwas anstehen (spart den Aufruf) */
    int      (*hle)(void* ctx, vm_cpu* c, uint32_t cs, uint32_t eip);   /* Einspruch vor jedem Befehl: !=0 = behandelt (BIOS) */
    int      hle_an;

    /* Long Mode */
    uint64_t efer, star, lstar, cstar, sfmask, kgsbase, sysenter_cs, sysenter_esp, sysenter_eip, cr8;
    uint32_t apic_id, ncpu;                      /* fuer CPUID (Kerne-Topologie) */
    uint32_t cpuid_edx_extra, cpuid_ecx_extra;   /* zusaetzliche CPUID-Merkmale (SSE usw.), vom Geraeteteil gesetzt */
    int      lma;                    /* EFER.LMA */
    int      l64;                    /* lma und CS.L: 64-Bit-Befehlsmodus */

    /* intern */
    void*    jb[5];
    int      exc_vec, exc_err, exc_has_err, in_exc;
    int      exc_vorher;
    uint64_t eip0, esp0, cs_eip0;
    uint64_t zaehler;                /* ausgefuehrte Befehle */
    int      shutdown;
    /* Befehlszustand */
    int      osz32, asz, segpre, rep, lock, rex;
    uint64_t tsc;                    /* Zeitstempelzaehler (RDTSC), zaehlt ausgefuehrte Befehle + vom Geraeteteil addierte Leerlaufzeit */
    uint32_t msr_i[24]; uint64_t msr_v[24]; int msr_n;   /* gespeicherte MSRs */
    int      fpu;                    /* 1 = x87 vorhanden (CPUID meldet es) */
    uint16_t fcw, fsw, fop, fcs, fds; uint32_t fip, fdp; uint8_t fempty;   /* x87-Zustand */
    long double fst[8] __attribute__((aligned(16)));                          /* x87-Register (physisch) */
    uint64_t xmm[32] __attribute__((aligned(16)));   /* XMM0..15 (je 2 x 64 Bit) */
    uint32_t mxcsr;
    const uint8_t* fp; uint32_t fn; uint64_t fe;   /* Befehlsabruf-Schnellpfad: Zeiger auf die naechsten Befehlsbytes, Anzahl bis Seiten-/Limitende, erwartetes EIP */
    int      o66;                    /* Praefix 66 vorhanden (Befehlszustand) */
    int      sup;                    /* 1 = impliziter Systemzugriff (Deskriptoren, TSS): wie CPL 0 */
    uint64_t tlb_tag[VM_TLB_N];      /* Seitennummer + 1, 0 = leer */
    uint64_t tlb_pg[VM_TLB_N];       /* physische Seitenadresse */
    uint8_t  tlb_fl[VM_TLB_N];       /* 1 User lesen, 2 User schreiben, 4 System lesen, 8 System schreiben, 16 nicht ausfuehrbar */
};

/* ---------------------------------------------------------------- Schnittstelle */
void     vm_cpu_reset(vm_cpu* c);
uint32_t vm_cpu_laufen(vm_cpu* c, uint32_t max, const int* s1, const int* s2, const int* s3, int* stopp);   /* Stapellauf, siehe vmcpu_exec.h */
int      vm_cpu_schritt(vm_cpu* c);               /* ein Befehl (inkl. kompletter REP-Schleife) oder Ausnahme/Interrupt-Zustellung; 0 = ok */
uint32_t vm_cpu_lesen(vm_cpu* c, int seg, uint32_t off, int sz);   /* logischer Zugriff fuer das BIOS (ohne Ausnahmen: 0 bei Fehler) */
void     vm_cpu_schreiben(vm_cpu* c, int seg, uint32_t off, uint32_t v, int sz);
void     vm_cpu_seg_real(vm_cpu* c, int seg, uint16_t sel);   /* setzt Basis, Grenze 64 KB, Standardattribute */
void     vm_cpu_int_real(vm_cpu* c, int vec);     /* Software-Interrupt wie INT n im Real Mode (fuer das BIOS) */

/* ================================================================ Implementierung */
#ifdef VMCPU_IMPL

typedef uint64_t vm_u;
typedef unsigned __int128 vm_u128;

static const uint8_t vm_parity_tab[256] = {
#define P2(n) n, n ^ 1, n ^ 1, n
#define P4(n) P2(n), P2(n ^ 1), P2(n ^ 1), P2(n)
#define P6(n) P4(n), P4(n ^ 1), P4(n ^ 1), P4(n)
    P6(1), P6(0), P6(0), P6(1)
#undef P2
#undef P4
#undef P6
};
#define PF_OF(v) (vm_parity_tab[(uint8_t)(v)] ? VMF_PF : 0)

static void vm_exc(vm_cpu* c, int vec, int err, int has_err) __attribute__((noreturn, noinline));
static void vm_exc(vm_cpu* c, int vec, int err, int has_err) {
    c->exc_vec = vec; c->exc_err = err; c->exc_has_err = has_err;
    __builtin_longjmp(c->jb, 1);
}
#define EXC_DE(c) vm_exc(c, 0, 0, 0)
#define EXC_UD(c) vm_exc(c, 6, 0, 0)
#define EXC_GP(c, e) vm_exc(c, 13, e, 1)
#define EXC_SS(c, e) vm_exc(c, 12, e, 1)
#define EXC_NP(c, e) vm_exc(c, 11, e, 1)
#define EXC_TS(c, e) vm_exc(c, 10, e, 1)
#define EXC_PF(c, e) vm_exc(c, 14, e, 1)

/* ---------------------------------------------------------------- Speicher */
static inline int vm_pg(vm_cpu* c) { return (c->cr0 & 0x80000000u) != 0; }

/* lineare -> physische Adresse; acc: 0 lesen, 1 schreiben, 2 Befehl holen */
static uint64_t vm_walk(vm_cpu* c, uint64_t lin, int acc) __attribute__((noinline));
static inline uint64_t vm_phys(vm_cpu* c, uint64_t lin, int acc) {
    if (__builtin_expect(!vm_pg(c), 1)) return lin & c->phys_mask;
    uint64_t pg = lin >> 12; uint32_t i = (uint32_t)pg & (VM_TLB_N - 1);
    if (c->tlb_tag[i] == pg + 1) {
        int user = (c->cpl == 3) && !c->sup;
        uint8_t need = user ? (acc == 1 ? 2 : 1) : (acc == 1 ? 8 : 4);
        uint8_t f = c->tlb_fl[i];
        if ((f & need) && !(acc == 2 && (f & 16))) return (c->tlb_pg[i] | (lin & 0xFFF)) & c->phys_mask;
    }
    return vm_walk(c, lin, acc) & c->phys_mask;
}

static inline int vm_ram_ok(vm_cpu* c, uint64_t p, int sz) {
    return (p + (uint64_t)sz <= c->ram_size) && !(p < c->mmio_hi && p + (uint64_t)sz > c->mmio_lo) && !(p < c->mmio2_hi && p + (uint64_t)sz > c->mmio2_lo);
}

static uint64_t vm_pr_slow(vm_cpu* c, uint64_t p, int sz) __attribute__((noinline));
static uint64_t vm_pr_slow(vm_cpu* c, uint64_t p, int sz) {
    if (sz == 8) return vm_pr_slow(c, p, 4) | (vm_pr_slow(c, p + 4, 4) << 32);
    if (vm_ram_ok(c, p, sz)) {
        if (sz == 1) return c->ram[p];
        if (sz == 2) { uint16_t v; __builtin_memcpy(&v, c->ram + p, 2); return v; }
        uint32_t v; __builtin_memcpy(&v, c->ram + p, 4); return v;
    }
    if (!(p >> 32) && c->mmio_r) return c->mmio_r(c->ctx, (uint32_t)p, sz);
    return sz == 1 ? 0xFF : sz == 2 ? 0xFFFF : 0xFFFFFFFFu;
}
static inline __attribute__((always_inline)) uint64_t vm_pr(vm_cpu* c, uint64_t p, int sz) {
    if (__builtin_expect(sz != 8 && vm_ram_ok(c, p, sz), 1)) {
        if (sz == 1) return c->ram[p];
        if (sz == 2) { uint16_t v; __builtin_memcpy(&v, c->ram + p, 2); return v; }
        uint32_t v; __builtin_memcpy(&v, c->ram + p, 4); return v;
    }
    return vm_pr_slow(c, p, sz);
}
static void vm_pw_slow(vm_cpu* c, uint64_t p, uint64_t v, int sz) __attribute__((noinline));
static void vm_pw_slow(vm_cpu* c, uint64_t p, uint64_t v, int sz) {
    if (sz == 8) { vm_pw_slow(c, p, (uint32_t)v, 4); vm_pw_slow(c, p + 4, v >> 32, 4); return; }
    if (vm_ram_ok(c, p, sz)) {
        if (sz == 1) c->ram[p] = (uint8_t)v;
        else if (sz == 2) { uint16_t w = (uint16_t)v; __builtin_memcpy(c->ram + p, &w, 2); }
        else { uint32_t w = (uint32_t)v; __builtin_memcpy(c->ram + p, &w, 4); }
        return;
    }
    if (!(p >> 32) && c->mmio_w) c->mmio_w(c->ctx, (uint32_t)p, (uint32_t)v, sz);
}
static inline __attribute__((always_inline)) void vm_pw(vm_cpu* c, uint64_t p, uint64_t v, int sz) {
    if (__builtin_expect(sz != 8 && vm_ram_ok(c, p, sz), 1)) {
        if (sz == 1) c->ram[p] = (uint8_t)v;
        else if (sz == 2) { uint16_t w = (uint16_t)v; __builtin_memcpy(c->ram + p, &w, 2); }
        else { uint32_t w = (uint32_t)v; __builtin_memcpy(c->ram + p, &w, 4); }
        return;
    }
    vm_pw_slow(c, p, v, sz);
}

/* Zugriff ueber lineare Adresse; Seitenueberschreitung und Randfaelle Byte fuer Byte */
static uint64_t vm_lr_x(vm_cpu* c, uint64_t lin, int sz, int acc) __attribute__((noinline));
static uint64_t vm_lr_x(vm_cpu* c, uint64_t lin, int sz, int acc) {
    uint64_t v = 0;
    for (int i = sz - 1; i >= 0; i--) v = (v << 8) | vm_pr(c, vm_phys(c, lin + (uint64_t)i, acc), 1);
    return v;
}
static inline __attribute__((always_inline)) uint64_t vm_lr_a(vm_cpu* c, uint64_t lin, int sz, int acc) {
    if (__builtin_expect(sz > 1 && ((lin & 0xFFF) + (uint64_t)sz > 0x1000), 0)) return vm_lr_x(c, lin, sz, acc);
    return vm_pr(c, vm_phys(c, lin, acc), sz);
}
static inline uint64_t vm_lr(vm_cpu* c, uint64_t lin, int sz) { return vm_lr_a(c, lin, sz, 0); }
static void vm_lw_x(vm_cpu* c, uint64_t lin, uint64_t v, int sz) __attribute__((noinline));
static void vm_lw_x(vm_cpu* c, uint64_t lin, uint64_t v, int sz) {
    uint64_t ph[8];
    for (int i = 0; i < sz; i++) ph[i] = vm_phys(c, lin + (uint64_t)i, 1);   /* erst alle Adressen pruefen (Seitenfehler), dann schreiben */
    for (int i = 0; i < sz; i++) vm_pw(c, ph[i], (v >> (8 * i)) & 0xFF, 1);
}
static inline __attribute__((always_inline)) void vm_lw(vm_cpu* c, uint64_t lin, uint64_t v, int sz) {
    if (__builtin_expect(sz > 1 && ((lin & 0xFFF) + (uint64_t)sz > 0x1000), 0)) { vm_lw_x(c, lin, v, sz); return; }
    vm_pw(c, vm_phys(c, lin, 1), v, sz);
}

/* logischer Zugriff mit Limit-/Rechtepruefung; acc: 0 lesen, 1 schreiben, 2 Befehl holen */
static inline uint64_t vm_chk0(vm_cpu* c, int sg, uint64_t off, int sz, int acc) {
    vm_seg* s = &c->s[sg];
    if (__builtin_expect(c->l64, 0)) {
        uint64_t a = off + (sg >= VM_FS ? s->base : 0);
        uint64_t t = a >> 47;
        if (t != 0 && t != 0x1FFFF) { if (sg == VM_SS) EXC_SS(c, 0); else EXC_GP(c, 0); }
        return a;
    }
    int bad;
    if (__builtin_expect(s->fl & VM_FL_ED, 0)) {
        uint64_t max = s->big ? 0xFFFFFFFFull : 0xFFFFull;
        bad = off <= s->limit || off > max || (uint64_t)(sz - 1) > max - off;
    } else bad = off > s->limit || (uint64_t)(sz - 1) > (uint64_t)s->limit - off;
    if (acc == 1) bad |= !(s->fl & VM_FL_W); else if (acc == 0) bad |= !(s->fl & VM_FL_R);
    if (__builtin_expect(bad, 0)) { if (sg == VM_SS) EXC_SS(c, 0); else EXC_GP(c, 0); }
    return (uint32_t)(s->base + off);
}
/* Datenhaltepunkte (DR0-DR3): Treffer merken, die Falle (#DB) wird nach dem Befehl zugestellt */
static void vm_dr_daten(vm_cpu* c, uint64_t lin, int sz, int acc) {
    uint64_t d7 = c->dr[7];
    for (int i = 0; i < 4; i++) {
        if (!((d7 >> (2 * i)) & 3)) continue;
        int rw = (int)((d7 >> (16 + 4 * i)) & 3), ln = (int)((d7 >> (18 + 4 * i)) & 3);
        if (rw == 0 || rw == 2) continue;                      /* Befehl bzw. E/A */
        if (rw == 1 && acc != 1) continue;                     /* nur Schreiben */
        uint64_t len = ln == 0 ? 1 : ln == 1 ? 2 : ln == 3 ? 4 : 8, a = c->dr[i] & ~(len - 1);
        if (lin < a + len && lin + (uint64_t)sz > a) c->dr6_pend |= 1u << i;
    }
}
static inline uint64_t vm_chk(vm_cpu* c, int sg, uint64_t off, int sz, int acc) {
    uint64_t lin = vm_chk0(c, sg, off, sz, acc);
    if (__builtin_expect(c->dr7_akt, 0) && acc != 2) vm_dr_daten(c, lin, sz, acc);
    return lin;
}
static inline uint64_t vm_rd(vm_cpu* c, int sg, uint64_t off, int sz) { return vm_lr(c, vm_chk(c, sg, off, sz, 0), sz); }
static inline void vm_wr(vm_cpu* c, int sg, uint64_t off, uint64_t v, int sz) { vm_lw(c, vm_chk(c, sg, off, sz, 1), v, sz); }

uint32_t vm_cpu_lesen(vm_cpu* c, int seg, uint32_t off, int sz) { return (uint32_t)vm_lr(c, c->s[seg].base + off, sz); }
void vm_cpu_schreiben(vm_cpu* c, int seg, uint32_t off, uint32_t v, int sz) { vm_lw(c, c->s[seg].base + off, v, sz); }

void vm_cpu_seg_real(vm_cpu* c, int sg, uint16_t sel) {
    vm_seg* s = &c->s[sg];
    s->sel = sel; s->base = (uint32_t)sel << 4;
    if (sg == VM_CS) { s->limit = 0xFFFF; s->big = 0; s->lng = 0; s->acc = 0x9B; s->fl = VM_FL_R | VM_FL_W | VM_FL_CODE; }
    else { s->limit = 0xFFFF; s->big = 0; s->acc = 0x93; s->fl = VM_FL_R | VM_FL_W; }
    if (sg == VM_CS) { c->cpl = (c->eflags & VMF_VM) ? 3 : 0; c->l64 = 0; }
}

/* Schnellpfad fuer den Befehlsabruf: uebersetzt EIP einmal je Befehl, ohne Seitenfehler auszuloesen (Fehlschlag -> fn = 0, der
 * normale Pfad holt dann nach und fuellt die TLB). Gilt nur innerhalb von vm_exec. */
static inline void vm_fetch_prep(vm_cpu* c) {
    c->fn = 0;
    vm_seg* s = &c->s[VM_CS];
    uint64_t lin, rest;
    if (__builtin_expect(c->l64, 0)) {
        uint64_t t = c->eip >> 47; if (t != 0 && t != 0x1FFFF) return;
        lin = c->eip; rest = 0x1000;
    } else {
        if (c->eip > s->limit || (s->fl & VM_FL_ED)) return;
        lin = (uint32_t)(s->base + c->eip); rest = (uint64_t)s->limit - c->eip + 1;
    }
    uint64_t p;
    if (!vm_pg(c)) p = lin & c->phys_mask;
    else {
        uint64_t pg = lin >> 12; uint32_t i = (uint32_t)pg & (VM_TLB_N - 1);
        if (c->tlb_tag[i] != pg + 1) return;
        int user = (c->cpl == 3) && !c->sup;
        uint8_t f = c->tlb_fl[i];
        if (!(f & (user ? 1 : 4)) || (f & 16)) return;
        p = (c->tlb_pg[i] | (lin & 0xFFF)) & c->phys_mask;
    }
    uint64_t pr = 0x1000 - (lin & 0xFFF); if (rest > pr) rest = pr;
    if (p + rest > c->ram_size || (p < c->mmio_hi && p + rest > c->mmio_lo) || (p < c->mmio2_hi && p + rest > c->mmio2_lo)) return;
    c->fp = c->ram + p; c->fn = (uint32_t)rest; c->fe = c->eip;
}

/* Befehlsbytes holen (CS, EIP) */
static uint64_t vm_fetch_slow(vm_cpu* c, int sz) __attribute__((noinline));
static uint64_t vm_fetch_slow(vm_cpu* c, int sz) {
    uint64_t v = vm_lr_a(c, vm_chk(c, VM_CS, c->eip, sz, 2), sz, 2);
    c->eip += (uint64_t)sz;
    if (!c->l64) c->eip = (uint32_t)c->eip;
    return v;
}
static inline uint64_t vm_fetch(vm_cpu* c, int sz) {
    if (__builtin_expect(c->fn >= (uint32_t)sz && c->eip == c->fe, 1)) {
        uint64_t v;
        if (sz == 1) v = c->fp[0];
        else if (sz == 2) { uint16_t w; __builtin_memcpy(&w, c->fp, 2); v = w; }
        else if (sz == 4) { uint32_t w; __builtin_memcpy(&w, c->fp, 4); v = w; }
        else __builtin_memcpy(&v, c->fp, 8);
        c->fp += sz; c->fn -= (uint32_t)sz; c->eip += (uint64_t)sz;
        if (!c->l64) c->eip = (uint32_t)c->eip;
        c->fe = c->eip;
        return v;
    }
    return vm_fetch_slow(c, sz);
}
#define FETCH8(c) ((uint8_t)vm_fetch(c, 1))
#define FETCH16(c) ((uint16_t)vm_fetch(c, 2))
#define FETCH32(c) ((uint32_t)vm_fetch(c, 4))
#define FETCH64(c) vm_fetch(c, 8)

/* Stapel */
static inline int vm_ssz(vm_cpu* c) { return c->s[VM_SS].big ? 4 : 2; }
/* aktueller Stapelzeiger als Offset in SS */
static inline uint64_t vm_sp(vm_cpu* c) { return c->l64 ? c->r[VM_ESP] : c->s[VM_SS].big ? (uint32_t)c->r[VM_ESP] : (c->r[VM_ESP] & 0xFFFF); }
static inline void vm_set_sp(vm_cpu* c, uint64_t sp) {
    if (c->l64) c->r[VM_ESP] = sp;
    else if (c->s[VM_SS].big) c->r[VM_ESP] = (uint32_t)sp;
    else c->r[VM_ESP] = (c->r[VM_ESP] & ~0xFFFFull) | (sp & 0xFFFF);
}
static void vm_push(vm_cpu* c, uint64_t v, int sz) {
    uint64_t sp = vm_sp(c) - (uint64_t)sz;
    if (!c->l64) sp &= c->s[VM_SS].big ? 0xFFFFFFFFull : 0xFFFFull;
    vm_wr(c, VM_SS, sp, v, sz); vm_set_sp(c, sp);
}
/* POP Sreg: liest nur ein Wort, ESP wird aber um die Operandengroesse erhoeht (386) */
static uint64_t vm_pop_w(vm_cpu* c, int sz) {
    uint64_t sp = vm_sp(c);
    uint64_t v = vm_rd(c, VM_SS, sp, 2);
    sp += (uint64_t)sz; if (!c->l64) sp &= c->s[VM_SS].big ? 0xFFFFFFFFull : 0xFFFFull;
    vm_set_sp(c, sp);
    return v;
}
static uint64_t vm_pop(vm_cpu* c, int sz) {
    uint64_t sp = vm_sp(c);
    uint64_t v = vm_rd(c, VM_SS, sp, sz);
    sp += (uint64_t)sz; if (!c->l64) sp &= c->s[VM_SS].big ? 0xFFFFFFFFull : 0xFFFFull;
    vm_set_sp(c, sp);
    return v;
}

/* ---------------------------------------------------------------- Register-Zugriff */
static inline uint64_t vm_getreg(vm_cpu* c, int n, int sz) {
    if (sz == 8) return c->r[n];
    if (sz == 4) return (uint32_t)c->r[n];
    if (sz == 2) return c->r[n] & 0xFFFF;
    if (n < 4 || n >= 8 || c->rex) return c->r[n] & 0xFF;
    return (c->r[n - 4] >> 8) & 0xFF;
}
static inline void vm_setreg(vm_cpu* c, int n, uint64_t v, int sz) {
    if (sz == 8) c->r[n] = v;
    else if (sz == 4) c->r[n] = (uint32_t)v;
    else if (sz == 2) c->r[n] = (c->r[n] & ~0xFFFFull) | (v & 0xFFFF);
    else if (n < 4 || n >= 8 || c->rex) c->r[n] = (c->r[n] & ~0xFFull) | (v & 0xFF);
    else c->r[n - 4] = (c->r[n - 4] & ~0xFF00ull) | ((v & 0xFF) << 8);
}

/* ---------------------------------------------------------------- ModRM */
typedef struct { int mod, reg, rm; int ismem; int sg; uint64_t off; int esp_base; } vm_ea;

/* imm = Anzahl der Befehlsbytes hinter dem ModRM-Feld (fuer RIP-relative Adressen) */
static void vm_modrm_i(vm_cpu* c, vm_ea* e, int imm) {
    uint8_t m = FETCH8(c);
    int rexr = (c->rex & 4) ? 8 : 0, rexx = (c->rex & 2) ? 8 : 0, rexb = (c->rex & 1) ? 8 : 0;
    e->mod = m >> 6; e->reg = ((m >> 3) & 7) | rexr; e->rm = (m & 7) | rexb; e->esp_base = 0;
    if (e->mod == 3) { e->ismem = 0; if (c->lock) EXC_UD(c); return; }
    e->ismem = 1;
    int sg = VM_DS; uint64_t off = 0;
    int rm = m & 7;
    if (c->asz == 2) {
        uint16_t bx = (uint16_t)c->r[VM_EBX], bp = (uint16_t)c->r[VM_EBP], si = (uint16_t)c->r[VM_ESI], di = (uint16_t)c->r[VM_EDI];
        switch (rm) {
        case 0: off = (uint16_t)(bx + si); break;
        case 1: off = (uint16_t)(bx + di); break;
        case 2: off = (uint16_t)(bp + si); sg = VM_SS; break;
        case 3: off = (uint16_t)(bp + di); sg = VM_SS; break;
        case 4: off = si; break;
        case 5: off = di; break;
        case 6: if (e->mod == 0) { off = FETCH16(c); } else { off = bp; sg = VM_SS; } break;
        default: off = bx; break;
        }
        if (e->mod == 1) off = (uint16_t)(off + (int16_t)(int8_t)FETCH8(c));
        else if (e->mod == 2) off = (uint16_t)(off + FETCH16(c));
        e->rm = rm;
    } else {
        uint64_t base = 0;
        int riprel = 0;
        if (rm == 4) {
            uint8_t sib = FETCH8(c);
            int sc = sib >> 6, idx = ((sib >> 3) & 7) | rexx, b = sib & 7;
            uint64_t ix = (idx == 4) ? 0 : c->r[idx];
            if (b == 5 && e->mod == 0) { base = (uint64_t)(int64_t)(int32_t)FETCH32(c); }
            else { base = c->r[b | rexb]; if (b == 4 || b == 5) sg = VM_SS; if (b == 4) e->esp_base = 1; }
            if (idx == 4 && c->gen == 3 && !c->l64 && !(b == 5 && e->mod == 0)) off = base << sc;     /* ungueltige SIB-Form beim 386: Skalierung wirkt auf die Basis (wie die Hardware) */
            else off = base + (ix << sc);
        } else if (rm == 5 && e->mod == 0) {
            off = (uint64_t)(int64_t)(int32_t)FETCH32(c);
            if (c->l64) riprel = 1;
        } else {
            off = c->r[rm | rexb];
            if (rm == 5) sg = VM_SS;
        }
        if (e->mod == 1) off += (uint64_t)(int64_t)(int8_t)FETCH8(c);
        else if (e->mod == 2) off += (uint64_t)(int64_t)(int32_t)FETCH32(c);
        if (riprel) off += c->eip + (uint64_t)imm;
        if (c->asz == 4) off = (uint32_t)off;
    }
    if (c->segpre >= 0) sg = c->segpre;
    e->sg = sg; e->off = off;
}
static inline void vm_modrm(vm_cpu* c, vm_ea* e) { vm_modrm_i(c, e, 0); }
static inline uint64_t vm_ea_get(vm_cpu* c, vm_ea* e, int sz) {
    return e->ismem ? vm_rd(c, e->sg, e->off, sz) : vm_getreg(c, e->rm, sz);
}
static inline void vm_ea_put(vm_cpu* c, vm_ea* e, uint64_t v, int sz) {
    if (e->ismem) vm_wr(c, e->sg, e->off, v, sz); else vm_setreg(c, e->rm, v, sz);
}

/* ---------------------------------------------------------------- Flags / ALU */
#define MSK(sz) ((sz) == 1 ? 0xFFull : (sz) == 2 ? 0xFFFFull : (sz) == 4 ? 0xFFFFFFFFull : ~0ull)
#define SGN(sz) ((sz) == 1 ? 0x80ull : (sz) == 2 ? 0x8000ull : (sz) == 4 ? 0x80000000ull : 0x8000000000000000ull)
#define ARITH_FL (VMF_CF | VMF_PF | VMF_AF | VMF_ZF | VMF_SF | VMF_OF)

static inline void vm_szp(vm_cpu* c, uint64_t r, int sz) {
    uint32_t f = c->eflags & ~(VMF_PF | VMF_ZF | VMF_SF);
    f |= PF_OF(r);
    if ((r & MSK(sz)) == 0) f |= VMF_ZF;
    if (r & SGN(sz)) f |= VMF_SF;
    c->eflags = f;
}

/* op: 0 add 1 or 2 adc 3 sbb 4 and 5 sub 6 xor 7 cmp; liefert Ergebnis (bei cmp: Ergebnis der Subtraktion) */
static uint64_t vm_alu(vm_cpu* c, int op, uint64_t a, uint64_t b, int sz) {
    uint64_t m = MSK(sz), s = SGN(sz), r;
    uint32_t f = c->eflags & ~ARITH_FL;
    a &= m; b &= m;
    switch (op) {
    case 0: case 2: {
        uint64_t cin = (op == 2) ? (c->eflags & VMF_CF) : 0;
        vm_u128 t = (vm_u128)a + b + cin;
        r = (uint64_t)t & m;
        if ((t >> (sz * 8)) != 0) f |= VMF_CF;
        if ((a ^ b ^ r) & 0x10) f |= VMF_AF;
        if ((~(a ^ b) & (a ^ r)) & s) f |= VMF_OF;
        break; }
    case 3: case 5: case 7: {
        uint64_t cin = (op == 3) ? (c->eflags & VMF_CF) : 0;
        r = (a - b - cin) & m;
        if (a < b || (a == b && cin)) f |= VMF_CF;
        if ((a ^ b ^ r) & 0x10) f |= VMF_AF;
        if (((a ^ b) & (a ^ r)) & s) f |= VMF_OF;
        break; }
    case 1: r = a | b; break;
    case 4: r = a & b; break;
    default: r = a ^ b; break;
    }
    f |= PF_OF(r);
    if (r == 0) f |= VMF_ZF;
    if (r & s) f |= VMF_SF;
    c->eflags = f;
    return r;
}

static inline uint64_t vm_inc(vm_cpu* c, uint64_t a, int sz) {
    uint32_t cf = c->eflags & VMF_CF;
    uint64_t r = vm_alu(c, 0, a, 1, sz);
    c->eflags = (c->eflags & ~VMF_CF) | cf;
    return r;
}
static inline uint64_t vm_dec(vm_cpu* c, uint64_t a, int sz) {
    uint32_t cf = c->eflags & VMF_CF;
    uint64_t r = vm_alu(c, 5, a, 1, sz);
    c->eflags = (c->eflags & ~VMF_CF) | cf;
    return r;
}

/* Schiebe- und Drehbefehle (op = reg-Feld 0..7: rol ror rcl rcr shl shr sal sar) */
static uint64_t vm_shift(vm_cpu* c, int op, uint64_t a, unsigned cnt, int sz) {
    uint64_t m = MSK(sz), s = SGN(sz);
    int bits = sz * 8;
    cnt &= (sz == 8) ? 63u : 31u;
    if (cnt == 0) return a & m;
    a &= m;
    uint32_t f = c->eflags;
    uint64_t r = a;
    switch (op) {
    case 0: { /* ROL */
        unsigned n = cnt % (unsigned)bits;
        r = n ? (((a << n) | (a >> (bits - n))) & m) : a;
        f = (f & ~(VMF_CF | VMF_OF)) | (r & 1 ? VMF_CF : 0);
        if (((r >> (bits - 1)) & 1) ^ (r & 1)) f |= VMF_OF;
        break; }
    case 1: { /* ROR */
        unsigned n = cnt % (unsigned)bits;
        r = n ? (((a >> n) | (a << (bits - n))) & m) : a;
        f = (f & ~(VMF_CF | VMF_OF)) | ((r & s) ? VMF_CF : 0);
        if (((r >> (bits - 1)) & 1) ^ ((r >> (bits - 2)) & 1)) f |= VMF_OF;
        break; }
    case 2: { /* RCL */
        unsigned n = cnt % (unsigned)(bits + 1);
        uint64_t cf = f & VMF_CF;
        for (unsigned i = 0; i < n; i++) { uint64_t out = (r & s) ? 1 : 0; r = ((r << 1) | cf) & m; cf = out; }
        f = (f & ~(VMF_CF | VMF_OF)) | (cf ? VMF_CF : 0);
        if (((r >> (bits - 1)) & 1) ^ cf) f |= VMF_OF;
        break; }
    case 3: { /* RCR */
        unsigned n = cnt % (unsigned)(bits + 1);
        uint64_t cf = f & VMF_CF;
        uint64_t of0 = ((a >> (bits - 1)) & 1) ^ (cf ? 1 : 0);
        for (unsigned i = 0; i < n; i++) { uint64_t out = r & 1; r = (r >> 1) | (cf ? s : 0); cf = out; }
        f = (f & ~(VMF_CF | VMF_OF)) | (cf ? VMF_CF : 0);
        if (of0) f |= VMF_OF;
        break; }
    case 4: case 6: { /* SHL */
        vm_u128 t = (vm_u128)a << cnt;
        r = (uint64_t)t & m;
        f &= ~ARITH_FL;
        if ((t >> bits) & 1) f |= VMF_CF;
        if (((r >> (bits - 1)) & 1) ^ ((f & VMF_CF) ? 1 : 0)) f |= VMF_OF;
        c->eflags = f; vm_szp(c, r, sz); return r; }
    case 5: { /* SHR */
        r = (cnt >= (unsigned)bits && sz < 4) ? 0 : (a >> cnt);
        f &= ~ARITH_FL;
        if (cnt <= (unsigned)bits && ((a >> (cnt - 1)) & 1)) f |= VMF_CF;
        if (a & s) f |= VMF_OF;
        c->eflags = f; vm_szp(c, r, sz); return r; }
    default: { /* SAR */
        int64_t sa = sz == 1 ? (int64_t)(int8_t)a : sz == 2 ? (int64_t)(int16_t)a : sz == 4 ? (int64_t)(int32_t)a : (int64_t)a;
        unsigned n = cnt > 63 ? 63 : cnt;
        int64_t t = sa >> n;
        r = (uint64_t)t & m;
        f &= ~ARITH_FL;
        if ((sa >> (cnt - 1 > 63 ? 63 : cnt - 1)) & 1) f |= VMF_CF;
        c->eflags = f; vm_szp(c, r, sz); return r; }
    }
    c->eflags = f;
    return r;
}

/* Parity/AF der Rotationen bleiben unveraendert (nur CF/OF definiert) */

#include "vmcpu_exec.h"
#endif /* VMCPU_IMPL */
#endif /* VMCPU_H */
