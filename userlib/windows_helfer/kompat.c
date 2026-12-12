/* SPDX-License-Identifier: MPL-2.0
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
/* w95crt.dll (x64 und x86): Funktionen, die Chromium/Electron-Programme (z. B. claude.exe) importieren und die es noch
 * nicht gab. Jede Funktion tut, was unter Win95OS sinnvoll geht; wo es nichts zu tun gibt, steht der Grund dabei.
 *  - Einmal-Initialisierung, Wartefunktionen ueber Threads (RegisterWaitForSingleObject, QueueUserWorkItem)
 *  - Prozessangaben (eigener Prozess), Speicherfunktionen fuer den eigenen Prozess (VirtualAllocEx & Co. mit
 *    GetCurrentProcess()), Datei-Sperren (es gibt nur einen Benutzer pro Datei: Sperren gelingen ohne Wirkung)
 *  - Jobobjekte (ohne Wirkung: Win95OS begrenzt Prozesse nicht ueber Jobs), Energieanforderungen (ohne Wirkung)
 *  - serielle Schnittstellen: es gibt keine COM-Anschluesse -> Fehler ERROR_INVALID_HANDLE
 *  - WINMM-MIDI/Wave: keine Geraete (0) -> MMSYSERR_NODRIVER; Ton laeuft ueber WASAPI
 *  - WS2_32: Ereignisobjekte, GetAddrInfoExW (ueber GetAddrInfoW), Namensdienst-Suche (nicht vorhanden)
 *  - CRYPT32: CryptProtectData/UnprotectData speichern die Daten OHNE Verschluesselung (Win95OS hat keinen
 *    Benutzerschluessel wie DPAPI) - ehrlich vermerkt; Zertifikatfunktionen ohne Zertifikatsspeicher
 *  - ntdll: NtQueryInformationProcess (Grundangaben, Debug-Port), RtlInitUnicodeString, RtlGetLastNtStatus */
#define _WIN32_WINNT 0x0A00
#include <windows.h>
#include <stdint.h>
#include <stddef.h>
#include <string.h>
#include <wchar.h>
#include <stdio.h>

#define W WINAPI
static int ist_ich(HANDLE p) { return p == GetCurrentProcess() || GetProcessId(p) == GetCurrentProcessId(); }

/* ───── Einmal-Initialisierung ───── */
typedef BOOL (CALLBACK* einmal_fn)(void*, void*, void**);
BOOL W w95_InitOnceExecuteOnce(void* io, einmal_fn fn, void* par, void** ctx) {
    volatile LONG_PTR* z = (volatile LONG_PTR*)io;   /* 0 = neu, 1 = laeuft, sonst 2|Kontext */
    for (;;) {
        LONG_PTR v = *z;
        if (v & 2) { if (ctx) *ctx = (void*)(v & ~(LONG_PTR)3); return TRUE; }
        if (v == 0 && InterlockedCompareExchangePointer((void* volatile*)z, (void*)1, 0) == 0) {
            void* c = 0; BOOL ok = fn(io, par, &c);
            if (!ok) { InterlockedExchangePointer((void* volatile*)z, 0); return FALSE; }
            InterlockedExchangePointer((void* volatile*)z, (void*)(((LONG_PTR)c & ~(LONG_PTR)3) | 2));
            if (ctx) *ctx = c; return TRUE;
        }
        Sleep(0);
    }
}

/* ───── Warten in Threads ───── */
struct warte { HANDLE h; WAITORTIMERCALLBACK cb; void* ctx; DWORD ms; ULONG fl; volatile LONG ende; HANDLE thr; };
static DWORD W warte_thread(void* p) {
    struct warte* w = p;
    while (!w->ende) {
        DWORD r = WaitForSingleObject(w->h, w->ms);
        if (w->ende) break;
        w->cb(w->ctx, r == WAIT_TIMEOUT);
        if (w->fl & 8 /* WT_EXECUTEONLYONCE */) break;
        if (r == WAIT_TIMEOUT && w->ms == INFINITE) break;
    }
    return 0;
}
BOOL W w95_RegisterWaitForSingleObject(HANDLE* neu, HANDLE h, WAITORTIMERCALLBACK cb, void* ctx, ULONG ms, ULONG fl) {
    struct warte* w = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, sizeof *w); if (!w || !neu) return FALSE;
    w->h = h; w->cb = cb; w->ctx = ctx; w->ms = ms; w->fl = fl;
    w->thr = CreateThread(0, 0, warte_thread, w, 0, 0);
    if (!w->thr) { HeapFree(GetProcessHeap(), 0, w); return FALSE; }
    *neu = (HANDLE)w; return TRUE;
}
BOOL W w95_UnregisterWaitEx(HANDLE wh, HANDLE fertig) {
    struct warte* w = (struct warte*)wh; if (!w) return FALSE;
    w->ende = 1;
    /* der Thread wartet evtl. noch auf das Objekt: nicht blockieren (Speicher bleibt, bis er endet) */
    if (fertig == INVALID_HANDLE_VALUE) WaitForSingleObject(w->thr, 50);
    else if (fertig) SetEvent(fertig);
    CloseHandle(w->thr);
    return TRUE;
}
BOOL W w95_UnregisterWait(HANDLE wh) { return w95_UnregisterWaitEx(wh, 0); }
struct arbeit { LPTHREAD_START_ROUTINE fn; void* ctx; };
static DWORD W arbeit_thread(void* p) { struct arbeit a = *(struct arbeit*)p; HeapFree(GetProcessHeap(), 0, p); return a.fn(a.ctx); }
BOOL W w95_QueueUserWorkItem(LPTHREAD_START_ROUTINE fn, void* ctx, ULONG fl) {
    (void)fl;
    struct arbeit* a = HeapAlloc(GetProcessHeap(), 0, sizeof *a); if (!a) return FALSE;
    a->fn = fn; a->ctx = ctx;
    HANDLE t = CreateThread(0, 0, arbeit_thread, a, 0, 0); if (!t) { HeapFree(GetProcessHeap(), 0, a); return FALSE; }
    CloseHandle(t); return TRUE;
}

