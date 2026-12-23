/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
#ifndef VMPC_UEFI_H
#define VMPC_UEFI_H
/*
 * vmpc_uefi.h - eigene UEFI-Firmware der virtuellen Maschine.
 *
 * Die Firmware laeuft nicht als Gastcode, sondern im Programm selbst: Jede UEFI-Funktion, die ein Gastprogramm aufruft, zeigt auf
 * einen kleinen Stummel im Gastspeicher ("mov dx, Nummer; out dx, eax; ret"). Der OUT-Befehl loest hier vm_uefi_aufruf() aus, das die
 * Argumente aus den Registern liest (Microsoft-x64-Aufrufkonvention), die Arbeit erledigt und das Ergebnis in RAX zurueckgibt.
 * StartImage/Exit/Rueckkehr von Programmen laufen als Fortsetzungen (gesicherte Register).
 *
 * Umfang: Speicherkarte, Handles/Protokolle, Ereignisse, Textkonsole + Grafikausgabe (GOP) im Gast-RAM, FAT/ISO-Dateisysteme,
 * Block-E/A der Laufwerke (C: und CD), PE-Lader, Laufzeitdienste, ACPI-Tabellen, Variablen (nur im Speicher), Bootverwaltung.
 */
#include "vmpc_fs.h"

#define FW_RT_DATA 0x100000u
#define FW_RT_CODE 0x110000u
#define FW_BS_DATA 0x120000u
#define FW_PML4    0x120000u
#define FW_GDT     0x126000u
#define FW_IDT     0x127000u
#define FW_STACK_TOP 0x140000u
#define FW_PORT    0xE9

/* Rueckgabewerte */
#define EFI_ERR(n) (0x8000000000000000ull | (n))
#define EFI_OK 0ull
#define E_LOAD_ERROR EFI_ERR(1)
#define E_INVALID EFI_ERR(2)
#define E_UNSUPPORTED EFI_ERR(3)
#define E_BAD_SIZE EFI_ERR(4)
#define E_TOO_SMALL EFI_ERR(5)
#define E_NOT_READY EFI_ERR(6)
#define E_DEVICE EFI_ERR(7)
#define E_WRITE_PROT EFI_ERR(8)
#define E_NO_RES EFI_ERR(9)
#define E_NO_MEDIA EFI_ERR(12)
#define E_NOT_FOUND EFI_ERR(14)
#define E_ACCESS EFI_ERR(15)
#define E_ABORTED EFI_ERR(21)
#define E_EOF EFI_ERR(31)

/* ================================================================ GUIDs (Speicherform) */
#define GUID(n, a, b, c, d0, d1, d2, d3, d4, d5, d6, d7) static const uint8_t n[16] = { (a) & 255, ((a) >> 8) & 255, ((a) >> 16) & 255, ((a) >> 24) & 255, (b) & 255, (b) >> 8, (c) & 255, (c) >> 8, d0, d1, d2, d3, d4, d5, d6, d7 }
GUID(G_LOADED_IMAGE, 0x5B1B31A1u, 0x9562, 0x11d2, 0x8E, 0x3F, 0x00, 0xA0, 0xC9, 0x69, 0x72, 0x3B);
GUID(G_DEVPATH, 0x09576e91u, 0x6d3f, 0x11d2, 0x8e, 0x39, 0x00, 0xa0, 0xc9, 0x69, 0x72, 0x3b);
GUID(G_TEXTOUT, 0x387477c2u, 0x69c7, 0x11d2, 0x8e, 0x39, 0x00, 0xa0, 0xc9, 0x69, 0x72, 0x3b);
GUID(G_TEXTIN, 0x387477c1u, 0x69c7, 0x11d2, 0x8e, 0x39, 0x00, 0xa0, 0xc9, 0x69, 0x72, 0x3b);
GUID(G_GOP, 0x9042a9deu, 0x23dc, 0x4a38, 0x96, 0xfb, 0x7a, 0xde, 0xd0, 0x80, 0x51, 0x6a);
GUID(G_BLOCKIO, 0x964e5b21u, 0x6459, 0x11d2, 0x8e, 0x39, 0x00, 0xa0, 0xc9, 0x69, 0x72, 0x3b);
GUID(G_DISKIO, 0xce345171u, 0xba0b, 0x11d2, 0x8e, 0x4f, 0x00, 0xa0, 0xc9, 0x69, 0x72, 0x3b);
GUID(G_SFS, 0x964e5b22u, 0x6459, 0x11d2, 0x8e, 0x39, 0x00, 0xa0, 0xc9, 0x69, 0x72, 0x3b);
GUID(G_FILEINFO, 0x09576e92u, 0x6d3f, 0x11d2, 0x8e, 0x39, 0x00, 0xa0, 0xc9, 0x69, 0x72, 0x3b);
GUID(G_FSINFO, 0x09576e93u, 0x6d3f, 0x11d2, 0x8e, 0x39, 0x00, 0xa0, 0xc9, 0x69, 0x72, 0x3b);
GUID(G_FSLABEL, 0xdb47d7d3u, 0xfe81, 0x11d3, 0x9a, 0x35, 0x00, 0x90, 0x27, 0x3f, 0xc1, 0x4d);
GUID(G_RNG, 0x3152bca5u, 0xeade, 0x433d, 0x86, 0x2e, 0xc0, 0x1c, 0xdc, 0x29, 0x1f, 0x44);
GUID(G_LI_DEVPATH, 0xbc62157eu, 0x3e33, 0x4fec, 0x99, 0x20, 0x2d, 0x3b, 0x36, 0xd7, 0x50, 0xdf);
GUID(G_ACPI20, 0x8868e871u, 0xe4f1, 0x11d3, 0xbc, 0x22, 0x00, 0x80, 0xc7, 0x3c, 0x88, 0x81);
GUID(G_ACPI10, 0xeb9d2d30u, 0x2d88, 0x11d3, 0x9a, 0x16, 0x00, 0x90, 0x27, 0x3f, 0xc1, 0x4d);
GUID(G_GLOBALVAR, 0x8be4df61u, 0x93ca, 0x11d2, 0xaa, 0x0d, 0x00, 0xe0, 0x98, 0x03, 0x2b, 0x8c);
GUID(G_SMBIOS3, 0xf2fd1544u, 0x9794, 0x4a2c, 0x99, 0x2e, 0xe5, 0xbb, 0xcf, 0x20, 0xe3, 0x94);
GUID(G_LOADFILE2, 0x4006c0c1u, 0xfcb3, 0x403e, 0x99, 0x6d, 0x4a, 0x6c, 0x87, 0x24, 0xe0, 0x6d);

static int vm_guid_gl(const uint8_t* a, const uint8_t* b) { for (int i = 0; i < 16; i++) if (a[i] != b[i]) return 0; return 1; }

/* ================================================================ Zugriff auf Gastspeicher (mit Adressumsetzung nach SetVirtualAddressMap) */
static uint64_t fw_xlat(vm_pc* pc, uint64_t lin) {
    vm_cpu* c = &pc->cpu;
    if (!(c->cr0 & 0x80000000u)) return lin;
    uint64_t t = c->cr3 & VM_PA_MASK;
    for (int lv = 3; lv >= 0; lv--) {
        uint64_t e;
        uint64_t a = t + (((lin >> (12 + 9 * lv)) & 511) * 8);
        if (a + 8 > pc->ram_groesse) return ~0ull;
        __builtin_memcpy(&e, pc->ram + a, 8);
        if (!(e & 1)) return ~0ull;
        if (lv == 0) return (e & VM_PA_MASK) | (lin & 0xFFF);
        if ((e & 0x80) && lv <= 2) { uint64_t m = (1ull << (12 + 9 * lv)) - 1; return ((e & VM_PA_MASK) & ~m) | (lin & m); }
        t = e & VM_PA_MASK;
    }
    return ~0ull;
}
static uint8_t* fw_p(vm_pc* pc, uint64_t lin, uint32_t len) {
    uint64_t p = fw_xlat(pc, lin);
    if (p == ~0ull || p + len > pc->ram_groesse) return 0;
    return pc->ram + p;
}
/* Bytes ueber Seitengrenzen hinweg kopieren (Gast <-> Host) */
static int fw_lies(vm_pc* pc, uint64_t lin, void* ziel, uint32_t len) {
    uint8_t* z = (uint8_t*)ziel;
    if (!pc->uefi.bs_aus) { if (lin + len > pc->ram_groesse) return 0; __builtin_memcpy(z, pc->ram + lin, len); return 1; }
    while (len) {
        uint32_t m = 4096 - (uint32_t)(lin & 4095); if (m > len) m = len;
        uint8_t* p = fw_p(pc, lin, m); if (!p) return 0;
        __builtin_memcpy(z, p, m); z += m; lin += m; len -= m;
    }
    return 1;
}
static int fw_schreibe(vm_pc* pc, uint64_t lin, const void* quelle, uint32_t len) {
    const uint8_t* q = (const uint8_t*)quelle;
    if (!pc->uefi.bs_aus) { if (lin + len > pc->ram_groesse) return 0; __builtin_memcpy(pc->ram + lin, q, len); return 1; }
    while (len) {
        uint32_t m = 4096 - (uint32_t)(lin & 4095); if (m > len) m = len;
        uint8_t* p = fw_p(pc, lin, m); if (!p) return 0;
        __builtin_memcpy(p, q, m); q += m; lin += m; len -= m;
    }
    return 1;
}
static uint64_t fw_r64(vm_pc* pc, uint64_t a) { uint64_t v = 0; fw_lies(pc, a, &v, 8); return v; }
static uint32_t fw_r32(vm_pc* pc, uint64_t a) { uint32_t v = 0; fw_lies(pc, a, &v, 4); return v; }
static uint16_t fw_r16(vm_pc* pc, uint64_t a) { uint16_t v = 0; fw_lies(pc, a, &v, 2); return v; }
static uint8_t fw_r8(vm_pc* pc, uint64_t a) { uint8_t v = 0; fw_lies(pc, a, &v, 1); return v; }
static void fw_w64(vm_pc* pc, uint64_t a, uint64_t v) { fw_schreibe(pc, a, &v, 8); }
static void fw_w32(vm_pc* pc, uint64_t a, uint32_t v) { fw_schreibe(pc, a, &v, 4); }
static void fw_w16(vm_pc* pc, uint64_t a, uint16_t v) { fw_schreibe(pc, a, &v, 2); }
static void fw_w8(vm_pc* pc, uint64_t a, uint8_t v) { fw_schreibe(pc, a, &v, 1); }
static void fw_null(vm_pc* pc, uint64_t a, uint32_t n) {
    if (!pc->uefi.bs_aus) { if (a + n <= pc->ram_groesse) __builtin_memset(pc->ram + a, 0, n); return; }
    while (n) { uint32_t m = n > 256 ? 256 : n; uint8_t z[256] = { 0 }; fw_schreibe(pc, a, z, m); a += m; n -= m; } }
#define ARG(i) fw_arg(pc, (i))
static uint64_t fw_arg(vm_pc* pc, int i) {
    vm_cpu* c = &pc->cpu;
    switch (i) { case 0: return c->r[VM_ECX]; case 1: return c->r[VM_EDX]; case 2: return c->r[8]; case 3: return c->r[9]; }
    return fw_r64(pc, c->r[VM_ESP] + 40 + 8u * (uint32_t)(i - 4));
}
static uint32_t fw_crc32(const uint8_t* p, uint32_t n) {
    uint32_t c = 0xFFFFFFFFu;
    for (uint32_t i = 0; i < n; i++) { c ^= p[i]; for (int k = 0; k < 8; k++) c = (c >> 1) ^ (0xEDB88320u & (uint32_t)(-(int32_t)(c & 1))); }
    return ~c;
}
static void fw_dbg(vm_pc* pc, const char* s) { if (!pc->uefi.dbg) return; while (*s) pc->ser_aus[pc->ser_w++ & (sizeof pc->ser_aus - 1)] = (uint8_t)*s++; }
static void fw_dbg_hex(vm_pc* pc, uint64_t v) { if (!pc->uefi.dbg) return; char b[19]; int n = 0; for (int i = 15; i >= 0; i--) b[n++] = "0123456789abcdef"[(v >> (4 * i)) & 15]; b[n] = 0; fw_dbg(pc, "0x"); fw_dbg(pc, b); }

/* ================================================================ Speicherkarte */
static void fw_mm_einfuegen(vm_pc* pc, uint64_t start, uint64_t pages, uint32_t typ, uint64_t attr) {
    /* setzt den Bereich auf typ (ersetzt/teilt vorhandene Eintraege), haelt die Liste sortiert */
    vm_uefi* u = &pc->uefi;
    uint64_t ende = start + pages * 4096;
    static vm_mm neu[300]; int n = 0;
    int ein = 0;
    for (int i = 0; i < u->mm_n; i++) {
        vm_mm e = u->mm[i];
        uint64_t ee = e.start + e.pages * 4096;
        if (ee <= start || e.start >= ende) {
            if (!ein && e.start >= ende) { neu[n].typ = typ; neu[n].start = start; neu[n].pages = pages; neu[n].attr = attr; n++; ein = 1; }
            neu[n++] = e; continue;
        }
        if (e.start < start) { vm_mm l = e; l.pages = (start - e.start) / 4096; neu[n++] = l; }
        if (!ein) { neu[n].typ = typ; neu[n].start = start; neu[n].pages = pages; neu[n].attr = attr; n++; ein = 1; }
        if (ee > ende) { vm_mm r = e; r.start = ende; r.pages = (ee - ende) / 4096; neu[n++] = r; }
        if (n > 290) break;
    }
    if (!ein) { neu[n].typ = typ; neu[n].start = start; neu[n].pages = pages; neu[n].attr = attr; n++; }
    /* verschmelzen */
    int m = 0;
    for (int i = 0; i < n; i++) {
        if (m && neu[m - 1].typ == neu[i].typ && neu[m - 1].attr == neu[i].attr && neu[m - 1].start + neu[m - 1].pages * 4096 == neu[i].start && neu[i].typ != 11) neu[m - 1].pages += neu[i].pages;
        else neu[m++] = neu[i];
    }
    for (int i = 0; i < m; i++) u->mm[i] = neu[i];
    u->mm_n = m; u->mapkey++;
}
static int fw_mm_alloc(vm_pc* pc, int art, uint32_t typ, uint64_t pages, uint64_t* adr) {
    vm_uefi* u = &pc->uefi;
    if (!pages) return 0;
    uint64_t gr = pages * 4096;
    if (art == 2) {                                           /* feste Adresse */
        uint64_t a = *adr;
        if (a & 4095) return 0;
        for (int i = 0; i < u->mm_n; i++) {
            vm_mm* e = &u->mm[i];
            if (e->typ == 7 && e->start <= a && a + gr <= e->start + e->pages * 4096) { fw_mm_einfuegen(pc, a, pages, typ, 8); return 1; }
        }
        return 0;
    }
    for (int durchgang = 0; durchgang < (art == 0 ? 2 : 1); durchgang++) {   /* "irgendwo": erst unterhalb 4 GB (nur so weit ist die Firmware-Abbildung 1:1), dann ueberall */
        uint64_t grenze = art == 1 ? *adr : (art == 0 && durchgang == 0) ? 0xFFFFFFFFull : ~0ull;
        for (int i = u->mm_n - 1; i >= 0; i--) {              /* von oben nach unten */
            vm_mm* e = &u->mm[i];
            if (e->typ != 7) continue;
            uint64_t s = e->start, ee = e->start + e->pages * 4096;
            if (ee > grenze + 1 && grenze != ~0ull) ee = (grenze + 1) & ~4095ull;
            if (ee < s + gr) continue;
            uint64_t a = (ee - gr) & ~4095ull;
            if (a < s) continue;
            *adr = a; fw_mm_einfuegen(pc, a, pages, typ, 8); return 1;
        }
    }
    return 0;
}
static void fw_mm_frei(vm_pc* pc, uint64_t a, uint64_t pages) { fw_mm_einfuegen(pc, a, pages, 7, 8); }

/* kleine feste Bereiche fuer Protokollstrukturen der Firmware (liegen in FW_RT_DATA) */
static uint64_t fw_fest(vm_pc* pc, uint32_t n) {
    vm_uefi* u = &pc->uefi;
    n = (n + 15) & ~15u;
    uint64_t a = u->bump;
    if (a + n > u->bump_end) return 0;
    u->bump += n; fw_null(pc, a, n);
    return a;
}

