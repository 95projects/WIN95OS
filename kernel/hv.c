/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
#include "hv.h"
#include "virt.h"
#include "pmm.h"
#include "string.h"
#include "task.h"
#include "userspace.h"

/*
 * Hardware-Virtualisierung Stufe 2/4 (AMD-V; Intel VT-x in hv_vmx.inc). Siehe hv.h fuer die Schnittstelle.
 *
 * Ein Gast gleichzeitig (ein Programm). Der Kernel haelt die VMCB, die verschachtelten Seitentabellen (NPT), die
 * Berechtigungskarten (alle Port- und MSR-Zugriffe fuehren zum Austritt) und den FPU-Zustand des Gastes.
 * Jeder Aufruf von HV_BEFEHL_LAUFEN: Zustand aus dem Programm in die VMCB, SVM einschalten, VMRUN, SVM ausschalten,
 * Zustand zurueck. Die Unterbrechungen des Wirts bleiben waehrend des Gast-Laufs zugelassen (IF des Wirts = 1, V_INTR_MASKING):
 * die erste echte Unterbrechung beendet den Lauf (Grund HV_G_ZEIT) und wird erst nach der Rueckkehr ins Programm bedient.
 * Der Kernel bleibt dabei die ganze Zeit mit gesperrten Unterbrechungen -- ausser im Gast selbst.
 *
 * Nicht auf Hardware erprobt (die Entwicklungsumgebung hat kein AMD-V); im Emulator pruefbar sind nur Zustandswechsel,
 * Austritte und Einspeisen. Hinweis: QEMU 8.2 beachtet die NPT bei einem Gast ohne Paging nicht.
 */

#define MSR_EFER     0xC0000080u
#define MSR_VM_HSAVE 0xC0010117u
#define EFER_SVME    (1ull << 12)

static uint64_t rdmsr_(uint32_t m) { uint32_t lo, hi; __asm__ volatile("rdmsr" : "=a"(lo), "=d"(hi) : "c"(m)); return ((uint64_t)hi << 32) | lo; }
static void wrmsr_(uint32_t m, uint64_t v) { __asm__ volatile("wrmsr" :: "c"(m), "a"((uint32_t)v), "d"((uint32_t)(v >> 32))); }

/* Gast-Register ausserhalb der VMCB: rbx, rcx, rdx, rsi, rdi, rbp, r8..r15 */
struct hv_gpr { uint64_t v[14]; };
extern void hv_vmrun_stub(uint64_t vmcb_pa, uint64_t host_pa, struct hv_gpr* g);

__asm__(
    ".text\n"
    ".global hv_vmrun_stub\n"
    "hv_vmrun_stub:\n"
    "  pushq %rbx\n  pushq %rbp\n  pushq %r12\n  pushq %r13\n  pushq %r14\n  pushq %r15\n"
    "  pushq %rdx\n"          /* 16(%rsp): Gast-Register */
    "  pushq %rsi\n"          /*  8(%rsp): Host-Zustandsseite (VMSAVE/VMLOAD) */
    "  pushq %rdi\n"          /*  0(%rsp): VMCB */
    "  movq %rsi, %rax\n"
    "  vmsave\n"                                  /* Host: FS, GS, TR, LDTR, SYSCALL/SYSENTER-MSRs sichern */
    "  clgi\n"
    "  movq 0(%rsp), %rax\n"
    "  vmload\n"                                  /* Gast: dieselben Register laden */
    "  movq 16(%rsp), %rax\n"
    "  movq 0(%rax), %rbx\n  movq 8(%rax), %rcx\n  movq 16(%rax), %rdx\n  movq 24(%rax), %rsi\n  movq 32(%rax), %rdi\n"
    "  movq 40(%rax), %rbp\n  movq 48(%rax), %r8\n  movq 56(%rax), %r9\n  movq 64(%rax), %r10\n  movq 72(%rax), %r11\n"
    "  movq 80(%rax), %r12\n  movq 88(%rax), %r13\n  movq 96(%rax), %r14\n  movq 104(%rax), %r15\n"
    "  movq 0(%rsp), %rax\n"
    "  sti\n"                                     /* Unterbrechungen des Wirts beenden den Gast-Lauf (INTR-Austritt) */
    "  vmrun\n"
    /* Zurueck im Host: GIF=0, RSP/RAX (=VMCB) wiederhergestellt, IF=1 */
    "  cli\n"
    "  movq 0(%rsp), %rax\n"
    "  vmsave\n"                                  /* Gast: FS, GS, TR, LDTR, MSRs zurueck in die VMCB */
    "  movq 16(%rsp), %rax\n"
    "  movq %rbx, 0(%rax)\n  movq %rcx, 8(%rax)\n  movq %rdx, 16(%rax)\n  movq %rsi, 24(%rax)\n  movq %rdi, 32(%rax)\n"
    "  movq %rbp, 40(%rax)\n  movq %r8, 48(%rax)\n  movq %r9, 56(%rax)\n  movq %r10, 64(%rax)\n  movq %r11, 72(%rax)\n"
    "  movq %r12, 80(%rax)\n  movq %r13, 88(%rax)\n  movq %r14, 96(%rax)\n  movq %r15, 104(%rax)\n"
    "  movq 8(%rsp), %rax\n"
    "  vmload\n"
    "  stgi\n"                                    /* IF ist 0: anstehende Unterbrechungen bleiben anstehend */
    "  addq $24, %rsp\n"
    "  popq %r15\n  popq %r14\n  popq %r13\n  popq %r12\n  popq %rbp\n  popq %rbx\n"
    "  ret\n"
);

