/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
/* w95crt.dll (x64): Geraetebaum fuer SetupDi* (setupapi) und CM_* (cfgmgr32) - Datentraeger und USB.
 *
 * Programme wie Rufus finden USB-Sticks ueber den Plug-and-Play-Baum: Datentraeger (GUID_DEVINTERFACE_DISK), deren
 * Aufzaehler (USBSTOR/SCSI), Eltern (USB-Geraet mit VID/PID) und Hubs. Win95OS hat keinen PnP-Manager; der Baum wird hier
 * aus der Datentraegerliste des Kerns gebaut (w95k_Datentraeger, kernel/windows_geraet.c):
 *   Wurzel HTREE\ROOT\0
 *    +- je USB-Datentraeger i:  Hub  USB\ROOT_HUB30\W95OS000i
 *    |                            +- USB-Geraet  USB\VID_vvvv&PID_pppp\W95OS000i
 *    |                                 +- Datentraeger  USBSTOR\DISK&VEN_..&PROD_..&REV_..\W95OS000i&0
 *    +- je anderer Datentraeger: SCSI\DISK&VEN_..&PROD_..\W95OS000i (fest eingebaut, "nicht entfernbar")
 * Der Schnittstellenpfad eines Datentraegers (\\?\usbstor#...#w95os000i&0#{53f56307-...}) oeffnet im Kern den Datentraeger i.
 * Knotennummern (DEVINST): 1 Wurzel, 0x100+i Hub, 0x200+i USB-Geraet, 0x300+i Datentraeger. Geraeteklassen ausser
 * Datentraegern und USB-Hubs liefern leere Mengen (ehrlich: es gibt keine weiteren Eintraege). */
#define _WIN32_WINNT 0x0A00
#include <windows.h>
#include <setupapi.h>
#include <cfgmgr32.h>
#include <stdint.h>
#include <string.h>
#include <stdio.h>

#define W WINAPI
static int ci_n(const char* a, const char* b, size_t n) {   /* Gross/Klein egal, nur ASCII */
    for (size_t i = 0; i < n; i++) { int x = (unsigned char)a[i], y = (unsigned char)b[i]; if (x >= 'A' && x <= 'Z') x += 32; if (y >= 'A' && y <= 'Z') y += 32; if (x != y) return x - y; if (!x) return 0; }
    return 0;
}
static int ci(const char* a, const char* b) { return ci_n(a, b, (size_t)-1); }
struct w95_dt_info { uint32_t nr, bus, wechsel, system; uint64_t sektoren; uint16_t vid, pid; char ven[9], prod[17], rev[5], name[16], buchst[8]; };
__declspec(dllimport) BOOL w95k_Datentraeger(int i, struct w95_dt_info* o);

static const GUID G_DISK = { 0x53f56307, 0xb6bf, 0x11d0, { 0x94, 0xf2, 0x00, 0xa0, 0xc9, 0x1e, 0xfb, 0x8b } };
static const GUID G_HUB  = { 0xf18a0e88, 0xc30c, 0x11d0, { 0x88, 0x15, 0x00, 0xa0, 0xc9, 0x06, 0xbe, 0xd8 } };
static const GUID G_USBDEV = { 0xa5dcbf10, 0x6530, 0x11d2, { 0x90, 0x1f, 0x00, 0xc0, 0x4f, 0xb9, 0x51, 0xed } };
static const GUID K_DISK = { 0x4d36e967, 0xe325, 0x11ce, { 0xbf, 0xc1, 0x08, 0x00, 0x2b, 0xe1, 0x03, 0x18 } };
static const GUID K_USB  = { 0x36fc9e60, 0xc465, 0x11cf, { 0x80, 0x56, 0x44, 0x45, 0x53, 0x54, 0x00, 0x00 } };