/* Pool: Groessenklassen 32 .. 64 KB, groessere Bloecke gehen seitenweise */
static int fw_pool_klasse(uint64_t n) { int k = 0; uint64_t s = 32; while (s < n + 16) { s <<= 1; k++; if (k >= 11) return -1; } return k; }
static uint64_t fw_pool_alloc(vm_pc* pc, uint32_t typ, uint64_t n) {
    vm_uefi* u = &pc->uefi;
    int t = typ < 8 ? (int)typ : 4;
    int k = fw_pool_klasse(n);
    if (k < 0) {
        uint64_t pages = (n + 16 + 4095) / 4096, a;
        if (!fw_mm_alloc(pc, 0, typ, pages, &a)) return 0;
        fw_w64(pc, a, pages); fw_w64(pc, a + 8, 0x504F4F4C00000000ull | 0xFF);
        return a + 16;
    }
    uint64_t sz = 32ull << k;
    if (u->pool_frei[t][k]) {
        uint64_t b = u->pool_frei[t][k];
        u->pool_frei[t][k] = fw_r64(pc, b);
        fw_w64(pc, b - 16, sz); fw_w64(pc, b - 8, 0x504F4F4C00000000ull | (uint32_t)(t * 16 + k));
        return b;
    }
    if (u->pool_cur[t] + sz > u->pool_end[t] || !u->pool_cur[t]) {
        uint64_t a, pages = 64;
        if (!fw_mm_alloc(pc, 0, typ, pages, &a)) return 0;
        u->pool_cur[t] = a; u->pool_end[t] = a + pages * 4096;
    }
    uint64_t b = u->pool_cur[t]; u->pool_cur[t] += sz;
    fw_w64(pc, b, sz); fw_w64(pc, b + 8, 0x504F4F4C00000000ull | (uint32_t)(t * 16 + k));
    return b + 16;
}
static int fw_pool_frei(vm_pc* pc, uint64_t p) {
    vm_uefi* u = &pc->uefi;
    if (!p || p < 16) return 0;
    uint64_t m = fw_r64(pc, p - 8);
    if ((m >> 32) != 0x504F4F4C) return 0;
    uint32_t id = (uint32_t)m;
    if (id == 0xFF) { fw_mm_frei(pc, p - 16, fw_r64(pc, p - 16)); return 1; }
    int t = (int)(id >> 4) & 7, k = (int)(id & 15);
    fw_w64(pc, p, u->pool_frei[t][k]); u->pool_frei[t][k] = p;
    return 1;
}

/* ================================================================ Handles und Protokolle */
static uint32_t fw_handle_neu(vm_pc* pc) {
    vm_uefi* u = &pc->uefi;
    if (u->handle_n >= 400) return 0;
    u->handle_addr[u->handle_n] = fw_fest(pc, 16);
    return (uint32_t)(++u->handle_n);                         /* Index + 1 */
}
static uint64_t fw_handle_wert(vm_pc* pc, uint32_t hi) { return hi ? pc->uefi.handle_addr[hi - 1] : 0; }
static uint32_t fw_handle_index(vm_pc* pc, uint64_t h) { for (int i = 0; i < pc->uefi.handle_n; i++) if (pc->uefi.handle_addr[i] == h) return (uint32_t)(i + 1); return 0; }
static int fw_proto_dazu(vm_pc* pc, uint32_t hi, const uint8_t* g, uint64_t iface) {
    vm_uefi* u = &pc->uefi;
    if (u->prot_n >= 1500) return 0;
    u->prot[u->prot_n].h = hi; for (int i = 0; i < 16; i++) u->prot[u->prot_n].guid[i] = g[i]; u->prot[u->prot_n].iface = iface; u->prot_n++;
    return 1;
}
static int fw_proto_finde(vm_pc* pc, uint32_t hi, const uint8_t* g, uint64_t* iface) {
    for (int i = 0; i < pc->uefi.prot_n; i++) if (pc->uefi.prot[i].h == hi && vm_guid_gl(pc->uefi.prot[i].guid, g)) { *iface = pc->uefi.prot[i].iface; return 1; }
    return 0;
}

/* ================================================================ Stummel (Einsprungstellen im Gast) */
enum {
    S_RaiseTPL, S_RestoreTPL, S_AllocatePages, S_FreePages, S_GetMemoryMap, S_AllocatePool, S_FreePool, S_CreateEvent, S_SetTimer,
    S_WaitForEvent, S_SignalEvent, S_CloseEvent, S_CheckEvent, S_InstallProtocolInterface, S_ReinstallProtocolInterface,
    S_UninstallProtocolInterface, S_HandleProtocol, S_RegisterProtocolNotify, S_LocateHandle, S_LocateDevicePath,
    S_InstallConfigurationTable, S_LoadImage, S_StartImage, S_Exit, S_UnloadImage, S_ExitBootServices, S_GetNextMonotonicCount,
    S_Stall, S_SetWatchdogTimer, S_ConnectController, S_DisconnectController, S_OpenProtocol, S_CloseProtocol,
    S_OpenProtocolInformation, S_ProtocolsPerHandle, S_LocateHandleBuffer, S_LocateProtocol, S_InstallMultipleProtocolInterfaces,
    S_UninstallMultipleProtocolInterfaces, S_CalculateCrc32, S_CopyMem, S_SetMem, S_CreateEventEx,
    S_GetTime, S_SetTime, S_GetWakeupTime, S_SetWakeupTime, S_SetVirtualAddressMap, S_ConvertPointer, S_GetVariable,
    S_GetNextVariableName, S_SetVariable, S_GetNextHighMonotonicCount, S_ResetSystem, S_UpdateCapsule, S_QueryCapsuleCapabilities,
    S_QueryVariableInfo,
    S_TxtReset, S_TxtOutputString, S_TxtTestString, S_TxtQueryMode, S_TxtSetMode, S_TxtSetAttribute, S_TxtClearScreen,
    S_TxtSetCursorPosition, S_TxtEnableCursor,
    S_InReset, S_InReadKey,
    S_GopQueryMode, S_GopSetMode, S_GopBlt,
    S_BioReset, S_BioRead, S_BioWrite, S_BioFlush,
    S_DioRead, S_DioWrite,
    S_SfsOpenVolume,
    S_FOpen, S_FClose, S_FDelete, S_FRead, S_FWrite, S_FGetPos, S_FSetPos, S_FGetInfo, S_FSetInfo, S_FFlush,
    S_RngGetInfo, S_RngGetRNG,
    S_ImageReturn, S_ImageUnload, S_NotifyReturn, S_FwIdle,
    S_ANZAHL
};
static const char* const fw_namen[S_ANZAHL] = {
    "RaiseTPL","RestoreTPL","AllocatePages","FreePages","GetMemoryMap","AllocatePool","FreePool","CreateEvent","SetTimer","WaitForEvent","SignalEvent","CloseEvent","CheckEvent",
    "InstallProtocolInterface","ReinstallProtocolInterface","UninstallProtocolInterface","HandleProtocol","RegisterProtocolNotify","LocateHandle","LocateDevicePath",
    "InstallConfigurationTable","LoadImage","StartImage","Exit","UnloadImage","ExitBootServices","GetNextMonotonicCount","Stall","SetWatchdogTimer","ConnectController",
    "DisconnectController","OpenProtocol","CloseProtocol","OpenProtocolInformation","ProtocolsPerHandle","LocateHandleBuffer","LocateProtocol","InstallMultipleProtocolInterfaces",
    "UninstallMultipleProtocolInterfaces","CalculateCrc32","CopyMem","SetMem","CreateEventEx","GetTime","SetTime","GetWakeupTime","SetWakeupTime","SetVirtualAddressMap",
    "ConvertPointer","GetVariable","GetNextVariableName","SetVariable","GetNextHighMonotonicCount","ResetSystem","UpdateCapsule","QueryCapsuleCapabilities","QueryVariableInfo",
    "TxtReset","TxtOutputString","TxtTestString","TxtQueryMode","TxtSetMode","TxtSetAttribute","TxtClearScreen","TxtSetCursorPosition","TxtEnableCursor","InReset","InReadKey",
    "GopQueryMode","GopSetMode","GopBlt","BioReset","BioRead","BioWrite","BioFlush","DioRead","DioWrite","SfsOpenVolume","FOpen","FClose","FDelete","FRead","FWrite",
    "FGetPos","FSetPos","FGetInfo","FSetInfo","FFlush","RngGetInfo","RngGetRNG","ImageReturn","ImageUnload","NotifyReturn","FwIdle"
};
static uint64_t fw_stub(int i) { return FW_RT_CODE + 16u * (uint32_t)i; }
static void fw_stummel_bauen(vm_pc* pc) {
    for (int i = 0; i < S_ANZAHL; i++) {
        uint8_t* p = pc->ram + fw_stub(i);
        p[0] = 0xB0; p[1] = (uint8_t)i;                      /* mov al, Nummer */
        p[2] = 0xE6; p[3] = FW_PORT;                         /* out 0xE9, al  (loest vm_uefi_aufruf aus) */
        p[4] = 0xC3;                                         /* ret */
        for (int k = 5; k < 16; k++) p[k] = 0xCC;
    }
}

/* ================================================================ Textkonsole und Grafik */
static uint32_t fw_farbe16(int i) {
    static const uint32_t f[16] = { 0x000000, 0x0000AA, 0x00AA00, 0x00AAAA, 0xAA0000, 0xAA00AA, 0xAA5500, 0xAAAAAA,
                                    0x555555, 0x5555FF, 0x55FF55, 0x55FFFF, 0xFF5555, 0xFF55FF, 0xFFFF55, 0xFFFFFF };
    return f[i & 15];
}
static uint32_t* fw_fb(vm_pc* pc) { return (uint32_t*)(pc->ram + pc->uefi.fb_base); }
static const uint8_t* fw_glyphe(vm_pc* pc, uint32_t zeichen) {
    static uint8_t leer[16];
    if (!pc->schrift) return leer;
    const uint8_t* g = pc->schrift(pc->host, (int)zeichen);
    return g ? g : leer;
}
static int fw_cp437(uint32_t u) {
    if (u < 0x80) return (int)u;
    switch (u) {
    case 0x2500: return 0xC4; case 0x2502: return 0xB3; case 0x250C: return 0xDA; case 0x2510: return 0xBF; case 0x2514: return 0xC0; case 0x2518: return 0xD9;
    case 0x251C: return 0xC3; case 0x2524: return 0xB4; case 0x252C: return 0xC2; case 0x2534: return 0xC1; case 0x253C: return 0xC5;
    case 0x2550: return 0xCD; case 0x2551: return 0xBA; case 0x2554: return 0xC9; case 0x2557: return 0xBB; case 0x255A: return 0xC8; case 0x255D: return 0xBC;
    case 0x2560: return 0xCC; case 0x2563: return 0xB9; case 0x2566: return 0xCB; case 0x2569: return 0xCA; case 0x256C: return 0xCE;
    case 0x2588: return 0xDB; case 0x2591: return 0xB0; case 0x2592: return 0xB1; case 0x2593: return 0xB2; case 0x2580: return 0xDF; case 0x2584: return 0xDC;
    case 0x25B2: return 0x1E; case 0x25BC: return 0x1F; case 0x25C4: return 0x11; case 0x25BA: return 0x10; case 0x2190: return 0x1B; case 0x2192: return 0x1A;
    case 0x2191: return 0x18; case 0x2193: return 0x19; case 0x25CF: return 0x07; case 0x00A0: return ' '; case 0x2022: return 0x07;
    case 0xC4: return 0x8E; case 0xD6: return 0x99; case 0xDC: return 0x9A; case 0xE4: return 0x84; case 0xF6: return 0x94; case 0xFC: return 0x81; case 0xDF: return 0xE1;
    case 0xE9: return 0x82; case 0xE8: return 0x8A; case 0xE0: return 0x85; case 0xB0: return 0xF8; case 0xA9: return 'c'; case 0xB7: return 0xFA;
    default: return '?';
    }
}
static void fw_zelle_zeichnen(vm_pc* pc, uint32_t cx, uint32_t cy, uint32_t zeichen, uint32_t attr) {
    vm_uefi* u = &pc->uefi;
    if (!u->gop_aktiv || cx >= u->cols || cy >= u->rows) return;
    const uint8_t* g = fw_glyphe(pc, (uint32_t)fw_cp437(zeichen));
    uint32_t fg = fw_farbe16((int)(attr & 15)), bg = fw_farbe16((int)((attr >> 4) & 7));
    uint32_t* fb = fw_fb(pc);
    for (int l = 0; l < 16; l++) {
        uint32_t* z = fb + (size_t)(cy * 16 + (uint32_t)l) * u->gop_w + cx * 8;
        uint8_t bits = g[l];
        for (int k = 0; k < 8; k++) z[k] = ((bits >> (7 - k)) & 1) ? fg : bg;
    }
}
static void fw_scrollen(vm_pc* pc) {
    vm_uefi* u = &pc->uefi;
    uint32_t* fb = fw_fb(pc);
    size_t zeile = (size_t)u->gop_w * 16, ges = zeile * u->rows;
    for (size_t i = 0; i + zeile < ges; i++) fb[i] = fb[i + zeile];
    uint32_t bg = fw_farbe16((int)((u->attr >> 4) & 7));
    for (size_t i = ges - zeile; i < ges; i++) fb[i] = bg;
}
static void fw_bild_loeschen(vm_pc* pc, uint32_t farbe) {
    vm_uefi* u = &pc->uefi; uint32_t* fb = fw_fb(pc);
    for (size_t i = 0; i < (size_t)u->gop_w * u->gop_h; i++) fb[i] = farbe;
}
static void fw_putc(vm_pc* pc, uint32_t ch) {
    vm_uefi* u = &pc->uefi;
    if (ch == '\r') { u->cx = 0; return; }
    if (ch == '\n') { u->cy++; if (u->cy >= u->rows) { fw_scrollen(pc); u->cy = u->rows - 1; } return; }
    if (ch == 8) { if (u->cx) u->cx--; return; }
    if (u->cx >= u->cols) { u->cx = 0; u->cy++; if (u->cy >= u->rows) { fw_scrollen(pc); u->cy = u->rows - 1; } }
    fw_zelle_zeichnen(pc, u->cx, u->cy, ch, u->attr);
    u->cx++;
    if (u->gop_aktiv) pc->video_ver++;
}
static void fw_print(vm_pc* pc, const char* s) { while (*s) { if (*s == '\n') fw_putc(pc, '\r'); fw_putc(pc, (uint8_t)*s); s++; } }
static void fw_gop_modus(vm_pc* pc, uint32_t idx) {
    static const uint16_t mw[] = { 1024, 800, 640, 1280, 1280, 1920 }, mh[] = { 768, 600, 480, 720, 1024, 1080 };
    vm_uefi* u = &pc->uefi;
    u->gop_modus = idx; u->gop_w = mw[idx]; u->gop_h = mh[idx];
    u->cols = u->gop_w / 8; u->rows = u->gop_h / 16; u->cx = u->cy = 0;
    fw_w32(pc, u->gop_info + 4, u->gop_w); fw_w32(pc, u->gop_info + 8, u->gop_h); fw_w32(pc, u->gop_info + 32, u->gop_w);
    fw_w32(pc, u->gop_mode + 4, idx);
    fw_w64(pc, u->gop_mode + 32, (uint64_t)u->gop_w * u->gop_h * 4);
    u->gop_aktiv = 1;
    pc->video_ver++;
}