/* ── VMCB (Offsets nach AMD APM Vol. 2, Anhang B) ── */
static inline void w8(uint8_t* v, int o, uint8_t x)   { *(volatile uint8_t*)(v + o) = x; }
static inline void w16(uint8_t* v, int o, uint16_t x) { *(volatile uint16_t*)(v + o) = x; }
static inline void w32(uint8_t* v, int o, uint32_t x) { *(volatile uint32_t*)(v + o) = x; }
static inline void w64(uint8_t* v, int o, uint64_t x) { *(volatile uint64_t*)(v + o) = x; }
static inline uint16_t r16(uint8_t* v, int o) { return *(volatile uint16_t*)(v + o); }
static inline uint32_t r32(uint8_t* v, int o) { return *(volatile uint32_t*)(v + o); }
static inline uint64_t r64(uint8_t* v, int o) { return *(volatile uint64_t*)(v + o); }

#define C_INTERCEPT_EXC 0x008
#define C_INTERCEPT_3   0x00C
#define C_INTERCEPT_4   0x010
#define C_IOPM          0x040
#define C_MSRPM         0x048
#define C_ASID          0x058
#define C_TLB           0x05C
#define C_INT_CTL       0x060
#define C_INT_VECTOR    0x064
#define C_INT_STATE     0x068
#define C_EXITCODE      0x070
#define C_EXITINFO1     0x078
#define C_EXITINFO2     0x080
#define C_EXITINTINFO   0x088
#define C_EXITINTERR    0x08C
#define C_NP_ENABLE     0x090
#define C_EVENTINJ      0x0A8
#define C_EVENTINJERR   0x0AC
#define C_N_CR3         0x0B0
#define C_CLEAN         0x0C0
#define C_NRIP          0x0C8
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
#define S_STAR 0x600
#define S_LSTAR 0x608
#define S_CSTAR 0x610
#define S_SFMASK 0x618
#define S_KGSBASE 0x620
#define S_SYSENTER_CS 0x628
#define S_SYSENTER_ESP 0x630
#define S_SYSENTER_EIP 0x638
#define S_CR2 0x640
#define S_GPAT 0x668
#define S_RAX 0x5F8

static void seg_ein(uint8_t* v, int o, const struct hv_seg* s) { w16(v, o, s->sel); w16(v, o + 2, s->attr); w32(v, o + 4, s->limit); w64(v, o + 8, s->base); }
static void seg_aus(uint8_t* v, int o, struct hv_seg* s) { s->sel = r16(v, o); s->attr = r16(v, o + 2); s->limit = r32(v, o + 4); s->base = r64(v, o + 8); }

/* ── Gast-Objekt ── */
#define HV_RAM_MAX (12ull << 30)
#define HV_TAB_MAX 6200           /* PML4 + PDPT + bis zu 12 PD + bis zu 6144 PT (12 GB) */
static struct {
    int      aktiv, task_id;
    uint64_t cr3_besitzer;
    uint64_t ram_groesse;
    uint8_t *vmcb, *hvmcb, *hsave, *iopm, *msrpm;
    uint64_t* pml4;
    void*    tab[HV_TAB_MAX]; int tab_n;
    int      intel;               /* 1 = Intel VT-x (hv_vmx.inc), sonst AMD-V */
    uint64_t ram_user;            /* Benutzer-Adresse des Gast-RAMs (Kernel liest darin, solange das Programm laeuft) */
    uint32_t reinj[2], reinj_err[2];    /* je Gast-Prozessor: unterbrochene Einspeisung, beim naechsten Lauf wiederholen */
    int      nrips;
    uint64_t laeufe;
    uint8_t  fx_gast[2][512] __attribute__((aligned(16)));   /* FPU-Zustand je Gast-Prozessor */
    uint8_t  fx_wirt[512] __attribute__((aligned(16)));
} g_hv;

