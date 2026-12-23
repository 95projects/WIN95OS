/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
/* w95crt.dll — Ausnahmebehandlung (x64-SEH) im Programmadressraum.
 *
 * Gleicher Aufbau wie bei Windows: Der Kern (kernel/windows_seh.c) baut bei einem Hardware-Fehler CONTEXT + EXCEPTION_RECORD auf dem
 * Programmstapel auf und springt nach KiUserExceptionDispatcher. Software-Ausnahmen (RaiseException) laufen ohne Kern.
 * Der Dispatcher laeuft die Stapelrahmen anhand der .pdata/UNWIND_INFO-Tabellen ab (RtlLookupFunctionEntry liefert der Kern) und ruft
 * die Sprachhandler (__C_specific_handler, __gxx_personality_seh0, __CxxFrameHandler3/4 ...) auf. */
#include <windows.h>
#include <stdint.h>
#include <string.h>
PRUNTIME_FUNCTION w95_RtlLookupFunctionEntry(DWORD64 pc, PDWORD64 base, PUNWIND_HISTORY_TABLE h);
static void hex_ausgeben(char* o, unsigned long long v, int n);

typedef uint64_t u64;
#define REG(c, i) (((u64*)((char*)(c) + 0x78))[i])
#define CTX_RSP(c) REG(c, 4)

/* ───── UNWIND_INFO ───── */
typedef struct { uint8_t offset; uint8_t opinfo; } UCODE;   /* opinfo: op = low 4, info = high 4 */
typedef struct { uint8_t verflags, prolog, ncodes, frame; UCODE codes[1]; } UINFO;
#define UW_PUSH_NONVOL 0
#define UW_ALLOC_LARGE 1
#define UW_ALLOC_SMALL 2
#define UW_SET_FPREG 3
#define UW_SAVE_NONVOL 4
#define UW_SAVE_NONVOL_FAR 5
#define UW_SAVE_XMM128 8
#define UW_SAVE_XMM128_FAR 9
#define UW_PUSH_MACHFRAME 10

typedef struct { u64* IntegerContext[16]; } PTRS_I;   /* nur der Integer-Teil von KNONVOLATILE_CONTEXT_POINTERS (nach FloatingContext[16]) */

/* Epilog erkennen: [add rsp,imm | lea rsp,[fp+imm]] pop* ret. Liefert die Zahl der Bytes bis ret oder -1. */
static int ist_epilog(const uint8_t* p) {
    const uint8_t* q = p;
    if (q[0] == 0x48 && q[1] == 0x83 && q[2] == 0xC4) q += 4;
    else if (q[0] == 0x48 && q[1] == 0x81 && q[2] == 0xC4) q += 7;
    else if (q[0] == 0x48 && q[1] == 0x8D && q[2] == 0x65) q += 4;
    else if (q[0] == 0x48 && q[1] == 0x8D && q[2] == 0xA5) q += 7;
    for (;;) {
        if (q[0] >= 0x58 && q[0] <= 0x5F) q++;
        else if (q[0] == 0x41 && q[1] >= 0x58 && q[1] <= 0x5F) q += 2;
        else break;
    }
    if (q[0] == 0xC3 || (q[0] == 0xF3 && q[1] == 0xC3)) return 1;
    return 0;
}

