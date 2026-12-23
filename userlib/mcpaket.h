/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
/* mcpaket.h — baut aus einer fertigen MiniC-.ELF ein installierbares Programmpaket (.PKG, Format Version 2, ungepackt).
 * Gemeinsam fuer MiniC (userprog/minic.c) und den PC-Test (tools/mcpaket_test.c). Format: kernel/paketfmt.h. */
#ifndef MCPAKET_H
#define MCPAKET_H
#include "paketfmt.h"

static char mcp_gross(char c) { return (c >= 'a' && c <= 'z') ? (char)(c - 32) : c; }
static void mcp_anh(char* d, int max, const char* s) { int n = pkg_slen(d), i = 0; while (s[i] && n < max - 1) d[n++] = s[i++]; d[n] = 0; }

/* Rueckgabe 0 = ok (out[0..*ges_out) ist das Paket), sonst Fehlertext. name/ver/her/bes muessen zum Manifest passen. */
static const char* mc_paket_bauen(const uint8_t* elf, int elf_n, const char* name, const char* ver, const char* her, const char* bes,
                                  uint8_t* o, uint32_t max, uint32_t* ges_out, pkg_info* pin) {
    char el[40]; { int w = 0; for (int i = 0; name[i] && w < 20; i++) { char c = mcp_gross(name[i]); if (c == ' ' || c == '(' || c == ')' || c == '.') c = '_'; el[w++] = c; } el[w] = 0; }
    mcp_anh(el, 40, ".ELF");
    char man[512]; man[0] = 0;
    mcp_anh(man, 512, "Name="); mcp_anh(man, 512, name);
    mcp_anh(man, 512, "\nVersion="); mcp_anh(man, 512, ver);
    mcp_anh(man, 512, "\nHersteller="); mcp_anh(man, 512, her);
    mcp_anh(man, 512, "\nBeschreibung="); mcp_anh(man, 512, bes);
    mcp_anh(man, 512, "\nProgramm="); mcp_anh(man, 512, el); mcp_anh(man, 512, "|"); mcp_anh(man, 512, name);
    mcp_anh(man, 512, "\nRechte=Keine\nDaten=Nein\n");
    uint32_t ml = (uint32_t)pkg_slen(man);
    pkg_manifest mf;
    int r = pkg_manifest_lesen(man, ml, &mf);
    if (r != PKG_OK) return pkg_fehlertext(r);
    uint32_t pl = (uint32_t)pkg_slen(el);
    uint32_t tl = 2 + pl + 12;
    uint32_t ges = PKG_KOPF + ml + tl + (uint32_t)elf_n + PKG_ENDSUMME;
    if (ges > max) return "Programm ist fuer ein Paket zu gross.";
    for (uint32_t i = 0; i < ges; i++) o[i] = 0;
    { static const char mg[8] = { 'W', '9', '5', 'P', 'K', 'G', '1', 0 }; for (int i = 0; i < 8; i++) o[i] = (uint8_t)mg[i]; }
    pkg_put32(o + 8, 2); pkg_put32(o + 12, 1); pkg_put32(o + 16, ml); pkg_put32(o + 20, tl); pkg_put32(o + 24, (uint32_t)elf_n); pkg_put32(o + 32, ges);
    for (uint32_t i = 0; i < ml; i++) o[PKG_KOPF + i] = (uint8_t)man[i];
    uint32_t q = PKG_KOPF + ml;
    pkg_put16(o + q, (uint16_t)pl); q += 2;
    for (uint32_t i = 0; i < pl; i++) o[q + i] = (uint8_t)el[i];
    q += pl;
    pkg_put32(o + q, (uint32_t)elf_n); pkg_put32(o + q + 4, 0); pkg_put32(o + q + 8, 0); q += 12;
    for (int i = 0; i < elf_n; i++) o[q + (uint32_t)i] = elf[i];
    pkg_put32(o + 28, pkg_crc32(o + PKG_KOPF, ges - PKG_KOPF - PKG_ENDSUMME));
    pkg_sha256(o, ges - PKG_ENDSUMME, o + ges - PKG_ENDSUMME);
    r = pkg_lesen(o, ges, pin);                         /* Gegenprobe: der Installer muss es annehmen */
    if (r != PKG_OK) return pkg_fehlertext(r);
    *ges_out = ges;
    return 0;
}
#endif