/* ───── Prozesse, Threads ───── */
BOOL W w95_CheckRemoteDebuggerPresent(HANDLE p, BOOL* d) { (void)p; if (!d) return FALSE; *d = FALSE; return TRUE; }
DWORD W w95_GetPriorityClass(HANDLE p) { (void)p; return NORMAL_PRIORITY_CLASS; }
BOOL W w95_GetProcessHandleCount(HANDLE p, DWORD* n) { (void)p; if (n) *n = 64; return TRUE; }   /* keine Zaehlung: ungefaehrer Wert */
BOOL W w95_GetProcessInformation(HANDLE p, int k, void* b, DWORD n) { (void)p; (void)k; if (b) memset(b, 0, n); SetLastError(ERROR_NOT_SUPPORTED); return FALSE; }
BOOL W w95_SetProcessInformation(HANDLE p, int k, void* b, DWORD n) { (void)p; (void)k; (void)b; (void)n; return TRUE; }   /* Energie-/Speicherprioritaet: ohne Wirkung */
BOOL W w95_SetThreadInformation(HANDLE t, int k, void* b, DWORD n) { (void)t; (void)k; (void)b; (void)n; return TRUE; }
BOOL W w95_GetProcessIoCounters(HANDLE p, IO_COUNTERS* c) { (void)p; if (c) memset(c, 0, sizeof *c); return TRUE; }
BOOL W w95_GetProcessMitigationPolicy(HANDLE p, int k, void* b, SIZE_T n) { (void)p; (void)k; if (b) memset(b, 0, n); return TRUE; }   /* keine Schutzrichtlinien aktiv */
BOOL W w95_SetProcessMitigationPolicy(int k, void* b, SIZE_T n) { (void)k; (void)b; (void)n; return TRUE; }
BOOL W w95_SetProcessShutdownParameters(DWORD l, DWORD f) { (void)l; (void)f; return TRUE; }
BOOL W w95_GetThreadPriorityBoost(HANDLE t, BOOL* aus) { (void)t; if (aus) *aus = FALSE; return TRUE; }
/* IsThreadAFiber: faser.c */
BOOL W w95_GetProductInfo(DWORD a, DWORD b, DWORD c, DWORD d, DWORD* t) { (void)a; (void)b; (void)c; (void)d; if (t) *t = 0x30; return TRUE; }   /* PRODUCT_PROFESSIONAL */
BOOL W w95_QueryFullProcessImageNameW(HANDLE p, DWORD fl, wchar_t* b, DWORD* n) {
    (void)fl;
    if (!ist_ich(p) || !b || !n) { SetLastError(ERROR_ACCESS_DENIED); return FALSE; }
    DWORD k = GetModuleFileNameW(0, b, *n); if (!k || k >= *n) { SetLastError(ERROR_INSUFFICIENT_BUFFER); return FALSE; }
    *n = k; return TRUE;
}
static ULONG64 tsc(void) { return __builtin_ia32_rdtsc(); }
BOOL W w95_QueryProcessCycleTime(HANDLE p, ULONG64* c) { (void)p; if (c) *c = tsc(); return TRUE; }
BOOL W w95_QueryThreadCycleTime(HANDLE t, ULONG64* c) { (void)t; if (c) *c = tsc(); return TRUE; }
BOOL W w95_GetCurrentThreadStackLimits(ULONG_PTR* lo, ULONG_PTR* hi) {
    MEMORY_BASIC_INFORMATION m; volatile int x = 0;
    NT_TIB* tib = (NT_TIB*)NtCurrentTeb();
    if (lo) *lo = VirtualQuery((void*)&x, &m, sizeof m) ? (ULONG_PTR)m.AllocationBase : (ULONG_PTR)tib->StackLimit;
    if (hi) *hi = (ULONG_PTR)tib->StackBase;
    return TRUE;
}
BOOL W w95_GetLogicalProcessorInformation(SYSTEM_LOGICAL_PROCESSOR_INFORMATION* b, DWORD* n) {
    SYSTEM_INFO si; GetSystemInfo(&si); DWORD k = si.dwNumberOfProcessors ? si.dwNumberOfProcessors : 1;
    DWORD need = (k + 1) * (DWORD)sizeof *b;
    if (!n) { SetLastError(ERROR_INVALID_PARAMETER); return FALSE; }
    if (!b || *n < need) { *n = need; SetLastError(ERROR_INSUFFICIENT_BUFFER); return FALSE; }
    memset(b, 0, need);
    for (DWORD i = 0; i < k; i++) { b[i].ProcessorMask = (ULONG_PTR)1 << i; b[i].Relationship = RelationProcessorCore; }
    b[k].ProcessorMask = ((ULONG_PTR)1 << k) - 1; b[k].Relationship = RelationNumaNode;
    *n = need; return TRUE;
}
BOOL W w95_GetLogicalProcessorInformationEx(int rel, SYSTEM_LOGICAL_PROCESSOR_INFORMATION_EX* b, DWORD* n) {
    SYSTEM_INFO si; GetSystemInfo(&si); DWORD k = si.dwNumberOfProcessors ? si.dwNumberOfProcessors : 1;
    int kerne = (rel == RelationProcessorCore || rel == RelationAll);
    DWORD groesse = (DWORD)(offsetof(SYSTEM_LOGICAL_PROCESSOR_INFORMATION_EX, Processor) + sizeof(PROCESSOR_RELATIONSHIP));
    DWORD need = kerne ? k * groesse : 0;
    if (!n) { SetLastError(ERROR_INVALID_PARAMETER); return FALSE; }
    if (!b || *n < need) { *n = need; SetLastError(ERROR_INSUFFICIENT_BUFFER); return FALSE; }
    memset(b, 0, need);
    for (DWORD i = 0; kerne && i < k; i++) {
        SYSTEM_LOGICAL_PROCESSOR_INFORMATION_EX* e = (void*)((char*)b + i * groesse);
        e->Relationship = RelationProcessorCore; e->Size = groesse;
        e->Processor.GroupCount = 1; e->Processor.GroupMask[0].Mask = (KAFFINITY)1 << i; e->Processor.GroupMask[0].Group = 0;
    }
    *n = need; return TRUE;
}
WORD W w95_GetMaximumProcessorGroupCount(void) { return 1; }
BOOL W w95_GetThreadGroupAffinity(HANDLE t, GROUP_AFFINITY* g) {
    (void)t; if (!g) return FALSE;
    SYSTEM_INFO si; GetSystemInfo(&si); memset(g, 0, sizeof *g);
    g->Mask = si.dwNumberOfProcessors >= 64 ? ~(KAFFINITY)0 : (((KAFFINITY)1 << si.dwNumberOfProcessors) - 1); return TRUE;
}
HANDLE W w95_CreateRemoteThread(HANDLE p, SECURITY_ATTRIBUTES* sa, SIZE_T st, LPTHREAD_START_ROUTINE fn, void* par, DWORD fl, DWORD* id) {
    if (!ist_ich(p)) { SetLastError(ERROR_ACCESS_DENIED); return 0; }   /* in fremde Prozesse: nicht moeglich */
    return CreateThread(sa, st, fn, par, fl, id);
}
HANDLE W w95_CreateRemoteThreadEx(HANDLE p, SECURITY_ATTRIBUTES* sa, SIZE_T st, LPTHREAD_START_ROUTINE fn, void* par, DWORD fl, void* attr, DWORD* id) { (void)attr; return w95_CreateRemoteThread(p, sa, st, fn, par, fl, id); }
BOOL W w95_FlushInstructionCache(HANDLE p, const void* a, SIZE_T n) { (void)p; (void)a; (void)n; return TRUE; }   /* x86: Befehls- und Datencache sind kohaerent (JIT-Uebersetzer wie SwiftShader rufen es trotzdem) */
BOOL W w95_Wow64GetThreadContext(HANDLE t, void* c) { (void)t; (void)c; SetLastError(ERROR_NOT_SUPPORTED); return FALSE; }
HRESULT W w95_WerRegisterRuntimeExceptionModule(const wchar_t* d, void* c) { (void)d; (void)c; return S_OK; }   /* kein Fehlerberichtsdienst */

