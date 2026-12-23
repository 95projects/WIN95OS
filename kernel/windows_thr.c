/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
/* Windows-Laufzeit: Threads und Synchronisation (siehe WINDOWS_STATUS.md)
 *
 * Jeder Windows-Thread ist eine eigene Kern-Task im SELBEN Adressraum (wie Linux-Threads); alle Aufrufe laufen unter der
 * grossen Kernel-Sperre, deshalb brauchen Heap und Tabellen keine eigenen Sperren. Wartende Threads schlafen auf dem Kanal "w"
 * (der Prozess) und pruefen ihre Bedingung nach jedem Wecken neu: jede Zustandsaenderung weckt alle (einfach und sicher). */
#include "windows_abi.h"
#include "task.h"
#include "timer.h"
#include "console.h"
#include "serial.h"
#include "string.h"
#include "smp_lock.h"
#include "heap.h"

#define PG 4096ULL
#define ERR_HANDLE 6
#define ERR_NOMEM 8
#define ERR_PARAM 87
#define ERR_TIMEOUT 1460
#define ERR_NOTOWNER 288
#define ERR_TOOMANY 298
#define INF 0xFFFFFFFFu
#define WAIT_TIMEOUT 0x102u
#define WAIT_FAILED 0xFFFFFFFFu

extern int elf_task_starten_pin;
extern int elf_start_geteilt;
extern void* elf_start_win;
extern uint64_t elf_start_gs;
extern int elf_task_starten(const char* name, const char* path, uint64_t entry, uint64_t user_stack, uint64_t* pml4, void* linux_proz);

void w_wecken(struct w_proz* w) { task_wecken(w); }

/* ───── Blockieren mit Bedingung ─────
 * bed() wird unter der Sperre aufgerufen und verbraucht bei Erfolg (z. B. Mutex nehmen); 1 = erfuellt. ms = INF: unbegrenzt. */
typedef int (*bed_fn)(struct w_proz*, void*);
static uint64_t g_tmr_hint;   /* naechster Faelligkeitszeitpunkt eines Timers (Ticks), den die Bedingung gemeldet hat */
static int blockieren(struct w_proz* w, uint32_t ms, bed_fn bed, void* arg) {
    if (bed(w, arg)) return 1;
    if (ms == 0) return 0;
    uint64_t t0 = timer_get_ticks(), tot = (uint64_t)(ms == INF ? 0 : (ms + 9) / 10 + 1);
    for (;;) {
        uint64_t lim = 0;
        if (ms != INF) { uint64_t used = timer_get_ticks() - t0; if (used >= tot) return bed(w, arg); lim = tot - used; }
        g_tmr_hint = 0; if (bed(w, arg)) return 1;
        if (g_tmr_hint && (!lim || g_tmr_hint < lim)) lim = g_tmr_hint + 1;
        task_warten_anmelden(w, lim);
        if (bed(w, arg)) { task_warten_abmelden(); return 1; }
        task_warten_schlafen();
    }
}
int w_blockieren(struct w_proz* w, uint32_t ms, int (*bed)(struct w_proz*, void*), void* arg) { return blockieren(w, ms, bed, arg); }
int w_warten(struct w_proz* w, const void* kanal, uint64_t ms_rest) { (void)w; task_warten_anmelden(kanal, ms_rest); return task_warten_schlafen(); }

static int ok(struct w_proz* w, uint64_t p, uint64_t n) { return w_uok(w, p, n); }

/* ───── Threads ───── */
static struct w_thr* eigener_thr(struct w_proz* w) {
    int id = task_current_id();
    for (int i = 0; i < W_MAXTHR; i++) if (w->thr[i].benutzt && !w->thr[i].fertig && w->thr[i].task_id == id) return &w->thr[i];
    return 0;
}
static int bed_nicht_angehalten(struct w_proz* w, void* a) { struct w_thr* t = a; (void)w; return t->susp <= 0; }
void w_thread_tor(struct w_proz* w) {
    struct w_thr* t = eigener_thr(w);
    if (t && t->susp > 0) blockieren(w, INF, bed_nicht_angehalten, t);
}

/* Interner Aufruf des Start-Codes eines Threads: TLS-Block anlegen, ggf. auf ResumeThread warten */
static uint64_t f_ThreadStart(struct w_proz* w, struct interrupt_frame* f) {
    (void)f;
    struct w_thr* t = eigener_thr(w);
    if (!t) return 0;
    t->tid = w_tid_aktuell();
    *(uint64_t*)(t->teb + 0x48) = t->tid;
    if (w->pe32 && t->teb32) { ((uint32_t*)t->teb32)[0x20 / 4] = (uint32_t)w->pid; ((uint32_t*)t->teb32)[0x24 / 4] = t->tid; }   /* ClientId im TEB32 */
    w_tls_block_neu(w, t->teb);
    if (t->susp > 0) blockieren(w, INF, bed_nicht_angehalten, t);
    return 0;
}