static void hv_frei(void) {
    for (int i = 0; i < g_hv.tab_n; i++) pmm_free_page(g_hv.tab[i]);
    g_hv.tab_n = 0;
    if (g_hv.vmcb) pmm_free_page(g_hv.vmcb);
    if (g_hv.hvmcb) pmm_free_page(g_hv.hvmcb);
    if (g_hv.hsave) pmm_free_page(g_hv.hsave);
    if (g_hv.iopm) pmm_free_pages_range(g_hv.iopm, 3);
    if (g_hv.msrpm) pmm_free_pages_range(g_hv.msrpm, 2);
    memset(&g_hv, 0, sizeof g_hv);
}

static void* seite_neu(void) {
    void* p = pmm_alloc_page();
    if (p) memset(p, 0, 4096);
    return p;
}

static int in_loch(const struct hv_erzeugen* e, uint64_t gpa) {
    for (uint32_t i = 0; i < e->anzahl_loecher && i < HV_LOECHER_MAX; i++)
        if (gpa >= e->loecher[i].von && gpa < e->loecher[i].bis) return 1;
    return 0;
}

#include "hv_vmx.inc"

/* phys_fn(ctx, gpa) liefert die physische Adresse der Seite, die Gast-Adresse gpa bekommt (0 = Fehler) */
static int hv_erzeugen_int(const struct hv_erzeugen* e, uint64_t (*phys_fn)(void*, uint64_t), void* ctx, int task_id, uint64_t cr3, uint64_t ram_user) {
    struct virt_info vi; virt_info_lesen(&vi);
    int intel = vi.hersteller == VIRT_HERSTELLER_INTEL;
    if (intel) { if (vi.status != VIRT_VERFUEGBAR || !(vi.flags & VIRT_F_GESCHACHTELT_SEITEN)) return HV_FEHLER_NICHT_MOEGLICH; }
    else if (vi.hersteller != VIRT_HERSTELLER_AMD || vi.status != VIRT_VERFUEGBAR || !(vi.flags & VIRT_F_GESCHACHTELT_SEITEN)) return HV_FEHLER_NICHT_MOEGLICH;
    if (e->ram_groesse == 0 || (e->ram_groesse & 4095) || e->ram_groesse > HV_RAM_MAX) return HV_FEHLER_UNGUELTIG;
    if (g_hv.aktiv) hv_frei();
    g_hv.nrips = (vi.flags & VIRT_F_NRIPS) != 0;
    g_hv.vmcb = seite_neu(); g_hv.hvmcb = seite_neu();            /* Intel: VMCS und VMXON-Bereich */
    if (!intel) { g_hv.hsave = seite_neu(); g_hv.iopm = pmm_alloc_pages(3); g_hv.msrpm = pmm_alloc_pages(2); }
    uint64_t* pdpt = seite_neu(); g_hv.pml4 = seite_neu();
    if (!g_hv.vmcb || !g_hv.hvmcb || (!intel && (!g_hv.hsave || !g_hv.iopm || !g_hv.msrpm)) || !pdpt || !g_hv.pml4) {
        if (pdpt) pmm_free_page(pdpt);
        if (g_hv.pml4) { pmm_free_page(g_hv.pml4); g_hv.pml4 = 0; }
        hv_frei(); return HV_FEHLER_SPEICHER;
    }
    g_hv.tab[g_hv.tab_n++] = g_hv.pml4; g_hv.tab[g_hv.tab_n++] = pdpt;
    if (!intel) { memset(g_hv.iopm, 0xFF, 3 * 4096); memset(g_hv.msrpm, 0xFF, 2 * 4096); }
    const uint64_t blatt = intel ? 0x77 : 7;                      /* EPT-Blatt: R/W/X, Speichertyp WB, PAT des Gastes ignorieren */
    g_hv.pml4[0] = (uint64_t)(uintptr_t)pdpt | 7;
    uint64_t* pt = 0; uint64_t* pd = 0;
    for (uint64_t gpa = 0; gpa < e->ram_groesse; gpa += 4096) {
        if (in_loch(e, gpa)) continue;
        uint64_t ph = phys_fn(ctx, gpa);
        if (!ph) { hv_frei(); return HV_FEHLER_UNGUELTIG; }
        uint64_t pdpti = gpa >> 30, pdi = (gpa >> 21) & 511;
        if (!(pdpt[pdpti] & 1)) {
            pd = seite_neu();
            if (!pd || g_hv.tab_n >= HV_TAB_MAX) { if (pd) pmm_free_page(pd); hv_frei(); return HV_FEHLER_SPEICHER; }
            g_hv.tab[g_hv.tab_n++] = pd; pdpt[pdpti] = (uint64_t)(uintptr_t)pd | 7;
        } else pd = (uint64_t*)(uintptr_t)(pdpt[pdpti] & ~0xFFFull);
        if (!(pd[pdi] & 1)) {
            pt = seite_neu();
            if (!pt || g_hv.tab_n >= HV_TAB_MAX) { if (pt) pmm_free_page(pt); hv_frei(); return HV_FEHLER_SPEICHER; }
            g_hv.tab[g_hv.tab_n++] = pt; pd[pdi] = (uint64_t)(uintptr_t)pt | 7;
        } else pt = (uint64_t*)(uintptr_t)(pd[pdi] & ~0xFFFull);
        pt[(gpa >> 12) & 511] = ph | blatt;
    }
    if (intel) {
        int r2 = vx_seiten();
        if (r2) { hv_frei(); return r2; }
        g_hv.intel = 1;
        for (int k = 0; k < 2; k++) { memset(g_hv.fx_gast[k], 0, 512); *(uint16_t*)(g_hv.fx_gast[k] + 0) = 0x037F; *(uint32_t*)(g_hv.fx_gast[k] + 24) = 0x1F80; }
        g_hv.aktiv = 1; g_hv.task_id = task_id; g_hv.cr3_besitzer = cr3; g_hv.ram_groesse = e->ram_groesse; g_hv.ram_user = ram_user;
        return 0;
    }
    uint8_t* v = g_hv.vmcb;
    /* Zusaetzlich zu Ausnahmen (keine abgefangen) wird abgefangen: echte Unterbrechungen, NMI, SMI, INIT, CPUID, INVD, HLT, Port-, MSR-Zugriffe, Shutdown */
    w32(v, C_INTERCEPT_EXC, 0);
    w32(v, C_INTERCEPT_3, (1u << 0) | (1u << 1) | (1u << 2) | (1u << 3) | (1u << 18) | (1u << 22) | (1u << 24) | (1u << 27) | (1u << 28) | (1u << 31));
    w32(v, C_INTERCEPT_4, 0x7Fu | (1u << 13));   /* VMRUN, VMMCALL, VMLOAD, VMSAVE, STGI, CLGI, SKINIT, XSETBV */
    w64(v, C_IOPM, (uint64_t)(uintptr_t)g_hv.iopm); w64(v, C_MSRPM, (uint64_t)(uintptr_t)g_hv.msrpm);
    w32(v, C_ASID, 1);
    w64(v, C_NP_ENABLE, 1); w64(v, C_N_CR3, (uint64_t)(uintptr_t)g_hv.pml4);
    for (int k = 0; k < 2; k++) { memset(g_hv.fx_gast[k], 0, 512); *(uint16_t*)(g_hv.fx_gast[k] + 0) = 0x037F; *(uint32_t*)(g_hv.fx_gast[k] + 24) = 0x1F80; }
    g_hv.aktiv = 1; g_hv.task_id = task_id; g_hv.cr3_besitzer = cr3; g_hv.ram_groesse = e->ram_groesse; g_hv.ram_user = ram_user;
    return 0;
}