/* ───── Speicher des eigenen Prozesses ───── */
void* W w95_VirtualAllocEx(HANDLE p, void* a, SIZE_T n, DWORD t, DWORD pr) { if (!ist_ich(p)) { SetLastError(ERROR_ACCESS_DENIED); return 0; } return VirtualAlloc(a, n, t, pr); }
BOOL W w95_VirtualFreeEx(HANDLE p, void* a, SIZE_T n, DWORD t) { if (!ist_ich(p)) { SetLastError(ERROR_ACCESS_DENIED); return FALSE; } return VirtualFree(a, n, t); }
BOOL W w95_VirtualProtectEx(HANDLE p, void* a, SIZE_T n, DWORD np, DWORD* alt) { if (!ist_ich(p)) { SetLastError(ERROR_ACCESS_DENIED); return FALSE; } return VirtualProtect(a, n, np, alt); }
SIZE_T W w95_VirtualQueryEx(HANDLE p, const void* a, MEMORY_BASIC_INFORMATION* m, SIZE_T n) { if (!ist_ich(p)) { SetLastError(ERROR_ACCESS_DENIED); return 0; } return VirtualQuery(a, m, n); }
BOOL W w95_ReadProcessMemory(HANDLE p, const void* a, void* b, SIZE_T n, SIZE_T* r) {
    if (!ist_ich(p)) { SetLastError(ERROR_ACCESS_DENIED); if (r) *r = 0; return FALSE; }
    memcpy(b, a, n); if (r) *r = n; return TRUE;
}
BOOL W w95_WriteProcessMemory(HANDLE p, void* a, const void* b, SIZE_T n, SIZE_T* r) {
    if (!ist_ich(p)) { SetLastError(ERROR_ACCESS_DENIED); if (r) *r = 0; return FALSE; }
    memcpy(a, b, n); if (r) *r = n; return TRUE;
}
BOOL W w95_VirtualLock(void* a, SIZE_T n) { (void)a; (void)n; return TRUE; }     /* keine Auslagerung: Speicher bleibt ohnehin im RAM */
BOOL W w95_VirtualUnlock(void* a, SIZE_T n) { (void)a; (void)n; return TRUE; }
DWORD W w95_DiscardVirtualMemory(void* a, SIZE_T n) { (void)a; (void)n; return ERROR_SUCCESS; }   /* Inhalt darf verworfen werden: wird behalten */
BOOL W w95_PrefetchVirtualMemory(HANDLE p, ULONG_PTR k, void* e, ULONG f) { (void)p; (void)k; (void)e; (void)f; return TRUE; }
SIZE_T W w95_HeapCompact(HANDLE h, DWORD f) { (void)h; (void)f; return 1u << 20; }
typedef struct { void* lpBaseOfDll; DWORD SizeOfImage; void* EntryPoint; } MODULEINFO_;
BOOL W w95_K32GetModuleInformation(HANDLE p, HMODULE m, MODULEINFO_* mi, DWORD n) {
    if (!ist_ich(p) || !mi || n < sizeof *mi) { SetLastError(ERROR_INVALID_PARAMETER); return FALSE; }
    if (!m) m = GetModuleHandleW(0);
    IMAGE_DOS_HEADER* d = (IMAGE_DOS_HEADER*)m; IMAGE_NT_HEADERS* nt = (IMAGE_NT_HEADERS*)((char*)m + d->e_lfanew);
    mi->lpBaseOfDll = m; mi->SizeOfImage = nt->OptionalHeader.SizeOfImage; mi->EntryPoint = (char*)m + nt->OptionalHeader.AddressOfEntryPoint;
    return TRUE;
}
typedef struct { DWORD cb; DWORD PageFaultCount; SIZE_T PeakWorkingSetSize, WorkingSetSize, QuotaPeakPagedPoolUsage, QuotaPagedPoolUsage,
                 QuotaPeakNonPagedPoolUsage, QuotaNonPagedPoolUsage, PagefileUsage, PeakPagefileUsage, PrivateUsage; } PMC_;
BOOL W w95_K32GetProcessMemoryInfo(HANDLE p, PMC_* c, DWORD n) {
    (void)p; if (!c || n < 40) return FALSE;
    memset(c, 0, n); c->cb = n;
    MEMORYSTATUSEX ms; ms.dwLength = sizeof ms;
    if (GlobalMemoryStatusEx(&ms)) { SIZE_T benutzt = (SIZE_T)((ms.ullTotalPhys - ms.ullAvailPhys) / 8); c->WorkingSetSize = c->PeakWorkingSetSize = benutzt; c->PagefileUsage = c->PrivateUsage = benutzt; }
    return TRUE;   /* Win95OS zaehlt den Speicher je Prozess nicht: Schaetzwert */
}
typedef struct { DWORD cb; SIZE_T CommitTotal, CommitLimit, CommitPeak, PhysicalTotal, PhysicalAvailable, SystemCache, KernelTotal, KernelPaged,
                 KernelNonpaged, PageSize; DWORD HandleCount, ProcessCount, ThreadCount; } PERFI_;
BOOL W w95_K32GetPerformanceInfo(PERFI_* pi, DWORD n) {
    if (!pi || n < sizeof *pi) return FALSE;
    memset(pi, 0, sizeof *pi); pi->cb = sizeof *pi;
    MEMORYSTATUSEX ms; ms.dwLength = sizeof ms; GlobalMemoryStatusEx(&ms);
    pi->PageSize = 4096; pi->PhysicalTotal = (SIZE_T)(ms.ullTotalPhys / 4096); pi->PhysicalAvailable = (SIZE_T)(ms.ullAvailPhys / 4096);
    pi->CommitLimit = pi->PhysicalTotal; pi->CommitTotal = pi->PhysicalTotal - pi->PhysicalAvailable; pi->CommitPeak = pi->CommitTotal;
    pi->HandleCount = 1000; pi->ProcessCount = 20; pi->ThreadCount = 100;
    return TRUE;
}
BOOL W w95_K32QueryWorkingSetEx(HANDLE p, void* b, DWORD n) {
    (void)p;   /* PSAPI_WORKING_SET_EX_INFORMATION: VirtualAddress, VirtualAttributes (Bit 0 = gueltig) */
    struct e { void* va; ULONG_PTR attr; } *x = b; DWORD k = n / sizeof *x;
    for (DWORD i = 0; i < k; i++) { MEMORY_BASIC_INFORMATION m; x[i].attr = (VirtualQuery(x[i].va, &m, sizeof m) && m.State == MEM_COMMIT) ? 1 : 0; }
    return TRUE;
}

