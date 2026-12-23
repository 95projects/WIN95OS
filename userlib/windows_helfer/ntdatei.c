/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
/* w95crt.dll: Datei-Funktionen von ntdll, die libuv (Node.js, Electron) beim Start per GetProcAddress verlangt und fuer
 * fs.stat, fs.readdir, Umbenennen und Loeschen benutzt. Umgesetzt ueber die Win32-Funktionen des Kerns:
 *  - NtQueryInformationFile: Basic, Standard, Internal, Ea, Access, Position, Mode, Alignment, All, Name, AttributeTag,
 *    NetworkOpen
 *  - NtQueryVolumeInformationFile: Volume, Size, Device, Attribute, FullSize
 *  - NtSetInformationFile: Basic (Zeiten, Attribute), Rename, Disposition (loescht sofort - FAT kennt kein Loeschen beim
 *    Schliessen; libuv schliesst direkt danach), Position, Allocation/EndOfFile
 *  - NtQueryDirectoryFile: FileDirectoryInformation, FileFullDirectoryInformation, FileBothDirectoryInformation,
 *    FileIdBothDirectoryInformation, FileIdFullDirectoryInformation (ueber FindFirstFileW/FindNextFileW je Ordnergriff)
 *  - NtDeviceIoControlFile: kein Treiber (AFD-Abfragen): STATUS_NOT_IMPLEMENTED */
#define _WIN32_WINNT 0x0A00
#include <windows.h>
#include <stdint.h>
#include <string.h>
#include <wchar.h>

#define W WINAPI
#define ST_OK 0
#define ST_NICHT ((LONG)0xC0000002)        /* STATUS_NOT_IMPLEMENTED */
#define ST_KLASSE ((LONG)0xC0000003)       /* STATUS_INVALID_INFO_CLASS */
#define ST_LAENGE ((LONG)0xC0000004)       /* STATUS_INFO_LENGTH_MISMATCH */
#define ST_UEBERLAUF ((LONG)0x80000005)    /* STATUS_BUFFER_OVERFLOW */
#define ST_KEINE_MEHR ((LONG)0x80000006)   /* STATUS_NO_MORE_FILES */
#define ST_GRIFF ((LONG)0xC0000008)        /* STATUS_INVALID_HANDLE */
#define ST_ZUGRIFF ((LONG)0xC0000022)      /* STATUS_ACCESS_DENIED */
#define ST_NICHT_DA ((LONG)0xC0000034)     /* STATUS_OBJECT_NAME_NOT_FOUND */

typedef struct { union { LONG Status; void* Pointer; }; ULONG_PTR Information; } IOSB_;
static LONG fertig(IOSB_* io, LONG st, ULONG_PTR n) { if (io) { io->Status = st; io->Information = n; } return st; }
static LONG aus_fehler(void) {
    DWORD e = GetLastError();
    switch (e) { case ERROR_FILE_NOT_FOUND: case ERROR_PATH_NOT_FOUND: return ST_NICHT_DA; case ERROR_ACCESS_DENIED: return ST_ZUGRIFF;
                 case ERROR_INVALID_HANDLE: return ST_GRIFF; default: return (LONG)0xC0000001; }   /* STATUS_UNSUCCESSFUL */
}
static int info(HANDLE h, BY_HANDLE_FILE_INFORMATION* bi) { memset(bi, 0, sizeof *bi); return GetFileInformationByHandle(h, bi); }
static void zeiten(const BY_HANDLE_FILE_INFORMATION* bi, LARGE_INTEGER* t) {   /* Erstellung, Zugriff, Schreiben, Aenderung */
    t[0].LowPart = bi->ftCreationTime.dwLowDateTime; t[0].HighPart = (LONG)bi->ftCreationTime.dwHighDateTime;
    t[1].LowPart = bi->ftLastAccessTime.dwLowDateTime; t[1].HighPart = (LONG)bi->ftLastAccessTime.dwHighDateTime;
    t[2].LowPart = bi->ftLastWriteTime.dwLowDateTime; t[2].HighPart = (LONG)bi->ftLastWriteTime.dwHighDateTime;
    t[3] = t[2];
}
static ULONGLONG groesse(const BY_HANDLE_FILE_INFORMATION* bi) { return ((ULONGLONG)bi->nFileSizeHigh << 32) | bi->nFileSizeLow; }

