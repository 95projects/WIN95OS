/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
#include "task.h"
#include "s3.h"
#include "watchdog.h"
#include "acpi.h"
#include "apic.h"
#include "pic.h"
#include "timer.h"
#include "smp.h"
#include "smp_lock.h"
#include "idt.h"
#include "vmm.h"
#include "string.h"
#include "serial.h"
#include "io.h"
#include "userspace.h"

/*
 * Ruhezustand (S3) — Kern. Siehe s3.h und RUHEZUSTAND_STATUS.md.
 *
 * Wichtig fuer das Lesen: s3_ctx_save() verhaelt sich wie setjmp() und kehrt beim
 * Aufwachen ein ZWEITES Mal zurueck. Alles, was nach der Rueckkehr gebraucht wird,
 * steht deshalb in globalen/statischen Variablen, nicht in Registern oder lokalen
 * Variablen, die zwischen den beiden Rueckkehren veraendert wurden.
 */

#define S3_WAKE_PHYS 0x7000u

struct s3_ctx {
    uint64_t rbx, rbp, r12, r13, r14, r15, rsp, rip;   /*  0 ..  56 */
    uint64_t cr0, cr3, cr4;                            /* 64 ..  80 */
    uint8_t  gdtr[16];                                 /* 88 */
    uint8_t  idtr[16];                                 /* 104 */
    uint64_t tr;                                       /* 120 */
} __attribute__((aligned(16)));

struct s3_msrs {
    uint64_t efer, star, lstar, sfmask, fsbase, gsbase, kgsbase, pat, apicbase;
};

extern uint8_t s3_stub_start[], s3_stub_end[], s3_patch_cr3[], s3_patch_ctx[], s3_patch_restore[];

/* PM1-Statusbits (ACPI 4.8.3.1) */
#define PM1_WAK_STS     (1u << 15)
#define PM1_STATUS_ALLE 0xC731u    /* TMR, BM, GBL, PWRBTN, SLPBTN, RTC, PCIEXP_WAKE, WAK (alles Write-1-to-clear) */
#define PM1_PWRBTN_EN   (1u << 8)
#define PM1_SLP_EN      (1u << 13)

static struct s3_ctx   g_bsp_ctx;
static struct s3_ctx   g_ap_ctx[SMP_MAX_KERNE];
static struct s3_msrs  g_bsp_msr;
static struct s3_msrs  g_ap_msr[SMP_MAX_KERNE];
static uint8_t         g_bsp_fpu[512] __attribute__((aligned(16)));
static uint8_t         g_ap_fpu[SMP_MAX_KERNE][512] __attribute__((aligned(16)));

static volatile int    g_park = 0;                         /* NMI soll parken */
static volatile int    g_geparkt[SMP_MAX_KERNE];
static volatile int    g_ap_wach[SMP_MAX_KERNE];
volatile int           g_s3_ap_wake = 0;

/* Ergebnis-/Zustandsspeicher fuer den Aufwachzweig (siehe Kopfkommentar) */
static uint32_t g_pm1a_cnt, g_pm1b_cnt, g_pm1a_evt, g_pm1b_evt;
static uint16_t g_typa, g_typb;
static uint64_t g_facs;
static uint64_t g_flags;
static const char* g_status = "noch nicht geprueft";

/* MTRR-Schnappschuss (nur zurueckgeschrieben, wenn die Firmware sie nicht selbst wiederhergestellt hat) */
#define MTRR_MAX_VAR 16
static struct {
    int gueltig, vcnt;
    uint64_t def, fix[11], base[MTRR_MAX_VAR], mask[MTRR_MAX_VAR];
} g_mtrr;
static const uint32_t g_mtrr_fix_msr[11] = {
    0x250, 0x258, 0x259, 0x268, 0x269, 0x26A, 0x26B, 0x26C, 0x26D, 0x26E, 0x26F
};

