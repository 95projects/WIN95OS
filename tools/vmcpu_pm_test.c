/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
#define VMCPU_IMPL
#include "vmcpu.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#define RAMSZ 0x800000u
static uint8_t ram[RAMSZ];
static vm_cpu c;
static uint32_t R(uint32_t a) { uint32_t v; memcpy(&v, ram + a, 4); return v; }
static int fails;
static void CK(const char* n, uint32_t got, uint32_t want) { if (got != want) { printf("FAIL %s: got %08x want %08x\n", n, got, want); fails++; } else printf("ok   %s = %08x\n", n, got); }
int main(int argc, char** argv) {
    FILE* f = fopen(argv[1], "rb"); size_t n = fread(ram + 0x1000, 1, 0x4000, f); fclose(f);
    c.gen = 5; vm_cpu_reset(&c);
    c.ram = ram; c.ram_size = RAMSZ; c.mmio_lo = c.mmio_hi = 0;
    c.eip = 0x1000; vm_cpu_seg_real(&c, VM_CS, 0);
    long steps = 0;
    while (!c.halted && !c.shutdown && steps < 2000000) { uint32_t e0=c.eip; int cp=c.cpl; vm_cpu_schritt(&c); steps++; if (getenv("TR") && (c.cpl!=cp || c.eip<e0-16 || c.eip>e0+16)) printf("  %x(cpl%d vm%d) -> %x:%x cpl%d\n", e0, cp, !!(c.eflags&VMF_VM), c.s[VM_CS].sel, c.eip, c.cpl); }
    printf("steps=%ld halted=%d shutdown=%d eip=%x cs=%x cpl=%d exc=%d\n", steps, c.halted, c.shutdown, c.eip, c.s[VM_CS].sel, c.cpl, c.exc_vec);
    CK("res_a (PM erreicht)", R(0x600), 0x11111111);
    CK("res_b (Paging 0x400000->0x200000)", R(0x604), 0xAABBCCDD);
    CK("res_pferr", R(0x608), 0);
    CK("res_cr2", R(0x60C), 0x800000);
    CK("res_c (nach Seitenfehler gelesen)", R(0x610), 0x5A5A5A5A);
    CK("int80 eax (letzter Aufruf)", R(0x614), 0xDEAD);
    CK("int80 gepushtes CS", R(0x618), 0x1B);
    CK("res_g (eax nach int80)", R(0x61C), 0x1235);
    CK("callgate param", R(0x620), 0x77);
    CK("GP-Zaehler (cli,in,V86 x3)", R(0x624), 5);
    CK("GP errcode", R(0x628), 0);
    CK("V86 ax", R(0x62C), 0xBEEF);
    CK("V86 cs", R(0x634), 0x2000);
    CK("fertig", R(0x638), 0xD0D0D0D0);
    CK("V86 Schreibzugriff", R(0x63C) & 0xFFFF, 0x9999);
    CK("LAR", R(0x64C), 0x00CF9300);
    CK("ARPL", R(0x650) & 0xFFFF, 0x000B);
    CK("Aufgabenwechsel", R(0x654), 0x7A57); CK("zurueck in Aufgabe 1", R(0x658), 0xBACC);
    return fails;
}