/* ───── Jobobjekte, Energie ───── */
HANDLE W w95_CreateJobObjectW(SECURITY_ATTRIBUTES* sa, const wchar_t* n) { (void)n; return CreateEventW(sa, TRUE, FALSE, 0); }   /* Griff ohne Wirkung */
BOOL W w95_AssignProcessToJobObject(HANDLE j, HANDLE p) { (void)j; (void)p; return TRUE; }
BOOL W w95_SetInformationJobObject(HANDLE j, int k, void* b, DWORD n) { (void)j; (void)k; (void)b; (void)n; return TRUE; }
BOOL W w95_TerminateJobObject(HANDLE j, UINT c) { (void)j; (void)c; return TRUE; }
HANDLE W w95_PowerCreateRequest(void* ctx) { (void)ctx; return CreateEventW(0, TRUE, FALSE, 0); }
BOOL W w95_PowerSetRequest(HANDLE h, int t) { (void)h; (void)t; return TRUE; }   /* Win95OS geht nicht von selbst in den Ruhezustand */
BOOL W w95_PowerClearRequest(HANDLE h, int t) { (void)h; (void)t; return TRUE; }
BOOL W w95_GetSystemPowerStatus(SYSTEM_POWER_STATUS* s) {
    if (!s) return FALSE;
    memset(s, 0, sizeof *s); s->ACLineStatus = 1; s->BatteryFlag = 128; s->BatteryLifePercent = 255; s->BatteryLifeTime = (DWORD)-1; s->BatteryFullLifeTime = (DWORD)-1;
    return TRUE;   /* Netzbetrieb, kein Akku bekannt */
}

/* ───── Dateien ───── */
BOOL W w95_LockFile(HANDLE h, DWORD a, DWORD b, DWORD c, DWORD d) { (void)h; (void)a; (void)b; (void)c; (void)d; return TRUE; }
BOOL W w95_UnlockFile(HANDLE h, DWORD a, DWORD b, DWORD c, DWORD d) { (void)h; (void)a; (void)b; (void)c; (void)d; return TRUE; }
BOOL W w95_LockFileEx(HANDLE h, DWORD f, DWORD r, DWORD a, DWORD b, OVERLAPPED* o) { (void)h; (void)f; (void)r; (void)a; (void)b; (void)o; return TRUE; }
BOOL W w95_UnlockFileEx(HANDLE h, DWORD r, DWORD a, DWORD b, OVERLAPPED* o) { (void)h; (void)r; (void)a; (void)b; (void)o; return TRUE; }
HANDLE W w95_ReOpenFile(HANDLE h, DWORD acc, DWORD share, DWORD fl) {
    wchar_t p[MAX_PATH]; DWORD n = GetFinalPathNameByHandleW(h, p, MAX_PATH, 0);
    if (!n || n >= MAX_PATH) { SetLastError(ERROR_INVALID_HANDLE); return INVALID_HANDLE_VALUE; }
    return CreateFileW(p, acc, share, 0, OPEN_EXISTING, fl, 0);
}
UINT W w95_GetTempFileNameA(const char* pfad, const char* pre, UINT u, char* out) {
    static LONG z; UINT n = u ? u : (UINT)(GetTickCount() ^ (DWORD)InterlockedIncrement(&z)) & 0xFFFF;
    for (int i = 0; i < 65536; i++, n = (n + 1) & 0xFFFF) {
        if (!n) continue;
        snprintf(out, MAX_PATH, "%s\\%.3s%04X.tmp", pfad, pre ? pre : "", n);
        if (u) return n;
        HANDLE h = CreateFileA(out, GENERIC_WRITE, 0, 0, CREATE_NEW, 0, 0);
        if (h != INVALID_HANDLE_VALUE) { CloseHandle(h); return n; }
    }
    return 0;
}
/* C: und Z: sind Win95OS selbst ("WIN95OS"). Andere Laufwerke: Bezeichnung und Seriennummer vom Kern (w95k_Volume,
 * kernel/windows_geraet.c), dazu fuer alle das echte Dateisystem ("FAT32" oder "exFAT", Nov 2026; vorher immer "FAT32").
 * Faellt der Kern-Aufruf aus, gilt wie bisher der FAT32-Bootsektor ueber den Volume-Griff \\.\X:. */
struct w95_vol_info { char fs[8]; char bez[32]; DWORD seriennr; };
__declspec(dllimport) DWORD w95k_Volume(DWORD buchstabe, struct w95_vol_info* o);
BOOL W w95_GetVolumeInformationW(const wchar_t* w, wchar_t* name, DWORD nn, DWORD* ser, DWORD* maxk, DWORD* fl, wchar_t* fs, DWORD fsn) {
    wchar_t lw = L'C';
    if (w && w[0] && w[1] == L':') lw = w[0];
    else if (w && w[0] == L'\\' && w[1] == L'\\' && (w[2] == L'?' || w[2] == L'.') && w[3] == L'\\' && w[4] && w[5] == L':') lw = w[4];
    if (lw >= L'a' && lw <= L'z') lw = (wchar_t)(lw - 32);
    wchar_t bez[33] = L"WIN95OS"; DWORD sn = 0x95059505u; wchar_t fsname[8] = L"FAT32";
    struct w95_vol_info vi; memset(&vi, 0, sizeof vi);
    int kern = w95k_Volume((DWORD)lw, &vi) != 0;
    if (kern && vi.fs[0]) { int i = 0; for (; vi.fs[i] && i < 7; i++) fsname[i] = (wchar_t)(unsigned char)vi.fs[i]; fsname[i] = 0; }
    if (kern && !wcscmp(fsname, L"NETZ")) wcscpy(fsname, L"NTFS");   /* Netzlaufwerk: wie ein SMB-Freigabe-Volume */
    if (lw != L'C' && lw != L'Z') {
        if (!(GetLogicalDrives() & (1u << (lw - L'A')))) { SetLastError(ERROR_PATH_NOT_FOUND); return FALSE; }
        bez[0] = 0; sn = 0;
        if (kern) {
            int i = 0; for (; vi.bez[i] && i < 32; i++) bez[i] = (wchar_t)(unsigned char)vi.bez[i]; bez[i] = 0;
            sn = vi.seriennr;
        } else {
            wchar_t p[8] = L"\\\\.\\X:"; p[4] = lw;
            HANDLE h = CreateFileW(p, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, 0, OPEN_EXISTING, 0, 0);
            BYTE s[512]; DWORD r = 0;
            if (h != INVALID_HANDLE_VALUE) {
                if (ReadFile(h, s, 512, &r, 0) && r == 512 && s[510] == 0x55 && s[511] == 0xAA && s[0x42] == 0x29) {   /* FAT32-BPB */
                    memcpy(&sn, s + 0x43, 4);
                    int n = 11; while (n > 0 && s[0x47 + n - 1] == ' ') n--;
                    if (!(n == 7 && !memcmp(s + 0x47, "NO NAME", 7))) { for (int i = 0; i < n; i++) bez[i] = s[0x47 + i]; bez[n] = 0; }
                }
                CloseHandle(h);
            }
        }
    }
    if (name && nn) { wcsncpy(name, bez, nn); name[nn - 1] = 0; }
    if (ser) *ser = sn; if (maxk) *maxk = 255; if (fl) *fl = FILE_CASE_PRESERVED_NAMES | FILE_UNICODE_ON_DISK;
    if (fs && fsn) { wcsncpy(fs, fsname, fsn); fs[fsn - 1] = 0; }
    return TRUE;
}
BOOL W w95_GetNamedPipeClientProcessId(HANDLE h, ULONG* p) { (void)h; if (p) *p = GetCurrentProcessId(); return TRUE; }
BOOL W w95_GetNamedPipeServerProcessId(HANDLE h, ULONG* p) { (void)h; if (p) *p = GetCurrentProcessId(); return TRUE; }
BOOL W w95_TransactNamedPipe(HANDLE h, void* in, DWORD ni, void* out, DWORD no, DWORD* r, OVERLAPPED* o) {
    (void)o; DWORD w = 0;
    if (!WriteFile(h, in, ni, &w, 0)) return FALSE;
    return ReadFile(h, out, no, r, 0);
}
BOOL W w95_WriteConsoleInputW(HANDLE h, const void* r, DWORD n, DWORD* w) { (void)h; (void)r; (void)n; if (w) *w = 0; SetLastError(ERROR_NOT_SUPPORTED); return FALSE; }
BOOL W w95_EnumResourceNamesW(HMODULE m, const wchar_t* t, void* fn, LONG_PTR p) { (void)m; (void)t; (void)fn; (void)p; SetLastError(1813); return FALSE; }   /* ERROR_RESOURCE_TYPE_NOT_FOUND */