LONG W w95_NtQueryInformationFile(HANDLE h, IOSB_* io, void* b, ULONG n, int k) {
    BY_HANDLE_FILE_INFORMATION bi; BYTE* p = b;
    if (k != 14 && k != 16 && k != 17 && k != 8 && k != 24 && !info(h, &bi)) return fertig(io, aus_fehler(), 0);
    int ordner = (k != 14 && k != 16 && k != 17 && k != 8 && k != 24) && (bi.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY);
    ULONGLONG gr = (k != 14 && k != 16 && k != 17 && k != 8 && k != 24) ? groesse(&bi) : 0;
    switch (k) {
    case 4: if (n < 40) return fertig(io, ST_LAENGE, 0); memset(p, 0, 40); zeiten(&bi, (LARGE_INTEGER*)p); *(ULONG*)(p + 32) = bi.dwFileAttributes; return fertig(io, ST_OK, 40);
    case 5: if (n < 24) return fertig(io, ST_LAENGE, 0); memset(p, 0, 24); *(ULONGLONG*)p = (gr + 4095) & ~4095ULL; *(ULONGLONG*)(p + 8) = gr;
            *(ULONG*)(p + 16) = bi.nNumberOfLinks ? bi.nNumberOfLinks : 1; p[21] = (BYTE)ordner; return fertig(io, ST_OK, 24);
    case 6: if (n < 8) return fertig(io, ST_LAENGE, 0); *(ULONGLONG*)p = ((ULONGLONG)bi.nFileIndexHigh << 32) | bi.nFileIndexLow; return fertig(io, ST_OK, 8);
    case 7: if (n < 4) return fertig(io, ST_LAENGE, 0); *(ULONG*)p = 0; return fertig(io, ST_OK, 4);
    case 8: if (n < 4) return fertig(io, ST_LAENGE, 0); *(ULONG*)p = 0x001F01FF; return fertig(io, ST_OK, 4);
    case 14: { if (n < 8) return fertig(io, ST_LAENGE, 0); LARGE_INTEGER z = { 0 }, pos; if (!SetFilePointerEx(h, z, &pos, FILE_CURRENT)) pos.QuadPart = 0; *(LONGLONG*)p = pos.QuadPart; return fertig(io, ST_OK, 8); }
    case 24: {   /* FilePipeLocalInformation (libuv uv__set_pipe_handle): Byte-Pipe, Serverende, eine Instanz */
        if (n < 40) return fertig(io, ST_LAENGE, 0); memset(p, 0, 40);
        ((ULONG*)p)[1] = 0; ((ULONG*)p)[2] = 255; ((ULONG*)p)[3] = 1; ((ULONG*)p)[4] = 65536; ((ULONG*)p)[6] = 65536; ((ULONG*)p)[7] = 65536; ((ULONG*)p)[8] = 3; ((ULONG*)p)[9] = 1;
        return fertig(io, ST_OK, 40); }
    case 16: if (n < 4) return fertig(io, ST_LAENGE, 0); *(ULONG*)p = 0x20; return fertig(io, ST_OK, 4);   /* FILE_SYNCHRONOUS_IO_NONALERT: Griffe arbeiten synchron */
    case 17: if (n < 4) return fertig(io, ST_LAENGE, 0); *(ULONG*)p = 0; return fertig(io, ST_OK, 4);
    case 9: case 18: {   /* FileNameInformation bzw. FileAllInformation (Name ab Versatz 96) */
        int basis = k == 18 ? 96 : 0;
        if (n < (ULONG)basis + 4) return fertig(io, ST_LAENGE, 0);
        memset(p, 0, (size_t)basis + 4);
        if (k == 18) {
            zeiten(&bi, (LARGE_INTEGER*)p); *(ULONG*)(p + 32) = bi.dwFileAttributes;
            *(ULONGLONG*)(p + 40) = (gr + 4095) & ~4095ULL; *(ULONGLONG*)(p + 48) = gr; *(ULONG*)(p + 56) = bi.nNumberOfLinks ? bi.nNumberOfLinks : 1; p[61] = (BYTE)ordner;
            *(ULONGLONG*)(p + 64) = ((ULONGLONG)bi.nFileIndexHigh << 32) | bi.nFileIndexLow;
            *(ULONG*)(p + 76) = 0x001F01FF;
            LARGE_INTEGER z = { 0 }, pos; if (!SetFilePointerEx(h, z, &pos, FILE_CURRENT)) pos.QuadPart = 0; *(LONGLONG*)(p + 80) = pos.QuadPart;
            *(ULONG*)(p + 88) = 0x20;
        }
        wchar_t pf[MAX_PATH]; DWORD l = GetFinalPathNameByHandleW(h, pf, MAX_PATH, 0);
        const wchar_t* name = (l && l < MAX_PATH) ? pf : L"";
        if (!wcsncmp(name, L"\\\\?\\", 4)) name += 6;   /* "\\?\C:" weg: NT liefert den Pfad ohne Laufwerk */
        ULONG nl = (ULONG)wcslen(name) * 2;
        *(ULONG*)(p + basis) = nl;
        ULONG platz = n - (ULONG)basis - 4, kop = nl < platz ? nl : platz;
        memcpy(p + basis + 4, name, kop);
        return fertig(io, kop < nl ? ST_UEBERLAUF : ST_OK, (ULONG_PTR)basis + 4 + kop);
    }
    case 34: if (n < 56) return fertig(io, ST_LAENGE, 0); memset(p, 0, 56); zeiten(&bi, (LARGE_INTEGER*)p);   /* FileNetworkOpenInformation */
             *(ULONGLONG*)(p + 32) = (gr + 4095) & ~4095ULL; *(ULONGLONG*)(p + 40) = gr; *(ULONG*)(p + 48) = bi.dwFileAttributes; return fertig(io, ST_OK, 56);
    case 35: if (n < 8) return fertig(io, ST_LAENGE, 0); *(ULONG*)p = bi.dwFileAttributes; *(ULONG*)(p + 4) = 0; return fertig(io, ST_OK, 8);
    default: return fertig(io, ST_KLASSE, 0);
    }
}