static int thread_anlegen(struct w_proz* w, uint64_t start, uint64_t param, uint64_t stapel, int angehalten, uint32_t* tid_aus) {
    int s = -1;
    for (int i = 0; i < W_MAXTHR; i++) if (!w->thr[i].benutzt) { s = i; break; }
    if (s < 0) for (int i = 0; i < W_MAXTHR; i++) if (w->thr[i].fertig) { s = i; break; }
    if (s >= 0 && w->thr[s].benutzt && w->thr[s].handle_idx >= 0) { w->h[w->thr[s].handle_idx].fd = -1; w->thr[s].handle_idx = -1; }   /* Endcode bleibt im Handle */
    if (s < 0) { w_fehler(w, ERR_TOOMANY); return -1; }
    struct w_thr* t = &w->thr[s];
    if (stapel < (256 << 10)) stapel = stapel ? (256 << 10) : (1 << 20);
    if (stapel > (64ULL << 20)) stapel = 64ULL << 20;
    stapel = (stapel + PG - 1) & ~(PG - 1);
    if (!t->benutzt || t->stapel_hi - t->stapel_lo < stapel) {
        if (t->benutzt) { w_seiten_frei(w, t->stapel_lo, t->stapel_hi - t->stapel_lo); }
        uint64_t a = w_varreserve(w, stapel + PG);
        uint64_t teb = t->benutzt ? t->teb : w_varreserve(w, 0x2000);
        if (!a || !teb) { w_fehler(w, ERR_NOMEM); return -1; }
        t->stapel_lo = a + PG; t->stapel_hi = a + PG + stapel; t->teb = teb;   /* unterste Seite bleibt als Schutzseite frei */
    }
    if (w_seite_abbilden(w, t->teb) || w_seite_abbilden(w, t->teb + PG)) { w_fehler(w, ERR_NOMEM); return -1; }
    if (w_seite_abbilden(w, t->stapel_hi - PG)) { w_fehler(w, ERR_NOMEM); return -1; }
    memset((void*)t->teb, 0, 0x2000);
    uint64_t* tb = (uint64_t*)t->teb;
    tb[1] = t->stapel_hi; tb[2] = t->stapel_lo; tb[6] = t->teb; tb[8] = (uint64_t)w->pid; tb[11] = t->teb + 0x1A00; tb[12] = w->peb;
    if (w->pe32) {   /* eigenes TEB32: vorher teilten alle Threads eines 32-Bit-Programms ein TEB (SEH-Kette, statisches TLS) -> Steam-Absturz */
        if (!t->teb32) t->teb32 = w_varreserve(w, PG);
        if (!t->teb32 || w_seite_abbilden(w, t->teb32)) { w_fehler(w, ERR_NOMEM); return -1; }
        uint32_t* tt = (uint32_t*)t->teb32; memset(tt, 0, PG);
        tt[0] = 0xFFFFFFFFu; tt[1] = (uint32_t)t->stapel_hi; tt[2] = (uint32_t)t->stapel_lo;   /* SEH-Ende, Stapel oben/unten */
        tt[0x18 / 4] = (uint32_t)t->teb32; tt[0x20 / 4] = 100; tt[0x24 / 4] = 101;            /* Self, Prozess-/Thread-Kennung wie im Haupt-TEB */
        tt[0x2C / 4] = (uint32_t)(t->teb32 + 0x600); tt[0x30 / 4] = (uint32_t)(w->teb32 + 0x800);   /* TLS-Feld, PEB32 */
    }
    uint64_t sp = t->stapel_hi - 0x110;   /* Start-rsp = sp - 8 */
    /* ueber die Seitentabellen des Programms schreiben: bei 32-Bit-Programmen liegt der Stapel unter 1 GB, dort zeigt die Kernel-Sicht
       in anderen Speicher als die Programmseite -> Startfunktion/Parameter kamen als 0 an (Steam: Sprung nach 0 im ersten Thread) */
    if (w->pe32) { uint32_t sv[3] = { 0, (uint32_t)start, (uint32_t)param }; w_wpoke(w, sp, sv, sizeof sv); }
    else { uint64_t sv[3] = { 0, start, param }; w_wpoke(w, sp, sv, sizeof sv); }
    t->benutzt = 1; t->fertig = 0; t->susp = angehalten ? 1 : 0; t->start = start; t->param = param; t->exitcode = 259; t->handle_idx = -1; if (t->fls) for (int q = 0; q < 128; q++) t->fls[q] = 0;
    if (angehalten) w->nsusp++;
    struct task* me = task_current();
    w->refs++;
    elf_start_win = w; elf_start_gs = t->teb; elf_start_geteilt = 1;
    elf_task_starten_pin = me->bevorzugter_kern >= 0 ? me->bevorzugter_kern : 0;   /* alle Threads auf demselben Kern (wie bei Linux-Threads) */
    int id = elf_task_starten("win-thread", w->exe_host, w->thread_thunk, sp, w->pml4, 0);
    elf_task_starten_pin = -9; elf_start_win = 0; elf_start_gs = 0; elf_start_geteilt = 0;
    if (id < 0) { w->refs--; t->benutzt = 0; if (angehalten) w->nsusp--; w_fehler(w, ERR_NOMEM); return -1; }
    t->task_id = id; t->tid = 1000 + (uint32_t)id;
    if (tid_aus) *tid_aus = t->tid;
    return s;
}

static uint64_t f_CreateThread(struct w_proz* w, struct interrupt_frame* f) {
    uint32_t tid = 0;
    int hi = w_h_neu(w, WH_THREAD);
    if (hi < 0) { w_fehler(w, ERR_NOMEM); return 0; }
    int s = thread_anlegen(w, P3, P4, P2, (int)((P5 & 4) != 0), &tid);
    if (s < 0) { w->h[hi].typ = WH_FREI; return 0; }
    w->h[hi].fd = s; w->thr[s].handle_idx = hi;
    if (P6 && ok(w, P6, 4)) *(uint32_t*)P6 = tid;
    return w_h_wert(hi);
}
static uint64_t f_beginthreadex(struct w_proz* w, struct interrupt_frame* f) {   /* (sicherheit, stapel, start, arg, flags, tid*) */
    uint32_t tid = 0;
    int hi = w_h_neu(w, WH_THREAD);
    if (hi < 0) return 0;
    int s = thread_anlegen(w, P3, P4, P2, (int)((P5 & 4) != 0), &tid);
    if (s < 0) { w->h[hi].typ = WH_FREI; return 0; }
    w->h[hi].fd = s; w->thr[s].handle_idx = hi;
    if (P6 && ok(w, P6, 4)) *(uint32_t*)P6 = tid;
    return w_h_wert(hi);
}
static uint64_t f_beginthread(struct w_proz* w, struct interrupt_frame* f) {   /* (start, stapel, arg) */
    uint32_t tid = 0;
    int hi = w_h_neu(w, WH_THREAD);
    if (hi < 0) return (uint64_t)-1;
    int s = thread_anlegen(w, P1, P3, P2, 0, &tid);
    if (s < 0) { w->h[hi].typ = WH_FREI; return (uint64_t)-1; }
    w->h[hi].fd = s; w->thr[s].handle_idx = hi;
    return w_h_wert(hi);
}

/* OpenThread(Zugriff, erben, Thread-Kennung): Handle auf einen laufenden Thread des eigenen Prozesses */
static uint64_t f_OpenThread(struct w_proz* w, struct interrupt_frame* f) {
    uint32_t tid = (uint32_t)P3; int slot = -2;
    if (tid == 1000u + (uint32_t)w->task_id) slot = -1;   /* Hauptthread */
    for (int i = 0; i < W_MAXTHR && slot == -2; i++) if (w->thr[i].benutzt && !w->thr[i].fertig && w->thr[i].tid == tid) slot = i;
    if (slot == -2) { w_fehler(w, 87); return 0; }
    int hi = w_h_neu(w, WH_THREAD); if (hi < 0) { w_fehler(w, 4); return 0; }
    w->h[hi].fd = slot;
    return w_h_wert(hi);
}
void w_ende_thread(struct w_proz* w, uint32_t code) {
    struct w_thr* t = eigener_thr(w);
    if (!t) { w_ende(w, (int)code); return; }
    t->fertig = 1; t->exitcode = code;
    /* alle Handles auf diesen Thread (auch per DuplicateHandle/OpenThread entstandene) werden signalisiert - vorher nur das
     * erste; wer auf eine Kopie wartete, wartete ewig (Steam beim Entpacken) */
    { int slot = (int)(t - w->thr);
      for (int i = 0; i < W_MAXH; i++) if (w->h[i].typ == WH_THREAD && (i == t->handle_idx || w->h[i].fd == slot)) { w->h[i].signal = 1; w->h[i].exitcode = code; } }
    task_wecken(w);
    task_exit();
}
static uint64_t f_ExitThread(struct w_proz* w, struct interrupt_frame* f) {
    if (w->task_id == task_current_id()) w_ende(w, (int)(uint32_t)P1);   /* Hauptthread: wie ExitProcess */
    w_ende_thread(w, (uint32_t)P1);
    return 0;
}
static uint64_t f_endthread(struct w_proz* w, struct interrupt_frame* f) { f->rcx = 0; return f_ExitThread(w, f); }

