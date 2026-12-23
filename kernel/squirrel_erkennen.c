/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
/*
 * squirrel_erkennen.c — erkennt ein Squirrel.Windows-Setup (.EXE mit Ressource "DATA" = ZIP, dessen erster Eintrag eine .nupkg ist).
 * Solche Setups brauchen das .NET Framework (Update.exe ist ein .NET-Programm); Win95OS startet dafuer den Setup-Assistenten
 * (userprog/squirrel.c) statt der .EXE. Gelesen werden nur der PE-Kopf, das Ressourcenverzeichnis und der erste ZIP-Kopf.
 */
#include "vfs.h"
#include "string.h"
#include <stdint.h>

static int g_fd = -1;
static int rd(uint32_t off, void* b, uint32_t n) { if (vfs_seek(g_fd, (int32_t)off, 0) < 0) return 0; return vfs_read(g_fd, b, n) == (int)n; }
static uint32_t u16(const uint8_t* p) { return (uint32_t)p[0] | ((uint32_t)p[1] << 8); }
static uint32_t u32(const uint8_t* p) { return u16(p) | (u16(p + 2) << 16); }

static int rva_zu_off(uint32_t nt, uint32_t osz, uint32_t ns, uint32_t rva, uint32_t* off) {
    for (uint32_t i = 0; i < ns; i++) {
        uint8_t s[40]; if (!rd(nt + 24 + osz + i * 40, s, 40)) return 0;
        uint32_t vs = u32(s + 8), va = u32(s + 12), rs = u32(s + 16), ro = u32(s + 20);
        if (rva >= va && rva < va + (vs > rs ? vs : rs)) { *off = ro + (rva - va); return 1; }
    }
    return 0;
}

int squirrel_setup_erkennen(const char* pfad) {
    int n = (int)strlen(pfad);
    if (n < 5 || (pfad[n - 4] != '.' || (pfad[n - 3] | 32) != 'e' || (pfad[n - 2] | 32) != 'x' || (pfad[n - 1] | 32) != 'e')) return 0;
    g_fd = vfs_open(pfad); if (g_fd < 0) return 0;
    int ergebnis = 0;
    uint8_t b[64], h[24 + 240];
    if (!rd(0, b, 64) || b[0] != 'M' || b[1] != 'Z') goto ende;
    uint32_t nt = u32(b + 60); if (nt < 64 || nt > 4096 || !rd(nt, h, sizeof h) || h[0] != 'P' || h[1] != 'E') goto ende;
    uint32_t ns = u16(h + 6), osz = u16(h + 20), magic = u16(h + 24);
    if (ns == 0 || ns > 24) goto ende;
    uint32_t rva = u32(h + 24 + (magic == 0x20B ? 112 : 96) + 16); if (!rva) goto ende;
    uint32_t base; if (!rva_zu_off(nt, osz, ns, rva, &base)) goto ende;
    uint8_t d[16]; if (!rd(base, d, 16)) goto ende;
    uint32_t nn = u16(d + 12), typ = 0; int gef = 0;
    for (uint32_t k = 0; k < nn && k < 64; k++) {
        uint8_t e[8]; if (!rd(base + 16 + k * 8, e, 8)) goto ende;
        uint32_t no = u32(e); if (!(no & 0x80000000u)) continue;
        uint8_t nm[10]; if (!rd(base + (no & 0x7FFFFFFFu), nm, 10)) goto ende;
        if (u16(nm) == 4 && nm[2] == 'D' && nm[4] == 'A' && nm[6] == 'T' && nm[8] == 'A') { typ = u32(e + 4); gef = 1; break; }
    }
    if (!gef || !(typ & 0x80000000u)) goto ende;
    uint32_t t2 = typ & 0x7FFFFFFFu; uint8_t e[8];
    if (!rd(base + t2 + 16, e, 8)) goto ende;
    uint32_t n2 = u32(e + 4); if (!(n2 & 0x80000000u)) goto ende;
    if (!rd(base + (n2 & 0x7FFFFFFFu) + 16, e, 8)) goto ende;
    uint32_t de = u32(e + 4); if (de & 0x80000000u) goto ende;
    uint8_t dt[16]; if (!rd(base + de, dt, 16)) goto ende;
    uint32_t doff; if (!rva_zu_off(nt, osz, ns, u32(dt), &doff)) goto ende;
    uint8_t zh[30 + 96];
    if (!rd(doff, zh, sizeof zh) || zh[0] != 'P' || zh[1] != 'K' || zh[2] != 3 || zh[3] != 4) goto ende;
    uint32_t nl = u16(zh + 26); if (nl > 96) nl = 96;
    for (uint32_t i = 0; i + 6 <= nl; i++) if (zh[30 + i] == '.' && zh[31 + i] == 'n' && zh[32 + i] == 'u' && zh[33 + i] == 'p' && zh[34 + i] == 'k' && zh[35 + i] == 'g') ergebnis = 1;
ende:
    vfs_close(g_fd); g_fd = -1;
    return ergebnis;
}
