/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
#include "fb_wc.h"
#include "framebuffer.h"
#include "vmm.h"
#include "string.h"
#include "timer.h"

/*
 * Framebuffer-Speichertyp: Write-Combining (WC) ueber PAT.
 *
 * AUSGANGSLAGE: Der Bootloader bildet die ersten 4 GB (und einen Framebuffer darueber)
 * mit 2-MB-Seiten und nur PRESENT|WRITABLE ab, also Seitentyp "WB". Der wirksame
 * Speichertyp haengt dann von den MTRRs der Firmware ab -- und die legen das PCI-
 * Fenster, in dem der Framebuffer sitzt, oft als UC fest (so auch in QEMU/OVMF:
 * 0x80000000-0xFFFFFFFF = UC). Auf UC kostet jeder Schreibzugriff eine eigene
 * Bus-Transaktion; ein Vollbild-Kopieren dauert Sekunden.
 *
 * VORGEHEN: PAT-Eintrag 4 (PAT=1,PCD=0,PWT=0) auf WC stellen und die Framebuffer-
 * Seiten als 4-KB-Seiten mit PAT-Bit abbilden. Nach Intel SDM Vol. 3, Tab. 11-7
 * ueberstimmt ein PAT-Typ WC einen MTRR-Typ UC/WT/WP/WB (Ergebnis WC); deshalb
 * werden die MTRRs der Firmware NICHT angefasst (das ist der heikle Teil, und er
 * waere pro Kern noetig). Jeder weitere Kern setzt nur den PAT-MSR selbst.
 *
 * GRENZEN: Ohne PAT (CPUID.1:EDX[16]) bleibt alles wie bisher. Ob ein bestimmter Rechner
 * dadurch schneller wird, laesst sich nur dort messen -- in QEMU ist der Framebuffer
 * normaler Speicher (die Messung im Geraete-Manager zeigt dort nur RAM-Tempo).
 */

#define MSR_MTRRCAP   0x0FE
#define MSR_PAT       0x277
#define MSR_MTRR_DEF  0x2FF
#define PTE_PAT4K     (1ULL << 7)

static void anh_(char* d, const char* s, size_t n) {
    size_t l = 0; while (d[l]) l++;
    while (*s && l + 1 < n) d[l++] = *s++;
    d[l] = 0;
}

enum { E_UNBEKANNT = 0, E_KEIN_PAT, E_AKTIV, E_UNGEEIGNET, E_FEHLER, E_ABBILDUNG };
static int ergebnis;
static int fw_typ = -1;          /* MTRR-Typ der Firmware am Framebuffer: 0 UC, 1 WC, 4 WT, 5 WP, 6 WB, -1 unbekannt */
static uint64_t pat_neu;
static uint64_t mess_mb_s;       /* 0 = nicht gemessen */
static uint64_t g_tsc_hz;        /* TSC-Takte je Sekunde (aus fb_wc_messen), 0 = unbekannt */

static inline uint64_t rdmsr_(uint32_t m) {
    uint32_t lo, hi; __asm__ volatile("rdmsr" : "=a"(lo), "=d"(hi) : "c"(m)); return ((uint64_t)hi << 32) | lo;
}
static inline void wrmsr_(uint32_t m, uint64_t v) {
    __asm__ volatile("wrmsr" : : "a"((uint32_t)v), "d"((uint32_t)(v >> 32)), "c"(m) : "memory");
}
static inline uint64_t rdtsc_(void) {
    uint32_t lo, hi; __asm__ volatile("rdtsc" : "=a"(lo), "=d"(hi)); return ((uint64_t)hi << 32) | lo;
}
static void cpuid_(uint32_t leaf, uint32_t* a, uint32_t* b, uint32_t* c, uint32_t* d) {
    __asm__ volatile("cpuid" : "=a"(*a), "=b"(*b), "=c"(*c), "=d"(*d) : "a"(leaf), "c"(0));
}

/* PAT-MSR schreiben: Unterbrechungen aus, Caches leeren, TLB leeren (SDM 11.12.4). */
static void pat_schreiben(uint64_t wert) {
    uint64_t rflags, cr3;
    __asm__ volatile("pushfq; pop %0; cli" : "=r"(rflags));
    __asm__ volatile("wbinvd" : : : "memory");
    wrmsr_(MSR_PAT, wert);
    __asm__ volatile("wbinvd" : : : "memory");
    __asm__ volatile("mov %%cr3, %0; mov %0, %%cr3" : "=r"(cr3) : : "memory");
    if (rflags & (1ULL << 9)) __asm__ volatile("sti");
}