BOOL W w95_GetVolumeInformationByHandleW(HANDLE, wchar_t*, DWORD, DWORD*, DWORD*, DWORD*, wchar_t*, DWORD);
LONG W w95_NtQueryVolumeInformationFile(HANDLE h, IOSB_* io, void* b, ULONG n, int k) {
    BYTE* p = b;
    switch (k) {
    case 1: { if (n < 24) return fertig(io, ST_LAENGE, 0); memset(p, 0, 24);   /* Volume: Seriennummer, Bezeichnung (Nov 2026: vom echten Laufwerk) */
              wchar_t l[40] = L"WIN95OS"; DWORD sn = 0x95059505u;
              if (!w95_GetVolumeInformationByHandleW(h, l, 40, &sn, 0, 0, 0, 0)) { wcscpy(l, L"WIN95OS"); sn = 0x95059505u; }
              *(ULONG*)(p + 8) = sn;
              ULONG ln = (ULONG)wcslen(l) * 2, platz = n - 18, kop = ln < platz ? ln : platz; *(ULONG*)(p + 12) = ln; memcpy(p + 18, l, kop);
              return fertig(io, kop < ln ? ST_UEBERLAUF : ST_OK, 18 + kop); }
    case 3: case 7: {   /* Size / FullSize */
        ULARGE_INTEGER frei, ges, frei2; if (!GetDiskFreeSpaceExW(0, &frei, &ges, &frei2)) { ges.QuadPart = 1ULL << 32; frei.QuadPart = frei2.QuadPart = 1ULL << 31; }
        ULONG gr = k == 3 ? 24 : 32; if (n < gr) return fertig(io, ST_LAENGE, 0);
        *(ULONGLONG*)p = ges.QuadPart / 4096; *(ULONGLONG*)(p + 8) = frei.QuadPart / 4096;
        if (k == 3) { *(ULONG*)(p + 16) = 8; *(ULONG*)(p + 20) = 512; }
        else { *(ULONGLONG*)(p + 16) = frei2.QuadPart / 4096; *(ULONG*)(p + 24) = 8; *(ULONG*)(p + 28) = 512; }
        return fertig(io, ST_OK, gr); }
    case 4: if (n < 8) return fertig(io, ST_LAENGE, 0); *(ULONG*)p = 7; *(ULONG*)(p + 4) = 0; return fertig(io, ST_OK, 8);   /* FILE_DEVICE_DISK */
    case 5: { if (n < 12) return fertig(io, ST_LAENGE, 0); *(ULONG*)p = FILE_CASE_PRESERVED_NAMES | FILE_UNICODE_ON_DISK; *(LONG*)(p + 4) = 255;
              wchar_t fs[16] = L"FAT32";   /* Nov 2026: "exFAT" auf exFAT-Laufwerken */
              if (!w95_GetVolumeInformationByHandleW(h, 0, 0, 0, 0, 0, fs, 16)) wcscpy(fs, L"FAT32");
              ULONG ln = (ULONG)wcslen(fs) * 2, platz = n - 12, kop = ln < platz ? ln : platz; *(ULONG*)(p + 8) = ln; memcpy(p + 12, fs, kop);
              return fertig(io, kop < ln ? ST_UEBERLAUF : ST_OK, 12 + kop); }
    default: return fertig(io, ST_KLASSE, 0);
    }
}