#define MAXDT 16
static struct w95_dt_info dt[MAXDT]; static int ndt;
static void dt_laden(void) { ndt = 0; for (int i = 0; i < MAXDT && w95k_Datentraeger(i, &dt[ndt]); i++) ndt++; }
static int ist_usb(int i) { return dt[i].bus == 7; }
/* Knoten: Art 0 Wurzel, 1 Hub, 2 USB-Geraet, 3 Datentraeger */
static int art(DWORD dn) { return dn == 1 ? 0 : (dn >> 8) >= 1 && (dn >> 8) <= 3 && (int)(dn & 0xFF) < ndt ? (int)(dn >> 8) : -1; }
static int idx(DWORD dn) { return (int)(dn & 0xFF); }
static void text_sauber(const char* s, char* o, int max) {   /* VEN/PROD fuer Kennungen: Leerzeichen -> _, nur druckbar */
    int n = 0; for (; *s && n < max - 1; s++) o[n++] = (*s == ' ' || (unsigned char)*s < 0x21 || *s == '#' || *s == '\\') ? '_' : *s; o[n] = 0;
}
static int knoten_id(DWORD dn, char* o, int max) {   /* Geraeteinstanzkennung */
    int a = art(dn), i = idx(dn); char v[20], p[20], r[8];
    switch (a) {
    case 0: return snprintf(o, max, "HTREE\\ROOT\\0");
    case 1: return snprintf(o, max, "USB\\ROOT_HUB30\\W95OS%04d", i);
    case 2: return snprintf(o, max, "USB\\VID_%04X&PID_%04X\\W95OS%04d", dt[i].vid, dt[i].pid, i);
    case 3: text_sauber(dt[i].ven, v, sizeof v); text_sauber(dt[i].prod, p, sizeof p); text_sauber(dt[i].rev, r, sizeof r);
        if (ist_usb(i)) return snprintf(o, max, "USBSTOR\\DISK&VEN_%s&PROD_%s&REV_%s\\W95OS%04d&0", v, p, r, i);
        return snprintf(o, max, "SCSI\\DISK&VEN_%s&PROD_%s\\W95OS%04d", v, p, i);
    }
    return -1;
}
static int schnittstelle(DWORD dn, char* o, int max) {   /* \\?\... Pfad (klein geschrieben wie unter Windows) */
    char id[160]; if (knoten_id(dn, id, sizeof id) < 0) return -1;
    int a = art(dn); const char* g = a == 1 ? "{f18a0e88-c30c-11d0-8815-00a0c906bed8}" : a == 2 ? "{a5dcbf10-6530-11d2-901f-00c04fb951ed}" : "{53f56307-b6bf-11d0-94f2-00a0c91efb8b}";
    int n = snprintf(o, max, "\\\\?\\");
    for (int k = 0; id[k] && n < max - 1; k++) { char c = id[k] == '\\' ? '#' : id[k]; o[n++] = (c >= 'A' && c <= 'Z') ? (char)(c + 32) : c; }
    n += snprintf(o + n, max - n, "#%s", g);
    return n;
}
static int dn_aus_id(const char* s) {   /* Instanzkennung -> Knoten (Gross/Klein egal), 0 = keiner */
    char id[160];
    if (!s || !*s) return 1;
    for (DWORD t = 1; t <= 3; t++) for (int i = 0; i < ndt; i++) {
        DWORD dn = (t << 8) | (DWORD)i; if (art(dn) != (int)t || (t != 3 && !ist_usb(i))) continue;
        if (knoten_id(dn, id, sizeof id) >= 0 && !ci(id, s)) return (int)dn;
    }
    if (!ci(s, "HTREE\\ROOT\\0")) return 1;
    return 0;
}