/* Tastatur: Satz-1-Scancodes aus dem 8042 in UEFI-Tasten umsetzen */
static void fw_tasten_holen(vm_pc* pc) {
    vm_uefi* u = &pc->uefi;
    static const char n_[] = "\0\0331234567890-=\b\tqwertyuiop[]\r\0asdfghjkl;'`\0\\zxcvbnm,./\0*\0 ";
    static const char s_[] = "\0\033!@#$%^&*()_+\b\tQWERTYUIOP{}\r\0ASDFGHJKL:\"~\0|ZXCVBNM<>?\0*\0 ";
    while (pc->kbc_k != pc->kbc_n) {
        int aux = pc->kbc_aus_quelle[pc->kbc_k];
        uint8_t b = vm_kbc_pop(pc);
        if (aux) continue;
        if (b == 0xE0) { u->e0 = 1; continue; }
        int brk = b & 0x80; uint8_t sc = b & 0x7F;
        int e0 = u->e0; u->e0 = 0;
        if (sc == 0x2A || sc == 0x36) { u->m_shift = !brk; continue; }
        if (sc == 0x1D) { u->m_ctrl = !brk; continue; }
        if (sc == 0x38) { u->m_alt = !brk; continue; }
        if (brk) continue;
        if (sc == 0x3A) { u->m_caps = !u->m_caps; continue; }
        uint8_t scan = 0; uint16_t uni = 0;
        if (e0) {
            switch (sc) { case 0x48: scan = 1; break; case 0x50: scan = 2; break; case 0x4D: scan = 3; break; case 0x4B: scan = 4; break; case 0x47: scan = 5; break;
                          case 0x4F: scan = 6; break; case 0x52: scan = 7; break; case 0x53: scan = 8; break; case 0x49: scan = 9; break; case 0x51: scan = 10; break;
                          case 0x1C: uni = '\r'; break; default: continue; }
        } else if (sc >= 0x3B && sc <= 0x44) scan = (uint8_t)(0x0B + (sc - 0x3B));
        else if (sc == 0x57) scan = 0x15; else if (sc == 0x58) scan = 0x16;
        else if (sc == 0x01) scan = 0x17;
        else if (sc < sizeof n_ - 1) {
            char c = u->m_shift ? s_[sc] : n_[sc];
            if (c >= 'a' && c <= 'z' && (u->m_shift ^ u->m_caps)) c = (char)(c - 32);
            else if (c >= 'A' && c <= 'Z' && u->m_caps && u->m_shift) c = (char)(c + 32);
            if (!c) continue;
            if (u->m_ctrl && c >= 'a' && c <= 'z') c = (char)(c - 96);
            uni = (uint16_t)(uint8_t)c;
            if (sc == 0x01) { scan = 0x17; uni = 0; }
        } else continue;
        if (u->key_n < 30) { u->key_sc[u->key_n] = scan; u->key_uni[u->key_n] = uni; u->key_n++; }
    }
}
static int fw_taste_da(vm_pc* pc) { fw_tasten_holen(pc); return pc->uefi.key_n > 0; }

/* Tick-Quelle fuer Zeitgeber */
static uint64_t fw_jetzt(vm_pc* pc) { return pc->cpu.tsc; }                       /* 100 MHz */
static void fw_zeit_vor(vm_pc* pc, uint64_t ticks) { pc->cpu.tsc += ticks; vm_pc_zeit_vor(pc, ticks * 1193182ull / 100000000ull); }

/* ================================================================ Ereignisse */
static int fw_ev_index(vm_pc* pc, uint64_t h) {
    for (int i = 0; i < 128; i++) if (pc->uefi.ev[i].used && pc->uefi.ev[i].addr == h) return i;
    return -1;
}
static int fw_ev_bereit(vm_pc* pc, int i) {
    vm_ev* e = &pc->uefi.ev[i];
    if (e->signaled) return 1;
    if (e->timer_art && fw_jetzt(pc) >= e->t_aus) { e->signaled = 1; if (e->timer_art == 2) { e->t_aus += e->t_periode; if (e->t_aus < fw_jetzt(pc)) e->t_aus = fw_jetzt(pc) + e->t_periode; } else e->timer_art = 0; return 1; }
    if (pc->uefi.conin_ev && e->addr == pc->uefi.conin_ev && fw_taste_da(pc)) return 1;
    return 0;
}

/* ================================================================ Hilfen */
static int fw_ucs_lies(vm_pc* pc, uint64_t a, uint16_t* b, int max) {
    int n = 0;
    while (n < max - 1) { uint16_t c = fw_r16(pc, a + 2u * (uint32_t)n); b[n] = c; if (!c) return n; n++; }
    b[n] = 0; return n;
}
static int fw_ucs_len(const uint16_t* s) { int n = 0; while (s[n]) n++; return n; }
static void fw_ascii_ucs(const char* a, uint16_t* u) { while (*a) *u++ = (uint8_t)*a++; *u = 0; }
static void fw_print_hex(vm_pc* pc, uint64_t v) { char b[19]; int n = 0; b[n++] = '0'; b[n++] = 'x'; int s = 0; for (int i = 15; i >= 0; i--) { int d = (int)((v >> (4 * i)) & 15); if (d || s || i == 0) { b[n++] = "0123456789ABCDEF"[d]; s = 1; } } b[n] = 0; fw_print(pc, b); }
static void fw_print_ucs(vm_pc* pc, const uint16_t* s) { while (*s) { fw_putc(pc, *s == '\n' ? '\r' : *s); s++; } }
static uint32_t fw_dp_laenge(vm_pc* pc, uint64_t a) {           /* Gesamtlaenge inkl. Ende-Knoten */
    uint32_t n = 0;
    for (int i = 0; i < 64; i++) {
        uint8_t t = fw_r8(pc, a + n), st = fw_r8(pc, a + n + 1); uint16_t l = fw_r16(pc, a + n + 2);
        if (l < 4) break;
        n += l;
        if (t == 0x7F && st == 0xFF) return n;
    }
    return n;
}

/* ================================================================ Ereignisse (Dienste) */
static uint64_t fw_ev_neu(vm_pc* pc, uint32_t typ, uint32_t tpl, uint64_t notify, uint64_t ctx) {
    vm_uefi* u = &pc->uefi;
    for (int i = 0; i < 128; i++) if (!u->ev[i].used) {
        vm_ev* e = &u->ev[i];
        e->used = 1; e->typ = typ; e->tpl = tpl; e->notify = notify; e->ctx = ctx; e->signaled = 0; e->timer_art = 0; e->addr = 0xE7E70000ull + 16u * (uint32_t)i;
        return e->addr;
    }
    return 0;
}
static void fw_ev_signal(vm_pc* pc, int i) {
    vm_uefi* u = &pc->uefi; vm_ev* e = &u->ev[i];
    e->signaled = 1;
    if ((e->typ & 0x200) && e->notify && u->notif_n < 16) u->notif_ev[u->notif_n++] = e->addr;
}
static void fw_ev_timer_pruefen(vm_pc* pc) {
    vm_uefi* u = &pc->uefi; uint64_t jetzt = fw_jetzt(pc);
    for (int i = 0; i < 128; i++) {
        vm_ev* e = &u->ev[i];
        if (!e->used || !e->timer_art || jetzt < e->t_aus) continue;
        if (e->timer_art == 2) { e->t_aus += e->t_periode; if (e->t_aus <= jetzt) e->t_aus = jetzt + e->t_periode; } else e->timer_art = 0;
        fw_ev_signal(pc, i);
    }
}

/* ================================================================ Laufwerke, Volumes */
static const char* const fw_boot_pfade[4] = { "\\EFI\\BOOT\\BOOTX64.EFI", "\\EFI\\Microsoft\\Boot\\bootmgfw.efi", "\\EFI\\ubuntu\\shimx64.efi", "\\EFI\\ubuntu\\grubx64.efi" };

static uint64_t fw_fest_kopie(vm_pc* pc, const void* q, uint32_t n) { uint64_t a = fw_fest(pc, n); if (a) fw_schreibe(pc, a, q, n); return a; }
static uint64_t fw_dp_sata(vm_pc* pc, int port, uint8_t* buf, uint32_t* n) {
    uint8_t* p = buf + *n; p[0] = 3; p[1] = 18; p[2] = 10; p[3] = 0; p[4] = (uint8_t)port; p[5] = 0; p[6] = 0xFF; p[7] = 0xFF; p[8] = 0; p[9] = 0; *n += 10; (void)pc; return 0;
}
static void fw_dp_ende(uint8_t* buf, uint32_t* n) { uint8_t* p = buf + *n; p[0] = 0x7F; p[1] = 0xFF; p[2] = 4; p[3] = 0; *n += 4; }

static int fw_vol_aufbauen(vm_pc* pc, int di) {
    vm_uefi* u = &pc->uefi; vm_dev* d = &u->dev[di];
    vm_vol v = { d->lw, d->bs, d->start, d->n };
    if (u->vol_n >= 16) return 0;
    vm_vol_fw* vf = &u->vol[u->vol_n];
    __builtin_memset(vf, 0, sizeof *vf);
    _Static_assert(sizeof(vm_fat) <= 160 && sizeof(vm_iso) <= 160, "fs-Puffer");
    if (d->bs == 2048) { if (!vm_iso_mount(pc, &v, (vm_iso*)vf->fs)) return 0; vf->art = 2; }
    else { vm_vol v5 = v; if (!vm_fat_mount(pc, &v5, (vm_fat*)vf->fs)) return 0; vf->art = 1; }
    vf->dev = di; vf->handle_i = d->handle_i;
    vf->sfs = fw_fest(pc, 16);
    fw_w64(pc, vf->sfs, 0x00010000); fw_w64(pc, vf->sfs + 8, fw_stub(S_SfsOpenVolume));
    fw_proto_dazu(pc, d->handle_i, G_SFS, vf->sfs);
    d->art = vf->art; d->vol = u->vol_n; u->vol_n++;
    return 1;
}
static int fw_dev_dazu(vm_pc* pc, int lw, uint32_t bs, uint64_t start, uint64_t n, int teil, const uint8_t* dp, uint32_t dplen, int el, int mit_fs) {
    vm_uefi* u = &pc->uefi;
    if (u->dev_n >= 16) return -1;
    int di = u->dev_n++; vm_dev* d = &u->dev[di];
    __builtin_memset(d, 0, sizeof *d);
    d->lw = lw; d->bs = bs; d->start = start; d->n = n; d->teil = teil; d->el_torito = el; d->vol = -1;
    d->handle_i = fw_handle_neu(pc);
    d->media = fw_fest(pc, 48);
    fw_w32(pc, d->media, 1); fw_w8(pc, d->media + 4, lw == 5); fw_w8(pc, d->media + 5, 1); fw_w8(pc, d->media + 6, teil != 0 || el);
    fw_w8(pc, d->media + 7, lw == 5 || pc->lw[lw].nur_lesen); fw_w32(pc, d->media + 12, bs); fw_w64(pc, d->media + 24, n ? n - 1 : 0);
    d->bio = fw_fest(pc, 48);
    fw_w64(pc, d->bio, 0x00010000); fw_w64(pc, d->bio + 8, d->media); fw_w64(pc, d->bio + 16, fw_stub(S_BioReset)); fw_w64(pc, d->bio + 24, fw_stub(S_BioRead));
    fw_w64(pc, d->bio + 32, fw_stub(S_BioWrite)); fw_w64(pc, d->bio + 40, fw_stub(S_BioFlush));
    d->dio = fw_fest(pc, 24);
    fw_w64(pc, d->dio, 0x00010000); fw_w64(pc, d->dio + 8, fw_stub(S_DioRead)); fw_w64(pc, d->dio + 16, fw_stub(S_DioWrite));
    d->dp = fw_fest_kopie(pc, dp, dplen);
    fw_proto_dazu(pc, d->handle_i, G_DEVPATH, d->dp);
    fw_proto_dazu(pc, d->handle_i, G_BLOCKIO, d->bio);
    fw_proto_dazu(pc, d->handle_i, G_DISKIO, d->dio);
    if (mit_fs) fw_vol_aufbauen(pc, di);
    return di;
}
static void fw_geraete_aufbauen(vm_pc* pc) {
    vm_uefi* u = &pc->uefi;
    int lws[2] = { 2, 5 };
    for (int k = 0; k < 2; k++) {
        int lw = lws[k];
        if (!pc->lw[lw].vorhanden || !pc->lw[lw].sektoren) continue;
        uint8_t dp[128]; uint32_t n = 0;
        uint32_t bs = lw == 5 ? 2048 : 512;
        uint64_t nb = lw == 5 ? pc->lw[lw].sektoren / 4 : pc->lw[lw].sektoren;
        fw_dp_sata(pc, lw == 5 ? 1 : 0, dp, &n); fw_dp_ende(dp, &n);
        int whole_fs = lw == 5;                                        /* CD: ISO-9660 direkt auf dem Datentraeger */
        int d0 = fw_dev_dazu(pc, lw, bs, 0, nb, 0, dp, n, 0, whole_fs);
        if (d0 < 0) continue;
        vm_part teile[16]; int np = vm_parts_lesen(pc, lw, teile, 16);
        if (np == 0 && lw == 2 && u->dev[d0].art == 0) {               /* Diskette-aehnlich: FAT ohne Partitionstabelle */
            vm_vol v = { lw, 512, 0, nb }; vm_fat tmp;
            if (vm_fat_mount(pc, &v, &tmp)) fw_vol_aufbauen(pc, d0);
        }
        uint8_t sig[4] = { 0, 0, 0, 0 };
        { vm_vol w = { lw, 512, 0, pc->lw[lw].sektoren }; uint8_t s0[512]; if (vm_vol_lesen(pc, &w, 0, s0, 512)) __builtin_memcpy(sig, s0 + 440, 4); }
        for (int i = 0; i < np; i++) {
            uint32_t m = 0; uint8_t b2[128];
            fw_dp_sata(pc, lw == 5 ? 1 : 0, b2, &m);
            uint8_t* h = b2 + m; __builtin_memset(h, 0, 42);
            h[0] = 4; h[1] = 1; h[2] = 42; h[3] = 0;
            uint32_t pn = (uint32_t)i + 1; __builtin_memcpy(h + 4, &pn, 4); __builtin_memcpy(h + 8, &teile[i].start, 8); __builtin_memcpy(h + 16, &teile[i].n, 8);
            if (teile[i].gpt) { __builtin_memcpy(h + 24, teile[i].id_guid, 16); h[40] = 2; h[41] = 2; }
            else { __builtin_memcpy(h + 24, sig, 4); h[40] = 1; h[41] = 1; }
            m += 42; fw_dp_ende(b2, &m);
            fw_dev_dazu(pc, lw, 512, teile[i].start, teile[i].n, (int)pn, b2, m, 0, 1);
        }
        if (lw == 5) {                                                 /* El-Torito-EFI-Abbild als eigenes Laufwerk */
            vm_vol v = { 5, 2048, 0, nb }; uint32_t blk, sek;
            if (vm_eltorito(pc, &v, 0xEF, &blk, &sek) && blk < nb) {
                if (sek < 2) sek = (uint32_t)((nb - blk) * 4);                 /* Anzahl 0/1: wie EDK2 den Rest des Datentraegers nehmen */
                uint32_t m = 0; uint8_t b2[128];
                fw_dp_sata(pc, 1, b2, &m);
                uint8_t* h = b2 + m; __builtin_memset(h, 0, 24);
                h[0] = 4; h[1] = 2; h[2] = 24; h[3] = 0; uint32_t be = 1; __builtin_memcpy(h + 4, &be, 4);
                uint64_t ps = blk, pz = (sek + 3) / 4; __builtin_memcpy(h + 8, &ps, 8); __builtin_memcpy(h + 16, &pz, 8);
                m += 24; fw_dp_ende(b2, &m);
                fw_dev_dazu(pc, 5, 512, (uint64_t)blk * 4, sek, 0, b2, m, 1, 1);
            }
        }
    }
}

