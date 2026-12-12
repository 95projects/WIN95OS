/* SPDX-License-Identifier: MPL-2.0
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
/*
 * hv_vmx.inc - Intel-Pfad der Hardware-Virtualisierung (VT-x mit EPT und "Unrestricted Guest"), von hv.c eingebunden.
 *
 * Gleiche Schnittstelle wie der AMD-Pfad (hv.h): Zustand rein, "laufen bis zum naechsten Austritt", Zustand raus. Die
 * Austrittsgruende werden auf die Werte des AMD-Pfads abgebildet (exit_code 0x72 CPUID, 0x7B Port, 0x400 Seitenfehler im
 * Gast-Speicher ...), damit Programm und Selbsttest beide Hersteller gleich behandeln.
 *
 * Ablauf je Aufruf (einfach und robust statt schnell): VMXON, VMCLEAR, VMPTRLD, alle Felder schreiben, VMLAUNCH, Felder lesen,
 * VMCLEAR, VMXOFF. Die VMCS ist nach jedem Lauf "clear", also darf der naechste Aufruf auf einem anderen Kern laufen.
 * Alle Port- und MSR-Zugriffe fuehren zum Austritt (kein I/O- und kein MSR-Bitmap), CR0.CD/NW, CR0.NE und CR4.VMXE gehoert dem
 * Wirt (der Gast sieht seine eigenen Werte ueber die Lese-Schatten), CR8 und Debug-Register fuehren zum Austritt.
 *
 * NICHT erprobt: die Entwicklungsumgebung (QEMU/TCG) kann VT-x nicht nachbilden. Fehler beim Eintritt werden mit Feld- und
 * Fehlernummer gemeldet (exit_code 0xE0000000 + Schritt, info1 = VM-instruction error, info2 = Zusatz).
 */

#define VM_EFER_LMA_ (1ull << 10)
#define VX_MSR_FEATURE_CONTROL 0x3A
#define VX_MSR_BASIC       0x480
#define VX_MSR_PIN         0x481
#define VX_MSR_PROC        0x482
#define VX_MSR_EXIT        0x483
#define VX_MSR_ENTRY       0x484
#define VX_MSR_CR0_FIXED0  0x486
#define VX_MSR_CR0_FIXED1  0x487
#define VX_MSR_CR4_FIXED0  0x488
#define VX_MSR_CR4_FIXED1  0x489
#define VX_MSR_PROC2       0x48B
#define VX_MSR_EPT_VPID    0x48C
#define VX_MSR_TRUE_PIN    0x48D
#define VX_MSR_TRUE_PROC   0x48E
#define VX_MSR_TRUE_EXIT   0x48F
#define VX_MSR_TRUE_ENTRY  0x490

/* VMCS-Felder */
#define F_ES_SEL 0x0800
#define F_HOST_ES_SEL 0x0C00
#define F_IO_A 0x2000
#define F_IO_B 0x2002
#define F_MSR_BITMAP 0x2004
#define F_TSC_OFFSET 0x2010
#define F_EPTP 0x201A
#define F_G_PHYS 0x2400
#define F_LINK 0x2800
#define F_G_DEBUGCTL 0x2802
#define F_G_PAT 0x2804
#define F_G_EFER 0x2806
#define F_G_PDPTE0 0x280A
#define F_H_PAT 0x2C00
#define F_H_EFER 0x2C02
#define F_PIN 0x4000
#define F_PROC 0x4002
#define F_EXC_BITMAP 0x4004
#define F_PF_MASK 0x4006
#define F_PF_MATCH 0x4008
#define F_CR3_COUNT 0x400A
#define F_EXIT_CTL 0x400C
#define F_EXIT_MSR_STORE 0x400E
#define F_EXIT_MSR_LOAD 0x4010
#define F_ENTRY_CTL 0x4012
#define F_ENTRY_MSR_LOAD 0x4014
#define F_ENTRY_INTR 0x4016
#define F_ENTRY_ERR 0x4018
#define F_ENTRY_LEN 0x401A
#define F_PROC2 0x401E
#define F_INSTR_ERR 0x4400
#define F_EXIT_REASON 0x4402
#define F_EXIT_INTR 0x4404
#define F_EXIT_INTR_ERR 0x4406
#define F_IDT_VEC 0x4408
#define F_IDT_VEC_ERR 0x440A
#define F_EXIT_LEN 0x440C
#define F_G_ES_LIMIT 0x4800
#define F_G_GDTR_LIMIT 0x4810
#define F_G_IDTR_LIMIT 0x4812
#define F_G_ES_AR 0x4814
#define F_G_INTERRUPTIBILITY 0x4824
#define F_G_ACTIVITY 0x4826
#define F_G_SYSENTER_CS 0x482A
#define F_H_SYSENTER_CS 0x4C00
#define F_CR0_MASK 0x6000
#define F_CR4_MASK 0x6002
#define F_CR0_SHADOW 0x6004
#define F_CR4_SHADOW 0x6006
#define F_QUAL 0x6400
#define F_G_CR0 0x6800
#define F_G_CR3 0x6802
#define F_G_CR4 0x6804
#define F_G_ES_BASE 0x6806
#define F_G_GDTR_BASE 0x6816
#define F_G_IDTR_BASE 0x6818
#define F_G_DR7 0x681A
#define F_G_RSP 0x681C
#define F_G_RIP 0x681E
#define F_G_RFLAGS 0x6820
#define F_G_PENDING_DBG 0x6822
#define F_G_SYSENTER_ESP 0x6824
#define F_G_SYSENTER_EIP 0x6826
#define F_H_CR0 0x6C00
#define F_H_CR3 0x6C02
#define F_H_CR4 0x6C04
#define F_H_FS_BASE 0x6C06
#define F_H_GS_BASE 0x6C08
#define F_H_TR_BASE 0x6C0A
#define F_H_GDTR_BASE 0x6C0C
#define F_H_IDTR_BASE 0x6C0E
#define F_H_SYSENTER_ESP 0x6C10
#define F_H_SYSENTER_EIP 0x6C12

