/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
/* Windows-Laufzeit: Module (DLLs) — Laden, Importe, Exporte, DllMain (siehe WINDOWS_STATUS.md)
 *
 * Eine DLL wird wie das Programm in den Adressraum des Windows-Prozesses abgebildet (Abschnitte, Relokationen, Importe).
 * Importe werden in dieser Reihenfolge aufgeloest: (1) Exporte der gleichnamigen DLL, falls sie als Datei vorliegt (Programmordner,
 * aktueller Ordner, C:\Windows\System32 der privaten Welt), (2) die im Kern nachgebildeten Funktionen (kernel32, msvcrt, ...),
 * (3) die eingebettete Hilfs-DLL (Mathe, scanf, qsort, ...), sonst ein Platzhalter, der beim Aufruf eine Meldung ausgibt. */
#include "windows_abi.h"
#include "elf.h"
#include "task.h"
#include "vfs.h"
#include "console.h"
#include "serial.h"
#include "userspace.h"
#include "pmm.h"
#include "heap.h"
#include "string.h"
#include "smp_lock.h"

#define PG 4096ULL
#define ERR_MOD 126
#define ERR_PROC 127
#define ERR_BADEXE 193
#define ERR_NOMEM 8

extern int linux_seriell_spiegeln;
extern int w_idx_exitprocess;
extern const uint8_t w_helfer_dll[];
extern const uint32_t w_helfer_dll_n;
extern const uint8_t w_helfer32_dll[];
extern const uint32_t w_helfer32_dll_n;
extern uint8_t* w_stub_puffer;

/* ───── Quelle: Datei oder Speicherabbild ───── */
struct quelle { int fd; const uint8_t* mem; uint64_t n; };
static uint32_t q_lesen_max(struct quelle* q, uint64_t off, void* buf, uint32_t n) {
    if (q->mem) { if (off >= q->n) return 0; if (off + n > q->n) n = (uint32_t)(q->n - off); memcpy(buf, q->mem + off, n); return n; }
    vfs_seek(q->fd, (int32_t)off, VFS_SEEK_SET);
    int r = vfs_read(q->fd, buf, n);
    return r < 0 ? 0 : (uint32_t)r;
}
static int q_in_prozess(struct w_proz* w, struct quelle* q, uint64_t off, uint64_t va, uint32_t n) {
    while (n) {
        uint8_t* pp = w_wp(w, va); if (!pp) return -1;
        uint32_t k = (uint32_t)(PG - (va & (PG - 1))); if (k > n) k = n;
        if (q_lesen_max(q, off, pp, k) != k) return -1;
        va += k; off += k; n -= k;
    }
    return 0;
}

/* ───── Namen ───── */
static void basisname(const char* n, char* out, int max) {
    const char* b = n; for (const char* q = n; *q; q++) if (*q == '\\' || *q == '/' || *q == ':') b = q + 1;
    int k = 0; while (b[k] && k < max - 1) { out[k] = b[k]; k++; } out[k] = 0;
    if (k > 4 && w_gleich_i(out + k - 4, ".dll")) out[k - 4] = 0;
    else if (k > 4 && w_gleich_i(out + k - 4, ".exe")) out[k - 4] = 0;
}
/* Systemnamen, die immer der Kern nachbildet (nie als Datei gesucht) */
static const char* const kern_dlls[] = { "kernel32", "kernelbase", "ntdll", "msvcrt", "ucrtbase", "user32", "gdi32", "advapi32", "shell32", "ole32", "ws2_32", "winmm", "shlwapi", "version", "imm32", "oleaut32", "comctl32", "comdlg32", "opengl32", "d3d9", "d3d11", "d3d12", "dxgi", "xinput1_4", "xinput1_3", "xinput9_1_0", "dsound", "setupapi", "bcrypt", "bcryptprimitives", "crypt32", "iphlpapi", "psapi", "dbghelp", "userenv", "wsock32", "rpcrt4", "secur32", "shcore", "dwmapi", "uxtheme", "winspool", "mswsock", "wininet", "winhttp", "ntoskrnl", "hid", "dinput8", "gdiplus", "msimg32", "netapi32", "mmdevapi", "avrt", "powrprof", "cfgmgr32", "wtsapi32", "wldap32", "normaliz", "d3dcompiler_47", "dxcore", "mf", "mfplat", "mfreadwrite", "urlmon", "credui", "rasapi32", "wlanapi", "wer", "ext-ms-win-networking-wlanapi-l1-1-0", "xaudio2_8", "xaudio2_9", "dxva2", "opengl32sw", "combase", "wintrust", "sechost", "mpr",
    /* von der Hilfs-DLL bereitgestellt (kompat2.c, dwrite.c, winrt.c): Chromium/Electron laedt sie verzoegert */
    "dwrite", "uiautomationcore", "cryptui", "pdh", "propsys", "mf", "mfplat", "mfreadwrite", "wevtapi", "oleacc", "ncrypt", "tbs", "dcomp",
    "winusb", "urlmon", "bthprops", "dhcpcsvc", "dbgcore",
    /* RichEdit (Klassen RichEdit20W/RICHEDIT50W = mehrzeiliges Eingabefeld, controls.c), virtuelle Festplatten (kompat3.c) */
    "riched20", "riched32", "msftedit", "virtdisk", "fmifs", 0 };
static int dll_datei_finden(struct w_proz* w, const char* name, char* host, int max, char* winp, int wmax);
/* opengl32.dll: liegt eine echte Datei vor (Mesa, C:\Windows\System32 der privaten Welt oder Programmordner), wird sie geladen;
 * sonst bleibt der Kern-Platzhalter (siehe OPENGL_STATUS.md) */