static struct w_thr* thr_von_handle(struct w_proz* w, uint64_t hd) {
    struct w_h* h = w_h_hol(w, hd);
    if (!h || h->typ != WH_THREAD || h->fd < 0 || h->fd >= W_MAXTHR) return 0;
    return &w->thr[h->fd];
}
/* Thread-Handle -> Task-Kennung und SuspendThread-Zaehler; auch der Hauptthread (fd -1) und GetCurrentThread() (-2) */
static int thr_task(struct w_proz* w, uint64_t hd, int** susp, struct w_thr** tp) {
    *tp = 0;
    if ((w->pe32 ? (uint64_t)(int64_t)(int32_t)hd : hd) == (uint64_t)-2) {
        struct w_thr* t = eigener_thr(w); *tp = t;
        if (t) { *susp = &t->susp; return t->task_id; }
        *susp = &w->haupt_susp; return w->task_id;
    }
    struct w_h* h = w_h_hol(w, hd);
    if (!h || h->typ != WH_THREAD) return -1;
    if (h->fd == -1) { *susp = &w->haupt_susp; return w->task_id; }
    if (h->fd < 0 || h->fd >= W_MAXTHR || !w->thr[h->fd].benutzt || w->thr[h->fd].fertig) return -1;
    *tp = &w->thr[h->fd]; *susp = &w->thr[h->fd].susp; return w->thr[h->fd].task_id;
}
/* Anhalten wirkt jetzt sofort ueber den Scheduler (task_anhalten), nicht erst beim naechsten Systemaufruf: die Go-Laufzeit
 * haelt Threads mitten in Rechenschleifen an, liest ihre Register (GetThreadContext) und lenkt sie um. */
static uint64_t f_ResumeThread(struct w_proz* w, struct interrupt_frame* f) {
    int* s; struct w_thr* t; int id = thr_task(w, P1, &s, &t);
    if (id < 0) { w_fehler(w, ERR_HANDLE); return 0xFFFFFFFFu; }
    int alt = *s;
    if (*s > 0) { (*s)--; if (*s == 0) { if (t) w->nsusp--; task_anhalten(id, 0); } task_wecken(w); }
    return (uint32_t)alt;
}
static uint64_t f_SuspendThread(struct w_proz* w, struct interrupt_frame* f) {
    int* s; struct w_thr* t; int id = thr_task(w, P1, &s, &t);
    if (id < 0) { w_fehler(w, ERR_HANDLE); return 0xFFFFFFFFu; }
    int alt = *s; (*s)++;
    if (alt == 0) { if (t) w->nsusp++; if (id != task_current_id()) task_anhalten(id, 1); }   /* sich selbst: beim naechsten Systemaufruf (Tor) */
    return (uint32_t)alt;
}

/* GetThreadContext/SetThreadContext: Register eines angehaltenen (oder im Kern wartenden) Threads aus dem obersten
 * Rahmen seines Kernstapels; Gleitkomma aus dem FXSAVE-Bereich der Task. CONTEXT in x64- (1232 Byte) und x86-Layout
 * (716 Byte). Der eigene Thread liefert seinen Stand beim Aufruf. */
static int kontext_ziel(struct w_proz* w, uint64_t hd, struct interrupt_frame** fr, struct task** tk) {
    int* s; struct w_thr* t; int id = thr_task(w, hd, &s, &t);
    if (id < 0) { w_fehler(w, ERR_HANDLE); return 0; }
    (void)t; (void)s;   /* nicht angehaltener Thread: Stand des letzten Kerneintritts (unter Windows ebenso unbestimmt) */
    struct interrupt_frame* r = task_benutzer_rahmen(id);
    if (!r) { w_fehler(w, 31); return 0; }   /* ERROR_GEN_FAILURE */
    *fr = r; *tk = task_get_by_index(id);
    return 1;
}
static uint64_t f_GetThreadContext(struct w_proz* w, struct interrupt_frame* f) {
    struct interrupt_frame* r; struct task* tk;
    if (!kontext_ziel(w, P1, &r, &tk)) return 0;
    uint64_t c = P2;
    if (w->pe32) {
        if (!ok(w, c, 716)) { w_fehler(w, 998); return 0; }
        uint32_t fl = *(uint32_t*)c; uint8_t* b = (uint8_t*)c;
        if (fl & 1) { *(uint32_t*)(b + 0xB4) = (uint32_t)r->rbp; *(uint32_t*)(b + 0xB8) = (uint32_t)r->rip; *(uint32_t*)(b + 0xBC) = (uint32_t)r->cs;
                      *(uint32_t*)(b + 0xC0) = (uint32_t)r->rflags; *(uint32_t*)(b + 0xC4) = (uint32_t)r->rsp; *(uint32_t*)(b + 0xC8) = (uint32_t)r->ss; }
        if (fl & 2) { *(uint32_t*)(b + 0x9C) = (uint32_t)r->rdi; *(uint32_t*)(b + 0xA0) = (uint32_t)r->rsi; *(uint32_t*)(b + 0xA4) = (uint32_t)r->rbx;
                      *(uint32_t*)(b + 0xA8) = (uint32_t)r->rdx; *(uint32_t*)(b + 0xAC) = (uint32_t)r->rcx; *(uint32_t*)(b + 0xB0) = (uint32_t)r->rax; }
        if (fl & 4) { *(uint32_t*)(b + 0x8C) = 0; *(uint32_t*)(b + 0x90) = 0x53; *(uint32_t*)(b + 0x94) = (uint32_t)r->ss; *(uint32_t*)(b + 0x98) = (uint32_t)r->ss; }
        if ((fl & 0x20) && tk) memcpy(b + 0xCC, tk->fpu, 512);   /* CONTEXT_EXTENDED_REGISTERS: FXSAVE */
        if ((fl & 0x10)) memset(b + 4, 0, 24);                   /* Debugregister: keine */
        return 1;
    }
    if (!ok(w, c, 1232)) { w_fehler(w, 998); return 0; }
    uint8_t* b = (uint8_t*)c; uint32_t fl = *(uint32_t*)(b + 0x30);
    if (fl & 1) { *(uint16_t*)(b + 0x38) = (uint16_t)r->cs; *(uint16_t*)(b + 0x42) = (uint16_t)r->ss; *(uint32_t*)(b + 0x44) = (uint32_t)r->rflags;
                  *(uint64_t*)(b + 0x98) = r->rsp; *(uint64_t*)(b + 0xF8) = r->rip; }
    if (fl & 2) { uint64_t* g = (uint64_t*)(b + 0x78);
                  g[0] = r->rax; g[1] = r->rcx; g[2] = r->rdx; g[3] = r->rbx; g[5] = r->rbp; g[6] = r->rsi; g[7] = r->rdi;
                  g[8] = r->r8; g[9] = r->r9; g[10] = r->r10; g[11] = r->r11; g[12] = r->r12; g[13] = r->r13; g[14] = r->r14; g[15] = r->r15; }
    if (fl & 4) { *(uint16_t*)(b + 0x3A) = (uint16_t)r->ss; *(uint16_t*)(b + 0x3C) = (uint16_t)r->ss; *(uint16_t*)(b + 0x3E) = 0x53; *(uint16_t*)(b + 0x40) = 0x2B; }
    if ((fl & 8) && tk) { memcpy(b + 0x100, tk->fpu, 512); *(uint32_t*)(b + 0x34) = *(uint32_t*)(tk->fpu + 24); }
    if (fl & 0x10) memset(b + 0x48, 0, 48);
    return 1;
}
static uint64_t f_SetThreadContext(struct w_proz* w, struct interrupt_frame* f) {
    struct interrupt_frame* r; struct task* tk;
    if (!kontext_ziel(w, P1, &r, &tk)) return 0;
    uint64_t c = P2;
    const uint64_t RF_ERLAUBT = 0xCD5;   /* CF PF AF ZF SF TF DF OF - IF und IOPL bleiben beim Kern */
    if (w->pe32) {
        if (!ok(w, c, 716)) { w_fehler(w, 998); return 0; }
        uint32_t fl = *(uint32_t*)c; uint8_t* b = (uint8_t*)c;
        if (fl & 1) { r->rbp = *(uint32_t*)(b + 0xB4); r->rip = *(uint32_t*)(b + 0xB8); r->rsp = *(uint32_t*)(b + 0xC4);
                      r->rflags = (r->rflags & ~RF_ERLAUBT) | (*(uint32_t*)(b + 0xC0) & RF_ERLAUBT); }
        if (fl & 2) { r->rdi = *(uint32_t*)(b + 0x9C); r->rsi = *(uint32_t*)(b + 0xA0); r->rbx = *(uint32_t*)(b + 0xA4);
                      r->rdx = *(uint32_t*)(b + 0xA8); r->rcx = *(uint32_t*)(b + 0xAC); r->rax = *(uint32_t*)(b + 0xB0); }
        if ((fl & 0x20) && tk) { memcpy(tk->fpu, b + 0xCC, 512); *(uint32_t*)(tk->fpu + 24) &= 0xFFFF; }
        return 1;
    }
    if (!ok(w, c, 1232)) { w_fehler(w, 998); return 0; }
    uint8_t* b = (uint8_t*)c; uint32_t fl = *(uint32_t*)(b + 0x30);
    if (fl & 1) { r->rsp = *(uint64_t*)(b + 0x98); r->rip = *(uint64_t*)(b + 0xF8);
                  r->rflags = (r->rflags & ~RF_ERLAUBT) | (*(uint32_t*)(b + 0x44) & RF_ERLAUBT); }
    if (fl & 2) { const uint64_t* g = (const uint64_t*)(b + 0x78);
                  r->rax = g[0]; r->rcx = g[1]; r->rdx = g[2]; r->rbx = g[3]; r->rbp = g[5]; r->rsi = g[6]; r->rdi = g[7];
                  r->r8 = g[8]; r->r9 = g[9]; r->r10 = g[10]; r->r11 = g[11]; r->r12 = g[12]; r->r13 = g[13]; r->r14 = g[14]; r->r15 = g[15]; }
    if ((fl & 8) && tk) { memcpy(tk->fpu, b + 0x100, 512); *(uint32_t*)(tk->fpu + 24) &= 0xFFFF; }
    return 1;
}
static uint64_t f_GetExitCodeThread(struct w_proz* w, struct interrupt_frame* f) {
    struct w_h* h = w_h_hol(w, P1);
    if (!h || h->typ != WH_THREAD || !ok(w, P2, 4)) { w_fehler(w, ERR_HANDLE); return 0; }
    *(uint32_t*)P2 = h->signal ? h->exitcode : 259;
    return 1;
}
static uint64_t f_TerminateThread(struct w_proz* w, struct interrupt_frame* f) {
    struct w_thr* t = thr_von_handle(w, P1);
    if (!t) { w_fehler(w, ERR_HANDLE); return 0; }
    if (!t->fertig) {
        int id = t->task_id;
        t->fertig = 1; t->exitcode = (uint32_t)P2;
        if (t->handle_idx >= 0) { w->h[t->handle_idx].signal = 1; w->h[t->handle_idx].exitcode = (uint32_t)P2; }
        task_kill(id);
        task_wecken(w);
    }
    return 1;
}
static uint64_t f_GetThreadId(struct w_proz* w, struct interrupt_frame* f) { struct w_thr* t = thr_von_handle(w, P1); return t ? t->tid : w_tid_aktuell(); }
static uint64_t f_Nop0(struct w_proz* w, struct interrupt_frame* f) { (void)w; (void)f; return 0; }
static uint64_t f_Nop1(struct w_proz* w, struct interrupt_frame* f) { (void)w; (void)f; return 1; }
static uint64_t f_GetThreadPriority(struct w_proz* w, struct interrupt_frame* f) { (void)w; (void)f; return 0; }

