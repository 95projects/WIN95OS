/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
/* w95crt.dll (x64 und x86): Fasern (Fibers) - kooperative Ausfuehrungsstraenge mit eigenem Stapel im selben Thread.
 * SwiftShader (Chromiums Software-Grafik, vk_swiftshader.dll) plant seine Arbeit ueber Fasern (marl/Yarn).
 *
 * Umsetzung ganz im Benutzerprogramm, wie unter Windows:
 *  - FASER beginnt mit dem Faser-Parameter: GetFiberData() ist ein Makro, das *(void**)GetCurrentFiber() liest
 *  - das TEB traegt die laufende Faser (NT_TIB.FiberData) und ihre Stapelgrenzen (StackBase/StackLimit) - SwitchToFiber
 *    setzt sie um; der Kern nimmt diese Grenzen fuer die Zustellung von Ausnahmen auf Faser-Stapeln (windows_seh.c)
 *  - 32 Bit: auch die SEH-Kette (fs:[0], NT_TIB.ExceptionList) gehoert zur Faser
 *  - Wechsel: nicht-fluechtige Register (x64: rbx rbp rdi rsi r12-r15 xmm6-xmm15; x86: ebx ebp esi edi) sowie MXCSR und
 *    das x87-Steuerwort werden auf dem alten Stapel gesichert, dann wird der Stapelzeiger getauscht
 *  - kehrt die Startfunktion einer Faser zurueck, endet der Thread (wie unter Windows)
 *  - DeleteFiber auf die laufende Faser beendet den Thread (wie unter Windows) */
#define _WIN32_WINNT 0x0A00
#include <windows.h>
#include <stdint.h>

#define W WINAPI

typedef struct FASER {
    void* daten;              /* muss vorne stehen (GetFiberData) */
    uintptr_t sp;             /* gesicherter Stapelzeiger, solange die Faser nicht laeuft */
    void* stapel;             /* VirtualAlloc-Bereich (0 bei aus einem Thread umgewandelter Faser) */
    void* stack_base;         /* NT_TIB.StackBase / StackLimit dieser Faser */
    void* stack_limit;
    void* seh;                /* 32 Bit: NT_TIB.ExceptionList dieser Faser */
    LPFIBER_START_ROUTINE fn;
} FASER;

static NT_TIB* tib(void) { return (NT_TIB*)NtCurrentTeb(); }
static FASER* laufend(void) { void* f = tib()->FiberData; return (f && f != (void*)(uintptr_t)0x1E00) ? (FASER*)f : 0; }

/* Stapelwechsel: sichert die Register auf den laufenden Stapel, legt den Stapelzeiger in *alt ab und setzt mit neu fort */
void faser_wechsel(uintptr_t* alt, uintptr_t neu);
void faser_einstieg(void);
#ifdef _WIN64
__asm__(
    ".text\n.globl faser_wechsel\nfaser_wechsel:\n"
    "  pushq %rbp\n  pushq %rbx\n  pushq %rdi\n  pushq %rsi\n  pushq %r12\n  pushq %r13\n  pushq %r14\n  pushq %r15\n"
    "  subq $168, %rsp\n"
    "  movdqu %xmm6, 0(%rsp)\n  movdqu %xmm7, 16(%rsp)\n  movdqu %xmm8, 32(%rsp)\n  movdqu %xmm9, 48(%rsp)\n"
    "  movdqu %xmm10, 64(%rsp)\n  movdqu %xmm11, 80(%rsp)\n  movdqu %xmm12, 96(%rsp)\n  movdqu %xmm13, 112(%rsp)\n"
    "  movdqu %xmm14, 128(%rsp)\n  movdqu %xmm15, 144(%rsp)\n"
    "  stmxcsr 160(%rsp)\n  fnstcw 164(%rsp)\n"
    "  movq %rsp, (%rcx)\n"
    "  movq %rdx, %rsp\n"
    "  movdqu 0(%rsp), %xmm6\n  movdqu 16(%rsp), %xmm7\n  movdqu 32(%rsp), %xmm8\n  movdqu 48(%rsp), %xmm9\n"
    "  movdqu 64(%rsp), %xmm10\n  movdqu 80(%rsp), %xmm11\n  movdqu 96(%rsp), %xmm12\n  movdqu 112(%rsp), %xmm13\n"
    "  movdqu 128(%rsp), %xmm14\n  movdqu 144(%rsp), %xmm15\n"
    "  ldmxcsr 160(%rsp)\n  fldcw 164(%rsp)\n"
    "  addq $168, %rsp\n"
    "  popq %r15\n  popq %r14\n  popq %r13\n  popq %r12\n  popq %rsi\n  popq %rdi\n  popq %rbx\n  popq %rbp\n"
    "  ret\n"
    /* erster Lauf einer neuen Faser: r12 = FASER* (aus dem vorbereiteten Stapel) */
    ".globl faser_einstieg\nfaser_einstieg:\n"
    "  movq %r12, %rcx\n  andq $-16, %rsp\n  subq $32, %rsp\n  call faser_lauf\n  ud2\n");