int w_sysdll_w(struct w_proz* w, const char* name) {
    char t[64]; basisname(name, t, sizeof t);
    if (w_gleich_i(t, "opengl32")) {
        char host[260], wp[260];
        if (dll_datei_finden(w, "opengl32.dll", host, sizeof host, wp, sizeof wp) == 0) return 0;
    }
    return w_sysdll(name);
}
int w_sysdll(const char* name) {
    char t[64]; basisname(name, t, sizeof t);
    for (int i = 0; kern_dlls[i]; i++) if (w_gleich_i(t, kern_dlls[i])) return 1;
    int k = (int)strlen(t);
    if (k > 4 && (w_gleich_i(t, "api-ms-win-") || !strncmp(t, "api-", 4) || !strncmp(t, "ext-", 4) || !strncmp(t, "API-", 4) || !strncmp(t, "EXT-", 4))) return 1;
    return 0;
}
int w_mod_nach_name(struct w_proz* w, const char* name) {
    char t[64]; basisname(name, t, sizeof t);
    for (int i = 0; i < w->nmod; i++) if (w_gleich_i(w->mod[i].name, t)) return i;
    return -1;
}
int w_mod_nach_basis(struct w_proz* w, uint64_t basis) {
    for (int i = 0; i < w->nmod; i++) if (w->mod[i].basis == basis) return i;
    return -1;
}
static int wstrz(struct w_proz* w, uint64_t va, char* out, int max) {
    int i = 0;
    for (; i < max - 1; i++) { uint8_t* p = w_wp(w, va + (uint64_t)i); if (!p) break; out[i] = (char)*p; if (!*p) return i; }
    out[i] = 0; return i;
}

/* ───── Modul eintragen ───── */
int w_mod_registrieren(struct w_proz* w, const char* name, const char* pfad, uint64_t basis, uint64_t groesse, const uint8_t* kopf, int ist_dll) {
    if (w->nmod >= W_MAXMOD) return -1;
    int mi = w->nmod++;
    struct w_mod* m = &w->mod[mi];
    memset(m, 0, sizeof *m);
    basisname(name, m->name, sizeof m->name);
    w_kopie(m->pfad, sizeof m->pfad, pfad);
    m->basis = basis; m->groesse = groesse; m->dll = ist_dll; m->refs = 1; m->tls_idx = -1;
    uint32_t peoff = *(const uint32_t*)(kopf + 60);
    const struct pe_coff* co = (const struct pe_coff*)(kopf + peoff + 4);
    const struct pe_opt* op = (const struct pe_opt*)(kopf + peoff + 24);
    if (co->machine == 0x14C) {   /* PE32: Verzeichnisse stehen bei +96, 32-Bit-TLS-Aufbau wird nicht ausgewertet */
        const uint8_t* o = (const uint8_t*)op; uint32_t nd = *(const uint32_t*)(o + 92);
        uint32_t en = *(const uint32_t*)(o + 16); m->entry = en ? basis + en : 0;
        if (nd > 0) { m->exp_rva = *(const uint32_t*)(o + 96); m->exp_size = *(const uint32_t*)(o + 100); }
        if (nd > 1) m->imp_rva = *(const uint32_t*)(o + 104);
        if (nd > 9 && *(const uint32_t*)(o + 168) && *(const uint32_t*)(o + 172) >= 24) {   /* IMAGE_TLS_DIRECTORY32 (Adressen sind schon relokiert) */
            uint32_t t[6];
            if (w_wpeek(w, basis + *(const uint32_t*)(o + 168), t, 24) == 0 && t[0] && t[2] && w->ntls < 120) {
                m->tls_start = t[0]; m->tls_ende = t[1]; m->tls_idxptr = t[2]; m->tls_null = t[4];
                m->tls_idx = w->ntls++;
                uint32_t idx = (uint32_t)m->tls_idx; w_wpoke(w, m->tls_idxptr, &idx, 4);
            }
        }
        return mi;
    }
    m->entry = op->entry ? basis + op->entry : 0;
    if (op->ndirs > 0) { m->exp_rva = op->dir[0].rva; m->exp_size = op->dir[0].size; }
    if (op->ndirs > 1) m->imp_rva = op->dir[1].rva;
    if (op->ndirs > 3) { m->exc_rva = op->dir[3].rva; m->exc_size = op->dir[3].size; }
    if (op->ndirs > 9 && op->dir[9].rva && op->dir[9].size >= 40) {
        uint64_t t[6];
        if (w_wpeek(w, basis + op->dir[9].rva, t, 48) == 0 && t[0] && t[2]) {
            m->tls_start = t[0]; m->tls_ende = t[1]; m->tls_idxptr = t[2]; m->tls_null = *(uint32_t*)&t[4];
            m->tls_idx = w->ntls++;
            uint32_t idx = (uint32_t)m->tls_idx; w_wpoke(w, m->tls_idxptr, &idx, 4);
        }
    }
    return mi;
}

/* ───── Thread-lokaler Speicher (alle Module) ───── */
static void tls_block_modul(struct w_proz* w, uint64_t teb, int mi) {
    struct w_mod* m = &w->mod[mi];
    if (m->tls_idx < 0 || m->tls_idx > 190) return;
    if (w->pe32) {   /* 32 Bit: Bloecke im Feld bei TEB32+0x600 des jeweiligen Threads (Hauptthread: w->teb32) */
        uint64_t t32 = teb == w->teb ? w->teb32 : 0;
        for (int q = 0; q < W_MAXTHR && !t32; q++) if (w->thr[q].benutzt && w->thr[q].teb == teb) t32 = w->thr[q].teb32;
        if (!t32 || m->tls_idx > 127) return;
        uint64_t n32 = (m->tls_ende - m->tls_start) + m->tls_null;
        uint64_t b32 = w_alloc(w, n32 ? n32 : 8, 1);
        if (!b32) return;
        memcpy((void*)b32, (void*)m->tls_start, (size_t)(m->tls_ende - m->tls_start));
        uint32_t v = (uint32_t)b32; w_wpoke(w, t32 + 0x600 + (uint64_t)m->tls_idx * 4, &v, 4);
        return;
    }
    uint64_t n = (m->tls_ende - m->tls_start) + m->tls_null;
    uint64_t blk = w_alloc(w, n ? n : 8, 1);
    if (!blk) return;
    memcpy((void*)blk, (void*)m->tls_start, (size_t)(m->tls_ende - m->tls_start));
    ((uint64_t*)(teb + 0x1A00))[m->tls_idx] = blk;
}
void w_tls_block_neu(struct w_proz* w, uint64_t teb) {
    for (int i = 0; i < w->nmod; i++) tls_block_modul(w, teb, i);
}