/* ───── Ereignisse, Mutex, Semaphor ─────
 * Ereignisse liegen prozessuebergreifend in ev_tab (Referenzzaehler); das Handle haelt die Nummer in zaehler. Benannte
 * Ereignisse ("Global\\"/"Local\\" werden ignoriert) findet CreateEvent/OpenEvent ueber den Namen. Setzen weckt alle
 * Windows-Prozesse, weil Wartende in einem anderen Prozess sein koennen (vererbte/benannte Ereignisse). */
#define W_MAXEV 2048
static struct { int refs, signal, manuell; char name[64]; } ev_tab[W_MAXEV];
static int ev_ok(struct w_h* h) { return h->typ == WH_EREIGNIS && h->zaehler >= 0 && h->zaehler < W_MAXEV && ev_tab[h->zaehler].refs > 0; }
int w_ev_signal(struct w_h* h) { return ev_ok(h) && ev_tab[h->zaehler].signal; }
void w_ev_setzen(struct w_h* h, int an) { if (!ev_ok(h)) return; ev_tab[h->zaehler].signal = an; if (an) w_alle_wecken(); }
void w_ev_dup(struct w_h* h) { if (ev_ok(h)) ev_tab[h->zaehler].refs++; }
void w_ev_los(struct w_h* h) { if (ev_ok(h) && --ev_tab[h->zaehler].refs <= 0) memset(&ev_tab[h->zaehler], 0, sizeof ev_tab[0]); }
static const char* ev_kurzname(const char* n) {
    if (!memcmp(n, "Global\\", 7)) return n + 7;
    if (!memcmp(n, "Local\\", 6)) return n + 6;
    return n;
}
static int ev_suchen(const char* n) { for (int i = 0; i < W_MAXEV; i++) if (ev_tab[i].refs > 0 && ev_tab[i].name[0] && w_gleich_i(ev_tab[i].name, n)) return i; return -1; }
/* name: 0 = unbenannt; manuell/an: Startwerte. Rueckgabe: Handle oder 0 */
static uint64_t ev_anlegen(struct w_proz* w, const char* name, int manuell, int an, uint64_t sa) {
    int i = w_h_neu(w, WH_EREIGNIS); if (i < 0) { w_fehler(w, 4); return 0; }
    int e = name && name[0] ? ev_suchen(ev_kurzname(name)) : -1;
    if (e >= 0) { ev_tab[e].refs++; w->h[i].zaehler = e; w->h[i].erben = w_sa_erben(w, sa); w_fehler(w, 183); return w_h_wert(i); }   /* ERROR_ALREADY_EXISTS */
    for (int k = 0; k < W_MAXEV; k++) if (ev_tab[k].refs <= 0) { e = k; break; }
    if (e < 0) { w->h[i].typ = WH_FREI; w_fehler(w, 8); return 0; }
    memset(&ev_tab[e], 0, sizeof ev_tab[0]); ev_tab[e].refs = 1; ev_tab[e].manuell = manuell; ev_tab[e].signal = an;
    if (name && name[0]) w_kopie(ev_tab[e].name, sizeof ev_tab[e].name, ev_kurzname(name));
    w->h[i].zaehler = e; w->h[i].erben = w_sa_erben(w, sa);
    w_fehler(w, 0); return w_h_wert(i);
}
static int ev_name(struct w_proz* w, uint64_t p, int wide, char* n, int max) { n[0] = 0; if (!p) return 0; return (wide ? w_wstr(w, p, n, max) : w_str(w, p, n, max)) < 0 ? -1 : 0; }
static uint64_t ev_create(struct w_proz* w, struct interrupt_frame* f, int wide) {   /* (attr, manuell, an, name) */
    char n[80]; if (ev_name(w, P4, wide, n, sizeof n) < 0) { w_fehler(w, ERR_PARAM); return 0; }
    return ev_anlegen(w, n, (uint32_t)P2 != 0, (uint32_t)P3 != 0, P1);
}
static uint64_t ev_create_ex(struct w_proz* w, struct interrupt_frame* f, int wide) {   /* (attr, name, flags, access): flags 1 = manuell, 2 = anfangs gesetzt */
    char n[80]; if (ev_name(w, P2, wide, n, sizeof n) < 0) { w_fehler(w, ERR_PARAM); return 0; }
    return ev_anlegen(w, n, (P3 & 1) != 0, (P3 & 2) != 0, P1);
}
static uint64_t ev_open(struct w_proz* w, struct interrupt_frame* f, int wide) {   /* (access, inherit, name) */
    char n[80]; if (!P3 || ev_name(w, P3, wide, n, sizeof n) < 0 || !n[0]) { w_fehler(w, ERR_PARAM); return 0; }
    int e = ev_suchen(ev_kurzname(n)); if (e < 0) { w_fehler(w, 2); return 0; }   /* ERROR_FILE_NOT_FOUND */
    int i = w_h_neu(w, WH_EREIGNIS); if (i < 0) { w_fehler(w, 4); return 0; }
    ev_tab[e].refs++; w->h[i].zaehler = e; w->h[i].erben = (uint32_t)P2 != 0; w_fehler(w, 0); return w_h_wert(i);
}
/* Speicher-Ereignis (.NET-GC): nie gesetzt = nie wenig Speicher; Abfrage liefert FALSE */
static uint64_t f_CreateMemoryResourceNotification(struct w_proz* w, struct interrupt_frame* f) { return ev_anlegen(w, "", 1, 0, 0); }
static uint64_t f_QueryMemoryResourceNotification(struct w_proz* w, struct interrupt_frame* f) { if (P2 && w_uok(w, P2, 4)) *(uint32_t*)P2 = 0; return 1; }
static uint64_t f_CreateEventA(struct w_proz* w, struct interrupt_frame* f) { return ev_create(w, f, 0); }
static uint64_t f_CreateEventW(struct w_proz* w, struct interrupt_frame* f) { return ev_create(w, f, 1); }
static uint64_t f_CreateEventExA(struct w_proz* w, struct interrupt_frame* f) { return ev_create_ex(w, f, 0); }
static uint64_t f_CreateEventExW(struct w_proz* w, struct interrupt_frame* f) { return ev_create_ex(w, f, 1); }
static uint64_t f_OpenEventA(struct w_proz* w, struct interrupt_frame* f) { return ev_open(w, f, 0); }
static uint64_t f_OpenEventW(struct w_proz* w, struct interrupt_frame* f) { return ev_open(w, f, 1); }
void w_ereignis_setzen(struct w_proz* w, uint64_t hv) { struct w_h* h = w_h_hol(w, hv); if (h && h->typ == WH_EREIGNIS) w_ev_setzen(h, 1); }   /* OVERLAPPED-Ereignisse (windows_sock.c) */
static uint64_t f_SetEvent(struct w_proz* w, struct interrupt_frame* f) { struct w_h* h = w_h_hol(w, P1); if (!h || !ev_ok(h)) { w_fehler(w, ERR_HANDLE); return 0; } w_ev_setzen(h, 1); return 1; }
static uint64_t f_ResetEvent(struct w_proz* w, struct interrupt_frame* f) { struct w_h* h = w_h_hol(w, P1); if (!h || !ev_ok(h)) { w_fehler(w, ERR_HANDLE); return 0; } w_ev_setzen(h, 0); return 1; }
static uint64_t f_PulseEvent(struct w_proz* w, struct interrupt_frame* f) { struct w_h* h = w_h_hol(w, P1); if (!h || !ev_ok(h)) return 0; w_ev_setzen(h, 1); task_yield(); w_ev_setzen(h, 0); return 1; }
static uint64_t f_CreateMutexA(struct w_proz* w, struct interrupt_frame* f) {   /* (attr, initialOwner, name) */
    int i = w_h_neu(w, WH_MUTEX); if (i < 0) { w_fehler(w, 4); return 0; }
    if (P2) { w->h[i].zaehler = 1; w->h[i].besitzer = w_tid_aktuell(); }
    w_fehler(w, 0); return w_h_wert(i);
}
static uint64_t f_ReleaseMutex(struct w_proz* w, struct interrupt_frame* f) {
    struct w_h* h = w_h_hol(w, P1);
    if (!h || h->typ != WH_MUTEX) { w_fehler(w, ERR_HANDLE); return 0; }
    if (h->zaehler <= 0 || h->besitzer != w_tid_aktuell()) { w_fehler(w, ERR_NOTOWNER); return 0; }
    if (--h->zaehler == 0) { h->besitzer = 0; task_wecken(w); }
    return 1;
}
static uint64_t f_CreateSemaphoreA(struct w_proz* w, struct interrupt_frame* f) {   /* (attr, start, max, name) */
    if ((int32_t)P3 <= 0 || (int32_t)P2 < 0 || (int32_t)P2 > (int32_t)P3) { w_fehler(w, ERR_PARAM); return 0; }
    int i = w_h_neu(w, WH_SEM); if (i < 0) { w_fehler(w, 4); return 0; }
    w->h[i].zaehler = (int)P2; w->h[i].maximum = (int)P3; w_fehler(w, 0); return w_h_wert(i);
}
static uint64_t f_ReleaseSemaphore(struct w_proz* w, struct interrupt_frame* f) {   /* (h, anzahl, *vorher) */
    struct w_h* h = w_h_hol(w, P1);
    if (!h || h->typ != WH_SEM) { w_fehler(w, ERR_HANDLE); return 0; }
    int n = (int)P2;
    if (n <= 0 || h->zaehler + n > h->maximum) { w_fehler(w, 298); return 0; }
    if (P3 && ok(w, P3, 4)) *(int32_t*)P3 = h->zaehler;
    h->zaehler += n; task_wecken(w);
    return 1;
}