#define RAHMEN 240   /* 168 (XMM, MXCSR, Steuerwort) + 8 Register + Ruecksprung */
#else
__asm__(
    ".text\n.globl _faser_wechsel\n_faser_wechsel:\n"
    "  movl 4(%esp), %eax\n  movl 8(%esp), %edx\n"
    "  pushl %ebp\n  pushl %ebx\n  pushl %esi\n  pushl %edi\n"
    "  subl $8, %esp\n  stmxcsr (%esp)\n  fnstcw 4(%esp)\n"
    "  movl %esp, (%eax)\n"
    "  movl %edx, %esp\n"
    "  ldmxcsr (%esp)\n  fldcw 4(%esp)\n  addl $8, %esp\n"
    "  popl %edi\n  popl %esi\n  popl %ebx\n  popl %ebp\n"
    "  ret\n"
    /* erster Lauf: ebx = FASER* */
    ".globl _faser_einstieg\n_faser_einstieg:\n"
    "  andl $-16, %esp\n  subl $12, %esp\n  pushl %ebx\n  call _faser_lauf\n  ud2\n");
#define RAHMEN 28    /* MXCSR, Steuerwort, edi esi ebx ebp, Ruecksprung */
#endif

void faser_lauf(FASER* f) {
    f->fn(f->daten);
    ExitThread(0);   /* Startfunktion zurueckgekehrt: der Thread endet (Windows-Verhalten) */
}

static void tib_setzen(FASER* f) {
    NT_TIB* t = tib();
    t->StackBase = f->stack_base; t->StackLimit = f->stack_limit;
#ifndef _WIN64
    if (f->seh) t->ExceptionList = (struct _EXCEPTION_REGISTRATION_RECORD*)f->seh;
#endif
    t->FiberData = f;
}
static void tib_sichern(FASER* f) {
    NT_TIB* t = tib();
    f->stack_base = t->StackBase; f->stack_limit = t->StackLimit;
#ifndef _WIN64
    f->seh = t->ExceptionList;
#endif
}