struct hv_benutzer_ctx { uint64_t* pml4; uint64_t basis; };
static uint64_t benutzer_phys(void* ctx, uint64_t gpa) {
    struct hv_benutzer_ctx* c = ctx;
    return userspace_virt_to_phys(c->pml4, c->basis + gpa);
}

static void zustand_ein(const struct hv_zustand* z) {
    uint8_t* v = g_hv.vmcb;
    seg_ein(v, S_ES, &z->es); seg_ein(v, S_CS, &z->cs); seg_ein(v, S_SS, &z->ss); seg_ein(v, S_DS, &z->ds);
    seg_ein(v, S_FS, &z->fs); seg_ein(v, S_GS, &z->gs); seg_ein(v, S_LDTR, &z->ldtr); seg_ein(v, S_TR, &z->tr);
    seg_ein(v, S_GDTR, &z->gdtr); seg_ein(v, S_IDTR, &z->idtr);
    w8(v, S_CPL, (uint8_t)(z->cpl & 3));
    w64(v, S_EFER, z->efer | EFER_SVME);                 /* Pflicht: sonst lehnt VMRUN die VMCB ab */
    w64(v, S_CR0, z->cr0); w64(v, S_CR2, z->cr2); w64(v, S_CR3, z->cr3); w64(v, S_CR4, z->cr4);
    w64(v, S_DR6, z->dr6); w64(v, S_DR7, z->dr7); w64(v, S_GPAT, z->gpat);
    w64(v, S_RFLAGS, z->rflags | 2); w64(v, S_RIP, z->rip); w64(v, S_RSP, z->r[4]); w64(v, S_RAX, z->r[0]);
    w64(v, S_STAR, z->star); w64(v, S_LSTAR, z->lstar); w64(v, S_CSTAR, z->cstar); w64(v, S_SFMASK, z->sfmask); w64(v, S_KGSBASE, z->kgsbase);
    w64(v, S_SYSENTER_CS, z->sysenter_cs); w64(v, S_SYSENTER_ESP, z->sysenter_esp); w64(v, S_SYSENTER_EIP, z->sysenter_eip);
    w32(v, C_INT_STATE, z->int_shadow & 1);
    w32(v, C_CLEAN, 0);                                  /* alles neu laden */
    w8(v, C_TLB, 1);                                     /* TLB des Gastes verwerfen (Zustand kann sich geaendert haben) */
}