/* ───── serielle Schnittstellen: es gibt keine ───── */
#define KEIN_COM { SetLastError(ERROR_INVALID_HANDLE); return FALSE; }
BOOL W w95_ClearCommError(HANDLE h, DWORD* e, void* s) { (void)h; (void)e; (void)s; KEIN_COM }
BOOL W w95_EscapeCommFunction(HANDLE h, DWORD f) { (void)h; (void)f; KEIN_COM }
BOOL W w95_GetCommModemStatus(HANDLE h, DWORD* s) { (void)h; (void)s; KEIN_COM }
BOOL W w95_GetCommState(HANDLE h, void* d) { (void)h; (void)d; KEIN_COM }
BOOL W w95_SetCommState(HANDLE h, void* d) { (void)h; (void)d; KEIN_COM }
BOOL W w95_SetCommTimeouts(HANDLE h, void* t) { (void)h; (void)t; KEIN_COM }
BOOL W w95_PurgeComm(HANDLE h, DWORD f) { (void)h; (void)f; KEIN_COM }

/* ───── Sprache, Zeit ───── */
typedef BOOL (CALLBACK* loc_fn)(wchar_t*, DWORD, LPARAM);
BOOL W w95_EnumSystemLocalesEx(loc_fn fn, DWORD fl, LPARAM p, void* r) {
    (void)r; static const wchar_t* const l[] = { L"de-DE", L"en-US", 0 };
    for (int i = 0; l[i]; i++) if (!fn((wchar_t*)l[i], fl, p)) break;
    return TRUE;
}
int W w95_ResolveLocaleName(const wchar_t* n, wchar_t* b, int k) {
    const wchar_t* r = (n && n[0]) ? n : L"de-DE"; int l = (int)wcslen(r) + 1;
    if (!b || !k) return l; if (k < l) { SetLastError(ERROR_INSUFFICIENT_BUFFER); return 0; }
    wcscpy(b, r); return l;
}
LANGID W w95_GetUserDefaultLangID(void) { return 0x0407; }   /* de-DE, wie GetUserDefaultLocaleName */
LONG W w95_GetUserGeoID(DWORD k) { (void)k; return 94; }       /* Deutschland */
int W w95_GetGeoInfoW(LONG id, DWORD typ, wchar_t* b, int n, LANGID l) {
    (void)l; (void)typ;
    const wchar_t* v = id == 94 ? L"DE" : L"";
    int k = (int)wcslen(v) + 1; if (!b || !n) return k; if (n < k) return 0; wcscpy(b, v); return k;
}
static int zahl_kopie(const wchar_t* v, wchar_t* b, int n) {   /* Zahl unveraendert (ohne Tausendertrennung) */
    int k = (int)wcslen(v) + 1; if (!b || !n) return k; if (n < k) { SetLastError(ERROR_INSUFFICIENT_BUFFER); return 0; } wcscpy(b, v); return k;
}
int W w95_GetNumberFormatEx(const wchar_t* loc, DWORD f, const wchar_t* v, const void* fmt, wchar_t* b, int n) { (void)loc; (void)f; (void)fmt; return zahl_kopie(v, b, n); }
int W w95_GetCurrencyFormatEx(const wchar_t* loc, DWORD f, const wchar_t* v, const void* fmt, wchar_t* b, int n) {
    (void)loc; (void)f; (void)fmt; wchar_t t[128]; swprintf(t, 128, L"%ls \x20AC", v); return zahl_kopie(t, b, n);
}
DWORD W w95_GetDynamicTimeZoneInformation(DYNAMIC_TIME_ZONE_INFORMATION* d) {
    if (!d) return TIME_ZONE_ID_INVALID;
    memset(d, 0, sizeof *d);
    TIME_ZONE_INFORMATION t; DWORD r = GetTimeZoneInformation(&t);
    memcpy(d, &t, sizeof t); wcscpy(d->TimeZoneKeyName, L"UTC");
    return r;
}
BOOL W w95_TzSpecificLocalTimeToSystemTime(const TIME_ZONE_INFORMATION* tz, const SYSTEMTIME* l, SYSTEMTIME* u) {
    (void)tz; if (!l || !u) return FALSE; *u = *l; return TRUE;   /* Win95OS rechnet in UTC (GetTimeZoneInformation: Abstand 0) */
}

/* ───── WINMM: keine MIDI-/Wave-Geraete (Ton ueber WASAPI) ───── */
#define MM_KEIN 6   /* MMSYSERR_NODRIVER */
DWORD W w95_timeGetTime(void) { return GetTickCount(); }
UINT W w95_midiInGetNumDevs(void) { return 0; }
UINT W w95_midiOutGetNumDevs(void) { return 0; }
UINT W w95_waveInGetNumDevs(void) { return 0; }
UINT W w95_waveOutGetNumDevs(void) { return 0; }
#ifdef _WIN64   /* eine gemeinsame Fassung mit 5 Argumenten geht nur bei x64; unter x86 (stdcall) muss die Argumentzahl stimmen */
#define MMF(n) UINT W w95_##n(void* a, void* b, void* c, void* d, void* e) { (void)a; (void)b; (void)c; (void)d; (void)e; return MM_KEIN; }
MMF(midiInAddBuffer) MMF(midiInClose) MMF(midiInGetDevCapsW) MMF(midiInOpen) MMF(midiInPrepareHeader) MMF(midiInReset) MMF(midiInStart)
MMF(midiInUnprepareHeader) MMF(midiOutClose) MMF(midiOutGetDevCapsW) MMF(midiOutLongMsg) MMF(midiOutOpen) MMF(midiOutPrepareHeader)
MMF(midiOutReset) MMF(midiOutShortMsg) MMF(midiOutUnprepareHeader) MMF(waveOutClose) MMF(waveOutOpen) MMF(waveOutPause)
MMF(waveOutPrepareHeader) MMF(waveOutReset) MMF(waveOutRestart) MMF(waveOutUnprepareHeader) MMF(waveOutWrite)
#endif

