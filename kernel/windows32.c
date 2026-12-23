/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
/* 32-Bit-Windows-Programme (PE32) — Stufe 1 (siehe WINDOWS_STATUS.md)
 *
 * Das Programm laeuft im Kompatibilitaetsmodus (CS 0x3B, wie 32-Bit-Linux), alle Adressen liegen unter 4 GB.
 * Jede importierte Funktion zeigt auf einen Stub:   mov eax, <Nr> / int 0x80 / ret <Argumentbytes>   (stdcall).
 * windows32_syscall() (idt.c) liest die Argumente vom 32-Bit-Stapel und ruft dieselben Kern-Funktionen wie die
 * x64-Schicht (Aufrufkonvention dort: rcx, rdx, r8, r9, danach Stapel). FS zeigt auf einen eigenen 32-Bit-TEB. */
#include "windows_abi.h"
#include "task.h"
#include "string.h"
#include "heap.h"
#include "smp_lock.h"
#include "userspace.h"
#include "pmm.h"
#include "serial.h"

extern int linux_seriell_spiegeln;
struct w32_sd { const char* n; uint16_t b; };
extern const struct w32_sd w32_sd_tab[];
extern const int w32_sd_n;

/* Argument-Bytes (stdcall) einer Funktion; -1 = unbekannt (dann cdecl-aehnlich, ret ohne Bereinigung) */
int w32_argbytes(const char* name) {
    int lo = 0, hi = w32_sd_n - 1;
    while (lo <= hi) {
        int mid = (lo + hi) / 2; int c = strcmp(name, w32_sd_tab[mid].n);
        if (!c) return w32_sd_tab[mid].b;
        if (c < 0) hi = mid - 1; else lo = mid + 1;
    }
    return -1;
}

/* PE32-Optionalkopf -> x64-Darstellung (struct pe_opt). 1 = ok */
int w32_pe32_kopf(const uint8_t* opraw, const struct pe_coff* co, uint32_t verfuegbar, struct pe_opt* out) {
    if (verfuegbar < 96 || co->optsize < 96 || co->optsize > verfuegbar || *(const uint16_t*)opraw != 0x10B) return 0;
    memset(out, 0, sizeof *out);
    out->magic = 0x20B; out->entry = *(const uint32_t*)(opraw + 16); out->imagebase = *(const uint32_t*)(opraw + 28);
    out->sectalign = *(const uint32_t*)(opraw + 32); out->filealign = *(const uint32_t*)(opraw + 36);
    out->imagesize = *(const uint32_t*)(opraw + 56); out->hdrsize = *(const uint32_t*)(opraw + 60);
    out->subsystem = *(const uint16_t*)(opraw + 68); out->dllchars = *(const uint16_t*)(opraw + 70);
    out->stackres = *(const uint32_t*)(opraw + 72); out->stackcommit = *(const uint32_t*)(opraw + 76);
    uint32_t nd = *(const uint32_t*)(opraw + 92); if (nd > 16) nd = 16; if (96 + nd * 8 > co->optsize) nd = (co->optsize - 96) / 8;
    out->ndirs = nd;
    for (uint32_t i = 0; i < nd; i++) { out->dir[i].rva = *(const uint32_t*)(opraw + 96 + i * 8); out->dir[i].size = *(const uint32_t*)(opraw + 100 + i * 8); }
    return 1;
}

void w32_layout(struct w_proz* w) {
    w->l_img   = 0x50000000ULL;
    w->l_data  = 0x10000000ULL;
    w->l_stub  = 0x10100000ULL;
    w->l_teb   = 0x10200000ULL;     /* 64-Bit-TEB/PEB der Kern-Funktionen (4 Seiten) */
    w->teb32   = 0x10300000ULL;     /* 32-Bit-TEB (FS), PEB32 dahinter */
    w->l_stack = 0x20000000ULL;
    w->l_arena = 0x30000000ULL;
}

/* Stubs: mov eax,N / int 0x80 / ret n   (16 Byte je Eintrag) */
void w32_stubs(struct w_proz* w, uint8_t* sb, int nApi) {
    (void)w;
    for (int i = 0; i <= nApi; i++) {
        uint8_t* e = sb + i * 16;
        memset(e, 0xCC, 16);
        int ab = i < nApi ? w32_argbytes(w_api_nr(i)->name) : 0;
        e[0] = 0xB8; *(uint32_t*)(e + 1) = (uint32_t)i; e[5] = 0xCD; e[6] = 0x80;
        if (ab > 0) { e[7] = 0xC2; *(uint16_t*)(e + 8) = (uint16_t)ab; } else e[7] = 0xC3;
    }
}