/* Ein Rahmen: ctx wird zum Aufrufer zurueckgerechnet. */
PEXCEPTION_ROUTINE w95_RtlVirtualUnwind(DWORD type, DWORD64 base, DWORD64 pc, PRUNTIME_FUNCTION rf, PCONTEXT ctx, PVOID* hdata, PDWORD64 estab, void* ptrs) {
    u64* R = (u64*)((char*)ctx + 0x78);
    PTRS_I* cp = ptrs ? (PTRS_I*)((char*)ptrs + 0x80) : 0;
    u64 begin = base + rf->BeginAddress;
    const uint8_t* code = (const uint8_t*)pc;
    /* Epilog (nur wenn der Befehl im Funktionskoerper liegt, nicht im Prolog): Pops und ret nachvollziehen */
    {
        UINFO* ui = (UINFO*)(base + rf->UnwindData);
        int hat_save = 0;
        for (int i = 0; i < ui->ncodes; i++) { int op = ui->codes[i].opinfo & 15; if (op == UW_SAVE_NONVOL || op == UW_SAVE_NONVOL_FAR || op == UW_SAVE_XMM128 || op == UW_SAVE_XMM128_FAR) hat_save = 1; i += (op == UW_ALLOC_LARGE ? ((ui->codes[i].opinfo >> 4) ? 2 : 1) : (op == UW_SAVE_NONVOL || op == UW_SAVE_XMM128) ? 1 : (op == UW_SAVE_NONVOL_FAR || op == UW_SAVE_XMM128_FAR) ? 2 : 0); }
        if (!hat_save && (ui->verflags >> 3) == 0 && pc - begin >= ui->prolog && ist_epilog(code)) {
            const uint8_t* q = code;
            u64 sp = R[4];
            if (q[0] == 0x48 && q[1] == 0x83 && q[2] == 0xC4) { sp += q[3]; q += 4; }
            else if (q[0] == 0x48 && q[1] == 0x81 && q[2] == 0xC4) { sp += *(int32_t*)(q + 3); q += 7; }
            else if (q[0] == 0x48 && q[1] == 0x8D && q[2] == 0x65) { sp = R[5] + (int8_t)q[3]; q += 4; }
            else if (q[0] == 0x48 && q[1] == 0x8D && q[2] == 0xA5) { sp = R[5] + *(int32_t*)(q + 3); q += 7; }
            for (;;) {
                int reg = -1;
                if (q[0] >= 0x58 && q[0] <= 0x5F) { reg = q[0] - 0x58; q++; }
                else if (q[0] == 0x41 && q[1] >= 0x58 && q[1] <= 0x5F) { reg = q[1] - 0x58 + 8; q += 2; }
                else break;
                if (cp) cp->IntegerContext[reg] = (u64*)sp;
                R[reg] = *(u64*)sp; sp += 8;
            }
            ctx->Rip = *(u64*)sp; R[4] = sp + 8;
            if (hdata) *hdata = 0;
            if (estab) *estab = R[4];
            return 0;
        }
    }
    int handler_flag = type == UNW_FLAG_EHANDLER ? 1 : type == UNW_FLAG_UHANDLER ? 2 : 0;
    PEXCEPTION_ROUTINE handler = 0; PVOID hd = 0;
    u64 est = 0; int est_gesetzt = 0;
    int erste = 1;
    UINFO* ui = (UINFO*)(base + rf->UnwindData);
    for (;;) {
        unsigned ver_fl = ui->verflags, flags = ver_fl >> 3, fr = ui->frame & 15, fo = ui->frame >> 4;
        u64 off = pc - begin;
        int im_prolog = erste && off < ui->prolog;
        int fp_aktiv = fr && !(im_prolog && 0);
        /* Rahmenzeiger bereits gesetzt? (SET_FPREG-Code ausgefuehrt) */
        int fp_gesetzt = 0;
        if (fr) {
            fp_gesetzt = 1;
            if (im_prolog) { fp_gesetzt = 0; for (int i = 0; i < ui->ncodes; i++) { UCODE c = ui->codes[i]; int op = c.opinfo & 15; if (op == UW_SET_FPREG && c.offset <= off) fp_gesetzt = 1; i += (op == UW_ALLOC_LARGE ? ((c.opinfo >> 4) ? 2 : 1) : (op == UW_SAVE_NONVOL || op == UW_SAVE_XMM128) ? 1 : (op == UW_SAVE_NONVOL_FAR || op == UW_SAVE_XMM128_FAR) ? 2 : 0); } }
        }
        (void)fp_aktiv;
        if (!est_gesetzt) { est = (fr && fp_gesetzt) ? R[fr] - (u64)fo * 16 : R[4]; est_gesetzt = 1; }
        for (int i = 0; i < ui->ncodes; i++) {
            UCODE c = ui->codes[i]; int op = c.opinfo & 15, info = c.opinfo >> 4;
            int ausfuehren = !(im_prolog && c.offset > off);
            switch (op) {
            case UW_PUSH_NONVOL: if (ausfuehren) { if (cp) cp->IntegerContext[info] = (u64*)R[4]; R[info] = *(u64*)R[4]; R[4] += 8; } break;
            case UW_ALLOC_LARGE: { u64 sz; if (info == 0) { sz = (u64)*(uint16_t*)&ui->codes[i + 1] * 8; i += 1; } else { sz = *(uint32_t*)&ui->codes[i + 1]; i += 2; } if (ausfuehren) R[4] += sz; break; }
            case UW_ALLOC_SMALL: if (ausfuehren) R[4] += (u64)info * 8 + 8; break;
            case UW_SET_FPREG: if (ausfuehren) R[4] = R[fr] - (u64)fo * 16; break;
            case UW_SAVE_NONVOL: { u64 o = (u64)*(uint16_t*)&ui->codes[i + 1] * 8; i += 1; if (ausfuehren) { if (cp) cp->IntegerContext[info] = (u64*)(R[4] + o); R[info] = *(u64*)(R[4] + o); } break; }
            case UW_SAVE_NONVOL_FAR: { u64 o = *(uint32_t*)&ui->codes[i + 1]; i += 2; if (ausfuehren) { if (cp) cp->IntegerContext[info] = (u64*)(R[4] + o); R[info] = *(u64*)(R[4] + o); } break; }
            case UW_SAVE_XMM128: { u64 o = (u64)*(uint16_t*)&ui->codes[i + 1] * 16; i += 1; if (ausfuehren) memcpy((char*)ctx + 0x1A0 + info * 16, (void*)(R[4] + o), 16); break; }
            case UW_SAVE_XMM128_FAR: { u64 o = *(uint32_t*)&ui->codes[i + 1]; i += 2; if (ausfuehren) memcpy((char*)ctx + 0x1A0 + info * 16, (void*)(R[4] + o), 16); break; }
            case UW_PUSH_MACHFRAME: { if (ausfuehren) { u64 sp = R[4]; if (info) sp += 8; ctx->Rip = *(u64*)sp; R[4] = *(u64*)(sp + 24); hd = 0; if (estab) *estab = est; if (hdata) *hdata = 0; return 0; } break; }
            default: break;
            }
        }
        if (flags & UNW_FLAG_CHAININFO) {
            u64 codes_bytes = (((unsigned)ui->ncodes + 1) & ~1u) * 2;
            PRUNTIME_FUNCTION ch = (PRUNTIME_FUNCTION)((char*)ui + 4 + codes_bytes);
            ui = (UINFO*)(base + ch->UnwindData); erste = 0;   /* Kette: alle Codes der Elterneintraege ausfuehren */
            continue;
        }
        if (flags & handler_flag) {
            u64 codes_bytes = (((unsigned)ui->ncodes + 1) & ~1u) * 2;
            uint32_t* h = (uint32_t*)((char*)ui + 4 + codes_bytes);
            handler = (PEXCEPTION_ROUTINE)(base + h[0]); hd = (PVOID)&h[1];
        }
        break;
    }
    ctx->Rip = *(u64*)R[4]; R[4] += 8;
    if (hdata) *hdata = hd;
    if (estab) *estab = est;
    return handler;
}

/* ───── Dispatcher-Rahmenliste (je Thread) ───── */
struct dframe { struct dframe* prev; u64 entpackt_rsp; CONTEXT* ctx; };
static DWORD g_tls = 0xFFFFFFFF;
static struct dframe* dlist_holen(void) {
    if (g_tls == 0xFFFFFFFF) { DWORD n = TlsAlloc(); if (InterlockedCompareExchange((LONG*)&g_tls, (LONG)n, (LONG)0xFFFFFFFF) != (LONG)0xFFFFFFFF) TlsFree(n); }
    return (struct dframe*)TlsGetValue(g_tls);
}
static void dlist_setzen(struct dframe* d) { dlist_holen(); TlsSetValue(g_tls, d); }

/* Nach dem Zurueckrechnen: Ruecksprung aus KiUserExceptionDispatcher -> Kontext des Fehlers */
static int dispatcher_ausgang(CONTEXT* c) {
    if (c->Rip != 0) return 0;
    for (struct dframe* d = dlist_holen(); d; d = d->prev) if (d->entpackt_rsp == CTX_RSP(c)) { *c = *d->ctx; return 1; }
    return 0;
}