static inline uint64_t rdmsr_(uint32_t m) {
    uint32_t lo, hi;
    __asm__ volatile("rdmsr" : "=a"(lo), "=d"(hi) : "c"(m));
    return ((uint64_t)hi << 32) | lo;
}
static inline void wrmsr_(uint32_t m, uint64_t v) {
    __asm__ volatile("wrmsr" : : "a"((uint32_t)v), "d"((uint32_t)(v >> 32)), "c"(m) : "memory");
}

static void hex(uint64_t v, int n) { serial_debug_put_hex(v, n); }

/* ─── Zustand einzelner Kerne ───────────────────────────────────────── */

static int hat_pat(void) {
    uint32_t a, b, c, d;
    __asm__ volatile("cpuid" : "=a"(a), "=b"(b), "=c"(c), "=d"(d) : "a"(1), "c"(0));
    return (d >> 16) & 1;
}

static void msrs_sichern(struct s3_msrs* m) {
    m->efer    = rdmsr_(0xC0000080);
    m->star    = rdmsr_(0xC0000081);
    m->lstar   = rdmsr_(0xC0000082);
    m->sfmask  = rdmsr_(0xC0000084);
    m->fsbase  = rdmsr_(0xC0000100);
    m->gsbase  = rdmsr_(0xC0000101);
    m->kgsbase = rdmsr_(0xC0000102);
    m->pat     = hat_pat() ? rdmsr_(0x277) : 0;
    m->apicbase = rdmsr_(0x1B);
}

static void msrs_wiederherstellen(const struct s3_msrs* m) {
    wrmsr_(0xC0000080, m->efer);
    wrmsr_(0xC0000081, m->star);
    wrmsr_(0xC0000082, m->lstar);
    wrmsr_(0xC0000084, m->sfmask);
    wrmsr_(0xC0000100, m->fsbase);
    wrmsr_(0xC0000101, m->gsbase);
    wrmsr_(0xC0000102, m->kgsbase);
    if (hat_pat()) wrmsr_(0x277, m->pat);
    wrmsr_(0x1B, m->apicbase);
}

/* Task-Register: die GDT ist wieder da, aber TR ist nach dem Reset 0 und der TSS-Eintrag
 * steht noch auf "busy" (0x8B) — ltr verlangt "available" (0x89). */
static void tr_neu_laden(uint16_t sel) {
    struct { uint16_t l; uint64_t b; } __attribute__((packed)) g;
    __asm__ volatile("sgdt %0" : "=m"(g));
    uint8_t* e = (uint8_t*)(uintptr_t)(g.b + (sel & ~7u));
    e[5] = 0x89;
    __asm__ volatile("ltr %0" : : "r"(sel));
}

/* ─── MTRR ──────────────────────────────────────────────────────────── */

static int hat_mtrr(void) {
    uint32_t a, b, c, d;
    __asm__ volatile("cpuid" : "=a"(a), "=b"(b), "=c"(c), "=d"(d) : "a"(1), "c"(0));
    if (c & (1u << 31)) return 0;      /* Hypervisor: MTRRs nicht anfassen */
    return (d >> 12) & 1;
}

static void mtrr_sichern(void) {
    g_mtrr.gueltig = 0;
    if (!hat_mtrr()) return;
    uint64_t cap = rdmsr_(0xFE);
    int v = (int)(cap & 0xFF);
    if (v > MTRR_MAX_VAR) v = MTRR_MAX_VAR;
    g_mtrr.vcnt = v;
    g_mtrr.def = rdmsr_(0x2FF);
    if (cap & (1 << 8)) for (int i = 0; i < 11; i++) g_mtrr.fix[i] = rdmsr_(g_mtrr_fix_msr[i]);
    for (int i = 0; i < v; i++) {
        g_mtrr.base[i] = rdmsr_(0x200 + 2 * i);
        g_mtrr.mask[i] = rdmsr_(0x201 + 2 * i);
    }
    g_mtrr.gueltig = 1;
}

/* Gleicht die MTRRs des aufrufenden Kerns mit dem Schnappschuss ab; schreibt nur bei Abweichung
 * (auf echter Hardware stellt die Firmware sie beim Aufwachen meist selbst wieder her). */
