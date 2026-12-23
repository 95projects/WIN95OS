/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
/* Windows-Laufzeit, Stufe 1: PE64-Lader, Syscall-Weg, Speicher, Konsole (siehe windows_abi.h und WINDOWS_STATUS.md).
 * Das PE-Format ist nach der oeffentlichen Microsoft-Dokumentation ("PE Format", learn.microsoft.com) umgesetzt. */
#include "windows_abi.h"
#include "tempordner.h"
#include "elf.h"
#include "task.h"
#include "vfs.h"
#include "timer.h"
#include "rtc.h"
#include "console.h"
#include "serial.h"
#define console_printf(fmt, ...) do { serial_debug_print(fmt); console_printf(fmt, ##__VA_ARGS__); } while (0)   /* Lade-Meldungen zusaetzlich auf die serielle Schnittstelle */
#include "userspace.h"
#include "pmm.h"
#include "heap.h"
#include "string.h"
#include "smp_lock.h"
#include "rechte.h"

extern uint64_t rtc_epoch(void);
extern int  shell_fenster_id(void);
extern void shell_linux_ausgabe(int win, const char* s, int n);
extern void shell_linux_prompt(int win);
extern int  linux_tty_laeuft(int win);
extern int  linux_seriell_spiegeln;
extern void* elf_start_win;
extern uint64_t elf_start_gs;

#define PG 4096ULL
#define W_STUB_BASIS 0x00007FF5F0000000ULL
#define W_STUB_GROESSE 0x10000ULL
#define W_THUNK_OFFSET 0xF000ULL
#define W_TEB_BASIS  0x00007FF5E0000000ULL
#define W_DATA_BASIS 0x00007FF5C0000000ULL
#define W_STACK_OBEN 0x00007FF5D0000000ULL
#define W_IMG_STD    0x00007FF600000000ULL
#define W_MAX_APIS   1792
uint8_t* w_stub_puffer;

static struct w_proz* w_alle[W_MAXPROZ];

/* ───── Hilfen ───── */
int w_gleich_i(const char* a, const char* b) {
    for (;; a++, b++) {
        char x = *a, y = *b;
        if (x >= 'a' && x <= 'z') x = (char)(x - 32);
        if (y >= 'a' && y <= 'z') y = (char)(y - 32);
        if (x != y) return 0;
        if (!x) return 1;
    }
}
void w_kopie(char* d, int max, const char* s) { int i = 0; while (s[i] && i < max - 1) { d[i] = s[i]; i++; } d[i] = 0; }
static void w_hex(uint64_t v) { const char* hx = "0123456789ABCDEF"; for (int i = 15; i >= 0; i--) serial_debug_putc(hx[(v >> (i * 4)) & 15]); }

/* Wide -> Windows-1252 (Code page der Programme, GetACP = 1252; die Systemschrift hat die Zeichen 0x80..0x9F).
 * Zeichen ausserhalb werden ersetzt statt zu '?' (Leerzeichenvarianten, Minus, Schutzzeichen ohne Breite). */
int w_cp1252(uint32_t c) {   /* -1 = nicht darstellbar, -2 = weglassen */
    if (c < 0x80 || (c >= 0xA0 && c < 0x100)) return (int)c;
    switch (c) {
    case 0x20AC: return 0x80; case 0x201A: return 0x82; case 0x0192: return 0x83; case 0x201E: return 0x84; case 0x2026: return 0x85;
    case 0x2020: return 0x86; case 0x2021: return 0x87; case 0x02C6: return 0x88; case 0x2030: return 0x89; case 0x0160: return 0x8A;
    case 0x2039: return 0x8B; case 0x0152: return 0x8C; case 0x017D: return 0x8E; case 0x2018: return 0x91; case 0x2019: return 0x92;
    case 0x201C: return 0x93; case 0x201D: return 0x94; case 0x2022: return 0x95; case 0x2013: return 0x96; case 0x2014: return 0x97;
    case 0x02DC: return 0x98; case 0x2122: return 0x99; case 0x0161: return 0x9A; case 0x203A: return 0x9B; case 0x0153: return 0x9C;
    case 0x017E: return 0x9E; case 0x0178: return 0x9F;
    case 0x2010: case 0x2011: case 0x2012: case 0x2015: case 0x2212: return '-';
    case 0x2032: return '\''; case 0x2033: return '"'; case 0x2027: case 0x22C5: return 0xB7;
    case 0x2002: case 0x2003: case 0x2007: case 0x2009: case 0x200A: case 0x202F: return ' ';
    case 0x200B: case 0x200C: case 0x200D: case 0x2060: case 0xFEFF: return -2;
    default: return -1;
    }
}
uint16_t w_cp1252_uni(uint8_t b) {   /* Windows-1252 -> Unicode */
    static const uint16_t t[32] = { 0x20AC, 0x81, 0x201A, 0x0192, 0x201E, 0x2026, 0x2020, 0x2021, 0x02C6, 0x2030, 0x0160, 0x2039, 0x0152, 0x8D, 0x017D, 0x8F,
                                    0x90, 0x2018, 0x2019, 0x201C, 0x201D, 0x2022, 0x2013, 0x2014, 0x02DC, 0x2122, 0x0161, 0x203A, 0x0153, 0x9D, 0x017E, 0x0178 };
    return b >= 0x80 && b < 0xA0 ? t[b - 0x80] : b;
}
int w_w2a(const uint16_t* w16, int n, char* out, int max) {
    int i = 0, o = 0;
    for (; (n < 0 || i < n) && w16[i] && o < max - 1; i++) {
        int b = w_cp1252(w16[i]);
        if (b == -2) continue;
        out[o++] = b < 0 ? '?' : (char)b;
    }
    out[o] = 0; return o;
}
int w_a2w(const char* a, int n, uint16_t* out, int max) {
    int i = 0, o = 0;
    for (; (n < 0 || i < n) && a[i] && o < max - 1; i++) out[o++] = w_cp1252_uni((uint8_t)a[i]);
    out[o] = 0; return o;
}

uint64_t w_ticks_ms(void) { return timer_get_ticks() * 10; }
uint64_t w_filetime_jetzt(void) {
    uint64_t sek = rtc_epoch() + 11644473600ULL;
    return sek * 10000000ULL + (timer_get_ticks() % 100) * 100000ULL;
}

/* ───── Zugriff auf den Adressraum eines (noch nicht laufenden) Prozesses ───── */
uint8_t* w_wp(struct w_proz* w, uint64_t va) {
    uint64_t ph = userspace_virt_to_phys(w->pml4, va & ~(PG - 1));
    return ph ? (uint8_t*)(ph + (va & (PG - 1))) : 0;
}
int w_wpoke(struct w_proz* w, uint64_t va, const void* d, uint64_t n) {
    const uint8_t* s = d;
    while (n) {
        if (w->abb && w_abb_privat(w, va) < 0) return -1;   /* Schreiben in eine geteilte Bildseite: erst eigene Kopie */
        uint8_t* p = w_wp(w, va); if (!p) return -1;
        uint64_t k = PG - (va & (PG - 1)); if (k > n) k = n;
        memcpy(p, s, k); va += k; s += k; n -= k;
    }
    return 0;
}
int w_wpeek(struct w_proz* w, uint64_t va, void* d, uint64_t n) {
    uint8_t* o = d;
    while (n) {
        uint8_t* p = w_wp(w, va); if (!p) return -1;
        uint64_t k = PG - (va & (PG - 1)); if (k > n) k = n;
        memcpy(o, p, k); va += k; o += k; n -= k;
    }
    return 0;
}
int w_wmap_neu(struct w_proz* w, uint64_t va, uint64_t flags) {
    if (va < 0x10000) return -1;   /* die ersten 64 KB bleiben unbelegt: NULL-Zugriffe sollen als Zugriffsverletzung auffallen */
    if (userspace_virt_to_phys(w->pml4, va)) return 0;
    uint64_t ph = (uint64_t)pmm_alloc_page_hoch(0x1000000);   /* Programmspeicher: bevorzugt oberhalb von 4 GB (wie die Linux-Schicht), die Seite kommt bereits genullt */
    if (!ph) return -1;
    userspace_map_page(w->pml4, va, ph, flags);
    return 0;
}

/* ───── Gemeinsame Seiten des Programmbilds ─────
 * Vorher las jeder Prozess sein ganzes Programmbild in eigene Seiten: Chromium/Electron startet claude.exe (250 MB) fuer
 * jeden Kindprozess (GPU, Netzwerk, Renderer, Crashpad ...) erneut - nach einigen Kindern war der Speicher voll und
 * CreateProcess scheiterte. Jetzt teilen sich Prozesse desselben Programms (gleicher Pfad, Zeitstempel, Groesse, Basis) die
 * nur lesbaren Seiten: Abschnitte ohne IMAGE_SCN_MEM_WRITE, ausser Kopfseite, Import-Adresstabellen (auch verzoegerte),
 * TLS-Indexzelle und Seiten mit seitenuebergreifenden Relokationen. Die Seiten sind PAGE_GEMEINSAM (werden mit dem
 * Adressraum nicht freigegeben) und schreibgeschuetzt eingeblendet. Wer doch schreiben will (VirtualProtect, Kern ueber
 * w_wpoke, WriteProcessMemory), bekommt vorher eine eigene Kopie der Seite. Nur x64 (feste Basis W_IMG_STD, Relokationen
 * dadurch in jedem Prozess gleich). Der Eintrag lebt, solange ein Prozess ihn benutzt. */
#define W_MAXABB 8
extern void smp_tlb_shootdown(unsigned long long addr);
static struct abb { int refs; char pfad[256]; uint32_t zeit, entry; uint64_t groesse, basis, npg; uint64_t* pg; } abb_tab[W_MAXABB];
static int abb_suchen(const char* pfad, uint32_t zeit, uint32_t entry, uint64_t groesse, uint64_t basis) {
    for (int i = 0; i < W_MAXABB; i++) {
        struct abb* a = &abb_tab[i];
        if (a->refs > 0 && a->zeit == zeit && a->entry == entry && a->groesse == groesse && a->basis == basis && !strcmp(a->pfad, pfad)) return i;
    }
    return -1;
}
static int abb_geteilt(struct abb* a, uint64_t rva) { uint64_t k = rva / PG; return a && k < a->npg && a->pg[k]; }
void w_abb_los(struct w_proz* w) {
    if (!w->abb) return;
    struct abb* a = &abb_tab[w->abb - 1]; w->abb = 0;
    if (a->refs <= 0 || --a->refs > 0) return;
    for (uint64_t k = 0; k < a->npg; k++) if (a->pg[k]) pmm_free_page((void*)a->pg[k]);
    kfree(a->pg);
    memset(a, 0, sizeof *a);
}
int w_abb_privat(struct w_proz* w, uint64_t va) {
    va &= ~(PG - 1);
    if (!w->abb || va < w->basis || va >= w->basis + w->groesse) return 0;
    uint64_t e = userspace_pte_lesen(w->pml4, va);
    if (!e || !(e & PAGE_GEMEINSAM)) return 0;
    uint64_t ph = (uint64_t)pmm_alloc_page(); if (!ph) return -1;
    memcpy((void*)ph, (void*)(e & 0x000FFFFFFFFFF000ULL), PG);
    userspace_map_page(w->pml4, va, ph, e & ~0x000FFFFFFFFFF000ULL & ~(PAGE_GEMEINSAM | PAGE_PRESENT));
    smp_tlb_shootdown(va);   /* laeuft der Prozess schon (VirtualProtect), kennt der TLB noch die geteilte Seite */
    return 0;
}
static void abb_sperren(uint8_t* ok, uint64_t npg, uint64_t rva, uint64_t n) {
    if (!n) return;
    for (uint64_t k = rva / PG; k <= (rva + n - 1) / PG && k < npg; k++) ok[k] = 0;
}
/* Nach dem Laden und den Relokationen, vor den Importen: teilbare Seiten bestimmen und als geteilt eintragen */
static void abb_anlegen(struct w_proz* w, const char* pfad, struct pe_coff* co, struct pe_opt* op, struct pe_sect* se, int reloc) {
    uint64_t basis = w->basis, groesse = w->groesse, npg = groesse / PG;
    if (strlen(pfad) >= sizeof abb_tab[0].pfad || npg < 256) return;   /* kleine Programme: lohnt nicht */
    int frei = -1; for (int i = 0; i < W_MAXABB; i++) if (abb_tab[i].refs <= 0) { frei = i; break; }
    if (frei < 0) return;
    uint8_t* ok = kmalloc(npg); if (!ok) return;
    memset(ok, 0, npg);
    for (int i = 0; i < co->nsect; i++) {
        if (se[i].chars & 0x80000000u) continue;
        if (se[i].rva & (PG - 1)) { kfree(ok); return; }
        uint64_t vs = se[i].vsize > se[i].rawsize ? se[i].vsize : se[i].rawsize;
        for (uint64_t k = se[i].rva / PG; k < (se[i].rva + vs + PG - 1) / PG && k < npg; k++) ok[k] = 1;
    }
    for (int i = 0; i < co->nsect; i++) if (se[i].chars & 0x80000000u) abb_sperren(ok, npg, se[i].rva, se[i].vsize > se[i].rawsize ? se[i].vsize : se[i].rawsize);
    ok[0] = 0;
    if (op->ndirs > 12) abb_sperren(ok, npg, op->dir[12].rva, op->dir[12].size);
    if (op->ndirs > 1 && op->dir[1].rva) for (uint64_t d = op->dir[1].rva; d + 20 <= groesse; d += 20) {
        uint32_t ds[5]; if (w_wpeek(w, basis + d, ds, 20) != 0 || (!ds[3] && !ds[4])) break;
        uint64_t k = 0, v; while (k < 65536 && w_wpeek(w, basis + ds[4] + k * 8, &v, 8) == 0 && v) k++;
        abb_sperren(ok, npg, ds[4], (k + 1) * 8);
    }
    if (op->ndirs > 13 && op->dir[13].rva) for (uint64_t d = op->dir[13].rva; d + 32 <= groesse; d += 32) {
        uint32_t dd[8]; if (w_wpeek(w, basis + d, dd, 32) != 0 || !dd[1]) break;
        if (!(dd[0] & 1)) { kfree(ok); return; }   /* altes Format mit absoluten Adressen: nicht teilen */
        abb_sperren(ok, npg, dd[2], 8);
        uint64_t k = 0, v; while (k < 65536 && w_wpeek(w, basis + dd[4] + k * 8, &v, 8) == 0 && v) k++;
        abb_sperren(ok, npg, dd[3], (k + 1) * 8);
        if (dd[5]) abb_sperren(ok, npg, dd[5], (k + 1) * 8);
        if (dd[6]) abb_sperren(ok, npg, dd[6], (k + 1) * 8);
    }
    if (op->ndirs > 9 && op->dir[9].rva && op->dir[9].size >= 40) {
        uint64_t tls[3]; if (w_wpeek(w, basis + op->dir[9].rva, tls, 24) == 0 && tls[2] >= basis && tls[2] < basis + groesse) abb_sperren(ok, npg, tls[2] - basis, 4);
    }
    if (reloc) {   /* Relokationsziele ueber eine Seitengrenze: beide Seiten privat (ein geteilter Prozess wendet nur private an) */
        uint32_t rva = op->dir[5].rva, rest = op->dir[5].size;
        while (rest >= 8) {
            uint32_t hb[2]; if (w_wpeek(w, basis + rva, hb, 8) != 0) break;
            if (hb[1] < 8 || hb[1] > rest) break;
            for (uint32_t k = 8; k + 2 <= hb[1]; k += 2) {
                uint16_t e; w_wpeek(w, basis + rva + k, &e, 2);
                uint32_t typ = e >> 12, n = typ == 10 ? 8 : (typ == 3 ? 4 : 0), off = e & 0xFFF;
                if (n && off + n > PG) abb_sperren(ok, npg, (uint64_t)hb[0] + off, n);
            }
            rva += hb[1]; rest -= hb[1];
        }
    }
    uint64_t anz = 0; for (uint64_t k = 0; k < npg; k++) anz += ok[k];
    uint64_t* pg = anz >= 64 ? kmalloc(npg * 8) : 0;
    if (!pg) { kfree(ok); return; }
    memset(pg, 0, npg * 8);
    for (uint64_t k = 0; k < npg; k++) if (ok[k]) {
        uint64_t ph = userspace_virt_to_phys(w->pml4, basis + k * PG); if (!ph) continue;
        pg[k] = ph & ~(PG - 1);
        userspace_map_page(w->pml4, basis + k * PG, pg[k], PAGE_USER | PAGE_GEMEINSAM);
    }
    kfree(ok);
    struct abb* a = &abb_tab[frei];
    a->refs = 1; strcpy(a->pfad, pfad); a->zeit = co->zeit; a->entry = op->entry; a->groesse = groesse; a->basis = basis; a->npg = npg; a->pg = pg;
    w->abb = frei + 1;
}