/* ───── WS2_32 ───── */
static FARPROC ws(const char* n) { HMODULE m = GetModuleHandleA("ws2_32.dll"); if (!m) m = LoadLibraryA("ws2_32.dll"); return m ? GetProcAddress(m, n) : 0; }
HANDLE W w95_WSACreateEvent(void) { return CreateEventW(0, TRUE, FALSE, 0); }
BOOL W w95_WSASetEvent(HANDLE h) { return SetEvent(h); }
BOOL W w95_WSAResetEvent(HANDLE h) { return ResetEvent(h); }
DWORD W w95_WSAWaitForMultipleEvents(DWORD n, const HANDLE* h, BOOL alle, DWORD ms, BOOL al) { return WaitForMultipleObjectsEx(n, h, alle, ms, al); }
/* WSAEventSelect/WSAEnumNetworkEvents/WSACloseEvent: im Kern (windows_sock.c), mit Ereignisbuchfuehrung */
int W w95_WSADuplicateSocketW(UINT_PTR s, DWORD pid, void* i) { (void)s; (void)pid; (void)i; typedef void (WINAPI* sl)(int); sl f = (sl)ws("WSASetLastError"); if (f) f(10045); return -1; }   /* WSAEOPNOTSUPP */
int W w95_WSALookupServiceBeginW(void* q, DWORD f, HANDLE* h) { (void)q; (void)f; if (h) *h = 0; typedef void (WINAPI* sl)(int); sl s = (sl)ws("WSASetLastError"); if (s) s(10108); return -1; }   /* WSASERVICE_NOT_FOUND */
int W w95_WSALookupServiceNextW(HANDLE h, DWORD f, DWORD* n, void* r) { (void)h; (void)f; (void)n; (void)r; typedef void (WINAPI* sl)(int); sl s = (sl)ws("WSASetLastError"); if (s) s(10110); return -1; }   /* WSA_E_NO_MORE */
int W w95_WSALookupServiceEnd(HANDLE h) { (void)h; return 0; }
int W w95_WSASetServiceW(void* r, int op, DWORD f) { (void)r; (void)op; (void)f; typedef void (WINAPI* sl)(int); sl s = (sl)ws("WSASetLastError"); if (s) s(10108); return -1; }
int W w95_GetNameInfoW(const void* sa, int sl, wchar_t* host, DWORD hn, wchar_t* serv, DWORD sn, int fl) {
    char h[256] = "", s[32] = "";
    typedef int (WINAPI* gni)(const void*, int, char*, DWORD, char*, DWORD, int);
    gni f = (gni)ws("getnameinfo"); int r = f ? f(sa, sl, host ? h : 0, host ? sizeof h : 0, serv ? s : 0, serv ? sizeof s : 0, fl) : 11001;
    if (r) return r;
    if (host && hn) MultiByteToWideChar(CP_UTF8, 0, h, -1, host, (int)hn);
    if (serv && sn) MultiByteToWideChar(CP_UTF8, 0, s, -1, serv, (int)sn);
    return 0;
}
/* ADDRINFOEXW = ADDRINFOW + ai_blob/ai_bloblen/ai_provider vor ai_next */
typedef struct aiw_ { int fl, fam, typ, prot; size_t alen; wchar_t* name; struct sockaddr* addr; struct aiw_* next; } aiw_;
typedef struct aiex_ { int fl, fam, typ, prot; size_t alen; wchar_t* name; struct sockaddr* addr; void* blob; size_t bloblen; GUID* prov; struct aiex_* next; } aiex_;
int W w95_GetAddrInfoExW(const wchar_t* name, const wchar_t* dienst, DWORD ns, GUID* nsid, const aiex_* hint, aiex_** out,
                         void* tv, void* ov, void* cb, HANDLE* ch) {
    (void)ns; (void)nsid; (void)tv; (void)ch;
    if (ov || cb) return 10045;   /* asynchron: nicht umgesetzt (WSAEOPNOTSUPP) */
    typedef int (WINAPI* gai)(const wchar_t*, const wchar_t*, const aiw_*, aiw_**);
    typedef void (WINAPI* fai)(aiw_*);
    gai g = (gai)ws("GetAddrInfoW"); fai fr = (fai)ws("FreeAddrInfoW"); if (!g || !out) return 11003;
    aiw_ h, *res = 0; memset(&h, 0, sizeof h);
    if (hint) { h.fl = hint->fl; h.fam = hint->fam; h.typ = hint->typ; h.prot = hint->prot; }
    int r = g(name, dienst, hint ? &h : 0, &res); if (r) { *out = 0; return r; }
    aiex_* kopf = 0; aiex_** z = &kopf;
    for (aiw_* a = res; a; a = a->next) {
        aiex_* e = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, sizeof *e + a->alen); if (!e) break;
        e->fl = a->fl; e->fam = a->fam; e->typ = a->typ; e->prot = a->prot; e->alen = a->alen;
        e->addr = (struct sockaddr*)(e + 1); memcpy(e->addr, a->addr, a->alen);
        if (a->name) { size_t l = wcslen(a->name) + 1; e->name = HeapAlloc(GetProcessHeap(), 0, l * 2); if (e->name) memcpy(e->name, a->name, l * 2); }
        *z = e; z = &e->next;
    }
    if (fr) fr(res);
    *out = kopf; return kopf ? 0 : 11001;
}
void W w95_FreeAddrInfoExW(aiex_* a) { while (a) { aiex_* n = a->next; if (a->name) HeapFree(GetProcessHeap(), 0, a->name); HeapFree(GetProcessHeap(), 0, a); a = n; } }
int W w95_GetAddrInfoExCancel(HANDLE* h) { (void)h; return 10022; }   /* WSAEINVAL: es gibt keine laufende asynchrone Abfrage */