/* ───── Exporte ───── */
uint64_t w_mod_export(struct w_proz* w, int mi, const char* name, uint32_t ord, int tiefe) {
    struct w_mod* m = &w->mod[mi];
    if (!m->exp_rva || tiefe > 6) return 0;
    uint32_t ed[10];
    if (w_wpeek(w, m->basis + m->exp_rva, ed, 40)) return 0;
    uint32_t base = ed[4], nfunc = ed[5], nnames = ed[6], afunc = ed[7], anames = ed[8], aords = ed[9];
    int64_t idx = -1;
    if (name) {
        static char t[512];   /* lange C++-Namen (MSVCP140/boost); unter der Kernel-Sperre, t wird vor der Rekursion nicht mehr gebraucht */
        int lo = 0, hi = (int)nnames - 1;
        while (lo <= hi) {
            int mid = (lo + hi) / 2; uint32_t nrva;
            if (w_wpeek(w, m->basis + anames + (uint64_t)mid * 4, &nrva, 4)) return 0;
            wstrz(w, m->basis + nrva, t, sizeof t);
            int c = strcmp(name, t);
            if (!c) { uint16_t o; if (w_wpeek(w, m->basis + aords + (uint64_t)mid * 2, &o, 2)) return 0; idx = o; break; }
            if (c < 0) hi = mid - 1; else lo = mid + 1;
        }
        if (idx < 0) {   /* nicht sortierte Tabelle: durchsuchen */
            for (uint32_t i = 0; i < nnames; i++) {
                uint32_t nrva; if (w_wpeek(w, m->basis + anames + (uint64_t)i * 4, &nrva, 4)) return 0;
                wstrz(w, m->basis + nrva, t, sizeof t);
                if (!strcmp(name, t)) { uint16_t o; if (w_wpeek(w, m->basis + aords + (uint64_t)i * 2, &o, 2)) return 0; idx = o; break; }
            }
        }
    } else {
        if (ord < base || ord - base >= nfunc) return 0;
        idx = ord - base;
    }
    if (idx < 0 || (uint32_t)idx >= nfunc) return 0;
    uint32_t frva; if (w_wpeek(w, m->basis + afunc + (uint64_t)idx * 4, &frva, 4)) return 0;
    if (!frva) return 0;
    if (frva >= m->exp_rva && frva < m->exp_rva + m->exp_size) {   /* Weiterleitung "DLL.Funktion" */
        char fw[128]; wstrz(w, m->basis + frva, fw, sizeof fw);
        char* pt = fw; while (*pt && *pt != '.') pt++;
        if (!*pt) return 0;
        *pt = 0; const char* fn = pt + 1;
        int mj = w_mod_nach_name(w, fw);
        if (mj >= 0) {
            if (fn[0] == '#') { uint32_t o = 0; for (const char* q = fn + 1; *q >= '0' && *q <= '9'; q++) o = o * 10 + (uint32_t)(*q - '0'); return w_mod_export(w, mj, 0, o, tiefe + 1); }
            return w_mod_export(w, mj, fn, 0, tiefe + 1);
        }
        return w_api_adresse(w, fn);
    }
    return m->basis + frva;
}

/* ───── Hilfs-DLL ───── */
static int dll_laden(struct w_proz* w, struct quelle* q, const char* name, const char* winpfad, int tiefe);
static int helfer_modul(struct w_proz* w) {
    if (w->helfer > 0) return w->helfer;
    if (w->helfer != 0 || !(w->pe32 ? w_helfer32_dll_n : w_helfer_dll_n)) return -1;
    w->helfer = -2;   /* wird gerade geladen */
    struct quelle q = { -1, w->pe32 ? w_helfer32_dll : w_helfer_dll, w->pe32 ? w_helfer32_dll_n : w_helfer_dll_n };
    int mi = dll_laden(w, &q, "w95crt", "C:\\Windows\\System32\\w95crt.dll", 1);
    w->helfer = mi > 0 ? mi : -1;
    return w->helfer;
}

uint64_t w_helfer_export(struct w_proz* w, const char* name) { int h = helfer_modul(w); return h > 0 ? w_mod_export(w, h, name, 0, 0) : 0; }