static void zustand_aus(struct hv_zustand* z, struct hv_gpr* g) {
    uint8_t* v = g_hv.vmcb;
    seg_aus(v, S_ES, &z->es); seg_aus(v, S_CS, &z->cs); seg_aus(v, S_SS, &z->ss); seg_aus(v, S_DS, &z->ds);
    seg_aus(v, S_FS, &z->fs); seg_aus(v, S_GS, &z->gs); seg_aus(v, S_LDTR, &z->ldtr); seg_aus(v, S_TR, &z->tr);
    seg_aus(v, S_GDTR, &z->gdtr); seg_aus(v, S_IDTR, &z->idtr);
    z->cpl = *(volatile uint8_t*)(v + S_CPL) & 3;
    z->efer = r64(v, S_EFER) & ~EFER_SVME;
    z->cr0 = r64(v, S_CR0); z->cr2 = r64(v, S_CR2); z->cr3 = r64(v, S_CR3); z->cr4 = r64(v, S_CR4);
    z->dr6 = r64(v, S_DR6); z->dr7 = r64(v, S_DR7); z->gpat = r64(v, S_GPAT);
    z->rflags = r64(v, S_RFLAGS); z->rip = r64(v, S_RIP);
    z->star = r64(v, S_STAR); z->lstar = r64(v, S_LSTAR); z->cstar = r64(v, S_CSTAR); z->sfmask = r64(v, S_SFMASK); z->kgsbase = r64(v, S_KGSBASE);
    z->sysenter_cs = r64(v, S_SYSENTER_CS); z->sysenter_esp = r64(v, S_SYSENTER_ESP); z->sysenter_eip = r64(v, S_SYSENTER_EIP);
    z->int_shadow = r32(v, C_INT_STATE) & 1;
    z->r[0] = r64(v, S_RAX); z->r[4] = r64(v, S_RSP);
    z->r[3] = g->v[0]; z->r[1] = g->v[1]; z->r[2] = g->v[2]; z->r[6] = g->v[3]; z->r[7] = g->v[4]; z->r[5] = g->v[5];
    for (int i = 0; i < 8; i++) z->r[8 + i] = g->v[6 + i];
}