/* ───── Mengen (HDEVINFO) ───── */
struct menge { DWORD magic; int n; DWORD dn[64]; GUID schnitt; int mit_schnitt; };
#define MENGE_MAGIC 0x57394456
static struct menge* menge_hol(HDEVINFO h) { struct menge* m = (struct menge*)h; return (m && m != INVALID_HANDLE_VALUE && m->magic == MENGE_MAGIC) ? m : 0; }
static int guid_gleich(const GUID* a, const GUID* b) { return a && b && !memcmp(a, b, sizeof(GUID)); }
static HDEVINFO menge_bauen(const GUID* g, const char* aufz, DWORD fl) {
    dt_laden();
    struct menge* m = (struct menge*)HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, sizeof *m);
    if (!m) { SetLastError(ERROR_NOT_ENOUGH_MEMORY); return INVALID_HANDLE_VALUE; }
    m->magic = MENGE_MAGIC;
    int schnitt = (fl & DIGCF_DEVICEINTERFACE) != 0, alle = (fl & DIGCF_ALLCLASSES) != 0;
    if (g) m->schnitt = *g; m->mit_schnitt = schnitt;
    int disks = alle || (schnitt ? guid_gleich(g, &G_DISK) : guid_gleich(g, &K_DISK));
    int hubs = alle || (schnitt ? guid_gleich(g, &G_HUB) : guid_gleich(g, &K_USB));
    int usbgeraete = alle || (schnitt ? guid_gleich(g, &G_USBDEV) : guid_gleich(g, &K_USB));
    for (int i = 0; i < ndt && m->n < 60; i++) {
        if (hubs && ist_usb(i)) m->dn[m->n++] = 0x100 | (DWORD)i;
        if (usbgeraete && ist_usb(i)) m->dn[m->n++] = 0x200 | (DWORD)i;
        if (disks) m->dn[m->n++] = 0x300 | (DWORD)i;
    }
    if (aufz && *aufz) {   /* Aufzaehler-Filter ("USBSTOR", "USB", "SCSI") */
        int k = 0; char id[160];
        for (int j = 0; j < m->n; j++) { knoten_id(m->dn[j], id, sizeof id); size_t l = strlen(aufz); if (!ci_n(id, aufz, l) && id[l] == '\\') m->dn[k++] = m->dn[j]; }
        m->n = k;
    }
    return (HDEVINFO)m;
}
HDEVINFO W w95_SetupDiGetClassDevsW(const GUID* g, const wchar_t* e, HWND h, DWORD f) { (void)h; char a[64] = ""; if (e) WideCharToMultiByte(CP_ACP, 0, e, -1, a, sizeof a, 0, 0); return menge_bauen(g, a, f); }
HDEVINFO W w95_SetupDiGetClassDevsA(const GUID* g, const char* e, HWND h, DWORD f) { (void)h; return menge_bauen(g, e, f); }
HDEVINFO W w95_SetupDiGetClassDevsExW(const GUID* g, const wchar_t* e, HWND h, DWORD f, HDEVINFO s, const wchar_t* mach, void* r) { (void)s; (void)mach; (void)r; return w95_SetupDiGetClassDevsW(g, e, h, f); }
HDEVINFO W w95_SetupDiCreateDeviceInfoList(const GUID* g, HWND h) { (void)h; HDEVINFO m = menge_bauen(g, 0, 0); struct menge* x = menge_hol(m); if (x) x->n = 0; return m; }
BOOL W w95_SetupDiDestroyDeviceInfoList(HDEVINFO h) { struct menge* m = menge_hol(h); if (!m) { SetLastError(ERROR_INVALID_HANDLE); return FALSE; } m->magic = 0; HeapFree(GetProcessHeap(), 0, m); return TRUE; }
static const GUID* klasse(DWORD dn) { return art(dn) == 3 ? &K_DISK : &K_USB; }
BOOL W w95_SetupDiEnumDeviceInfo(HDEVINFO h, DWORD i, SP_DEVINFO_DATA* d) {
    struct menge* m = menge_hol(h); if (!m) { SetLastError(ERROR_INVALID_HANDLE); return FALSE; }
    if ((int)i >= m->n) { SetLastError(ERROR_NO_MORE_ITEMS); return FALSE; }
    if (!d || d->cbSize != sizeof *d) { SetLastError(ERROR_INVALID_USER_BUFFER); return FALSE; }
    d->ClassGuid = *klasse(m->dn[i]); d->DevInst = m->dn[i]; d->Reserved = 0; return TRUE;
}
BOOL W w95_SetupDiEnumDeviceInterfaces(HDEVINFO h, SP_DEVINFO_DATA* dev, const GUID* g, DWORD i, SP_DEVICE_INTERFACE_DATA* o) {
    struct menge* m = menge_hol(h); if (!m) { SetLastError(ERROR_INVALID_HANDLE); return FALSE; }
    if (!o || o->cbSize != sizeof *o) { SetLastError(ERROR_INVALID_USER_BUFFER); return FALSE; }
    DWORD dn = 0;
    if (dev) {   /* Schnittstellen eines Geraets: jedes hat genau eine passende */
        if (i > 0) { SetLastError(ERROR_NO_MORE_ITEMS); return FALSE; }
        dn = dev->DevInst; int a = art(dn);
        if (!((a == 3 && guid_gleich(g, &G_DISK)) || (a == 1 && guid_gleich(g, &G_HUB)) || (a == 2 && guid_gleich(g, &G_USBDEV)))) { SetLastError(ERROR_NO_MORE_ITEMS); return FALSE; }
    } else {
        int k = 0;
        for (int j = 0; j < m->n; j++) { int a = art(m->dn[j]); if ((a == 3 && guid_gleich(g, &G_DISK)) || (a == 1 && guid_gleich(g, &G_HUB)) || (a == 2 && guid_gleich(g, &G_USBDEV))) { if (k++ == (int)i) { dn = m->dn[j]; break; } } }
        if (!dn) { SetLastError(ERROR_NO_MORE_ITEMS); return FALSE; }
    }
    o->InterfaceClassGuid = *g; o->Flags = SPINT_ACTIVE; o->Reserved = (ULONG_PTR)dn; return TRUE;
}
static BOOL detail(SP_DEVICE_INTERFACE_DATA* d, void* out, DWORD gr, DWORD* noetig, SP_DEVINFO_DATA* dev, int wide) {
    if (!d) { SetLastError(ERROR_INVALID_PARAMETER); return FALSE; }
    DWORD dn = (DWORD)d->Reserved; char p[260]; int l = schnittstelle(dn, p, sizeof p);
    if (l < 0) { SetLastError(ERROR_NO_SUCH_DEVICE); return FALSE; }
    DWORD brauch = (DWORD)(offsetof(SP_DEVICE_INTERFACE_DETAIL_DATA_W, DevicePath) + (l + 1) * (wide ? 2 : 1));
    if (noetig) *noetig = brauch;
    if (dev && dev->cbSize == sizeof *dev) { dev->DevInst = dn; dev->ClassGuid = *klasse(dn); }
    if (!out || gr < brauch) { SetLastError(ERROR_INSUFFICIENT_BUFFER); return FALSE; }
    if (*(DWORD*)out != (wide ? sizeof(SP_DEVICE_INTERFACE_DETAIL_DATA_W) : sizeof(SP_DEVICE_INTERFACE_DETAIL_DATA_A))) { SetLastError(ERROR_INVALID_USER_BUFFER); return FALSE; }
    if (wide) MultiByteToWideChar(CP_ACP, 0, p, -1, ((SP_DEVICE_INTERFACE_DETAIL_DATA_W*)out)->DevicePath, l + 1);
    else memcpy(((SP_DEVICE_INTERFACE_DETAIL_DATA_A*)out)->DevicePath, p, (size_t)l + 1);
    return TRUE;
}
BOOL W w95_SetupDiGetDeviceInterfaceDetailW(HDEVINFO h, SP_DEVICE_INTERFACE_DATA* d, SP_DEVICE_INTERFACE_DETAIL_DATA_W* o, DWORD g, DWORD* n, SP_DEVINFO_DATA* dev) { (void)h; return detail(d, o, g, n, dev, 1); }
BOOL W w95_SetupDiGetDeviceInterfaceDetailA(HDEVINFO h, SP_DEVICE_INTERFACE_DATA* d, SP_DEVICE_INTERFACE_DETAIL_DATA_A* o, DWORD g, DWORD* n, SP_DEVINFO_DATA* dev) { (void)h; return detail(d, o, g, n, dev, 0); }