/* ───── Kontext sichern / wiederherstellen ───── */
__asm__(
    ".text\n.globl w95_RtlCaptureContext\n.def w95_RtlCaptureContext; .scl 2; .type 32; .endef\n"
    "w95_RtlCaptureContext:\n"
    ".intel_syntax noprefix\n"
    "  pushfq\n"
    "  mov [rcx+0x78], rax\n  mov [rcx+0x80], rcx\n  mov [rcx+0x88], rdx\n  mov [rcx+0x90], rbx\n"
    "  lea rax, [rsp+0x10]\n  mov [rcx+0x98], rax\n"
    "  mov [rcx+0xA0], rbp\n  mov [rcx+0xA8], rsi\n  mov [rcx+0xB0], rdi\n"
    "  mov [rcx+0xB8], r8\n  mov [rcx+0xC0], r9\n  mov [rcx+0xC8], r10\n  mov [rcx+0xD0], r11\n"
    "  mov [rcx+0xD8], r12\n  mov [rcx+0xE0], r13\n  mov [rcx+0xE8], r14\n  mov [rcx+0xF0], r15\n"
    "  mov rax, [rsp+8]\n  mov [rcx+0xF8], rax\n"
    "  mov eax, [rsp]\n  mov [rcx+0x44], eax\n"
    "  mov ax, cs\n  mov [rcx+0x38], ax\n  mov ax, ds\n  mov [rcx+0x3A], ax\n  mov ax, es\n  mov [rcx+0x3C], ax\n"
    "  mov ax, fs\n  mov [rcx+0x3E], ax\n  mov ax, gs\n  mov [rcx+0x40], ax\n  mov ax, ss\n  mov [rcx+0x42], ax\n"
    "  stmxcsr [rcx+0x34]\n"
    "  movups [rcx+0x1A0], xmm0\n  movups [rcx+0x1B0], xmm1\n  movups [rcx+0x1C0], xmm2\n  movups [rcx+0x1D0], xmm3\n"
    "  movups [rcx+0x1E0], xmm4\n  movups [rcx+0x1F0], xmm5\n  movups [rcx+0x200], xmm6\n  movups [rcx+0x210], xmm7\n"
    "  movups [rcx+0x220], xmm8\n  movups [rcx+0x230], xmm9\n  movups [rcx+0x240], xmm10\n  movups [rcx+0x250], xmm11\n"
    "  movups [rcx+0x260], xmm12\n  movups [rcx+0x270], xmm13\n  movups [rcx+0x280], xmm14\n  movups [rcx+0x290], xmm15\n"
    "  mov dword ptr [rcx+0x30], 0x10001F\n"
    "  add rsp, 8\n"
    "  ret\n"
    ".att_syntax prefix\n"
    /* RtlRestoreContext(ctx rcx, rec rdx): Register laden, mit iretq an die Zieladresse (rip/rsp/rflags/cs/ss aus dem Kontext) */
    ".globl w95_RtlRestoreContext\n.def w95_RtlRestoreContext; .scl 2; .type 32; .endef\n"
    "w95_RtlRestoreContext:\n"
    ".intel_syntax noprefix\n"
    "  mov r11, rcx\n"
    "  mov r10, [r11+0x98]\n  sub r10, 40\n"
    "  mov rax, [r11+0xF8]\n  mov [r10], rax\n"
    "  movzx eax, word ptr [r11+0x38]\n  mov [r10+8], rax\n"
    "  mov eax, [r11+0x44]\n  or eax, 0x200\n  mov [r10+16], rax\n"
    "  mov rax, [r11+0x98]\n  mov [r10+24], rax\n"
    "  movzx eax, word ptr [r11+0x42]\n  mov [r10+32], rax\n"
    "  test dword ptr [r11+0x30], 8\n  jz 1f\n"
    "  movups xmm0, [r11+0x1A0]\n  movups xmm1, [r11+0x1B0]\n  movups xmm2, [r11+0x1C0]\n  movups xmm3, [r11+0x1D0]\n"
    "  movups xmm4, [r11+0x1E0]\n  movups xmm5, [r11+0x1F0]\n  movups xmm6, [r11+0x200]\n  movups xmm7, [r11+0x210]\n"
    "  movups xmm8, [r11+0x220]\n  movups xmm9, [r11+0x230]\n  movups xmm10, [r11+0x240]\n  movups xmm11, [r11+0x250]\n"
    "  movups xmm12, [r11+0x260]\n  movups xmm13, [r11+0x270]\n  movups xmm14, [r11+0x280]\n  movups xmm15, [r11+0x290]\n"
    "1:\n"
    "  mov rax, [r11+0x78]\n  mov rcx, [r11+0x80]\n  mov rdx, [r11+0x88]\n  mov rbx, [r11+0x90]\n"
    "  mov rbp, [r11+0xA0]\n  mov rsi, [r11+0xA8]\n  mov rdi, [r11+0xB0]\n"
    "  mov r8, [r11+0xB8]\n  mov r9, [r11+0xC0]\n  mov r12, [r11+0xD8]\n  mov r13, [r11+0xE0]\n  mov r14, [r11+0xE8]\n  mov r15, [r11+0xF0]\n"
    "  mov rsp, r10\n"
    "  mov r10, [r11+0xC8]\n  mov r11, [r11+0xD0]\n"
    "  iretq\n"
    ".att_syntax prefix\n"
);
void w95_RtlCaptureContext(PCONTEXT c);
void w95_RtlRestoreContext(PCONTEXT c, PEXCEPTION_RECORD r);

/* ───── Vektorisierte Handler ───── */
struct veh { struct veh* next; PVECTORED_EXCEPTION_HANDLER fn; int fortsetzen; };
static struct veh* g_veh;
static volatile LONG g_veh_sperre;
static void veh_lock(void) { while (InterlockedExchange(&g_veh_sperre, 1)) Sleep(0); }
static void veh_unlock(void) { InterlockedExchange(&g_veh_sperre, 0); }
static PVOID veh_add(ULONG first, PVECTORED_EXCEPTION_HANDLER fn, int fort) {
    struct veh* v = (struct veh*)HeapAlloc(GetProcessHeap(), 0, sizeof *v); if (!v) return 0;
    v->fn = fn; v->fortsetzen = fort; veh_lock();
    if (first || !g_veh) { v->next = g_veh; g_veh = v; } else { struct veh* l = g_veh; while (l->next) l = l->next; l->next = v; v->next = 0; }
    veh_unlock(); return v;
}
PVOID w95_AddVectoredExceptionHandler(ULONG first, PVECTORED_EXCEPTION_HANDLER fn) { return veh_add(first, fn, 0); }
PVOID w95_AddVectoredContinueHandler(ULONG first, PVECTORED_EXCEPTION_HANDLER fn) { return veh_add(first, fn, 1); }
ULONG w95_RemoveVectoredExceptionHandler(PVOID h) {
    veh_lock(); struct veh** p = &g_veh; ULONG ok = 0;
    while (*p) { if (*p == h) { *p = (*p)->next; ok = 1; break; } p = &(*p)->next; }
    veh_unlock(); if (ok) HeapFree(GetProcessHeap(), 0, h); return ok;
}
ULONG w95_RemoveVectoredContinueHandler(PVOID h) { return w95_RemoveVectoredExceptionHandler(h); }
static int veh_aufrufen(EXCEPTION_POINTERS* ep, int fortsetzen) {
    for (struct veh* v = g_veh; v; v = v->next) if (v->fortsetzen == fortsetzen && v->fn(ep) == EXCEPTION_CONTINUE_EXECUTION) return 1;
    return 0;
}

