/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
#include "svm.h"
#include "virt.h"
#include "pmm.h"
#include "string.h"

/*
 * Hardware-Virtualisierung, Stufe 1 (AMD-V / SVM): ein winziger Real-Mode-Gast.
 *
 * Ablauf: SVM einschalten, eine VMCB bauen, den Gast ueber NPT (verschachtelte Seitentabellen) nur EINE Seite
 * Speicher sehen lassen, ihn laufen lassen und jeden Austritt (VMEXIT) auswerten, bis er HLT ausfuehrt.
 * Danach wird SVM wieder ausgeschaltet. Alles mit gesperrten Unterbrechungen auf einem einzigen Kern; der Test
 * dauert Mikrosekunden. Der Gast laeuft im 32-Bit-Protected-Mode ohne Paging (flache Segmente), die eine Gast-Seite
 * liegt in der NPT an ihrer eigenen physischen Adresse (Gast-Adresse = Host-Adresse). Ein Real-Mode-Gast bei
 * niedrigen Adressen kommt mit der Speicheranbindung der naechsten Stufe. Code siehe gast_code[]:
 *     mov eax,0x1234 ; mov dx,0x0578 ; out dx,al ; mov [Seite+0x800],ax ; xor eax,eax ; cpuid ; hlt
 * Erwartete Austritte: IOIO (Port 0x578), CPUID, HLT.
 *
 * Nicht auf Hardware erprobt: dieser Pfad ist in der Entwicklungsumgebung nur gegen einen Emulator pruefbar.
 */

#define MSR_EFER     0xC0000080u
#define MSR_VM_HSAVE 0xC0010117u
#define EFER_SVME    (1ull << 12)

static uint64_t rdmsr_(uint32_t m) { uint32_t lo, hi; __asm__ volatile("rdmsr" : "=a"(lo), "=d"(hi) : "c"(m)); return ((uint64_t)hi << 32) | lo; }
static void wrmsr_(uint32_t m, uint64_t v) { __asm__ volatile("wrmsr" :: "c"(m), "a"((uint32_t)v), "d"((uint32_t)(v >> 32))); }

/* Gast-Register, die VMRUN nicht selbst wechselt: rbx, rcx, rdx, rsi, rdi, rbp */
struct svm_gpr { uint64_t rbx, rcx, rdx, rsi, rdi, rbp; };
extern void svm_vmrun_stub(uint64_t vmcb_pa, uint64_t host_pa, struct svm_gpr* g);

__asm__(
    ".text\n"
    ".global svm_vmrun_stub\n"
    "svm_vmrun_stub:\n"
    "  pushq %rbx\n  pushq %rbp\n  pushq %r12\n  pushq %r13\n  pushq %r14\n  pushq %r15\n"
    "  pushq %rdx\n"          /* 16(%rsp): Zeiger auf die Gast-Register */
    "  pushq %rsi\n"          /*  8(%rsp): Host-Zustandsseite (VMSAVE/VMLOAD) */
    "  pushq %rdi\n"          /*  0(%rsp): VMCB */
    "  movq %rsi, %rax\n"
    "  vmsave\n"
    "  clgi\n"
    "  movq %rdx, %r14\n"
    "  movq 0(%r14), %rbx\n  movq 8(%r14), %rcx\n  movq 16(%r14), %rdx\n"
    "  movq 24(%r14), %rsi\n  movq 32(%r14), %rdi\n  movq 40(%r14), %rbp\n"
    "  movq 0(%rsp), %rax\n"
    "  vmrun\n"
    /* Zurueck im Host: GIF ist 0, RSP ist wiederhergestellt */
    "  movq 16(%rsp), %rax\n"
    "  movq %rbx, 0(%rax)\n  movq %rcx, 8(%rax)\n  movq %rdx, 16(%rax)\n"
    "  movq %rsi, 24(%rax)\n  movq %rdi, 32(%rax)\n  movq %rbp, 40(%rax)\n"
    "  movq 8(%rsp), %rax\n"
    "  vmload\n"
    "  stgi\n"
    "  addq $24, %rsp\n"
    "  popq %r15\n  popq %r14\n  popq %r13\n  popq %r12\n  popq %rbp\n  popq %rbx\n"
    "  ret\n"
);

