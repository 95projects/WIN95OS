/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
/* Windows-Laufzeit: Ausnahmebehandlung (SEH), Kernanteil.
 *
 * Wie bei Windows laeuft der eigentliche Unwinder im Programmadressraum (Hilfs-DLL w95crt: KiUserExceptionDispatcher,
 * RtlVirtualUnwind, RtlUnwindEx, __C_specific_handler ...). Der Kern liefert nur
 *  - die Funktionstabellen (.pdata) der geladenen Module: RtlLookupFunctionEntry, RtlPcToFileHeader, RtlAddFunctionTable
 *  - die Umleitung von Hardware-Fehlern (Division durch 0, Zugriffsverletzung, ...) in den Benutzer-Dispatcher: CONTEXT und
 *    EXCEPTION_RECORD werden auf dem Programmstapel aufgebaut, danach laeuft das Programm in KiUserExceptionDispatcher weiter. */
#include "windows_abi.h"
#include "task.h"
#include "idt.h"
#include "string.h"
#include "serial.h"
#include "smp_lock.h"

#define A(n) { #n, f_##n, 0 }
#define AL(n, fn) { #n, fn, 0 }

static int modul_von(struct w_proz* w, uint64_t pc) {
    for (int i = 0; i < w->nmod; i++) if (w->mod[i].basis && pc >= w->mod[i].basis && pc < w->mod[i].basis + w->mod[i].groesse) return i;
    return -1;
}
/* Tabelle sortierter RUNTIME_FUNCTION-Eintraege {Anfang, Ende, Unwind} (je 12 Byte, RVAs): Binaersuche */
static uint64_t tab_suche(struct w_proz* w, uint64_t tab, uint32_t n, uint32_t rva) {
    if (!n || !w_uok(w, tab, (uint64_t)n * 12)) return 0;
    const uint32_t* t = (const uint32_t*)tab; uint32_t lo = 0, hi = n;
    while (lo < hi) {
        uint32_t m = lo + (hi - lo) / 2;
        if (rva < t[m * 3]) hi = m; else if (rva >= t[m * 3 + 1]) lo = m + 1; else return tab + (uint64_t)m * 12;
    }
    return 0;
}
static uint64_t f_RtlLookupFunctionEntry(struct w_proz* w, struct interrupt_frame* f) {
    uint64_t pc = P1; int mi = modul_von(w, pc);
    if (mi >= 0 && w->mod[mi].exc_rva) {
        uint64_t r = tab_suche(w, w->mod[mi].basis + w->mod[mi].exc_rva, w->mod[mi].exc_size / 12, (uint32_t)(pc - w->mod[mi].basis));
        if (r) { if (P2 && w_uok(w, P2, 8)) *(uint64_t*)P2 = w->mod[mi].basis; return r; }
    }
    for (int i = 0; i < w->ndyn; i++) {
        uint64_t b = w->dyn[i].basis;
        if (pc < b || pc - b > 0xFFFFFFFFull) continue;
        uint64_t r = tab_suche(w, w->dyn[i].tab, w->dyn[i].n, (uint32_t)(pc - b));
        if (r) { if (P2 && w_uok(w, P2, 8)) *(uint64_t*)P2 = b; return r; }
    }
    if (P2 && w_uok(w, P2, 8)) *(uint64_t*)P2 = 0;
    return 0;
}
static uint64_t f_RtlPcToFileHeader(struct w_proz* w, struct interrupt_frame* f) {
    int mi = modul_von(w, P1); uint64_t b = mi >= 0 ? w->mod[mi].basis : 0;
    if (P2 && w_uok(w, P2, 8)) *(uint64_t*)P2 = b;
    return b;
}
static uint64_t f_RtlAddFunctionTable(struct w_proz* w, struct interrupt_frame* f) {
    if (w->ndyn >= 128) return 0;
    w->dyn[w->ndyn].tab = P1; w->dyn[w->ndyn].n = (uint32_t)P2; w->dyn[w->ndyn].basis = P3; w->dyn[w->ndyn].ende = 0; w->dyn[w->ndyn].id = 0; w->ndyn++; return 1;
}
static uint64_t f_RtlDeleteFunctionTable(struct w_proz* w, struct interrupt_frame* f) {
    for (int i = 0; i < w->ndyn; i++) if (!w->dyn[i].id && w->dyn[i].tab == P1) { w->dyn[i] = w->dyn[--w->ndyn]; return 1; }
    return 0;
}
/* Wachsende Funktionstabellen (JIT-Code der .NET-Laufzeit und V8): RtlAddGrowableFunctionTable(&handle, tab, n, max, von, bis);
 * die Eintraege sind RVAs relativ zu "von" und stehen sortiert im Speicher des Programms, RtlGrowFunctionTable meldet neue Eintraege. */