#define MSR_STAR_ 0xC0000081u
#define MSR_LSTAR_ 0xC0000082u
#define MSR_CSTAR_ 0xC0000083u
#define MSR_SFMASK_ 0xC0000084u
#define MSR_KGS_ 0xC0000102u
#define MSR_FS_BASE_ 0xC0000100u
#define MSR_GS_BASE_ 0xC0000101u
#define MSR_PAT_ 0x277u
#define MSR_SYSENTER_CS_ 0x174u
#define MSR_SYSENTER_ESP_ 0x175u
#define MSR_SYSENTER_EIP_ 0x176u

static struct {
    uint32_t pin, proc, proc_fenster, proc2, exit_c, entry_c, entry_c64;
    uint64_t cr0_f0, cr0_f1, cr4_f0, cr4_f1, ept_cap;
    uint8_t *vmxon, *vmcs;
    uint32_t reinj_len[2];
    int      invept_getan;
    uint32_t schreib_fehler; uint32_t erstes_feld;
} g_vx;

static inline uint8_t vx_w(uint64_t feld, uint64_t wert) {
    uint8_t e;
    __asm__ volatile("vmwrite %2, %1; setna %0" : "=q"(e) : "r"(feld), "r"(wert) : "cc", "memory");
    if (e) { if (!g_vx.schreib_fehler) g_vx.erstes_feld = (uint32_t)feld; g_vx.schreib_fehler++; }
    return e;
}
static inline uint64_t vx_r(uint64_t feld) {
    uint64_t v = 0;
    __asm__ volatile("vmread %1, %0" : "=r"(v) : "r"(feld) : "cc");
    return v;
}
static inline int vx_on(uint64_t pa) { uint8_t e; __asm__ volatile("vmxon %1; setna %0" : "=q"(e) : "m"(pa) : "cc", "memory"); return e; }
static inline int vx_clear(uint64_t pa) { uint8_t e; __asm__ volatile("vmclear %1; setna %0" : "=q"(e) : "m"(pa) : "cc", "memory"); return e; }
static inline int vx_ptrld(uint64_t pa) { uint8_t e; __asm__ volatile("vmptrld %1; setna %0" : "=q"(e) : "m"(pa) : "cc", "memory"); return e; }
static inline void vx_off(void) { __asm__ volatile("vmxoff" ::: "cc", "memory"); }

static inline uint64_t vx_cr0(void) { uint64_t v; __asm__ volatile("movq %%cr0, %0" : "=r"(v)); return v; }
static inline uint64_t vx_cr4(void) { uint64_t v; __asm__ volatile("movq %%cr4, %0" : "=r"(v)); return v; }
static inline void vx_set_cr0(uint64_t v) { __asm__ volatile("movq %0, %%cr0" :: "r"(v) : "memory"); }
static inline void vx_set_cr4(uint64_t v) { __asm__ volatile("movq %0, %%cr4" :: "r"(v) : "memory"); }
static inline uint64_t vx_cr2(void) { uint64_t v; __asm__ volatile("movq %%cr2, %0" : "=r"(v)); return v; }
static inline void vx_set_cr2(uint64_t v) { __asm__ volatile("movq %0, %%cr2" :: "r"(v) : "memory"); }
static inline uint64_t vx_cr3(void) { uint64_t v; __asm__ volatile("movq %%cr3, %0" : "=r"(v)); return v; }

struct vx_dtr { uint16_t limit; uint64_t base; } __attribute__((packed));

/* ── Steuerungen: gewuenschte Bits setzen, vom Prozessor verlangte Bits ergaenzen; fehlt eine gewuenschte Faehigkeit: 0 ── */
static int vx_anpassen(uint32_t msr, uint32_t gewollt, uint32_t* aus) {
    uint64_t m = rdmsr_(msr); uint32_t lo = (uint32_t)m, hi = (uint32_t)(m >> 32);
    uint32_t v = (gewollt | lo) & hi;
    if ((v & gewollt) != gewollt) return 0;
    *aus = v; return 1;
}