/* Warten */
static int obj_bereit(struct w_h* h, uint32_t tid, int verbrauchen) {
    switch (h->typ) {
    case WH_EREIGNIS: if (!w_ev_signal(h)) return 0; if (verbrauchen && !ev_tab[h->zaehler].manuell) ev_tab[h->zaehler].signal = 0; return 1;
    case WH_TIMER: {
        uint64_t due = ((uint64_t)h->exitcode << 32) | h->besitzer, jetzt = timer_get_ticks();
        if (due && jetzt >= due) { h->signal = 1; if (h->maximum > 0) { due += (uint64_t)h->maximum; if (due <= jetzt) due = jetzt + (uint64_t)h->maximum; } else due = 0; h->besitzer = (uint32_t)due; h->exitcode = (uint32_t)(due >> 32); }
        if (!h->signal) { if (due) { uint64_t r = due - jetzt; if (!g_tmr_hint || r < g_tmr_hint) g_tmr_hint = r; } return 0; }
        if (verbrauchen && !h->manuell) h->signal = 0;
        return 1; }
    case WH_THREAD: return h->signal;
    case WH_PROC: return w_proc_fertig(h);
    case WH_MUTEX: if (h->zaehler == 0 || h->besitzer == tid) { if (verbrauchen) { h->zaehler++; h->besitzer = tid; } return 1; } return 0;
    case WH_SEM: if (h->zaehler > 0) { if (verbrauchen) h->zaehler--; return 1; } return 0;
    default: return 1;
    }
}
/* ───── Zeigergrosse Werte (SRWLOCK, CONDITION_VARIABLE, INIT_ONCE): x64 8 Byte, x86 4 Byte ───── */
#define ZG(w) ((w)->pe32 ? 4u : 8u)
static uint64_t zl(struct w_proz* w, uint64_t a) { return w->pe32 ? *(uint32_t*)a : *(uint64_t*)a; }
static void zs(struct w_proz* w, uint64_t a, uint64_t v) { if (w->pe32) *(uint32_t*)a = (uint32_t)v; else *(uint64_t*)a = v; }
struct warte_arg { int n; uint64_t hd[64]; int alle; int ergebnis; int verlassen; };
static int bed_warten(struct w_proz* w, void* a) {
    struct warte_arg* wa = a; uint32_t tid = w_tid_aktuell();
    if (w_sock_ereignisse(w) && (!g_tmr_hint || g_tmr_hint > 2)) g_tmr_hint = 2;   /* beobachtete Sockets: FD_*-Bedingungen pruefen, in 20 ms erneut */
    if (wa->alle) {
        for (int i = 0; i < wa->n; i++) { struct w_h* h = w_h_hol(w, wa->hd[i]); if (h && !obj_bereit(h, tid, 0)) return 0; }
        for (int i = 0; i < wa->n; i++) { struct w_h* h = w_h_hol(w, wa->hd[i]); if (h) obj_bereit(h, tid, 1); }
        wa->ergebnis = 0; return 1;
    }
    for (int i = 0; i < wa->n; i++) {
        struct w_h* h = w_h_hol(w, wa->hd[i]);
        if (h && obj_bereit(h, tid, 1)) { wa->ergebnis = i; return 1; }
    }
    return 0;
}
/* Fuer MsgWaitForMultipleObjects (windows_gui.c): ist eines der Handles bereit (oder alle)? -1 = nein, sonst Index (verbraucht) */
int w_handles_bereit(struct w_proz* w, int n, const uint64_t* hd, int alle) {
    struct warte_arg wa; if (n < 0) n = 0; if (n > 64) n = 64; wa.n = n; wa.alle = alle; wa.ergebnis = 0;
    for (int i = 0; i < n; i++) wa.hd[i] = hd[i];
    if (!n) return -1;
    return bed_warten(w, &wa) ? wa.ergebnis : -1;
}
static uint64_t warten_core(struct w_proz* w, struct warte_arg* wa, uint32_t ms) {
    for (int i = 0; i < wa->n; i++) {
        struct w_h* h = w_h_hol(w, wa->hd[i]);
        if (!h) { if (wa->hd[i] == (uint64_t)-1 || wa->hd[i] == (uint64_t)-2) continue; w_fehler(w, ERR_HANDLE); return WAIT_FAILED; }
    }
    if (blockieren(w, ms, bed_warten, wa)) return (uint64_t)wa->ergebnis;
    return WAIT_TIMEOUT;
}
static uint64_t f_WaitForSingleObject(struct w_proz* w, struct interrupt_frame* f) {
    struct warte_arg wa; wa.n = 1; wa.hd[0] = P1; wa.alle = 0; wa.ergebnis = 0;
    if (P1 == (uint64_t)-2 || w_eigener_proz(w, P1)) return WAIT_TIMEOUT;   /* eigener Thread/Prozess: nie signalisiert */
    return warten_core(w, &wa, (uint32_t)P2);
}
static uint64_t f_WaitForMultipleObjects(struct w_proz* w, struct interrupt_frame* f) {   /* (n, handles*, alle, ms) */
    uint32_t n = (uint32_t)P1;
    if (n == 0 || n > 64 || !ok(w, P2, (uint64_t)n * ZG(w))) { w_fehler(w, ERR_PARAM); return WAIT_FAILED; }
    struct warte_arg wa; wa.n = (int)n; wa.alle = (int)(P3 != 0); wa.ergebnis = 0;
    for (uint32_t i = 0; i < n; i++) wa.hd[i] = w->pe32 ? (uint64_t)(int64_t)((int32_t*)P2)[i] : ((uint64_t*)P2)[i];
    return warten_core(w, &wa, (uint32_t)P4);
}
/* ole32: Wartefunktion fuer COM-Threads (ohne Nachrichtenpumpe); (flags, ms, n, handles*, *index) -> HRESULT */
static uint64_t f_CoWaitForMultipleHandles(struct w_proz* w, struct interrupt_frame* f) {
    uint32_t n = (uint32_t)P3;
    if (n == 0 || n > 64 || !ok(w, P4, (uint64_t)n * ZG(w))) return 0x80070057u;
    struct warte_arg wa; wa.n = (int)n; wa.alle = 0; wa.ergebnis = 0;
    for (uint32_t i = 0; i < n; i++) wa.hd[i] = w->pe32 ? (uint64_t)(int64_t)((int32_t*)P4)[i] : ((uint64_t*)P4)[i];
    uint64_t r = warten_core(w, &wa, (uint32_t)P2);
    if (r == WAIT_TIMEOUT) return 0x8001011Fu;   /* RPC_S_CALLPENDING */
    if (r >= 0x80u) return 0x80004005u;
    if (P5 && ok(w, P5, 4)) *(uint32_t*)P5 = (uint32_t)r;
    return 0;
}
static uint64_t f_CoGetApartmentType(struct w_proz* w, struct interrupt_frame* f) {   /* (*APTTYPE, *Qualifier): gemeinsamer Apartment (MTA) */
    if (P1 && ok(w, P1, 4)) *(uint32_t*)P1 = 1;
    if (P2 && ok(w, P2, 4)) *(uint32_t*)P2 = 0;
    return 0;
}
static uint64_t f_SignalObjectAndWait(struct w_proz* w, struct interrupt_frame* f) {
    struct w_h* h = w_h_hol(w, P1);
    if (h) { if (h->typ == WH_EREIGNIS) w_ev_setzen(h, 1); else if (h->typ == WH_SEM && h->zaehler < h->maximum) h->zaehler++; else if (h->typ == WH_MUTEX && h->zaehler > 0 && --h->zaehler == 0) h->besitzer = 0; task_wecken(w); }
    struct warte_arg wa; wa.n = 1; wa.hd[0] = P2; wa.alle = 0; wa.ergebnis = 0;
    return warten_core(w, &wa, (uint32_t)P3);
}

