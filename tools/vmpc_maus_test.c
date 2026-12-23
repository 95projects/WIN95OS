/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
/* Test des eingebauten Maustreibers (INT 33h) am Host.
 *   nasm -f bin tools/vmpc_maus_boot.asm -o /tmp/maus_boot.bin
 *   gcc -O1 -w -Iuserlib tools/vmpc_maus_test.c -o /tmp/vmpc_maus_test && /tmp/vmpc_maus_test /tmp/maus_boot.bin */
#include <stdio.h>
#include <string.h>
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
    pc.maus_host_w = 640; pc.maus_host_h = 200;
    for (int i = 0; i < 40; i++) vm_pc_laufen(&pc, 50000);
    PRUEFE(W(ram, 0x600) == 1, "Vektor 33h zeigt nicht auf ein IRET");
    PRUEFE(W(ram, 0x602) == 0xFFFF && W(ram, 0x604) == 3, "Reset: AX=FFFF, BX=3");
    PRUEFE(pc.maus_max_x == 319 && pc.maus_max_y == 199, "Bereich 0..319 x 0..199");
    PRUEFE(pc.maus_sichtbar == 1, "Zeiger sichtbar (01h)");
    /* Wirt bewegt die Maus an die Bildmitte (320, 100) */
    vm_pc_maus_abs(&pc, 100, 50, 0);
    vm_pc_maus_abs(&pc, 320, 100, 0);
    for (int i = 0; i < 20; i++) vm_pc_laufen(&pc, 5000);
    PRUEFE(W(ram, 0x620) >= 1, "Bewegung ruft den Handler");
    PRUEFE(W(ram, 0x622) & 1, "Ereignis-Bit 0 (Bewegung)");
    printf("cnt=%u AX=%04X BX=%04X CX=%u DX=%u SI=%u DI=%u\n", W(ram,0x620), W(ram,0x622), W(ram,0x624), W(ram,0x626), W(ram,0x628), W(ram,0x62A), W(ram,0x62C));
    PRUEFE(W(ram, 0x626) >= 158 && W(ram, 0x626) <= 161, "CX ~160 (320 von 640 auf 0..319 abgebildet)");
    PRUEFE(W(ram, 0x628) >= 98 && W(ram, 0x628) <= 101, "DX ~100");
    PRUEFE(W(ram, 0x614) == 1, "Register des Programms blieben erhalten (SI, DI, BP)");
    int n1 = W(ram, 0x620);
    vm_pc_maus_abs(&pc, 320, 100, 1);                         /* linke Taste druecken */
    for (int i = 0; i < 20; i++) vm_pc_laufen(&pc, 5000);
    PRUEFE(W(ram, 0x620) == n1 + 1, "Tastendruck ruft den Handler genau einmal");
    PRUEFE((W(ram, 0x622) & 2) && (W(ram, 0x624) & 1), "links gedrueckt: AX Bit 1, BX Bit 0");
    vm_pc_maus_abs(&pc, 639, 199, 0);                          /* Ecke, Taste los */
    for (int i = 0; i < 20; i++) vm_pc_laufen(&pc, 5000);
    PRUEFE((W(ram, 0x622) & 4) != 0 || W(ram, 0x620) >= n1 + 2, "losgelassen/Bewegung gemeldet");
    PRUEFE(pc.maus_x == 319 && pc.maus_y == 199, "rechte untere Ecke = 319,199");
    PRUEFE(W(ram, 0x614) == 1, "Register am Ende noch erhalten");
    return fehler ? 1 : 0;
}