/* Prueft Faehigkeiten und berechnet die festen Steuerungen. 0 = ok */
static int vx_vorbereiten(const struct virt_info* vi) {
    if (vi->status != VIRT_VERFUEGBAR) return -1;
    if (!(vi->flags & VIRT_F_GESCHACHTELT_SEITEN) || !(vi->flags & VIRT_F_UNRESTRICTED)) return -2;   /* EPT und Unrestricted Guest sind noetig */
    uint64_t basic = rdmsr_(VX_MSR_BASIC);
    int wahr = (basic >> 55) & 1;                                    /* TRUE-Steuerungs-MSRs vorhanden */
    g_vx.ept_cap = rdmsr_(VX_MSR_EPT_VPID);
    if (!((g_vx.ept_cap >> 6) & 1) || !((g_vx.ept_cap >> 14) & 1)) return -3;   /* 4-stufige Tabellen, Speichertyp WB */
    uint32_t pin_w = (1u << 0) | (1u << 3);                          /* externe Unterbrechung, NMI */
    uint32_t proc_w = (1u << 7) | (1u << 10) | (1u << 11) | (1u << 19) | (1u << 20) | (1u << 23) | (1u << 24) | (1u << 29) | (1u << 31);
        /* HLT, MWAIT, RDPMC, CR8-Laden/-Lesen, MOV-DR, alle Ports, MONITOR, zweite Steuerung */
    uint32_t proc2_w = (1u << 1) | (1u << 7);                        /* EPT, Unrestricted Guest */
    uint32_t exit_w = (1u << 9) | (1u << 18) | (1u << 19) | (1u << 20) | (1u << 21);   /* Wirt 64 Bit, PAT/EFER sichern und laden */
    uint32_t entry_w = (1u << 2) | (1u << 14) | (1u << 15);          /* Debug, PAT, EFER laden */
    if (!vx_anpassen(wahr ? VX_MSR_TRUE_PIN : VX_MSR_PIN, pin_w, &g_vx.pin)) return -4;
    if (!vx_anpassen(wahr ? VX_MSR_TRUE_PROC : VX_MSR_PROC, proc_w, &g_vx.proc)) return -5;
    if (!vx_anpassen(wahr ? VX_MSR_TRUE_PROC : VX_MSR_PROC, proc_w | (1u << 2), &g_vx.proc_fenster)) return -5;   /* mit Unterbrechungsfenster */
    if (!vx_anpassen(VX_MSR_PROC2, proc2_w, &g_vx.proc2)) return -6;
    if (!vx_anpassen(wahr ? VX_MSR_TRUE_EXIT : VX_MSR_EXIT, exit_w, &g_vx.exit_c)) return -7;
    if (!vx_anpassen(wahr ? VX_MSR_TRUE_ENTRY : VX_MSR_ENTRY, entry_w, &g_vx.entry_c)) return -8;
    if (!vx_anpassen(wahr ? VX_MSR_TRUE_ENTRY : VX_MSR_ENTRY, entry_w | (1u << 9), &g_vx.entry_c64)) return -8;
    g_vx.cr0_f0 = rdmsr_(VX_MSR_CR0_FIXED0); g_vx.cr0_f1 = rdmsr_(VX_MSR_CR0_FIXED1);
    g_vx.cr4_f0 = rdmsr_(VX_MSR_CR4_FIXED0); g_vx.cr4_f1 = rdmsr_(VX_MSR_CR4_FIXED1);
    g_vx.cr0_f0 &= ~((1ull << 0) | (1ull << 31));                    /* Unrestricted Guest: PE und PG duerfen 0 sein */
    g_vx.invept_getan = 0; g_vx.reinj_len[0] = g_vx.reinj_len[1] = 0;
    return 0;
}

/* ── Stummel: Gast-Register laden, VMLAUNCH, nach dem Austritt Gast-Register sichern. rdi = Feld von 16 Registern (Reihenfolge wie hv_zustand.r) ── */
extern int hv_vmx_stub(uint64_t* gpr);
__asm__(
    ".text\n"
    ".global hv_vmx_stub\n"
    "hv_vmx_stub:\n"
    "  pushq %rbx\n  pushq %rbp\n  pushq %r12\n  pushq %r13\n  pushq %r14\n  pushq %r15\n"
    "  pushq %rdi\n"                                   /* 0(%rsp): Zeiger auf die Gast-Register */
    "  movq $0x6C14, %rax\n  vmwrite %rsp, %rax\n"     /* HOST_RSP */
    "  leaq 1f(%rip), %rax\n  movq $0x6C16, %rcx\n  vmwrite %rax, %rcx\n"   /* HOST_RIP */
    "  movq 8(%rdi), %rcx\n  movq 16(%rdi), %rdx\n  movq 24(%rdi), %rbx\n  movq 40(%rdi), %rbp\n  movq 48(%rdi), %rsi\n"
    "  movq 64(%rdi), %r8\n  movq 72(%rdi), %r9\n  movq 80(%rdi), %r10\n  movq 88(%rdi), %r11\n"
    "  movq 96(%rdi), %r12\n  movq 104(%rdi), %r13\n  movq 112(%rdi), %r14\n  movq 120(%rdi), %r15\n"
    "  movq 0(%rdi), %rax\n  movq 56(%rdi), %rdi\n"
    "  vmlaunch\n"
    /* Eintritt abgelehnt: hier weiter */
    "  movl $1, %eax\n"
    "  jmp 2f\n"
    "1:\n"                                             /* nach dem Austritt: RSP = wie oben gesetzt */
    "  pushq %rax\n"
    "  movq 8(%rsp), %rax\n"                           /* Zeiger */
    "  movq %rdi, 56(%rax)\n"
    "  popq %rdi\n  movq %rdi, 0(%rax)\n"
    "  movq %rcx, 8(%rax)\n  movq %rdx, 16(%rax)\n  movq %rbx, 24(%rax)\n  movq %rbp, 40(%rax)\n  movq %rsi, 48(%rax)\n"
    "  movq %r8, 64(%rax)\n  movq %r9, 72(%rax)\n  movq %r10, 80(%rax)\n  movq %r11, 88(%rax)\n"
    "  movq %r12, 96(%rax)\n  movq %r13, 104(%rax)\n  movq %r14, 112(%rax)\n  movq %r15, 120(%rax)\n"
    "  xorl %eax, %eax\n"
    "2:\n"
    "  addq $8, %rsp\n"
    "  popq %r15\n  popq %r14\n  popq %r13\n  popq %r12\n  popq %rbp\n  popq %rbx\n"
    "  ret\n"
);

