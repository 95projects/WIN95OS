/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
#ifndef SICHERUNG_EFI_H
#define SICHERUNG_EFI_H
/* Sicherungsstaende auflisten (Bootloader und Bootmanager); braucht <efi.h>. */
#include "sicherung_ordner.h"

#define SG_EFI_MAX   4
#define SG_EFI_BASIS L"\\WIN95OS\\SICHERUNG"

struct sg_efi {
    CHAR16 ordner[64];   /* voller Pfad des Stands */
    char   name[32];     /* Ordnername; "-" = alte Sicherung direkt in \WIN95OS\SICHERUNG */
};

static inline void sg_efi_pfad(const struct sg_efi* g, const CHAR16* datei, CHAR16* out) {
    int p = 0;
    while (g->ordner[p]) { out[p] = g->ordner[p]; p++; }
    out[p++] = L'\\';
    while (*datei) out[p++] = *datei++;
    out[p] = 0;
}

static inline int sg_efi_da(EFI_FILE* root, const CHAR16* pfad) {
    EFI_FILE* f;
    if (EFI_ERROR(uefi_call_wrapper(root->Open, 5, root, &f, (CHAR16*)pfad, EFI_FILE_MODE_READ, 0))) return 0;
    uefi_call_wrapper(f->Close, 1, f);
    return 1;
}

/* Neueste zuerst. Ein Ordner ohne KERNEL.BIN ist unvollstaendig und zaehlt nicht. */
static inline int sg_efi_liste(EFI_FILE* root, struct sg_efi* g, int max) {
    int n = 0;
    EFI_FILE* dir;
    if (!root || EFI_ERROR(uefi_call_wrapper(root->Open, 5, root, &dir, (CHAR16*)SG_EFI_BASIS, EFI_FILE_MODE_READ, 0)))
        return 0;
    static UINT64 puffer[128];   /* 1 KB, ausgerichtet: ein EFI_FILE_INFO */
    for (;;) {
        UINTN groesse = sizeof(puffer);
        if (EFI_ERROR(uefi_call_wrapper(dir->Read, 3, dir, &groesse, puffer)) || groesse == 0) break;
        EFI_FILE_INFO* fi = (EFI_FILE_INFO*)puffer;
        if (!(fi->Attribute & EFI_FILE_DIRECTORY)) continue;
        int i = 0;
        while (i < SG_NAME_N && fi->FileName[i] && sg_zeichen_passt(i, fi->FileName[i])) i++;
        if (i != SG_NAME_N || fi->FileName[SG_NAME_N]) continue;
        struct sg_efi neu;
        for (i = 0; i < SG_NAME_N; i++) neu.name[i] = (char)fi->FileName[i];
        neu.name[SG_NAME_N] = 0;
        int p = 0;
        for (const CHAR16* b = SG_EFI_BASIS; *b; b++) neu.ordner[p++] = *b;
        neu.ordner[p++] = L'\\';
        for (i = 0; i < SG_NAME_N; i++) neu.ordner[p++] = fi->FileName[i];
        neu.ordner[p] = 0;
        CHAR16 k[96];
        sg_efi_pfad(&neu, L"KERNEL.BIN", k);
        if (!sg_efi_da(root, k)) continue;
        int pos = 0;   /* einsortieren: groesster Name zuerst */
        while (pos < n) {
            int c = 0;
            while (c < SG_NAME_N && neu.name[c] == g[pos].name[c]) c++;
            if (c < SG_NAME_N && neu.name[c] > g[pos].name[c]) break;
            pos++;
        }
        if (pos >= max) continue;
        if (n < max) n++;
        for (int j = n - 1; j > pos; j--) g[j] = g[j - 1];
        g[pos] = neu;
    }
    uefi_call_wrapper(dir->Close, 1, dir);
    if (n < max && sg_efi_da(root, SG_EFI_BASIS L"\\KERNEL.BIN")) {
        int p = 0;
        for (const CHAR16* b = SG_EFI_BASIS; *b; b++) g[n].ordner[p++] = *b;
        g[n].ordner[p] = 0;
        g[n].name[0] = '-';
        g[n].name[1] = 0;
        n++;
    }
    return n;
}

#endif