/* ───── Importe aufloesen ───── */
extern int w32_argbytes(const char* name);
static void stub_schreiben_n(struct w_proz* w, int stubnr, const char* name) {
    uint8_t e[16]; memset(e, 0xCC, 16);
    e[0] = 0xB8; e[1] = e[2] = e[3] = e[4] = 0; e[5] = 0x0F; e[6] = 0x05; e[7] = 0xC3;
    if (w->pe32) {   /* 32-Bit: mov eax,N / int 0x80 / ret [n] (stdcall-Argumentbytes nach Namen) */
        e[5] = 0xCD; e[6] = 0x80;
        int ab = name ? w32_argbytes(name) : 0;
        if (ab > 0) { e[7] = 0xC2; *(uint16_t*)(e + 8) = (uint16_t)ab; }
    }
    *(uint32_t*)(e + 1) = (uint32_t)stubnr;
    int n = w->pe32 ? 16 : 8;
    if (w_stub_puffer) memcpy(w_stub_puffer + (uint64_t)stubnr * 16, e, n);
    else w_wpoke(w, w->l_stub + (uint64_t)stubnr * 16, e, n);
}
static void stub_schreiben(struct w_proz* w, int stubnr) { stub_schreiben_n(w, stubnr, 0); }
static uint64_t kern_aufloesen(struct w_proz* w, const char* name) {
    int idx = w_api_suche(name);
    if (idx < 0) return 0;
    const struct w_api* a = w_api_nr(idx);
    if (a->fn) return w->l_stub + (uint64_t)idx * 16;
    int vorh = -1; for (int q = 0; q < w->ndn; q++) if (w->dn[q] == a->name) vorh = q;
    if (vorh < 0 && w->ndn < 40) { w->dn[w->ndn] = a->name; w->da[w->ndn] = w->l_data + w->dnext; w->dnext += (a->datasize + 15) & ~15ULL; vorh = w->ndn++; }
    return vorh >= 0 ? w->da[vorh] : 0;
}
const char* w_kern_dll_name(int i) { int n = 0; while (kern_dlls[n]) n++; return i >= 0 && i < n ? kern_dlls[i] : 0; }
/* Ordinal-Importe bekannter System-DLLs -> Namen (comctl32/shell32/oleaut32) */
static const char* ordinal_name(const char* dll, const char* name) {
    if (!name || name[0] != '#') return 0;
    uint32_t o = 0; for (const char* q = name + 1; *q >= '0' && *q <= '9'; q++) o = o * 10 + (uint32_t)(*q - '0');
    char d[16]; int i = 0; for (; dll[i] && i < 15; i++) d[i] = (char)((dll[i] >= 'a' && dll[i] <= 'z') ? dll[i] - 32 : dll[i]); d[i] = 0;
    if (!memcmp(d, "COMCTL32", 8)) { switch (o) { case 17: return "InitCommonControls"; case 345: return "TaskDialogIndirect"; case 381: return "LoadIconWithScaleDown"; case 410: return "SetWindowSubclass"; case 411: return "GetWindowSubclass"; case 412: return "RemoveWindowSubclass"; case 413: return "DefSubclassProc"; } }
    else if (!memcmp(d, "SHELL32", 7)) { switch (o) { case 155: return "ILFree"; case 165: return "SHCreateDirectory"; case 190: return "ILCreateFromPathW"; case 2: return "Ord_SHELL32_2"; case 4: return "Ord_SHELL32_4"; case 644: return "Ord_SHELL32_644"; case 645: return "Ord_SHELL32_645"; case 680: return "IsUserAnAdmin"; } }
    else if (!memcmp(d, "OLEAUT32", 8)) { switch (o) { case 2: return "SysAllocString"; case 4: return "SysAllocStringLen"; case 6: return "SysFreeString"; case 7: return "SysStringLen"; case 8: return "VariantInit"; case 9: return "VariantClear"; case 10: return "VariantCopy"; case 12: return "VariantChangeType"; case 21: return "SafeArrayLock"; case 22: return "SafeArrayUnlock"; case 27: return "SafeArrayCopy"; case 40: return "SafeArrayRedim"; case 146: return "Ord_OLEAUT32_146"; case 161: return "Ord_OLEAUT32_161"; case 163: return "Ord_OLEAUT32_163"; case 183: return "Ord_OLEAUT32_183"; case 184: return "Ord_OLEAUT32_184"; case 186: return "Ord_OLEAUT32_186"; case 277: return "Ord_OLEAUT32_277"; case 417: return "Ord_OLEAUT32_417"; case 420: return "Ord_OLEAUT32_420"; case 442: return "Ord_OLEAUT32_442"; case 15: return "SafeArrayCreate"; case 16: return "SafeArrayDestroy"; case 17: return "SafeArrayGetDim"; case 19: return "SafeArrayGetUBound"; case 20: return "SafeArrayGetLBound"; case 23: return "SafeArrayAccessData"; case 24: return "SafeArrayUnaccessData"; case 25: return "SafeArrayGetElement"; case 26: return "SafeArrayPutElement"; case 35: return "GetActiveObject"; case 77: return "SafeArrayGetVartype"; case 162: return "LoadRegTypeLib"; case 200: return "GetErrorInfo"; case 201: return "SetErrorInfo"; case 314: return "VarBstrCmp"; case 411: return "SafeArrayCreateVector"; } }
    else if (!memcmp(d, "WS2_32", 6)) { switch (o) { case 1: return "accept"; case 2: return "bind"; case 3: return "closesocket"; case 4: return "connect"; case 5: return "getpeername"; case 6: return "getsockname"; case 7: return "getsockopt"; case 8: return "htonl"; case 9: return "htons"; case 10: return "ioctlsocket"; case 11: return "inet_addr"; case 12: return "inet_ntoa"; case 13: return "listen"; case 14: return "ntohl"; case 15: return "ntohs"; case 16: return "recv"; case 17: return "recvfrom"; case 18: return "select"; case 19: return "send"; case 20: return "sendto"; case 21: return "setsockopt"; case 22: return "shutdown"; case 23: return "socket"; case 51: return "gethostbyaddr"; case 52: return "gethostbyname"; case 57: return "gethostname"; case 111: return "WSAGetLastError"; case 112: return "WSASetLastError"; case 115: return "WSAStartup"; case 116: return "WSACleanup"; case 151: return "__WSAFDIsSet"; } }
    else if (!memcmp(d, "WSOCK32", 7)) { switch (o) { case 1141: return "AcceptEx"; case 1142: return "GetAcceptExSockaddrs"; } }
    else if (!memcmp(d, "SHLWAPI", 7)) { switch (o) { case 12: return "SHCreateMemStream"; case 176: return "IsOS"; case 219: return "QISearch"; case 184: return "Ord_SHLWAPI_184"; case 213: return "Ord_SHLWAPI_213"; case 214: return "Ord_SHLWAPI_214"; case 633: return "Ord_SHLWAPI_633"; } }
    else if (!memcmp(d, "WINSPOOL", 8)) { switch (o) { case 203: return "Ord_WINSPOOL_203"; } }
    else if (!memcmp(d, "D2D1", 4)) { switch (o) { case 1: return "D2D1CreateFactory"; } }
    else if (!memcmp(d, "UXTHEME", 7)) { switch (o) { case 47: return "DrawThemeBackgroundEx"; } }
    else if (!memcmp(d, "MMDEVAPI", 8)) { switch (o) { case 17: return "ActivateAudioInterfaceAsync"; } }
    else if (!memcmp(d, "DSOUND", 6)) { switch (o) { case 1: return "DirectSoundCreate"; case 2: return "DirectSoundEnumerateA"; case 3: return "DirectSoundEnumerateW";
        case 6: return "DirectSoundCaptureCreate"; case 7: return "DirectSoundCaptureEnumerateA"; case 8: return "DirectSoundCaptureEnumerateW"; case 9: return "GetDeviceID";
        case 10: return "DirectSoundFullDuplexCreate"; case 11: return "DirectSoundCreate8"; case 12: return "DirectSoundCaptureCreate8"; } }
    else if (!memcmp(d, "WINMM", 5)) { switch (o) { case 2: return "PlaySoundA"; } }
    return 0;
}
/* fuer GetProcAddress mit Ordinal auf einem Pseudo-Modul (System-DLL ohne Datei): Name der Funktion oder 0 */
const char* w_ordinal_name(const char* dll, uint32_t ord) {
    char t[24]; int n = 1; t[0] = '#'; char z[12]; int zn = 0; uint32_t v = ord; do { z[zn++] = (char)('0' + v % 10); v /= 10; } while (v); while (zn) t[n++] = z[--zn]; t[n] = 0;
    return ordinal_name(dll, t);
}
static uint64_t ziel_aufloesen(struct w_proz* w, int mj, const char* dll, const char* name, uint32_t ord) {
    uint64_t z = 0;
    { const char* on = ordinal_name(dll, name); if (on && (mj < 0 || !w_mod_export(w, mj, 0, ord, 0))) { z = kern_aufloesen(w, on); if (!z) { int h = helfer_modul(w); if (h > 0) z = w_mod_export(w, h, on, 0, 0); } if (z) return z; } }
    if (mj >= 0) z = name ? w_mod_export(w, mj, name, 0, 0) : w_mod_export(w, mj, 0, ord, 0);
    if (!z && name && name[0] != '#') z = kern_aufloesen(w, name);
    if (!z && name && name[0] != '#') { int h = helfer_modul(w); if (h > 0) z = w_mod_export(w, h, name, 0, 0); }
    if (!z) {
        if (w->n_unres < W_MAXUNRES) {
            int u = w->n_unres++;
            w_kopie(w->unres[u], 56, name ? name : "?");
            int stubnr = w->n_api_gesamt + 1 + u;
            stub_schreiben_n(w, stubnr, name);
            z = w->l_stub + (uint64_t)stubnr * 16;
            if (linux_seriell_spiegeln) { serial_debug_print("[windows] nicht unterstuetzt: "); serial_debug_print(dll); serial_debug_putc('!'); serial_debug_print(name ? name : "?"); serial_debug_putc('\n'); }
        } else z = w->l_stub + (uint64_t)(w->n_api_gesamt + W_MAXUNRES) * 16;
    }
    return z;
}
void w_mod_importe(struct w_proz* w, int mi, int tiefe) {
    uint64_t basis = w->mod[mi].basis;
    if (!w->mod[mi].imp_rva) return;
    for (uint32_t d = w->mod[mi].imp_rva;; d += 20) {
        uint32_t desc[5];
        if (w_wpeek(w, basis + d, desc, 20) != 0) break;
        if (!desc[3]) break;
        char dll[64]; wstrz(w, basis + desc[3], dll, sizeof dll);
        int mj = -1;
        if (!w_sysdll_w(w, dll)) { mj = w_mod_nach_name(w, dll); if (mj < 0 && tiefe < 8) mj = w_mod_dll_beschaffen(w, dll, tiefe + 1); }
        uint32_t oft = desc[0] ? desc[0] : desc[4], ft = desc[4];
        for (uint32_t k = 0;; k++) {
            uint64_t th = 0; const int es = w->pe32 ? 4 : 8;
            if (w_wpeek(w, basis + oft + (uint64_t)k * es, &th, es) != 0 || !th) break;
            if (w->pe32 && (th & 0x80000000u)) th |= 1ULL << 63;
            char name[400]; const char* nm = name; uint32_t ord = 0;
            if (th >> 63) {
                ord = (uint32_t)(th & 0xFFFF); nm = 0;
                name[0] = '#'; uint32_t o = ord, qn = 1; char t2[8]; int tn = 0; do { t2[tn++] = (char)('0' + o % 10); o /= 10; } while (o); while (tn) name[qn++] = t2[--tn]; name[qn] = 0;
            } else wstrz(w, basis + (th & 0x7FFFFFFF) + 2, name, sizeof name);
            uint64_t ziel;
            if (nm) ziel = ziel_aufloesen(w, mj, dll, nm, 0);
            else { ziel = mj >= 0 ? w_mod_export(w, mj, 0, ord, 0) : 0; if (!ziel) { char tmp[400]; w_kopie(tmp, sizeof tmp, name); ziel = ziel_aufloesen(w, -1, dll, tmp, 0); } }
            w_wpoke(w, basis + ft + (uint64_t)k * es, &ziel, es);
        }
    }
}