/* ───── Dispatcher ───── */
/* ───── Funktionstabellen ─────
 * RtlLookupFunctionEntry: erst die Rueckruf-Tabellen (RtlInstallFunctionTableCallback, so meldet die .NET-Laufzeit ihren JIT-Code an),
 * dann die Tabellen des Kerns (.pdata der Module, RtlAddFunctionTable, wachsende Tabellen). */
struct fcb { DWORD64 basis; DWORD64 id; DWORD laenge; PGET_RUNTIME_FUNCTION_CALLBACK fn; PVOID ctx; };
static struct fcb g_fcb[64]; static int g_nfcb;
typedef PRUNTIME_FUNCTION (WINAPI *kern_lookup_t)(DWORD64, PDWORD64, PUNWIND_HISTORY_TABLE);
PRUNTIME_FUNCTION w95_RtlLookupFunctionEntry(DWORD64 pc, PDWORD64 base, PUNWIND_HISTORY_TABLE h) {
    static kern_lookup_t kl;
    for (int i = 0; i < g_nfcb; i++) {
        struct fcb* c = &g_fcb[i];
        if (pc >= c->basis && pc - c->basis < c->laenge) { PRUNTIME_FUNCTION rf = c->fn(pc, c->ctx); if (rf) { if (base) *base = c->basis; return rf; } }
    }
    if (!kl) kl = (kern_lookup_t)GetProcAddress(GetModuleHandleA("kernel32.dll"), "W95K_RtlLookupFunctionEntry");
    return kl ? kl(pc, base, h) : 0;
}
BOOLEAN w95_RtlInstallFunctionTableCallback(DWORD64 id, DWORD64 basis, DWORD laenge, PGET_RUNTIME_FUNCTION_CALLBACK fn, PVOID ctx, PCWSTR dll) {
    (void)dll; if ((id & 3) != 3 || !fn || g_nfcb >= 64) return FALSE;
    g_fcb[g_nfcb].basis = basis; g_fcb[g_nfcb].id = id; g_fcb[g_nfcb].laenge = laenge; g_fcb[g_nfcb].fn = fn; g_fcb[g_nfcb].ctx = ctx; g_nfcb++; return TRUE;
}
BOOLEAN w95_RtlDeleteFunctionTable(PRUNTIME_FUNCTION t) {
    DWORD64 id = (DWORD64)t;
    for (int i = 0; i < g_nfcb; i++) if (g_fcb[i].id == id) { g_fcb[i] = g_fcb[--g_nfcb]; return TRUE; }
    static BOOLEAN (WINAPI *kd)(PRUNTIME_FUNCTION);
    if (!kd) kd = (BOOLEAN (WINAPI*)(PRUNTIME_FUNCTION))GetProcAddress(GetModuleHandleA("kernel32.dll"), "W95K_RtlDeleteFunctionTable");
    return kd ? kd(t) : FALSE;
}

#define EH_UNWINDING 0x2
#define EH_EXIT_UNWIND 0x4
#define EH_NESTED 0x10
#define EH_TARGET_UNWIND 0x20
#define EH_COLLIDED 0x40

/* Vektorisierte Handler: Bei Software-Ausnahmen (RaiseException) steht in Windows im Kontext ein Befehlszeiger innerhalb von ntdll/KERNELBASE,
 * nicht im aufrufenden Modul. Die .NET-Laufzeit haelt einen Zeiger in coreclr.dll fuer einen Absturz in der Laufzeit selbst (Phase3-Pruefung
 * IsIPInModule) und bricht ab; deshalb sehen die Handler hier einen Befehlszeiger in der Hilfs-DLL. Nach dem Handler gilt wieder der
 * echte Aufrufer (vrip != 0: Platzhalter-Zeiger). */
static int veh_mit(EXCEPTION_RECORD* rec, CONTEXT* c, u64 vrip, int fortsetzen) {
    EXCEPTION_POINTERS ep = { rec, c };
    if (!vrip) return veh_aufrufen(&ep, fortsetzen);
    CONTEXT vc = *c; u64 echt = c->Rip; vc.Rip = vrip; ep.ContextRecord = &vc;
    if (!veh_aufrufen(&ep, fortsetzen)) return 0;
    *c = vc; if (c->Rip == vrip) c->Rip = echt;
    return 1;
}

/* 1 = fortsetzen, 0 = unbehandelt */
static int dispatch(EXCEPTION_RECORD* rec, CONTEXT* ctx0, u64 vrip) {
    EXCEPTION_POINTERS ep = { rec, ctx0 };
    if (veh_mit(rec, ctx0, vrip, 0)) return 1;
    CONTEXT cur = *ctx0, next;
    int erste = 1;
    for (int tiefe = 0; tiefe < 100000; tiefe++) {
        u64 base = 0; PRUNTIME_FUNCTION rf = w95_RtlLookupFunctionEntry(cur.Rip, &base, 0);
        next = cur;
        if (!rf) {                       /* Blattfunktion ohne Daten: Ruecksprungadresse liegt oben auf dem Stapel */
            if (!CTX_RSP(&next)) break;
            next.Rip = *(u64*)CTX_RSP(&next); CTX_RSP(&next) += 8;
        } else {
            PVOID hd = 0; DWORD64 est = 0;
            PEXCEPTION_ROUTINE h = w95_RtlVirtualUnwind(UNW_FLAG_EHANDLER, base, cur.Rip, rf, &next, &hd, &est, 0);
            if (h) {
                DISPATCHER_CONTEXT dc; memset(&dc, 0, sizeof dc);
                dc.ControlPc = cur.Rip; dc.ImageBase = base; dc.FunctionEntry = rf; dc.EstablisherFrame = est; dc.TargetIp = 0;
                dc.ContextRecord = &cur; dc.LanguageHandler = h; dc.HandlerData = hd; dc.HistoryTable = 0; dc.ScopeIndex = 0;
                rec->ExceptionFlags &= ~(DWORD)EH_NESTED;
                EXCEPTION_DISPOSITION d = h(rec, (PVOID)est, &cur, &dc);
                if (d == ExceptionContinueExecution) {
                    if (rec->ExceptionFlags & EXCEPTION_NONCONTINUABLE) { rec->ExceptionCode = 0xC0000025; return 0; }
                    if (erste) *ctx0 = cur;
                    return 1;
                }
            }
        }
        erste = 0;
        if (dispatcher_ausgang(&next)) { cur = next; continue; }
        if (next.Rip == 0 || CTX_RSP(&next) <= CTX_RSP(&cur)) break;
        cur = next;
    }
    if (veh_mit(rec, ctx0, vrip, 1)) return 1;
    return 0;
}