/* ================================================================ Tabellen, Protokolle der Konsole */
static void fw_hdr(vm_pc* pc, uint64_t a, uint64_t sig, uint32_t size) {
    fw_w64(pc, a, sig); fw_w32(pc, a + 8, 0x00020046); fw_w32(pc, a + 12, size); fw_w32(pc, a + 16, 0); fw_w32(pc, a + 20, 0);
}
static void fw_hdr_crc(vm_pc* pc, uint64_t a, uint32_t size) {
    uint8_t b[512]; if (size > sizeof b) return;
    fw_w32(pc, a + 16, 0); fw_lies(pc, a, b, size); fw_w32(pc, a + 16, fw_crc32(b, size));
}
static void fw_cfg_dazu(vm_pc* pc, const uint8_t* g, uint64_t tab) {
    vm_uefi* u = &pc->uefi;
    for (int i = 0; i < u->cfg_n; i++) {
        uint8_t k[16]; fw_lies(pc, u->cfg_tab + 24u * (uint32_t)i, k, 16);
        if (vm_guid_gl(k, g)) {
            if (!tab) { for (int j = i; j + 1 < u->cfg_n; j++) { uint8_t t[24]; fw_lies(pc, u->cfg_tab + 24u * (uint32_t)(j + 1), t, 24); fw_schreibe(pc, u->cfg_tab + 24u * (uint32_t)j, t, 24); } u->cfg_n--; }
            else fw_w64(pc, u->cfg_tab + 24u * (uint32_t)i + 16, tab);
            goto fertig;
        }
    }
    if (tab && u->cfg_n < 16) { fw_schreibe(pc, u->cfg_tab + 24u * (uint32_t)u->cfg_n, g, 16); fw_w64(pc, u->cfg_tab + 24u * (uint32_t)u->cfg_n + 16, tab); u->cfg_n++; }
fertig:
    fw_w64(pc, u->systab + 104, (uint64_t)u->cfg_n);
    fw_hdr_crc(pc, u->systab, 120);
}
static void fw_smbios_bauen(vm_pc* pc) {
    uint8_t t[256]; uint32_t n = 0;
    /* Typ 0: BIOS */
    static const uint8_t b0[] = { 0, 0x18, 0, 0, 1, 2, 0, 0xE0, 3, 0, 0x08, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0xFF, 0xFF };
    __builtin_memcpy(t + n, b0, sizeof b0); n += sizeof b0;
    static const char str0[] = "Win95OS\0" "1.0\0" "10/25/2026\0\0";
    __builtin_memcpy(t + n, str0, sizeof str0 - 1); n += sizeof str0 - 1;
    /* Typ 1: System */
    uint8_t b1[27] = { 1, 0x1B, 1, 0, 1, 2, 3, 4, 0x57, 0x39, 0x35, 0x4F, 0x53, 0x56, 0x4D, 0x00, 0x10, 0x20, 0x30, 0x40, 0x50, 0x60, 0x70, 0x80, 6, 5, 6 };
    __builtin_memcpy(t + n, b1, sizeof b1); n += sizeof b1;
    static const char str1[] = "Win95OS\0" "Virtual Machine\0" "1.0\0" "000000000001\0" "VM\0" "Win95OS VM\0\0";
    __builtin_memcpy(t + n, str1, sizeof str1 - 1); n += sizeof str1 - 1;
    static const uint8_t b127[] = { 127, 4, 2, 0, 0, 0 };
    __builtin_memcpy(t + n, b127, sizeof b127); n += sizeof b127;
    uint64_t tab = fw_fest_kopie(pc, t, n);
    uint8_t e[24] = { '_', 'S', 'M', '3', '_', 0, 0x18, 3, 0, 0, 1, 0 };
    __builtin_memcpy(e + 12, &n, 4); __builtin_memcpy(e + 16, &tab, 8);
    uint8_t sum = 0; for (int i = 0; i < 24; i++) sum = (uint8_t)(sum + e[i]); e[5] = (uint8_t)(0 - sum);
    uint64_t ea = fw_fest_kopie(pc, e, 24);
    fw_cfg_dazu(pc, G_SMBIOS3, ea);
}
static void fw_tabellen_bauen(vm_pc* pc) {
    vm_uefi* u = &pc->uefi;
    u->bump = FW_RT_DATA + 0x100; u->bump_end = FW_RT_CODE - 0x100;
    u->systab = fw_fest(pc, 128); u->bootsvc = fw_fest(pc, 384); u->rtsvc = fw_fest(pc, 144);
    u->cfg_tab = fw_fest(pc, 24 * 16);
    uint64_t vendor = fw_fest(pc, 32); { uint16_t v[16]; fw_ascii_ucs("Win95OS VM", v); fw_schreibe(pc, vendor, v, 22); }
    u->fw_handle = 0;
    /* Boot Services */
    fw_hdr(pc, u->bootsvc, 0x56524553544f4f42ull, 376);
    static const struct { int off, id; } bs[] = {
        {24,S_RaiseTPL},{32,S_RestoreTPL},{40,S_AllocatePages},{48,S_FreePages},{56,S_GetMemoryMap},{64,S_AllocatePool},{72,S_FreePool},{80,S_CreateEvent},{88,S_SetTimer},
        {96,S_WaitForEvent},{104,S_SignalEvent},{112,S_CloseEvent},{120,S_CheckEvent},{128,S_InstallProtocolInterface},{136,S_ReinstallProtocolInterface},
        {144,S_UninstallProtocolInterface},{152,S_HandleProtocol},{168,S_RegisterProtocolNotify},{176,S_LocateHandle},{184,S_LocateDevicePath},{192,S_InstallConfigurationTable},
        {200,S_LoadImage},{208,S_StartImage},{216,S_Exit},{224,S_UnloadImage},{232,S_ExitBootServices},{240,S_GetNextMonotonicCount},{248,S_Stall},{256,S_SetWatchdogTimer},
        {264,S_ConnectController},{272,S_DisconnectController},{280,S_OpenProtocol},{288,S_CloseProtocol},{296,S_OpenProtocolInformation},{304,S_ProtocolsPerHandle},
        {312,S_LocateHandleBuffer},{320,S_LocateProtocol},{328,S_InstallMultipleProtocolInterfaces},{336,S_UninstallMultipleProtocolInterfaces},{344,S_CalculateCrc32},
        {352,S_CopyMem},{360,S_SetMem},{368,S_CreateEventEx} };
    for (unsigned i = 0; i < sizeof bs / sizeof bs[0]; i++) fw_w64(pc, u->bootsvc + (uint64_t)bs[i].off, fw_stub(bs[i].id));
    fw_hdr_crc(pc, u->bootsvc, 376);
    /* Runtime Services */
    fw_hdr(pc, u->rtsvc, 0x56524553544e5552ull, 136);
    for (int i = S_GetTime; i <= S_QueryVariableInfo; i++) fw_w64(pc, u->rtsvc + 24u + 8u * (uint32_t)(i - S_GetTime), fw_stub(i));
    fw_hdr_crc(pc, u->rtsvc, 136);
    /* Konsole */
    u->conout_mode = fw_fest(pc, 32);
    fw_w32(pc, u->conout_mode, 1); fw_w32(pc, u->conout_mode + 4, 0); fw_w32(pc, u->conout_mode + 8, 7); fw_w8(pc, u->conout_mode + 20, 1);
    u->conout = fw_fest(pc, 96);
    for (int i = 0; i < 9; i++) fw_w64(pc, u->conout + 8u * (uint32_t)i, fw_stub(S_TxtReset + i));
    fw_w64(pc, u->conout + 72, u->conout_mode);
    u->conin = fw_fest(pc, 32);
    fw_w64(pc, u->conin, fw_stub(S_InReset)); fw_w64(pc, u->conin + 8, fw_stub(S_InReadKey));
    u->conin_ev = fw_ev_neu(pc, 0x100, 8, 0, 0);
    fw_w64(pc, u->conin + 16, u->conin_ev);
    /* Grafikausgabe */
    u->gop_info = fw_fest(pc, 48); u->gop_mode = fw_fest(pc, 48); u->gop = fw_fest(pc, 32);
    fw_w32(pc, u->gop_info + 12, 1);                                   /* PixelBlueGreenRedReserved8BitPerColor */
    fw_w32(pc, u->gop_mode, 6); fw_w64(pc, u->gop_mode + 8, u->gop_info); fw_w64(pc, u->gop_mode + 16, 36); fw_w64(pc, u->gop_mode + 24, u->fb_base);
    fw_w64(pc, u->gop, fw_stub(S_GopQueryMode)); fw_w64(pc, u->gop + 8, fw_stub(S_GopSetMode)); fw_w64(pc, u->gop + 16, fw_stub(S_GopBlt)); fw_w64(pc, u->gop + 24, u->gop_mode);
    /* Zufall */
    u->rng = fw_fest(pc, 32);
    fw_w64(pc, u->rng, fw_stub(S_RngGetInfo)); fw_w64(pc, u->rng + 8, fw_stub(S_RngGetRNG));
    /* Systemtabelle */
    fw_hdr(pc, u->systab, 0x5453595320494249ull, 120);
    uint32_t h_con = fw_handle_neu(pc);
    fw_w64(pc, u->systab + 24, vendor); fw_w32(pc, u->systab + 32, 0x00010000);
    fw_w64(pc, u->systab + 40, fw_handle_wert(pc, h_con)); fw_w64(pc, u->systab + 48, u->conin);
    fw_w64(pc, u->systab + 56, fw_handle_wert(pc, h_con)); fw_w64(pc, u->systab + 64, u->conout);
    fw_w64(pc, u->systab + 72, fw_handle_wert(pc, h_con)); fw_w64(pc, u->systab + 80, u->conout);
    fw_w64(pc, u->systab + 88, u->rtsvc); fw_w64(pc, u->systab + 96, u->bootsvc); fw_w64(pc, u->systab + 112, u->cfg_tab);
    fw_proto_dazu(pc, h_con, G_TEXTOUT, u->conout); fw_proto_dazu(pc, h_con, G_TEXTIN, u->conin);
    fw_proto_dazu(pc, h_con, G_GOP, u->gop); fw_proto_dazu(pc, h_con, G_RNG, u->rng);
    u->fw_handle = fw_handle_wert(pc, fw_handle_neu(pc));
    u->acpi_rsdp = VM_ACPI_BASIS;
    fw_cfg_dazu(pc, G_ACPI20, u->acpi_rsdp); fw_cfg_dazu(pc, G_ACPI10, u->acpi_rsdp);
    fw_smbios_bauen(pc);
}

/* ================================================================ Dateizugriff (FAT / ISO) */
static void fw_pfad_kombi(const uint16_t* base, const uint16_t* rel, uint16_t* out) {
    int n = 0; out[0] = 0;
    if (rel[0] != '\\' && rel[0] != '/') { n = fw_ucs_len(base); if (n > 120) n = 120; for (int i = 0; i < n; i++) out[i] = base[i]; out[n] = 0; }
    const uint16_t* p = rel;
    while (*p) {
        while (*p == '\\' || *p == '/') p++;
        if (!*p) break;
        uint16_t t[130]; int tn = 0;
        while (*p && *p != '\\' && *p != '/' && tn < 129) t[tn++] = *p++;
        t[tn] = 0;
        if (tn == 1 && t[0] == '.') continue;
        if (tn == 2 && t[0] == '.' && t[1] == '.') { while (n > 0 && out[n - 1] != '\\') n--; if (n > 0) n--; out[n] = 0; continue; }
        if (n + 1 + tn >= 128) break;
        out[n++] = '\\'; for (int i = 0; i < tn; i++) out[n++] = t[i]; out[n] = 0;
    }
    if (n == 0) { out[0] = '\\'; out[1] = 0; }
}
/* Pfad auf Volume aufloesen: 1 = gefunden. a = Gruppe (FAT: clus/size; ISO: lba/len), dir */
static int fw_vol_pfad(vm_pc* pc, int vi, const uint16_t* pfad, uint32_t* a, uint32_t* groesse, int* dir) {
    vm_vol_fw* vf = &pc->uefi.vol[vi];
    if (pfad[0] == '\\' && !pfad[1]) {
        *dir = 1; *groesse = 0;
        if (vf->art == 1) { vm_fat* f = (vm_fat*)vf->fs; *a = f->typ == 32 ? f->root_clus : 0; }
        else { vm_iso* i = (vm_iso*)vf->fs; *a = i->root_lba; *groesse = i->root_len; }
        return 1;
    }
    if (vf->art == 1) { vm_fat_ent e; if (!vm_fat_pfad(pc, (vm_fat*)vf->fs, pfad, &e)) return 0; *a = e.clus; *groesse = e.size; *dir = e.ist_dir; return 1; }
    vm_iso_ent e; if (!vm_iso_pfad(pc, (vm_iso*)vf->fs, pfad, &e)) return 0; *a = e.lba; *groesse = e.len; *dir = e.ist_dir; return 1;
}
static int fw_vol_lesen(vm_pc* pc, int vi, uint32_t a, uint32_t size, uint64_t off, uint64_t ziel, uint32_t len) {
    vm_vol_fw* vf = &pc->uefi.vol[vi];
    static uint8_t tmp[65536];
    while (len) {
        uint32_t m = len > sizeof tmp ? (uint32_t)sizeof tmp : len;
        if (off + m > size) return 0;
        if (vf->art == 1) { if (!vm_fat_lesen(pc, (vm_fat*)vf->fs, a, (uint32_t)off, tmp, m)) return 0; }
        else { vm_iso* i = (vm_iso*)vf->fs; if (!vm_vol_lesen(pc, &i->v, (uint64_t)a * 2048 + off, tmp, m)) return 0; }
        if (!fw_schreibe(pc, ziel, tmp, m)) return 0;
        ziel += m; off += m; len -= m;
    }
    return 1;
}
static int fw_file_neu(vm_pc* pc, int vi, int dir, uint32_t a, uint32_t size, const uint16_t* name) {
    vm_uefi* u = &pc->uefi;
    for (int i = 0; i < 48; i++) if (!u->file[i].used) {
        vm_file_fw* f = &u->file[i];
        uint64_t g = fw_pool_alloc(pc, 4, 88); if (!g) return -1;
        __builtin_memset(f, 0, sizeof *f);
        f->used = 1; f->vol = vi; f->dir = dir; f->clus = a; f->size = size; f->addr = g;
        for (int k = 0; k < 129 && name[k]; k++) f->name[k] = name[k];
        fw_w64(pc, g, 0x00010000);
        for (int k = 0; k < 10; k++) fw_w64(pc, g + 8 + 8u * (uint32_t)k, fw_stub(S_FOpen + k));
        return i;
    }
    return -1;
}
static int fw_file_von(vm_pc* pc, uint64_t a) { for (int i = 0; i < 48; i++) if (pc->uefi.file[i].used && pc->uefi.file[i].addr == a) return i; return -1; }
static uint32_t fw_fileinfo(uint8_t* b, uint64_t size, int dir, const uint16_t* name) {
    int n = fw_ucs_len(name); uint32_t tot = 80 + 2u * (uint32_t)(n + 1);
    __builtin_memset(b, 0, tot);
    __builtin_memcpy(b, &tot, 4); __builtin_memcpy(b + 8, &size, 8);
    uint64_t ps = (size + 511) & ~511ull; __builtin_memcpy(b + 16, &ps, 8);
    uint64_t at = dir ? 0x11 : 0x01; __builtin_memcpy(b + 72, &at, 8);
    for (int i = 0; i <= n; i++) { b[80 + 2 * i] = (uint8_t)name[i]; b[81 + 2 * i] = (uint8_t)(name[i] >> 8); }
    return tot;
}
/* ganze Datei in neuen Pool-Puffer laden */
static uint64_t fw_datei_laden(vm_pc* pc, int di, const uint16_t* pfad, uint32_t* groesse) {
    vm_uefi* u = &pc->uefi;
    if (di < 0 || u->dev[di].vol < 0) return 0;
    int vi = u->dev[di].vol; uint32_t a, sz; int dir;
    if (!fw_vol_pfad(pc, vi, pfad, &a, &sz, &dir) || dir) return 0;
    uint64_t buf = fw_pool_alloc(pc, 2, sz ? sz : 1); if (!buf) return 0;
    if (!fw_vol_lesen(pc, vi, a, sz, 0, buf, sz)) { fw_pool_frei(pc, buf); return 0; }
    *groesse = sz; return buf;
}