/* ───── Datei suchen und laden ───── */
static int dll_datei_finden(struct w_proz* w, const char* name, char* host, int max, char* winp, int wmax) {
    /* 360 wie die Kandidaten: Node-Erweiterungen kommen mit vollem Pfad (claude-native-binding.node: 189 Zeichen; mit
     * frueher 100 Zeichen wurde der Pfad abgeschnitten -> "nicht gefunden") */
    static char n[360]; w_kopie(n, sizeof n, name);
    { int k = (int)strlen(n); int hat_punkt = 0; for (int i = k - 1; i >= 0 && n[i] != '\\' && n[i] != '/'; i--) if (n[i] == '.') hat_punkt = 1; if (!hat_punkt && k < (int)sizeof n - 5) { n[k++] = '.'; n[k++] = 'd'; n[k++] = 'l'; n[k++] = 'l'; n[k] = 0; } }
    int mit_pfad = 0; for (int i = 0; n[i]; i++) if (n[i] == '\\' || n[i] == '/' || n[i] == ':') mit_pfad = 1;
    static char cand[12][360]; int nc = 0;   /* static: Kernstapel schonen (unter der Kernel-Sperre, kein gleichzeitiger Aufruf) */
    if (mit_pfad) { w_kopie(cand[nc++], 360, n); }
    else {
        char dir[260]; w_kopie(dir, sizeof dir, w->exe); int l = (int)strlen(dir); while (l > 0 && dir[l - 1] != '\\') l--; dir[l] = 0;
        w_kopie(cand[nc], 360, dir); w_kopie(cand[nc] + l, 360 - l, n); nc++;
        w_kopie(cand[nc], 360, w->cwd); { int c = (int)strlen(cand[nc]); if (c && cand[nc][c - 1] != '\\') cand[nc][c++] = '\\'; w_kopie(cand[nc] + c, 360 - c, n); } nc++;
        w_kopie(cand[nc], 360, "C:\\Windows\\System32\\"); { int c = (int)strlen(cand[nc]); w_kopie(cand[nc] + c, 360 - c, n); } nc++;
        /* mitgelieferte OpenGL-Laufzeit (Mesa, Software): Z:\WIN95OS\OPENGL\64 bzw. \32 (siehe OPENGL_STATUS.md) */
        w_kopie(cand[nc], 360, w->pe32 ? "Z:\\WIN95OS\\OPENGL\\32\\" : "Z:\\WIN95OS\\OPENGL\\64\\"); { int c = (int)strlen(cand[nc]); w_kopie(cand[nc] + c, 360 - c, n); } nc++;
        /* Ordner der schon geladenen DLLs (wie LOAD_LIBRARY_SEARCH_DLL_LOAD_DIR): CPythons _hashlib.pyd liegt in DLLs\ und braucht
         * libcrypto-3-x64.dll aus demselben Ordner - vorher blieben alle ihre Importe unaufgeloest */
        for (int m = 1; m < w->nmod && nc < 12; m++) {
            char d[260]; w_kopie(d, sizeof d, w->mod[m].pfad); int l = (int)strlen(d); while (l > 0 && d[l - 1] != '\\') l--; if (l == 0) continue; d[l] = 0;
            if (!strncmp(d, "C:\\Windows\\", 11)) continue;
            int doppelt = 0; for (int k = 0; k < nc; k++) if (!strncmp(cand[k], d, (size_t)l) && !strcmp(cand[k] + l, n)) doppelt = 1;
            if (doppelt) continue;
            w_kopie(cand[nc], 360, d); w_kopie(cand[nc] + l, 360 - l, n); nc++;
        }
    }
    for (int i = 0; i < nc; i++) {
        char vollwin[400];
        if (w_pfad(w, cand[i], host, max, vollwin) == 0 && vfs_exists(host)) { w_kopie(winp, wmax, vollwin); return 0; }
    }
    return -1;
}