/* Liegt [p, p+n) in Bereichen, die der Prozess benutzen darf (abgebildet oder nachladbar)? */
static int w_lazy(struct w_proz* w, uint64_t va) {
    return (va >= w->stapel_unten && va < w->l_stack) || (va >= w->l_arena && va < w->arena_next);
}
int w_uok(struct w_proz* w, uint64_t p, uint64_t n) {
    if (!n) return 1;
    if (p < 0x10000 || p + n < p || p + n > 0x00007FFFFFFFFFFFULL) return 0;
    for (uint64_t a = p & ~(PG - 1); a < p + n; a += PG) {
        if (userspace_virt_to_phys(w->pml4, a)) continue;
        if (!w_lazy(w, a)) return 0;
        /* PE32: im Identitaetsbereich (unter 4 GB) liegt eine Kern-Seite; ein Kern-Zugriff darauf wuerde nicht fehlschlagen,
         * die Daten gingen verloren, sobald das Programm die Seite erstmals anfasst -> Seite jetzt anlegen */
        if (w->pe32 && w_wmap_neu(w, a, PAGE_USER | PAGE_WRITABLE | PAGE_NX) != 0) return 0;
    }
    return 1;
}

static uint64_t arena_ende(struct w_proz* w);
int windows_seitenfehler(struct interrupt_frame* f, uint64_t cr2) {
    struct task* t = task_current();
    if (!t || !t->win_proz) return 0;
    struct w_proz* w = t->win_proz;
    if ((f->err_code & 1) && !w->pe32) return 0;   /* PE32: im Identitaetsbereich liegt eine Kern-Seite (ohne User-Bit) -> auch Schutzverletzung nachladen */
    uint64_t va = cr2 & ~(PG - 1);
    int stapel = va >= w->stapel_unten && va < w->l_stack;
    kernel_lock();
    if (!stapel && !(va >= w->l_arena && va < w->arena_next) && !(f->cs == 0x08 && va >= w->l_arena && va < arena_ende(w))) { kernel_unlock(); return 0; }   /* Kern-Kopie in Programmspeicher: ganze Arena zulaessig */
    /* PE32: Befehlsabruf (Bit 4) auf eine vorhandene NX-Seite der Arena. 32-Bit-Programme kennen unter Windows ohne PAE kein NX; Mesa (rtasm/translate_sse)
     * legt per VirtualAlloc Code an, dessen Seiten vorher schon ein Kernzugriff (w_uok) als NX angelegt haben konnte -> Endlosschleife auf derselben Adresse.
     * Heap-/Arena-Seiten werden darum ausfuehrbar; Stapel und Programmbild-Abschnitte bleiben, wie sie sind. */
    if (w->pe32 && (f->err_code & 0x10) && !stapel && userspace_virt_to_phys(w->pml4, va)) {
        uint64_t e = userspace_pte_lesen(w->pml4, va);
        if (e & PAGE_NX) { userspace_protect_page(w->pml4, va, PAGE_USER | (e & PAGE_WRITABLE)); kernel_unlock(); return 1; }
    }
    if (userspace_virt_to_phys(w->pml4, va)) { kernel_unlock(); return 1; }   /* anderer Thread war schneller: Zugriff wiederholen (frueher 0 = fatale Ausnahme) */
    int ok = w_wmap_neu(w, va, PAGE_USER | PAGE_WRITABLE | (stapel ? PAGE_NX : 0)) == 0;
    kernel_unlock();
    return ok;
}
int w_seite_abbilden(struct w_proz* w, uint64_t va) { return w_wmap_neu(w, va, PAGE_USER | PAGE_WRITABLE | PAGE_NX); }

/* ───── Ausgabe / Eingabe am Terminal (Shell-Fenster) ───── */
void w_tty_roh(struct w_proz* w, const char* s, int n) {
    if (linux_seriell_spiegeln) for (int i = 0; i < n; i++) serial_debug_putc(s[i]);
    if (w && w->tty_win >= 0) shell_linux_ausgabe(w->tty_win, s, n);
    else for (int i = 0; i < n; i++) console_putchar(s[i]);
}
void w_tty(struct w_proz* w, const char* s, int n) {   /* Standardausgabe (ggf. umgeleitet) */
    if (w && w->h[2].typ != WH_STDOUT && w->h[2].typ != WH_FREI && w_strom_schreiben(w, &w->h[2], s, n) >= 0) return;
    w_tty_roh(w, s, n);
}
void w_tty_err(struct w_proz* w, const char* s, int n) {   /* Standardfehlerausgabe (ggf. umgeleitet) */
    if (w && w->h[3].typ != WH_STDERR && w->h[3].typ != WH_FREI && w_strom_schreiben(w, &w->h[3], s, n) >= 0) return;
    w_tty_roh(w, s, n);
}
void w_alle_wecken(void) { for (int i = 0; i < W_MAXPROZ; i++) if (w_alle[i]) task_wecken(w_alle[i]); }
struct w_proz* w_proz_nach_task(int id) { for (int i = 0; i < W_MAXPROZ; i++) if (w_alle[i] && w_alle[i]->task_id == id) return w_alle[i]; return 0; }
struct w_proz* w_proz_nr(int i) { return (i >= 0 && i < W_MAXPROZ) ? w_alle[i] : 0; }
struct w_proz* w_proz_nach_pid(int pid) { for (int i = 0; i < W_MAXPROZ; i++) if (w_alle[i] && w_alle[i]->pid == pid) return w_alle[i]; return 0; }
int w_tty_bereit(struct w_proz* w) { return w->fpos < w->flen; }
int w_tty_lesen(struct w_proz* w, char* out, int max, int roh) {
    if (w->h[1].typ != WH_STDIN && w->h[1].typ != WH_FREI) { int r = w_strom_lesen(w, &w->h[1], out, max); return r < 0 ? 0 : r; }
    if (w->tty_win < 0) return 0;
    for (;;) {
        if (w->fpos < w->flen) {
            int k = w->flen - w->fpos; if (k > max) k = max;
            memcpy(out, w->fertig + w->fpos, (size_t)k);
            w->fpos += k;
            if (w->fpos >= w->flen) w->fpos = w->flen = 0;
            w->liest_tty = 0; w->liest_roh = 0;
            return k;
        }
        if (w->eof) { w->eof = 0; w->liest_tty = 0; w->liest_roh = 0; return 0; }
        w->liest_tty = 1; w->liest_roh = roh;
        task_warten_anmelden(w, 10);
        if (w->fpos < w->flen || w->eof) { task_warten_abmelden(); continue; }
        task_warten_schlafen();
    }
}

static struct w_proz* w_fuer_fenster(int win) {
    for (int i = 0; i < W_MAXPROZ; i++) if (w_alle[i] && w_alle[i]->aktiv && w_alle[i]->tty_win == win) return w_alle[i];
    return 0;
}
static void w_fertig_add(struct w_proz* w, const char* s, int n) {
    for (int i = 0; i < n && w->flen < (int)sizeof w->fertig; i++) w->fertig[w->flen++] = s[i];
}
/* Taste fuer das Terminal im Fenster 'win'. 1 = verbraucht. (Aufruf aus linux_tty_taste, shell.c) */
int windows_tty_taste(int win, char c, int strg) {
    struct w_proz* w = w_fuer_fenster(win);
    if (!w) return 0;
    if (strg && (c == 'c' || c == 'C' || c == 3)) { w_tty(w, "^C\n", 3); task_kill(w->task_id); return 1; }
    int roh = w->liest_roh || !(w->conmode_ein & 2);
    int echo = !w->liest_roh && (w->conmode_ein & 4);
    if (roh) {
        if (!w->liest_tty && !w->liest_roh && w->flen > 900) return 1;
        const char* es = c == 0x1C ? "\xE0H" : c == 0x1D ? "\xE0P" : c == 0x1F ? "\xE0M" : c == 0x1E ? "\xE0K" : c == 0x01 ? "\xE0G" : c == 0x02 ? "\xE0O" : c == 0x03 ? "\xE0R" : 0;
        if (es && !strg) { w_fertig_add(w, es, 2); task_wecken(w); return 1; }
        char o = c;
        if (c == '\n') o = '\r';
        else if (c == 0x7F) o = '\b';
        w_fertig_add(w, &o, 1);
        if (echo) { if (o == '\r') w_tty(w, "\n", 1); else if ((unsigned char)o >= 32) w_tty(w, &o, 1); }
        task_wecken(w);
        return 1;
    }
    if (strg && (c == 'z' || c == 'Z' || c == 0x1A)) {   /* Strg+Z = Dateiende */
        if (w->zlen == 0) w->eof = 1; else { w_fertig_add(w, w->zeile, w->zlen); w->zlen = 0; }
        task_wecken(w); return 1;
    }
    if (c == '\n' || c == '\r') {
        if (echo) w_tty(w, "\n", 1);
        w_fertig_add(w, w->zeile, w->zlen); w_fertig_add(w, "\r\n", 2);
        w->zlen = 0; task_wecken(w);
    } else if (c == '\b' || c == 0x7F) {
        if (w->zlen > 0) { w->zlen--; if (echo) w_tty(w, "\b", 1); }
    } else if ((unsigned char)c >= 32 && w->zlen < (int)sizeof w->zeile - 1) {
        w->zeile[w->zlen++] = c;
        if (echo) w_tty(w, &c, 1);
    }
    return 1;
}
int windows_tty_laeuft(int win) { return w_fuer_fenster(win) != 0; }
void windows_tty_fenster_zu(int win) {
    for (int i = 0; i < W_MAXPROZ; i++) {
        struct w_proz* w = w_alle[i];
        if (w && w->aktiv && w->tty_win == win) { w->tty_win = -1; task_kill(w->task_id); }
    }
}

/* ───── Fehler, Ende ───── */
uint64_t w_teb_aktuell(void) { struct task* t = task_current(); return t && t->gs_base ? t->gs_base : 0; }
uint32_t w_tid_aktuell(void) { return 1000 + (uint32_t)task_current_id(); }
/* LastErrorValue: TEB+0x68, bei 32-Bit-Programmen im TEB32 des Threads (+0x34) - das liest z. B. die Go-Laufzeit direkt aus fs:[0x34];
 * vorher landete der Fehler nur im 64-Bit-TEB, und ein Go-Thread ausser dem Hauptthread sah immer 0 ("GetQueuedCompletionStatusEx failed (errno=0)") */