/* Startcode: Laufzeit einrichten, Einsprung aufrufen, ExitProcess(Rueckgabe) */
void w32_startcode(struct w_proz* w, uint8_t* p, int nApi, int idx_exit) {
    *p++ = 0xB8; *(uint32_t*)p = (uint32_t)nApi; p += 4; *p++ = 0xCD; *p++ = 0x80;      /* Laufzeit-Einrichtung */
    { extern uint8_t* w_mod_dllmain_aufrufe(struct w_proz* w, uint8_t* p); p = w_mod_dllmain_aufrufe(w, p); }   /* DllMain(PROCESS_ATTACH) der geladenen DLLs */
    *p++ = 0xB8; *(uint32_t*)p = (uint32_t)w->entry; p += 4; *p++ = 0xFF; *p++ = 0xD0;   /* mov eax,entry / call eax */
    *p++ = 0x50;                                                                        /* push eax (Exit-Code) */
    *p++ = 0x6A; *p++ = 0x00;                                                           /* push 0 (Ruecksprungadresse) */
    *p++ = 0xB8; *(uint32_t*)p = (uint32_t)idx_exit; p += 4; *p++ = 0xCD; *p++ = 0x80;
    *p++ = 0xCC;
}

/* GDT-Deskriptor (Daten, Ring 3, 32 Bit, Byte-Granularitaet) fuer FS = 32-Bit-TEB */
static uint64_t teb_desk(uint64_t base) {
    uint64_t limit = 0xFFF;
    return (limit & 0xFFFF) | ((base & 0xFFFFFF) << 16) | (0xF2ULL << 40) | (((limit >> 16) & 0xF) << 48) | (0x4ULL << 52) | ((base >> 24) << 56);
}
int windows_proz_ist32(void* wp) { return wp && ((struct w_proz*)wp)->pe32; }
uint64_t w32_teb_deskriptor(struct w_proz* w) { return teb_desk(w->teb32); }
uint64_t windows_proz_teb_deskriptor(void* wp) { return w32_teb_deskriptor((struct w_proz*)wp); }
/* FS-Deskriptor fuer einen Thread (gs = dessen x64-Verwaltungs-TEB): eigenes TEB32, sonst das des Hauptthreads */
uint64_t windows_thread_teb_deskriptor(void* wp, uint64_t gs) {
    struct w_proz* w = (struct w_proz*)wp;
    for (int i = 0; i < W_MAXTHR; i++) if (w->thr[i].benutzt && w->thr[i].teb == gs && w->thr[i].teb32) return teb_desk(w->thr[i].teb32);
    return teb_desk(w->teb32);
}

/* 32-Bit-TEB (+PEB) anlegen */
int w32_teb(struct w_proz* w, uint64_t stapel_res) {
    if (w_wmap_neu(w, w->teb32, PAGE_USER | PAGE_WRITABLE | PAGE_NX) != 0) return -1;
    uint32_t v;
    uint64_t t = w->teb32, pb = w->teb32 + 0x800;
    v = 0xFFFFFFFFu; w_wpoke(w, t + 0x00, &v, 4);                  /* SEH-Kette (Ende) */
    v = (uint32_t)w->l_stack; w_wpoke(w, t + 0x04, &v, 4);         /* Stapel oben */
    v = (uint32_t)(w->l_stack - stapel_res); w_wpoke(w, t + 0x08, &v, 4);
    v = (uint32_t)t; w_wpoke(w, t + 0x18, &v, 4);                  /* Self */
    v = 100; w_wpoke(w, t + 0x20, &v, 4); v = 101; w_wpoke(w, t + 0x24, &v, 4);
    v = (uint32_t)(t + 0x600); w_wpoke(w, t + 0x2C, &v, 4);        /* TLS-Felder */
    v = (uint32_t)pb; w_wpoke(w, t + 0x30, &v, 4);                 /* PEB */
    v = (uint32_t)w->basis; w_wpoke(w, pb + 0x08, &v, 4);
    v = 10; w_wpoke(w, pb + 0xA4, &v, 4); v = 0; w_wpoke(w, pb + 0xA8, &v, 4); uint16_t b = 19045; w_wpoke(w, pb + 0xAC, &b, 2);
    v = 2; w_wpoke(w, pb + 0xB0, &v, 4);
    {   /* PEB->ProcessParameters (+0x10): Squirrel-Setup (Claude-Setup.exe) und die MSVC-Laufzeit lesen Flags (+8) daraus; vorher 0 -> Absturz.
           Kleine RTL_USER_PROCESS_PARAMETERS in der zweiten Haelfte der PEB-Seite: Laengen, Flags = NORMALIZED, leere Zeichenketten. */
        uint64_t pp = pb + 0x400; uint8_t z[0x300]; memset(z, 0, sizeof z); w_wpoke(w, pp, z, sizeof z);
        v = 0x290; w_wpoke(w, pp + 0x00, &v, 4); w_wpoke(w, pp + 0x04, &v, 4);   /* MaximumLength, Length */
        v = 1; w_wpoke(w, pp + 0x08, &v, 4);                                      /* Flags: RTL_USER_PROC_PARAMS_NORMALIZED */
        v = (uint32_t)pp; w_wpoke(w, pb + 0x10, &v, 4);
    }
    return 0;
}

