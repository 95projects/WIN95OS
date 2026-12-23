/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
/* Test der Soundkarte mit echtem Gast-Code am Host.
 *   nasm -f bin tools/vmpc_snd_boot.asm -o /tmp/snd_boot.bin
 *   gcc -O1 -w -Iuserlib tools/vmpc_snd_vmtest.c -o /tmp/vmpc_snd_vmtest -lm && /tmp/vmpc_snd_vmtest /tmp/snd_boot.bin */
#include <stdio.h>
#include <string.h>
#include <stdlib.h>
#include <math.h>
#define VMCPU_IMPL
#define VMPC_IMPL
#include "vmpc.h"
static uint8_t img[1440 * 1024];
static int dl(void* h, int lw, uint32_t lba, uint32_t n, void* p) { if ((lba + n) * 512 > sizeof img) return 0; memcpy(p, img + lba * 512, n * 512); return 1; }
static int ds(void* h, int lw, uint32_t lba, uint32_t n, const void* p) { return 1; }
static void uz(void* h, int* J, int* M, int* T, int* s, int* m, int* x) { *J = 2026; *M = 10; *T = 29; *s = 12; *m = 0; *x = 0; }
static const uint8_t* sf(void* h, int c) { static uint8_t g[16]; return g; }
static uint16_t W(uint8_t* ram, uint32_t a) { return (uint16_t)(ram[a] | (ram[a + 1] << 8)); }
static int fehler;
#define PRUEFE(b, t) do { if (!(b)) { printf("FEHLER: %s\n", t); fehler++; } else printf("ok: %s\n", t); } while (0)
int main(int argc, char** argv) {
    FILE* f = fopen(argv[1], "rb"); if (!f) return 2; fread(img, 1, 512, f); fclose(f);
    static uint8_t ram[2 * 1024 * 1024], pl[4 * 65536]; static vm_pc pc;
    pc.disk_lesen = dl; pc.disk_schreiben = ds; pc.uhrzeit = uz; pc.schrift = sf;
    if (!vm_pc_init(&pc, ram, sizeof ram, pl)) return 2;
    vm_pc_laufwerk_setzen(&pc, 0, 2880, 1, 0);
    vm_pc_neustart(&pc);
    for (int i = 0; i < 400 && W(ram, 0x70C) != 1; i++) vm_pc_laufen(&pc, 50000);
    for (int i = 0; i < 60; i++) vm_pc_laufen(&pc, 50000);       /* Ton ausklingen/laufen lassen */
    printf("IRQs=%u Reset=%02X Version=%u.%02u OPL=%02X/%02X fertig=%u Rahmen=%d\n", W(ram,0x700), W(ram,0x702), ram[0x704], ram[0x706], W(ram,0x708), W(ram,0x70A), W(ram,0x70C), vm_snd_bereit());
    PRUEFE(W(ram, 0x702) == 0xAA, "Gast: DSP-Reset liefert 0xAA");
    PRUEFE(ram[0x704] == 4 && ram[0x706] == 5, "Gast: DSP-Version 4.05");
    PRUEFE(W(ram, 0x700) >= 3, "Gast: IRQ 5 kommt an (>= 3 Bloecke)");
    PRUEFE(W(ram, 0x708) == 0 && W(ram, 0x70A) == 0xC0, "Gast: AdLib-Erkennung (00 / C0)");
    PRUEFE(W(ram, 0x70C) == 1, "Gast: Programm lief durch");
    static int16_t b[VM_SND_RING * 2]; int n = vm_snd_holen(b, VM_SND_RING);
    int sp = 0, nd = 0; for (int i = 0; i < n; i++) { if (abs(b[i * 2]) > sp) sp = abs(b[i * 2]); }
    PRUEFE(n > 1000 && sp > 1000, "Ausgabe enthaelt Ton");
    /* Rechteck aus dem DMA-Puffer: Periode 16 Bytes bei 22050 Hz */
    int zc = 0; for (int i = 1; i < n; i++) if (b[(i - 1) * 2] < -100 && b[i * 2] > 100) zc++;
    printf("Rahmen=%d Spitze=%d Anstiege=%d\n", n, sp, zc);
    return fehler ? 1 : 0;
}
