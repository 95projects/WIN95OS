/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
/* w95crt32.dll: strukturierte Ausnahmen (SEH) fuer 32-Bit-Programme (PE32).
 *
 * Unter 32-Bit-Windows liegt die Kette der Ausnahme-Rahmen im Programmstapel; fs:[0] zeigt auf den
 * juengsten Rahmen { naechster, Behandler }, das Ende ist 0xFFFFFFFF. RaiseException ruft die
 * Behandler der Reihe nach auf (MSVC: _except_handler3/4 fuer __try/__except, __CxxFrameHandler3
 * fuer C++-catch). Ein Behandler, der die Ausnahme annimmt, ruft RtlUnwind und springt selbst in
 * seinen __except-/catch-Block - RaiseException kehrt dann nicht zurueck.
 *
 * Bewusste Vereinfachungen (dokumentiert):
 *  - Nur Software-Ausnahmen (RaiseException, C++ throw). Prozessor-Ausnahmen (Zugriffsverletzung,
 *    Division durch 0) in 32-Bit-Programmen laufen noch nicht durch diese Kette.
 *  - RtlUnwind kehrt immer an die aufrufende Stelle zurueck (MSVC uebergibt dort genau diese Adresse);
 *    ein abweichendes TargetIp wird nicht angesprungen.
 *  - Keine Pruefung von SafeSEH-Tabellen.
 * Nur fuer die 32-Bit-Fassung gebaut (tools/windows_helfer32_bauen.sh); x64 nutzt seh.c. */
#include <windows.h>
#include <stdint.h>
#include <string.h>

#ifndef _WIN64
typedef struct reg32 { struct reg32* next; void* handler; } reg32;
typedef int (__cdecl *behandler32)(EXCEPTION_RECORD*, void* rahmen, CONTEXT*, void* dispatcher);
#define KETTE_ENDE ((reg32*)0xFFFFFFFF)
#define EXC_NONCONTINUABLE 1
#define EXC_UNWINDING 2
#define EXC_EXIT_UNWIND 4

static reg32* fs0_lesen(void) { reg32* r; __asm__ volatile("movl %%fs:0, %0" : "=r"(r)); return r; }
static void fs0_setzen(reg32* r) { __asm__ volatile("movl %0, %%fs:0" : : "r"(r) : "memory"); }

/* Thread-Namen (MSVC SetThreadName ueber RaiseException 0x406D1388): ohne Debugger bedeutungslos */
#define MS_VC_THREADNAME 0x406D1388u

static void unbehandelt(DWORD code) {
    char t[96]; wsprintfA(t, "[w95crt32] unbehandelte Ausnahme %08lX (RaiseException)\n", (unsigned long)code);
    OutputDebugStringA(t);
    ExitProcess(code);
}

/* Vektorisierte Behandler (AddVectoredExceptionHandler): werden vor der Rahmenkette gefragt. UPX-gepackte Programme
   fragen die Funktion beim Entpacken ab und brechen ohne sie stumm ab. */