/* ───── Unbehandelte Ausnahme ───── */
static LPTOP_LEVEL_EXCEPTION_FILTER g_ufilter;
LPTOP_LEVEL_EXCEPTION_FILTER w95_SetUnhandledExceptionFilter(LPTOP_LEVEL_EXCEPTION_FILTER f) { return (LPTOP_LEVEL_EXCEPTION_FILTER)InterlockedExchangePointer((PVOID*)&g_ufilter, (PVOID)f); }
static void hex_ausgeben(char* o, unsigned long long v, int n) { const char* h = "0123456789ABCDEF"; for (int i = 0; i < n; i++) o[i] = h[(v >> ((n - 1 - i) * 4)) & 15]; }
LONG w95_UnhandledExceptionFilter(EXCEPTION_POINTERS* ep) {
    char z[400]; int n = 0; const char* t1 = "\n[Windows] Unbehandelte Ausnahme 0x"; const char* t2 = " bei 0x";
    while (*t1) z[n++] = *t1++;
    hex_ausgeben(z + n, ep->ExceptionRecord->ExceptionCode, 8); n += 8;
    while (*t2) z[n++] = *t2++;
    hex_ausgeben(z + n, (u64)ep->ExceptionRecord->ExceptionAddress, 16); n += 16;
    {   /* Fehlersuche: Modul und Offset der Fehlerstelle */
        MEMORY_BASIC_INFORMATION mq; char mn[120];
        if (VirtualQuery(ep->ExceptionRecord->ExceptionAddress, &mq, sizeof mq) && mq.AllocationBase && GetModuleFileNameA((HMODULE)mq.AllocationBase, mn, sizeof mn)) {
            int l = 0; while (mn[l]) l++; int b = l; while (b > 0 && mn[b - 1] != '\\') b--;
            z[n++] = ' '; z[n++] = '('; while (mn[b] && n < 200) z[n++] = mn[b++]; z[n++] = '+'; z[n++] = '0'; z[n++] = 'x';
            hex_ausgeben(z + n, (u64)ep->ExceptionRecord->ExceptionAddress - (u64)mq.AllocationBase, 8); n += 8; z[n++] = ')';
        }
    }
#ifdef _WIN64
    if (ep->ContextRecord) {   /* Fehlersuche: Stapelzeiger und oberster Stapelwert (bei Sprung nach 0 die Rueckkehradresse) */
        const char* t3 = " rsp 0x"; while (*t3) z[n++] = *t3++; u64 sp = ep->ContextRecord->Rsp; hex_ausgeben(z + n, sp, 16); n += 16;
        { const char* tr = " rcx="; while (*tr) z[n++] = *tr++; hex_ausgeben(z + n, ep->ContextRecord->Rcx, 16); n += 16;
          tr = " rdx="; while (*tr) z[n++] = *tr++; hex_ausgeben(z + n, ep->ContextRecord->Rdx, 16); n += 16; }
        MEMORY_BASIC_INFORMATION mb;
        if (sp && VirtualQuery((void*)sp, &mb, sizeof mb) && mb.State == MEM_COMMIT) { const char* t4 = " [rsp] 0x"; while (*t4) z[n++] = *t4++; hex_ausgeben(z + n, *(u64*)sp, 16); n += 16; }
    }
#endif
    if (ep->ExceptionRecord->ExceptionCode == 0xC0000005 && ep->ExceptionRecord->NumberParameters >= 2) {   /* Zugriffsart (0 lesen, 1 schreiben, 8 ausfuehren) und Zieladresse */
        const char* t5 = " Zugriff "; while (*t5) z[n++] = *t5++; z[n++] = (char)('0' + (ep->ExceptionRecord->ExceptionInformation[0] & 15));
        const char* t6 = " auf 0x"; while (*t6) z[n++] = *t6++; hex_ausgeben(z + n, (u64)ep->ExceptionRecord->ExceptionInformation[1], 16); n += 16;
    }
    else if (ep->ExceptionRecord->NumberParameters >= 1) {   /* z. B. Chromium-Speichermangel 0xE0000008: angeforderte Groesse */
        const char* t7 = " Wert 0x"; while (*t7) z[n++] = *t7++; hex_ausgeben(z + n, (u64)ep->ExceptionRecord->ExceptionInformation[0], 16); n += 16;
    }
    z[n++] = '\n';
#ifdef _WIN64
    if (ep->ExceptionRecord->ExceptionCode == 0xE06D7363 && ep->ExceptionRecord->NumberParameters >= 4) {   /* MSVC-C++-Ausnahme: Typnamen und ggf. what() ausgeben */
        #define OKP(p, l) ({ MEMORY_BASIC_INFORMATION q_; (p) && VirtualQuery((void*)(p), &q_, sizeof q_) && q_.State == MEM_COMMIT; })
        u64 obj = (u64)ep->ExceptionRecord->ExceptionInformation[1], ti = (u64)ep->ExceptionRecord->ExceptionInformation[2], bs = (u64)ep->ExceptionRecord->ExceptionInformation[3];
        char t[300]; int m = 0; const char* h = "[Windows] C++-Ausnahme Typ:"; while (*h) t[m++] = *h++;
        int ist_std = 0;
        if (OKP(ti + 12, 4) && OKP(bs, 1)) {
            u64 cta = bs + *(unsigned*)(ti + 12);
            if (OKP(cta, 4)) {
                int nct = *(int*)cta; if (nct > 6) nct = 6;
                for (int i = 0; i < nct && m < 250; i++) {
                    u64 ct = bs + *(unsigned*)(cta + 4 + 4 * i); if (!OKP(ct, 8)) break;
                    u64 td = bs + *(unsigned*)(ct + 4); if (!OKP(td + 16, 1)) break;
                    const char* nm = (const char*)(td + 16); t[m++] = ' ';
                    for (int k = 0; k < 60 && nm[k] && m < 280; k++) t[m++] = nm[k];
                    if (nm[0] == '.' && nm[1] == '?' && nm[2] == 'A' && nm[3] == 'V' && nm[4] == 'e' && nm[5] == 'x' && nm[6] == 'c' && nm[7] == 'e' && nm[8] == 'p' && nm[9] == 't') ist_std = 1;
                }
            }
        }
        t[m++] = '\n'; t[m] = 0; OutputDebugStringA(t);
        if (ist_std && OKP(obj, 8)) {
            u64 vt = *(u64*)obj;
            if (OKP(vt + 8, 8)) {
                u64 fn = *(u64*)(vt + 8);
                if (OKP(fn, 1)) { const char* w = ((const char*(*)(void*))fn)((void*)obj); if (OKP((u64)w, 1)) { char u[300]; int k = 0; const char* h2 = "[Windows] what(): "; while (*h2) u[k++] = *h2++; for (int j = 0; j < 250 && w[j]; j++) u[k++] = w[j]; u[k++] = '\n'; u[k] = 0; OutputDebugStringA(u); } }
            }
        }
    }
#endif
#ifdef _WIN64
    if (ep->ContextRecord) {   /* Fehlersuche (nur serielle Fehlersuch-Ausgabe): Ruecksprungadressen ins Programmabbild auf dem Stapel */
        char s2[400]; int m = 0; const char* t8 = "[Windows] Stapel:"; while (*t8) s2[m++] = *t8++;
        u64 basis = (u64)GetModuleHandleA(0); u64 sp = ep->ContextRecord->Rsp; int k = 0;
        IMAGE_NT_HEADERS* nt = basis ? (IMAGE_NT_HEADERS*)(basis + ((IMAGE_DOS_HEADER*)basis)->e_lfanew) : 0; u64 gr = nt ? nt->OptionalHeader.SizeOfImage : 0;
        MEMORY_BASIC_INFORMATION mb;
        if (gr && sp && VirtualQuery((void*)sp, &mb, sizeof mb) && mb.State == MEM_COMMIT)
            for (u64 a = sp; a + 8 <= (u64)mb.BaseAddress + mb.RegionSize && a < sp + 0x3000 && k < 20; a += 8) { u64 v = *(u64*)a; if (v > basis && v < basis + gr) { s2[m++] = ' '; hex_ausgeben(s2 + m, v - basis, 8); m += 8; k++; } }
        { const char* t9 = " | rax="; while (*t9) s2[m++] = *t9++; hex_ausgeben(s2 + m, ep->ContextRecord->Rax, 16); m += 16;
          t9 = " rcx="; while (*t9) s2[m++] = *t9++; hex_ausgeben(s2 + m, ep->ContextRecord->Rcx, 16); m += 16;
          t9 = " r14="; while (*t9) s2[m++] = *t9++; hex_ausgeben(s2 + m, ep->ContextRecord->R14, 16); m += 16;
          t9 = " rdi="; while (*t9) s2[m++] = *t9++; hex_ausgeben(s2 + m, ep->ContextRecord->Rdi, 16); m += 16; }
        s2[m++] = '\n'; s2[m] = 0; OutputDebugStringA(s2);
        /* Zeichenketten, auf die Stapelwerte zeigen (Fehlermeldungen/Dateinamen) */
        if (sp && VirtualQuery((void*)sp, &mb, sizeof mb) && mb.State == MEM_COMMIT) {
            int cnt = 0;
            for (u64 a = sp; a + 8 <= (u64)mb.BaseAddress + mb.RegionSize && a < sp + 0x1800 && cnt < 14; a += 8) {
                u64 v = *(u64*)a; MEMORY_BASIC_INFORMATION m2;
                if (v < 0x180000000ULL || (v >= (u64)mb.BaseAddress && v < (u64)mb.BaseAddress + mb.RegionSize)) continue;
                if (!VirtualQuery((void*)v, &m2, sizeof m2) || m2.State != MEM_COMMIT || v + 64 > (u64)m2.BaseAddress + m2.RegionSize) continue;
                const unsigned char* c = (const unsigned char*)v; int na = 0, nw = 0;
                while (na < 60 && c[na] >= 32 && c[na] < 127) na++;
                while (nw < 60 && c[nw * 2 + 1] == 0 && c[nw * 2] >= 32 && c[nw * 2] < 127) nw++;
                if (na < 8 && nw < 8) continue;
                char u[200]; int k2 = 0; const char* h = "[Windows] Str "; while (*h) u[k2++] = *h++;
                if (nw >= 8 && nw > na) for (int j = 0; j < nw; j++) u[k2++] = (char)c[j * 2]; else for (int j = 0; j < na; j++) u[k2++] = (char)c[j];
                u[k2++] = '\n'; u[k2] = 0; OutputDebugStringA(u); cnt++;
            }
        }
    }
#endif
    /* Eigener Filter des Programms (Chromium/crashpad): Angaben nur in die Fehlersuch-Ausgabe, dann wie bisher ihm ueberlassen */
    if (g_ufilter) { z[n] = 0; OutputDebugStringA(z); LONG r = g_ufilter(ep); if (r != EXCEPTION_CONTINUE_SEARCH) return r; }
    DWORD w; WriteFile(GetStdHandle(STD_ERROR_HANDLE), z, (DWORD)n, &w, 0);
    return EXCEPTION_EXECUTE_HANDLER;
}