static void w_dbg_ende(int z) { if (linux_seriell_spiegeln) { serial_debug_print("[windows] DLL-Laden abgebrochen, Zeile "); char b[12]; int k = 0; do { b[k++] = (char)('0' + z % 10); z /= 10; } while (z); while (k) serial_debug_putc(b[--k]); serial_debug_putc('\n'); } }
static int dll_laden(struct w_proz* w, struct quelle* q, const char* name, const char* winpfad, int tiefe) {
    uint8_t* kopf = kmalloc(16384);
    if (!kopf) return -1;
    memset(kopf, 0, 16384);
    uint32_t gelesen = q_lesen_max(q, 0, kopf, 16384);
    int mi = -1;
    if (gelesen < 512 || kopf[0] != 'M' || kopf[1] != 'Z') { w_dbg_ende(__LINE__); goto ende; }
    uint32_t peoff = *(uint32_t*)(kopf + 60);
    if (peoff + 24 + 240 > gelesen || memcmp(kopf + peoff, "PE\0\0", 4)) { w_dbg_ende(__LINE__); goto ende; }
    struct pe_coff* co = (struct pe_coff*)(kopf + peoff + 4);
    struct pe_opt* op = (struct pe_opt*)(kopf + peoff + 24);
    uint8_t* opraw = (uint8_t*)op;
    struct pe_opt op32; int pe32_il = 0, il_nur = 0;
    if (w->pe32) {
        extern int w32_pe32_kopf(const uint8_t* opraw, const struct pe_coff* co, uint32_t verfuegbar, struct pe_opt* out);
        if (co->machine != 0x14C || !w32_pe32_kopf(opraw, co, gelesen > peoff + 24 ? gelesen - peoff - 24 : 0, &op32)) { if (linux_seriell_spiegeln) serial_debug_print("[windows] DLL ist keine PE32-DLL\n"); { w_dbg_ende(__LINE__); goto ende; } }
        op = &op32;
    } else if (co->machine == 0x14C && *(const uint16_t*)opraw == 0x10B) {
        /* 64-Bit-Prozess, 32-Bit-PE: nur als rein verwaltetes (IL) Abbild erlaubt, wie beim Windows-Lader (AnyCPU-Assemblies,
         * die die .NET-Laufzeit per LoadLibrary oeffnet); ob es wirklich IL-only ist, wird nach dem Abbilden geprueft */
        extern int w32_pe32_kopf(const uint8_t* opraw, const struct pe_coff* co, uint32_t verfuegbar, struct pe_opt* out);
        if (!w32_pe32_kopf(opraw, co, gelesen > peoff + 24 ? gelesen - peoff - 24 : 0, &op32)) { w_dbg_ende(__LINE__); goto ende; }
        op = &op32; pe32_il = 1;
    } else if (co->machine != 0x8664 || op->magic != 0x20B) { if (linux_seriell_spiegeln) serial_debug_print("[windows] DLL ist keine x64-DLL\n"); { w_dbg_ende(__LINE__); goto ende; } }
    struct pe_sect* se = (struct pe_sect*)(opraw + co->optsize);
    if ((uint8_t*)(se + co->nsect) > kopf + gelesen || co->nsect > 96) { w_dbg_ende(__LINE__); goto ende; }
    uint64_t groesse = ((uint64_t)op->imagesize + PG - 1) & ~(PG - 1);
    if (!groesse || groesse > (1ULL << 30)) { w_dbg_ende(__LINE__); goto ende; }
    /* verschiebbar, solange RELOCS_STRIPPED fehlt - auch ohne Relokationstabelle (z. B. python3.dll: nur Weiterleitungen, kein Code;
     * ihre Wunschadresse 0x180000000 belegt die Hilfs-DLL) */
    int hat_reloc = !(co->chars & 1) || pe32_il;
    /* Adresse: gewuenschte, wenn frei; sonst aus der Arena (mit Relokation) */
    uint64_t basis = 0;
    {
        uint64_t b = op->imagebase; int frei = (b >= 0x10000 && !(b & 0xFFFF) && b + groesse < W_ARENA_START);
        for (uint64_t o = 0; frei && o < groesse; o += PG) if (userspace_virt_to_phys(w->pml4, b + o)) frei = 0;
        if (frei) basis = b;
        else if (hat_reloc) basis = w_varreserve(w, groesse);
    }
    if (!basis) { if (linux_seriell_spiegeln) { serial_debug_print("[windows] DLL: keine Adresse frei: "); serial_debug_print(name); serial_debug_print(hat_reloc ? " (Arena voll)\n" : " (Wunschadresse belegt, keine Relokationen)\n"); } { w_dbg_ende(__LINE__); goto ende; } }
    for (uint64_t o = 0; o < groesse; o += PG) if (w_wmap_neu(w, basis + o, PAGE_USER | PAGE_WRITABLE) != 0) { w_dbg_ende(__LINE__); goto ende; }
    {
        uint32_t hk = op->hdrsize < gelesen ? op->hdrsize : gelesen;
        w_wpoke(w, basis, kopf, hk);
        for (int i = 0; i < co->nsect; i++) {
            uint32_t n = se[i].rawsize < se[i].vsize || !se[i].vsize ? se[i].rawsize : se[i].vsize;
            if (!n || !se[i].rawptr) continue;
            if ((uint64_t)se[i].rva + n > groesse) { w_dbg_ende(__LINE__); goto ende; }
            if (q_in_prozess(w, q, se[i].rawptr, basis + se[i].rva, n) != 0) { w_dbg_ende(__LINE__); goto ende; }
        }
    }
    /* rein verwaltetes Abbild (COR-Kopf mit ILONLY): Windows fuehrt weder Importe noch Einsprungpunkt aus, und IL braucht keine Relokation */
    if (op->ndirs > 14 && op->dir[14].rva && op->dir[14].size >= 24) { uint32_t fl = 0; if (w_wpeek(w, basis + op->dir[14].rva + 16, &fl, 4) == 0) il_nur = fl & 1; }
    if (pe32_il && !il_nur) { if (linux_seriell_spiegeln) serial_debug_print("[windows] DLL ist keine x64-DLL\n"); w_dbg_ende(__LINE__); goto ende; }
    if (basis != op->imagebase && !il_nur) {
        uint64_t delta = basis - op->imagebase;
        uint32_t rva = op->ndirs > 5 ? op->dir[5].rva : 0, rest = op->ndirs > 5 && op->dir[5].rva ? op->dir[5].size : 0;
        while (rest >= 8) {
            uint32_t prva, bsz; w_wpeek(w, basis + rva, &prva, 4); w_wpeek(w, basis + rva + 4, &bsz, 4);
            if (bsz < 8 || bsz > rest) break;
            for (uint32_t k = 8; k + 2 <= bsz; k += 2) {
                uint16_t e; w_wpeek(w, basis + rva + k, &e, 2);
                uint32_t typ = e >> 12, off = e & 0xFFF;
                uint64_t ziel = basis + prva + off;
                if (typ == 10) { uint64_t v; if (w_wpeek(w, ziel, &v, 8) == 0) { v += delta; w_wpoke(w, ziel, &v, 8); } }
                else if (typ == 3) { uint32_t v; if (w_wpeek(w, ziel, &v, 4) == 0) { v += (uint32_t)delta; w_wpoke(w, ziel, &v, 4); } }
            }
            rva += bsz; rest -= bsz;
        }
    }
    mi = w_mod_registrieren(w, name, winpfad, basis, groesse, kopf, 1);
    if (mi < 0) { w_dbg_ende(__LINE__); goto ende; }
    if (w_gleich_i(w->mod[mi].name, "w95crt")) w->helfer = mi;
    if (il_nur) { w->mod[mi].entry = 0; w->mod[mi].imp_rva = 0; } else
    w_mod_importe(w, mi, tiefe);
    for (int i = 0; i < co->nsect; i++) {
        uint64_t fl = PAGE_USER;
        if (se[i].chars & 0x80000000u) fl |= PAGE_WRITABLE;
        if (!(se[i].chars & 0x20000000u)) fl |= PAGE_NX;
        uint64_t a = basis + se[i].rva, n = se[i].vsize > se[i].rawsize ? se[i].vsize : se[i].rawsize;
        for (uint64_t o = a & ~(PG - 1); o < a + n; o += PG) userspace_protect_page(w->pml4, o, fl);
    }
    userspace_protect_page(w->pml4, basis, PAGE_USER | PAGE_NX);
    if (w->ninit < W_MAXMOD && !il_nur) w->initliste[w->ninit++] = mi;
    if (linux_seriell_spiegeln) { serial_debug_print("[windows] DLL geladen: "); serial_debug_print(name); serial_debug_putc('\n'); }
ende:
    kfree(kopf);
    return mi;
}