/* ───── CRYPT32 ───── */
typedef struct { DWORD n; BYTE* p; } BLOB_;
#define SCHUTZ_KOPF "W95OSDP1"   /* Kennung: Daten liegen unverschluesselt (kein Benutzerschluessel wie unter Windows DPAPI) */
BOOL W w95_CryptProtectData(BLOB_* in, const wchar_t* d, BLOB_* ent, void* r, void* pr, DWORD fl, BLOB_* out) {
    (void)d; (void)ent; (void)r; (void)pr; (void)fl;
    if (!in || !out) { SetLastError(ERROR_INVALID_PARAMETER); return FALSE; }
    out->n = in->n + 8; out->p = LocalAlloc(0, out->n); if (!out->p) return FALSE;
    memcpy(out->p, SCHUTZ_KOPF, 8); memcpy(out->p + 8, in->p, in->n); return TRUE;
}
BOOL W w95_CryptUnprotectData(BLOB_* in, wchar_t** d, BLOB_* ent, void* r, void* pr, DWORD fl, BLOB_* out) {
    (void)ent; (void)r; (void)pr; (void)fl; if (d) *d = 0;
    if (!in || !out || in->n < 8 || memcmp(in->p, SCHUTZ_KOPF, 8)) { SetLastError(ERROR_INVALID_DATA); return FALSE; }   /* fremde (Windows-)Daten: nicht lesbar */
    out->n = in->n - 8; out->p = LocalAlloc(0, out->n ? out->n : 1); if (!out->p) return FALSE;
    memcpy(out->p, in->p + 8, out->n); return TRUE;
}
BOOL W w95_CryptProtectMemory(void* p, DWORD n, DWORD f) { (void)p; (void)n; (void)f; return TRUE; }     /* Speicher bleibt im Klartext */
BOOL W w95_CryptUnprotectMemory(void* p, DWORD n, DWORD f) { (void)p; (void)n; (void)f; return TRUE; }
BOOL W w95_CertCompareCertificateName(DWORD enc, BLOB_* a, BLOB_* b) { (void)enc; return a && b && a->n == b->n && !memcmp(a->p, b->p, a->n); }
BOOL W w95_CertControlStore(HANDLE s, DWORD f, DWORD c, const void* p) { (void)s; (void)f; (void)c; (void)p; return TRUE; }
void* W w95_CertFindChainInStore(HANDLE s, DWORD e, DWORD f, DWORD t, const void* p, void* prev) { (void)s; (void)e; (void)f; (void)t; (void)p; (void)prev; SetLastError(0x80092004); return 0; }   /* CRYPT_E_NOT_FOUND */
/* Zertifikate ohne EKU-Einschraenkung (weder Erweiterung noch Eigenschaft): wie Windows Erfolg mit 0 Verwendungen und
 * GetLastError() = CRYPT_E_NOT_FOUND ("fuer alle Zwecke gueltig"). Vorher Misserfolg - Chromium wertete die Wurzeln aus
 * dem Speicher ROOT deshalb als nicht vertrauenswuerdig (net_error -202). */
BOOL W w95_CertGetEnhancedKeyUsage(const void* c, DWORD f, void* u, DWORD* n) {
    (void)c; (void)f;
    if (!n) { SetLastError(ERROR_INVALID_PARAMETER); return FALSE; }
    DWORD gr = sizeof(CERT_ENHKEY_USAGE);
    if (u) { if (*n < gr) { *n = gr; SetLastError(ERROR_MORE_DATA); return FALSE; } memset(u, 0, gr); }
    *n = gr; SetLastError(0x80092004); return TRUE;   /* CRYPT_E_NOT_FOUND */
}
BOOL W w95_CertGetIntendedKeyUsage(DWORD e, void* i, BYTE* u, DWORD n) { (void)e; (void)i; if (u && n) memset(u, 0, n); return FALSE; }
LONG W w95_CertVerifyTimeValidity(const FILETIME* t, void* info) {
    /* CERT_INFO: NotBefore bei +0x30, NotAfter bei +0x38 (x64); 32 Bit: +0x20/+0x28 */
    if (!info) return 0;
    FILETIME jetzt; if (t) jetzt = *t; else GetSystemTimeAsFileTime(&jetzt);
    const BYTE* p = info;
#ifdef _WIN64
    const FILETIME* vor = (const FILETIME*)(p + 0x30), *nach = (const FILETIME*)(p + 0x38);
#else
    const FILETIME* vor = (const FILETIME*)(p + 0x20), *nach = (const FILETIME*)(p + 0x28);
#endif
    if (CompareFileTime(&jetzt, vor) < 0) return -1;
    if (CompareFileTime(&jetzt, nach) > 0) return 1;
    return 0;
}
BOOL W w95_CryptAcquireCertificatePrivateKey(const void* c, DWORD f, void* r, void* k, DWORD* s, BOOL* fr) { (void)c; (void)f; (void)r; (void)k; (void)s; (void)fr; SetLastError(0x8009200B); return FALSE; }   /* CRYPT_E_NO_KEY_PROPERTY */
BOOL W w95_CryptVerifyCertificateSignatureEx(void* p, DWORD e, DWORD st, void* s, DWORD it, void* i, DWORD f, void* r) {
    (void)p; (void)e; (void)st; (void)s; (void)it; (void)i; (void)f; (void)r; SetLastError(0x80090006); return FALSE;   /* NTE_BAD_SIGNATURE: Pruefung nicht moeglich */
}

/* ───── ntdll ───── */
typedef struct { USHORT Length, MaximumLength; wchar_t* Buffer; } USTR_;
void W w95_RtlInitUnicodeString(USTR_* u, const wchar_t* s) {
    if (!u) return;
    size_t n = s ? wcslen(s) * 2 : 0; if (n > 0xFFFC) n = 0xFFFC;
    u->Length = (USHORT)n; u->MaximumLength = (USHORT)(s ? n + 2 : 0); u->Buffer = (wchar_t*)s;
}
LONG W w95_RtlGetLastNtStatus(void) { return 0; }
LONG W w95_NtDeleteKey(HANDLE k) { (void)k; return (LONG)0xC0000002; }   /* STATUS_NOT_IMPLEMENTED (RegDeleteKey benutzen) */
/* NtQueryObject: im Kern (windows_k32b.c), der die Handle-Arten kennt */
LONG W w95_NtQueryInformationProcess(HANDLE p, int k, void* b, ULONG n, ULONG* r) {
    if (!ist_ich(p)) return (LONG)0xC0000022;   /* STATUS_ACCESS_DENIED */
    switch (k) {
    case 0: {   /* ProcessBasicInformation */
        struct { LONG st; void* peb; ULONG_PTR aff; LONG prio; ULONG_PTR pid, ppid; } x;
        if (n < sizeof x) return (LONG)0xC0000004;
        memset(&x, 0, sizeof x);
#ifdef _WIN64
        x.peb = (void*)__readgsqword(0x60);
#else
        x.peb = (void*)__readfsdword(0x30);
#endif
        x.aff = 1; x.prio = 8; x.pid = GetCurrentProcessId(); x.ppid = 0;
        memcpy(b, &x, sizeof x); if (r) *r = sizeof x; return 0;
    }
    case 7: if (n < sizeof(void*)) return (LONG)0xC0000004; memset(b, 0, sizeof(void*)); if (r) *r = sizeof(void*); return 0;   /* ProcessDebugPort: keiner */
    case 0x1F: if (n < 4) return (LONG)0xC0000004; *(ULONG*)b = 1; if (r) *r = 4; return 0;   /* ProcessDebugFlags: kein Debugger */
    default: return (LONG)0xC0000003;   /* STATUS_INVALID_INFO_CLASS */
    }
}

#ifdef _WIN64
/* Funktionstabellen fuer JIT-Code (V8): werden angenommen, aber nicht ausgewertet - Ausnahmen in JIT-Code entpackt
 * Win95OS nicht (die SEH-Schicht kennt nur die Tabellen der geladenen Module) */
LONG W w95_RtlAddGrowableFunctionTable(void** t, void* e, DWORD n, DWORD max, ULONG_PTR a, ULONG_PTR b) { (void)e; (void)n; (void)max; (void)a; (void)b; if (t) *t = (void*)(ULONG_PTR)1; return 0; }
void W w95_RtlGrowFunctionTable(void* t, DWORD n) { (void)t; (void)n; }
void W w95_RtlDeleteGrowableFunctionTable(void* t) { (void)t; }
#endif
/* ntdll: einen ANDEREN Prozess anhalten/fortsetzen (crashpad vor dem Speicherabbild) gibt es unter Win95OS nicht - ehrlich
 * STATUS_NOT_IMPLEMENTED statt fehlender Funktion (crashpad sprang sonst nach Adresse 0) */