LONG W w95_NtSetInformationFile(HANDLE h, IOSB_* io, void* b, ULONG n, int k) {
    BYTE* p = b; wchar_t pf[MAX_PATH]; DWORD l;
    switch (k) {
    case 4: {   /* Basic: Zeiten (0 = unveraendert), Attribute (0 = unveraendert) */
        if (n < 40) return fertig(io, ST_LAENGE, 0);
        FILETIME t[3]; const FILETIME* z[3];
        for (int i = 0; i < 3; i++) { LONGLONG v = *(LONGLONG*)(p + 8 * i); t[i].dwLowDateTime = (DWORD)v; t[i].dwHighDateTime = (DWORD)(v >> 32); z[i] = (v > 0) ? &t[i] : 0; }
        if ((z[0] || z[1] || z[2]) && !SetFileTime(h, z[0], z[1], z[2])) return fertig(io, aus_fehler(), 0);
        ULONG at = *(ULONG*)(p + 32);
        if (at && (l = GetFinalPathNameByHandleW(h, pf, MAX_PATH, 0)) && l < MAX_PATH) SetFileAttributesW(pf, at);
        return fertig(io, ST_OK, 0);
    }
    case 10: case 65: {   /* Rename(Ex): ReplaceIfExists bzw. Flags, RootDirectory, FileNameLength, FileName */
        size_t o_len = sizeof(void*) == 8 ? 16 : 8, o_name = o_len + 4;
        if (n < o_name) return fertig(io, ST_LAENGE, 0);
        ULONG ersetzen = k == 10 ? p[0] : (*(ULONG*)p & 1);
        ULONG nl = *(ULONG*)(p + o_len); if (nl / 2 >= MAX_PATH || o_name + nl > n) return fertig(io, ST_LAENGE, 0);
        wchar_t ziel[MAX_PATH]; memcpy(ziel, p + o_name, nl); ziel[nl / 2] = 0;
        const wchar_t* zz = ziel; if (!wcsncmp(zz, L"\\??\\", 4)) zz += 4;
        if (!(l = GetFinalPathNameByHandleW(h, pf, MAX_PATH, 0)) || l >= MAX_PATH) return fertig(io, ST_GRIFF, 0);
        if (!MoveFileExW(pf, zz, ersetzen ? MOVEFILE_REPLACE_EXISTING : 0)) return fertig(io, aus_fehler(), 0);
        return fertig(io, ST_OK, 0);
    }
    case 13: case 64: {   /* Disposition(Ex): loeschen */
        if (n < 1) return fertig(io, ST_LAENGE, 0);
        int loeschen = k == 13 ? p[0] : (*(ULONG*)p & 1);
        if (!loeschen) return fertig(io, ST_OK, 0);
        if (!(l = GetFinalPathNameByHandleW(h, pf, MAX_PATH, 0)) || l >= MAX_PATH) return fertig(io, ST_GRIFF, 0);
        DWORD a = GetFileAttributesW(pf);
        BOOL ok = (a != INVALID_FILE_ATTRIBUTES && (a & FILE_ATTRIBUTE_DIRECTORY)) ? RemoveDirectoryW(pf) : DeleteFileW(pf);
        return fertig(io, ok ? ST_OK : aus_fehler(), 0);
    }
    case 14: { if (n < 8) return fertig(io, ST_LAENGE, 0); LARGE_INTEGER z; z.QuadPart = *(LONGLONG*)p; return fertig(io, SetFilePointerEx(h, z, 0, FILE_BEGIN) ? ST_OK : aus_fehler(), 0); }
    case 19: case 20: {   /* Allocation / EndOfFile */
        if (n < 8) return fertig(io, ST_LAENGE, 0);
        if (k == 19) return fertig(io, ST_OK, 0);
        LARGE_INTEGER z = { 0 }, alt, neu; neu.QuadPart = *(LONGLONG*)p;
        SetFilePointerEx(h, z, &alt, FILE_CURRENT);
        BOOL ok = SetFilePointerEx(h, neu, 0, FILE_BEGIN) && SetEndOfFile(h);
        SetFilePointerEx(h, alt, 0, FILE_BEGIN);
        return fertig(io, ok ? ST_OK : aus_fehler(), 0);
    }
    default: return fertig(io, ST_KLASSE, 0);
    }
}