static int hv_laufen_int(struct hv_zustand* z) {
    if (g_hv.intel) return hvx_laufen(z);
    uint8_t* v = g_hv.vmcb;
    struct hv_gpr g;
    g.v[0] = z->r[3]; g.v[1] = z->r[1]; g.v[2] = z->r[2]; g.v[3] = z->r[6]; g.v[4] = z->r[7]; g.v[5] = z->r[5];
    for (int i = 0; i < 8; i++) g.v[6 + i] = z->r[8 + i];
    zustand_ein(z);
    /* Einspeisen: neue Anforderung des Programms hat Vorrang, sonst die unterbrochene wiederholen */
    z->rsv2 = 0;
    const int vc = (int)(z->rsv1 & 1);                      /* Gast-Prozessor 0 oder 1 (vom Programm in rsv1 uebergeben) */
    if ((z->inj & 0x80000000u) && !g_hv.reinj[vc]) { w32(v, C_EVENTINJ, z->inj); w32(v, C_EVENTINJERR, z->inj_fehlercode); z->rsv2 = 1; }
    else if (g_hv.reinj[vc]) { w32(v, C_EVENTINJ, g_hv.reinj[vc]); w32(v, C_EVENTINJERR, g_hv.reinj_err[vc]); g_hv.reinj[vc] = 0; }
    else w32(v, C_EVENTINJ, 0);
    /* Unterbrechungsfenster: virtuelle Unterbrechung anstehen lassen und das Annehmen abfangen */
    uint32_t i3 = (1u << 0) | (1u << 1) | (1u << 2) | (1u << 3) | (1u << 18) | (1u << 22) | (1u << 24) | (1u << 27) | (1u << 28) | (1u << 31);
    uint32_t ic = 1u << 24;   /* V_INTR_MASKING */
    if (z->irq_fenster) { ic |= (1u << 8); i3 |= (1u << 4); w8(v, C_INT_VECTOR, 0xFF); }
    w32(v, C_INTERCEPT_3, i3); w32(v, C_INT_CTL, ic);

    /* Wirt: Unterbrechungen sperren, FPU sichern, Gast-FPU laden, SVM einschalten */
    uint64_t rfl; __asm__ volatile("pushfq; popq %0; cli" : "=r"(rfl) :: "memory");
    __asm__ volatile("fxsave %0" : "=m"(*(uint8_t(*)[512])g_hv.fx_wirt) :: "memory");
    __asm__ volatile("fxrstor %0" :: "m"(*(uint8_t(*)[512])g_hv.fx_gast[vc]) : "memory");
    uint64_t efer_alt = rdmsr_(MSR_EFER), hsave_alt = rdmsr_(MSR_VM_HSAVE);
    wrmsr_(MSR_EFER, efer_alt | EFER_SVME);
    wrmsr_(MSR_VM_HSAVE, (uint64_t)(uintptr_t)g_hv.hsave);

    hv_vmrun_stub((uint64_t)(uintptr_t)v, (uint64_t)(uintptr_t)g_hv.hvmcb, &g);

    wrmsr_(MSR_VM_HSAVE, hsave_alt);
    wrmsr_(MSR_EFER, efer_alt);
    __asm__ volatile("fxsave %0" : "=m"(*(uint8_t(*)[512])g_hv.fx_gast[vc]) :: "memory");
    __asm__ volatile("fxrstor %0" :: "m"(*(uint8_t(*)[512])g_hv.fx_wirt) : "memory");
    if (rfl & 0x200) __asm__ volatile("sti" ::: "memory");   /* (Systemaufrufe laufen mit IF=0; dann bleibt es so) */

    g_hv.laeufe++;
    uint64_t code = r64(v, C_EXITCODE);
    z->exit_code = code; z->info1 = r64(v, C_EXITINFO1); z->info2 = r64(v, C_EXITINFO2); z->laeufe = g_hv.laeufe;
    /* Eine beim Austritt unterbrochene Einspeisung (z.B. NPF waehrend der Zustellung) beim naechsten Lauf wiederholen */
    uint32_t ei = r32(v, C_EXITINTINFO);
    if (ei & 0x80000000u) { g_hv.reinj[vc] = ei; g_hv.reinj_err[vc] = r32(v, C_EXITINTERR); }
    zustand_aus(z, &g);
    int grund;
    switch (code) {
    case 0x60: case 0x61: case 0x62: case 0x63: grund = HV_G_ZEIT; break;
    case 0x64: grund = HV_G_IRQFENSTER; break;
    case 0x78:   /* HLT: die VMCB steht auf dem Befehl; dahinter weitermachen */
        z->rip = g_hv.nrips && r64(v, C_NRIP) ? r64(v, C_NRIP) : z->rip + 1;
        grund = HV_G_HLT; break;
    case 0x7F: grund = HV_G_SHUTDOWN; break;
    case 0x72: case 0x7B: case 0x7C: case 0x400: case 0x76:             /* CPUID, Port, MSR, NPF, INVD */
    case 0x80: case 0x81: case 0x82: case 0x83: case 0x84: case 0x85: case 0x86:   /* VMRUN ... SKINIT: im Interpreter -> #UD */
    case 0x8D:                                                          /* XSETBV */
        grund = HV_G_EMULIEREN; break;
    default: grund = HV_G_FEHLER; break;
    }
    z->grund = (uint32_t)grund;
    return grund;
}

int hv_befehl(uint64_t befehl, uint64_t arg2, uint64_t arg3) {
    struct task* t = task_current();
    switch (befehl) {
    case HV_BEFEHL_PRUEFEN: {
        struct virt_info vi; virt_info_lesen(&vi);
        if (vi.hersteller == VIRT_HERSTELLER_INTEL) return vx_vorbereiten(&vi) == 0 ? 1 : 0;
        return vi.hersteller == VIRT_HERSTELLER_AMD && vi.status == VIRT_VERFUEGBAR && (vi.flags & VIRT_F_GESCHACHTELT_SEITEN) ? 1 : 0;
    }
    case HV_BEFEHL_ERZEUGEN: {
        if (!t || !t->cr3) return HV_FEHLER_ZUSTAND;
        const struct hv_erzeugen* e = (const struct hv_erzeugen*)(uintptr_t)arg2;
        struct hv_benutzer_ctx c = { (uint64_t*)(uintptr_t)t->cr3, e->ram_adresse };
        if (e->ram_adresse & 4095) return HV_FEHLER_UNGUELTIG;
        return hv_erzeugen_int(e, benutzer_phys, &c, t->id, t->cr3, e->ram_adresse);
    }
    case HV_BEFEHL_LAUFEN: {
        if (!g_hv.aktiv || !t || g_hv.task_id != t->id || g_hv.cr3_besitzer != t->cr3) return HV_FEHLER_ZUSTAND;
        return hv_laufen_int((struct hv_zustand*)(uintptr_t)arg2);
    }
    case HV_BEFEHL_SELBSTTEST:
        if (g_hv.aktiv) return HV_FEHLER_ZUSTAND;            /* es laeuft schon ein Gast des Programms */
        return hv_selbsttest((char*)(uintptr_t)arg2, (int)arg3);
    case HV_BEFEHL_ENDEN:
        if (g_hv.aktiv && t && g_hv.task_id == t->id) hv_frei();
        return 0;
    }
    return HV_FEHLER_UNGUELTIG;
}