static uint32_t wachs_id;
static uint64_t f_RtlAddGrowableFunctionTable(struct w_proz* w, struct interrupt_frame* f) {
    uint64_t von = P5, bis = P6;
    if (!P1 || !w_uok(w, P1, 8) || w->ndyn >= 128) return 0xC000009AULL;   /* STATUS_INSUFFICIENT_RESOURCES */
    int i = w->ndyn++; w->dyn[i].tab = P2; w->dyn[i].n = (uint32_t)P3; w->dyn[i].basis = von; w->dyn[i].ende = bis; w->dyn[i].id = ++wachs_id;
    *(uint64_t*)P1 = w->dyn[i].id; return 0;
}
static uint64_t f_RtlGrowFunctionTable(struct w_proz* w, struct interrupt_frame* f) {
    for (int i = 0; i < w->ndyn; i++) if (w->dyn[i].id && w->dyn[i].id == (uint32_t)P1) { w->dyn[i].n = (uint32_t)P2; break; }
    return 0;
}
static uint64_t f_RtlDeleteGrowableFunctionTable(struct w_proz* w, struct interrupt_frame* f) {
    for (int i = 0; i < w->ndyn; i++) if (w->dyn[i].id && w->dyn[i].id == (uint32_t)P1) { w->dyn[i] = w->dyn[--w->ndyn]; break; }
    return 0;
}
static uint64_t f_Eins(struct w_proz* w, struct interrupt_frame* f) { (void)w; (void)f; return 1; }
const struct w_api w_api_seh[] = {
    { "W95K_RtlLookupFunctionEntry", f_RtlLookupFunctionEntry, 0 }, A(RtlPcToFileHeader), A(RtlAddFunctionTable), { "W95K_RtlDeleteFunctionTable", f_RtlDeleteFunctionTable, 0 }, A(RtlAddGrowableFunctionTable), A(RtlGrowFunctionTable), A(RtlDeleteGrowableFunctionTable),
};
const int w_api_seh_n = (int)(sizeof w_api_seh / sizeof w_api_seh[0]);