/* Einsprung fuer Hardware-Fehler (vom Kern angesprungen; rcx = Record, rdx = Kontext; die Rueckkehradresse ist 0) */
__attribute__((noinline)) void w95_KiUserExceptionDispatcher(EXCEPTION_RECORD* rec, CONTEXT* ctx) {
    struct dframe d; d.prev = dlist_holen(); d.ctx = ctx; d.entpackt_rsp = (u64)rec - 0x20;
    dlist_setzen(&d);
    int ok = dispatch(rec, ctx, 0);
    dlist_setzen(d.prev);
    if (ok) w95_RtlRestoreContext(ctx, rec);
    EXCEPTION_POINTERS ep = { rec, ctx };
    LONG r = w95_UnhandledExceptionFilter(&ep);
    if (r == EXCEPTION_CONTINUE_EXECUTION) w95_RtlRestoreContext(ctx, rec);
    ExitProcess(rec->ExceptionCode);
}

/* Software-Ausnahmen */
void w95_RaiseException(DWORD code, DWORD flags, DWORD n, const ULONG_PTR* args);
static void raise_ab(EXCEPTION_RECORD* rec, CONTEXT* c /* Kontext des Aufrufers */) {
    int ok = dispatch(rec, c, (u64)(void*)w95_RaiseException);
    if (ok) w95_RtlRestoreContext(c, rec);
    EXCEPTION_POINTERS ep = { rec, c };
    LONG r = w95_UnhandledExceptionFilter(&ep);
    if (r == EXCEPTION_CONTINUE_EXECUTION) w95_RtlRestoreContext(c, rec);
    ExitProcess(rec->ExceptionCode);
}
static inline __attribute__((always_inline)) void aufrufer_kontext(CONTEXT* c) {   /* aktueller Kontext, einen Rahmen hoeher gerechnet (= Aufrufer der aufrufenden Funktion) */
    w95_RtlCaptureContext(c);
    u64 base; PRUNTIME_FUNCTION rf = w95_RtlLookupFunctionEntry(c->Rip, &base, 0);
    if (rf) w95_RtlVirtualUnwind(0, base, c->Rip, rf, c, 0, 0, 0); else { c->Rip = *(u64*)CTX_RSP(c); CTX_RSP(c) += 8; }
}
__attribute__((noinline)) void w95_RtlRaiseException(EXCEPTION_RECORD* rec) {
    CONTEXT c; aufrufer_kontext(&c);
    rec->ExceptionAddress = (PVOID)c.Rip;
    raise_ab(rec, &c);
}
__attribute__((noinline)) void w95_RaiseException(DWORD code, DWORD flags, DWORD n, const ULONG_PTR* args) {
    EXCEPTION_RECORD rec; memset(&rec, 0, sizeof rec);
    rec.ExceptionCode = code; rec.ExceptionFlags = flags & EXCEPTION_NONCONTINUABLE;
    if (n > EXCEPTION_MAXIMUM_PARAMETERS) n = EXCEPTION_MAXIMUM_PARAMETERS;
    rec.NumberParameters = n; for (DWORD i = 0; i < n && args; i++) rec.ExceptionInformation[i] = args[i];
    CONTEXT c; aufrufer_kontext(&c);
    rec.ExceptionAddress = (PVOID)c.Rip;
    raise_ab(&rec, &c);
}