static uint8_t* w_fehler_ort(struct w_proz* w) {
    uint64_t teb = w_teb_aktuell(); if (!teb) teb = w->teb;
    if (w->pe32) {   /* Thread ueber sein 64-Bit-TEB finden - dieselbe Zuordnung wie beim FS-Deskriptor (windows_thread_teb_deskriptor) */
        uint64_t t32 = w->teb32;
        for (int i = 0; i < W_MAXTHR; i++) if (w->thr[i].benutzt && w->thr[i].teb == teb && w->thr[i].teb32) { t32 = w->thr[i].teb32; break; }
        uint8_t* p = w_wp(w, t32 + 0x34);
        if (p) return p;
    }
    return w_wp(w, teb + 0x68);
}
void w_fehler(struct w_proz* w, uint32_t code) { uint8_t* p = w_fehler_ort(w); if (p) *(uint32_t*)p = code; }
uint32_t w_fehler_lesen(struct w_proz* w) { uint8_t* p = w_fehler_ort(w); return p ? *(uint32_t*)p : 0; }

void w_api_spur_ausgeben(void);
void w_api_spur_krypto(void);
static int g_spur_laerm;   /* Fehlersuche GPU-Prozess: Kritische Abschnitte, GetLastError & Co. ausblenden */
void w_ende(struct w_proz* w, int code) {
    if (strstr(w->cmdline, "--type=gpu-process")) { g_spur_laerm = 1; w_api_spur_krypto(); g_spur_laerm = 0; }
    if ((uint32_t)code == 0xC0000005u || (uint32_t)code == 0xE06D7363u) { for (int m = 0; m < w->nmod; m++) { serial_debug_print("[windows] Modul "); serial_debug_print(w->mod[m].name); serial_debug_print(" Basis "); serial_debug_put_hex(w->mod[m].basis, 16); serial_debug_print(" Groesse "); serial_debug_put_hex(w->mod[m].groesse, 8); serial_debug_print("\n"); } w_api_spur_krypto(); }
    else if (code == 38 || code == 6 || code == 33 || code == 36) { extern void w_api_spur_krypto(void); w_api_spur_krypto(); }   /* Fehlersuche: letzte Aufrufe vor einem Zugriffsfehler */
    if (code != 0 && w->pt1 > 0) { /* Kindprozess: Code geht an den Elternprozess, keine Meldung */ }
    else if (code != 0) {
        char z[64]; int n = 0; const char* t = "\n[Windows-Programm beendet, Code ";
        while (*t) z[n++] = *t++;
        uint32_t v = (uint32_t)code; char q[12]; int qn = 0;
        if ((int32_t)v < 0) { z[n++] = '0'; z[n++] = 'x'; const char* hx = "0123456789ABCDEF"; for (int i = 7; i >= 0; i--) z[n++] = hx[(v >> (i * 4)) & 15]; }
        else { do { q[qn++] = (char)('0' + v % 10); v /= 10; } while (v); while (qn) z[n++] = q[--qn]; }
        z[n++] = ']'; z[n++] = '\n'; z[n] = 0;
        w_tty_roh(w, z, n);
    } else if (linux_seriell_spiegeln) serial_debug_print("\n[windows] Programm beendet, Code 0\n");
    w->beendet = 1; w->exit_code = (uint32_t)code;
    w_alle_threads_toeten(w);
    task_exit();
}

/* Alle anderen Threads (und das Hauptprogramm, falls der Aufrufer ein Thread ist) beenden */
void w_alle_threads_toeten(struct w_proz* w) {
    int ich = task_current_id();
    if (w->alle_tot) return;
    w->alle_tot = 1;
    for (int i = 0; i < W_MAXTHR; i++) if (w->thr[i].benutzt && !w->thr[i].fertig && w->thr[i].task_id != ich) task_kill(w->thr[i].task_id);
    if (w->task_id != ich && !w->main_fertig) task_kill(w->task_id);
}

/* Aufruf aus task.c, wenn eine Task (Hauptprogramm oder Thread) freigegeben wird */
void windows_task_frei(void* p, int id) {
    struct w_proz* w = p;
    if (!w) return;
    for (int i = 0; i < W_MAXTHR; i++) if (w->thr[i].benutzt && !w->thr[i].fertig && w->thr[i].task_id == id) {
        w->thr[i].fertig = 1; w->thr[i].exitcode = 0xC000013A;
        if (w->thr[i].handle_idx >= 0 && w->h[w->thr[i].handle_idx].typ == WH_THREAD) { w->h[w->thr[i].handle_idx].signal = 1; w->h[w->thr[i].handle_idx].exitcode = w->thr[i].exitcode; }
    }
    if (id == w->task_id) { w->main_fertig = 1; w_proz_ende_melden(w); }
    if (id == w->task_id && !w->alle_tot) {
        w->alle_tot = 1;
        for (int i = 0; i < W_MAXTHR; i++) if (w->thr[i].benutzt && !w->thr[i].fertig) task_kill(w->thr[i].task_id);
    }
    task_wecken(w);
    if (--w->refs <= 0) windows_proz_freigeben(w);
}

/* ───── Heap und Adressbereiche (Arena) ───── */
/* Obergrenze der Arena: x64 W_ARENA_ENDE; 32-Bit-Programme liegen mit dem Programmbild bei l_img (0x50000000) DAHINTER -
 * vorher lief die Arena ins Programmbild hinein (Steam: 30-MB-Puffer bei 0x4FFD0010 -> Schreibfehler auf 0x50000000). */
#define W32_ARENA2_ENDE 0x7FFE0000ULL   /* 32 Bit: zweites Arena-Segment hinter dem Programmbild reicht bis hierher (ohne LARGE_ADDRESS_AWARE-Nutzung) */
static uint64_t arena_ende(struct w_proz* w) { return (w->pe32 && w->l_img > w->l_arena) ? (w->arena_next > w->l_img ? W32_ARENA2_ENDE : w->l_img) : W_ARENA_ENDE; }
/* 32 Bit: Seiten [a,e) sofort abbilden (Kern-Zugriffe duerfen nicht auf die Identitaetsseiten unter 4 GB fallen) */
static int pe32_abbilden(struct w_proz* w, uint64_t a, uint64_t e) {
    for (uint64_t v = a & ~(PG - 1); v < e; v += PG)
        if (!userspace_virt_to_phys(w->pml4, v) && w_wmap_neu(w, v, PAGE_USER | PAGE_WRITABLE | PAGE_NX) != 0) return -1;
    return 0;
}
uint64_t w_varreserve(struct w_proz* w, uint64_t n) {
    if (!w->arena_next) w->arena_next = w->l_arena;   /* DLLs, die vor dem Start-Aufbau geladen werden, duerfen nicht bei Adresse 0 landen */
    uint64_t gr = (n + PG - 1) & ~(PG - 1);
    if (!gr || gr < n) return 0;
    /* zuerst freigegebene grosse Bereiche wiederverwenden (bester Treffer), 64-KB-Raster bleibt erhalten */
    int best = -1;
    for (int i = 0; i < w->n_frei_ber; i++) if (w->frei_ber[i].n >= gr && (best < 0 || w->frei_ber[i].n < w->frei_ber[best].n)) best = i;
    if (best >= 0) {
        uint64_t a = w->frei_ber[best].a, rest = w->frei_ber[best].n - gr;
        uint64_t rest_a = (a + gr + 0xFFFF) & ~0xFFFFULL;
        if (rest_a < a + w->frei_ber[best].n && a + w->frei_ber[best].n - rest_a >= 0x10000) { w->frei_ber[best].n = a + w->frei_ber[best].n - rest_a; w->frei_ber[best].a = rest_a; }
        else { w->frei_ber[best] = w->frei_ber[--w->n_frei_ber]; }
        (void)rest;
        if (w->pe32) { uint64_t lim = gr <= (8ULL << 20) ? a + gr : a + PG; if (pe32_abbilden(w, a, lim)) return 0; }
        return a;
    }
    uint64_t a = (w->arena_next + 0xFFFF) & ~0xFFFFULL;
    uint64_t e = a + gr;
    if (w->pe32 && w->l_img > w->l_arena && a <= w->l_img && (e > arena_ende(w) || e < a)) {
        /* 32 Bit: das erste Segment (0x30000000 bis zum Programmbild, 512 MB) ist voll -> hinter dem Programmbild weitermachen
           (Steam entpackt Pakete in einen Puffer von ~350 MB: Zeiger NULL, Absturz). Den Rest des ersten Segments als freien Bereich merken. */
        uint64_t s2 = (w->basis + w->groesse + 0xFFFF) & ~0xFFFFULL;
        if (s2 < w->l_img) s2 = w->l_img;
        if (a < w->l_img && w->l_img - a >= 0x10000 && w->n_frei_ber < 64) { w->frei_ber[w->n_frei_ber].a = a; w->frei_ber[w->n_frei_ber].n = w->l_img - a; w->n_frei_ber++; }
        a = s2; e = a + gr; w->arena_next = a;
    }
    if (e > arena_ende(w) || e < a) return 0;
    w->arena_next = e;
    if (w->pe32) {   /* grosse Bereiche: nur die erste Seite (der Rest beim ersten Zugriff des Programms; Kern-Kopien bilden selbst ab) */
        uint64_t lim = (e - a) <= (8ULL << 20) ? e : a + PG;
        if (pe32_abbilden(w, a, lim)) { w->arena_next = a; return 0; }
    }
    return a;
}
/* VirtualAlloc mit fester Wunschadresse (MEM_RESERVE) oberhalb des bisher belegten Arena-Teils: Windows vergibt freie
 * Adressen auf Wunsch (Chromium PartitionAlloc/V8 reservieren ihre Pools so). Der Zeiger springt ans Ende des Bereichs,
 * die Luecke davor kommt in die Liste freier Bereiche und bleibt fuer spaetere Reservierungen nutzbar. Nur x64. */