int w_mod_dll_beschaffen(struct w_proz* w, const char* name, int tiefe) {
    int mi = w_mod_nach_name(w, name);
    if (mi >= 0) return mi;
    char host[300], winp[300];
    if (dll_datei_finden(w, name, host, sizeof host, winp, sizeof winp) != 0) return -1;
    int fd = vfs_open(host);
    if (fd < 0) return -1;
    struct quelle q = { fd, 0, 0 };
    mi = dll_laden(w, &q, name, winp, tiefe);
    vfs_close(fd);
    return mi;
}

/* ───── DllMain ───── */
uint8_t* w_mod_dllmain_aufrufe(struct w_proz* w, uint8_t* p) {
    for (int k = 0; k < w->ninit; k++) {
        struct w_mod* m = &w->mod[w->initliste[k]];
        if (m->init_fertig) continue;
        m->init_fertig = 1;
        if (!m->entry) continue;
        if (w->pe32) {   /* stdcall DllMain(hinst, 1, 0): push 0 / push 1 / push basis / mov eax,entry / call eax */
            uint8_t c32[] = { 0x6A, 0x00, 0x6A, 0x01, 0x68 }; w_em(&p, c32, 5); uint32_t b32 = (uint32_t)m->basis; w_em(&p, &b32, 4);
            uint8_t c33[] = { 0xB8 }; w_em(&p, c33, 1); uint32_t e32 = (uint32_t)m->entry; w_em(&p, &e32, 4);
            uint8_t c34[] = { 0xFF, 0xD0 }; w_em(&p, c34, 2);
            continue;
        }
        uint8_t m1[] = { 0x48, 0xB9 }; w_em(&p, m1, 2); w_em(&p, &m->basis, 8);
        uint8_t m2[] = { 0xBA, 1, 0, 0, 0, 0x45, 0x31, 0xC0, 0x48, 0xB8 }; w_em(&p, m2, 10); w_em(&p, &m->entry, 8);
        uint8_t c[] = { 0xFF, 0xD0 }; w_em(&p, c, 2);
    }
    return p;
}