/* ───── Hardware-Fehler -> Benutzer-Dispatcher ───── */
#define CTX_GROESSE 0x4D0
#define REC_GROESSE 0x98
int windows_ausnahme(struct interrupt_frame* f, int vec, uint64_t cr2) {
    struct task* t = task_current();
    if (!t || !t->win_proz || (f->cs & 3) != 3) return 0;
    struct w_proz* w = t->win_proz;
    uint32_t code = 0; uint64_t info[3] = { 0, 0, 0 }; int ninfo = 0; uint64_t adr = f->rip;
    switch (vec) {
    case 0: code = 0xC0000094; break;                    /* Division durch 0 */
    case 1: code = 0x80000004; break;                    /* Einzelschritt */
    case 3: code = 0x80000003; adr = f->rip - 1; break;  /* Haltepunkt */
    case 4: code = 0xC0000095; break;
    case 5: code = 0xC000008C; break;
    case 6: code = 0xC000001D; break;                    /* ungueltiger Befehl */
    case 7: code = 0xC000001D; break;
    case 13: {
        uint8_t b = 0; if (w_uok(w, f->rip, 1)) b = *(const uint8_t*)f->rip;
        if (b == 0xFA || b == 0xFB || b == 0xF4 || (b >= 0xE4 && b <= 0xE7) || (b >= 0xEC && b <= 0xEF) || (b >= 0x6C && b <= 0x6F)) code = 0xC0000096;   /* privilegierter Befehl */
        else if (b == 0xCC) { code = 0x80000003; }   /* int3 (Chromium CHECK/ImmediateCrash): IDT-Eintrag 3 ist nicht fuer Ring 3 offen -> #GP; wie Windows STATUS_BREAKPOINT */
        else { code = 0xC0000005; info[0] = 0; info[1] = ~0ULL; ninfo = 2; }
        break; }
    case 14: code = 0xC0000005; info[0] = (f->err_code & 0x10) ? 8 : (f->err_code & 2) ? 1 : 0; info[1] = cr2; ninfo = 2; break;
    case 16: case 19: code = 0xC000008E; break;
    case 17: code = 0x80000002; break;
    default: return 0;
    }
    uint64_t disp = w_helfer_export(w, "KiUserExceptionDispatcher");
    if (!disp) return 0;
    uint64_t sp = (f->rsp - 0x100) & ~0xFULL;
    uint64_t ctx = sp - CTX_GROESSE, rec = (ctx - 0xA0) & ~0xFULL, neu = rec - 0x28;   /* neu = Einsprung-rsp: [neu] = Ruecksprung (0), danach 0x20 Schattenraum, dann rec */
    /* Untergrenze des Stapels: Hauptthread oder der Thread, auf dessen Stapel rsp liegt (Thread-Stapel liegen in der Arena,
     * unterhalb des Hauptstapels - vorher galt fuer sie die Grenze des Hauptstapels und jede Ausnahme beendete den Thread) */
    uint64_t unten = w->stapel_unten;
    for (int i = 0; i < W_MAXTHR; i++) if (w->thr[i].benutzt && f->rsp > w->thr[i].stapel_lo && f->rsp <= w->thr[i].stapel_hi) { unten = w->thr[i].stapel_lo; break; }
    { /* Fasern (CreateFiber) haben eigene Stapel; SwitchToFiber traegt deren Grenzen ins TEB ein (StackBase +0x08, StackLimit +0x10) */
      uint64_t teb = w_teb_aktuell();
      if (teb && w_uok(w, teb + 0x08, 16)) { uint64_t sb = *(uint64_t*)(teb + 0x08), sl = *(uint64_t*)(teb + 0x10); if (sl < sb && f->rsp > sl && f->rsp <= sb) unten = sl; } }
    if (neu < unten + 0x1000 || !w_uok(w, neu, f->rsp - neu)) return 0;
    memset((void*)ctx, 0, CTX_GROESSE); memset((void*)rec, 0, REC_GROESSE);
    uint8_t* c = (uint8_t*)ctx;
    *(uint32_t*)(c + 0x30) = 0x100007;                   /* CONTEXT_CONTROL | INTEGER | SEGMENTS */
    *(uint32_t*)(c + 0x34) = 0x1F80;
    *(uint16_t*)(c + 0x38) = (uint16_t)f->cs; *(uint16_t*)(c + 0x42) = (uint16_t)f->ss; *(uint32_t*)(c + 0x44) = (uint32_t)f->rflags;
    uint64_t* r = (uint64_t*)(c + 0x78);
    r[0] = f->rax; r[1] = f->rcx; r[2] = f->rdx; r[3] = f->rbx; r[4] = f->rsp; r[5] = f->rbp; r[6] = f->rsi; r[7] = f->rdi;
    r[8] = f->r8; r[9] = f->r9; r[10] = f->r10; r[11] = f->r11; r[12] = f->r12; r[13] = f->r13; r[14] = f->r14; r[15] = f->r15;
    *(uint64_t*)(c + 0xF8) = f->rip;
    uint8_t* e = (uint8_t*)rec;
    *(uint32_t*)e = code; *(uint32_t*)(e + 4) = (code & 0x80000000u) && code != 0xC0000005 ? 0 : 0; *(uint64_t*)(e + 0x10) = adr;
    *(uint32_t*)(e + 0x18) = (uint32_t)ninfo; for (int i = 0; i < ninfo; i++) *(uint64_t*)(e + 0x20 + i * 8) = info[i];
    if (vec == 13 || vec == 14 || vec == 0 || vec == 6) *(uint32_t*)(e + 4) = 0;
    *(uint64_t*)neu = 0;
    f->rip = disp; f->rsp = neu; f->rcx = rec; f->rdx = ctx;
    f->rflags &= ~0x100ULL;                              /* TF aus */
    return 1;
}
