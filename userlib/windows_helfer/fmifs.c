/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
/* w95crt.dll (x64): fmifs.dll FormatEx - Volume formatieren (Rufus "Nicht startfaehig", Datentraegerverwaltungen).
 * Formatiert wird im Kern (w95k_Formatieren, kernel/windows_geraet.c): FAT32 mit mkfs_fat32, exFAT (Nov 2026) mit
 * exfat.c - dafuer Bit 31 im Cluster-Wert. Andere Dateisysteme (NTFS, UDF, ReFS) kann Win95OS nicht anlegen:
 * Rueckruf FCC_DONE mit FALSE, wie ein fehlgeschlagenes Formatieren. */
#define _WIN32_WINNT 0x0A00
#include <windows.h>
#include <stdint.h>
#include <wchar.h>

#define W WINAPI
__declspec(dllimport) DWORD w95k_Formatieren(HANDLE h, const char* bezeichnung, DWORD cluster);
typedef BOOLEAN (W* fmifs_rueckruf)(int befehl, DWORD art, void* daten);
#define FCC_PROGRESS 0
#define FCC_DONE 11

static int gleich_i(const wchar_t* a, const wchar_t* b) { for (; *a && *b; a++, b++) if (towupper(*a) != towupper(*b)) return 0; return !*a && !*b; }
void W w95_FormatEx(wchar_t* wurzel, DWORD medium, wchar_t* fs, wchar_t* bezeichnung, BOOL schnell, DWORD cluster, fmifs_rueckruf cb) {
    (void)medium; (void)schnell;
    BOOLEAN ok = FALSE; DWORD proz = 0;
    if (cb) cb(FCC_PROGRESS, 0, &proz);
    int exfat = fs && gleich_i(fs, L"exFAT");
    if (wurzel && fs && (gleich_i(fs, L"FAT32") || gleich_i(fs, L"FAT") || exfat)) {
        wchar_t p[MAX_PATH]; size_t l = wcslen(wurzel); if (l >= MAX_PATH) l = MAX_PATH - 1;
        wcsncpy(p, wurzel, l); p[l] = 0;
        if (l && p[l - 1] == L'\\') p[--l] = 0;   /* "\\?\Volume{...}\" bzw. "X:\" -> Volume-Griff */
        if (l == 2 && p[1] == L':') { wchar_t q[8] = L"\\\\.\\X:"; q[4] = p[0]; wcscpy(p, q); }
        HANDLE h = CreateFileW(p, GENERIC_READ | GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE, 0, OPEN_EXISTING, 0, 0);
        if (h != INVALID_HANDLE_VALUE) {
            DWORD r = 0; DeviceIoControl(h, FSCTL_LOCK_VOLUME, 0, 0, 0, 0, &r, 0); DeviceIoControl(h, FSCTL_DISMOUNT_VOLUME, 0, 0, 0, 0, &r, 0);
            char a[12] = ""; if (bezeichnung) WideCharToMultiByte(CP_ACP, 0, bezeichnung, -1, a, sizeof a, 0, 0); a[11] = 0;
            DWORD e = w95k_Formatieren(h, a, (cluster & 0x7FFFFFFFu) | (exfat ? 0x80000000u : 0));
            ok = e == 0; if (!ok) SetLastError(e);
            CloseHandle(h);
        }
    } else SetLastError(ERROR_NOT_SUPPORTED);
    proz = 100; if (cb && ok) cb(FCC_PROGRESS, 0, &proz);
    if (cb) cb(FCC_DONE, 0, &ok);
}
BOOLEAN W w95_EnableVolumeCompression(wchar_t* wurzel, USHORT art) { (void)wurzel; (void)art; return FALSE; }   /* FAT32 kennt keine Kompression */