static void mtrr_pruefen_und_setzen(void) {
    if (!g_mtrr.gueltig || !hat_mtrr()) return;
    int abw = (rdmsr_(0x2FF) != g_mtrr.def);
    uint64_t cap = rdmsr_(0xFE);
    if (cap & (1 << 8)) for (int i = 0; i < 11 && !abw; i++) if (rdmsr_(g_mtrr_fix_msr[i]) != g_mtrr.fix[i]) abw = 1;
    for (int i = 0; i < g_mtrr.vcnt && !abw; i++)
        if (rdmsr_(0x200 + 2 * i) != g_mtrr.base[i] || rdmsr_(0x201 + 2 * i) != g_mtrr.mask[i]) abw = 1;
    if (!abw) return;

    serial_debug_print("[s3] MTRR weichen ab, schreibe zurueck\n");
    /* Intel SDM Vol.3 11.11.7.2: Caches aus, MTRRs aus, schreiben, MTRRs an, Caches an */
    uint64_t cr0, cr4;
    __asm__ volatile("cli");
    __asm__ volatile("mov %%cr0, %0" : "=r"(cr0));
    __asm__ volatile("mov %%cr4, %0" : "=r"(cr4));
    __asm__ volatile("mov %0, %%cr0" : : "r"((cr0 | (1ULL << 30)) & ~(1ULL << 29)) : "memory");
    __asm__ volatile("wbinvd");
    __asm__ volatile("mov %0, %%cr4" : : "r"(cr4 & ~(1ULL << 7)) : "memory");   /* PGE aus (leert TLB) */
    wrmsr_(0x2FF, g_mtrr.def & ~(1ULL << 11));
    if (cap & (1 << 8)) for (int i = 0; i < 11; i++) wrmsr_(g_mtrr_fix_msr[i], g_mtrr.fix[i]);
    for (int i = 0; i < g_mtrr.vcnt; i++) {
        wrmsr_(0x200 + 2 * i, g_mtrr.base[i]);
        wrmsr_(0x201 + 2 * i, g_mtrr.mask[i]);
    }
    wrmsr_(0x2FF, g_mtrr.def);
    __asm__ volatile("wbinvd");
    __asm__ volatile("mov %0, %%cr0" : : "r"(cr0) : "memory");
    __asm__ volatile("mov %0, %%cr4" : : "r"(cr4) : "memory");
}

/* ─── Zusatzkerne ───────────────────────────────────────────────────── */

/* Wird aus dem NMI-Handler gerufen. Gibt 1 zurueck, wenn der NMI uns gehoerte. */
int s3_nmi_behandeln(void) {
    if (!g_park) return 0;
    volatile int k = smp_eigener_kern_index();
    if (k <= 0) return 1;                   /* der BSP parkt nicht */

    __asm__ volatile("fxsave %0" : "=m"(g_ap_fpu[k]));
    msrs_sichern(&g_ap_msr[k]);
    if (s3_ctx_save(&g_ap_ctx[k]) == 0) {
        g_geparkt[k] = 1;
        for (;;) __asm__ volatile("cli; hlt");
    }

    /* ── Zusatzkern ist (nach Neustart ueber INIT/SIPI) wieder hier ── */
    k = smp_eigener_kern_index();
    msrs_wiederherstellen(&g_ap_msr[k]);
    tr_neu_laden((uint16_t)g_ap_ctx[k].tr);
    mtrr_pruefen_und_setzen();
    fpu_xcr0_wiederherstellen();   /* XCR0 ist nach dem Aufwachen wieder 1 (nur x87) */
    __asm__ volatile("fxrstor %0" : : "m"(g_ap_fpu[k]));
    apic_lokal_aktivieren();
    { extern void cpu_leistung_kern_init(void); cpu_leistung_kern_init(); }   /* CPPC/HWP-Register sind nach S3 zurueckgesetzt */
    apic_timer_lokal_starten(AP_PREEMPTION_VEKTOR);
    g_ap_wach[k] = 1;
    smp_kern_ipi_bereit_setzen(k, 1);   /* SMP-Phase 2: nach dem Aufwachen wieder IPI-faehig (Shootdown-Timeout hatte ihn evtl. abgemeldet) */
    return 1;
}