/* ───── RtlUnwindEx ───── */
__attribute__((noinline)) void w95_RtlUnwindEx(PVOID target, PVOID target_ip, PEXCEPTION_RECORD rec_in, PVOID retval, PCONTEXT orig, PUNWIND_HISTORY_TABLE hist) {
    (void)orig;
    EXCEPTION_RECORD lokal; PEXCEPTION_RECORD rec = rec_in;
    if (!rec) { memset(&lokal, 0, sizeof lokal); lokal.ExceptionCode = 0xC0000027; rec = &lokal; }
    rec->ExceptionFlags |= EH_UNWINDING;
    if (!target) rec->ExceptionFlags |= EH_EXIT_UNWIND;
    CONTEXT cur, next; aufrufer_kontext(&cur);
    for (int tiefe = 0; tiefe < 100000; tiefe++) {
        u64 base = 0; PRUNTIME_FUNCTION rf = w95_RtlLookupFunctionEntry(cur.Rip, &base, 0);
        next = cur;
        if (!rf) {
            if (!CTX_RSP(&next)) break;
            next.Rip = *(u64*)CTX_RSP(&next); CTX_RSP(&next) += 8;
        } else {
            PVOID hd = 0; DWORD64 est = 0;
            PEXCEPTION_ROUTINE h = w95_RtlVirtualUnwind(UNW_FLAG_UHANDLER, base, cur.Rip, rf, &next, &hd, &est, 0);
            int ziel = target && est == (u64)target;
            if (ziel) rec->ExceptionFlags |= EH_TARGET_UNWIND;
            if (h) {
                DISPATCHER_CONTEXT dc; memset(&dc, 0, sizeof dc);
                dc.ControlPc = cur.Rip; dc.ImageBase = base; dc.FunctionEntry = rf; dc.EstablisherFrame = est; dc.TargetIp = (u64)target_ip;
                dc.ContextRecord = &cur; dc.LanguageHandler = h; dc.HandlerData = hd; dc.HistoryTable = hist; dc.ScopeIndex = 0;
                h(rec, (PVOID)est, &cur, &dc);
            }
            if (ziel) {
                rec->ExceptionFlags &= ~(DWORD)EH_TARGET_UNWIND;
                cur.Rip = (u64)target_ip; REG(&cur, 0) = (u64)retval;
                cur.ContextFlags |= 0x10000F;
                /* STATUS_UNWIND_CONSOLIDATE (MSVC-C++, FH4): der Zielrahmen ist erreicht; statt bei TargetIp weiterzulaufen, ruft Windows die
                 * mitgegebene Funktion (ExceptionInformation[0], sie fuehrt den catch-Block aus) auf; ihr Ergebnis ist die neue Ausfuehrungsadresse. */
                if (rec->ExceptionCode == 0x80000029 && rec->NumberParameters >= 1 && rec->ExceptionInformation[0]) {
                    rec->ExceptionInformation[10] = (ULONG_PTR)&cur;
                    cur.Rip = (u64)((PVOID (CALLBACK*)(PEXCEPTION_RECORD))rec->ExceptionInformation[0])(rec);
                }
                w95_RtlRestoreContext(&cur, rec);
            }
        }
        if (dispatcher_ausgang(&next)) { cur = next; continue; }
        if (next.Rip == 0 || CTX_RSP(&next) <= CTX_RSP(&cur)) break;
        cur = next;
    }
    if (!target) return;
    /* Zielrahmen nicht gefunden: wie Windows ein Fehler */
    ExitProcess(0xC0000028);
}
__attribute__((noinline)) void w95_RtlUnwind(PVOID target, PVOID ip, PEXCEPTION_RECORD rec, PVOID retval) { w95_RtlUnwindEx(target, ip, rec, retval, 0, 0); }

/* ───── __C_specific_handler ───── */
typedef struct { uint32_t Begin, End, Handler, Target; } SCOPE;
typedef struct { uint32_t Count; SCOPE Rec[1]; } SCOPETAB;
typedef LONG (*FILTERFN)(EXCEPTION_POINTERS*, PVOID);
typedef void (*FINALFN)(BOOLEAN, PVOID);
EXCEPTION_DISPOSITION w95___C_specific_handler(EXCEPTION_RECORD* rec, PVOID estab, CONTEXT* ctx, DISPATCHER_CONTEXT* dc) {
    SCOPETAB* t = (SCOPETAB*)dc->HandlerData;
    u64 base = dc->ImageBase, pc = dc->ControlPc - base;
    if (rec->ExceptionFlags & (EH_UNWINDING | EH_EXIT_UNWIND)) {
        for (ULONG i = dc->ScopeIndex; i < t->Count; i++) {
            SCOPE* s = &t->Rec[i];
            if (pc >= s->Begin && pc < s->End) {
                if ((rec->ExceptionFlags & EH_TARGET_UNWIND) && dc->TargetIp == base + s->Target && s->Target) return ExceptionContinueSearch;
                if (s->Target == 0) { dc->ScopeIndex = i + 1; ((FINALFN)(base + s->Handler))(TRUE, estab); }
            }
        }
        return ExceptionContinueSearch;
    }
    for (ULONG i = dc->ScopeIndex; i < t->Count; i++) {
        SCOPE* s = &t->Rec[i];
        if (pc >= s->Begin && pc < s->End && s->Target) {
            LONG r;
            if (s->Handler == 1) r = EXCEPTION_EXECUTE_HANDLER;
            else { EXCEPTION_POINTERS ep = { rec, ctx }; r = ((FILTERFN)(base + s->Handler))(&ep, estab); }
            if (r < 0) return ExceptionContinueExecution;
            if (r > 0) { w95_RtlUnwindEx(estab, (PVOID)(base + s->Target), rec, (PVOID)(ULONG_PTR)rec->ExceptionCode, dc->ContextRecord, dc->HistoryTable); }
        }
    }
    return ExceptionContinueSearch;
}