/* ── VMCB-Zugriff (Offsets nach AMD APM Vol. 2, Anhang B) ── */
static inline void v8(uint8_t* v, int o, uint8_t x)  { *(volatile uint8_t*)(v + o) = x; }
static inline void v16(uint8_t* v, int o, uint16_t x){ *(volatile uint16_t*)(v + o) = x; }
static inline void v32(uint8_t* v, int o, uint32_t x){ *(volatile uint32_t*)(v + o) = x; }
static inline void v64(uint8_t* v, int o, uint64_t x){ *(volatile uint64_t*)(v + o) = x; }
static inline uint64_t l64(uint8_t* v, int o) { return *(volatile uint64_t*)(v + o); }

#define C_INTERCEPT_EXC   0x008
#define C_INTERCEPT_3     0x00C
#define C_INTERCEPT_4     0x010
#define C_IOPM            0x040
#define C_MSRPM           0x048
#define C_ASID            0x058
#define C_TLB             0x05C
#define C_INT_CTL         0x060
#define C_EXITCODE        0x070
#define C_EXITINFO1       0x078
#define C_EXITINFO2       0x080
#define C_NP_ENABLE       0x090
#define C_N_CR3           0x0B0
#define C_CLEAN           0x0C0
#define S_ES 0x400
#define S_CS 0x410
#define S_SS 0x420
#define S_DS 0x430
#define S_FS 0x440
#define S_GS 0x450
#define S_GDTR 0x460
#define S_LDTR 0x470
#define S_IDTR 0x480
#define S_TR 0x490
#define S_CPL 0x4CB
#define S_EFER 0x4D0
#define S_CR4 0x548
#define S_CR3 0x550
#define S_CR0 0x558
#define S_DR7 0x560
#define S_DR6 0x568
#define S_RFLAGS 0x570
#define S_RIP 0x578
#define S_RSP 0x5D8
#define S_RAX 0x5F8
#define S_GPAT 0x668

static void seg(uint8_t* v, int o, uint16_t sel, uint16_t attr, uint32_t limit, uint64_t base) {
    v16(v, o, sel); v16(v, o + 2, attr); v32(v, o + 4, limit); v64(v, o + 8, base);
}

/* ── kleine Text-Helfer (Bericht) ── */
static void t_an(char* d, int max, const char* s) { int l = 0; while (d[l]) l++; for (int i = 0; s[i] && l < max - 1; i++) d[l++] = s[i]; d[l] = 0; }
static void t_hex(char* d, int max, uint64_t v, int stellen) {
    char b[20]; for (int i = 0; i < stellen; i++) b[i] = "0123456789ABCDEF"[(v >> (4 * (stellen - 1 - i))) & 15]; b[stellen] = 0; t_an(d, max, b);
}

static const char* exit_name(uint64_t c) {
    switch (c) {
    case 0x60: return "Unterbrechung (INTR)"; case 0x61: return "NMI"; case 0x72: return "CPUID"; case 0x78: return "HLT";
    case 0x7B: return "Port-Zugriff (IOIO)"; case 0x7C: return "MSR-Zugriff"; case 0x7F: return "Shutdown (Dreifachfehler)";
    case 0x80: return "VMRUN"; case 0x400: return "Seitenfehler der verschachtelten Seitentabelle (NPF)";
    case (uint64_t)-1: return "ungueltige VMCB (VMEXIT_INVALID)";
    default: return (c >= 0x40 && c < 0x60) ? "Ausnahme im Gast" : "anderer Grund";
    }
}

/* Gast-Code (32-Bit Protected Mode); der Speicherzugriff bekommt seine Adresse beim Bau (Platzhalter 0) */
static const uint8_t gast_code[] = {
    0xB8, 0x34, 0x12, 0x00, 0x00,       /* mov eax, 0x1234 */
    0x66, 0xBA, 0x78, 0x05,             /* mov dx, 0x0578  */
    0xEE,                               /* out dx, al      */
    0x66, 0xA3, 0, 0, 0, 0,             /* mov [adresse], ax (Offset 12: 32-Bit-Adresse) */
    0x31, 0xC0,                         /* xor eax, eax    */
    0x0F, 0xA2,                         /* cpuid           */
    0xF4,                               /* hlt             */
};