/* ───── Kritische Abschnitte ─────
   RTL_CRITICAL_SECTION x64 (40 Byte): Zaehler @8, Rekursion @12, Besitzer @16 (8 Byte)
   RTL_CRITICAL_SECTION x86 (24 Byte): Zaehler @4, Rekursion @8,  Besitzer @12 (4 Byte)
   Nicht verwechseln: 32-Bit-Programme legen die naechste Variable direkt hinter die 24 Byte. */
#define CS_GR(w)  ((w)->pe32 ? 24 : 40)
#define CS_LZ(w)  ((w)->pe32 ? 4 : 8)
#define CS_REK(w) ((w)->pe32 ? 8 : 12)
#define CS_BES(w) ((w)->pe32 ? 12 : 16)
static uint64_t cs_bes_lesen(struct w_proz* w, uint64_t cs) { return w->pe32 ? *(uint32_t*)(cs + 12) : *(uint64_t*)(cs + 16); }
static void cs_bes_setzen(struct w_proz* w, uint64_t cs, uint64_t v) { if (w->pe32) *(uint32_t*)(cs + 12) = (uint32_t)v; else *(uint64_t*)(cs + 16) = v; }
static uint64_t f_InitializeCriticalSection(struct w_proz* w, struct interrupt_frame* f) {
    if (!ok(w, P1, CS_GR(w))) return 0;
    memset((void*)P1, 0, CS_GR(w)); *(int32_t*)(P1 + CS_LZ(w)) = -1;
    return 1;
}
static int bed_cs(struct w_proz* w, void* a) {
    uint64_t cs = (uint64_t)a; uint64_t tid = w_tid_aktuell();
    uint64_t bes = cs_bes_lesen(w, cs);
    if (bes == 0 || bes == tid) { cs_bes_setzen(w, cs, tid); (*(int32_t*)(cs + CS_REK(w)))++; (*(int32_t*)(cs + CS_LZ(w)))++; return 1; }
    return 0;
}
static uint64_t f_EnterCriticalSection(struct w_proz* w, struct interrupt_frame* f) {
    if (!ok(w, P1, CS_GR(w))) return 0;
    blockieren(w, INF, bed_cs, (void*)P1);
    return 0;
}
static uint64_t f_TryEnterCriticalSection(struct w_proz* w, struct interrupt_frame* f) { if (!ok(w, P1, CS_GR(w))) return 0; return (uint64_t)bed_cs(w, (void*)P1); }
static uint64_t f_LeaveCriticalSection(struct w_proz* w, struct interrupt_frame* f) {
    if (!ok(w, P1, CS_GR(w))) return 0;
    uint64_t cs = P1;
    int32_t* rec = (int32_t*)(cs + CS_REK(w));
    if (*rec > 0 && --*rec == 0) { cs_bes_setzen(w, cs, 0); task_wecken(w); }
    if (*(int32_t*)(cs + CS_LZ(w)) >= 0) (*(int32_t*)(cs + CS_LZ(w)))--;
    return 0;
}