struct veh32 { struct veh32* next; PVECTORED_EXCEPTION_HANDLER fn; int fortsetzen; };
static struct veh32* g_veh32;
static volatile LONG g_veh32_sperre;
static void veh32_lock(void) { while (InterlockedExchange(&g_veh32_sperre, 1)) Sleep(0); }
static void veh32_unlock(void) { InterlockedExchange(&g_veh32_sperre, 0); }
static PVOID veh32_add(ULONG first, PVECTORED_EXCEPTION_HANDLER fn, int fort) {
    struct veh32* v = (struct veh32*)HeapAlloc(GetProcessHeap(), 0, sizeof *v); if (!v) return 0;
    v->fn = fn; v->fortsetzen = fort; veh32_lock();
    if (first || !g_veh32) { v->next = g_veh32; g_veh32 = v; } else { struct veh32* l = g_veh32; while (l->next) l = l->next; l->next = v; v->next = 0; }
    veh32_unlock(); return v;
}
__attribute__((noinline)) PVOID WINAPI w95_AddVectoredExceptionHandler(ULONG first, PVECTORED_EXCEPTION_HANDLER fn) { return veh32_add(first, fn, 0); }
__attribute__((noinline)) PVOID WINAPI w95_AddVectoredContinueHandler(ULONG first, PVECTORED_EXCEPTION_HANDLER fn) { return veh32_add(first, fn, 1); }
static ULONG veh32_weg(PVOID h) {
    veh32_lock(); struct veh32** p = &g_veh32; ULONG ok = 0;
    while (*p) { if (*p == h) { struct veh32* x = *p; *p = x->next; HeapFree(GetProcessHeap(), 0, x); ok = 1; break; } p = &(*p)->next; }
    veh32_unlock(); return ok;
}
__attribute__((noinline)) ULONG WINAPI w95_RemoveVectoredExceptionHandler(PVOID h) { return veh32_weg(h); }
__attribute__((noinline)) ULONG WINAPI w95_RemoveVectoredContinueHandler(PVOID h) { return veh32_weg(h); }
static int veh32_fragen(EXCEPTION_RECORD* rec, CONTEXT* ctx, int fortsetzen) {   /* 1 = ein Behandler setzt fort */
    EXCEPTION_POINTERS ep = { rec, ctx };
    for (struct veh32* v = g_veh32; v; v = v->next)
        if (v->fortsetzen == fortsetzen && v->fn(&ep) == EXCEPTION_CONTINUE_EXECUTION) return 1;
    return 0;
}

/* EXCEPTION_RECORD + CONTEXT aufbauen und die Rahmenkette abarbeiten */
static void verteilen(EXCEPTION_RECORD* rec, CONTEXT* ctx) {
    if (veh32_fragen(rec, ctx, 0)) return;
    for (reg32* r = fs0_lesen(); r && r != KETTE_ENDE; r = r->next) {
        if ((uintptr_t)r & 3) break;   /* kaputte Kette */
        int d = ((behandler32)r->handler)(rec, r, ctx, 0);
        if (d == 0) {   /* ExceptionContinueExecution */
            if (rec->ExceptionFlags & EXC_NONCONTINUABLE) unbehandelt(0xC0000025u);   /* STATUS_NONCONTINUABLE_EXCEPTION */
            return;
        }
        /* 1 = ExceptionContinueSearch, 2/3 (verschachtelt/Kollision): weitersuchen */
    }
    unbehandelt(rec->ExceptionCode);
}

__attribute__((noinline)) void WINAPI w95_RaiseException(DWORD code, DWORD flags, DWORD n, const ULONG_PTR* args) {
    if (code == MS_VC_THREADNAME) return;
    EXCEPTION_RECORD rec; memset(&rec, 0, sizeof rec);
    rec.ExceptionCode = code; rec.ExceptionFlags = flags & EXC_NONCONTINUABLE;
    rec.ExceptionAddress = __builtin_return_address(0);
    if (n > EXCEPTION_MAXIMUM_PARAMETERS) n = EXCEPTION_MAXIMUM_PARAMETERS;
    rec.NumberParameters = args ? n : 0;
    for (DWORD i = 0; i < rec.NumberParameters; i++) rec.ExceptionInformation[i] = args[i];
    CONTEXT ctx; memset(&ctx, 0, sizeof ctx);
    ctx.ContextFlags = CONTEXT_CONTROL | CONTEXT_INTEGER;
    ctx.Eip = (DWORD)(uintptr_t)__builtin_return_address(0);
    ctx.Ebp = (DWORD)(uintptr_t)__builtin_frame_address(1);
    ctx.Esp = (DWORD)(uintptr_t)__builtin_frame_address(0) + 8 + 16;   /* nach ret 16: hinter Ruecksprung und Argumenten */
    verteilen(&rec, &ctx);
}
__attribute__((noinline)) void WINAPI w95_RtlRaiseException(EXCEPTION_RECORD* rec) {
    CONTEXT ctx; memset(&ctx, 0, sizeof ctx);
    ctx.ContextFlags = CONTEXT_CONTROL;
    ctx.Eip = (DWORD)(uintptr_t)__builtin_return_address(0);
    ctx.Ebp = (DWORD)(uintptr_t)__builtin_frame_address(1);
    if (!rec->ExceptionAddress) rec->ExceptionAddress = __builtin_return_address(0);
    verteilen(rec, &ctx);
}