/* ================================================================ PE-Lader */
static uint64_t fw_pe_laden(vm_pc* pc, uint64_t src, uint32_t sz, uint64_t* base, uint64_t* isz, uint64_t* entry, int* subsys, uint32_t* fehlerzeile) {
    static uint8_t h[8192];
    uint32_t hl = sz < sizeof h ? sz : (uint32_t)sizeof h;
    if (hl < 0x100 || !fw_lies(pc, src, h, hl) || h[0] != 'M' || h[1] != 'Z') return E_LOAD_ERROR;
    uint32_t pe; __builtin_memcpy(&pe, h + 0x3C, 4);
    if (pe + 264 > hl || __builtin_memcmp(h + pe, "PE\0\0", 4)) return E_LOAD_ERROR;
    uint16_t mach, nsec, optsz, magic; __builtin_memcpy(&mach, h + pe + 4, 2); __builtin_memcpy(&nsec, h + pe + 6, 2); __builtin_memcpy(&optsz, h + pe + 20, 2);
    const uint8_t* o = h + pe + 24; __builtin_memcpy(&magic, o, 2);
    if (mach != 0x8664 || magic != 0x20B) { *fehlerzeile = mach; return E_UNSUPPORTED; }
    uint32_t ep, sa, soi, soh, rrva = 0, rsz = 0; uint64_t ib; uint16_t ss;
    __builtin_memcpy(&ep, o + 16, 4); __builtin_memcpy(&ib, o + 24, 8); __builtin_memcpy(&sa, o + 32, 4); __builtin_memcpy(&soi, o + 56, 4); __builtin_memcpy(&soh, o + 60, 4); __builtin_memcpy(&ss, o + 68, 2);
    uint32_t nrva; __builtin_memcpy(&nrva, o + 108, 4);
    if (nrva > 5) { __builtin_memcpy(&rrva, o + 112 + 40, 4); __builtin_memcpy(&rsz, o + 112 + 44, 4); }
    if (!soi || soi > 0x20000000u || pe + 24u + optsz + 40u * nsec > hl) return E_LOAD_ERROR;
    uint64_t pages = (soi + 4095) / 4096, ext = sa > 4096 ? sa / 4096 : 0, a;
    if (!fw_mm_alloc(pc, 0, 1, pages + ext, &a)) return E_NO_RES;
    if (ext) { uint64_t al = (a + sa - 1) & ~(uint64_t)(sa - 1); if (al + pages * 4096 > a + (pages + ext) * 4096) al = a; a = al; }
    fw_null(pc, a, (uint32_t)(pages * 4096));
    if (soh > soi) soh = soi;
    { uint32_t k = soh < hl ? soh : hl; fw_schreibe(pc, a, h, k); }
    const uint8_t* s = o + optsz;
    static uint8_t tmp[65536];
    for (int i = 0; i < nsec; i++, s += 40) {
        uint32_t vs, va, rs, rp; __builtin_memcpy(&vs, s + 8, 4); __builtin_memcpy(&va, s + 12, 4); __builtin_memcpy(&rs, s + 16, 4); __builtin_memcpy(&rp, s + 20, 4);
        uint32_t n = rs; if (vs && vs < n) n = vs;
        if (!rs || !n) continue;
        if (va + n > soi || rp + n > sz) { fw_mm_frei(pc, a, pages); return E_LOAD_ERROR; }
        for (uint32_t off = 0; off < n; off += sizeof tmp) {
            uint32_t m = n - off < sizeof tmp ? n - off : (uint32_t)sizeof tmp;
            if (!fw_lies(pc, src + rp + off, tmp, m) || !fw_schreibe(pc, a + va + off, tmp, m)) { fw_mm_frei(pc, a, pages); return E_LOAD_ERROR; }
        }
    }
    uint64_t delta = a - ib;
    if (delta && rrva && rsz) {
        uint32_t p = 0;
        while (p + 8 <= rsz) {
            uint32_t pg = fw_r32(pc, a + rrva + p), bl = fw_r32(pc, a + rrva + p + 4);
            if (bl < 8 || p + bl > rsz) break;
            for (uint32_t q = 8; q + 2 <= bl; q += 2) {
                uint16_t e = fw_r16(pc, a + rrva + p + q); uint32_t t = e >> 12, ofs = pg + (e & 0xFFF);
                if (ofs + 8 > soi) continue;
                if (t == 10) fw_w64(pc, a + ofs, fw_r64(pc, a + ofs) + delta);
                else if (t == 3) fw_w32(pc, a + ofs, fw_r32(pc, a + ofs) + (uint32_t)delta);
            }
            p += bl;
        }
    }
    *base = a; *isz = soi; *entry = a + ep; *subsys = ss;
    return EFI_OK;
}

/* ================================================================ Abbilder */
static int fw_dev_von_dp(vm_pc* pc, uint64_t dp, uint64_t* file_node) {
    /* sucht das Laufwerk, dessen Pfad Anfang des Pfades dp ist; file_node = Adresse des Dateipfad-Knotens (04/04) */
    uint32_t n = 0, fn = ~0u; uint8_t t[256];
    for (int i = 0; i < 32; i++) {
        uint8_t ty = fw_r8(pc, dp + n), st = fw_r8(pc, dp + n + 1); uint16_t l = fw_r16(pc, dp + n + 2);
        if (l < 4) break;
        if (ty == 4 && st == 4) { fn = n; break; }
        n += l; if (ty == 0x7F) break;
    }
    if (fn == ~0u) return -1;
    if (fn > sizeof t - 4) return -1;
    fw_lies(pc, dp, t, fn);
    for (int d = 0; d < pc->uefi.dev_n; d++) {
        uint32_t dl = fw_dp_laenge(pc, pc->uefi.dev[d].dp) - 4;
        if (dl != fn) continue;
        uint8_t u2[256]; fw_lies(pc, pc->uefi.dev[d].dp, u2, dl);
        if (!__builtin_memcmp(u2, t, fn)) { *file_node = dp + fn; return d; }
    }
    return -1;
}
static uint64_t fw_sb_bild_pruefen(vm_uefi* u, const uint8_t* im, uint32_t sz);
static uint64_t fw_bild_laden(vm_pc* pc, uint64_t parent, int di, const uint16_t* pfad, uint64_t src, uint32_t sz, uint64_t* handle_aus) {
    vm_uefi* u = &pc->uefi;
    uint64_t buf = src; int frei = 0;
    if (!buf) { buf = fw_datei_laden(pc, di, pfad, &sz); if (!buf) return E_NOT_FOUND; frei = 1; }
    uint64_t base, isz, entry; int ss; uint32_t fz = 0;
    uint64_t st = fw_sb_bild_pruefen(u, u->sb_an ? fw_p(pc, buf, sz) : 0, sz);
    if (!st) st = fw_pe_laden(pc, buf, sz, &base, &isz, &entry, &ss, &fz);
    if (frei) fw_pool_frei(pc, buf);
    if (st) return st;
    if (u->img_n >= 24) { fw_mm_frei(pc, base, (isz + 4095) / 4096); return E_NO_RES; }
    uint32_t hi = fw_handle_neu(pc); if (!hi) return E_NO_RES;
    vm_img_fw* im = &u->img[u->img_n++];
    __builtin_memset(im, 0, sizeof *im);
    im->base = base; im->size = isz; im->entry = entry; im->handle_i = hi;
    uint64_t li = fw_pool_alloc(pc, 4, 96); fw_null(pc, li, 96);
    im->li = li;
    fw_w32(pc, li, 0x1000); fw_w64(pc, li + 8, parent); fw_w64(pc, li + 16, u->systab);
    if (di >= 0) {
        fw_w64(pc, li + 24, fw_handle_wert(pc, u->dev[di].handle_i));
        uint16_t p2[130]; fw_pfad_kombi(pfad, pfad, p2);
        int pn = fw_ucs_len(p2); uint32_t nl = 4 + 2u * (uint32_t)(pn + 1);
        uint64_t fp = fw_pool_alloc(pc, 4, nl + 4);
        fw_w8(pc, fp, 4); fw_w8(pc, fp + 1, 4); fw_w16(pc, fp + 2, (uint16_t)nl); fw_schreibe(pc, fp + 4, p2, 2u * (uint32_t)(pn + 1));
        uint8_t e[4] = { 0x7F, 0xFF, 4, 0 }; fw_schreibe(pc, fp + nl, e, 4);
        fw_w64(pc, li + 32, fp);
        /* vollstaendiger Pfad */
        uint32_t dl = fw_dp_laenge(pc, u->dev[di].dp) - 4;
        uint64_t full = fw_pool_alloc(pc, 4, dl + nl + 4);
        uint8_t tmp[256]; if (dl <= sizeof tmp) { fw_lies(pc, u->dev[di].dp, tmp, dl); fw_schreibe(pc, full, tmp, dl); }
        fw_lies(pc, fp, tmp, nl + 4 <= sizeof tmp ? nl + 4 : 4); fw_schreibe(pc, full + dl, tmp, nl + 4);
        fw_proto_dazu(pc, hi, G_DEVPATH, full);
        fw_proto_dazu(pc, hi, G_LI_DEVPATH, full);
    }
    fw_w32(pc, li + 48, 0);
    if (u->load_opts_n) {
        uint64_t lo = fw_pool_alloc(pc, 4, 2u * (uint32_t)(u->load_opts_n + 1));
        fw_schreibe(pc, lo, u->load_opts, 2u * (uint32_t)(u->load_opts_n + 1));
        fw_w32(pc, li + 48, 2u * (uint32_t)(u->load_opts_n + 1)); fw_w64(pc, li + 56, lo);
    }
    fw_w64(pc, li + 64, base); fw_w64(pc, li + 72, isz); fw_w32(pc, li + 80, 1); fw_w32(pc, li + 84, 2);
    fw_proto_dazu(pc, hi, G_LOADED_IMAGE, li);
    *handle_aus = fw_handle_wert(pc, hi);
    return EFI_OK;
}
static void fw_cpu_register(vm_cpu* c, const uint64_t* r) { for (int i = 0; i < 16; i++) c->r[i] = r[i]; }

/* ctx: fl 0 = StartImage aus dem Gast, 1 = von der Bootverwaltung, 2 = Benachrichtigung */
static void fw_bild_start(vm_pc* pc, uint64_t handle, int top) {
    vm_uefi* u = &pc->uefi; vm_cpu* c = &pc->cpu;
    uint32_t hi = fw_handle_index(pc, handle); int ii = -1;
    for (int i = 0; i < u->img_n; i++) if (u->img[i].handle_i == hi) ii = i;
    if (ii < 0 || u->ctx_n >= 8) { c->r[0] = E_INVALID; return; }
    vm_img_fw* im = &u->img[ii];
    vm_ctx_fw* x = &u->ctx[u->ctx_n++];
    for (int i = 0; i < 16; i++) x->r[i] = c->r[i];
    x->img = (uint32_t)ii; x->fl = c->eflags;
    x->rip = top ? 0 : fw_r64(pc, c->r[VM_ESP]); if (!top) x->r[VM_ESP] += 8;
    x->art = top ? 1 : 0;
    uint64_t stk; if (!fw_mm_alloc(pc, 0, 4, 64, &stk)) { u->ctx_n--; c->r[0] = E_NO_RES; return; }
    im->stack = stk; im->gestartet = 1;
    uint64_t sp = stk + 64 * 4096 - 40;
    fw_w64(pc, sp, fw_stub(S_ImageReturn));
    c->r[VM_ECX] = handle; c->r[VM_EDX] = u->systab; c->r[VM_ESP] = sp; c->eip = im->entry; c->eflags = 2;
    u->umgel = 1;
}
static void fw_bild_frei(vm_pc* pc, int ii, uint64_t status) {
    vm_uefi* u = &pc->uefi; vm_img_fw* im = &u->img[ii];
    if (im->stack) { fw_mm_frei(pc, im->stack, 64); im->stack = 0; }
    im->gestartet = 0;
    if (status != EFI_OK || 1) {
        /* Protokolle des Handles entfernen und Abbild freigeben (Anwendungen werden entladen) */
        int m = 0;
        for (int i = 0; i < u->prot_n; i++) if (u->prot[i].h != im->handle_i) u->prot[m++] = u->prot[i];
        u->prot_n = m;
        if (im->base) { fw_mm_frei(pc, im->base, (im->size + 4095) / 4096); im->base = 0; }
    }
}

static void fw_bds_probiere(vm_pc* pc);
static void fw_bild_ende(vm_pc* pc, uint64_t status, uint32_t datasize, uint64_t data) {
    vm_uefi* u = &pc->uefi; vm_cpu* c = &pc->cpu;
    if (!u->ctx_n) { fw_bds_probiere(pc); return; }
    vm_ctx_fw* x = &u->ctx[u->ctx_n - 1];
    if (x->art > 1) { u->umgel = 0; c->r[0] = E_INVALID; return; }
    u->ctx_n--;
    int top = x->art == 1;
    fw_bild_frei(pc, (int)x->img, status);
    if (top) {
        fw_print(pc, "\nImage returned: "); fw_print_hex(pc, status); fw_print(pc, "\n");
        fw_bds_probiere(pc);
        u->umgel = 1; return;
    }
    if (datasize && data && x->r[2] && x->r[8]) {
        uint64_t p = fw_pool_alloc(pc, 4, datasize);
        if (p) { uint8_t t[256]; uint32_t m = datasize < sizeof t ? datasize : (uint32_t)sizeof t; fw_lies(pc, data, t, m); fw_schreibe(pc, p, t, m); fw_w64(pc, x->r[8], p); fw_w64(pc, x->r[2], datasize); }
    } else if (x->r[2]) fw_w64(pc, x->r[2], 0);
    fw_cpu_register(c, x->r); c->eip = x->rip; c->eflags = x->fl;
    c->r[0] = status;
    u->umgel = 1;
}

/* ================================================================ Bootverwaltung */
static void fw_bds_idle(vm_pc* pc) {
    vm_uefi* u = &pc->uefi; vm_cpu* c = &pc->cpu;
    fw_print(pc, "\nNo bootable device found. Insert a CD or disk and press any key to restart.\n");
    u->idle = 1; c->eip = fw_stub(S_FwIdle); c->r[VM_ESP] = FW_STACK_TOP - 64; u->umgel = 1;
}
static void fw_bds_probiere(vm_pc* pc) {
    vm_uefi* u = &pc->uefi;
    while (u->cand_i < u->cand_n) {
        int ci = u->cand_i++; int di = u->cand_dev[ci];
        uint16_t pf[130]; fw_ascii_ucs(fw_boot_pfade[u->cand_pfad[ci]], pf);
        uint64_t h;
        uint64_t st = fw_bild_laden(pc, u->fw_handle, di, pf, 0, 0, &h);
        if (st == E_NOT_FOUND) continue;
        if (st) { fw_print(pc, "Cannot load "); fw_print(pc, fw_boot_pfade[u->cand_pfad[ci]]); fw_print(pc, ": "); fw_print_hex(pc, st); fw_print(pc, "\n"); continue; }
        fw_print(pc, "Booting "); fw_print(pc, fw_boot_pfade[u->cand_pfad[ci]]); fw_print(pc, u->dev[di].lw == 5 ? " from CD\n" : " from disk\n");
        fw_bild_start(pc, h, 1);
        return;
    }
    fw_bds_idle(pc);
}
static void fw_bds_liste(vm_pc* pc) {
    vm_uefi* u = &pc->uefi; u->cand_n = 0; u->cand_i = 0;
    for (int pass = 0; pass < 2; pass++)
        for (int d = 0; d < u->dev_n; d++) {
            vm_dev* v = &u->dev[d];
            if (v->vol < 0 || (pass == 0) != (v->lw == 5)) continue;
            for (int p = 0; p < (v->lw == 5 ? 1 : 4); p++) if (u->cand_n < 24) { u->cand_dev[u->cand_n] = d; u->cand_pfad[u->cand_n] = p; u->cand_n++; }
        }
}

/* ================================================================ Variablen */
static int fw_var_suche(vm_uefi* u, const uint16_t* nm, int nl, const uint8_t* g, uint32_t* off) {
    uint32_t o = 0;
    while (o + 28 <= u->vars_len) {
        uint32_t n, d; __builtin_memcpy(&n, u->vars + o, 4); __builtin_memcpy(&d, u->vars + o + 4, 4);
        if ((int)n == nl && vm_guid_gl(u->vars + o + 12, g) && !__builtin_memcmp(u->vars + o + 28, nm, 2u * (uint32_t)nl)) { *off = o; return 1; }
        o += 28 + 2 * n + d;
    }
    return 0;
}
static uint32_t fw_var_groesse(vm_uefi* u, uint32_t o) { uint32_t n, d; __builtin_memcpy(&n, u->vars + o, 4); __builtin_memcpy(&d, u->vars + o + 4, 4); return 28 + 2 * n + d; }
static int fw_var_setzen(vm_uefi* u, const uint16_t* nm, int nl, const uint8_t* g, uint32_t attr, const uint8_t* data, uint32_t dl) {
    uint32_t o;
    if (fw_var_suche(u, nm, nl, g, &o)) {
        uint32_t gr = fw_var_groesse(u, o);
        __builtin_memmove(u->vars + o, u->vars + o + gr, u->vars_len - o - gr); u->vars_len -= gr;
    }
    if (!dl || !attr) return 1;
    uint32_t need = 28 + 2u * (uint32_t)nl + dl;
    if (u->vars_len + need > sizeof u->vars) return 0;
    uint8_t* p = u->vars + u->vars_len; uint32_t n32 = (uint32_t)nl;
    __builtin_memcpy(p, &n32, 4); __builtin_memcpy(p + 4, &dl, 4); __builtin_memcpy(p + 8, &attr, 4); __builtin_memcpy(p + 12, g, 16);
    __builtin_memcpy(p + 28, nm, 2u * (uint32_t)nl); __builtin_memcpy(p + 28 + 2 * nl, data, dl);
    u->vars_len += need; if (attr & 1) u->nv_dirty = 1;
    return 1;
}
static void fw_var_host(vm_uefi* u, const char* name, const uint8_t* g, const void* data, uint32_t dl) {
    uint16_t w[64]; fw_ascii_ucs(name, w);
    fw_var_setzen(u, w, fw_ucs_len(w), g, 3, (const uint8_t*)data, dl);
}
#include "vmpc_sb.h"
/* NVRAM: nur dauerhafte Variablen (Attribut 1) */
#define VM_NV_MAX 65536u
static uint32_t fw_nv_kopie(const uint8_t* src, uint32_t len, uint8_t* dst) {
    uint32_t o = 0, n = 0;
    while (o + 28 <= len) {
        uint32_t nl, dl, at; __builtin_memcpy(&nl, src + o, 4); __builtin_memcpy(&dl, src + o + 4, 4); __builtin_memcpy(&at, src + o + 8, 4);
        uint32_t gr = 28 + 2 * nl + dl; if (gr > len - o) break;
        if ((at & 1) && n + gr <= VM_NV_MAX) { __builtin_memcpy(dst + n, src + o, gr); n += gr; }
        o += gr;
    }
    return n;
}
void vm_uefi_nv_export(vm_pc* pc) {
    vm_uefi* u = &pc->uefi; if (!pc->nv_buf) return;
    uint8_t* tmp = sb_puf;
    uint32_t n = fw_nv_kopie(u->vars, u->vars_len, tmp);
    __builtin_memcpy(pc->nv_buf, tmp, n); pc->nv_n = n; pc->nv_neu = 1; u->nv_dirty = 0;
}