/* ───── Sonstiges ───── */
USHORT w95_RtlCaptureStackBackTrace(ULONG skip, ULONG n, PVOID* out, PULONG hash) {
    CONTEXT c; w95_RtlCaptureContext(&c); USHORT k = 0; ULONG s = 0;
    if (hash) *hash = 0;
    for (int tiefe = 0; tiefe < 256 && k < n; tiefe++) {
        u64 base; PRUNTIME_FUNCTION rf = w95_RtlLookupFunctionEntry(c.Rip, &base, 0);
        if (rf) w95_RtlVirtualUnwind(0, base, c.Rip, rf, &c, 0, 0, 0); else { if (!CTX_RSP(&c)) break; c.Rip = *(u64*)CTX_RSP(&c); CTX_RSP(&c) += 8; }
        if (!c.Rip) break;
        if (s++ >= skip) out[k++] = (PVOID)c.Rip;
    }
    return k;
}
PVOID w95_RtlGetCallersAddress_dummy;
void w95__local_unwind(PVOID frame, PVOID ip) { w95_RtlUnwindEx(frame, ip, 0, 0, 0, 0); }

/* ───── setjmp / longjmp (x64-Format von msvcrt: _JUMP_BUFFER) ───── */
__asm__(
    ".text\n.globl w95___intrinsic_setjmp\n.globl w95___intrinsic_setjmpex\n.globl w95__setjmpex\n.globl w95__setjmp\n.def w95__setjmp; .scl 2; .type 32; .endef\n"
    "w95__setjmp:\nw95___intrinsic_setjmp:\nw95___intrinsic_setjmpex:\nw95__setjmpex:\n.intel_syntax noprefix\n"
    "  mov [rcx], rdx\n"            /* Frame (zweites Argument; kann beliebig sein) */
    "  mov [rcx+8], rbx\n  lea rax, [rsp+8]\n  mov [rcx+16], rax\n  mov [rcx+24], rbp\n  mov [rcx+32], rsi\n  mov [rcx+40], rdi\n"
    "  mov [rcx+48], r12\n  mov [rcx+56], r13\n  mov [rcx+64], r14\n  mov [rcx+72], r15\n"
    "  mov rax, [rsp]\n  mov [rcx+80], rax\n"
    "  stmxcsr [rcx+88]\n  fnstcw [rcx+92]\n"
    "  movdqu [rcx+96], xmm6\n  movdqu [rcx+112], xmm7\n  movdqu [rcx+128], xmm8\n  movdqu [rcx+144], xmm9\n  movdqu [rcx+160], xmm10\n"
    "  movdqu [rcx+176], xmm11\n  movdqu [rcx+192], xmm12\n  movdqu [rcx+208], xmm13\n  movdqu [rcx+224], xmm14\n  movdqu [rcx+240], xmm15\n"
    "  xor eax, eax\n  ret\n"
    ".att_syntax prefix\n"
    ".globl w95_longjmp\n.def w95_longjmp; .scl 2; .type 32; .endef\n"
    "w95_longjmp:\n.intel_syntax noprefix\n"
    "  mov eax, edx\n  test eax, eax\n  jnz 1f\n  inc eax\n1:\n"
    "  mov rbx, [rcx+8]\n  mov rsp, [rcx+16]\n  mov rbp, [rcx+24]\n  mov rsi, [rcx+32]\n  mov rdi, [rcx+40]\n"
    "  mov r12, [rcx+48]\n  mov r13, [rcx+56]\n  mov r14, [rcx+64]\n  mov r15, [rcx+72]\n"
    "  ldmxcsr [rcx+88]\n  fldcw [rcx+92]\n"
    "  movdqu xmm6, [rcx+96]\n  movdqu xmm7, [rcx+112]\n  movdqu xmm8, [rcx+128]\n  movdqu xmm9, [rcx+144]\n  movdqu xmm10, [rcx+160]\n"
    "  movdqu xmm11, [rcx+176]\n  movdqu xmm12, [rcx+192]\n  movdqu xmm13, [rcx+208]\n  movdqu xmm14, [rcx+224]\n  movdqu xmm15, [rcx+240]\n"
    "  jmp [rcx+80]\n"
    ".att_syntax prefix\n"
);
int w95__setjmp(void* jb, void* frame);
void w95_longjmp(void* jb, int v);

/* ───── MSVC-C++-Ausnahmen: Werfen (die Behandlung kommt aus einer vorhandenen vcruntime140.dll; ohne sie laufen Ausnahmen bis zum Programmende durch) ───── */
static void* g_cur_exc[2];
void** w95___current_exception(void) { return &g_cur_exc[0]; }
void** w95___current_exception_context(void) { return &g_cur_exc[1]; }
__attribute__((noinline)) void w95__CxxThrowException(void* obj, void* info) {
    ULONG_PTR a[4]; HMODULE m = 0; u64 base = 0; extern IMAGE_DOS_HEADER __ImageBase; (void)m; base = (u64)&__ImageBase;
    /* Abbildbasis des Moduls, in dem die Wurfinformation liegt */
    { PRUNTIME_FUNCTION rf; u64 b2 = 0; rf = w95_RtlLookupFunctionEntry((u64)__builtin_return_address(0), &b2, 0); if (rf) base = b2; }
    a[0] = 0x19930520; a[1] = (ULONG_PTR)obj; a[2] = (ULONG_PTR)info; a[3] = (ULONG_PTR)base;
    w95_RaiseException(0xE06D7363, EXCEPTION_NONCONTINUABLE, 4, a);
}
EXCEPTION_DISPOSITION w95___CxxFrameHandler3(EXCEPTION_RECORD* rec, PVOID frame, CONTEXT* ctx, DISPATCHER_CONTEXT* dc) { (void)rec; (void)frame; (void)ctx; (void)dc; return ExceptionContinueSearch; }
EXCEPTION_DISPOSITION w95___CxxFrameHandler4(EXCEPTION_RECORD* rec, PVOID frame, CONTEXT* ctx, DISPATCHER_CONTEXT* dc) { (void)rec; (void)frame; (void)ctx; (void)dc; return ExceptionContinueSearch; }