/* ───── Ordner lesen ───── */
/* Suchzustand je Ordnergriff. offen = 2: Ende erreicht, die Suche ist schon geschlossen - der naechste Aufruf (ohne
 * Neuanfang) meldet STATUS_NO_MORE_FILES und gibt den Platz frei. Vorher wurde der Platz sofort frei, wenn das Ende in
 * einem Aufruf mit Eintraegen erreicht wurde: der folgende Aufruf begann die Suche von vorn - libuv (fs.readdir in
 * Node/Electron) las denselben Ordner endlos (Claude blieb vor dem Anlegen des Hauptfensters stehen). */
static struct suche { HANDLE dir, f; int offen, hat_rest; WIN32_FIND_DATAW rest; } g_s[32];
static CRITICAL_SECTION g_s_cs; static LONG g_s_init;
static void sperre(void) { if (InterlockedCompareExchange(&g_s_init, 1, 0) == 0) { InitializeCriticalSection(&g_s_cs); InterlockedExchange(&g_s_init, 2); } while (g_s_init != 2) Sleep(0); EnterCriticalSection(&g_s_cs); }
static ULONG eintrag_groesse(int k, ULONG nl) {
    ULONG fix = k == 1 ? 64 : k == 2 ? 68 : k == 3 ? 94 : k == 37 ? 104 : 80;   /* Directory, Full, Both, IdBoth, IdFull */
    return (fix + nl + 7) & ~7u;
}
static void eintrag(BYTE* p, int k, const WIN32_FIND_DATAW* fd) {
    ULONG nl = (ULONG)wcslen(fd->cFileName) * 2;
    ULONG fix = k == 1 ? 64 : k == 2 ? 68 : k == 3 ? 94 : k == 37 ? 104 : 80;
    memset(p, 0, fix);
    LARGE_INTEGER* t = (LARGE_INTEGER*)(p + 8);
    t[0].LowPart = fd->ftCreationTime.dwLowDateTime; t[0].HighPart = (LONG)fd->ftCreationTime.dwHighDateTime;
    t[1].LowPart = fd->ftLastAccessTime.dwLowDateTime; t[1].HighPart = (LONG)fd->ftLastAccessTime.dwHighDateTime;
    t[2].LowPart = fd->ftLastWriteTime.dwLowDateTime; t[2].HighPart = (LONG)fd->ftLastWriteTime.dwHighDateTime;
    t[3] = t[2];
    ULONGLONG gr = ((ULONGLONG)fd->nFileSizeHigh << 32) | fd->nFileSizeLow;
    *(ULONGLONG*)(p + 40) = gr; *(ULONGLONG*)(p + 48) = (gr + 4095) & ~4095ULL;
    *(ULONG*)(p + 56) = fd->dwFileAttributes; *(ULONG*)(p + 60) = nl;
    memcpy(p + fix, fd->cFileName, nl);
}
LONG W w95_NtQueryDirectoryFile(HANDLE h, HANDLE ev, void* apc, void* actx, IOSB_* io, void* b, ULONG n, int k, BOOLEAN einzeln, void* maske, BOOLEAN neu_anfang) {
    (void)apc; (void)actx; (void)maske;
    if (k != 1 && k != 2 && k != 3 && k != 37 && k != 38) return fertig(io, ST_KLASSE, 0);
    sperre();
    struct suche* s = 0;
    for (int i = 0; i < 32; i++) if (g_s[i].offen && g_s[i].dir == h) s = &g_s[i];
    if (s && neu_anfang) { if (s->offen == 1) FindClose(s->f); s->offen = 0; s = 0; }
    if (s && s->offen == 2) { s->offen = 0; LeaveCriticalSection(&g_s_cs); if (ev) SetEvent(ev); return fertig(io, ST_KEINE_MEHR, 0); }
    LONG st = ST_OK; ULONG o = 0; BYTE* letzter = 0;
    if (!s) {
        for (int i = 0; i < 32 && !s; i++) if (!g_s[i].offen) s = &g_s[i];
        wchar_t pf[MAX_PATH + 4]; DWORD l = GetFinalPathNameByHandleW(h, pf, MAX_PATH, 0);
        if (!s || !l || l >= MAX_PATH - 2) { LeaveCriticalSection(&g_s_cs); return fertig(io, s ? ST_GRIFF : (LONG)0xC000009A, 0); }
        wcscat(pf, L"\\*");
        s->f = FindFirstFileW(pf, &s->rest);
        if (s->f == INVALID_HANDLE_VALUE) { LeaveCriticalSection(&g_s_cs); return fertig(io, ST_KEINE_MEHR, 0); }
        s->dir = h; s->offen = 1; s->hat_rest = 1;
    }
    for (;;) {
        if (!s->hat_rest) { if (!FindNextFileW(s->f, &s->rest)) { FindClose(s->f); s->offen = o ? 2 : 0; break; } s->hat_rest = 1; }   /* Ende: Platz frei, nach gelieferten Eintraegen erst beim naechsten Aufruf */
        ULONG g = eintrag_groesse(k, (ULONG)wcslen(s->rest.cFileName) * 2);
        if (o + g > n) { if (!o) st = ST_UEBERLAUF; break; }
        eintrag((BYTE*)b + o, k, &s->rest);
        if (letzter) *(ULONG*)letzter = (ULONG)((BYTE*)b + o - letzter);
        letzter = (BYTE*)b + o; o += g; s->hat_rest = 0;
        if (einzeln) break;
    }
    if (!o && st == ST_OK) st = ST_KEINE_MEHR;
    LeaveCriticalSection(&g_s_cs);
    if (ev) SetEvent(ev);
    return fertig(io, st, o);
}
LONG W w95_NtDeviceIoControlFile(HANDLE h, HANDLE ev, void* apc, void* actx, IOSB_* io, ULONG code, void* in, ULONG ni, void* out, ULONG no) {
    (void)h; (void)ev; (void)apc; (void)actx; (void)code; (void)in; (void)ni; (void)out; (void)no;
    return fertig(io, ST_NICHT, 0);
}