LONG W w95_NtSuspendProcess(HANDLE p) { (void)p; return (LONG)0xC0000002; }
LONG W w95_NtResumeProcess(HANDLE p) { (void)p; return (LONG)0xC0000002; }

/* ───── Fensterstationen und Desktops ─────
 * Win95OS hat eine Fensterstation ("WinSta0") mit einem Desktop ("Default"). Vorher gab GetProcessWindowStation 0 zurueck
 * und GetUserObjectInformationW scheiterte: Chromiums Sandbox legt im Hauptprozess eine eigene Station und einen eigenen
 * Desktop fuer die Renderer an (CreateAlternateDesktop), prueft deren Namen und bricht sonst mit CHECK ab. Angelegte
 * Stationen/Desktops sind Griffe mit Namen und Art; Fenster erscheinen weiterhin alle auf dem einen Bildschirm. */
#define UO_MAX 64
static struct { HANDLE h; int desktop; wchar_t name[80]; } uo_tab[UO_MAX];
static HANDLE uo_station, uo_desktop;
static int uo_finden(HANDLE h) { if (!h) return -1; for (int i = 0; i < UO_MAX; i++) if (uo_tab[i].h == h) return i; return -1; }
static HANDLE uo_neu(int desktop, const wchar_t* name) {
    HANDLE h = CreateEventW(0, TRUE, FALSE, 0);   /* echter, schliessbarer Griff */
    if (!h) return 0;
    for (int i = 0; i < UO_MAX; i++) if (!uo_tab[i].h) {
        uo_tab[i].h = h; uo_tab[i].desktop = desktop;
        if (name && *name) { size_t k = 0; while (name[k] && k < 79) { uo_tab[i].name[k] = name[k]; k++; } uo_tab[i].name[k] = 0; }
        else swprintf(uo_tab[i].name, 80, L"Service-0x0-%x$", (unsigned)(uintptr_t)h);   /* namenlose Station: Windows vergibt so einen Namen */
        return h;
    }
    return h;
}
static void uo_grund(void) { if (!uo_station) uo_station = uo_neu(0, L"WinSta0"); if (!uo_desktop) uo_desktop = uo_neu(1, L"Default"); }
static HANDLE uo_prozess_station;
HWINSTA W w95_GetProcessWindowStation(void) { uo_grund(); return (HWINSTA)(uo_prozess_station ? uo_prozess_station : uo_station); }
BOOL W w95_SetProcessWindowStation(HWINSTA h) { if (uo_finden(h) < 0 || uo_tab[uo_finden(h)].desktop) { SetLastError(ERROR_INVALID_HANDLE); return FALSE; } uo_prozess_station = h; return TRUE; }
HDESK W w95_GetThreadDesktop(DWORD t) { (void)t; uo_grund(); return (HDESK)uo_desktop; }
BOOL W w95_SetThreadDesktop(HDESK h) { if (uo_finden(h) < 0) { SetLastError(ERROR_INVALID_HANDLE); return FALSE; } return TRUE; }
HWINSTA W w95_CreateWindowStationW(const wchar_t* n, DWORD f, ACCESS_MASK a, void* sa) { (void)f; (void)a; (void)sa; uo_grund(); return (HWINSTA)uo_neu(0, n); }
HWINSTA W w95_OpenWindowStationW(const wchar_t* n, BOOL erben, ACCESS_MASK a) { (void)erben; (void)a; uo_grund(); return (HWINSTA)uo_neu(0, n ? n : L"WinSta0"); }
HDESK W w95_CreateDesktopW(const wchar_t* n, const wchar_t* d, void* m, DWORD f, ACCESS_MASK a, void* sa) { (void)d; (void)m; (void)f; (void)a; (void)sa; uo_grund(); return (HDESK)uo_neu(1, n ? n : L"Default"); }
HDESK W w95_OpenDesktopW(const wchar_t* n, DWORD f, BOOL erben, ACCESS_MASK a) { (void)f; (void)erben; (void)a; uo_grund(); return (HDESK)uo_neu(1, n ? n : L"Default"); }
HDESK W w95_OpenInputDesktop(DWORD f, BOOL erben, ACCESS_MASK a) { (void)f; (void)erben; (void)a; uo_grund(); return (HDESK)uo_neu(1, L"Default"); }
static BOOL uo_schliessen(HANDLE h) {
    int i = uo_finden(h); if (i < 0) { SetLastError(ERROR_INVALID_HANDLE); return FALSE; }
    if (h == uo_station || h == uo_desktop) return TRUE;   /* die eine Station/der eine Desktop bleiben */
    if (h == uo_prozess_station) uo_prozess_station = 0;
    uo_tab[i].h = 0; return CloseHandle(h);
}
BOOL W w95_CloseWindowStation(HWINSTA h) { return uo_schliessen(h); }
BOOL W w95_CloseDesktop(HDESK h) { return uo_schliessen(h); }
BOOL W w95_GetUserObjectInformationW(HANDLE h, int idx, void* puf, DWORD len, DWORD* noetig) {
    int i = uo_finden(h); if (i < 0) { SetLastError(ERROR_INVALID_HANDLE); return FALSE; }
    BYTE tmp[200]; DWORD n = 0;
    switch (idx) {
    case 1: { USEROBJECTFLAGS u = { FALSE, FALSE, uo_tab[i].desktop ? 0u : 1u /* WSF_VISIBLE */ }; memcpy(tmp, &u, sizeof u); n = sizeof u; break; }   /* UOI_FLAGS */
    case 2: n = (DWORD)(wcslen(uo_tab[i].name) + 1) * 2; memcpy(tmp, uo_tab[i].name, n); break;                                                              /* UOI_NAME */
    case 3: { const wchar_t* t = uo_tab[i].desktop ? L"Desktop" : L"WindowStation"; n = (DWORD)(wcslen(t) + 1) * 2; memcpy(tmp, t, n); break; }             /* UOI_TYPE */
    case 4: n = 0; break;                                                                                                                                     /* UOI_USER_SID: keine */
    case 6: { BOOL io = h == uo_station || h == uo_desktop; memcpy(tmp, &io, 4); n = 4; break; }                                                             /* UOI_IO */
    default: SetLastError(ERROR_INVALID_PARAMETER); return FALSE;
    }
    if (noetig) *noetig = n;
    if (len < n || (n && !puf)) { SetLastError(ERROR_INSUFFICIENT_BUFFER); return FALSE; }
    if (n) memcpy(puf, tmp, n);
    return TRUE;
}
BOOL W w95_SetUserObjectInformationW(HANDLE h, int idx, void* puf, DWORD len) { (void)idx; (void)puf; (void)len; if (uo_finden(h) < 0) { SetLastError(ERROR_INVALID_HANDLE); return FALSE; } return TRUE; }