/* ================================================================ Ein-/Ausgabe von Bloecken */
static int fw_dev_von(vm_pc* pc, uint64_t t, int dio) {
    for (int i = 0; i < pc->uefi.dev_n; i++) if ((dio ? pc->uefi.dev[i].dio : pc->uefi.dev[i].bio) == t) return i;
    return -1;
}
static uint64_t fw_blk_lesen(vm_pc* pc, int di, uint64_t off, uint64_t buf, uint64_t len) {
    vm_dev* d = &pc->uefi.dev[di]; vm_vol v = { d->lw, d->bs, d->start, d->n };
    static uint8_t tmp[65536];
    if (off + len > d->n * d->bs) return E_INVALID;
    while (len) {
        uint32_t m = len > sizeof tmp ? (uint32_t)sizeof tmp : (uint32_t)len;
        if (!vm_vol_lesen(pc, &v, off, tmp, m)) return E_DEVICE;
        if (!fw_schreibe(pc, buf, tmp, m)) return E_INVALID;
        buf += m; off += m; len -= m;
    }
    return EFI_OK;
}
static uint64_t fw_blk_schreiben(vm_pc* pc, int di, uint64_t off, uint64_t buf, uint64_t len) {
    vm_dev* d = &pc->uefi.dev[di]; vm_vol v = { d->lw, d->bs, d->start, d->n };
    static uint8_t tmp[65536];
    if (d->lw == 5 || pc->lw[d->lw].nur_lesen || d->bs != 512 || !pc->disk_schreiben) return E_WRITE_PROT;
    if (off + len > d->n * 512) return E_INVALID;
    while (len) {
        uint32_t ofs = (uint32_t)(off & 511);
        uint64_t sek = d->start + (off >> 9);
        if (!ofs && len >= 512) {
            uint32_t m = len > sizeof tmp ? (uint32_t)sizeof tmp : (uint32_t)len; m &= ~511u;
            if (!fw_lies(pc, buf, tmp, m) || !pc->disk_schreiben(pc->host, d->lw, (uint32_t)sek, m / 512, tmp)) return E_DEVICE;
            buf += m; off += m; len -= m;
        } else {
            uint8_t s[512]; uint32_t m = 512 - ofs; if (m > len) m = (uint32_t)len;
            vm_vol w = { d->lw, 512, sek, 1 };
            if (!vm_vol_lesen(pc, &w, 0, s, 512) || !fw_lies(pc, buf, s + ofs, m) || !pc->disk_schreiben(pc->host, d->lw, (uint32_t)sek, 1, s)) return E_DEVICE;
            buf += m; off += m; len -= m;
        }
    }
    (void)v;
    return EFI_OK;
}

/* ================================================================ Dienste-Verteiler */
static uint64_t fw_alloc_rng(vm_pc* pc) { uint64_t x = pc->uefi.rng_zustand; if (!x) x = 0x9E3779B97F4A7C15ull ^ pc->cpu.tsc; x ^= x << 13; x ^= x >> 7; x ^= x << 17; pc->uefi.rng_zustand = x; return x; }

static void fw_notify_einspeisen(vm_pc* pc) {
    vm_uefi* u = &pc->uefi; vm_cpu* c = &pc->cpu;
    if (!u->notif_n || u->bs_aus > 1) return;
    if (u->ctx_n && u->ctx[u->ctx_n - 1].art == 2) return;                    /* keine Verschachtelung */
    if (u->ctx_n >= 8) return;
    uint64_t evh = u->notif_ev[0];
    for (int i = 1; i < u->notif_n; i++) u->notif_ev[i - 1] = u->notif_ev[i];
    u->notif_n--;
    int ei = fw_ev_index(pc, evh); if (ei < 0) return;
    vm_ev* e = &u->ev[ei]; e->signaled = 0;
    vm_ctx_fw* x = &u->ctx[u->ctx_n++];
    for (int i = 0; i < 16; i++) x->r[i] = c->r[i];
    x->rip = c->eip; x->fl = c->eflags; x->art = 2; x->img = 0;
    uint64_t sp = ((c->r[VM_ESP] & ~15ull) - 64) - 8;
    fw_w64(pc, sp, fw_stub(S_NotifyReturn));
    c->r[VM_ESP] = sp; c->r[VM_ECX] = e->addr; c->r[VM_EDX] = e->ctx; c->eip = e->notify; c->eflags = 2;
}