void hv_aufraeumen_fuer_task(int task_id) { if (g_hv.aktiv && g_hv.task_id == task_id) hv_frei(); }

/* ── Selbsttest im Kernel (Entwicklung): Gast mit 2 MB eigenem Speicher, Seiten bewusst vertauscht, 32-Bit mit Paging ── */
#define ST_SEITEN 512
static void* st_seite[ST_SEITEN];
static uint64_t st_phys(void* ctx, uint64_t gpa) { (void)ctx; return (uint64_t)(uintptr_t)st_seite[ST_SEITEN - 1 - (gpa >> 12)]; }
static uint8_t* st_zeiger(uint64_t gpa) { return (uint8_t*)st_seite[ST_SEITEN - 1 - (gpa >> 12)] + (gpa & 4095); }
static void st_an(char* d, int max, const char* s) { int l = 0; while (d[l]) l++; for (int i = 0; s[i] && l < max - 1; i++) d[l++] = s[i]; d[l] = 0; }
static void st_hex(char* d, int max, uint64_t v) { char b[19]; int n = 0; b[n++] = '0'; b[n++] = 'x'; for (int i = 15; i >= 0; i--) if ((v >> (4 * i)) || i == 0 || n > 2) b[n++] = "0123456789ABCDEF"[(v >> (4 * i)) & 15]; b[n] = 0; st_an(d, max, b); }