/* Von ap_long_mode_entry() (smp.c) auf dem frisch gestarteten Kern gerufen. */
void s3_ap_aufwachen(int kern_index) {
    userspace_init_nx();    /* NXE vor jedem Zugriff auf NX-Seiten */
    s3_ctx_restore(&g_ap_ctx[kern_index]);
}

static int aps_parken(void) {
    int n = smp_kern_anzahl();
    int erwartet = 0;
    for (int i = 1; i < n; i++) { g_geparkt[i] = 0; g_ap_wach[i] = 0; }
    g_park = 1;
    for (int i = 1; i < n; i++) {
        if (!smp_kern_parkbar(i)) continue;
        erwartet++;
        apic_nmi_ipi_senden(smp_kern_apic_id(i));
    }
    for (int ms = 0; ms < 2000; ms++) {
        int fertig = 0;
        for (int i = 1; i < n; i++) if (smp_kern_parkbar(i) && g_geparkt[i]) fertig++;
        if (fertig == erwartet) return 0;
        timer_busy_delay_ms(1);
    }
    return -1;
}

/* Parkt hatten alle Kerne, die NICHT mehr laufen duerfen -> neu starten und auf Rueckmeldung warten. */
static void aps_wecken(void) {
    int n = smp_kern_anzahl();
    g_s3_ap_wake = 1;
    for (int i = 1; i < n; i++) {
        if (!g_geparkt[i]) continue;
        g_ap_wach[i] = 0;
        smp_kern_neu_starten(i);
        for (int ms = 0; ms < 1000 && !g_ap_wach[i]; ms++) timer_busy_delay_ms(1);
        if (!g_ap_wach[i]) {
            serial_debug_print("[s3] Zusatzkern ");
            hex(i, 2);
            serial_debug_print(" meldet sich nicht (wird nicht mehr genutzt)\n");
        }
    }
    g_s3_ap_wake = 0;
    g_park = 0;
}

/* ─── Plattform ─────────────────────────────────────────────────────── */

int s3_verfuegbar(void) {
    uint16_t ta, tb; uint64_t facs; uint32_t e1, e2;
    if (!acpi_s3_info(&ta, &tb, &facs, &e1, &e2)) {
        g_status = "Plattform meldet keinen Ruhezustand (S3)";
        return 0;
    }
    if (!acpi_get_pm1a_ctrl()) { g_status = "kein PM1a-Steuerport"; return 0; }
    uint64_t cr3;
    __asm__ volatile("mov %%cr3, %0" : "=r"(cr3));
    if (cr3 >= 0x100000000ULL) { g_status = "Seitentabellen ueber 4 GB"; return 0; }
    uint32_t blob = (uint32_t)(s3_stub_end - s3_stub_start);
    if (blob > 0x800) { g_status = "Aufwach-Stub zu gross"; return 0; }
    g_status = "bereit";
    return 1;
}

const char* s3_status_text(void) { return g_status; }