static void fw_aufruf(vm_pc* pc, int idx) {
    vm_uefi* u = &pc->uefi; vm_cpu* c = &pc->cpu;
    uint64_t r = EFI_OK;
    u->yield = 0; u->umgel = 0; pc->warte = 0;
    if (idx >= S_ANZAHL) return;
    if (u->bs_aus && idx < S_GetTime && idx != S_NotifyReturn) { c->r[0] = E_UNSUPPORTED; return; }       /* Boot-Dienste nach ExitBootServices */
    if (pc->uefi.dbg && idx != S_TxtOutputString && idx != S_InReadKey && idx != S_WaitForEvent && idx != S_FwIdle) { fw_dbg(pc, "[fw] "); fw_dbg(pc, fw_namen[idx]); fw_dbg(pc, " "); fw_dbg_hex(pc, ARG(0)); fw_dbg(pc, " "); fw_dbg_hex(pc, ARG(1)); fw_dbg(pc, "\n"); }
    fw_ev_timer_pruefen(pc);
    switch (idx) {
    case S_RaiseTPL: r = (uint64_t)u->tpl; u->tpl = (int)ARG(0); break;
    case S_RestoreTPL: u->tpl = (int)ARG(0); break;
    case S_AllocatePages: {
        uint64_t a = fw_r64(pc, ARG(3));
        if (ARG(2) == 0) { r = E_INVALID; break; }
        if (!fw_mm_alloc(pc, (int)ARG(0), (uint32_t)ARG(1), ARG(2), &a)) r = E_NOT_FOUND; else fw_w64(pc, ARG(3), a);
        break; }
    case S_FreePages: fw_mm_frei(pc, ARG(0), ARG(1)); break;
    case S_GetMemoryMap: {
        uint64_t sp = ARG(0), mp = ARG(1);
        uint64_t have = fw_r64(pc, sp), need = (uint64_t)(u->mm_n + 6) * 48;
        fw_w64(pc, sp, need);
        if (ARG(3)) fw_w64(pc, ARG(3), 48);
        if (ARG(4)) fw_w32(pc, ARG(4), 1);
        if (have < need) { r = E_TOO_SMALL; break; }
        fw_w64(pc, sp, (uint64_t)u->mm_n * 48);
        for (int i = 0; i < u->mm_n; i++) {
            vm_mm* m = &u->mm[i]; uint64_t at = 0xF;
            if (m->typ == 11 || m->typ == 12) at = 1 | 0x8000000000000000ull;
            if (m->typ == 5 || m->typ == 6) at |= 0x8000000000000000ull;
            uint8_t d[48]; __builtin_memset(d, 0, 48);
            __builtin_memcpy(d, &m->typ, 4); __builtin_memcpy(d + 8, &m->start, 8); __builtin_memcpy(d + 24, &m->pages, 8); __builtin_memcpy(d + 32, &at, 8);
            fw_schreibe(pc, mp + 48u * (uint32_t)i, d, 48);
        }
        if (ARG(2)) fw_w64(pc, ARG(2), u->mapkey);
        break; }
    case S_AllocatePool: { uint64_t p = fw_pool_alloc(pc, (uint32_t)ARG(0), ARG(1)); if (!p) r = E_NO_RES; else fw_w64(pc, ARG(2), p); break; }
    case S_FreePool: if (!fw_pool_frei(pc, ARG(0))) r = E_INVALID; break;
    case S_CreateEvent: case S_CreateEventEx: {
        uint64_t out = idx == S_CreateEvent ? ARG(4) : ARG(5);
        uint64_t e = fw_ev_neu(pc, (uint32_t)ARG(0), (uint32_t)ARG(1), ARG(2), ARG(3));
        if (!e) r = E_NO_RES; else {
            fw_w64(pc, out, e);
            if (idx == S_CreateEventEx && ARG(4)) { uint8_t g[16]; fw_lies(pc, ARG(4), g, 16); static const uint8_t ebs[16] = { 0x2d,0x13,0x9d,0x27,0x8d,0x8b,0x3d,0x41,0x93,0x8d,0x69,0x23,0xf5,0xf3,0xc0,0x95 }; (void)ebs; if (u->ev[fw_ev_index(pc, e)].typ == 0) u->ev[fw_ev_index(pc, e)].typ = 0x200; }
        }
        break; }
    case S_SetTimer: {
        int i = fw_ev_index(pc, ARG(0)); if (i < 0) { r = E_INVALID; break; }
        vm_ev* e = &u->ev[i];
        if (ARG(1) == 0) e->timer_art = 0;
        else { e->timer_art = ARG(1) == 1 ? 2 : 1; e->t_periode = ARG(2) * 10; e->t_aus = fw_jetzt(pc) + e->t_periode; e->signaled = 0; }
        break; }
    case S_WaitForEvent: {
        uint64_t n = ARG(0); int gef = -1;
        for (uint64_t k = 0; k < n && k < 16; k++) {
            int i = fw_ev_index(pc, fw_r64(pc, ARG(1) + 8 * k));
            if (i < 0) { r = E_INVALID; gef = -2; break; }
            if (fw_ev_bereit(pc, i)) { gef = (int)k; u->ev[i].signaled = 0; break; }
        }
        if (gef == -2) break;
        if (gef < 0) { u->yield = 1; break; }
        fw_w64(pc, ARG(2), (uint64_t)gef);
        break; }
    case S_SignalEvent: { int i = fw_ev_index(pc, ARG(0)); if (i < 0) r = E_INVALID; else fw_ev_signal(pc, i); break; }
    case S_CloseEvent: { int i = fw_ev_index(pc, ARG(0)); if (i >= 0) u->ev[i].used = 0; break; }
    case S_CheckEvent: { int i = fw_ev_index(pc, ARG(0)); if (i < 0) { r = E_INVALID; break; } if (fw_ev_bereit(pc, i)) u->ev[i].signaled = 0; else r = E_NOT_READY; break; }
    case S_InstallProtocolInterface: {
        uint64_t hp = ARG(0); uint64_t hv = fw_r64(pc, hp); uint32_t hi = fw_handle_index(pc, hv);
        uint8_t g[16]; fw_lies(pc, ARG(1), g, 16);
        if (!hi) { hi = fw_handle_neu(pc); if (!hi) { r = E_NO_RES; break; } fw_w64(pc, hp, fw_handle_wert(pc, hi)); }
        uint64_t old; if (fw_proto_finde(pc, hi, g, &old)) { r = E_INVALID; break; }
        if (!fw_proto_dazu(pc, hi, g, ARG(3))) r = E_NO_RES;
        break; }
    case S_ReinstallProtocolInterface: case S_UninstallProtocolInterface: {
        uint32_t hi = fw_handle_index(pc, ARG(0)); uint8_t g[16]; fw_lies(pc, ARG(1), g, 16); int ok = 0;
        for (int i = 0; i < u->prot_n; i++) if (u->prot[i].h == hi && vm_guid_gl(u->prot[i].guid, g)) {
            ok = 1;
            if (idx == S_ReinstallProtocolInterface) u->prot[i].iface = ARG(3); else { for (int j = i; j + 1 < u->prot_n; j++) u->prot[j] = u->prot[j + 1]; u->prot_n--; }
            break;
        }
        if (!ok) r = E_NOT_FOUND;
        break; }
    case S_HandleProtocol: case S_OpenProtocol: {
        uint32_t hi = fw_handle_index(pc, ARG(0)); uint8_t g[16]; fw_lies(pc, ARG(1), g, 16); uint64_t ifc;
        if (!hi || !fw_proto_finde(pc, hi, g, &ifc)) { r = E_UNSUPPORTED; if (ARG(2)) fw_w64(pc, ARG(2), 0); break; }
        if (ARG(2)) fw_w64(pc, ARG(2), ifc);
        break; }
    case S_CloseProtocol: break;
    case S_OpenProtocolInformation: if (ARG(2)) fw_w64(pc, ARG(2), 0); if (ARG(3)) fw_w64(pc, ARG(3), 0); break;
    case S_RegisterProtocolNotify: r = E_UNSUPPORTED; break;
    case S_ProtocolsPerHandle: {
        uint32_t hi = fw_handle_index(pc, ARG(0)); if (!hi) { r = E_INVALID; break; }
        int n = 0; for (int i = 0; i < u->prot_n; i++) if (u->prot[i].h == hi) n++;
        uint64_t b = fw_pool_alloc(pc, 4, 24u * (uint32_t)(n ? n : 1)); if (!b) { r = E_NO_RES; break; }
        int k = 0; for (int i = 0; i < u->prot_n; i++) if (u->prot[i].h == hi) { uint64_t gp = b + 8u * (uint32_t)n + 16u * (uint32_t)k; fw_schreibe(pc, gp, u->prot[i].guid, 16); fw_w64(pc, b + 8u * (uint32_t)k, gp); k++; }
        fw_w64(pc, ARG(1), b); fw_w64(pc, ARG(2), (uint64_t)n); break; }
    case S_LocateHandle: case S_LocateHandleBuffer: {
        int typ = (int)ARG(0); uint8_t g[16] = { 0 }; uint32_t hs[400]; int n = 0;
        if (typ == 2) fw_lies(pc, ARG(1), g, 16);
        if (typ == 0) { r = E_UNSUPPORTED; break; }
        for (int h = 1; h <= u->handle_n; h++) {
            if (typ == 2) { uint64_t t; if (!fw_proto_finde(pc, (uint32_t)h, g, &t)) continue; }
            else { int has = 0; for (int i = 0; i < u->prot_n; i++) if (u->prot[i].h == (uint32_t)h) { has = 1; break; } if (!has) continue; }
            hs[n++] = (uint32_t)h;
        }
        if (!n) { r = E_NOT_FOUND; if (idx == S_LocateHandleBuffer) fw_w64(pc, ARG(3), 0); break; }
        if (idx == S_LocateHandle) {
            uint64_t have = fw_r64(pc, ARG(3)), need = 8ull * (uint64_t)n;
            fw_w64(pc, ARG(3), need);
            if (have < need) { r = E_TOO_SMALL; break; }
            for (int i = 0; i < n; i++) fw_w64(pc, ARG(4) + 8u * (uint32_t)i, fw_handle_wert(pc, hs[i]));
        } else {
            uint64_t b = fw_pool_alloc(pc, 4, 8u * (uint32_t)n); if (!b) { r = E_NO_RES; break; }
            for (int i = 0; i < n; i++) fw_w64(pc, b + 8u * (uint32_t)i, fw_handle_wert(pc, hs[i]));
            fw_w64(pc, ARG(3), (uint64_t)n); fw_w64(pc, ARG(4), b);
        }
        break; }
    case S_LocateProtocol: {
        uint8_t g[16]; fw_lies(pc, ARG(0), g, 16); r = E_NOT_FOUND;
        for (int i = 0; i < u->prot_n; i++) if (vm_guid_gl(u->prot[i].guid, g)) { fw_w64(pc, ARG(2), u->prot[i].iface); r = EFI_OK; break; }
        if (r) fw_w64(pc, ARG(2), 0);
        break; }
    case S_LocateDevicePath: {
        uint8_t g[16]; fw_lies(pc, ARG(0), g, 16);
        uint64_t dp = fw_r64(pc, ARG(1)); uint32_t best = 0; uint32_t bl = 0; uint8_t mine[256], other[256];
        uint32_t ml = fw_dp_laenge(pc, dp); if (ml > sizeof mine) ml = sizeof mine; fw_lies(pc, dp, mine, ml);
        for (int h = 1; h <= u->handle_n; h++) {
            uint64_t t, d2; if (!fw_proto_finde(pc, (uint32_t)h, g, &t) || !fw_proto_finde(pc, (uint32_t)h, G_DEVPATH, &d2)) continue;
            uint32_t l = fw_dp_laenge(pc, d2) - 4; if (l > sizeof other || l > ml) continue;
            fw_lies(pc, d2, other, l);
            if (!__builtin_memcmp(mine, other, l) && l >= bl) { best = (uint32_t)h; bl = l; }
        }
        if (!best) { r = E_NOT_FOUND; break; }
        fw_w64(pc, ARG(1), dp + bl); fw_w64(pc, ARG(2), fw_handle_wert(pc, best));
        break; }
    case S_InstallMultipleProtocolInterfaces: case S_UninstallMultipleProtocolInterfaces: {
        uint64_t hp = ARG(0); uint32_t hi = fw_handle_index(pc, fw_r64(pc, hp));
        if (!hi) { if (idx == S_UninstallMultipleProtocolInterfaces) { r = E_INVALID; break; } hi = fw_handle_neu(pc); if (!hi) { r = E_NO_RES; break; } fw_w64(pc, hp, fw_handle_wert(pc, hi)); }
        for (int k = 0; k < 8; k++) {
            uint64_t gp = ARG(1 + 2 * k), ifc = ARG(2 + 2 * k); if (!gp) break;
            uint8_t g[16]; fw_lies(pc, gp, g, 16);
            if (idx == S_InstallMultipleProtocolInterfaces) fw_proto_dazu(pc, hi, g, ifc);
            else for (int i = 0; i < u->prot_n; i++) if (u->prot[i].h == hi && vm_guid_gl(u->prot[i].guid, g)) { for (int j = i; j + 1 < u->prot_n; j++) u->prot[j] = u->prot[j + 1]; u->prot_n--; break; }
        }
        break; }
    case S_InstallConfigurationTable: { uint8_t g[16]; fw_lies(pc, ARG(0), g, 16); fw_cfg_dazu(pc, g, ARG(1)); break; }
    case S_LoadImage: {
        uint64_t dpp = ARG(2), h = 0; int di = -1; uint16_t pf[130]; pf[0] = 0; uint64_t src = ARG(3); uint32_t sz = (uint32_t)ARG(4);
        if (dpp) {
            uint64_t fnode;
            di = fw_dev_von_dp(pc, dpp, &fnode);
            if (di >= 0) { uint16_t len = fw_r16(pc, fnode + 2); fw_ucs_lies(pc, fnode + 4, pf, len > 4 ? (len - 4) / 2 + 1 : 1); }
        }
        if (!src && di < 0) { r = E_NOT_FOUND; break; }
        r = fw_bild_laden(pc, ARG(1), di, pf, src, sz, &h);
        if (!r) fw_w64(pc, ARG(5), h);
        break; }
    case S_StartImage: {
        uint64_t hd = ARG(0);
        fw_bild_start(pc, hd, 0);
        return; }
    case S_Exit: { fw_bild_ende(pc, ARG(1), (uint32_t)ARG(2), ARG(3)); if (u->umgel) return; r = c->r[0]; break; }
    case S_ImageReturn: { fw_bild_ende(pc, c->r[0], 0, 0); if (u->umgel) return; r = c->r[0]; break; }
    case S_NotifyReturn: {
        if (!u->ctx_n || u->ctx[u->ctx_n - 1].art != 2) break;
        vm_ctx_fw* x = &u->ctx[--u->ctx_n]; fw_cpu_register(c, x->r); c->eip = x->rip; c->eflags = x->fl;
        return; }
    case S_UnloadImage: break;
    case S_ExitBootServices: {
        if (ARG(1) != u->mapkey) { r = E_INVALID; break; }
        for (int i = 0; i < 128; i++) if (u->ev[i].used && (u->ev[i].typ & 0x201) == 0x201 && u->notif_n < 16) u->notif_ev[u->notif_n++] = u->ev[i].addr;
        u->bs_aus = 1;
        break; }
    case S_GetNextMonotonicCount: fw_w64(pc, ARG(0), ++u->monoton); break;
    case S_Stall: fw_zeit_vor(pc, ARG(0) * 100); break;
    case S_SetWatchdogTimer: break;
    case S_ConnectController: r = E_NOT_FOUND; break;
    case S_DisconnectController: break;
    case S_CalculateCrc32: { uint8_t* p = fw_p(pc, ARG(0), (uint32_t)ARG(1)); if (!p) { r = E_INVALID; break; } fw_w32(pc, ARG(2), fw_crc32(p, (uint32_t)ARG(1))); break; }
    case S_CopyMem: {
        uint64_t d = ARG(0), s = ARG(1), n = ARG(2); static uint8_t tmp[65536];
        if (d == s) break;
        if (d < s || d >= s + n) { while (n) { uint32_t m = n > sizeof tmp ? (uint32_t)sizeof tmp : (uint32_t)n; fw_lies(pc, s, tmp, m); fw_schreibe(pc, d, tmp, m); s += m; d += m; n -= m; } }
        else { while (n) { uint32_t m = n > sizeof tmp ? (uint32_t)sizeof tmp : (uint32_t)n; fw_lies(pc, s + n - m, tmp, m); fw_schreibe(pc, d + n - m, tmp, m); n -= m; } }
        break; }
    case S_SetMem: {
        uint64_t d = ARG(0), n = ARG(1); uint8_t v = (uint8_t)ARG(2); static uint8_t tmp[4096]; __builtin_memset(tmp, v, sizeof tmp);
        while (n) { uint32_t m = n > sizeof tmp ? (uint32_t)sizeof tmp : (uint32_t)n; fw_schreibe(pc, d, tmp, m); d += m; n -= m; }
        break; }
    /* ---- Laufzeit ---- */
    case S_GetTime: {
        int J = 2026, Mo = 1, T = 1, h = 0, mi = 0, s = 0;
        if (pc->uhrzeit) pc->uhrzeit(pc->host, &J, &Mo, &T, &h, &mi, &s);
        uint8_t t[16] = { 0 }; t[0] = (uint8_t)J; t[1] = (uint8_t)(J >> 8); t[2] = (uint8_t)Mo; t[3] = (uint8_t)T; t[4] = (uint8_t)h; t[5] = (uint8_t)mi; t[6] = (uint8_t)s; t[12] = 0xFF; t[13] = 0x07;
        fw_schreibe(pc, ARG(0), t, 16);
        if (ARG(1)) { fw_w32(pc, ARG(1), 1); fw_w32(pc, ARG(1) + 4, 0); fw_w8(pc, ARG(1) + 8, 0); }
        break; }
    case S_SetTime: case S_GetWakeupTime: case S_SetWakeupTime: case S_UpdateCapsule: case S_QueryCapsuleCapabilities: r = E_UNSUPPORTED; break;
    case S_SetVirtualAddressMap: {
        uint64_t sz = ARG(0), ds = ARG(1), mp = ARG(3); u->vmap_n = 0;
        for (uint64_t o = 0; ds >= 40 && o + ds <= sz && u->vmap_n < 96; o += ds) {
            uint64_t ph = fw_r64(pc, mp + o + 8), vi = fw_r64(pc, mp + o + 16), np = fw_r64(pc, mp + o + 24);
            u->vmap_phys[u->vmap_n] = ph; u->vmap_virt[u->vmap_n] = vi; u->vmap_pages[u->vmap_n] = np; u->vmap_n++;
        }
        u->virt_gesetzt = 1; break; }
    case S_ConvertPointer: {
        uint64_t p = fw_r64(pc, ARG(1)); r = E_NOT_FOUND;
        for (int i = 0; i < u->vmap_n; i++) if (p >= u->vmap_phys[i] && p < u->vmap_phys[i] + u->vmap_pages[i] * 4096) { fw_w64(pc, ARG(1), p - u->vmap_phys[i] + u->vmap_virt[i]); r = EFI_OK; break; }
        break; }
    case S_GetVariable: {
        uint16_t nm[64]; int nl = fw_ucs_lies(pc, ARG(0), nm, 64); uint8_t g[16]; fw_lies(pc, ARG(1), g, 16); uint32_t o;
        if (!fw_var_suche(u, nm, nl, g, &o)) { r = E_NOT_FOUND; break; }
        uint32_t d; __builtin_memcpy(&d, u->vars + o + 4, 4); uint32_t at; __builtin_memcpy(&at, u->vars + o + 8, 4);
        if (ARG(2)) fw_w32(pc, ARG(2), at);
        uint64_t have = fw_r64(pc, ARG(3)); fw_w64(pc, ARG(3), d);
        if (have < d) { r = E_TOO_SMALL; break; }
        fw_schreibe(pc, ARG(4), u->vars + o + 28 + 2 * nl, d);
        break; }
    case S_GetNextVariableName: {
        uint16_t nm[64]; int nl = fw_ucs_lies(pc, ARG(1), nm, 64); uint8_t g[16]; fw_lies(pc, ARG(2), g, 16); uint32_t o = 0, nx;
        if (nl == 0) nx = 0;
        else { if (!fw_var_suche(u, nm, nl, g, &o)) { r = E_INVALID; break; } nx = o + fw_var_groesse(u, o); }
        if (nx >= u->vars_len) { r = E_NOT_FOUND; break; }
        uint32_t n; __builtin_memcpy(&n, u->vars + nx, 4);
        uint64_t have = fw_r64(pc, ARG(0)); fw_w64(pc, ARG(0), 2ull * (n + 1));
        if (have < 2ull * (n + 1)) { r = E_TOO_SMALL; break; }
        fw_schreibe(pc, ARG(1), u->vars + nx + 28, 2 * n); fw_w16(pc, ARG(1) + 2ull * n, 0); fw_schreibe(pc, ARG(2), u->vars + nx + 12, 16);
        break; }
    case S_SetVariable: {
        uint16_t nm[64]; int nl = fw_ucs_lies(pc, ARG(0), nm, 64); uint8_t g[16]; fw_lies(pc, ARG(1), g, 16);
        uint32_t at = (uint32_t)ARG(2), dl = (uint32_t)ARG(3); static uint8_t d[VM_NV_MAX];
        if (!nl) { r = E_INVALID; break; }
        if (dl > sizeof d) { r = E_NO_RES; break; }
        if (dl && !fw_lies(pc, ARG(4), d, dl)) { r = E_INVALID; break; }
        { int beh = 0; uint64_t sr = fw_sb_setvar(u, nm, nl, g, at, d, dl, &beh); if (beh) { r = sr; break; } }
        uint32_t o; if (!dl && !fw_var_suche(u, nm, nl, g, &o)) { r = E_NOT_FOUND; break; }
        if (!fw_var_setzen(u, nm, nl, g, at, d, dl)) r = E_NO_RES;
        break; }
    case S_GetNextHighMonotonicCount: fw_w32(pc, ARG(0), (uint32_t)++u->monoton); break;
    case S_QueryVariableInfo: fw_w64(pc, ARG(1), sizeof u->vars); fw_w64(pc, ARG(2), sizeof u->vars - u->vars_len); fw_w64(pc, ARG(3), 8192); break;
    case S_ResetSystem: {
        uint64_t t = ARG(0);
        if (t == 2) pc->aus_angefordert = 1; else pc->neustart_angefordert = 1;
        u->umgel = 1; c->halted = 0; c->eip = fw_stub(S_FwIdle); return; }
    /* ---- Textkonsole ---- */
    case S_TxtReset: if (ARG(1)) {} u->key_n = 0; break;
    case S_TxtOutputString: {
        uint64_t a = ARG(1);
        for (int i = 0; i < 4096; i++) { uint16_t ch = fw_r16(pc, a + 2u * (uint32_t)i); if (!ch) break; fw_putc(pc, ch); if (pc->uefi.dbg && ch < 128) pc->ser_aus[pc->ser_w++ & (sizeof pc->ser_aus - 1)] = (uint8_t)ch; }
        fw_w32(pc, u->conout_mode + 12, u->cx); fw_w32(pc, u->conout_mode + 16, u->cy);
        break; }
    case S_TxtTestString: break;
    case S_TxtQueryMode: if (ARG(1) != 0) { r = E_UNSUPPORTED; break; } fw_w64(pc, ARG(2), u->cols); fw_w64(pc, ARG(3), u->rows); break;
    case S_TxtSetMode: if (ARG(1) != 0) { r = E_UNSUPPORTED; break; } fw_bild_loeschen(pc, fw_farbe16((int)((u->attr >> 4) & 7))); u->cx = u->cy = 0; pc->video_ver++; break;
    case S_TxtSetAttribute: u->attr = (uint32_t)ARG(1) & 0x7F; fw_w32(pc, u->conout_mode + 8, u->attr); break;
    case S_TxtClearScreen: fw_bild_loeschen(pc, fw_farbe16((int)((u->attr >> 4) & 7))); u->cx = u->cy = 0; pc->video_ver++; break;
    case S_TxtSetCursorPosition: if (ARG(1) >= u->cols || ARG(2) >= u->rows) { r = E_UNSUPPORTED; break; } u->cx = (uint32_t)ARG(1); u->cy = (uint32_t)ARG(2); fw_w32(pc, u->conout_mode + 12, u->cx); fw_w32(pc, u->conout_mode + 16, u->cy); break;
    case S_TxtEnableCursor: u->cursor_an = (int)ARG(1); fw_w8(pc, u->conout_mode + 20, (uint8_t)u->cursor_an); break;
    case S_InReset: u->key_n = 0; break;
    case S_InReadKey: {
        fw_tasten_holen(pc);
        if (!u->key_n) { r = E_NOT_READY; break; }
        fw_w16(pc, ARG(1), u->key_sc[0]); fw_w16(pc, ARG(1) + 2, u->key_uni[0]);
        for (int i = 1; i < u->key_n; i++) { u->key_sc[i - 1] = u->key_sc[i]; u->key_uni[i - 1] = u->key_uni[i]; }
        u->key_n--; break; }
    /* ---- Grafik ---- */
    case S_GopQueryMode: {
        uint32_t m = (uint32_t)ARG(1); if (m >= 6) { r = E_INVALID; break; }
        static const uint16_t mw[] = { 1024, 800, 640, 1280, 1280, 1920 }, mh[] = { 768, 600, 480, 720, 1024, 1080 };
        uint64_t b = fw_pool_alloc(pc, 4, 36); if (!b) { r = E_NO_RES; break; }
        fw_w32(pc, b + 4, mw[m]); fw_w32(pc, b + 8, mh[m]); fw_w32(pc, b + 12, 1); fw_w32(pc, b + 32, mw[m]);
        fw_w64(pc, ARG(2), 36); fw_w64(pc, ARG(3), b); break; }
    case S_GopSetMode: if (ARG(1) >= 6) { r = E_UNSUPPORTED; break; } fw_gop_modus(pc, (uint32_t)ARG(1)); fw_bild_loeschen(pc, 0); break;
    case S_GopBlt: {
        uint64_t buf = ARG(1); uint32_t op = (uint32_t)ARG(2), sx = (uint32_t)ARG(3), sy = (uint32_t)ARG(4), dx = (uint32_t)ARG(5), dy = (uint32_t)ARG(6), w = (uint32_t)ARG(7), h = (uint32_t)ARG(8);
        uint64_t delta = ARG(9); if (!delta) delta = (uint64_t)w * 4;
        uint32_t W = u->gop_w, H = u->gop_h; uint32_t* fb = fw_fb(pc);
        if (op > 3) { r = E_INVALID; break; }
        if ((op == 0 || op == 2 || op == 3) && (dx + w > W || dy + h > H)) { r = E_INVALID; break; }
        if ((op == 1 || op == 3) && (sx + w > W || sy + h > H)) { r = E_INVALID; break; }
        if (op == 0) { uint32_t px = fw_r32(pc, buf); for (uint32_t y = 0; y < h; y++) for (uint32_t x = 0; x < w; x++) fb[(size_t)(dy + y) * W + dx + x] = px & 0xFFFFFF; }
        else if (op == 3) {
            if (dy < sy || (dy == sy && dx <= sx)) { for (uint32_t y = 0; y < h; y++) __builtin_memmove(fb + (size_t)(dy + y) * W + dx, fb + (size_t)(sy + y) * W + sx, 4ull * w); }
            else for (uint32_t y = h; y-- > 0;) __builtin_memmove(fb + (size_t)(dy + y) * W + dx, fb + (size_t)(sy + y) * W + sx, 4ull * w);
        } else if (op == 2) {
            for (uint32_t y = 0; y < h; y++) {
                static uint32_t row[1920]; if (w > 1920) { r = E_INVALID; break; }
                if (!fw_lies(pc, buf + (uint64_t)(sy + y) * delta + 4ull * sx, row, 4 * w)) { r = E_INVALID; break; }
                for (uint32_t x = 0; x < w; x++) fb[(size_t)(dy + y) * W + dx + x] = row[x] & 0xFFFFFF;
            }
        } else {
            for (uint32_t y = 0; y < h; y++) { if (!fw_schreibe(pc, buf + (uint64_t)(dy + y) * delta + 4ull * dx, fb + (size_t)(sy + y) * W + sx, 4 * w)) { r = E_INVALID; break; } }
        }
        if (op != 1) pc->video_ver++;
        break; }
    /* ---- Datentraeger ---- */
    case S_BioReset: case S_BioFlush: break;
    case S_BioRead: case S_BioWrite: {
        int di = fw_dev_von(pc, ARG(0), 0); if (di < 0) { r = E_INVALID; break; }
        vm_dev* d = &u->dev[di]; uint64_t lba = ARG(2), len = ARG(3);
        if (len % d->bs) { r = E_BAD_SIZE; break; }
        if (!len) break;
        if (lba * d->bs + len > d->n * d->bs) { r = E_INVALID; break; }
        r = idx == S_BioRead ? fw_blk_lesen(pc, di, lba * d->bs, ARG(4), len) : fw_blk_schreiben(pc, di, lba * d->bs, ARG(4), len);
        break; }
    case S_DioRead: case S_DioWrite: {
        int di = fw_dev_von(pc, ARG(0), 1); if (di < 0) { r = E_INVALID; break; }
        vm_dev* d = &u->dev[di];
        if (ARG(2) + ARG(3) > d->n * d->bs) { r = E_INVALID; break; }
        if (!ARG(3)) break;
        r = idx == S_DioRead ? fw_blk_lesen(pc, di, ARG(2), ARG(4), ARG(3)) : fw_blk_schreiben(pc, di, ARG(2), ARG(4), ARG(3));
        break; }
    /* ---- Dateisystem ---- */
    case S_SfsOpenVolume: {
        int vi = -1; for (int i = 0; i < u->vol_n; i++) if (u->vol[i].sfs == ARG(0)) vi = i;
        if (vi < 0) { r = E_INVALID; break; }
        uint32_t a, sz; int dir; uint16_t root[2] = { '\\', 0 };
        fw_vol_pfad(pc, vi, root, &a, &sz, &dir);
        int fi = fw_file_neu(pc, vi, 1, a, sz, root); if (fi < 0) { r = E_NO_RES; break; }
        fw_w64(pc, ARG(1), u->file[fi].addr); break; }
    case S_FOpen: {
        int fi = fw_file_von(pc, ARG(0)); if (fi < 0) { r = E_INVALID; break; }
        vm_file_fw* f = &u->file[fi]; uint16_t rel[130], full[130];
        fw_ucs_lies(pc, ARG(2), rel, 130);
        fw_pfad_kombi(f->name, rel, full);
        uint32_t a, sz; int dir;
        if (!fw_vol_pfad(pc, f->vol, full, &a, &sz, &dir)) { r = (ARG(3) & 0x8000000000000000ull) ? E_WRITE_PROT : E_NOT_FOUND; break; }
        if (ARG(3) & 2) { r = E_WRITE_PROT; break; }
        int nf = fw_file_neu(pc, f->vol, dir, a, sz, full); if (nf < 0) { r = E_NO_RES; break; }
        fw_w64(pc, ARG(1), u->file[nf].addr); break; }
    case S_FClose: { int fi = fw_file_von(pc, ARG(0)); if (fi >= 0) { fw_pool_frei(pc, u->file[fi].addr); u->file[fi].used = 0; } break; }
    case S_FDelete: { int fi = fw_file_von(pc, ARG(0)); if (fi >= 0) { fw_pool_frei(pc, u->file[fi].addr); u->file[fi].used = 0; } r = E_WRITE_PROT; break; }
    case S_FWrite: r = E_WRITE_PROT; break;
    case S_FFlush: break;
    case S_FSetInfo: r = E_WRITE_PROT; break;
    case S_FRead: {
        int fi = fw_file_von(pc, ARG(0)); if (fi < 0) { r = E_INVALID; break; }
        vm_file_fw* f = &u->file[fi]; vm_vol_fw* vf = &u->vol[f->vol]; uint64_t have = fw_r64(pc, ARG(1));
        if (f->dir) {
            uint8_t b[400]; uint16_t* nm; uint32_t sz2 = 0; int d2 = 0; uint16_t nm2[130]; int got = 0;
            uint32_t pos = f->dpos;
            if (vf->art == 1) { vm_fat_ent e; if (vm_fat_dirnext(pc, (vm_fat*)vf->fs, f->clus, &pos, &e)) { for (int k = 0; k < 130; k++) nm2[k] = e.lname[k]; sz2 = e.size; d2 = e.ist_dir; got = 1; } }
            else { vm_iso_ent e; if (vm_iso_dirnext(pc, (vm_iso*)vf->fs, f->clus, f->size, &pos, &e)) { for (int k = 0; k < 130; k++) nm2[k] = e.lname[k]; sz2 = e.len; d2 = e.ist_dir; got = 1; } }
            if (!got) { fw_w64(pc, ARG(1), 0); break; }
            nm = nm2; uint32_t tot = fw_fileinfo(b, sz2, d2, nm);
            if (have < tot) { fw_w64(pc, ARG(1), tot); r = E_TOO_SMALL; break; }
            fw_schreibe(pc, ARG(2), b, tot); fw_w64(pc, ARG(1), tot); f->dpos = pos;
            break;
        }
        uint64_t n = have; if (f->pos >= f->size) n = 0; else if (f->pos + n > f->size) n = f->size - f->pos;
        if (n && !fw_vol_lesen(pc, f->vol, f->clus, f->size, f->pos, ARG(2), (uint32_t)n)) { r = E_DEVICE; break; }
        f->pos += n; fw_w64(pc, ARG(1), n); break; }
    case S_FGetPos: { int fi = fw_file_von(pc, ARG(0)); if (fi < 0) { r = E_INVALID; break; } if (u->file[fi].dir) { r = E_UNSUPPORTED; break; } fw_w64(pc, ARG(1), u->file[fi].pos); break; }
    case S_FSetPos: {
        int fi = fw_file_von(pc, ARG(0)); if (fi < 0) { r = E_INVALID; break; } vm_file_fw* f = &u->file[fi];
        if (f->dir) { if (ARG(1) != 0) r = E_UNSUPPORTED; else f->dpos = 0; break; }
        f->pos = ARG(1) == ~0ull ? f->size : ARG(1); break; }
    case S_FGetInfo: {
        int fi = fw_file_von(pc, ARG(0)); if (fi < 0) { r = E_INVALID; break; }
        vm_file_fw* f = &u->file[fi]; uint8_t g[16]; fw_lies(pc, ARG(1), g, 16); uint8_t b[400]; uint32_t tot;
        if (vm_guid_gl(g, G_FILEINFO)) {
            const uint16_t* nm = f->name; uint16_t nm1[130]; int n = fw_ucs_len(nm); int k = n; while (k > 0 && nm[k - 1] != '\\') k--;
            int j = 0; for (int i = k; i < n; i++) nm1[j++] = nm[i]; nm1[j] = 0;
            tot = fw_fileinfo(b, f->size, f->dir, nm1);
        } else if (vm_guid_gl(g, G_FSINFO)) {
            __builtin_memset(b, 0, 80); tot = 36 + 2 * 8; uint64_t t = tot; __builtin_memcpy(b, &t, 8); b[8] = 1;
            vm_vol_fw* vf = &u->vol[f->vol]; uint64_t vs = u->dev[vf->dev].n * u->dev[vf->dev].bs; __builtin_memcpy(b + 16, &vs, 8);
            uint32_t bs = u->dev[vf->dev].bs; __builtin_memcpy(b + 32, &bs, 4); b[36] = 'W'; b[38] = '9'; b[40] = '5';
        } else if (vm_guid_gl(g, G_FSLABEL)) { tot = 2; b[0] = 0; b[1] = 0; }
        else { r = E_UNSUPPORTED; break; }
        uint64_t have = fw_r64(pc, ARG(2)); fw_w64(pc, ARG(2), tot);
        if (have < tot) { r = E_TOO_SMALL; break; }
        fw_schreibe(pc, ARG(3), b, tot); break; }
    case S_RngGetInfo: {
        static const uint8_t raw[16] = { 0xd7,0x76,0x31,0xe4,0xe8,0xb6,0x27,0x48,0xb7,0x84,0x7f,0xfd,0xc4,0xb6,0x85,0x61 };
        uint64_t have = fw_r64(pc, ARG(1)); fw_w64(pc, ARG(1), 16); if (have < 16) { r = E_TOO_SMALL; break; } fw_schreibe(pc, ARG(2), raw, 16); break; }
    case S_RngGetRNG: {
        uint64_t n = ARG(2), a = ARG(3);
        for (uint64_t i = 0; i < n; i += 8) { uint64_t v = fw_alloc_rng(pc); uint32_t m = n - i < 8 ? (uint32_t)(n - i) : 8; fw_schreibe(pc, a + i, &v, m); }
        break; }
    case S_FwIdle: {
        if (fw_taste_da(pc)) { pc->neustart_angefordert = 1; }
        u->yield = 1; break; }
    default: r = E_UNSUPPORTED; break;
    }
    if (u->yield) { c->eip = fw_stub(idx); pc->warte = 1; return; }
    if (u->umgel) return;
    c->r[0] = r;
    fw_notify_einspeisen(pc);
}
void vm_uefi_aufruf(vm_pc* pc, int idx) { fw_aufruf(pc, idx); }