void* W w95_ConvertThreadToFiberEx(void* daten, DWORD flags) {
    (void)flags;   /* FIBER_FLAG_FLOAT_SWITCH: Gleitkomma-Steuerwoerter werden ohnehin immer mitgesichert */
    if (laufend()) { SetLastError(ERROR_ALREADY_FIBER); return 0; }
    FASER* f = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, sizeof *f);
    if (!f) { SetLastError(ERROR_NOT_ENOUGH_MEMORY); return 0; }
    f->daten = daten; tib_sichern(f);
    tib()->FiberData = f;
    return f;
}
void* W w95_ConvertThreadToFiber(void* daten) { return w95_ConvertThreadToFiberEx(daten, 0); }
BOOL W w95_ConvertFiberToThread(void) {
    FASER* f = laufend();
    if (!f) { SetLastError(ERROR_ALREADY_THREAD); return FALSE; }
    tib()->FiberData = 0;
    if (!f->stapel) HeapFree(GetProcessHeap(), 0, f);   /* nur die von ConvertThreadToFiber angelegte Verwaltung */
    return TRUE;
}
void* W w95_CreateFiberEx(SIZE_T commit, SIZE_T reserve, DWORD flags, LPFIBER_START_ROUTINE fn, void* daten) {
    (void)flags;
    if (!fn) { SetLastError(ERROR_INVALID_PARAMETER); return 0; }
    SIZE_T gr = reserve ? reserve : (commit ? commit : (SIZE_T)1 << 20);
    if (gr < commit) gr = commit;
    gr = (gr + 0xFFFF) & ~(SIZE_T)0xFFFF; if (gr < 0x10000) gr = 0x10000;
    FASER* f = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, sizeof *f);
    if (!f) { SetLastError(ERROR_NOT_ENOUGH_MEMORY); return 0; }
    void* s = VirtualAlloc(0, gr, MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE);
    if (!s) { HeapFree(GetProcessHeap(), 0, f); SetLastError(ERROR_NOT_ENOUGH_MEMORY); return 0; }
    f->daten = daten; f->fn = fn; f->stapel = s;
    f->stack_limit = s; f->stack_base = (BYTE*)s + gr;
    /* Startrahmen so, wie faser_wechsel ihn zuruecklaedt */
    uintptr_t top = ((uintptr_t)s + gr - 64) & ~(uintptr_t)15;
    uintptr_t sp = top - RAHMEN - 8;
    BYTE* r = (BYTE*)sp; for (int i = 0; i < RAHMEN; i++) r[i] = 0;
#ifdef _WIN64
    *(DWORD*)(r + 160) = 0x1F80; *(WORD*)(r + 164) = 0x027F;   /* MXCSR, x87-Steuerwort (Windows-Vorgaben) */
    uintptr_t* reg = (uintptr_t*)(r + 168);                     /* r15 r14 r13 r12 rsi rdi rbx rbp */
    reg[3] = (uintptr_t)f;                                      /* r12 */
    reg[8] = (uintptr_t)faser_einstieg;                         /* Ruecksprung */
#else
    *(DWORD*)(r + 0) = 0x1F80; *(WORD*)(r + 4) = 0x027F;
    uintptr_t* reg = (uintptr_t*)(r + 8);                       /* edi esi ebx ebp */
    reg[2] = (uintptr_t)f;                                      /* ebx */
    reg[4] = (uintptr_t)faser_einstieg;
    f->seh = (void*)(uintptr_t)0xFFFFFFFF;                      /* leere SEH-Kette */
#endif
    f->sp = sp;
    return f;
}
void* W w95_CreateFiber(SIZE_T groesse, LPFIBER_START_ROUTINE fn, void* daten) { return w95_CreateFiberEx(groesse, 0, 0, fn, daten); }
void W w95_SwitchToFiber(void* ziel) {
    FASER* neu = ziel; FASER* alt = laufend();
    if (!neu || neu == alt) return;
    if (!alt) return;   /* Thread ist keine Faser: unter Windows undefiniert - hier wirkungslos */
    tib_sichern(alt);
    tib_setzen(neu);
    faser_wechsel(&alt->sp, neu->sp);
}
void W w95_DeleteFiber(void* faser) {
    FASER* f = faser; if (!f) return;
    if (f == laufend()) ExitThread(1);   /* laufende Faser loeschen beendet den Thread (Windows-Verhalten) */
    if (f->stapel) VirtualFree(f->stapel, 0, MEM_RELEASE);
    HeapFree(GetProcessHeap(), 0, f);
}
BOOL W w95_IsThreadAFiber(void) { return laufend() != 0; }
