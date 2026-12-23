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
static uint64_t R(uint32_t a) { uint64_t v; memcpy(&v, ram + 0x600 + a, 8); return v; }
static int fails;
static void CK(const char* n, uint64_t got, uint64_t want) { if (got != want) { printf("FAIL %s: got %016llx want %016llx\n", n, (unsigned long long)got, (unsigned long long)want); fails++; } else printf("ok   %s = %016llx\n", n, (unsigned long long)got); }
int main(int argc, char** argv) {
    FILE* f = fopen(argv[1], "rb"); size_t n = fread(ram + 0x1000, 1, 0x4000, f); fclose(f); (void)n;
    c.gen = 6; vm_cpu_reset(&c);
    c.ram = ram; c.ram_size = RAMSZ; c.mmio_lo = c.mmio_hi = 0;
    c.eip = 0x1000; vm_cpu_seg_real(&c, VM_CS, 0);
    long steps = 0;
    while (!c.halted && !c.shutdown && steps < 3000000) { uint64_t e0=c.eip; int cp=c.cpl; vm_cpu_schritt(&c); steps++; if (getenv("TR") && (c.cpl!=cp || c.eip<e0-16 || c.eip>e0+16)) printf("  %llx(cpl%d l64=%d) -> %x:%llx cpl%d exc=%d\n", (unsigned long long)e0, cp, c.l64, c.s[VM_CS].sel, (unsigned long long)c.eip, c.cpl, c.exc_vec); }
    printf("steps=%ld halted=%d shutdown=%d rip=%llx cs=%x cpl=%d exc=%d err=%x l64=%d\n", steps, c.halted, c.shutdown, (unsigned long long)c.eip, c.s[VM_CS].sel, c.cpl, c.exc_vec, c.exc_err, c.l64);
    if (getenv("DUMP")) { for (int i = 0x600; i < 0x600; i += 8) printf("%x: %016llx\n", i, (unsigned long long)R(i)); printf("1000: "); for (int i=0;i<16;i++) printf("%02x ", ram[0x1000+i]); printf("\n"); }
    CK("Long Mode erreicht", R(0xF8), 0x6C6D);
    CK("mov imm64", R(0x00), 0x1122334455667788ull);
    CK("mul lo", R(0x08), 1); CK("mul hi", R(0x10), 0xFFFFFFFFFFFFFFFEull);
    CK("div q", R(0x18), 0x5555555555555555ull); CK("div r", R(0x20), 1);
    CK("idiv q", R(0x28), 0xFFFFFFFFFFFFFFFDull); CK("idiv r", R(0x30), 0xFFFFFFFFFFFFFFFFull);
    CK("r9", R(0x38), 0x20);
    CK("sil", R(0x40), 0xFFFFFFFFFFFFFF5Aull);
    CK("movsxd", R(0x48), 0xFFFFFFFF80000000ull);
    CK("4K-Seite", R(0x50), 0xABCD1234ABCD1234ull); CK("phys 0x300000", R(0x58), 0xABCD1234ABCD1234ull);
    CK("NX-PF err", R(0x60), 0x11); CK("NX-PF cr2", R(0x68), 0x40001000);
    CK("nicht-present PF err", R(0x88), 0); CK("nicht-present cr2", R(0x90), 0x40002000);
    CK("bswap", R(0xE0), 0x8877665544332211ull); CK("popcnt", R(0xE8), 32);
    CK("cmpxchg16b lo", R(0x110), 0xAA); CK("cmpxchg16b hi", R(0x118), 0xBB); CK("cmpxchg16b ZF", R(0x108), 1);
    CK("rip-relativ", R(0x120), 0x0123456789ABCDEFull);
    CK("push/pop/call", R(0x128), 0x2222222222222223ull);
    CK("cmov", R(0x130), 7); CK("shl/shr 64", R(0x138), 2); CK("sar 64", R(0x140), 0xFFFFFFFFFFFFFFFCull);
    CK("xchg r8", R(0x148), 0x99); CK("rep stosq", R(0x158), 0x0102030405060708ull);
    CK("gs-Basis", R(0x160), 0xFFFFFFFFFEEDFACEull); CK("swapgs", R(0x168), 0xFFFFFFFFCAFEBABEull);
    CK("syscall rcx (user+4)", R(0xB0) - 0x1000 > 0 && R(0xB0) < 0x2000, 1); 
    CK("syscall r11 (IF)", R(0xB8) & 0x202, 0x202); CK("syscall Marker", R(0xC0), 0x5C5C);
    CK("rax nach sysret", R(0xC8), 0x1111); CK("Ring3 lief", R(0xD0), 0x3333);
    CK("int 0x80 CS", R(0x70), 0x33); CK("int 0x80 user rsp", R(0x78), 0x7800); CK("int 0x80 Marker", R(0x80), 0x8080);
    CK("nach iretq", R(0xD8), 0x4444);
    CK("#GP errcode", R(0xA0), 0); CK("#GP Marker", R(0xA8), 0xFFFFFFFFD0D0D0D0ull);
    return fails;
}