void fb_wc_kern_anwenden(void) {
    if (ergebnis == E_AKTIV) pat_schreiben(pat_neu);
}

/* Typ des Firmware-MTRR, der den Framebuffer-Anfang deckt (nur zur Anzeige). */
static int mtrr_typ_bei(uint64_t adr, uint32_t phys_bits) {
    uint32_t a, b, c, d;
    cpuid_(1, &a, &b, &c, &d);
    if (!((d >> 12) & 1)) return -1;
    uint64_t def = rdmsr_(MSR_MTRR_DEF);
    if (!(def & (1ULL << 11))) return -1;
    uint64_t pm = ((1ULL << phys_bits) - 1) & ~0xFFFULL;
    int vcnt = (int)(rdmsr_(MSR_MTRRCAP) & 0xFF); if (vcnt > 16) vcnt = 16;
    int typ = (int)(def & 0xFF), hat_uc = 0;
    for (int i = 0; i < vcnt; i++) {
        uint64_t m = rdmsr_(0x201u + 2u * (uint32_t)i);
        if (!(m & (1ULL << 11))) continue;
        uint64_t bs = rdmsr_(0x200u + 2u * (uint32_t)i);
        if ((adr & m & pm) == (bs & m & pm)) {
            int t = (int)(bs & 0xFF);
            if (t == 0) hat_uc = 1; else typ = t;
        }
    }
    return hat_uc ? 0 : typ;
}

void fb_wc_einrichten(uint64_t base, uint64_t groesse) {
    uint32_t a, b, c, d;
    cpuid_(1, &a, &b, &c, &d);
    if (!((d >> 16) & 1)) { ergebnis = E_KEIN_PAT; return; }
    if ((base & 0xFFF) || groesse == 0) { ergebnis = E_UNGEEIGNET; return; }
    uint64_t ende = (base + groesse + 0xFFF) & ~0xFFFULL;

    uint32_t phys_bits = 36;
    cpuid_(0x80000000, &a, &b, &c, &d);
    if (a >= 0x80000008) { cpuid_(0x80000008, &a, &b, &c, &d); phys_bits = a & 0xFF; }
    if (phys_bits < 32 || phys_bits > 52) phys_bits = 36;
    fw_typ = mtrr_typ_bei(base, phys_bits);

    uint64_t alt = rdmsr_(MSR_PAT);
    pat_neu = (alt & ~(0xFFULL << 32)) | (0x01ULL << 32);          /* Eintrag 4 -> WC */

    for (uint64_t p = base; p < ende; p += 0x1000)
        vmm_map_page(p, p, PTE_WRITABLE | PTE_PAT4K);
    pat_schreiben(pat_neu);

    if (rdmsr_(MSR_PAT) != pat_neu) {                              /* nicht uebernommen: zurueck */
        pat_schreiben(alt);
        for (uint64_t p = base; p < ende; p += 0x1000) vmm_map_page(p, p, PTE_WRITABLE);
        ergebnis = E_FEHLER;
        return;
    }
    /* Pruefen, ob die Seiten wirklich als 4-KB-Seiten mit PAT-Bit abgebildet sind (Anfang, Mitte, Ende) -- liegt der Bildspeicher
     * z.B. in einer 1-GB-Seite des Bootloaders, greift das Abbilden nicht, und der Bildspeicher bliebe beim Typ der Firmware. */
    {
        uint64_t probe[3] = { base, base + ((ende - base) / 2 & ~0xFFFULL), ende - 0x1000 };
        for (int i = 0; i < 3; i++) {
            uint64_t e = vmm_get_raw_pte(probe[i]);
            if (!(e & 1) || !(e & PTE_PAT4K) || (e & 0x18)) { ergebnis = E_ABBILDUNG; return; }   /* fehlt, kein PAT-Bit oder PCD/PWT gesetzt */
        }
    }
    ergebnis = E_AKTIV;
}

