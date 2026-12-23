/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
#define VMCPU_IMPL
#include "vmcpu.h"
#include <stdio.h>
#include <string.h>
#include <math.h>
#define RAMSZ 0x100000u
static uint8_t ram[RAMSZ]; static vm_cpu c; static int fails;
static uint32_t R(uint32_t a) { uint32_t v; memcpy(&v, ram + a, 4); return v; }
static double D(uint32_t a) { double v; memcpy(&v, ram + a, 8); return v; }
static void CKD(const char* n, double got, double want) { if (!(fabs(got - want) <= 1e-12)) { printf("FAIL %s: %.15g want %.15g\n", n, got, want); fails++; } else printf("ok   %s = %.15g\n", n, got); }
static void CKI(const char* n, uint32_t got, uint32_t want) { if (got != want) { printf("FAIL %s: %x want %x\n", n, got, want); fails++; } else printf("ok   %s = %x\n", n, got); }
int main(int argc, char** argv) {
    FILE* f = fopen(argv[1], "rb"); fread(ram + 0x1000, 1, 0x2000, f); fclose(f);
    c.gen = 5; c.fpu = 1; vm_cpu_reset(&c); c.ram = ram; c.ram_size = RAMSZ;
    c.eip = 0x1000; vm_cpu_seg_real(&c, VM_CS, 0);
    for (long n = 0; n < 100000 && !c.halted && !c.shutdown; n++) vm_cpu_schritt(&c);
    printf("halted=%d shutdown=%d eip=%x exc=%d\n", c.halted, c.shutdown, c.eip, c.exc_vec);
    CKI("fninit cw", R(0x700) & 0xFFFF, 0x37F); CKI("fninit sw", R(0x702) & 0xFFFF, 0);
    CKI("(3.5+1.25)*2 ->int", R(0x600), 10);
    CKD("sqrt2^2", D(0x610), 2.0);
    CKD("pi double", D(0x620), 3.141592653589793);
    { float fl; memcpy(&fl, ram + 0x628, 4); CKD("pi float", fl, (double)3.14159274101257324L); }
    CKD("sin(pi/6)", D(0x630), 0.5);
    CKD("atan2(1,1)*4", D(0x640), 3.141592653589793);
    CKI("fcom greater", R(0x650) & 0x4500, 0); CKI("fcom less", R(0x652) & 0x4500, 0x100);
    CKD("fsub st1,st0", D(0x660), 1.5); CKD("fsubr st1,st0", D(0x668), -1.5);
    CKD("fnsave/frstor pi", D(0x670), 3.141592653589793); CKD("fnsave/frstor 1", D(0x678), 1.0);
    CKI("fbstp", R(0x680), 0x1234); CKI("fbld+fistp", R(0x690), 1234);
    CKD("fprem 10 mod 2", D(0x6A0), 0.0);
    CKI("truncate 9.5", R(0x6B0), 9);
    CKI("fnstcw", R(0x6B4) & 0xFFFF, 0x0F7F);
    return fails;
}