void svm_gast_test(struct svm_bericht* b) {
    memset(b, 0, sizeof *b);
    char* T = b->text; const int M = (int)sizeof b->text;
    struct virt_info vi; virt_info_lesen(&vi);
    if (vi.hersteller != VIRT_HERSTELLER_AMD) { b->ergebnis = 1; t_an(T, M, "Dieser Test nutzt AMD-V. Der Intel-Weg (VT-x) ist eine spaetere Stufe."); return; }
    if (vi.status != VIRT_VERFUEGBAR) {
        b->ergebnis = 1;
        t_an(T, M, vi.status == VIRT_NICHT_UNTERSTUETZT ? "Der Prozessor meldet keine SVM-Unterstuetzung." :
                   vi.status == VIRT_BIOS_AUS ? "SVM ist im BIOS abgeschaltet oder gesperrt." : "SVM ist schon von einem anderen Programm eingeschaltet.");
        return;
    }
    if (!(vi.flags & VIRT_F_GESCHACHTELT_SEITEN)) { b->ergebnis = 1; t_an(T, M, "Der Prozessor meldet keine verschachtelten Seitentabellen (NPT)."); return; }

    /* Speicher: alles unter 4 GB, 4-KB-ausgerichtet, physisch = virtuell (Kernel bildet das 1:1 ab) */
    uint8_t* hsave = pmm_alloc_page(); uint8_t* hvmcb = pmm_alloc_page(); uint8_t* vmcb = pmm_alloc_page();
    uint8_t* iopm = pmm_alloc_pages(3); uint8_t* msrpm = pmm_alloc_pages(2);
    uint64_t* pml4 = pmm_alloc_page(); uint64_t* pdpt = pmm_alloc_page(); uint64_t* pd = pmm_alloc_page(); uint64_t* pt = pmm_alloc_page();
    uint8_t* gast = pmm_alloc_page();
    if (!hsave || !hvmcb || !vmcb || !iopm || !msrpm || !pml4 || !pdpt || !pd || !pt || !gast) {
        b->ergebnis = 2; t_an(T, M, "Zu wenig Speicher fuer den Test.");
        goto frei;
    }
    memset(hsave, 0, 4096); memset(hvmcb, 0, 4096); memset(vmcb, 0, 4096);
    memset(iopm, 0xFF, 3 * 4096); memset(msrpm, 0xFF, 2 * 4096);   /* alle Port- und MSR-Zugriffe des Gastes fuehren zum Austritt */
    memset(pml4, 0, 4096); memset(pdpt, 0, 4096); memset(pd, 0, 4096); memset(pt, 0, 4096);
    memset(gast, 0, 4096);
    uint64_t ga = (uint64_t)(uintptr_t)gast;       /* Gast-Adresse = Host-Adresse (unter 4 GB) */
    memcpy(gast, gast_code, sizeof gast_code);
    *(uint32_t*)(gast + 12) = (uint32_t)(ga + 0x800);
    /* NPT: nur diese eine Seite ist abgebildet; jeder andere Gast-Zugriff gibt einen NPF */
    pml4[0] = (uint64_t)(uintptr_t)pdpt | 7; pdpt[(ga >> 30) & 511] = (uint64_t)(uintptr_t)pd | 7;
    pd[(ga >> 21) & 511] = (uint64_t)(uintptr_t)pt | 7; pt[(ga >> 12) & 511] = ga | 7;

    /* VMCB */
    v32(vmcb, C_INTERCEPT_EXC, 0xFFFFFFFFu);
    v32(vmcb, C_INTERCEPT_3, (1u << 0) | (1u << 1) | (1u << 2) | (1u << 3) | (1u << 18) | (1u << 24) | (1u << 27) | (1u << 28) | (1u << 31));
    v32(vmcb, C_INTERCEPT_4, 0x7Fu);   /* VMRUN, VMMCALL, VMLOAD, VMSAVE, STGI, CLGI, SKINIT */
    v64(vmcb, C_IOPM, (uint64_t)(uintptr_t)iopm); v64(vmcb, C_MSRPM, (uint64_t)(uintptr_t)msrpm);
    v32(vmcb, C_ASID, 1); v8(vmcb, C_TLB, 1);
    v32(vmcb, C_INT_CTL, 1u << 24);            /* V_INTR_MASKING: das Host-IF bestimmt, ob echte Unterbrechungen durchkommen */
    v64(vmcb, C_NP_ENABLE, 1); v64(vmcb, C_N_CR3, (uint64_t)(uintptr_t)pml4);
    v32(vmcb, C_CLEAN, 0);
    seg(vmcb, S_ES, 0x10, 0xC93, 0xFFFFFFFFu, 0); seg(vmcb, S_CS, 0x08, 0xC9B, 0xFFFFFFFFu, 0); seg(vmcb, S_SS, 0x10, 0xC93, 0xFFFFFFFFu, 0);
    seg(vmcb, S_DS, 0x10, 0xC93, 0xFFFFFFFFu, 0); seg(vmcb, S_FS, 0x10, 0xC93, 0xFFFFFFFFu, 0); seg(vmcb, S_GS, 0x10, 0xC93, 0xFFFFFFFFu, 0);
    seg(vmcb, S_GDTR, 0, 0, 0xFFFF, 0); seg(vmcb, S_IDTR, 0, 0, 0x3FF, 0);
    seg(vmcb, S_LDTR, 0, 0x82, 0xFFFF, 0); seg(vmcb, S_TR, 0, 0x8B, 0xFFFF, 0);
    v8(vmcb, S_CPL, 0);
    v64(vmcb, S_EFER, EFER_SVME);             /* Pflicht: sonst lehnt VMRUN die VMCB ab */
    v64(vmcb, S_CR0, 0x60000011ull);   /* PE, kein Paging */ v64(vmcb, S_CR3, 0); v64(vmcb, S_CR4, 0);
    v64(vmcb, S_DR6, 0xFFFF0FF0ull); v64(vmcb, S_DR7, 0x400);
    v64(vmcb, S_RFLAGS, 2); v64(vmcb, S_RIP, ga); v64(vmcb, S_RSP, ga + 0xF00); v64(vmcb, S_RAX, 0);
    v64(vmcb, S_GPAT, 0x0007040600070406ull);

    /* Einschalten (mit gesperrten Unterbrechungen, auf diesem einen Kern) */
    uint64_t rfl; __asm__ volatile("pushfq; popq %0; cli" : "=r"(rfl) :: "memory");
    uint64_t efer_alt = rdmsr_(MSR_EFER), hsave_alt = rdmsr_(MSR_VM_HSAVE);
    wrmsr_(MSR_EFER, efer_alt | EFER_SVME);
    wrmsr_(MSR_VM_HSAVE, (uint64_t)(uintptr_t)hsave);

    struct svm_gpr g; memset(&g, 0, sizeof g);
    int fertig = 0, ioio = 0, cpuid_n = 0; uint32_t unterbrochen = 0;
    for (int lauf = 0; lauf < 16 && !fertig; lauf++) {
        svm_vmrun_stub((uint64_t)(uintptr_t)vmcb, (uint64_t)(uintptr_t)hvmcb, &g);
        uint64_t code = l64(vmcb, C_EXITCODE), i1 = l64(vmcb, C_EXITINFO1), i2 = l64(vmcb, C_EXITINFO2);
        if (b->exits < 16) { b->exit_code[b->exits] = (uint32_t)code; b->exit_info1[b->exits] = (uint32_t)i1; b->exits++; }
        switch (code) {
        case 0x7B:   /* Port-Zugriff: i1 Bits 31..16 = Port, Bit 0 = IN; i2 = naechste Befehlsadresse */
            ioio++; b->port = (uint32_t)((i1 >> 16) & 0xFFFF); b->port_wert = (uint32_t)(l64(vmcb, S_RAX) & 0xFF);
            v64(vmcb, S_RIP, i2); break;
        case 0x72:   /* CPUID: Antwort des Programms (nicht die echte CPU), Befehl ist 2 Bytes lang */
            cpuid_n++;
            g.rbx = 0x396E6957u; g.rdx = 0x56534F35u; g.rcx = 0x0021214Du;   /* "Win9" "5OSV" "M!!" */
            v64(vmcb, S_RAX, 0x57393558u);
            v64(vmcb, S_RIP, l64(vmcb, S_RIP) + 2); break;
        case 0x78: fertig = 1; break;
        case 0x60: case 0x61: {   /* Unterbrechung/NMI: GIF ist nach dem Austritt schon wieder 1; kurz zulassen, dann weiter */
            unterbrochen++;
            __asm__ volatile("sti; nop; nop; cli" ::: "memory");
            break; }
        default: fertig = 2; b->letzte_rip = l64(vmcb, S_RIP); b->letzte_info2 = i2; break;
        }
    }
    b->gast_speicher = *(volatile uint16_t*)(gast + 0x800);
    b->gast_rax = l64(vmcb, S_RAX); b->cpuid_ebx = (uint32_t)g.rbx; b->cpuid_edx = (uint32_t)g.rdx; b->cpuid_ecx = (uint32_t)g.rcx;

    /* Ausschalten */
    wrmsr_(MSR_VM_HSAVE, hsave_alt);
    wrmsr_(MSR_EFER, efer_alt);
    if (rfl & 0x200) __asm__ volatile("sti" ::: "memory");

    /* Bericht */
    char* t = T;
    for (uint32_t i = 0; i < b->exits; i++) {
        t_an(t, M, "Austritt "); char n[2] = { (char)('1' + i), 0 }; if (i < 9) t_an(t, M, n);
        t_an(t, M, ": "); t_an(t, M, exit_name(b->exit_code[i] == 0xFFFFFFFFu ? (uint64_t)-1 : b->exit_code[i]));
        t_an(t, M, " (0x"); t_hex(t, M, b->exit_code[i], 3); t_an(t, M, ")\n");
    }
    if (ioio) { t_an(t, M, "Gast schrieb auf Port 0x"); t_hex(t, M, b->port, 4); t_an(t, M, " den Wert 0x"); t_hex(t, M, b->port_wert, 2); t_an(t, M, "\n"); }
    if (cpuid_n) { char id[13]; uint32_t w[3] = { b->cpuid_ebx, b->cpuid_edx, b->cpuid_ecx }; for (int i = 0; i < 12; i++) id[i] = (char)(w[i / 4] >> (8 * (i % 4))); id[12] = 0; t_an(t, M, "CPUID-Antwort des Programms: \""); t_an(t, M, id); t_an(t, M, "\"\n"); }
    t_an(t, M, "Gast-Speicher (Seite+0x800): 0x"); t_hex(t, M, b->gast_speicher, 4); t_an(t, M, b->gast_speicher == 0x1234 ? " (stimmt)\n" : " (erwartet 0x1234)\n");
    if (unterbrochen) { t_an(t, M, "Echte Unterbrechungen waehrend des Laufs: "); t_hex(t, M, unterbrochen, 2); t_an(t, M, "\n"); }
    if (fertig == 1 && ioio == 1 && cpuid_n == 1 && b->gast_speicher == 0x1234) { b->ergebnis = 0; t_an(t, M, "Ergebnis: Der Gast lief bis HLT, alle Austritte wurden wie erwartet behandelt."); }
    else if (fertig == 2) { b->ergebnis = 2; t_an(t, M, "Ergebnis: unerwarteter Austritt bei Gast-RIP 0x"); t_hex(t, M, b->letzte_rip, 4); t_an(t, M, ", Info 0x"); t_hex(t, M, b->letzte_info2, 8); }
    else { b->ergebnis = 2; t_an(t, M, "Ergebnis: Ablauf weicht von der Erwartung ab."); }

frei:
    if (hsave) { pmm_free_page(hsave); }
    if (hvmcb) { pmm_free_page(hvmcb); }
    if (vmcb) { pmm_free_page(vmcb); }
    if (iopm) { pmm_free_pages_range(iopm, 3); }
    if (msrpm) { pmm_free_pages_range(msrpm, 2); }
    if (pml4) { pmm_free_page(pml4); }
    if (pdpt) { pmm_free_page(pdpt); }
    if (pd) { pmm_free_page(pd); }
    if (pt) { pmm_free_page(pt); }
    if (gast) pmm_free_page(gast);
}