int hv_selbsttest(char* text, int max) {
    text[0] = 0;
    memset(st_seite, 0, sizeof st_seite);
    for (int i = 0; i < ST_SEITEN; i++) { st_seite[i] = pmm_alloc_page(); if (!st_seite[i]) { st_an(text, max, "Zu wenig Speicher.\n"); goto weg; } memset(st_seite[i], 0, 4096); }
    struct hv_erzeugen e; memset(&e, 0, sizeof e);
    e.ram_groesse = ST_SEITEN * 4096ull; e.anzahl_loecher = 1; e.loecher[0].von = 0xB8000; e.loecher[0].bis = 0xB9000;
    int r = hv_erzeugen_int(&e, st_phys, 0, -1, 0, 0);
    if (r != 0) { st_an(text, max, "Erzeugen fehlgeschlagen: "); st_hex(text, max, (uint64_t)(int64_t)r); st_an(text, max, "\n"); goto weg; }
    /* Gast-Speicher: Seitentabelle (32-Bit, 4-MB-Seite), GDT, IDT, Code, Unterbrechungsroutine */
    *(uint32_t*)st_zeiger(0x2000) = 0x83;                                   /* PDE 0: Present, RW, PS: 0..4 MB identisch */
    uint64_t* gdt = (uint64_t*)st_zeiger(0x4000);
    gdt[1] = 0x00CF9A000000FFFFull; gdt[2] = 0x00CF92000000FFFFull;
    uint8_t* idt = st_zeiger(0x3000);
    *(uint16_t*)(idt + 0x20 * 8 + 0) = 0x0100; *(uint16_t*)(idt + 0x20 * 8 + 2) = 0x08; idt[0x20 * 8 + 5] = 0x8E; *(uint16_t*)(idt + 0x20 * 8 + 6) = 0x0001;   /* Handler 0x10100 */
    static const uint8_t code[] = {
        0xB8, 0x34, 0x12, 0x00, 0x00,           /* mov eax, 0x1234           */
        0x66, 0xBA, 0x78, 0x05,                 /* mov dx, 0x0578            */
        0xEE,                                   /* out dx, al       -> EMULIEREN (Port) */
        0x8B, 0x1D, 0x00, 0x80, 0x0B, 0x00,     /* mov ebx,[0xB8000] -> EMULIEREN (Loch) */
        0xA3, 0x00, 0x18, 0x00, 0x00,           /* mov [0x1800], eax         */
        0x31, 0xC0,                             /* xor eax, eax              */
        0x0F, 0xA2,                             /* cpuid            -> EMULIEREN */
        0xFB,                                   /* sti                       */
        0xEB, 0xFE,                             /* jmp $            (wartet auf die Unterbrechung) */
    };
    memcpy(st_zeiger(0x10000), code, sizeof code);
    static const uint8_t handler[] = {
        0xC7, 0x05, 0x04, 0x18, 0x00, 0x00, 0xCD, 0xAB, 0x00, 0x00,   /* mov dword [0x1804], 0xABCD */
        0xF4,                                                         /* hlt */
    };
    memcpy(st_zeiger(0x10100), handler, sizeof handler);

    struct hv_zustand z; memset(&z, 0, sizeof z);
    z.cs.sel = 0x08; z.cs.attr = 0xC9B; z.cs.limit = 0xFFFFFFFFu;
    z.ss.sel = z.ds.sel = z.es.sel = z.fs.sel = z.gs.sel = 0x10; z.ss.attr = z.ds.attr = z.es.attr = z.fs.attr = z.gs.attr = 0xC93;
    z.ss.limit = z.ds.limit = z.es.limit = z.fs.limit = z.gs.limit = 0xFFFFFFFFu;
    z.ldtr.attr = 0x82; z.ldtr.limit = 0xFFFF; z.tr.attr = 0x8B; z.tr.limit = 0xFFFF;
    z.gdtr.base = 0x4000; z.gdtr.limit = 0x17; z.idtr.base = 0x3000; z.idtr.limit = 0x7FF;
    z.cr0 = 0x80000011u | 0x60000000u; z.cr3 = 0x2000; z.cr4 = 0x10;   /* PG, PE; PSE */
    z.dr6 = 0xFFFF0FF0u; z.dr7 = 0x400; z.gpat = 0x0007040600070406ull;
    z.rflags = 2; z.rip = 0x10000; z.r[4] = 0x9000;
    int ioio = 0, npf = 0, cpuid_n = 0, fenster = 0, hlt = 0, zeit = 0, schlecht = 0; uint64_t port = 0;
    for (int lauf = 0; lauf < 60 && !hlt && !schlecht; lauf++) {
        z.irq_fenster = 1; z.inj = 0;
        if (fenster) { z.inj = 0x80000000u | 0x20; z.irq_fenster = 0; fenster = 2; }
        int g = hv_laufen_int(&z);
        if (fenster == 2) fenster = 3;
        switch (g) {
        case HV_G_EMULIEREN:
            if (z.exit_code == 0x7B) { ioio++; port = (z.info1 >> 16) & 0xFFFF; z.rip = z.info2; }
            else if (z.exit_code == 0x400) { npf++; z.r[3] = 0x600DF00Dull; z.rip += 6; }
            else if (z.exit_code == 0x72) { cpuid_n++; z.r[0] = 0x57393558u; z.rip += 2; }
            else schlecht = 1;
            break;
        case HV_G_IRQFENSTER: if (fenster == 0) fenster = 1; break;
        case HV_G_HLT: hlt = 1; break;
        case HV_G_ZEIT: zeit++; break;
        default: schlecht = g + 100; break;
        }
    }
    st_an(text, max, "Austritte: Port "); st_hex(text, max, (uint64_t)ioio); st_an(text, max, " ("); st_hex(text, max, port); st_an(text, max, "), Loch "); st_hex(text, max, (uint64_t)npf);
    st_an(text, max, ", CPUID "); st_hex(text, max, (uint64_t)cpuid_n); st_an(text, max, ", Fenster "); st_hex(text, max, (uint64_t)fenster); st_an(text, max, ", Zeit "); st_hex(text, max, (uint64_t)zeit); st_an(text, max, "\n");
    st_an(text, max, "Gast-Speicher 0x1800 = "); st_hex(text, max, *(uint32_t*)st_zeiger(0x1800)); st_an(text, max, ", 0x1804 = "); st_hex(text, max, *(uint32_t*)st_zeiger(0x1804)); st_an(text, max, "\n");
    st_an(text, max, "ebx nach Loch = "); st_hex(text, max, z.r[3]); st_an(text, max, ", rip = "); st_hex(text, max, z.rip); st_an(text, max, ", Fehler = "); st_hex(text, max, (uint64_t)schlecht);
    st_an(text, max, ", letzter Code = "); st_hex(text, max, z.exit_code); st_an(text, max, "\n");
    {
        int ok = hlt && ioio == 1 && port == 0x578 && npf == 1 && cpuid_n == 1 && *(uint32_t*)st_zeiger(0x1800) == 0x1234 && *(uint32_t*)st_zeiger(0x1804) == 0xABCD && !schlecht;
        st_an(text, max, ok ? "Selbsttest: bestanden\n" : "Selbsttest: NICHT bestanden\n");
        hv_frei();
        for (int i = 0; i < ST_SEITEN; i++) if (st_seite[i]) pmm_free_page(st_seite[i]);
        return ok ? 0 : 1;
    }
weg:
    for (int i = 0; i < ST_SEITEN; i++) if (st_seite[i]) pmm_free_page(st_seite[i]);
    return 2;
}