/* ================================================================ Start */
static void fw_cpu_einrichten(vm_pc* pc) {
    vm_cpu* c = &pc->cpu;
    uint64_t gdt[4] = { 0, 0x00AF9A000000FFFFull, 0x00CF92000000FFFFull, 0x00CF9A000000FFFFull };
    fw_schreibe(pc, FW_GDT, gdt, sizeof gdt);
    fw_null(pc, FW_IDT, 4096);
    /* Seitentabellen: 4 GB mit 2-MB-Seiten, 1:1 */
    uint64_t* pt = (uint64_t*)(pc->ram + FW_PML4);
    __builtin_memset(pt, 0, 6 * 4096);
    pt[0] = (FW_PML4 + 0x1000) | 3;
    uint64_t* pdpt = pt + 512;
    for (int i = 0; i < 4; i++) { pdpt[i] = (FW_PML4 + 0x2000 + 0x1000u * (uint32_t)i) | 3; uint64_t* pd = pt + 1024 + 512 * i; for (int j = 0; j < 512; j++) pd[j] = ((uint64_t)i << 30 | (uint64_t)j << 21) | 0x83; }
    for (int i = 4; i < 16 && ((uint64_t)i << 30) < pc->ram_groesse; i++) pdpt[i] = ((uint64_t)i << 30) | 0x83;   /* RAM oberhalb 4 GB: 1-GB-Seiten */
    c->cr0 = 0x80010033ull; c->cr4 = 0x620; c->cr3 = FW_PML4; c->efer = VM_EFER_LME | VM_EFER_LMA | VM_EFER_NXE; c->lma = 1; c->l64 = 1;
    c->gdt_base = FW_GDT; c->gdt_limit = 31; c->idt_base = FW_IDT; c->idt_limit = 4095;
    c->s[VM_CS].base = 0; c->s[VM_CS].limit = 0xFFFFFFFFu; c->s[VM_CS].sel = 8; c->s[VM_CS].acc = 0x9A; c->s[VM_CS].big = 0; c->s[VM_CS].fl = VM_FL_R | VM_FL_CODE; c->s[VM_CS].lng = 1;
    for (int i = 0; i < 6; i++) if (i != VM_CS) { vm_seg* s = &c->s[i]; s->base = 0; s->limit = 0xFFFFFFFFu; s->sel = 0x10; s->acc = 0x92; s->big = 1; s->fl = VM_FL_R | VM_FL_W; s->lng = 0; }
    c->cpl = 0; c->eflags = 2; c->halted = 0; c->hle_an = 0; c->int_shadow = 0;
    c->mxcsr = 0x1F80; c->fcw = 0x37F;
    for (int i = 0; i < VM_TLB_N; i++) c->tlb_tag[i] = 0;
    c->r[VM_ESP] = FW_STACK_TOP - 64;
}
void vm_uefi_start(vm_pc* pc) {
    vm_uefi* u = &pc->uefi;
    int dbg = u->dbg; uint64_t rngz = u->rng_zustand;
    if (u->nv_dirty) vm_uefi_nv_export(pc);
    __builtin_memset(u, 0, sizeof *u);
    u->dbg = dbg; u->rng_zustand = rngz; u->an = 1;
    if (pc->nv_buf && pc->nv_n) { u->vars_len = fw_nv_kopie(pc->nv_buf, pc->nv_n, u->vars); }
    uint64_t top = pc->ram_tief & ~0xFFFull;
    u->fb_size = 0x800000; u->fb_base = top - u->fb_size;
    fw_mm_einfuegen(pc, 0x1000, (top - 0x1000) / 4096, 7, 8);
    if (pc->ram_groesse > VMPC_LOCH_HI) fw_mm_einfuegen(pc, VMPC_LOCH_HI, (pc->ram_groesse - VMPC_LOCH_HI) / 4096, 7, 8);   /* RAM oberhalb 4 GB */
    fw_mm_einfuegen(pc, 0, 1, 0, 8);
    fw_mm_einfuegen(pc, 0xA0000, 0x40, 0, 8);
    fw_mm_einfuegen(pc, 0xE0000, 0x10, 9, 8);
    fw_mm_einfuegen(pc, 0xF0000, 0x10, 0, 8);
    fw_mm_einfuegen(pc, FW_RT_DATA, 16, 6, 8);
    fw_mm_einfuegen(pc, FW_RT_CODE, 16, 5, 8);
    fw_mm_einfuegen(pc, FW_BS_DATA, 32, 4, 8);
    fw_mm_einfuegen(pc, u->fb_base, u->fb_size / 4096, 0, 8);
    fw_mm_einfuegen(pc, 0xFEBF0000ull, 1, 11, 1);
    fw_mm_einfuegen(pc, 0xFEC00000ull, 1, 11, 1);
    fw_mm_einfuegen(pc, 0xFEE00000ull, 1, 11, 1);
    fw_stummel_bauen(pc);
    fw_cpu_einrichten(pc);
    fw_tabellen_bauen(pc);
    u->attr = 7;
    { int n = 0; while (pc->uefi_cmd[n] && n < 255) { u->load_opts[n] = (uint8_t)pc->uefi_cmd[n]; n++; } u->load_opts[n] = 0; u->load_opts_n = n; }
    fw_gop_modus(pc, 0);
    fw_bild_loeschen(pc, 0);
    u->bs_aus = 0;
    fw_sb_buendel(u, pc->sb_bund, pc->sb_bund_n);
    fw_sb_status(u);
    { uint64_t os = 0; fw_var_host(u, "OsIndicationsSupported", G_GLOBALVAR, &os, 8); }
    fw_geraete_aufbauen(pc);
    fw_hdr_crc(pc, u->systab, 120);
    fw_print(pc, "Win95OS VM UEFI firmware 2.7\n\n");
    fw_bds_liste(pc);
    fw_bds_probiere(pc);
    pc->video_ver++;
}
void vm_uefi_io(vm_pc* pc, uint32_t v) { fw_aufruf(pc, (int)(v & 255)); }
#endif