/* int 0x80 aus einem 32-Bit-Windows-Programm */
int windows32_syscall(struct interrupt_frame* f) {
    struct task* t = task_current();
    if (!t || !t->win_proz) return 0;
    struct w_proz* w = t->win_proz;
    if (!w->pe32) return 0;
    uint32_t nr = (uint32_t)f->rax;
    uint32_t esp = (uint32_t)f->rsp;
    kernel_lock();
    if (w->nsusp) w_thread_tor(w);
    uint32_t a[14];
    for (int k = 0; k < 14; k++) { a[k] = 0; if (w_wpeek(w, (uint64_t)esp + 4 + (uint64_t)k * 4, &a[k], 4) != 0) break; }
    uint64_t slots[16];
    struct interrupt_frame g = *f;
    g.rcx = a[0]; g.rdx = a[1]; g.r8 = a[2]; g.r9 = a[3];
    for (int k = 0; k < 10; k++) slots[k] = a[4 + k];
    g.rsp = (uint64_t)slots - 0x28;
    uint64_t r = 0;
    if ((int)nr < w->n_api_gesamt) {
        const struct w_api* api = w_api_nr((int)nr);
#ifdef W32_TRACE
        if (linux_seriell_spiegeln && api) { serial_debug_print("[w32] "); serial_debug_print(api->name); serial_debug_putc('\n'); }
#endif
        w->arg32 = (uint64_t)esp + 4;
        if (api && api->fn) r = api->fn(w, &g);
#ifdef W32_TRACE
        if (linux_seriell_spiegeln && api) { static const char hx[] = "0123456789abcdef"; char b[64]; int k = 0; b[k++] = ' '; b[k++] = '='; for (int s = 28; s >= 0; s -= 4) b[k++] = hx[(r >> s) & 15]; b[k++] = ' ';
            for (int q = 0; q < 4; q++) { for (int s = 28; s >= 0; s -= 4) b[k++] = hx[(a[q] >> s) & 15]; b[k++] = ' '; if (k > 56) break; } b[k++] = '\n'; b[k] = 0; serial_debug_print(b); }
#endif
    } else if ((int)nr == w->n_api_gesamt) {
        extern void w_init_laufzeit(struct w_proz* w);
        w_init_laufzeit(w);
    } else {
        int u = (int)nr - w->n_api_gesamt - 1;
        char z[160]; int n = 0; const char* a1 = "\n[Windows] nicht unterstuetzte Funktion: ";
        while (*a1) z[n++] = *a1++;
        if (u >= 0 && u < w->n_unres) for (int i = 0; w->unres[u][i] && n < 140; i++) z[n++] = w->unres[u][i];
        z[n++] = '\n'; z[n] = 0;
        w_tty(w, z, n);
        w_ende(w, (int)0xC0000139);
    }
    f->rax = (uint32_t)r;
    f->rdx = (uint32_t)(r >> 32);
    /* Handler, die den Ruecksprung umleiten (msvcrt _initterm/_initterm_e/exit mit atexit-Liste: 32-Bit-Sprungleiste),
       aendern rip in der Kopie g - das muss in den echten Rahmen. Vorher ging es verloren: exit() kehrte zurueck
       und das Programm lief hinter dem Aufruf weiter (bei MinGW-Programmen ein zweiter Durchlauf von main). */
    if (g.rip != f->rip && g.rip < 0x100000000ULL) f->rip = g.rip;
    { extern uint64_t w32_pend_rip; if (w32_pend_rip) { f->rip = w32_pend_rip; w32_pend_rip = 0; } }
    kernel_unlock();
    return 1;
}
