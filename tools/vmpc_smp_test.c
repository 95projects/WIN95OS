/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
#include <stdio.h>
#include <string.h>
#define VMCPU_IMPL
#define VMPC_IMPL
#include "vmpc.h"
static uint8_t flp[1440 * 1024];
static int dl(void* h, int lw, uint32_t lba, uint32_t n, void* p) { if (lw || (lba + n) * 512 > sizeof flp) return 0; memcpy(p, flp + lba * 512, n * 512); return 1; }
static int ds(void* h, int lw, uint32_t lba, uint32_t n, const void* p) { return 0; }
static void uz(void* h, int* J, int* M, int* T, int* s, int* m, int* x) { *J = 2026; *M = 10; *T = 24; *s = 12; *m = 34; *x = 56; }
static const uint8_t* sf(void* h, int c) { static uint8_t g[16]; return g; }
static uint32_t R(uint8_t* ram, uint32_t a) { uint32_t v; memcpy(&v, ram + a, 4); return v; }
int main(int argc, char** argv) {
    FILE* f = fopen(argv[1], "rb"); fread(flp, 1, 512, f); fclose(f);
    static uint8_t ram[4 << 20], pl[4 * 65536]; static vm_pc pc;
    pc.disk_lesen = dl; pc.disk_schreiben = ds; pc.uhrzeit = uz; pc.schrift = sf;
    vm_pc_init(&pc, ram, sizeof ram, pl);
    pc.smp = argc > 2 ? atoi(argv[2]) : 1;
    vm_pc_laufwerk_setzen(&pc, 0, 2880, 1, 0);
    vm_pc_neustart(&pc);
    long tot = 0;
    for (int i = 0; i < 400 && R(ram, 0x508) != 0xD0D0; i++) tot += vm_pc_laufen(&pc, 50000);
    printf("befehle=%ld ap_zustand=%d ap-flag=%x ipi=%u ende=%x bsp-id=%u ap-id=%u\n", tot, pc.ap_zustand, R(ram, 0x500), R(ram, 0x504), R(ram, 0x508), R(ram, 0x520), R(ram, 0x50C));
    return R(ram, 0x508) != 0xD0D0;
}