uint64_t w_varreserve_fest(struct w_proz* w, uint64_t a, uint64_t n) {
    if (w->pe32 || (a & 0xFFFF)) return 0;
    if (!w->arena_next) w->arena_next = w->l_arena;
    uint64_t gr = (n + PG - 1) & ~(PG - 1), alt = (w->arena_next + 0xFFFF) & ~0xFFFFULL;
    if (!gr || a < alt || a + gr < a || a + gr > arena_ende(w)) return 0;
    if (a > alt && w->n_frei_ber < 64) { w->frei_ber[w->n_frei_ber].a = alt; w->frei_ber[w->n_frei_ber].n = a - alt; w->n_frei_ber++; }
    w->arena_next = a + gr;
    return a;
}
/* Adressbereich zurueckgeben (Seiten sind schon frei); benachbarte Bereiche verschmelzen */
static void bereich_frei(struct w_proz* w, uint64_t a, uint64_t n) {
    if (a + n == w->arena_next) { w->arena_next = a; }
    else {
        for (int i = 0; i < w->n_frei_ber; i++) {
            if (w->frei_ber[i].a + w->frei_ber[i].n == a) { w->frei_ber[i].n += n; a = w->frei_ber[i].a; n = w->frei_ber[i].n; w->frei_ber[i] = w->frei_ber[--w->n_frei_ber]; i = -1; continue; }
            if (a + n == w->frei_ber[i].a) { n += w->frei_ber[i].n; w->frei_ber[i] = w->frei_ber[--w->n_frei_ber]; i = -1; continue; }
        }
        if (a + n == w->arena_next) { w->arena_next = a; return; }
        if (w->n_frei_ber < 64) { w->frei_ber[w->n_frei_ber].a = a; w->frei_ber[w->n_frei_ber].n = n; w->n_frei_ber++; }
        return;
    }
    /* Arena-Ende ist zurueckgegangen: daran anschliessende freie Bereiche ebenfalls einziehen */
    for (int i = 0; i < w->n_frei_ber; i++) if (w->frei_ber[i].a + w->frei_ber[i].n == w->arena_next) { w->arena_next = w->frei_ber[i].a; w->frei_ber[i] = w->frei_ber[--w->n_frei_ber]; i = -1; }
}
void w_seiten_frei(struct w_proz* w, uint64_t a, uint64_t n) {
    uint64_t s = a & ~(PG - 1), e = (a + n + PG - 1) & ~(PG - 1);
    for (uint64_t p = s; p < e; p += PG) if (userspace_virt_to_phys(w->pml4, p)) userspace_unmap_page(w->pml4, p);
}
#define H_MAGIE_KLEIN 0xA110C00000000000ULL
#define H_MAGIE_GROSS 0xB16B100000000000ULL
#define H_KLEIN_MAX_KLASSE 11          /* 32 << 11 = 64 KB */
static int h_klasse(uint64_t n) { int c = 0; uint64_t s = 32; while (s < n + 16) { s <<= 1; c++; } return c; }
uint64_t w_alloc(struct w_proz* w, uint64_t n, int nullen) {
    if (n > (1ULL << 36)) return 0;
    int c = h_klasse(n);
    if (c > H_KLEIN_MAX_KLASSE) {
        uint64_t sz = (n + 16 + PG - 1) & ~(PG - 1);
        uint64_t a = w_varreserve(w, sz);
        if (!a) return 0;
        uint64_t* h = (uint64_t*)a;
        h[0] = H_MAGIE_GROSS | (sz >> 12); h[1] = n;
        return a + 16;
    }
    uint64_t bs = 32ULL << c, a;
    if (w->frei_liste[c]) {
        a = w->frei_liste[c];
        w->frei_liste[c] = *(uint64_t*)(a + 16);
        if (nullen) memset((void*)(a + 16), 0, bs - 16);
    } else {
        if (w->chunk_next + bs > w->chunk_end) {
            uint64_t ch = w_varreserve(w, 1024 * 1024);
            if (!ch) return 0;
            w->chunk_next = ch; w->chunk_end = ch + 1024 * 1024;
        }
        a = w->chunk_next; w->chunk_next += bs;   /* frische Seiten sind genullt */
    }
    uint64_t* h = (uint64_t*)a;
    h[0] = H_MAGIE_KLEIN | (uint64_t)c; h[1] = n;
    return a + 16;
}
void w_frei(struct w_proz* w, uint64_t p) {
    if (!p) return;
    if (!w_uok(w, p - 16, 16)) return;
    uint64_t* h = (uint64_t*)(p - 16);
    if ((h[0] & 0xFFFFF00000000000ULL) == H_MAGIE_KLEIN) {
        int c = (int)(h[0] & 0xFF);
        if (c > H_KLEIN_MAX_KLASSE) return;
        h[0] = 0;
        *(uint64_t*)p = w->frei_liste[c];
        w->frei_liste[c] = p - 16;
    } else if ((h[0] & 0xFFFFF00000000000ULL) == H_MAGIE_GROSS) {
        uint64_t sz = (h[0] & 0xFFFFFFFFFFFULL) << 12;
        h[0] = 0;
        w_seiten_frei(w, p - 16, sz);
        bereich_frei(w, p - 16, sz);
    }
}
uint64_t w_groesse(struct w_proz* w, uint64_t p) {
    if (!p || !w_uok(w, p - 16, 16)) return (uint64_t)-1;
    uint64_t* h = (uint64_t*)(p - 16);
    uint64_t m = h[0] & 0xFFFFF00000000000ULL;
    return (m == H_MAGIE_KLEIN || m == H_MAGIE_GROSS) ? h[1] : (uint64_t)-1;
}
uint64_t w_realloc(struct w_proz* w, uint64_t p, uint64_t n, int nullen) {
    if (!p) return w_alloc(w, n, nullen);
    uint64_t alt = w_groesse(w, p);
    if (alt == (uint64_t)-1) return 0;
    uint64_t* h = (uint64_t*)(p - 16);
    if ((h[0] & 0xFFFFF00000000000ULL) == H_MAGIE_KLEIN) {
        uint64_t bs = 32ULL << (h[0] & 0xFF);
        if (n + 16 <= bs) { if (nullen && n > alt) memset((void*)(p + alt), 0, n - alt); h[1] = n; return p; }
    } else if ((h[0] & 0xFFFFF00000000000ULL) == H_MAGIE_GROSS && n <= (1ULL << 36)) {   /* grosse Bloecke: an Ort und Stelle wachsen/schrumpfen */
        uint64_t sz = (h[0] & 0xFFFFFFFFFFFULL) << 12, sz2 = (n + 16 + PG - 1) & ~(PG - 1);
        uint64_t a = p - 16;
        if (sz2 <= sz || (a + sz == w->arena_next && a + sz2 <= arena_ende(w))) {
            if (sz2 > sz) { if (w->pe32 && pe32_abbilden(w, a + sz, a + sz2)) return 0; w->arena_next = a + sz2; h[0] = H_MAGIE_GROSS | (sz2 >> 12); }
            if (nullen && n > alt) memset((void*)(p + alt), 0, n - alt);
            h[1] = n; return p;
        }
    }
    uint64_t q = w_alloc(w, n, nullen);
    if (!q) return 0;
    if (w->pe32 && pe32_abbilden(w, q, q + (alt < n ? alt : n))) { w_frei(w, q); return 0; }   /* Kern-Kopie unter 4 GB nur in abgebildete Seiten */
    memcpy((void*)q, (void*)p, alt < n ? alt : n);
    w_frei(w, p);
    return q;
}

/* ───── Zeitlich begrenzte Code-Stuecke, die der Kern im Programm erzeugt (z. B. _initterm, atexit) ───── */
void w_em(uint8_t** p, const void* d, int n) { memcpy(*p, d, (size_t)n); *p += n; }
uint64_t w_thunk_platz(struct w_proz* w, uint64_t n) {
    if (w->thunk_next + n + 64 > w->thunk_ende) {
        uint64_t a = w_varreserve(w, 256 * 1024 + n);
        if (!a) return 0;
        w->thunk_next = a; w->thunk_ende = a + 256 * 1024 + n;
    }
    uint64_t r = w->thunk_next; w->thunk_next = (r + n + 15) & ~15ULL;
    return r;
}
uint64_t w_thunk_liste(struct w_proz* w, const uint64_t* fns, int n, int mit_abbruch, int exit_modus, int code) {
    if (w->thunk_next + 512 + (uint64_t)n * 32 > w->thunk_ende) {
        uint64_t a = w_varreserve(w, 256 * 1024);
        if (!a) return 0;
        w->thunk_next = a; w->thunk_ende = a + 256 * 1024;
    }
    uint8_t* st = (uint8_t*)w->thunk_next; uint8_t* p = st;
    uint8_t sub[] = { 0x48, 0x83, 0xEC, 0x28 }; w_em(&p, sub, 4);
    uint8_t* sprung[96]; int ns = 0;
    for (int i = 0; i < n; i++) {
        if (!fns[i]) continue;
        uint8_t m[] = { 0x48, 0xB8 }; w_em(&p, m, 2); w_em(&p, &fns[i], 8);
        uint8_t c[] = { 0xFF, 0xD0 }; w_em(&p, c, 2);
        if (mit_abbruch && ns < 96) { uint8_t t[] = { 0x85, 0xC0, 0x0F, 0x85, 0, 0, 0, 0 }; w_em(&p, t, 8); sprung[ns++] = p; }
    }
    uint8_t* ende;
    if (exit_modus) {
        ende = p;
        uint8_t mv[] = { 0xB9 }; w_em(&p, mv, 1); w_em(&p, &code, 4);
        extern int w_idx_exitprocess;
        uint64_t ea = w->l_stub + (uint64_t)w_idx_exitprocess * 16;
        uint8_t ma[] = { 0x48, 0xB8 }; w_em(&p, ma, 2); w_em(&p, &ea, 8);
        uint8_t sc[] = { 0xFF, 0xD0, 0xCC }; w_em(&p, sc, 3);
    } else {
        if (mit_abbruch) { uint8_t x[] = { 0x31, 0xC0 }; w_em(&p, x, 2); }
        ende = p;
        uint8_t fin[] = { 0x48, 0x83, 0xC4, 0x28, 0xC3 }; w_em(&p, fin, 5);
    }
    for (int i = 0; i < ns; i++) { int32_t rel = (int32_t)(ende - sprung[i]); memcpy(sprung[i] - 4, &rel, 4); }
    w->thunk_next = ((uint64_t)p + 15) & ~15ULL;
    return (uint64_t)st;
}

/* ───── Handles ───── */
int w_h_neu(struct w_proz* w, int typ) {
    for (int i = 4; i < W_MAXH; i++) if (w->h[i].typ == WH_FREI) { memset(&w->h[i], 0, sizeof w->h[i]); w->h[i].typ = typ; w->h[i].fd = -1; return i; }
    return -1;
}
uint64_t w_h_wert(int idx) { return ((uint64_t)idx + 1) * 4; }
int w_eigener_proz(struct w_proz* w, uint64_t handle) {
    if (handle == (uint64_t)-1) return 1;
    struct w_h* h = w_h_hol(w, handle); return h && h->typ == WH_PSEUDO && h->fd == W_FD_EIGENER_PROZ;
}
int w_sa_erben(struct w_proz* w, uint64_t sa) {
    if (!sa || !w_uok(w, sa, w->pe32 ? 12 : 24)) return 0;
    return *(const uint32_t*)(sa + (w->pe32 ? 8 : 16)) != 0;
}
uint64_t w_eigener_proz_handle(struct w_proz* w) {
    int n = w_h_neu(w, WH_PSEUDO); if (n < 0) return 0;
    w->h[n].fd = W_FD_EIGENER_PROZ; return w_h_wert(n);
}
struct w_h* w_h_hol(struct w_proz* w, uint64_t handle) {
    if (handle == (uint64_t)-1 || handle == 0 || (handle & 3)) return 0;
    uint64_t i = handle / 4 - 1;
    if (i >= W_MAXH || w->h[i].typ == WH_FREI) return 0;
    return &w->h[i];
}

/* ───── Pfade: private "C:\"-Welt und Laufwerk Z: (= Laufwerk C: von Win95OS) ───── */
/* Laufwerke D: bis Y: sind die gleichnamigen Laufwerke von Win95OS (wie unter Windows), soweit eingehaengt - lokal oder
 * (Nov 2026) Netzlaufwerke (netuse / Systemsteuerung), die Windows-Programme vorher nicht sahen */
int w_echtes_laufwerk(char b) {
    return b >= 'D' && b <= 'Y' && vfs_laufwerk_gemountet(b) && (vfs_laufwerk_ata_drive(b) >= 0 || vfs_netzlaufwerk_info(b, 0, 0));
}
/* C:\\Program Files\\dotnet (apphost sucht die Laufzeit dort): einmal fuer alle Programme, nicht je privater Welt.
 * Nur wenn der Ordner im echten C: existiert; sonst bleibt C: die private Welt. */
int w_dotnet_gemeinsam(const char* rest) {
    static const char vor[] = "\\Program Files\\dotnet";
    int i = 0;
    for (; vor[i]; i++) { char c = rest[i]; if (c >= 'a' && c <= 'z') c = (char)(c - 32); char d = vor[i]; if (d >= 'a' && d <= 'z') d = (char)(d - 32); if (c != d) return 0; }
    if (rest[i] && rest[i] != '\\') return 0;
    return vfs_exists("C:\\Program Files\\dotnet");
}
int w_pfad(struct w_proz* w, const char* win, char* host, int max, char* winvoll) {
    char t[600]; int o = 0;
    const char* p = win;
    if (p[0] == '\\' && p[1] == '\\' && (p[2] == '?' || p[2] == '.') && p[3] == '\\') p += 4;
    char laufw = w->cwd[0];
    const char* cwdrest = w->cwd + 2;
    if (p[0] && p[1] == ':') {
        laufw = p[0]; if (laufw >= 'a' && laufw <= 'z') laufw = (char)(laufw - 32);
        p += 2;
        if (p[0] == '\\' || p[0] == '/') { /* absolut */ }
        else { if (laufw == w->cwd[0]) { for (const char* c = cwdrest; *c && o < 560; c++) t[o++] = *c; } t[o++] = '\\'; }
    } else if (p[0] == '\\' || p[0] == '/') { /* Wurzel des aktuellen Laufwerks */ }
    else { for (const char* c = cwdrest; *c && o < 560; c++) t[o++] = *c; t[o++] = '\\'; }
    for (; *p && o < 580; p++) t[o++] = (*p == '/') ? '\\' : *p;
    t[o] = 0;
    /* Komponenten zusammenfassen */
    char out[400]; int ol = 0; out[0] = 0;
    int i = 0;
    while (t[i]) {
        while (t[i] == '\\') i++;
        if (!t[i]) break;
        int s = i; while (t[i] && t[i] != '\\') i++;
        int len = i - s;
        if (len == 1 && t[s] == '.') continue;
        if (len == 2 && t[s] == '.' && t[s + 1] == '.') { while (ol > 0 && out[ol - 1] != '\\') ol--; if (ol > 0) ol--; out[ol] = 0; continue; }
        if (ol + len + 2 >= (int)sizeof out) return -1;
        out[ol++] = '\\'; for (int k = 0; k < len; k++) out[ol++] = t[s + k]; out[ol] = 0;
    }
    if (winvoll) { winvoll[0] = laufw; winvoll[1] = ':'; w_kopie(winvoll + 2, 258, ol ? out : "\\"); }
    /* Sondernamen */
    { const char* b = out; for (int k = 0; k < ol; k++) if (out[k] == '\\') b = out + k + 1;
      if (w_gleich_i(b, "NUL")) return 2; if (w_gleich_i(b, "CONIN$")) return 3; if (w_gleich_i(b, "CONOUT$") || w_gleich_i(b, "CON")) return 4; }
    int h = 0;
    if (laufw == 'C' && w_dotnet_gemeinsam(out)) { host[h++] = 'C'; host[h++] = ':'; }   /* gemeinsame .NET-Laufzeit: C:\\Program Files\\dotnet ist in jeder Welt dasselbe wie unter Win95OS */
    else if (laufw == 'C') { for (int k = 0; w->wurzel[k] && h < max - 1; k++) host[h++] = w->wurzel[k]; }
    else if (laufw == 'Z') { host[h++] = 'C'; host[h++] = ':'; }
    else if (w_echtes_laufwerk(laufw)) { host[h++] = laufw; host[h++] = ':'; }   /* D: bis Y: = eingehaengte Laufwerke (USB-Sticks usw.) */
    else return -1;
    for (int k = 0; k < ol && h < max - 1; k++) host[h++] = out[k];
    if (laufw != 'C' && ol == 0 && h < max - 1) host[h++] = '\\';
    host[h] = 0;
    if (laufw != 'C' && !elf_pfad_erlaubt(w->task_id, host)) return -3;
    return 0;
}

/* ───── PE-Format ───── */