/* ── Segmente ── */
static void vx_seg_ein(int i, const struct hv_seg* s, uint32_t cpl_ss, int v86) {
    uint32_t a = s->attr;
    uint32_t ar = (a & 0xFF) | ((a & 0xF00) << 4);                  /* AVL, L, D/B, G wandern von Bit 8-11 nach 12-15 */
    uint64_t base = s->base; uint32_t lim = s->limit; uint16_t sel = s->sel;
    if (i <= 5) {
        if (v86) { ar = 0xF3; lim = 0xFFFF; base = (uint64_t)sel << 4; }
        else {
            if (!(ar & 0x80)) ar |= 0x10000;                        /* nicht vorhanden = unbenutzbar */
            else if (ar & 0x10) ar |= 1;                            /* "accessed" muss gesetzt sein */
            if (i == 2 && cpl_ss != 0xFF && !(ar & 0x10000)) ar = (ar & ~0x60u) | (cpl_ss << 5);   /* SS.DPL = CPL */
            if (!(ar & 0x10000) && (ar & 0x2000) && i == 1) ar &= ~0x4000u;      /* 64-Bit-Code: D = 0 */
        }
        if (i != 4 && i != 5) base &= 0xFFFFFFFFull;                /* ES, CS, SS, DS: nur 32 Bit (ausser FS/GS) */
        if (i == 4 || i == 5) base = (base & (1ull << 47)) ? (base | 0xFFFF000000000000ull) : (base & 0x0000FFFFFFFFFFFFull);
    } else if (i == 6) {                                            /* LDTR */
        if (sel == 0 || !(ar & 0x80)) ar = 0x10000 | 0x82;
        else ar = (ar & ~0xFu) | 2;
    } else {                                                        /* TR: benutzt, Typ "belegt" */
        ar = (ar & ~0xFu) | 0xB; ar |= 0x80; ar &= ~0x10u;
        if (lim < 0x67) lim = 0x67;
    }
    vx_w(F_ES_SEL + 2u * (uint32_t)i, sel);
    vx_w(F_G_ES_LIMIT + 2u * (uint32_t)i, lim);
    vx_w(F_G_ES_AR + 2u * (uint32_t)i, ar);
    vx_w(F_G_ES_BASE + 2u * (uint32_t)i, base);
}
static void vx_seg_aus(int i, struct hv_seg* s) {
    s->sel = (uint16_t)vx_r(F_ES_SEL + 2u * (uint32_t)i);
    s->limit = (uint32_t)vx_r(F_G_ES_LIMIT + 2u * (uint32_t)i);
    uint32_t ar = (uint32_t)vx_r(F_G_ES_AR + 2u * (uint32_t)i);
    s->attr = (uint16_t)((ar & 0xFF) | ((ar >> 4) & 0xF00));
    if (ar & 0x10000) s->attr &= ~0x80u;
    s->base = vx_r(F_G_ES_BASE + 2u * (uint32_t)i);
}

/* ── Erzeugen: Seiten und feste Steuerungen ── */
static int vx_seiten(void) {
    struct virt_info vi; virt_info_lesen(&vi);
    int r = vx_vorbereiten(&vi);
    if (r) return HV_FEHLER_NICHT_MOEGLICH;
    uint64_t basic = rdmsr_(VX_MSR_BASIC);
    g_vx.vmxon = g_hv.hvmcb; g_vx.vmcs = g_hv.vmcb;
    *(uint32_t*)g_vx.vmxon = (uint32_t)(basic & 0x7FFFFFFF);
    *(uint32_t*)g_vx.vmcs = (uint32_t)(basic & 0x7FFFFFFF);
    /* Feature-Control: wenn das BIOS nicht gesperrt hat, selbst freigeben (VMX ausserhalb SMX) */
    uint64_t fc = rdmsr_(VX_MSR_FEATURE_CONTROL);
    if (!(fc & 1)) wrmsr_(VX_MSR_FEATURE_CONTROL, fc | 1 | 4);
    else if (!(fc & 4)) return HV_FEHLER_NICHT_MOEGLICH;
    return 0;
}