/* NtCreateFile/NtOpenFile ueber CreateFileW: NT-Pfade "\??\C:\..." (auch relativ zu einem Ordnergriff); Geraetepfade
 * (\Device\...) gibt es nicht. Erweiterte Attribute (EA) werden nicht unterstuetzt. */
typedef struct { USHORT Length, MaximumLength; wchar_t* Buffer; } US_;
typedef struct { ULONG Length; HANDLE RootDirectory; US_* ObjectName; ULONG Attributes; void* sd; void* sqos; } OA_;
static LONG nt_oeffnen(HANDLE* h, ACCESS_MASK a, OA_* oa, IOSB_* io, ULONG attr, ULONG share, ULONG dispo, ULONG opt) {
    if (!h || !oa || !oa->ObjectName || !oa->ObjectName->Buffer) return fertig(io, (LONG)0xC000000D, 0);   /* STATUS_INVALID_PARAMETER */
    *h = INVALID_HANDLE_VALUE;
    wchar_t p[MAX_PATH + 8]; int n = 0, l = oa->ObjectName->Length / 2; const wchar_t* q = oa->ObjectName->Buffer;
    if (oa->RootDirectory) {
        DWORD k = GetFinalPathNameByHandleW(oa->RootDirectory, p, MAX_PATH, 0);
        if (!k || k >= MAX_PATH) return fertig(io, ST_GRIFF, 0);
        n = (int)k; if (n && p[n - 1] != L'\\') p[n++] = L'\\';
    } else {
        if (l >= 4 && q[0] == L'\\' && q[1] == L'?' && q[2] == L'?' && q[3] == L'\\') { q += 4; l -= 4; }
        else if (l >= 1 && q[0] == L'\\') return fertig(io, (LONG)0xC000003A, 0);   /* STATUS_OBJECT_PATH_NOT_FOUND: Geraetepfade gibt es nicht */
    }
    if (n + l > MAX_PATH) return fertig(io, (LONG)0xC0000033, 0);   /* STATUS_OBJECT_NAME_INVALID */
    memcpy(p + n, q, (size_t)l * 2); p[n + l] = 0;
    static const DWORD dispo_w[] = { CREATE_ALWAYS, OPEN_EXISTING, CREATE_NEW, OPEN_ALWAYS, TRUNCATE_EXISTING, CREATE_ALWAYS };
    if (dispo > 5) return fertig(io, (LONG)0xC000000D, 0);
    DWORD fl = attr & 0xFFFF;
    if (opt & 0x1) fl |= FILE_FLAG_BACKUP_SEMANTICS;        /* FILE_DIRECTORY_FILE */
    if (opt & 0x1000) fl |= FILE_FLAG_DELETE_ON_CLOSE;      /* FILE_DELETE_ON_CLOSE */
    if (opt & 0x4000) fl |= FILE_FLAG_BACKUP_SEMANTICS;     /* FILE_OPEN_FOR_BACKUP_INTENT */
    DWORD vorher = GetFileAttributesW(p);
    if ((opt & 0x1) && vorher != INVALID_FILE_ATTRIBUTES && !(vorher & FILE_ATTRIBUTE_DIRECTORY)) return fertig(io, (LONG)0xC0000103, 0);   /* STATUS_NOT_A_DIRECTORY */
    if ((opt & 0x40) && vorher != INVALID_FILE_ATTRIBUTES && (vorher & FILE_ATTRIBUTE_DIRECTORY)) return fertig(io, (LONG)0xC00000BA, 0);  /* FILE_NON_DIRECTORY_FILE: STATUS_FILE_IS_A_DIRECTORY */
    if ((opt & 0x1) && vorher == INVALID_FILE_ATTRIBUTES && (dispo == 2 || dispo == 3)) {   /* Ordner anlegen */
        if (!CreateDirectoryW(p, 0)) return fertig(io, aus_fehler(), 0);
        dispo = 1;
    }
    HANDLE r = CreateFileW(p, a, share, 0, dispo_w[dispo], fl, 0);
    if (r == INVALID_HANDLE_VALUE) {
        DWORD e = GetLastError();
        if (e == ERROR_FILE_EXISTS || e == ERROR_ALREADY_EXISTS) return fertig(io, (LONG)0xC0000035, 0);   /* STATUS_OBJECT_NAME_COLLISION */
        if (e == ERROR_SHARING_VIOLATION) return fertig(io, (LONG)0xC0000043, 0);
        if (e == ERROR_PATH_NOT_FOUND) return fertig(io, (LONG)0xC000003A, 0);
        return fertig(io, aus_fehler(), 0);
    }
    *h = r;
    ULONG_PTR info = vorher == INVALID_FILE_ATTRIBUTES ? 2 : (dispo == 0 ? 0 : (dispo == 4 || dispo == 5) ? 3 : 1);   /* FILE_CREATED / SUPERSEDED / OVERWRITTEN / OPENED */
    return fertig(io, ST_OK, info);
}
LONG W w95_NtCreateFile(HANDLE* h, ACCESS_MASK a, OA_* oa, IOSB_* io, LARGE_INTEGER* gr, ULONG attr, ULONG share, ULONG dispo, ULONG opt, void* ea, ULONG eal) {
    (void)gr; if (ea && eal) return fertig(io, ST_NICHT, 0);
    return nt_oeffnen(h, a, oa, io, attr, share, dispo, opt);
}
LONG W w95_NtOpenFile(HANDLE* h, ACCESS_MASK a, OA_* oa, IOSB_* io, ULONG share, ULONG opt) { return nt_oeffnen(h, a, oa, io, 0, share, 1, opt); }