int windows_ist_pe(const char* pfad) {
    int fd = vfs_open(pfad); if (fd < 0) return 0;
    uint8_t b[512]; int n = vfs_read(fd, b, sizeof b); vfs_close(fd);
    if (n < 64 || b[0] != 'M' || b[1] != 'Z') return 0;
    uint32_t pe = *(uint32_t*)(b + 60);
    if (pe + 6 > (uint32_t)n) return 1;   /* Kopf liegt weiter hinten: im Lader pruefen */
    return b[pe] == 'P' && b[pe + 1] == 'E' && b[pe + 2] == 0 && b[pe + 3] == 0;
}

/* Tabellen */
const struct w_api* w_api_nr(int i) {
    if (i < w_api_k32_n) return &w_api_k32[i];
    i -= w_api_k32_n;
    if (i < w_api_crt_n) return &w_api_crt[i];
    i -= w_api_crt_n;
    if (i < w_api_thr_n) return &w_api_thr[i];
    i -= w_api_thr_n;
    if (i < w_api_seh_n) return &w_api_seh[i];
    i -= w_api_seh_n;
    if (i < w_api_k2_n) return &w_api_k2[i];
    i -= w_api_k2_n;
    if (i < w_api_reg_n) return &w_api_reg[i];
    i -= w_api_reg_n;
    if (i < w_api_proc_n) return &w_api_proc[i];
    i -= w_api_proc_n;
    if (i < w_api_sock_n) return &w_api_sock[i];
    i -= w_api_sock_n;
    if (i < w_api_gui_n) return &w_api_gui[i];
    i -= w_api_gui_n;
    if (i < w_api_gdi_n) return &w_api_gdi[i];
    i -= w_api_gdi_n;
    if (i < w_api_crypt_n) return &w_api_crypt[i];
    i -= w_api_crypt_n;
    if (i < w_api_cng_n) return &w_api_cng[i];
    i -= w_api_cng_n;
    if (i < w_api_iocp_n) return &w_api_iocp[i];
    i -= w_api_iocp_n;
    if (i < w_api_geraet_n) return &w_api_geraet[i];
    i -= w_api_geraet_n;
    return i < w_api_k3_n ? &w_api_k3[i] : 0;
}
int w_api_gesamt(void) { return w_api_k32_n + w_api_crt_n + w_api_thr_n + w_api_seh_n + w_api_k2_n + w_api_reg_n + w_api_proc_n + w_api_sock_n + w_api_gui_n + w_api_gdi_n + w_api_crypt_n + w_api_cng_n + w_api_iocp_n + w_api_geraet_n + w_api_k3_n; }
int w_api_suche(const char* name) {
    int n = w_api_gesamt();
    for (int i = 0; i < n; i++) if (!strcmp(w_api_nr(i)->name, name)) return i;
    return -1;
}
int w_idx_exitprocess;
uint64_t w_api_adresse(struct w_proz* w, const char* name) {
    (void)w;
    int i = w_api_suche(name);
    if (i < 0) return 0;
    const struct w_api* a = w_api_nr(i);
    if (!a->fn) {   /* Datenexport zur Laufzeit (GetProcAddress, z. B. UPX-gepackte Programme): Platz anlegen und fuellen */
        if (!strcmp(a->name, "_iob") && w->iob) return w->iob;
        for (int q = 0; q < w->ndn; q++) if (w->dn[q] == a->name) return w->da[q];
        if (w->ndn >= 40 || !a->datasize || w->dnext + a->datasize > 0x1000) return 0;   /* eine Datenseite */
        uint64_t adr = w->l_data + w->dnext;
        w->dn[w->ndn] = a->name; w->da[w->ndn] = adr; w->dnext += (a->datasize + 15) & ~15ULL; w->ndn++;
        extern void w_daten_fuellen(struct w_proz* w, const char* name, uint64_t adr);
        w_daten_fuellen(w, a->name, adr);
        return adr;
    }
    return w->l_stub + (uint64_t)i * 16;
}

static void imp_ablehnen(struct w_proz* w, const char* meldung) {
    (void)w;
    console_printf("windows: %s\n", meldung);
}

/* ───── Der Lader ───── */
static const char* const w_env_vorgabe[] = {
    "ALLUSERSPROFILE=C:\\ProgramData", "APPDATA=C:\\Users\\win95\\AppData\\Roaming", "COMPUTERNAME=WIN95OS", "ComSpec=C:\\Windows\\System32\\cmd.exe",
    "HOMEDRIVE=C:", "HOMEPATH=\\Users\\win95", "LOCALAPPDATA=C:\\Users\\win95\\AppData\\Local", "NUMBER_OF_PROCESSORS=1", "OS=Windows_NT",
    "PATH=C:\\Windows\\System32;C:\\Windows", "PATHEXT=.COM;.EXE;.BAT;.CMD", "PROCESSOR_ARCHITECTURE=AMD64", "ProgramData=C:\\ProgramData",
    "DOTNET_SYSTEM_GLOBALIZATION_INVARIANT=1", "ProgramFiles=C:\\Program Files", "ProgramFiles(x86)=C:\\Program Files (x86)", "ProgramW6432=C:\\Program Files", "PUBLIC=C:\\Users\\Public", "SystemDrive=C:",
    "SystemRoot=C:\\Windows", "TEMP=C:\\Users\\win95\\AppData\\Local\\Temp", "TMP=C:\\Users\\win95\\AppData\\Local\\Temp", "USERNAME=win95",
    "USERPROFILE=C:\\Users\\win95", "windir=C:\\Windows", 0 };

static void ordner_rek(const char* pfad) {   /* "mkdir -p" fuer Host-Pfade (nur unterhalb des Datenordners) */
    char t[200]; int n = 0;
    while (pfad[n] && n < 199) { t[n] = pfad[n]; n++; }
    t[n] = 0;
    for (int i = 3; i <= n; i++) {
        if (t[i] == '\\' || t[i] == 0) { char c = t[i]; t[i] = 0; if (!vfs_exists(t)) vfs_mkdir(t); t[i] = c; }
    }
}
static void welt_anlegen(struct w_proz* w) {
    static const char* const unter[] = { "", "\\Users", "\\Users\\win95", "\\Users\\win95\\Desktop", "\\Users\\win95\\Documents", "\\Users\\win95\\AppData",
        "\\Users\\win95\\AppData\\Roaming", "\\Users\\win95\\AppData\\Local", "\\Users\\win95\\AppData\\Local\\Temp", "\\Users\\Public", "\\ProgramData",
        "\\Windows", "\\Windows\\System32", "\\Windows\\Temp", "\\Program Files", "\\Program Files (x86)", 0 };
    for (int i = 0; unter[i]; i++) {
        char p[200]; w_kopie(p, sizeof p, w->wurzel);
        int l = (int)strlen(p); w_kopie(p + l, (int)sizeof p - l, unter[i]);
        if (!vfs_exists(p)) { if (i == 0) ordner_rek(p); else vfs_mkdir(p); }
    }
    /* Platzhalter C:\Windows\explorer.exe: Programme suchen "explorer.exe" im PATH (z. B. Go exec.LookPath), bevor sie es
     * starten. Der Aufruf selbst wird in proc_erzeugen abgefangen (Explorer von Win95OS, shell:AppsFolder). */
    { char p[200]; w_kopie(p, sizeof p, w->wurzel); int l = (int)strlen(p); w_kopie(p + l, (int)sizeof p - l, "\\Windows\\explorer.exe");
      if (!vfs_exists(p) && vfs_create(p) >= 0) { int fd = vfs_open(p); if (fd >= 0) { vfs_write(fd, "MZ", 2); vfs_close(fd); } } }
    /* whoami.exe / icacls.exe: VS Code (Agent-Host) startet sie aus System32 */
    { extern const uint8_t w_st_whoami[], w_st_icacls[]; extern const uint32_t w_st_whoami_gr, w_st_icacls_gr;
      static const char* const nm[2] = { "\\Windows\\System32\\whoami.exe", "\\Windows\\System32\\icacls.exe" };
      const uint8_t* dt[2] = { w_st_whoami, w_st_icacls }; uint32_t gr[2] = { w_st_whoami_gr, w_st_icacls_gr };
      for (int k = 0; k < 2; k++) {
        char p[200]; w_kopie(p, sizeof p, w->wurzel); int l = (int)strlen(p); w_kopie(p + l, (int)sizeof p - l, nm[k]);
        if (!vfs_exists(p) && vfs_create(p) >= 0) { int fd = vfs_open(p); if (fd >= 0) { vfs_write(fd, dt[k], gr[k]); vfs_close(fd); } } } }
}

/* RTL_USER_PROCESS_PARAMETERS.CommandLine aus w->cmdline neu schreiben (auch fuer einen eben erzeugten Kindprozess:
 * w_wpoke schreibt in dessen Adressraum) */
/* Kompatibilitaetsanpassung (wie die Shims unter Windows) fuer Chromium/Electron-Programme (erkannt am Export
 * IsSandboxedProcess der Chromium-Sandbox): Win95OS hat keine Zugriffstoken, Integritaetsstufen und Fensterstationen mit
 * Rechten. Die Chromium-Sandbox braucht all das (eingeschraenkte Token fuer GPU/Renderer, Abfangen von ntdll-Aufrufen im
 * Kind) - ohne scheiterte jeder Kindprozess-Start (SBOX_ERROR_CANNOT_CREATE_RESTRICTED_TOKEN) und das Programm beendete
 * sich ("GPU process isn't usable"). Der Hauptprozess (ohne --type=) bekommt daher --no-sandbox; Chromium startet seine
 * Kindprozesse dann ohne Sandbox.
 * Ebenso --disable-gpu: Chromium zeichnet unter Windows mit ANGLE ueber Direct3D 11 samt HLSL-Shader-Uebersetzung (D3DCompiler),
 * das bietet Win95OS nicht. Ohne den Schalter startete Chromium den GPU-Prozess rund zehnmal neu, bevor es auf die
 * Software-Darstellung zurueckfiel (unter Win95OS Minuten bis zum ersten Bild). --disable-software-rasterizer: auch der
 * Zwischenschritt WARP (Direct3D-11-Software) scheitert an der Shader-Uebersetzung - gleich zur Software-Darstellung. */
static void w_sandbox_anpassen(struct w_proz* w) {
    if (w->nmod < 1 || strstr(w->cmdline, "--type=")) return;
    if (!w_mod_export(w, 0, "IsSandboxedProcess", 0, 0)) return;
    static const char* const schalter[] = { "--no-sandbox", "--disable-gpu", "--disable-software-rasterizer" };
    /* Claude Desktop zeigt sein Hauptfenster erst, wenn die Software-Darstellung (SwiftShader) bereitsteht: ohne den dritten Schalter */
    int ns = 2;   /* ohne --disable-software-rasterizer: sonst gibt es gar keine GL-Umsetzung (kein SwiftShader-Ausweg) */
    for (int i = 0; i < ns; i++) {
        if (strstr(w->cmdline, schalter[i])) continue;
        int l = (int)strlen(w->cmdline), n = (int)strlen(schalter[i]);
        if (l + n + 2 < (int)sizeof w->cmdline) { w->cmdline[l] = ' '; w_kopie(w->cmdline + l + 1, (int)sizeof w->cmdline - l - 1, schalter[i]); }
    }
}
void w_cmdline_setzen(struct w_proz* w) {
    w_sandbox_anpassen(w);
    uint64_t pp = w->l_teb + 0x3000, ziel = w->l_teb + W_CMD_OFS, max = W_CMD_SEITEN * PG;
    uint16_t* wc = kmalloc(max); if (!wc) return;
    int lc = w_a2w(w->cmdline, -1, wc, (int)(max / 2) - 1); if (lc < 0) lc = 0; wc[lc] = 0;
    uint16_t len = (uint16_t)(lc * 2), mx = (uint16_t)(max - 2);
    w_wpoke(w, ziel, wc, (uint64_t)(lc + 1) * 2); kfree(wc);
    w_wpoke(w, pp + 0x70, &len, 2); w_wpoke(w, pp + 0x72, &mx, 2); w_wpoke(w, pp + 0x78, &ziel, 8);
}
/* .NET-Programm mit apphost (kleine .exe, die die Laufzeit sucht), aber keine Laufzeit da: Dateiinhalt enthaelt den Namen der
 * Umgebungsvariablen DOTNET_ROOT (UTF-16). Eigenstaendige Programme tragen hostfxr.dll neben der .exe, das Hauptprogramm dotnet.exe
 * hat host\\fxr daneben - beide gelten als lauffaehig. */
/* .NET-Programm mit apphost (kleine .exe, die die Laufzeit sucht): der Dateiinhalt enthaelt den Namen der Umgebungsvariablen
 * DOTNET_ROOT (UTF-16). Eigenstaendige Programme tragen hostfxr.dll neben der .exe, das Hauptprogramm dotnet.exe hat host\\fxr
 * daneben - beide sind keine apphost-Programme im hier gemeinten Sinn.
 * Rueckgabe: 0 = kein apphost, 1 = apphost; dllname (mit '\\') = der in die Datei eingetragene Name der Programm-DLL, leer wenn
 * nicht lesbar. */