/* Eigenschaften (SPDRP_*; CM_DRP_* = SPDRP + 1). typ: REG_SZ, REG_MULTI_SZ, REG_DWORD */
static int eigenschaft(DWORD dn, DWORD id, DWORD* typ, char* s, int max, DWORD* zahl) {   /* 1 = Text (s), 2 = Zahl, 3 = Mehrfachtext, 0 = keine */
    int a = art(dn), i = idx(dn); if (a <= 0) return 0;
    char k[160]; knoten_id(dn, k, sizeof k);
    switch (id) {
    case SPDRP_DEVICEDESC: case SPDRP_FRIENDLYNAME:
        if (a == 1) { snprintf(s, max, "USB-Root-Hub (USB 3.0)"); return 1; }
        if (a == 2) { snprintf(s, max, "USB-Massenspeichergeraet"); return 1; }
        snprintf(s, max, ist_usb(i) ? "%s %s USB Device" : "%s %s", dt[i].ven, dt[i].prod); return 1;
    case SPDRP_HARDWAREID: case SPDRP_COMPATIBLEIDS: {
        int n = 0;
        if (a == 3) { char v[20], p[20], r[8]; text_sauber(dt[i].ven, v, sizeof v); text_sauber(dt[i].prod, p, sizeof p); text_sauber(dt[i].rev, r, sizeof r);
            if (id == SPDRP_HARDWAREID) { n += snprintf(s + n, max - n, ist_usb(i) ? "USBSTOR\\Disk%s%s%s" : "SCSI\\Disk%s%s", v, p, r) + 1; n += snprintf(s + n, max - n, ist_usb(i) ? "USBSTOR\\Disk%s" : "SCSI\\Disk%s", v) + 1; n += snprintf(s + n, max - n, "GenDisk") + 1; }
            else { n += snprintf(s + n, max - n, ist_usb(i) ? "USBSTOR\\Disk" : "SCSI\\Disk") + 1; n += snprintf(s + n, max - n, ist_usb(i) ? "USBSTOR\\RAW" : "SCSI\\RAW") + 1; } }
        else if (a == 2) n += snprintf(s + n, max - n, "USB\\VID_%04X&PID_%04X", dt[i].vid, dt[i].pid) + 1;
        else n += snprintf(s + n, max - n, "USB\\ROOT_HUB30") + 1;
        s[n++] = 0; *zahl = (DWORD)n; return 3; }
    case SPDRP_CLASS: snprintf(s, max, a == 3 ? "DiskDrive" : "USB"); return 1;
    case SPDRP_CLASSGUID: snprintf(s, max, a == 3 ? "{4d36e967-e325-11ce-bfc1-08002be10318}" : "{36fc9e60-c465-11cf-8056-444553540000}"); return 1;
    case SPDRP_MFG: snprintf(s, max, a == 3 ? "(Standardlaufwerke)" : "(Standard-USB-Hostcontroller)"); return 1;
    case SPDRP_SERVICE: snprintf(s, max, a == 3 ? "disk" : a == 2 ? "USBSTOR" : "USBHUB3"); return 1;
    case SPDRP_ENUMERATOR_NAME: { int n = 0; while (k[n] && k[n] != '\\' && n < max - 1) { s[n] = k[n]; n++; } s[n] = 0; return 1; }
    case SPDRP_PHYSICAL_DEVICE_OBJECT_NAME: snprintf(s, max, "\\Device\\%08x", (unsigned)(0x50 + dn)); return 1;
    case SPDRP_LOCATION_INFORMATION: snprintf(s, max, "Port_#%04d.Hub_#%04d", 1, i + 1); return 1;
    case SPDRP_REMOVAL_POLICY: *zahl = (a == 3 && !dt[i].wechsel) ? CM_REMOVAL_POLICY_EXPECT_NO_REMOVAL : CM_REMOVAL_POLICY_EXPECT_SURPRISE_REMOVAL; return 2;
    case SPDRP_CAPABILITIES: *zahl = (a == 3 && !dt[i].wechsel) ? 0 : (CM_DEVCAP_REMOVABLE | CM_DEVCAP_SURPRISEREMOVALOK); return 2;
    case SPDRP_ADDRESS: *zahl = 1; return 2;
    case SPDRP_BUSNUMBER: *zahl = 0; return 2;
    }
    (void)typ; return 0;
}
static BOOL reg_eig(DWORD dn, DWORD id, DWORD* typ, BYTE* b, DWORD gr, DWORD* noetig, int wide) {
    char s[400]; DWORD zahl = 0; int r = eigenschaft(dn, id, typ, s, sizeof s, &zahl);
    if (!r) { SetLastError(ERROR_INVALID_DATA); return FALSE; }
    DWORD n; DWORD t = r == 2 ? REG_DWORD : r == 3 ? REG_MULTI_SZ : REG_SZ;
    if (r == 2) n = 4; else if (r == 3) n = zahl * (wide ? 2 : 1); else n = (DWORD)(strlen(s) + 1) * (wide ? 2 : 1);
    if (typ) *typ = t; if (noetig) *noetig = n;
    if (!b || gr < n) { SetLastError(ERROR_INSUFFICIENT_BUFFER); return FALSE; }
    if (r == 2) memcpy(b, &zahl, 4);
    else if (wide) { DWORD k = r == 3 ? zahl : (DWORD)strlen(s) + 1; for (DWORD q = 0; q < k; q++) ((wchar_t*)b)[q] = (unsigned char)s[q]; }
    else memcpy(b, s, n);
    return TRUE;
}
BOOL W w95_SetupDiGetDeviceRegistryPropertyW(HDEVINFO h, SP_DEVINFO_DATA* d, DWORD p, DWORD* t, BYTE* b, DWORD g, DWORD* n) { (void)h; if (!d) { SetLastError(ERROR_INVALID_PARAMETER); return FALSE; } return reg_eig(d->DevInst, p, t, b, g, n, 1); }
BOOL W w95_SetupDiGetDeviceRegistryPropertyA(HDEVINFO h, SP_DEVINFO_DATA* d, DWORD p, DWORD* t, BYTE* b, DWORD g, DWORD* n) { (void)h; if (!d) { SetLastError(ERROR_INVALID_PARAMETER); return FALSE; } return reg_eig(d->DevInst, p, t, b, g, n, 0); }
static BOOL inst_id(SP_DEVINFO_DATA* d, void* b, DWORD g, DWORD* n, int wide) {
    char id[160]; if (!d || knoten_id(d->DevInst, id, sizeof id) < 0) { SetLastError(ERROR_INVALID_PARAMETER); return FALSE; }
    DWORD l = (DWORD)strlen(id) + 1; if (n) *n = l;
    if (!b || g < l) { SetLastError(ERROR_INSUFFICIENT_BUFFER); return FALSE; }
    if (wide) MultiByteToWideChar(CP_ACP, 0, id, -1, (wchar_t*)b, (int)l); else memcpy(b, id, l);
    return TRUE;
}
BOOL W w95_SetupDiGetDeviceInstanceIdW(HDEVINFO h, SP_DEVINFO_DATA* d, wchar_t* b, DWORD g, DWORD* n) { (void)h; return inst_id(d, b, g, n, 1); }
BOOL W w95_SetupDiGetDeviceInstanceIdA(HDEVINFO h, SP_DEVINFO_DATA* d, char* b, DWORD g, DWORD* n) { (void)h; return inst_id(d, b, g, n, 0); }
BOOL W w95_SetupDiGetDevicePropertyW(HDEVINFO h, SP_DEVINFO_DATA* d, const void* k, ULONG* t, BYTE* b, DWORD g, DWORD* n, DWORD f) { (void)h; (void)d; (void)k; (void)t; (void)b; (void)g; (void)n; (void)f; SetLastError(ERROR_NOT_FOUND); return FALSE; }
HKEY W w95_SetupDiOpenDevRegKey(HDEVINFO h, SP_DEVINFO_DATA* d, DWORD s, DWORD p, DWORD k, REGSAM a) { (void)h; (void)d; (void)s; (void)p; (void)k; (void)a; SetLastError(ERROR_FILE_NOT_FOUND); return (HKEY)INVALID_HANDLE_VALUE; }
BOOL W w95_SetupDiOpenDeviceInfoW(HDEVINFO h, const wchar_t* i, HWND w, DWORD f, SP_DEVINFO_DATA* d) {
    (void)w; (void)f; char a[160] = ""; if (i) WideCharToMultiByte(CP_ACP, 0, i, -1, a, sizeof a, 0, 0);
    dt_laden(); int dn = dn_aus_id(a); struct menge* m = menge_hol(h);
    if (!dn || dn == 1) { SetLastError(ERROR_NO_SUCH_DEVINST); return FALSE; }
    if (m && m->n < 64) m->dn[m->n++] = (DWORD)dn;
    if (d && d->cbSize == sizeof *d) { d->DevInst = (DWORD)dn; d->ClassGuid = *klasse((DWORD)dn); }
    return TRUE;
}
BOOL W w95_SetupDiOpenDeviceInterfaceW(HDEVINFO h, const wchar_t* p, DWORD f, SP_DEVICE_INTERFACE_DATA* d) { (void)h; (void)p; (void)f; (void)d; SetLastError(ERROR_NO_SUCH_DEVICE_INTERFACE); return FALSE; }
/* Zustand aendern / Klasseninstallation (z. B. "Geraet neu starten", Auswerfen): gibt es unter Win95OS nicht */
BOOL W w95_SetupDiChangeState(HDEVINFO h, SP_DEVINFO_DATA* d) { (void)h; (void)d; SetLastError(ERROR_NOT_SUPPORTED); return FALSE; }
BOOL W w95_SetupDiSetClassInstallParamsW(HDEVINFO h, SP_DEVINFO_DATA* d, SP_CLASSINSTALL_HEADER* p, DWORD n) { (void)h; (void)d; (void)p; (void)n; SetLastError(ERROR_NOT_SUPPORTED); return FALSE; }
BOOL W w95_SetupDiCallClassInstaller(DI_FUNCTION f, HDEVINFO h, SP_DEVINFO_DATA* d) { (void)f; (void)h; (void)d; SetLastError(ERROR_NOT_SUPPORTED); return FALSE; }