/* ───── Schmale Lese-/Schreibsperren (oberstes Bit = exklusiv, unten = Leser) ───── */
#define SRW_EX(w) ((w)->pe32 ? (1ULL << 31) : (1ULL << 63))
static int bed_srw_ex(struct w_proz* w, void* a) { uint64_t s = (uint64_t)a; if (zl(w, s) == 0) { zs(w, s, SRW_EX(w)); return 1; } return 0; }
static int bed_srw_sh(struct w_proz* w, void* a) { uint64_t s = (uint64_t)a; uint64_t v = zl(w, s); if (!(v & SRW_EX(w))) { zs(w, s, v + 1); return 1; } return 0; }
static uint64_t f_InitializeSRWLock(struct w_proz* w, struct interrupt_frame* f) { if (ok(w, P1, ZG(w))) zs(w, P1, 0); return 0; }
static uint64_t f_AcquireSRWLockExclusive(struct w_proz* w, struct interrupt_frame* f) { if (ok(w, P1, ZG(w))) blockieren(w, INF, bed_srw_ex, (void*)P1); return 0; }
static uint64_t f_AcquireSRWLockShared(struct w_proz* w, struct interrupt_frame* f) { if (ok(w, P1, ZG(w))) blockieren(w, INF, bed_srw_sh, (void*)P1); return 0; }
static uint64_t f_TryAcquireSRWLockExclusive(struct w_proz* w, struct interrupt_frame* f) { return ok(w, P1, ZG(w)) ? (uint64_t)bed_srw_ex(w, (void*)P1) : 0; }
static uint64_t f_TryAcquireSRWLockShared(struct w_proz* w, struct interrupt_frame* f) { return ok(w, P1, ZG(w)) ? (uint64_t)bed_srw_sh(w, (void*)P1) : 0; }
static uint64_t f_ReleaseSRWLockExclusive(struct w_proz* w, struct interrupt_frame* f) { if (ok(w, P1, ZG(w))) { zs(w, P1, 0); task_wecken(w); } return 0; }
static uint64_t f_ReleaseSRWLockShared(struct w_proz* w, struct interrupt_frame* f) { if (ok(w, P1, ZG(w))) { uint64_t v = zl(w, P1); if ((v & ~SRW_EX(w)) > 0) zs(w, P1, v - 1); task_wecken(w); } return 0; }

/* ───── Bedingungsvariablen (zeigergross: Folgenzaehler) ───── */
struct cv_arg { uint64_t cv; uint64_t folge; };
static int bed_cv(struct w_proz* w, void* a) { struct cv_arg* c = a; return zl(w, c->cv) != c->folge; }
static uint64_t f_InitializeConditionVariable(struct w_proz* w, struct interrupt_frame* f) { if (ok(w, P1, ZG(w))) zs(w, P1, 0); return 0; }
static uint64_t f_WakeConditionVariable(struct w_proz* w, struct interrupt_frame* f) { if (ok(w, P1, ZG(w))) { zs(w, P1, zl(w, P1) + 1); task_wecken(w); } return 0; }
static uint64_t f_SleepConditionVariableCS(struct w_proz* w, struct interrupt_frame* f) {   /* (cv, cs, ms) */
    if (!ok(w, P1, ZG(w)) || !ok(w, P2, CS_GR(w))) { w_fehler(w, ERR_PARAM); return 0; }
    struct cv_arg c = { P1, zl(w, P1) };
    uint64_t cs = P2; int32_t rec = *(int32_t*)(cs + CS_REK(w)), lz = *(int32_t*)(cs + CS_LZ(w));
    *(int32_t*)(cs + CS_REK(w)) = 0; cs_bes_setzen(w, cs, 0); task_wecken(w);
    int erg = blockieren(w, (uint32_t)P3, bed_cv, &c);
    uint64_t tid = w_tid_aktuell();
    for (;;) {   /* Sperre zurueckholen */
        if (cs_bes_lesen(w, cs) == 0) { cs_bes_setzen(w, cs, tid); *(int32_t*)(cs + CS_REK(w)) = rec; *(int32_t*)(cs + CS_LZ(w)) = lz; break; }
        task_warten_anmelden(w, 0);
        if (cs_bes_lesen(w, cs) == 0) { task_warten_abmelden(); continue; }
        task_warten_schlafen();
    }
    if (!erg) { w_fehler(w, ERR_TIMEOUT); return 0; }
    return 1;
}
static uint64_t f_SleepConditionVariableSRW(struct w_proz* w, struct interrupt_frame* f) {   /* (cv, srw, ms, flags) */
    if (!ok(w, P1, ZG(w)) || !ok(w, P2, ZG(w))) { w_fehler(w, ERR_PARAM); return 0; }
    struct cv_arg c = { P1, zl(w, P1) };
    uint64_t s = P2; int geteilt = (P4 & 1) != 0;
    if (geteilt) { uint64_t v = zl(w, s); if ((v & ~SRW_EX(w)) > 0) zs(w, s, v - 1); } else zs(w, s, 0);
    task_wecken(w);
    int erg = blockieren(w, (uint32_t)P3, bed_cv, &c);
    blockieren(w, INF, geteilt ? bed_srw_sh : bed_srw_ex, (void*)s);
    if (!erg) { w_fehler(w, ERR_TIMEOUT); return 0; }
    return 1;
}