static int w_apphost_pruefen(const char* pfad, char* dllname, int max) {
    dllname[0] = 0;
    char d[260]; w_kopie(d, 200, pfad); int l = (int)strlen(d); while (l > 0 && d[l - 1] != '\\') l--;
    char t[300]; w_kopie(t, 200, d); t[l] = 0; w_kopie(t + l, 80, "hostfxr.dll"); if (vfs_exists(t)) return 0;
    w_kopie(t, 200, d); t[l] = 0; w_kopie(t + l, 80, "host\\fxr"); if (vfs_exists(t)) return 0;
    int fd = vfs_open(pfad); if (fd < 0) return 0;
    enum { MAXD = 600 * 1024 };
    uint8_t* b = kmalloc(MAXD); if (!b) { vfs_close(fd); return 0; }
    int n = 0, r; while (n < MAXD && (r = vfs_read(fd, b + n, MAXD - n)) > 0) n += r;
    vfs_close(fd);
    static const uint8_t mu[] = { 'D', 0, 'O', 0, 'T', 0, 'N', 0, 'E', 0, 'T', 0, '_', 0, 'R', 0, 'O', 0, 'O', 0, 'T', 0 };
    int gef = 0;
    if (n >= 64 && n < MAXD) for (int i = 0; i + (int)sizeof mu <= n; i += 2) { if (b[i] == 'D' && !memcmp(b + i, mu, sizeof mu)) { gef = 1; break; } }
    if (gef) {   /* Name der DLL: Text auf ".dll", davor ein NUL, danach eine lange NUL-Folge (der Platz fuer den Namen ist 1024 Byte gross; Importnamen haben sie nicht) */
        for (int i = 1; i + 4 < n && !dllname[0]; i++) {
            if (b[i - 1] != 0 || b[i] < 33 || b[i] > 126) continue;
            int e = i; while (e < n && b[e] >= 32 && b[e] <= 126) e++;
            if (e - i < 5 || e - i >= max || e + 900 > n || b[e] != 0) continue;
            if (!(b[e - 4] == '.' && (b[e - 3] | 32) == 'd' && (b[e - 2] | 32) == 'l' && (b[e - 1] | 32) == 'l')) { i = e; continue; }
            int nuller = 1; for (int k = 1; k < 900; k++) if (b[e + k]) nuller = 0;
            if (!nuller) { i = e; continue; }
            for (int k = 0; k < e - i; k++) dllname[k] = b[i + k] == '/' ? '\\' : (char)b[i + k];
            dllname[e - i] = 0;
        }
    }
    kfree(b);
    return gef;
}
int windows_starten(const char* pfad, const char* args, const char* daten);
/* apphost-Programme laufen ueber dotnet.exe mit der Programm-DLL (die Laufzeit ist dieselbe): Rueckgabe wie windows_starten,
 * ELF_ERR_DOTNET wenn die Laufzeit fehlt, 0x7FFFFFFF = kein apphost-Programm */