/* Schreibgeschwindigkeit: 16 Zeilen sichern, 4x zurueckschreiben (gleicher Inhalt, am Bildschirm unsichtbar). */
void fb_wc_messen(void) {
    if (mess_mb_s || !fb_get_base()) return;
    uint64_t t0 = timer_get_ticks();
    while (timer_get_ticks() == t0) { }
    uint64_t ta = timer_get_ticks(), c0 = rdtsc_();
    while (timer_get_ticks() < ta + 3) { }
    uint64_t c1 = rdtsc_();
    uint64_t tsc_pro_s = (c1 - c0) * 100 / 3;
    if (tsc_pro_s < 100000000ULL) return;
    g_tsc_hz = tsc_pro_s;

    uint32_t pitch = fb_get_pitch(), h = fb_get_phys_height();
    uint32_t zeilen = h < 16 ? h : 16;
    volatile uint64_t* v = (volatile uint64_t*)(uintptr_t)fb_get_base();
    static uint64_t sicher[(16384 * 16) / 8];
    size_t q = (size_t)pitch * zeilen / 8;
    if (q > sizeof(sicher) / 8) return;
    for (size_t i = 0; i < q; i++) sicher[i] = v[i];
    uint64_t s0 = rdtsc_();
    for (int rep = 0; rep < 4; rep++) for (size_t i = 0; i < q; i++) v[i] = sicher[i];
    uint64_t s1 = rdtsc_();
    uint64_t cyc = s1 - s0; if (!cyc) cyc = 1;
    mess_mb_s = ((uint64_t)q * 8 * 4) * tsc_pro_s / cyc / (1024 * 1024);
    if (!mess_mb_s) mess_mb_s = 1;
}

static void zahl_(char* t, size_t n, uint64_t v) {
    char r[20], z[21]; int rn = 0, k = 0;
    if (!v) r[rn++] = '0';
    while (v) { r[rn++] = (char)('0' + v % 10); v /= 10; }
    while (rn) { z[k++] = r[--rn]; }
    z[k] = 0;
    anh_(t, z, n);
}

const char* fb_wc_text(void) {
    static char t[320];
    const char* s;
    switch (ergebnis) {
    case E_KEIN_PAT:   s = "Speichertyp unveraendert (CPU ohne PAT)"; break;
    case E_AKTIV:      s = "Write-Combining (PAT)"; break;
    case E_UNGEEIGNET: s = "Speichertyp unveraendert (Framebuffer nicht seitenausgerichtet)"; break;
    case E_FEHLER:     s = "Speichertyp unveraendert (PAT nicht uebernommen)"; break;
    case E_ABBILDUNG:  s = "Write-Combining NICHT wirksam (Seitenabbildung ohne PAT-Bit)"; break;
    default:           s = "Speichertyp unbekannt"; break;
    }
    t[0] = 0;
    anh_(t, "UEFI GOP-Framebuffer, ", sizeof(t));
    anh_(t, s, sizeof(t));
    if (ergebnis == E_AKTIV) {
        const char* f = fw_typ == 0 ? "UC" : fw_typ == 1 ? "WC" : fw_typ == 4 ? "WT" : fw_typ == 5 ? "WP" : fw_typ == 6 ? "WB" : 0;
        if (f) { anh_(t, ", Firmware-MTRR ", sizeof(t)); anh_(t, f, sizeof(t)); }
    }
    if (mess_mb_s) { anh_(t, ", Schreiben ", sizeof(t)); zahl_(t, sizeof(t), mess_mb_s); anh_(t, " MB/s", sizeof(t)); }
    {   /* Bildausgabe: Dauer des letzten/laengsten vollen Bildes, Zahl der beteiligten Kerne */
        uint64_t l, m; int k; fb_praesent_messwerte(&l, &m, &k);
        if (g_tsc_hz && m) {
            anh_(t, ", volles Bild ", sizeof(t)); zahl_(t, sizeof(t), l * 1000 / g_tsc_hz);
            anh_(t, " ms (max. ", sizeof(t)); zahl_(t, sizeof(t), m * 1000 / g_tsc_hz);
            anh_(t, " ms, ", sizeof(t)); zahl_(t, sizeof(t), (uint64_t)k); anh_(t, k == 1 ? " Kern)" : " Kerne)", sizeof(t));
        }
        anh_(t, ", ", sizeof(t)); zahl_(t, sizeof(t), fb_get_phys_width()); anh_(t, "x", sizeof(t)); zahl_(t, sizeof(t), fb_get_phys_height());
    }
    return t;
}

/* Weitere Bildschirme (Dez 2026): gleicher Speichertyp (Write-Combining) fuer deren Framebuffer. Setzt voraus, dass fb_wc_einrichten()
 * fuer den Hauptbildschirm schon erfolgreich war (PAT ist dann gesetzt); sonst bleibt der Speichertyp der Firmware. */
void fb_wc_zusatz(uint64_t base, uint64_t groesse) {
    if (ergebnis != E_AKTIV || (base & 0xFFF) || groesse == 0) return;
    uint64_t ende = (base + groesse + 0xFFF) & ~0xFFFULL;
    for (uint64_t p = base; p < ende; p += 0x1000)
        vmm_map_page(p, p, PTE_WRITABLE | PTE_PAT4K);
}