/* ───── WaitOnAddress ───── */
struct wa_arg { uint64_t adr, vgl, n; };
static int bed_adr(struct w_proz* w, void* a) { (void)w; struct wa_arg* x = a; return memcmp((void*)x->adr, (void*)x->vgl, x->n) != 0; }
static uint64_t f_WaitOnAddress(struct w_proz* w, struct interrupt_frame* f) {   /* (adr, vergleich, groesse, ms) */
    uint64_t n = P3;
    if ((n != 1 && n != 2 && n != 4 && n != 8) || !ok(w, P1, n) || !ok(w, P2, n)) { w_fehler(w, ERR_PARAM); return 0; }
    struct wa_arg a = { P1, P2, n };
    if (blockieren(w, (uint32_t)P4, bed_adr, &a)) return 1;
    w_fehler(w, ERR_TIMEOUT); return 0;
}
static uint64_t f_WakeByAddress(struct w_proz* w, struct interrupt_frame* f) { (void)f; task_wecken(w); return 0; }

/* ───── Einmal-Initialisierung ohne Rueckruf (INIT_ONCE zeigergross: 0 = offen, 1 = laeuft, 2 = fertig; Kontext oberhalb) ───── */
struct io_arg { uint64_t o; };
static int bed_once(struct w_proz* w, void* a) { struct io_arg* x = a; return (zl(w, x->o) & 3) != 1; }
static uint64_t f_InitOnceBeginInitialize(struct w_proz* w, struct interrupt_frame* f) {   /* (once, flags, *pending, **ctx) */
    if (!ok(w, P1, ZG(w))) { w_fehler(w, ERR_PARAM); return 0; }
    uint64_t o = P1; struct io_arg a = { o };
    if (P2 & 1) {   /* nur pruefen */
        if ((zl(w, o) & 3) == 2) { if (P3 && ok(w, P3, 4)) *(int32_t*)P3 = 0; if (P4 && ok(w, P4, ZG(w))) zs(w, P4, zl(w, o) & ~3ULL); return 1; }
        if (P3 && ok(w, P3, 4)) *(int32_t*)P3 = 1; w_fehler(w, 4317); return 0;
    }
    blockieren(w, INF, bed_once, &a);
    if ((zl(w, o) & 3) == 2) { if (P3 && ok(w, P3, 4)) *(int32_t*)P3 = 0; if (P4 && ok(w, P4, ZG(w))) zs(w, P4, zl(w, o) & ~3ULL); return 1; }
    zs(w, o, 1); if (P3 && ok(w, P3, 4)) *(int32_t*)P3 = 1;
    return 1;
}
static uint64_t f_InitOnceComplete(struct w_proz* w, struct interrupt_frame* f) {   /* (once, flags, ctx) */
    if (!ok(w, P1, ZG(w))) { w_fehler(w, ERR_PARAM); return 0; }
    zs(w, P1, (P2 & 4) ? 0 : (2 | (P3 & ~3ULL)));
    task_wecken(w);
    return 1;
}

/* ───── Verschiedenes ───── */
static uint64_t f_GetCurrentProcessorNumber(struct w_proz* w, struct interrupt_frame* f) { (void)w; (void)f; return 0; }
static uint64_t f_SetThreadAffinityMask(struct w_proz* w, struct interrupt_frame* f) { (void)w; (void)f; return 1; }
static uint64_t f_GetProcessAffinityMask(struct w_proz* w, struct interrupt_frame* f) {
    if (ok(w, P2, ZG(w))) zs(w, P2, 1); if (ok(w, P3, ZG(w))) zs(w, P3, 1); return 1;
}

#define A(n) { #n, f_##n, 0 }
#define AL(n, fn) { #n, fn, 0 }
const struct w_api w_api_thr[] = {
    A(OpenThread), A(GetThreadContext), A(SetThreadContext),
    AL(__ThreadStart, f_ThreadStart),
    A(CreateThread), A(ExitThread), AL(_beginthreadex, f_beginthreadex), AL(_beginthread, f_beginthread), AL(_endthreadex, f_endthread), AL(_endthread, f_endthread),
    A(ResumeThread), A(SuspendThread), A(GetExitCodeThread), A(TerminateThread), A(GetThreadId),
    AL(SetThreadPriority, f_Nop1), AL(GetThreadPriority, f_GetThreadPriority), AL(SetThreadPriorityBoost, f_Nop1), AL(SetThreadDescription, f_Nop0), AL(SetThreadIdealProcessor, f_Nop0),
    A(SetThreadAffinityMask), A(GetProcessAffinityMask), A(GetCurrentProcessorNumber), AL(SetProcessAffinityMask, f_Nop1), AL(SetPriorityClass, f_Nop1), AL(SetProcessPriorityBoost, f_Nop1),
    A(CreateMemoryResourceNotification), A(QueryMemoryResourceNotification), A(CreateEventA), A(CreateEventW), A(CreateEventExA), A(CreateEventExW), A(OpenEventA), A(OpenEventW), A(SetEvent), A(ResetEvent), A(PulseEvent),
    A(CreateMutexA), AL(CreateMutexW, f_CreateMutexA), A(ReleaseMutex), A(CreateSemaphoreA), AL(CreateSemaphoreW, f_CreateSemaphoreA), A(ReleaseSemaphore),
    A(WaitForSingleObject), AL(WaitForSingleObjectEx, f_WaitForSingleObject), A(WaitForMultipleObjects), AL(WaitForMultipleObjectsEx, f_WaitForMultipleObjects), A(SignalObjectAndWait), A(CoWaitForMultipleHandles), A(CoGetApartmentType),
    A(InitializeCriticalSection), AL(InitializeCriticalSectionEx, f_InitializeCriticalSection), AL(InitializeCriticalSectionAndSpinCount, f_InitializeCriticalSection),
    A(EnterCriticalSection), A(LeaveCriticalSection), A(TryEnterCriticalSection), AL(DeleteCriticalSection, f_Nop0), AL(SetCriticalSectionSpinCount, f_Nop0),
    A(InitializeSRWLock), A(AcquireSRWLockExclusive), A(AcquireSRWLockShared), A(ReleaseSRWLockExclusive), A(ReleaseSRWLockShared), A(TryAcquireSRWLockExclusive), A(TryAcquireSRWLockShared),
    A(InitializeConditionVariable), A(WakeConditionVariable), AL(WakeAllConditionVariable, f_WakeConditionVariable), A(SleepConditionVariableCS), A(SleepConditionVariableSRW),
    A(WaitOnAddress), AL(WakeByAddressSingle, f_WakeByAddress), AL(WakeByAddressAll, f_WakeByAddress),
    A(InitOnceBeginInitialize), A(InitOnceComplete),
};
const int w_api_thr_n = (int)(sizeof w_api_thr / sizeof w_api_thr[0]);