static int w_apphost_starten(const char* pfad, const char* args, const char* daten) {
    char dll[128];
    if (!w_apphost_pruefen(pfad, dll, sizeof dll)) return 0x7FFFFFFF;
    if (!vfs_exists("C:\\Program Files\\dotnet\\host\\fxr") || !vfs_exists("C:\\Program Files\\dotnet\\dotnet.exe")) return ELF_ERR_DOTNET;
    char ord[260]; w_kopie(ord, 250, pfad); int l = (int)strlen(ord); while (l > 0 && ord[l - 1] != '\\') l--; ord[l] = 0;
    const char* nm = pfad + l; char basis[40]; { int k = 0; while (nm[k] && nm[k] != '.' && k < 30) { basis[k] = nm[k]; k++; } basis[k] = 0; }
    char zeile[700]; int o = 0;
    zeile[o++] = '"';
    if ((ord[0] == 'C' || ord[0] == 'c') && ord[1] == ':') { zeile[o++] = 'Z'; for (int k = 1; ord[k] && o < 450; k++) zeile[o++] = ord[k]; }
    else for (int k = 0; ord[k] && o < 450; k++) zeile[o++] = ord[k];
    if (dll[0]) { for (int k = 0; dll[k] && o < 520; k++) zeile[o++] = dll[k]; }
    else { for (int k = 0; basis[k] && o < 520; k++) zeile[o++] = basis[k]; zeile[o++] = '.'; zeile[o++] = 'd'; zeile[o++] = 'l'; zeile[o++] = 'l'; }
    zeile[o++] = '"';
    if (args && args[0]) { zeile[o++] = ' '; for (int k = 0; args[k] && o < 690; k++) zeile[o++] = args[k]; }
    zeile[o] = 0;
    char welt[100];
    if (daten && daten[0]) w_kopie(welt, sizeof welt, daten);
    else { w_kopie(welt, sizeof welt, "C:\\DATEN\\"); int q = (int)strlen(welt); w_kopie(welt + q, (int)sizeof welt - q, basis[0] ? basis : "DOTNET"); }
    return windows_starten("C:\\Program Files\\dotnet\\dotnet.exe", zeile, welt);
}
int windows_starten(const char* pfad, const char* args, const char* daten) {
    if (!vfs_exists(pfad)) { console_printf("windows: Datei nicht gefunden: %s\n", pfad); return ELF_ERR_NOT_FOUND; }
    { int ah = w_apphost_starten(pfad, args, daten); if (ah != 0x7FFFFFFF) return ah; }
    struct w_proz* w = kmalloc(sizeof *w);
    if (!w) return ELF_ERR_NO_MEMORY;
    memset(w, 0, sizeof *w);
    w->l_stub = W_STUB_BASIS; w->l_teb = W_TEB_BASIS; w->l_data = W_DATA_BASIS; w->l_stack = W_STACK_OBEN; w->l_arena = W_ARENA_START; w->l_img = W_IMG_STD;
    uint8_t* kopf = kmalloc(16384);
    if (!kopf) { kfree(w); return ELF_ERR_NO_MEMORY; }
    int fd = -1, fr = ELF_ERR_WINDOWS;
    const char* nm = pfad; for (const char* q = pfad; *q; q++) if (*q == '\\') nm = q + 1;
    { int k = 0; while (nm[k] && nm[k] != '.' && k < 31) { w->name[k] = nm[k]; k++; } w->name[k] = 0; if (!k) w_kopie(w->name, 32, "WINDOWS"); }
    /* private Welt: C:\DATEN\<Name>\WINDOWS */
    if (daten && daten[0]) w_kopie(w->wurzel, 90, daten);
    else { w_kopie(w->wurzel, 90, "C:\\DATEN\\"); int l = (int)strlen(w->wurzel); w_kopie(w->wurzel + l, 90 - l, w->name); }
    { int l = (int)strlen(w->wurzel); w_kopie(w->wurzel + l, (int)sizeof w->wurzel - l, "\\WINDOWS"); }
    w_kopie(w->exe_host, sizeof w->exe_host, pfad);
    { char lw = pfad[1] == ':' ? pfad[0] : 0; if (lw >= 'a' && lw <= 'z') lw = (char)(lw - 32); w->exe[0] = (lw >= 'D' && lw <= 'Y') ? lw : 'Z'; }   /* Programm auf D:..Y: behaelt seinen Laufwerksbuchstaben (sonst findet es seine Dateien nicht); C: erscheint als Z: */
    w->exe[1] = ':'; w_kopie(w->exe + 2, 250, pfad[1] == ':' ? pfad + 2 : pfad);
    { w_kopie(w->cwd, sizeof w->cwd, w->exe); int l = (int)strlen(w->cwd); while (l > 3 && w->cwd[l - 1] != '\\') l--; if (l > 3) l--; w->cwd[l] = 0; if (l == 2) { w->cwd[2] = '\\'; w->cwd[3] = 0; } }
    welt_anlegen(w);

    fd = vfs_open(pfad);
    if (fd < 0) { kfree(kopf); kfree(w); return ELF_ERR_NOT_FOUND; }
    int gelesen = vfs_read(fd, kopf, 16384);
    if (gelesen < 512 || kopf[0] != 'M' || kopf[1] != 'Z') { console_printf("windows: %s ist keine gueltige PE-Datei\n", pfad); goto fehler; }
    uint32_t peoff = *(uint32_t*)(kopf + 60);
    if (peoff + 24 + 240 > (uint32_t)gelesen || memcmp(kopf + peoff, "PE\0\0", 4)) { console_printf("windows: PE-Kopf fehlt oder zu gross\n"); goto fehler; }
    struct pe_coff* co = (struct pe_coff*)(kopf + peoff + 4);
    struct pe_opt* op = (struct pe_opt*)(kopf + peoff + 24);
    uint8_t* opraw = (uint8_t*)op;
    struct pe_opt op32;
    if (co->machine == 0x14C && *(uint16_t*)opraw == 0x10B && co->optsize >= 96 && peoff + 24 + co->optsize <= (uint32_t)gelesen) {
        /* 32-Bit-Programm (PE32): Kopf in die x64-Darstellung umsetzen, Adressen unter 4 GB (windows32.c) */
        memset(&op32, 0, sizeof op32);
        op32.magic = 0x20B; op32.entry = *(uint32_t*)(opraw + 16); op32.imagebase = *(uint32_t*)(opraw + 28);
        op32.sectalign = *(uint32_t*)(opraw + 32); op32.filealign = *(uint32_t*)(opraw + 36);
        op32.imagesize = *(uint32_t*)(opraw + 56); op32.hdrsize = *(uint32_t*)(opraw + 60);
        op32.subsystem = *(uint16_t*)(opraw + 68); op32.dllchars = *(uint16_t*)(opraw + 70);
        op32.stackres = *(uint32_t*)(opraw + 72); op32.stackcommit = *(uint32_t*)(opraw + 76);
        uint32_t nd = *(uint32_t*)(opraw + 92); if (nd > 16) nd = 16; if (96 + nd * 8 > co->optsize) nd = (co->optsize - 96) / 8;
        op32.ndirs = nd; for (uint32_t i = 0; i < nd; i++) { op32.dir[i].rva = *(uint32_t*)(opraw + 96 + i * 8); op32.dir[i].size = *(uint32_t*)(opraw + 100 + i * 8); }
        op = &op32; w->pe32 = 1;
        extern void w32_layout(struct w_proz* w); w32_layout(w);
    }
    if (!w->pe32 && (co->machine != 0x8664 || op->magic != 0x20B)) {
        console_printf("windows: nur 64-Bit-Programme (x64) werden unterstuetzt (%s)\n", co->machine == 0x14C ? "dies ist ein 32-Bit-Programm" : "andere Architektur");
        fr = (co->machine == 0x14C) ? ELF_ERR_PE32 : ELF_ERR_PE_ANDERS;
        goto fehler;
    }
    if (co->chars & 0x2000) { console_printf("windows: DLLs lassen sich nicht direkt starten\n"); fr = ELF_ERR_PE_ANDERS; goto fehler; }
    if (op->subsystem != 3 && op->subsystem != 2) { console_printf("windows: Teilsystem %d wird nicht unterstuetzt\n", op->subsystem); fr = ELF_ERR_PE_ANDERS; goto fehler; }
    struct pe_sect* se = (struct pe_sect*)(opraw + co->optsize);
    if ((uint8_t*)(se + co->nsect) > kopf + gelesen || co->nsect > 96) { console_printf("windows: Abschnittstabelle unlesbar\n"); goto fehler; }
    uint64_t groesse = (op->imagesize + PG - 1) & ~(PG - 1);
    if (groesse > 1ULL << 30) { console_printf("windows: Abbild zu gross\n"); goto fehler; }
    int hat_reloc = op->ndirs > 5 && op->dir[5].size && op->dir[5].rva && !(co->chars & 1);
    uint64_t basis;
    if ((op->dllchars & 0x40) && hat_reloc) basis = w->l_img;
    else if (w->pe32 && op->imagebase >= 0x10000 && op->imagebase + groesse < w->l_data) basis = op->imagebase;
    else if (op->imagebase >= 0x8000000000ULL && op->imagebase + groesse < w->l_arena) basis = op->imagebase;
    else if (hat_reloc) basis = w->l_img;
    else { console_printf("windows: Programm braucht feste Adresse %x (keine Relokationen)\n", (unsigned)op->imagebase); goto fehler; }
    w->basis = basis; w->groesse = groesse; w->entry = basis + op->entry;
    fr = ELF_ERR_NO_MEMORY;
    w->pml4 = userspace_create_address_space();
    if (!w->pml4) goto fehler;
    struct abb* ab = 0;   /* laeuft dasselbe Programm schon: dessen nur lesbare Seiten mitbenutzen */
    if (!w->pe32 && op->sectalign >= PG) { int i = abb_suchen(pfad, co->zeit, op->entry, groesse, basis); if (i >= 0) { ab = &abb_tab[i]; ab->refs++; w->abb = i + 1; } }
    for (uint64_t o = 0; o < groesse; o += PG) {
        if (abb_geteilt(ab, o)) { userspace_map_page(w->pml4, basis + o, ab->pg[o / PG], PAGE_USER | PAGE_GEMEINSAM); continue; }
        if (w_wmap_neu(w, basis + o, PAGE_USER | PAGE_WRITABLE) != 0) goto fehler;
    }
    /* Kopf und Abschnitte laden */
    {
        uint32_t hk = op->hdrsize < (uint32_t)gelesen ? op->hdrsize : (uint32_t)gelesen;
        w_wpoke(w, basis, kopf, hk);
        for (int i = 0; i < co->nsect; i++) {
            uint32_t n = se[i].rawsize < se[i].vsize || !se[i].vsize ? se[i].rawsize : se[i].vsize;
            if (!n || !se[i].rawptr) continue;
            if ((uint64_t)se[i].rva + n > groesse) { console_printf("windows: Abschnitt %d liegt ausserhalb des Abbilds\n", i); fr = ELF_ERR_WINDOWS; goto fehler; }
            uint64_t va = basis + se[i].rva; uint32_t rest = n, foff = se[i].rawptr; int suchen = 1;
            while (rest) {
                uint32_t k = (uint32_t)(PG - (va & (PG - 1))); if (k > rest) k = rest;
                if (abb_geteilt(ab, va - basis)) { va += k; rest -= k; foff += k; suchen = 1; continue; }   /* geteilt: schon geladen */
                if (suchen) { vfs_seek(fd, (int32_t)foff, VFS_SEEK_SET); suchen = 0; }
                uint8_t* pp = w_wp(w, va); foff += k;
                if (vfs_read(fd, pp, k) != (int)k) { console_printf("windows: Lesefehler beim Laden von Abschnitt %d\n", i); fr = ELF_ERR_TOO_SHORT; goto fehler; }
                va += k; rest -= k;
            }
        }
    }
    vfs_close(fd); fd = -1;
    /* Relokationen */
    if (basis != op->imagebase) {
        uint64_t delta = basis - op->imagebase;
        if (!hat_reloc) { console_printf("windows: keine Relokationen\n"); fr = ELF_ERR_WINDOWS; goto fehler; }
        uint32_t rva = op->dir[5].rva, rest = op->dir[5].size;
        while (rest >= 8) {
            uint32_t prva, bsz; w_wpeek(w, basis + rva, &prva, 4); w_wpeek(w, basis + rva + 4, &bsz, 4);
            if (bsz < 8 || bsz > rest) break;
            for (uint32_t k = 8; k + 2 <= bsz; k += 2) {
                uint16_t e; w_wpeek(w, basis + rva + k, &e, 2);
                uint32_t typ = e >> 12, off = e & 0xFFF;
                uint64_t ziel = basis + prva + off;
                if (abb_geteilt(ab, ziel - basis)) continue;   /* geteilte Seite: schon versetzt */
                if (typ == 10) { uint64_t v; if (w_wpeek(w, ziel, &v, 8) == 0) { v += delta; w_wpoke(w, ziel, &v, 8); } }
                else if (typ == 3) { uint32_t v; if (w_wpeek(w, ziel, &v, 4) == 0) { v += (uint32_t)delta; w_wpoke(w, ziel, &v, 4); } }
            }
            rva += bsz; rest -= bsz;
        }
    }
    if (!ab && !w->pe32 && op->sectalign >= PG) abb_anlegen(w, pfad, co, op, se, basis != op->imagebase && hat_reloc);
    /* Datenbereich fuer Datenexporte, Stub-Seiten */
    if (w_wmap_neu(w, w->l_data, PAGE_USER | PAGE_WRITABLE | PAGE_NX) != 0) goto fehler;
    w->daten = w->l_data; w->dnext = 0x100;
    { extern int w_kuser_einblenden(struct w_proz* w); w_kuser_einblenden(w); }   /* KUSER_SHARED_DATA bei 0x7FFE0000 (windows_kuser.c) */
    uint8_t* sb = kmalloc(W_STUB_GROESSE);
    if (!sb) goto fehler;
    memset(sb, 0xCC, W_STUB_GROESSE);
    int nApi = w_api_gesamt();
    if (nApi > W_MAX_APIS - 160) { kfree(sb); goto fehler; }
    w->n_api_gesamt = nApi;
    for (int i = 0; i < nApi; i++) { uint8_t* e = sb + i * 16; e[0] = 0xB8; *(uint32_t*)(e + 1) = (uint32_t)i; e[5] = 0x0F; e[6] = 0x05; e[7] = 0xC3; }
    { uint8_t* e = sb + nApi * 16; e[0] = 0xB8; *(uint32_t*)(e + 1) = (uint32_t)nApi; e[5] = 0x0F; e[6] = 0x05; e[7] = 0xC3; }   /* Nr nApi = Start-Einrichtung */
    if (w->pe32) { extern void w32_stubs(struct w_proz* w, uint8_t* sb, int nApi); w32_stubs(w, sb, nApi); }
    w_idx_exitprocess = w_api_suche("ExitProcess");
    w->unres = kmalloc(W_MAXUNRES * 56);
    if (!w->unres) { kfree(sb); goto fehler; }
    memset(w->unres, 0, W_MAXUNRES * 56);
    w_stub_puffer = sb;
    /* Programm als Modul 0 eintragen; Importe aufloesen (laedt DLLs aus dem Programmordner und die eingebettete Hilfs-DLL) */
    if (w_mod_registrieren(w, w->name, w->exe, basis, groesse, kopf, 0) < 0) { w_stub_puffer = 0; kfree(sb); goto fehler; }
    w_mod_importe(w, 0, 0);
    /* TLS-Rueckrufe lesen, Start-Code bauen */
    {
        uint8_t* p = sb + W_THUNK_OFFSET;
        if (w->pe32) { extern void w32_startcode(struct w_proz* w, uint8_t* p, int nApi, int idx_exit); w32_startcode(w, p, nApi, w_idx_exitprocess); }
        else {
        uint8_t sub[] = { 0x48, 0x83, 0xEC, 0x28 }; w_em(&p, sub, 4);
        { uint8_t m[] = { 0xB8 }; w_em(&p, m, 1); uint32_t nr = (uint32_t)nApi; w_em(&p, &nr, 4); uint8_t sc[] = { 0x0F, 0x05 }; w_em(&p, sc, 2); }
        p = w_mod_dllmain_aufrufe(w, p);   /* DllMain(DLL_PROCESS_ATTACH) aller geladenen DLLs, Abhaengigkeiten zuerst */
        if (op->ndirs > 9 && op->dir[9].rva && op->dir[9].size >= 40) {
            uint64_t tls[6]; w_wpeek(w, basis + op->dir[9].rva, tls, 48);
            if (tls[3]) for (int k = 0; k < 16; k++) {
                uint64_t cb; if (w_wpeek(w, tls[3] + (uint64_t)k * 8, &cb, 8) != 0 || !cb) break;
                uint8_t m1[] = { 0x48, 0xB9 }; w_em(&p, m1, 2); w_em(&p, &basis, 8);
                uint8_t m2[] = { 0xBA, 1, 0, 0, 0, 0x45, 0x31, 0xC0, 0x48, 0xB8 }; w_em(&p, m2, 10); w_em(&p, &cb, 8);
                uint8_t c[] = { 0xFF, 0xD0 }; w_em(&p, c, 2);
            }
        }
        uint8_t m3[] = { 0x48, 0xB8 }; w_em(&p, m3, 2); w_em(&p, &w->entry, 8);
        uint8_t c3[] = { 0xFF, 0xD0, 0x89, 0xC1, 0xB8 }; w_em(&p, c3, 5); uint32_t ex = (uint32_t)w_idx_exitprocess; w_em(&p, &ex, 4);
        uint8_t sc2[] = { 0x0F, 0x05, 0xCC }; w_em(&p, sc2, 3);
        }
    }
    {   /* Start-Code fuer weitere Threads: Stapel [sp+8] = Startfunktion, [sp+0x10] = Parameter */
        uint8_t* p = sb + W_THUNK_OFFSET + 0x800;
        if (w->pe32) {   /* 32 Bit: [esp]=0, [esp+4]=Start, [esp+8]=Parameter */
            uint32_t n1 = (uint32_t)w_api_suche("__ThreadStart"), n2 = (uint32_t)w_api_suche("ExitThread");
            *p++ = 0xB8; memcpy(p, &n1, 4); p += 4; *p++ = 0xCD; *p++ = 0x80;
            { uint8_t c[] = { 0xFF, 0x74, 0x24, 0x08, 0x8B, 0x44, 0x24, 0x08, 0xFF, 0xD0, 0x50, 0x6A, 0x00, 0xB8 }; memcpy(p, c, sizeof c); p += sizeof c; }
            memcpy(p, &n2, 4); p += 4; *p++ = 0xCD; *p++ = 0x80; *p++ = 0xCC;
            w->thread_thunk = w->l_stub + W_THUNK_OFFSET + 0x800;
        } else {
        uint8_t sub[] = { 0x48, 0x83, 0xEC, 0x28, 0xB8 }; w_em(&p, sub, 5); uint32_t n1 = (uint32_t)w_api_suche("__ThreadStart"); w_em(&p, &n1, 4);
        uint8_t sc[] = { 0x0F, 0x05, 0x48, 0x8B, 0x4C, 0x24, 0x40, 0x48, 0x8B, 0x44, 0x24, 0x38, 0xFF, 0xD0, 0x89, 0xC1, 0xB8 }; w_em(&p, sc, 17);
        uint32_t n2 = (uint32_t)w_api_suche("ExitThread"); w_em(&p, &n2, 4);
        uint8_t sc3[] = { 0x0F, 0x05, 0xCC }; w_em(&p, sc3, 3);
        w->thread_thunk = w->l_stub + W_THUNK_OFFSET + 0x800;
        }
    }
    for (uint64_t o = 0; o < W_STUB_GROESSE; o += PG) {
        if (w_wmap_neu(w, w->l_stub + o, PAGE_USER | PAGE_WRITABLE) != 0) { w_stub_puffer = 0; kfree(sb); goto fehler; }
        w_wpoke(w, w->l_stub + o, sb + o, PG);
        userspace_protect_page(w->pml4, w->l_stub + o, PAGE_USER);
    }
    w_stub_puffer = 0;
    kfree(sb);
    /* Abschnitte schuetzen */
    for (int i = 0; i < co->nsect; i++) {
        uint64_t fl = PAGE_USER;
        if (se[i].chars & 0x80000000u) fl |= PAGE_WRITABLE;
        if (!(se[i].chars & 0x20000000u)) fl |= PAGE_NX;
        uint64_t a = basis + se[i].rva, n = se[i].vsize > se[i].rawsize ? se[i].vsize : se[i].rawsize;
        for (uint64_t o = a & ~(PG - 1); o < a + n; o += PG) userspace_protect_page(w->pml4, o, fl);
    }
    userspace_protect_page(w->pml4, basis, PAGE_USER | PAGE_NX);
    /* TEB (2 Seiten), PEB (1 Seite) */
    w->teb = w->l_teb; w->peb = w->l_teb + 0x2000;
    for (int i = 0; i < 4 + W_CMD_SEITEN; i++) if (w_wmap_neu(w, w->l_teb + (uint64_t)i * PG, PAGE_USER | PAGE_WRITABLE | PAGE_NX) != 0) goto fehler;   /* TEB, PEB, Parameter, Befehlszeile */
    uint64_t stapel_res = op->stackres < (1ULL << 20) ? (1ULL << 20) : op->stackres > (256ULL << 20) ? (256ULL << 20) : op->stackres;
    stapel_res = (stapel_res + PG - 1) & ~(PG - 1);
    w->stapel_unten = w->l_stack - stapel_res;
    if (!w->arena_next) w->arena_next = w->l_arena;
    {
        uint64_t z;
        z = w->l_stack; w_wpoke(w, w->teb + 0x08, &z, 8);
        z = w->stapel_unten; w_wpoke(w, w->teb + 0x10, &z, 8);
        z = w->teb; w_wpoke(w, w->teb + 0x30, &z, 8);
        z = 100; w_wpoke(w, w->teb + 0x40, &z, 8); z = 101; w_wpoke(w, w->teb + 0x48, &z, 8);
        z = w->teb + 0x1A00; w_wpoke(w, w->teb + 0x58, &z, 8);
        z = w->peb; w_wpoke(w, w->teb + 0x60, &z, 8);
        w_wpoke(w, w->peb + 0x10, &basis, 8);
        uint32_t v;
        v = 1; w_wpoke(w, w->peb + 0xB8, &v, 4);
        v = 10; w_wpoke(w, w->peb + 0x118, &v, 4); v = 0; w_wpoke(w, w->peb + 0x11C, &v, 4); v = 19045; w_wpoke(w, w->peb + 0x120, &v, 4); v = 2; w_wpoke(w, w->peb + 0x124, &v, 4);
        /* PEB->LoaderLock: RTL_CRITICAL_SECTION hinter dem PEB (gleiche Seite), frei (LockCount -1, kein Besitzer). Chromium/
         * crashpad prueft LoaderLock->OwningThread; vorher stand dort 0 -> Lesezugriff auf Adresse 0x10 */
        { uint64_t ll = w->peb + 0xF00; uint32_t lc = 0xFFFFFFFFu; w_wpoke(w, ll + 8, &lc, 4); w_wpoke(w, w->peb + 0x110, &ll, 8); }
    }
    /* Befehlszeile: "<Pfad>" args */
    {
        int o = 0; w->cmdline[o++] = '"';
        for (int i = 0; w->exe[i] && o < 400; i++) w->cmdline[o++] = w->exe[i];
        w->cmdline[o++] = '"';
        if (args && args[0]) { w->cmdline[o++] = ' '; for (int i = 0; args[i] && o < W_CMDLINE_MAX - 1; i++) w->cmdline[o++] = args[i]; }
        w->cmdline[o] = 0;
    }
    /* TEMP: C:\TEMP von Win95OS bzw. TEMP(B) des Benutzers, wenn das Programm in dessen Ordner liegt (tempordner.h).
       Im Programm heisst Win95OS-C: hier Z:, die private Welt ist C:. */
    {
        char th[140]; temp_ordner_fuer(pfad, th, sizeof th);
        int k = 0; w->temp_win[k++] = 'Z'; w->temp_win[k++] = ':';
        for (int i = 2; th[i] && k < (int)sizeof w->temp_win - 2; i++) w->temp_win[k++] = th[i];
        w->temp_win[k++] = '\\'; w->temp_win[k] = 0;
    }
    { int o = 0;
      for (int i = 0; w_env_vorgabe[i]; i++) {
          if (!memcmp(w_env_vorgabe[i], "TEMP=", 5) || !memcmp(w_env_vorgabe[i], "TMP=", 4)) continue;
          int l = (int)strlen(w_env_vorgabe[i]); if (o + l + 2 >= (int)sizeof w->env) break; memcpy(w->env + o, w_env_vorgabe[i], (size_t)l + 1); o += l + 1;
      }
      for (int j = 0; j < 2; j++) {   /* TEMP=Z:\TEMP (ohne '\' am Ende, wie unter Windows) */
          char z[160]; int k = 0; const char* nm = j ? "TMP=" : "TEMP=";
          while (*nm) z[k++] = *nm++;
          for (int i = 0; w->temp_win[i] && k < 158; i++) z[k++] = w->temp_win[i];
          if (k > 0 && z[k - 1] == '\\') k--;
          z[k] = 0;
          if (o + k + 2 < (int)sizeof w->env) { memcpy(w->env + o, z, (size_t)k + 1); o += k + 1; }
      }
      w->env[o] = 0; w->envlen = o + 1; }
    /* PEB->ProcessParameters (RTL_USER_PROCESS_PARAMETERS) auf der vierten Seite des TEB-Bereichs */
    {
        uint64_t pp = w->l_teb + 0x3000; uint8_t* hd = kmalloc(0x1000);
        if (hd) {
            memset(hd, 0, 0x1000);
            uint16_t* img = (uint16_t*)(hd + 0x420); uint16_t* cmd = (uint16_t*)(hd + 0x630); uint16_t* cwd = (uint16_t*)(hd + 0xA40);
            int li = w_a2w(w->exe, -1, img, 259), ld = w_a2w(w->cwd, -1, cwd, 259);
            if (li < 0) li = 0; if (ld < 0) ld = 0;
            img[li] = 0; cmd[0] = 0; cwd[ld] = 0;
            *(uint32_t*)(hd + 0x00) = 0x420; *(uint32_t*)(hd + 0x04) = 0x420; *(uint32_t*)(hd + 0x08) = 1;
            *(uint64_t*)(hd + 0x20) = 8; *(uint64_t*)(hd + 0x28) = 12; *(uint64_t*)(hd + 0x30) = 16;
            *(uint16_t*)(hd + 0x38) = (uint16_t)(ld * 2); *(uint16_t*)(hd + 0x3A) = 520; *(uint64_t*)(hd + 0x40) = pp + 0xA40;     /* CurrentDirectory.DosPath */
            *(uint16_t*)(hd + 0x60) = (uint16_t)(li * 2); *(uint16_t*)(hd + 0x62) = 520; *(uint64_t*)(hd + 0x68) = pp + 0x420;     /* ImagePathName */
            w_wpoke(w, pp, hd, 0x1000); kfree(hd);
            w_wpoke(w, w->peb + 0x20, &pp, 8);
            w_cmdline_setzen(w);   /* CommandLine (eigene Seiten) */
        }
    }
    if (w->pe32) { extern int w32_teb(struct w_proz* w, uint64_t stapel_res); if (w32_teb(w, stapel_res) != 0) goto fehler; }
    w->conmode_ein = 0x7; w->conmode_aus = 0x3;
    w->h[1].typ = WH_STDIN; w->h[2].typ = WH_STDOUT; w->h[3].typ = WH_STDERR;   /* Handles 8, 12, 16 (GetStdHandle) */
    w->tty_win = op->subsystem == 2 ? -1 : shell_fenster_id();
    if (w->tty_win < 0 && op->subsystem != 2) { extern void shell_open(void); shell_open(); w->tty_win = shell_fenster_id(); }   /* Konsolenprogramm ohne Eingabeaufforderung: eine oeffnen */
    w->start_ticks = timer_get_ticks();
    w->zufall = 0x2545F4914F6CDD1DULL ^ w->start_ticks;
    w->aktiv = 1; w->refs = 1;
    { int z = -1; for (int i = 0; i < W_MAXPROZ; i++) if (!w_alle[i]) { z = i; break; } if (z < 0) { console_printf("windows: zu viele Windows-Programme\n"); serial_debug_print("[windows] zu viele Windows-Programme\n"); goto fehler; } w_alle[z] = w; }
    {
        uint64_t sp = w->l_stack - 0x100;
        if (w->pe32) sp -= 0x10;   /* Start-rsp = sp - 8; nach 'sub rsp,0x28' ist rsp vor dem Aufruf durch 16 teilbar */
        uint64_t null = 0; w_wmap_neu(w, w->l_stack - PG, PAGE_USER | PAGE_WRITABLE | PAGE_NX); w_wpoke(w, sp, &null, 8);
        elf_start_win = w; elf_start_gs = w->teb;
        int id = elf_task_starten(w->name, pfad, w->l_stub + W_THUNK_OFFSET, sp, w->pml4, 0);
        elf_start_win = 0; elf_start_gs = 0;
        if (id < 0) { for (int i = 0; i < W_MAXPROZ; i++) if (w_alle[i] == w) w_alle[i] = 0; w_abb_los(w); kfree(w->unres); kfree(kopf); kfree(w); return id; }   /* elf_task_starten gab den Adressraum schon frei */
        w->task_id = id; w->pid = 100 + id;
        kfree(kopf);
        return id;
    }
fehler:
    w_stub_puffer = 0;
    if (fd >= 0) vfs_close(fd);
    if (w->pml4) userspace_destroy_address_space(w->pml4);
    w_abb_los(w);
    if (w->unres) kfree(w->unres);
    w_reg_frei(w);
    w_gui_frei(w);
    kfree(kopf); kfree(w);
    return fr;
}