static int s3_ruhezustand_innen(void);
int s3_ruhezustand(void) {
    watchdog_aus();
    int r = s3_ruhezustand_innen();
    watchdog_wieder_an();
    return r;
}
static int s3_ruhezustand_innen(void) {
    if (!s3_verfuegbar()) return S3_NICHT_UNTERSTUETZT;
    if (g_kernel_lock_besitzer != smp_eigener_kern_index() || smp_eigener_kern_index() != 0)
        return S3_NICHT_GESPERRT;

    acpi_s3_info(&g_typa, &g_typb, &g_facs, &g_pm1a_evt, &g_pm1b_evt);
    g_pm1a_cnt = acpi_get_pm1a_ctrl();
    g_pm1b_cnt = acpi_get_pm1b_ctrl();

    serial_debug_print("[s3] Ruhezustand: SLP_TYP=");
    hex(g_typa, 2); serial_debug_print("/"); hex(g_typb, 2);
    serial_debug_print(" FACS="); hex(g_facs, 8); serial_debug_print("\n");

    /* FACS (liegt oft im ACPI-NVS-Bereich): sicherheitshalber eigens abbilden */
    vmm_map_page(g_facs & ~0xFFFULL, g_facs & ~0xFFFULL, PTE_PRESENT | PTE_WRITABLE);
    if (g_facs & 0xFFF) { /* FACS ueberlappt evtl. die Folgeseite */
        vmm_map_page((g_facs & ~0xFFFULL) + 0x1000, (g_facs & ~0xFFFULL) + 0x1000, PTE_PRESENT | PTE_WRITABLE);
    }
    volatile uint8_t* facs = (volatile uint8_t*)(uintptr_t)g_facs;
    if (!(facs[0] == 'F' && facs[1] == 'A' && facs[2] == 'C' && facs[3] == 'S')) {
        g_status = "FACS-Signatur falsch";
        return S3_NICHT_UNTERSTUETZT;
    }

    s3_geraete_ruhen();

    /* 1. Zusatzkerne anhalten */
    if (aps_parken() != 0) {
        serial_debug_print("[s3] Zusatzkerne liessen sich nicht parken, breche ab\n");
        aps_wecken();
        s3_geraete_wecken();
        return S3_ZUSATZKERNE;
    }

    __asm__ volatile("pushfq; pop %0; cli" : "=r"(g_flags) : : "memory");

    /* 2. Zustand sichern */
    msrs_sichern(&g_bsp_msr);
    mtrr_sichern();
    apic_s3_sichern();
    pic_s3_sichern();
    __asm__ volatile("fxsave %0" : "=m"(g_bsp_fpu));

    /* 3. Aufwach-Stub einrichten */
    uint32_t blob = (uint32_t)(s3_stub_end - s3_stub_start);
    uint8_t* ziel = (uint8_t*)(uintptr_t)S3_WAKE_PHYS;
    memcpy(ziel, s3_stub_start, blob);
    uint64_t cr3;
    __asm__ volatile("mov %%cr3, %0" : "=r"(cr3));
    *(uint64_t*)(ziel + (s3_patch_cr3 - s3_stub_start)) = cr3;
    *(uint64_t*)(ziel + (s3_patch_ctx - s3_stub_start)) = (uint64_t)(uintptr_t)&g_bsp_ctx;
    *(uint64_t*)(ziel + (s3_patch_restore - s3_stub_start)) = (uint64_t)(uintptr_t)s3_ctx_restore;

    /* FACS: 32-Bit-Real-Mode-Vektor (von jeder Firmware unterstuetzt), 64-Bit-Vektor aus */
    *(volatile uint32_t*)(facs + 12) = S3_WAKE_PHYS;
    if (facs[32] >= 1) {
        *(volatile uint64_t*)(facs + 24) = 0;
        if (facs[32] >= 2) *(volatile uint32_t*)(facs + 36) &= ~1u;   /* OSPM: kein 64-Bit-Aufwachen */
    }

    /* Aufwachen per Netzschalter erlauben; offene Statusbits loeschen */
    {
        uint32_t en_a = g_pm1a_evt + 2;                    /* PM1_EN = Ereignisblock + Laenge/2 (2 Byte) */
        outw((uint16_t)en_a, inw((uint16_t)en_a) | PM1_PWRBTN_EN);
        outw((uint16_t)g_pm1a_evt, PM1_STATUS_ALLE);
        if (g_pm1b_evt) outw((uint16_t)g_pm1b_evt, PM1_STATUS_ALLE);
    }

    /* 4. Einschlafen. s3_ctx_save() kehrt beim Aufwachen ein zweites Mal zurueck (mit 1). */
    if (s3_ctx_save(&g_bsp_ctx) == 0) {
        __asm__ volatile("wbinvd");
        serial_debug_print("[s3] schreibe SLP_EN\n");

        /* ACPI 16.3.x: erst SLP_TYP, dann SLP_EN */
        uint16_t a = inw((uint16_t)g_pm1a_cnt);
        a = (uint16_t)((a & ~0x3C00u & ~PM1_SLP_EN) | ((g_typa & 7u) << 10));
        outw((uint16_t)g_pm1a_cnt, a);
        if (g_pm1b_cnt) {
            uint16_t b = inw((uint16_t)g_pm1b_cnt);
            b = (uint16_t)((b & ~0x3C00u & ~PM1_SLP_EN) | ((g_typb & 7u) << 10));
            outw((uint16_t)g_pm1b_cnt, b);
        }
        outw((uint16_t)g_pm1a_cnt, a | PM1_SLP_EN);
        if (g_pm1b_cnt) {
            uint16_t b = inw((uint16_t)g_pm1b_cnt);
            outw((uint16_t)g_pm1b_cnt, (uint16_t)(b | PM1_SLP_EN));
        }

        /* Schlaeft die Hardware wirklich, kommt hier nichts mehr an. Ist nach einer Weile
         * noch Code aktiv, ist S3 fehlgeschlagen. */
        for (int ms = 0; ms < 3000; ms++) {
            if (inw((uint16_t)g_pm1a_evt) & PM1_WAK_STS) break;
            timer_busy_delay_ms(1);
        }
        serial_debug_print("[s3] nicht eingeschlafen\n");
        outw((uint16_t)g_pm1a_evt, PM1_STATUS_ALLE);
        if (g_pm1b_evt) outw((uint16_t)g_pm1b_evt, PM1_STATUS_ALLE);
        __asm__ volatile("sti");
        s3_geraete_wecken();
        aps_wecken();
        __asm__ volatile("push %0; popfq" : : "r"(g_flags) : "memory", "cc");
        return S3_KEIN_SCHLAF;
    }

    /* ───── Hier laeuft der BSP nach dem Aufwachen weiter ───── */
    outb(0x3F8, 'R');
    msrs_wiederherstellen(&g_bsp_msr);
    tr_neu_laden((uint16_t)g_bsp_ctx.tr);
    mtrr_pruefen_und_setzen();
    fpu_xcr0_wiederherstellen();   /* XCR0 ist nach dem Aufwachen wieder 1 (nur x87) */
    __asm__ volatile("fxrstor %0" : : "m"(g_bsp_fpu));
    apic_s3_wiederherstellen();
    pic_s3_wiederherstellen();
    { extern void cpu_leistung_kern_init(void); cpu_leistung_kern_init(); }   /* CPPC/HWP-Register sind nach S3 zurueckgesetzt */
    timer_s3_wiederherstellen();

    /* SCI_EN: manche Firmware laesst ACPI nach dem Aufwachen ausgeschaltet */
    if (!(inw((uint16_t)g_pm1a_cnt) & 1)) {
        uint32_t smi, evl; uint32_t fl; uint8_t en;
        int el;
        acpi_get_pm1_ereignis(&evl, &el, &fl, &smi, &en);
        if (smi && en) outb((uint16_t)smi, en);
    }
    /* Freigabe des Netzschalters kann nach dem Aufwachen zurueckgesetzt sein (QEMU tut das) */
    outw((uint16_t)(g_pm1a_evt + 2), inw((uint16_t)(g_pm1a_evt + 2)) | PM1_PWRBTN_EN);
    outw((uint16_t)g_pm1a_evt, PM1_STATUS_ALLE);
    if (g_pm1b_evt) outw((uint16_t)g_pm1b_evt, PM1_STATUS_ALLE);

    serial_debug_print("[s3] aufgewacht\n");
    __asm__ volatile("sti");
    s3_geraete_wecken();
    aps_wecken();
    serial_debug_print("[s3] Zusatzkerne wieder da\n");

    __asm__ volatile("push %0; popfq" : : "r"(g_flags) : "memory", "cc");
    return S3_OK;
}