/* RtlUnwind(Zielrahmen, Ziel-IP, Ausnahme, Rueckgabe): alle Rahmen oberhalb des Ziels mit
   EXCEPTION_UNWINDING aufrufen und aus der Kette nehmen; Ziel 0 = alles abbauen (Programmende). */
__attribute__((noinline)) void WINAPI w95_RtlUnwind(PVOID ziel, PVOID ip, EXCEPTION_RECORD* rec_in, PVOID retval) {
    (void)ip; (void)retval;
    EXCEPTION_RECORD eigen; EXCEPTION_RECORD* rec = rec_in;
    if (!rec) { memset(&eigen, 0, sizeof eigen); eigen.ExceptionCode = 0xC0000027u; /* STATUS_UNWIND */ eigen.ExceptionAddress = __builtin_return_address(0); rec = &eigen; }
    rec->ExceptionFlags |= EXC_UNWINDING | (ziel ? 0 : EXC_EXIT_UNWIND);
    CONTEXT ctx; memset(&ctx, 0, sizeof ctx);
    ctx.ContextFlags = CONTEXT_CONTROL;
    ctx.Eip = (DWORD)(uintptr_t)__builtin_return_address(0);
    ctx.Ebp = (DWORD)(uintptr_t)__builtin_frame_address(1);
    reg32* r = fs0_lesen();
    while (r && r != KETTE_ENDE && r != (reg32*)ziel) {
        if ((uintptr_t)r & 3) break;
        reg32* naechster = r->next;
        ((behandler32)r->handler)(rec, r, &ctx, 0);
        fs0_setzen(naechster);
        r = naechster;
    }
}

/* setjmp/longjmp fuer 32-Bit-Programme (msvcrt _setjmp3, longjmp): MSVC-Puffer _JUMP_BUFFER (Ebp, Ebx, Edi, Esi, Esp, Eip,
   Registration). longjmp stellt die SEH-Kette fs:[0] des Aufrufzeitpunkts wieder her (ohne Abbau-Rueckrufe dazwischen). */
__asm__(
    ".globl _w95__setjmp3\n_w95__setjmp3:\n"
    "  movl 4(%esp), %edx\n"
    "  movl %ebp, 0(%edx)\n  movl %ebx, 4(%edx)\n  movl %edi, 8(%edx)\n  movl %esi, 12(%edx)\n"
    "  leal 4(%esp), %ecx\n  movl %ecx, 16(%edx)\n"
    "  movl (%esp), %ecx\n  movl %ecx, 20(%edx)\n"
    "  movl %fs:0, %ecx\n  movl %ecx, 24(%edx)\n"
    "  movl $0xFFFFFFFF, 28(%edx)\n"
    "  xorl %eax, %eax\n  ret\n"
    ".globl _w95__setjmp\n_w95__setjmp:\n  jmp _w95__setjmp3\n"
    ".globl _w95_longjmp\n_w95_longjmp:\n"
    "  movl 4(%esp), %edx\n  movl 8(%esp), %eax\n"
    "  testl %eax, %eax\n  jnz 1f\n  incl %eax\n1:\n"
    "  movl 24(%edx), %ecx\n  movl %ecx, %fs:0\n"
    "  movl 0(%edx), %ebp\n  movl 4(%edx), %ebx\n  movl 8(%edx), %edi\n  movl 12(%edx), %esi\n"
    "  movl 16(%edx), %esp\n  jmp *20(%edx)\n"
);
#endif