/* ───── cfgmgr32 ───── */
static CONFIGRET locate(DEVINST* d, const char* id) { dt_laden(); if (!d) return CR_INVALID_POINTER; int dn = dn_aus_id(id); *d = (DEVINST)dn; return dn ? CR_SUCCESS : CR_NO_SUCH_DEVNODE; }
CONFIGRET W w95_CM_Locate_DevNodeW(DEVINST* d, const wchar_t* i, ULONG f) { (void)f; char a[160] = ""; if (i) WideCharToMultiByte(CP_ACP, 0, i, -1, a, sizeof a, 0, 0); return locate(d, a); }
CONFIGRET W w95_CM_Locate_DevNodeA(DEVINST* d, const char* i, ULONG f) { (void)f; return locate(d, i); }
CONFIGRET W w95_CM_Get_Parent(DEVINST* p, DEVINST d, ULONG f) {
    (void)f; if (!p) return CR_INVALID_POINTER; *p = 0; if (!ndt) dt_laden();
    int a = art(d), i = idx(d);
    if (a == 3) *p = ist_usb(i) ? (0x200 | (DEVINST)i) : 1; else if (a == 2) *p = 0x100 | (DEVINST)i; else if (a == 1) *p = 1; else return CR_NO_SUCH_DEVNODE;
    return CR_SUCCESS;
}
static int kinder(DEVINST d, DEVINST* o) {   /* Kinder eines Knotens in Reihenfolge */
    int n = 0, a = art(d), i = idx(d);
    if (d == 1) { for (int j = 0; j < ndt; j++) o[n++] = ist_usb(j) ? (0x100 | (DEVINST)j) : (0x300 | (DEVINST)j); }
    else if (a == 1) o[n++] = 0x200 | (DEVINST)i;
    else if (a == 2) o[n++] = 0x300 | (DEVINST)i;
    return n;
}
CONFIGRET W w95_CM_Get_Child(DEVINST* k, DEVINST d, ULONG f) { (void)f; if (!k) return CR_INVALID_POINTER; if (!ndt) dt_laden(); DEVINST o[MAXDT + 1]; *k = 0; if (kinder(d, o) < 1) return CR_NO_SUCH_DEVNODE; *k = o[0]; return CR_SUCCESS; }
CONFIGRET W w95_CM_Get_Sibling(DEVINST* k, DEVINST d, ULONG f) {
    (void)f; if (!k) return CR_INVALID_POINTER; *k = 0; if (!ndt) dt_laden();
    DEVINST p; if (w95_CM_Get_Parent(&p, d, 0) != CR_SUCCESS) return CR_NO_SUCH_DEVNODE;
    DEVINST o[MAXDT + 1]; int n = kinder(p, o);
    for (int j = 0; j + 1 < n; j++) if (o[j] == d) { *k = o[j + 1]; return CR_SUCCESS; }
    return CR_NO_SUCH_DEVNODE;
}
static CONFIGRET dev_id(DEVINST d, void* b, ULONG n, int wide) {
    char id[160]; if (!ndt) dt_laden(); if (!b) return CR_INVALID_POINTER;
    if (knoten_id(d, id, sizeof id) < 0) return CR_NO_SUCH_DEVNODE;
    ULONG l = (ULONG)strlen(id);
    if (n < l) return CR_BUFFER_SMALL;
    if (wide) { for (ULONG q = 0; q < l; q++) ((wchar_t*)b)[q] = (unsigned char)id[q]; if (n > l) ((wchar_t*)b)[l] = 0; }
    else { memcpy(b, id, l); if (n > l) ((char*)b)[l] = 0; }
    return CR_SUCCESS;
}
CONFIGRET W w95_CM_Get_Device_IDW(DEVINST d, wchar_t* b, ULONG n, ULONG f) { (void)f; return dev_id(d, b, n, 1); }
CONFIGRET W w95_CM_Get_Device_IDA(DEVINST d, char* b, ULONG n, ULONG f) { (void)f; return dev_id(d, b, n, 0); }
CONFIGRET W w95_CM_Get_Device_ID_Size(ULONG* l, DEVINST d, ULONG f) { (void)f; char id[160]; if (!l) return CR_INVALID_POINTER; if (!ndt) dt_laden(); if (knoten_id(d, id, sizeof id) < 0) return CR_NO_SUCH_DEVNODE; *l = (ULONG)strlen(id); return CR_SUCCESS; }
/* Kennungsliste: CM_GETIDLIST_FILTER_ENUMERATOR (Aufzaehler) bzw. _SERVICE (Dienst: "USBSTOR" -> USB-Datentraeger, "disk" -> alle) */
static int id_liste(const char* filt, ULONG fl, char* o, int max) {
    dt_laden(); int n = 0; char id[160];
    for (DWORD t = 1; t <= 3; t++) for (int i = 0; i < ndt; i++) {
        DWORD dn = (t << 8) | (DWORD)i; if (t != 3 && !ist_usb(i)) continue;
        knoten_id(dn, id, sizeof id);
        if (fl & CM_GETIDLIST_FILTER_SERVICE) {
            /* wie Windows: der USB-Geraete-Knoten (USB\VID_..&PID_..) hat den Dienst USBSTOR, der Datentraeger darunter "disk"
             * (vorher lieferte "USBSTOR" die Datentraeger - Rufus fand das USB-Geraet nicht und zeigte ????:????) */
            const char* dienst = t == 3 ? "disk" : t == 2 ? "USBSTOR" : "USBHUB3";
            if (!filt || ci(filt, dienst)) continue;
        } else if ((fl & CM_GETIDLIST_FILTER_ENUMERATOR) && filt) { size_t l = strlen(filt); if (ci_n(id, filt, l) || id[l] != '\\') continue; }
        int l = (int)strlen(id) + 1; if (o && n + l < max) memcpy(o + n, id, (size_t)l); n += l;
    }
    if (o && n < max) o[n] = 0;
    return n + 1;
}
CONFIGRET W w95_CM_Get_Device_ID_List_SizeA(ULONG* n, const char* filt, ULONG fl) { if (!n) return CR_INVALID_POINTER; *n = (ULONG)id_liste(filt, fl, 0, 0); return CR_SUCCESS; }
CONFIGRET W w95_CM_Get_Device_ID_List_SizeW(ULONG* n, const wchar_t* filt, ULONG fl) { char a[64] = ""; if (filt) WideCharToMultiByte(CP_ACP, 0, filt, -1, a, sizeof a, 0, 0); return w95_CM_Get_Device_ID_List_SizeA(n, filt ? a : 0, fl); }
CONFIGRET W w95_CM_Get_Device_ID_ListA(const char* filt, char* b, ULONG n, ULONG fl) { if (!b) return CR_INVALID_POINTER; int l = id_liste(filt, fl, b, (int)n); return (ULONG)l > n ? CR_BUFFER_SMALL : CR_SUCCESS; }
CONFIGRET W w95_CM_Get_Device_ID_ListW(const wchar_t* filt, wchar_t* b, ULONG n, ULONG fl) {
    char a[64] = ""; if (filt) WideCharToMultiByte(CP_ACP, 0, filt, -1, a, sizeof a, 0, 0);
    if (!b) return CR_INVALID_POINTER;
    char t[2048]; int l = id_liste(filt ? a : 0, fl, t, sizeof t);
    if ((ULONG)l > n) return CR_BUFFER_SMALL;
    for (int q = 0; q < l; q++) b[q] = (unsigned char)t[q];
    return CR_SUCCESS;
}
static CONFIGRET cm_eig(DEVINST d, ULONG p, ULONG* t, void* b, ULONG* n, int wide) {
    if (!n) return CR_INVALID_POINTER; if (!ndt) dt_laden();
    if (art(d) < 0) return CR_NO_SUCH_DEVNODE;
    DWORD typ, noetig = 0;
    if (!reg_eig(d, p - 1, &typ, (BYTE*)b, *n, &noetig, wide)) { if (GetLastError() == ERROR_INSUFFICIENT_BUFFER) { *n = noetig; if (t) *t = typ; return CR_BUFFER_SMALL; } return CR_NO_SUCH_VALUE; }
    *n = noetig; if (t) *t = typ; return CR_SUCCESS;
}
CONFIGRET W w95_CM_Get_DevNode_Registry_PropertyW(DEVINST d, ULONG p, ULONG* t, void* b, ULONG* n, ULONG f) { (void)f; return cm_eig(d, p, t, b, n, 1); }
CONFIGRET W w95_CM_Get_DevNode_Registry_PropertyA(DEVINST d, ULONG p, ULONG* t, void* b, ULONG* n, ULONG f) { (void)f; return cm_eig(d, p, t, b, n, 0); }
CONFIGRET W w95_CM_Get_DevNode_Status(ULONG* st, ULONG* pr, DEVINST d, ULONG f) {
    (void)f; if (!st || !pr) return CR_INVALID_POINTER; if (!ndt) dt_laden();
    if (d != 1 && art(d) < 0) return CR_NO_SUCH_DEVNODE;
    *st = DN_DRIVER_LOADED | DN_STARTED | DN_ENUM_LOADED | DN_NT_ENUMERATOR | DN_NT_DRIVER; if (art(d) == 3 && dt[idx(d)].wechsel) *st |= DN_REMOVABLE;
    *pr = 0; return CR_SUCCESS;
}
CONFIGRET W w95_CM_Open_DevNode_Key(DEVINST d, REGSAM sam, ULONG prof, REGDISPOSITION disp, PHKEY k, ULONG f) { (void)d; (void)sam; (void)prof; (void)disp; (void)f; if (k) *k = (HKEY)INVALID_HANDLE_VALUE; return CR_NO_SUCH_REGISTRY_KEY; }
CONFIGRET W w95_CM_Get_DevNode_PropertyW(DEVINST d, const void* k, ULONG* t, BYTE* b, ULONG* n, ULONG f) { (void)d; (void)k; (void)t; (void)b; (void)n; (void)f; return CR_NO_SUCH_VALUE; }

/* Laufwerksliste "C:\\0D:\\0\\0" aus GetLogicalDrives (vorher stand dort fest nur C:) */
DWORD W w95_GetLogicalDriveStringsW(DWORD n, wchar_t* b) {
    DWORD m = GetLogicalDrives(), l = 0;
    for (int i = 0; i < 26; i++) if (m & (1u << i)) l += 4;
    if (n < l + 1 || !b) return l + 1;
    DWORD p = 0; for (int i = 0; i < 26; i++) if (m & (1u << i)) { b[p++] = (wchar_t)('A' + i); b[p++] = ':'; b[p++] = '\\'; b[p++] = 0; }
    b[p] = 0; return l;
}
DWORD W w95_GetLogicalDriveStringsA(DWORD n, char* b) {
    DWORD m = GetLogicalDrives(), l = 0;
    for (int i = 0; i < 26; i++) if (m & (1u << i)) l += 4;
    if (n < l + 1 || !b) return l + 1;
    DWORD p = 0; for (int i = 0; i < 26; i++) if (m & (1u << i)) { b[p++] = (char)('A' + i); b[p++] = ':'; b[p++] = '\\'; b[p++] = 0; }
    b[p] = 0; return l;
}