void windows_proz_freigeben(void* p) {
    struct w_proz* w = p;
    if (!w) return;
    for (int i = 0; i < W_MAXPROZ; i++) if (w_alle[i] == w) w_alle[i] = 0;
    w_iocp_freigeben(w);
    w_sek_prozessende(w);
    w_abb_los(w);   /* Adressraum ist schon weg; PAGE_GEMEINSAM-Seiten blieben dabei stehen */
    for (int i = 0; i < W_MAXH; i++) if (w->h[i].typ == WH_PIPE_R || w->h[i].typ == WH_PIPE_W || w->h[i].typ == WH_PROC || w->h[i].typ == WH_SOCK || w->h[i].typ == WH_NPIPE || w->h[i].typ == WH_EREIGNIS || (w->h[i].typ == WH_MAP && w->h[i].fd < 0)) { w_obj_loslassen(&w->h[i]); w->h[i].typ = WH_FREI; }
    for (int i = 0; i < W_MAXH; i++) if ((w->h[i].typ == WH_DATEI) && w->h[i].fd >= 0) vfs_close(w->h[i].fd); else if ((w->h[i].typ == WH_VERZ || w->h[i].typ == WH_FIND) && w->h[i].fd >= 0) vfs_closedir(w->h[i].fd);
    if (w->aktiv) {
        w->aktiv = 0;
        int andere = 0; for (int i = 0; i < W_MAXPROZ; i++) if (w_alle[i] && w_alle[i] != w && w_alle[i]->aktiv && w_alle[i]->tty_win == w->tty_win) andere = 1;
        if (w->tty_win >= 0 && !andere && !linux_tty_laeuft(w->tty_win)) shell_linux_prompt(w->tty_win);
    }
    if (w->unres) kfree(w->unres);
    w_reg_frei(w);
    w_gui_frei(w);
    kfree(w);
}

/* ───── Syscall-Weg (aus idt.c, #UD) ───── */
extern void w_init_laufzeit(struct w_proz* w);   /* windows_k32.c */

/* Fehlersuche: die letzten Windows-Funktionsaufrufe (nur fuer die serielle Ausgabe bei schweren Fehlern, w_api_spur_ausgeben) */
#define SPUR_N 4096
static struct { const char* n; uint64_t a1, a2, a3, a4, r; } g_spur[SPUR_N];
static unsigned g_spur_i;
static struct { const char* n; uint32_t z; } g_zaehl[1024];   /* Aufrufzaehler je Funktion (Fehlersuche) */
static void zaehle(const char* n) { unsigned h = (unsigned)(((uintptr_t)n >> 3) * 2654435761u) & 1023; for (int k = 0; k < 1024; k++, h = (h + 1) & 1023) { if (g_zaehl[h].n == n) { g_zaehl[h].z++; return; } if (!g_zaehl[h].n) { g_zaehl[h].n = n; g_zaehl[h].z = 1; return; } } }
static int g_spur_krypto;
void w_api_spur_krypto(void) { serial_debug_print("[windows] Aufrufzaehler:\n"); for (int i = 0; i < 1024; i++) if (g_zaehl[i].n) { serial_debug_print("  "); serial_debug_print(g_zaehl[i].n); serial_debug_print(" x"); serial_debug_put_hex(g_zaehl[i].z, 4); serial_debug_print("\n"); } g_spur_krypto = 1; extern void w_api_spur_ausgeben(void); w_api_spur_ausgeben(); g_spur_krypto = 0; }
static int spur_laerm(const char* n) {
    static const char* const l[] = { "EnterCriticalSection", "LeaveCriticalSection", "TryAcquireSRWLockExclusive", "ReleaseSRWLockExclusive", "AcquireSRWLockExclusive", "AcquireSRWLockShared", "ReleaseSRWLockShared", "TryAcquireSRWLockShared", "GetProcessHeap", "RtlFlsGetValue", "NtYieldExecution", "SwitchToThread", "Sleep", "GetSystemTimePreciseAsFileTime", "GetSystemTimeAsFileTime", "GetLastError", "SetLastError", "malloc", "free", "HeapAlloc", "HeapFree", "BCryptHashData", "TlsGetValue", "FlsGetValue", "GetCurrentThreadId", "QueryPerformanceCounter", "GetTickCount64", "InitializeCriticalSection", "TryEnterCriticalSection", "memcpy", "memset", "strlen", "WaitForSingleObject", "SetEvent", "ResetEvent", 0 };
    for (int i = 0; l[i]; i++) if (!strcmp(n, l[i])) return 1;
    return 0;
}
void w_api_spur_ausgeben(void) {
    serial_debug_print("[windows] letzte Aufrufe:\n");
    unsigned zu = 0;   /* im Fehlersuch-Modus ohne HashData: nur die letzten 200 zeigen */
    if (g_spur_krypto) for (unsigned k = 0; k < SPUR_N; k++) { unsigned i = (g_spur_i + k) % SPUR_N; if (g_spur[i].n && !(g_spur_laerm ? spur_laerm(g_spur[i].n) : !strcmp(g_spur[i].n, "BCryptHashData"))) zu++; }
    unsigned ueber = (g_spur_krypto && zu > (g_spur_laerm ? 400u : 200u)) ? zu - (g_spur_laerm ? 400u : 200u) : 0;
    for (unsigned k = 0; k < SPUR_N; k++) {
        unsigned i = (g_spur_i + k) % SPUR_N; if (!g_spur[i].n) continue;
        if (g_spur_krypto) { if (g_spur_laerm ? spur_laerm(g_spur[i].n) : !strcmp(g_spur[i].n, "BCryptHashData")) continue; if (ueber) { ueber--; continue; } }
        serial_debug_print("  "); serial_debug_print(g_spur[i].n); serial_debug_print(" ("); serial_debug_put_hex(g_spur[i].a1, 16); serial_debug_print(", "); serial_debug_put_hex(g_spur[i].a2, 16); serial_debug_print(", "); serial_debug_put_hex(g_spur[i].a3, 16); serial_debug_print(", "); serial_debug_put_hex(g_spur[i].a4, 16); serial_debug_print(") -> "); serial_debug_put_hex(g_spur[i].r, 16); serial_debug_print("\n");
    }
}
int windows_syscall_emulieren(struct interrupt_frame* f) {
    if ((f->cs & 3) != 3) return 0;
    struct task* t = task_current();
    if (!t || !t->win_proz) return 0;
    struct w_proz* w = t->win_proz;
    if (f->rip < w->l_stub || f->rip >= w->l_stub + W_STUB_GROESSE) return 0;
    uint32_t nr = (uint32_t)f->rax;
    kernel_lock();
    if (w->nsusp) w_thread_tor(w);
    uint64_t r = 0;
    if ((int)nr < w->n_api_gesamt) {
        const struct w_api* a = w_api_nr((int)nr);
        uint64_t rip0 = f->rip;
        if (a) zaehle(a->name);
        unsigned si = g_spur_i++ % SPUR_N; g_spur[si].n = a ? a->name : 0; g_spur[si].a1 = f->rcx; g_spur[si].a2 = f->rdx; g_spur[si].a3 = f->r8; g_spur[si].a4 = f->r9; g_spur[si].r = 0;
        if (a && a->fn) r = a->fn(w, f);
        g_spur[si].r = r;
        if (f->rip == rip0) { f->rax = r; f->rip += 2; }   /* hat die Funktion den Rahmen umgeleitet (Rueckrufe), bleibt er so */
    } else if ((int)nr == w->n_api_gesamt) {
        w_init_laufzeit(w);
        f->rip += 2;
    } else {
        int u = (int)nr - w->n_api_gesamt - 1;
        char z[160]; int n = 0; const char* a1 = "\n[Windows] nicht unterstuetzte Funktion: ";
        while (*a1) z[n++] = *a1++;
        if (u >= 0 && u < w->n_unres) for (int i = 0; w->unres[u][i] && n < 140; i++) z[n++] = w->unres[u][i];
        z[n++] = '\n'; z[n] = 0;
        w_tty(w, z, n);
        serial_debug_print(z + 1);   /* auch auf die serielle Konsole: GUI-Programme haben kein sichtbares Konsolenfenster */
        w_ende(w, (int)0xC0000139);
    }
    kernel_unlock();
    return 1;
}