static int hvx_laufen(struct hv_zustand* z) {
    uint64_t gpr[16]; for (int i = 0; i < 16; i++) gpr[i] = z->r[i];
    g_vx.schreib_fehler = 0; g_vx.erstes_feld = 0;
    uint64_t vmxon_pa = (uint64_t)(uintptr_t)g_vx.vmxon, vmcs_pa = (uint64_t)(uintptr_t)g_vx.vmcs;
    int lma = (z->efer & VM_EFER_LMA_) != 0;
    int pe = (z->cr0 & 1) != 0, v86 = pe && (z->rflags & (1u << 17));

    /* Ereignis-Einspeisung vorbereiten */
    uint32_t einsp = 0, einsp_err = 0, einsp_len = 0;
    z->rsv2 = 0;
    const int vc = (int)(z->rsv1 & 1);
    if ((z->inj & 0x80000000u) && !g_hv.reinj[vc]) { einsp = z->inj; einsp_err = z->inj_fehlercode; z->rsv2 = 1; einsp_len = 2; }
    else if (g_hv.reinj[vc]) { einsp = g_hv.reinj[vc]; einsp_err = g_hv.reinj_err[vc]; einsp_len = g_vx.reinj_len[vc]; g_hv.reinj[vc] = 0; }

    uint64_t rfl; __asm__ volatile("pushfq; popq %0; cli" : "=r"(rfl) :: "memory");
    __asm__ volatile("fxsave %0" : "=m"(*(uint8_t(*)[512])g_hv.fx_wirt) :: "memory");
    __asm__ volatile("fxrstor %0" :: "m"(*(uint8_t(*)[512])g_hv.fx_gast[vc]) : "memory");

    /* Wirts-Zustand sichern, den VMX verlangt oder veraendert */
    uint64_t cr0_alt = vx_cr0(), cr4_alt = vx_cr4(), cr2_alt = vx_cr2();
    struct vx_dtr gdt_alt, idt_alt;
    __asm__ volatile("sgdt %0" : "=m"(gdt_alt)); __asm__ volatile("sidt %0" : "=m"(idt_alt));
    uint64_t wirt_star = rdmsr_(MSR_STAR_), wirt_lstar = rdmsr_(MSR_LSTAR_), wirt_cstar = rdmsr_(MSR_CSTAR_), wirt_sfmask = rdmsr_(MSR_SFMASK_), wirt_kgs = rdmsr_(MSR_KGS_);
    uint64_t cr0_n = (cr0_alt | g_vx.cr0_f0) & g_vx.cr0_f1, cr4_n = (cr4_alt | g_vx.cr4_f0 | (1ull << 13)) & g_vx.cr4_f1;
    if (cr0_n != cr0_alt) vx_set_cr0(cr0_n);
    vx_set_cr4(cr4_n);

    int grund = HV_G_FEHLER; uint32_t schritt = 0, fehler_nr = 0;
    uint64_t xcode = 0, x1 = 0, x2 = 0;
    if (vx_on(vmxon_pa)) { schritt = 1; goto ende_ohne_off; }
    if (vx_clear(vmcs_pa)) { schritt = 2; goto ende; }
    if (vx_ptrld(vmcs_pa)) { schritt = 3; goto ende; }
    if (!g_vx.invept_getan) {                                       /* alte EPT-Zwischenspeicher verwerfen (Seiten koennen wiederverwendet sein) */
        if ((g_vx.ept_cap >> 20) & 1) { uint64_t desc[2] = { 0, 0 }; if ((g_vx.ept_cap >> 26) & 1) __asm__ volatile("invept %1, %0" :: "r"((uint64_t)2), "m"(desc) : "cc", "memory"); }
        g_vx.invept_getan = 1;
    }

    /* ── Steuerfelder ── */
    vx_w(F_PIN, g_vx.pin);
    vx_w(F_PROC, z->irq_fenster ? g_vx.proc_fenster : g_vx.proc);
    vx_w(F_PROC2, g_vx.proc2);
    vx_w(F_EXC_BITMAP, 0); vx_w(F_PF_MASK, 0); vx_w(F_PF_MATCH, 0); vx_w(F_CR3_COUNT, 0);
    vx_w(F_EXIT_CTL, g_vx.exit_c); vx_w(F_EXIT_MSR_STORE, 0); vx_w(F_EXIT_MSR_LOAD, 0);
    vx_w(F_ENTRY_CTL, lma ? g_vx.entry_c64 : g_vx.entry_c); vx_w(F_ENTRY_MSR_LOAD, 0);
    vx_w(F_TSC_OFFSET, 0);
    vx_w(F_EPTP, (uint64_t)(uintptr_t)g_hv.pml4 | 6 | (3u << 3));
    vx_w(F_LINK, ~0ull);
    if (einsp) {
        vx_w(F_ENTRY_INTR, einsp); vx_w(F_ENTRY_ERR, einsp_err);
        uint32_t art = (einsp >> 8) & 7; if (art >= 4) vx_w(F_ENTRY_LEN, einsp_len ? einsp_len : 2);
    } else vx_w(F_ENTRY_INTR, 0);

    /* ── Gast-Zustand ── */
    uint32_t cpl_ss = (pe && !v86) ? (z->cpl & 3) : 0xFF;
    vx_seg_ein(0, &z->es, 0xFF, v86); vx_seg_ein(1, &z->cs, 0xFF, v86); vx_seg_ein(2, &z->ss, cpl_ss, v86); vx_seg_ein(3, &z->ds, 0xFF, v86);
    vx_seg_ein(4, &z->fs, 0xFF, v86); vx_seg_ein(5, &z->gs, 0xFF, v86); vx_seg_ein(6, &z->ldtr, 0xFF, 0); vx_seg_ein(7, &z->tr, 0xFF, 0);
    vx_w(F_G_GDTR_BASE, z->gdtr.base); vx_w(F_G_GDTR_LIMIT, z->gdtr.limit & 0xFFFF);
    vx_w(F_G_IDTR_BASE, z->idtr.base); vx_w(F_G_IDTR_LIMIT, z->idtr.limit & 0xFFFF);

    uint64_t cr0_g = (z->cr0 & ~0x60000000ull) | (1ull << 5);       /* CD/NW aus, NE an im echten Register */
    cr0_g = (cr0_g | g_vx.cr0_f0) & g_vx.cr0_f1;
    uint64_t cr0_mask = (1ull << 5) | (1ull << 29) | (1ull << 30) | (cr0_g ^ z->cr0);
    uint64_t cr4_g = (z->cr4 | g_vx.cr4_f0 | (1ull << 13)) & g_vx.cr4_f1;
    uint64_t cr4_mask = (1ull << 13) | (cr4_g ^ z->cr4);
    vx_w(F_G_CR0, cr0_g); vx_w(F_CR0_MASK, cr0_mask); vx_w(F_CR0_SHADOW, z->cr0);
    vx_w(F_G_CR4, cr4_g); vx_w(F_CR4_MASK, cr4_mask); vx_w(F_CR4_SHADOW, z->cr4);
    vx_w(F_G_CR3, z->cr3);
    /* PAE-Paging ohne 64 Bit: die vier Verzeichniszeiger stehen in der VMCS */
    if ((z->cr0 & (1ull << 31)) && (z->cr4 & (1u << 5)) && !lma) {
        uint64_t pdpte[4] = { 0, 0, 0, 0 };
        if (g_hv.ram_user && (z->cr3 & ~0x1Full) + 32 <= g_hv.ram_groesse) {
            const uint64_t* q = (const uint64_t*)(uintptr_t)(g_hv.ram_user + (z->cr3 & ~0x1Full));
            for (int k = 0; k < 4; k++) pdpte[k] = q[k];
        }
        for (int k = 0; k < 4; k++) vx_w(F_G_PDPTE0 + 2u * (uint32_t)k, pdpte[k]);
    }
    vx_w(F_G_DR7, z->dr7 | 0x400); vx_w(F_G_DEBUGCTL, 0); vx_w(F_G_PENDING_DBG, 0);
    vx_w(F_G_RSP, z->r[4]);
    uint64_t rip = z->rip; if (!lma || !(z->cs.attr & 0x200)) rip &= 0xFFFFFFFFull;
    vx_w(F_G_RIP, rip);
    vx_w(F_G_RFLAGS, (z->rflags & 0x3F7FD7ull) | 2);
    vx_w(F_G_EFER, z->efer | (lma ? VM_EFER_LMA_ : 0)); vx_w(F_G_PAT, z->gpat);
    vx_w(F_G_SYSENTER_CS, z->sysenter_cs); vx_w(F_G_SYSENTER_ESP, z->sysenter_esp); vx_w(F_G_SYSENTER_EIP, z->sysenter_eip);
    vx_w(F_G_ACTIVITY, 0);
    vx_w(F_G_INTERRUPTIBILITY, z->int_shadow ? ((z->rflags & 0x200) ? 1u : 2u) : 0u);

    /* ── Wirts-Zustand ── */
    { uint16_t s;
      __asm__ volatile("movw %%es, %0" : "=r"(s)); vx_w(F_HOST_ES_SEL + 0, s & 0xFFF8);
      __asm__ volatile("movw %%cs, %0" : "=r"(s)); vx_w(F_HOST_ES_SEL + 2, s & 0xFFF8);
      __asm__ volatile("movw %%ss, %0" : "=r"(s)); vx_w(F_HOST_ES_SEL + 4, s & 0xFFF8);
      __asm__ volatile("movw %%ds, %0" : "=r"(s)); vx_w(F_HOST_ES_SEL + 6, s & 0xFFF8);
      __asm__ volatile("movw %%fs, %0" : "=r"(s)); vx_w(F_HOST_ES_SEL + 8, s & 0xFFF8);
      __asm__ volatile("movw %%gs, %0" : "=r"(s)); vx_w(F_HOST_ES_SEL + 10, s & 0xFFF8);
      uint16_t tr; __asm__ volatile("str %0" : "=r"(tr)); vx_w(F_HOST_ES_SEL + 12, tr & 0xFFF8);
      const uint8_t* d = (const uint8_t*)(uintptr_t)(gdt_alt.base + (tr & 0xFFF8));
      uint64_t tb = (uint64_t)d[2] | ((uint64_t)d[3] << 8) | ((uint64_t)d[4] << 16) | ((uint64_t)d[7] << 24) | ((uint64_t)*(const uint32_t*)(d + 8) << 32);
      vx_w(F_H_TR_BASE, tb); }
    vx_w(F_H_CR0, cr0_n); vx_w(F_H_CR3, vx_cr3()); vx_w(F_H_CR4, cr4_n);
    vx_w(F_H_FS_BASE, rdmsr_(MSR_FS_BASE_)); vx_w(F_H_GS_BASE, rdmsr_(MSR_GS_BASE_));
    vx_w(F_H_GDTR_BASE, gdt_alt.base); vx_w(F_H_IDTR_BASE, idt_alt.base);
    vx_w(F_H_SYSENTER_CS, rdmsr_(MSR_SYSENTER_CS_)); vx_w(F_H_SYSENTER_ESP, rdmsr_(MSR_SYSENTER_ESP_)); vx_w(F_H_SYSENTER_EIP, rdmsr_(MSR_SYSENTER_EIP_));
    vx_w(F_H_PAT, rdmsr_(MSR_PAT_)); vx_w(F_H_EFER, rdmsr_(MSR_EFER));

    if (g_vx.schreib_fehler) { schritt = 4; xcode = g_vx.erstes_feld; x2 = g_vx.schreib_fehler; goto ende; }

    /* Gast-MSRs, die nicht in der VMCS stehen */
    wrmsr_(MSR_STAR_, z->star); wrmsr_(MSR_LSTAR_, z->lstar); wrmsr_(MSR_CSTAR_, z->cstar); wrmsr_(MSR_SFMASK_, z->sfmask); wrmsr_(MSR_KGS_, z->kgsbase);
    vx_set_cr2(z->cr2);
    int rc = hv_vmx_stub(gpr);
    z->cr2 = vx_cr2();
    z->star = rdmsr_(MSR_STAR_); z->lstar = rdmsr_(MSR_LSTAR_); z->cstar = rdmsr_(MSR_CSTAR_); z->sfmask = rdmsr_(MSR_SFMASK_); z->kgsbase = rdmsr_(MSR_KGS_);
    wrmsr_(MSR_STAR_, wirt_star); wrmsr_(MSR_LSTAR_, wirt_lstar); wrmsr_(MSR_CSTAR_, wirt_cstar); wrmsr_(MSR_SFMASK_, wirt_sfmask); wrmsr_(MSR_KGS_, wirt_kgs);
    vx_set_cr2(cr2_alt);

    if (rc) { schritt = 5; fehler_nr = (uint32_t)vx_r(F_INSTR_ERR); goto ende; }

    /* ── Austritt auswerten ── */
    uint32_t grund_roh = (uint32_t)vx_r(F_EXIT_REASON);
    uint32_t reason = grund_roh & 0xFFFF;
    uint64_t qual = vx_r(F_QUAL);
    uint32_t len = (uint32_t)vx_r(F_EXIT_LEN);
    uint32_t vec = (uint32_t)vx_r(F_IDT_VEC);
    if (vec & 0x80000000u) { g_hv.reinj[vc] = vec; g_hv.reinj_err[vc] = (uint32_t)vx_r(F_IDT_VEC_ERR); g_vx.reinj_len[vc] = len; }
    for (int i = 0; i < 16; i++) z->r[i] = gpr[i];
    z->r[4] = vx_r(F_G_RSP);
    z->rip = vx_r(F_G_RIP); z->rflags = vx_r(F_G_RFLAGS);
    for (int i = 0; i < 6; i++) { struct hv_seg* sg[6] = { &z->es, &z->cs, &z->ss, &z->ds, &z->fs, &z->gs }; vx_seg_aus(i, sg[i]); }
    vx_seg_aus(6, &z->ldtr); vx_seg_aus(7, &z->tr);
    z->gdtr.base = vx_r(F_G_GDTR_BASE); z->gdtr.limit = (uint32_t)vx_r(F_G_GDTR_LIMIT); z->gdtr.sel = 0; z->gdtr.attr = 0;
    z->idtr.base = vx_r(F_G_IDTR_BASE); z->idtr.limit = (uint32_t)vx_r(F_G_IDTR_LIMIT); z->idtr.sel = 0; z->idtr.attr = 0;
    { uint64_t m0 = vx_r(F_CR0_MASK), m4 = vx_r(F_CR4_MASK);
      z->cr0 = (vx_r(F_G_CR0) & ~m0) | (vx_r(F_CR0_SHADOW) & m0);
      z->cr4 = (vx_r(F_G_CR4) & ~m4) | (vx_r(F_CR4_SHADOW) & m4); }
    z->cr3 = vx_r(F_G_CR3); z->dr7 = vx_r(F_G_DR7);
    z->efer = vx_r(F_G_EFER) & ~(1ull << 12); z->gpat = vx_r(F_G_PAT);
    z->sysenter_cs = vx_r(F_G_SYSENTER_CS); z->sysenter_esp = vx_r(F_G_SYSENTER_ESP); z->sysenter_eip = vx_r(F_G_SYSENTER_EIP);
    z->int_shadow = (vx_r(F_G_INTERRUPTIBILITY) & 3) ? 1 : 0;
    z->cpl = (z->ss.attr >> 5) & 3; if (!(z->cr0 & 1) || (z->rflags & (1u << 17))) z->cpl = (z->rflags & (1u << 17)) ? 3 : 0;

    xcode = reason; x1 = qual; x2 = vx_r(F_G_PHYS);
    if (grund_roh & 0x80000000u) { schritt = 6; xcode = 0x80000000u | reason; goto ende; }   /* Eintritt wegen ungueltigem Gast-Zustand */
    switch (reason) {
    case 0: {                                                       /* Ausnahme oder NMI */
        uint32_t ii = (uint32_t)vx_r(F_EXIT_INTR);
        if ((ii & 0x80000000u) && ((ii >> 8) & 7) == 2) { xcode = 0x61; grund = HV_G_ZEIT; __asm__ volatile("int $2"); }   /* NMI an den Wirt weiterreichen */
        else { xcode = 0x1000000u | ii; grund = HV_G_FEHLER; }
        break; }
    case 1: xcode = 0x60; grund = HV_G_ZEIT; break;                /* externe Unterbrechung des Wirts (bleibt anstehend) */
    case 2: xcode = 0x7F; grund = HV_G_SHUTDOWN; break;            /* Dreifachfehler */
    case 7: xcode = 0x64; grund = HV_G_IRQFENSTER; break;
    case 12: xcode = 0x78; z->rip += len; grund = HV_G_HLT; break;
    case 10: xcode = 0x72; grund = HV_G_EMULIEREN; break;
    case 13: xcode = 0x76; grund = HV_G_EMULIEREN; break;
    case 30: {                                                      /* Port: in AMD-Form umsetzen */
        x1 = ((qual >> 16) & 0xFFFF) << 16 | ((qual >> 3) & 1) | (((qual >> 4) & 1) << 2) | (((qual >> 5) & 1) << 3);
        x2 = z->rip + len; xcode = 0x7B; grund = HV_G_EMULIEREN; break; }
    case 31: xcode = 0x7C; x1 = 0; grund = HV_G_EMULIEREN; break;
    case 32: xcode = 0x7C; x1 = 1; grund = HV_G_EMULIEREN; break;
    case 48: xcode = 0x400; x1 = qual; grund = HV_G_EMULIEREN; break;   /* Zugriff auf unabgebildeten Gast-Speicher */
    case 55: xcode = 0x8D; grund = HV_G_EMULIEREN; break;
    case 18: case 19: case 20: case 21: case 22: case 23: case 24: case 25: case 26: case 27: case 50: case 53:   /* VMX-Befehle, INVEPT, INVVPID */
        xcode = 0x81; grund = HV_G_EMULIEREN; break;
    case 9: case 11: case 15: case 28: case 29: case 36: case 39: case 54:   /* Aufgabenwechsel, GETSEC, RDPMC, CR-/DR-Zugriff, MWAIT, MONITOR, WBINVD */
        xcode = 0x10000u | reason; grund = HV_G_EMULIEREN; break;
    default: xcode = 0x1000000u | reason; grund = HV_G_FEHLER; break;
    }

ende:
    vx_clear(vmcs_pa);
    vx_off();
ende_ohne_off:
    if (schritt == 1) { xcode = 0xE0000001u; }
    vx_set_cr4(cr4_alt);
    if (cr0_n != cr0_alt) vx_set_cr0(cr0_alt);
    __asm__ volatile("lgdt %0" :: "m"(gdt_alt)); __asm__ volatile("lidt %0" :: "m"(idt_alt));
    __asm__ volatile("fxsave %0" : "=m"(*(uint8_t(*)[512])g_hv.fx_gast[vc]) :: "memory");
    __asm__ volatile("fxrstor %0" :: "m"(*(uint8_t(*)[512])g_hv.fx_wirt) : "memory");
    if (rfl & 0x200) __asm__ volatile("sti" ::: "memory");

    g_hv.laeufe++;
    if (schritt && schritt != 6 && grund == HV_G_FEHLER) { z->exit_code = 0xE0000000u + schritt; z->info1 = fehler_nr ? fehler_nr : xcode; z->info2 = x2; }
    else { z->exit_code = xcode; z->info1 = x1; z->info2 = x2; if (schritt == 6) grund = HV_G_FEHLER; }
    z->laeufe = g_hv.laeufe;
    z->grund = (uint32_t)grund;
    return grund;
}