uint64_t w32_pend_rip;   /* 32-Bit-LoadLibrary: DllMain-Abschnitt, der nach dem Systemaufruf angesprungen wird */
/* LoadLibrary im laufenden Programm. Bei neuen DLLs wird der Rueckkehrweg ueber einen Code-Abschnitt umgeleitet, der DllMain aufruft. */
uint64_t w_mod_laufzeit_laden(struct w_proz* w, struct interrupt_frame* f, const char* name) {
    int vorher = w->nmod;
    int mi = w_mod_nach_name(w, name);
    if (mi < 0) mi = w_mod_dll_beschaffen(w, name, 0);
    if (mi < 0) { w_fehler(w, ERR_MOD); return 0; }
    w->mod[mi].refs++;
    if (w->nmod > vorher) {   /* neue Module: Thread-Speicher der bereits laufenden Threads ergaenzen */
        for (int i = vorher; i < w->nmod; i++) {
            tls_block_modul(w, w->teb, i);
            for (int t = 0; t < W_MAXTHR; t++) if (w->thr[t].benutzt && !w->thr[t].fertig) tls_block_modul(w, w->thr[t].teb, i);
        }
    }
    int offen = 0; for (int k = 0; k < w->ninit; k++) if (!w->mod[w->initliste[k]].init_fertig && w->mod[w->initliste[k]].entry) offen++;
    if (offen && w->pe32) {   /* 32-Bit: Rueckweg ueber einen Code-Abschnitt (im ausfuehrbaren Stub-Bereich), der DllMain aufruft und dann zur urspruenglichen Stelle zurueckkehrt (windows32_syscall setzt rip) */
        uint64_t a = offen <= 8 ? w->l_stub + 0xFA00ULL : 0;
        if (a) {
            uint8_t* p = (uint8_t*)a;
            p = w_mod_dllmain_aufrufe(w, p);
            uint8_t b1[] = { 0xB8 }; uint32_t bs = (uint32_t)w->mod[mi].basis; w_em(&p, b1, 1); w_em(&p, &bs, 4);
            uint8_t b2[] = { 0x68 }; uint32_t rp = (uint32_t)f->rip; w_em(&p, b2, 1); w_em(&p, &rp, 4);
            uint8_t b3[] = { 0xC3 }; w_em(&p, b3, 1);
            w32_pend_rip = a;
        }
        w_fehler(w, 0);
        return w->mod[mi].basis;
    }
    if (offen) {
        uint64_t a = w_thunk_platz(w, 96 + (uint64_t)offen * 48);
        if (a) {
            uint8_t* p = (uint8_t*)a;
            uint8_t sub[] = { 0x48, 0x83, 0xEC, 0x28 }; w_em(&p, sub, 4);
            p = w_mod_dllmain_aufrufe(w, p);
            uint8_t add[] = { 0x48, 0x83, 0xC4, 0x28, 0x48, 0xB8 }; w_em(&p, add, 6); w_em(&p, &w->mod[mi].basis, 8);
            uint8_t rt[] = { 0xC3 }; w_em(&p, rt, 1);
            f->rip = a;
        }
    }
    w_fehler(w, 0);
    return w->mod[mi].basis;
}

/* GetProcAddress fuer Programm-Module; sonst Systemnamen (Kern, Hilfs-DLL) */
uint64_t w_mod_proc(struct w_proz* w, uint64_t hmod, const char* name, uint32_t ord) {
    int mi = w_mod_nach_basis(w, hmod);
    if (mi >= 0) {
        uint64_t r = name ? w_mod_export(w, mi, name, 0, 0) : w_mod_export(w, mi, 0, ord, 0);
        if (r || mi > 0) return r;
    }
    if (!name && ord == 680) name = "IsUserAnAdmin";   /* Shell32-Ordinal 680 (NSIS) */
    if (!name) return 0;
    uint64_t r = w_api_adresse(w, name);
    if (!r) { int h = helfer_modul(w); if (h > 0) r = w_mod_export(w, h, name, 0, 0); }
    return r;
}
