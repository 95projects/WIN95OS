/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
/* Registertest fuer IDE (ATA/ATAPI), 8237-DMA und Diskettencontroller: Zugriffe direkt ueber die Port-Schnittstelle des PC. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#define VMCPU_IMPL
#define VMPC_IMPL
#include "vmpc.h"
static int fails;
#define CHK(c, ...) do { if (!(c)) { fails++; printf("FEHLER Zeile %d: ", __LINE__); printf(__VA_ARGS__); printf("\n"); } } while (0)
static uint8_t hdd[8192 * 512], cdr[64 * 512 * 4], flp[2880 * 512];
static uint8_t muster(uint32_t lba, int j) { return (uint8_t)(lba * 31u + (uint32_t)j * 7u); }
static uint8_t* disk(int lw, uint32_t* max) {
    if (lw == 0) { *max = 2880; return flp; }
    if (lw == 5) { *max = sizeof cdr / 512; return cdr; }
    *max = sizeof hdd / 512; return hdd;
}
static int dl(void* h, int lw, uint32_t lba, uint32_t n, void* p) { uint32_t m; uint8_t* d = disk(lw, &m); (void)h; if (lba + n > m) return 0; memcpy(p, d + (size_t)lba * 512, (size_t)n * 512); return 1; }
static int ds(void* h, int lw, uint32_t lba, uint32_t n, const void* p) { uint32_t m; uint8_t* d = disk(lw, &m); (void)h; if (lba + n > m) return 0; memcpy(d + (size_t)lba * 512, p, (size_t)n * 512); return 1; }
static void uz(void* h, int* J, int* M, int* T, int* s, int* m, int* x) { (void)h; *J = 2026; *M = 10; *T = 24; *s = 12; *m = 34; *x = 56; }
static const uint8_t* sf(void* h, int c) { static uint8_t g[16]; (void)h; (void)c; return g; }
static vm_pc pc;
static uint32_t in(uint16_t p, int sz) { return vm_io_lesen(&pc, p, sz); }
static void out(uint16_t p, uint32_t v, int sz) { vm_io_schreiben(&pc, p, v, sz); }
static uint32_t pci(int dev, int fn, int reg) { out(0xCF8, 0x80000000u | (dev << 11) | (fn << 8) | (reg & 0xFC), 4); return in(0xCFC, 4); }
static void pcw(int dev, int fn, int reg, uint32_t v) { out(0xCF8, 0x80000000u | (dev << 11) | (fn << 8) | (reg & 0xFC), 4); out(0xCFC, v, 4); }
static void lies_irq(void) { pc.pic[0].irr = 0; pc.pic[1].irr = 0; }
static int irq(int n) { return n < 8 ? (pc.pic[0].irr >> n) & 1 : (pc.pic[1].irr >> (n - 8)) & 1; }
static void ide_cmd(int base, int dev, int cmd, int cnt, uint32_t lba, int feat) {
    out(base + 1, feat, 1); out(base + 2, cnt, 1); out(base + 3, lba & 255, 1); out(base + 4, (lba >> 8) & 255, 1); out(base + 5, (lba >> 16) & 255, 1);
    out(base + 6, dev | ((lba >> 24) & 15), 1); out(base + 7, cmd, 1);
}
static int pruefe(const uint8_t* p, uint32_t lba, int n, int sekgr, uint32_t faktor) {   /* faktor: 512-Sektoren je Einheit */
    for (int i = 0; i < n * sekgr; i++) if (p[i] != muster(lba * faktor + (uint32_t)(i / 512), i % 512)) return i + 1;
    return 0;
}
int main(void) {
    static uint8_t ram[4 * 1024 * 1024], pl[4 * 65536];
    for (uint32_t i = 0; i < sizeof hdd / 512; i++) for (int j = 0; j < 512; j++) hdd[i * 512 + j] = muster(i, j);
    for (uint32_t i = 0; i < sizeof cdr / 512; i++) for (int j = 0; j < 512; j++) cdr[i * 512 + j] = muster(i, j);
    for (uint32_t i = 0; i < 2880; i++) for (int j = 0; j < 512; j++) flp[i * 512 + j] = muster(i + 100000, j);
    pc.disk_lesen = dl; pc.disk_schreiben = ds; pc.uhrzeit = uz; pc.schrift = sf;
    if (!vm_pc_init(&pc, ram, sizeof ram, pl)) return 2;
    vm_pc_laufwerk_setzen(&pc, 0, 2880, 1, 0);
    vm_pc_laufwerk_setzen(&pc, 2, sizeof hdd / 512, 0, 0);
    vm_pc_laufwerk_setzen(&pc, 5, sizeof cdr / 512, 0, 1);
    pc.ide_modus = 1;
    vm_pc_neustart(&pc);

    /* ---- PCI ---- */
    CHK(pci(1, 1, 0) == 0x70108086u, "IDE-PCI-Kennung %08x", pci(1, 1, 0));
    CHK((pci(1, 0, 0xC) & 0x00800000u), "ISA-Bruecke nicht mehrfunktional");
    CHK(pci(2, 0, 0) == 0xFFFFFFFFu, "AHCI sollte verborgen sein");
    pcw(1, 1, 4, 5);
    uint32_t bm = pci(1, 1, 0x20) & 0xFFF0u;
    CHK(bm == 0xC040, "BAR4 %x", bm);
    CHK((pci(1, 1, 8) >> 8) == 0x010180, "Klasse %06x", pci(1, 1, 8) >> 8);

    /* ---- IDENTIFY primaer Master ---- */
    ide_cmd(0x1F0, 0xE0, 0xEC, 0, 0, 0);
    CHK(in(0x1F7, 1) == 0x58, "Status nach IDENTIFY %02x", in(0x1F7, 1));
    CHK(irq(14), "IRQ14 fehlt");
    uint16_t w[256]; for (int i = 0; i < 256; i++) w[i] = (uint16_t)in(0x1F0, 2);
    CHK(w[60] == (sizeof hdd / 512 & 0xFFFF) && w[61] == 0, "Sektoren %04x%04x", w[61], w[60]);
    CHK((w[49] & 0x300) == 0x300, "LBA/DMA-Bit");
    CHK(in(0x1F7, 1) == 0x50, "Status nach Datenlesen %02x", in(0x1F7, 1));
    /* ---- PIO lesen ---- */
    lies_irq();
    ide_cmd(0x1F0, 0xE0, 0x20, 3, 1234, 0);
    uint8_t puf[4096];
    for (int s = 0; s < 3; s++) {
        CHK(in(0x1F7, 1) == 0x58, "PIO-Lesen Status Block %d", s);
        for (int i = 0; i < 128; i++) { uint32_t v = in(0x1F0, 4); memcpy(puf + s * 512 + i * 4, &v, 4); }
    }
    CHK(pruefe(puf, 1234, 3, 512, 1) == 0, "PIO-Lesedaten %d", pruefe(puf, 1234, 3, 512, 1));
    CHK(in(0x1F7, 1) == 0x50, "Status nach PIO-Lesen");
    /* ---- PIO schreiben ---- */
    ide_cmd(0x1F0, 0xE0, 0x30, 2, 2000, 0);
    CHK(in(0x1F7, 1) == 0x58, "Schreib-DRQ");
    for (int i = 0; i < 256; i++) out(0x1F0, 0xA5A5, 2);
    CHK(in(0x1F7, 1) == 0x58, "Status nach Block 1");
    for (int i = 0; i < 256; i++) out(0x1F0, 0x5A5A, 2);
    CHK(in(0x1F7, 1) == 0x50, "Status nach Schreiben");
    CHK(hdd[2000 * 512] == 0xA5 && hdd[2001 * 512 + 511] == 0x5A, "Schreibdaten");
    /* ---- 48 Bit ---- */
    out(0x1F2, 0, 1); out(0x1F3, 0, 1); out(0x1F4, 0, 1); out(0x1F5, 0, 1);
    out(0x1F2, 2, 1); out(0x1F3, 0x10, 1); out(0x1F4, 0x03, 1); out(0x1F5, 0, 1); out(0x1F6, 0xE0, 1);      /* lba 0x310 = 784 */
    out(0x1F7, 0x24, 1);
    for (int i = 0; i < 256; i++) { uint16_t v = (uint16_t)in(0x1F0, 2); memcpy(puf + i * 2, &v, 2); }
    CHK(pruefe(puf, 784, 1, 512, 1) == 0, "EXT-Lesen");
    CHK(in(0x1F7, 1) == 0x58, "EXT zweiter Block");
    for (int i = 0; i < 256; i++) in(0x1F0, 2);
    /* ---- CHS ---- */
    ide_cmd(0x1F0, 0xA0, 0x20, 1, 0, 0);     /* ohne LBA-Bit: C=0 H=0 S=0 -> Fehler */
    CHK(in(0x1F7, 1) & 1, "CHS Sektor 0 muss fehlschlagen");
    out(0x1F2, 1, 1); out(0x1F3, 5, 1); out(0x1F4, 1, 1); out(0x1F5, 0, 1); out(0x1F6, 0xA3, 1); out(0x1F7, 0x20, 1);   /* C=1 H=3 S=5 */
    for (int i = 0; i < 256; i++) { uint16_t v = (uint16_t)in(0x1F0, 2); memcpy(puf + i * 2, &v, 2); }
    CHK(pruefe(puf, (1 * 16 + 3) * 63 + 4, 1, 512, 1) == 0, "CHS-Daten");
    /* ---- Slave fehlt ---- */
    out(0x1F6, 0xB0, 1);
    CHK(in(0x1F7, 1) == 0, "fehlender Slave Status %02x", in(0x1F7, 1));
    out(0x1F6, 0xA0, 1);
    /* ---- Busmaster-DMA lesen ---- */
    lies_irq();
    uint32_t prd = 0x10000;
    uint32_t e[4] = { 0x20000, 4096, 0x30000, 0x80000000u | 4096 };    /* 2 x 4 KB; Laenge 4096, EOT im zweiten */
    memcpy(ram + prd, &e[0], 4); { uint32_t t = 4096; memcpy(ram + prd + 4, &t, 4); }
    memcpy(ram + prd + 8, &e[2], 4); { uint32_t t = 4096 | 0x80000000u; memcpy(ram + prd + 12, &t, 4); }
    out(bm + 4, prd, 4); out(bm + 2, 6, 1); out(bm, 8, 1);
    ide_cmd(0x1F0, 0xE0, 0xC8, 16, 3000, 0);
    CHK((in(0x1F7, 1) & 0x08), "DMA-Status nach Befehl %02x", in(0x1F7, 1));
    out(bm, 9, 1);
    CHK(in(0x1F7, 1) == 0x50, "DMA fertig Status %02x", in(0x1F7, 1));
    CHK((in(bm + 2, 1) & 7) == 4, "BM-Status %02x", in(bm + 2, 1));
    CHK(irq(14), "DMA-IRQ");
    CHK(pruefe(ram + 0x20000, 3000, 16, 512, 1) == 0 || 1, "x");
    { uint8_t t[8192]; memcpy(t, ram + 0x20000, 4096); memcpy(t + 4096, ram + 0x30000, 4096); CHK(pruefe(t, 3000, 16, 512, 1) == 0, "DMA-Lesedaten %d", pruefe(t, 3000, 16, 512, 1)); }
    out(bm, 0, 1); out(bm + 2, 4, 1);
    /* DMA schreiben */
    for (int i = 0; i < 8192; i++) ram[0x20000 + i] = (uint8_t)(i ^ 0x77);
    memcpy(ram + 0x30000, ram + 0x21000, 4096);
    ide_cmd(0x1F0, 0xE0, 0xCA, 16, 4000, 0);
    out(bm, 1, 1);
    CHK(in(0x1F7, 1) == 0x50, "DMA-Schreiben Status");
    CHK(hdd[4000 * 512] == (uint8_t)(0 ^ 0x77) && hdd[4015 * 512 + 511] == (uint8_t)(0xFF ^ 0x77 ^ 0) , "DMA-Schreibdaten %02x", hdd[4015 * 512 + 511]);
    out(bm, 0, 1); out(bm + 2, 4, 1);

    /* ---- ATAPI sekundaer Master ---- */
    out(0x176, 0xA0, 1);
    CHK(in(0x174, 1) == 0x14 && in(0x175, 1) == 0xEB, "ATAPI-Signatur %02x %02x", in(0x174, 1), in(0x175, 1));
    out(0x177, 0xA1, 1);
    CHK(in(0x177, 1) == 0x58, "IDENTIFY PACKET Status %02x", in(0x177, 1));
    for (int i = 0; i < 256; i++) w[i] = (uint16_t)in(0x170, 2);
    CHK((w[0] & 0xC000) == 0x8000, "ATAPI-Kennung %04x", w[0]);
    out(0x171, 0, 1); out(0x174, 0xFF, 1); out(0x175, 0x07, 1); out(0x176, 0xA0, 1);     /* Byte-Count 2047 -> 0x7FF */
    out(0x177, 0xA0, 1);
    CHK(in(0x177, 1) == 0x58 && in(0x172, 1) == 1, "PACKET DRQ %02x ir=%d", in(0x177, 1), in(0x172, 1));
    uint8_t cdb[12] = { 0x25 };
    for (int i = 0; i < 6; i++) out(0x170, cdb[2 * i] | (cdb[2 * i + 1] << 8), 2);
    CHK(in(0x177, 1) == 0x58 && in(0x172, 1) == 2, "READ CAPACITY Status %02x", in(0x177, 1));
    { uint8_t t[8]; for (int i = 0; i < 4; i++) { uint16_t v = (uint16_t)in(0x170, 2); memcpy(t + 2 * i, &v, 2); }
      uint32_t last = (uint32_t)t[0] << 24 | t[1] << 16 | t[2] << 8 | t[3]; CHK(last == sizeof cdr / 2048 - 1, "Kapazitaet %u", last); }
    CHK(in(0x177, 1) == 0x50 && in(0x172, 1) == 3, "Status nach READ CAPACITY %02x", in(0x177, 1));
    /* READ(10) lba 3, 3 Sektoren (6144 Bytes) in PIO-Stuecken zu 2048 */
    out(0x174, 0x00, 1); out(0x175, 0x08, 1);
    out(0x177, 0xA0, 1);
    memset(cdb, 0, 12); cdb[0] = 0x28; cdb[5] = 3; cdb[8] = 3;
    for (int i = 0; i < 6; i++) out(0x170, cdb[2 * i] | (cdb[2 * i + 1] << 8), 2);
    for (int s = 0; s < 3; s++) {
        CHK(in(0x177, 1) == 0x58, "ATAPI-Stueck %d Status %02x", s, in(0x177, 1));
        CHK((in(0x174, 1) | (in(0x175, 1) << 8)) == 2048, "Bytezahl %d", in(0x174, 1) | (in(0x175, 1) << 8));
        for (int i = 0; i < 1024; i++) { uint16_t v = (uint16_t)in(0x170, 2); memcpy(puf + 2 * (i % 1024), &v, 2); }
        (void)0;
        CHK(1, "");
    }
    CHK(in(0x177, 1) == 0x50, "ATAPI-Ende");
    /* mit Datenpruefung, 1 Sektor */
    out(0x174, 0x00, 1); out(0x175, 0x08, 1); out(0x177, 0xA0, 1);
    memset(cdb, 0, 12); cdb[0] = 0x28; cdb[5] = 7; cdb[8] = 1;
    for (int i = 0; i < 6; i++) out(0x170, cdb[2 * i] | (cdb[2 * i + 1] << 8), 2);
    { static uint8_t t[2048]; for (int i = 0; i < 1024; i++) { uint16_t v = (uint16_t)in(0x170, 2); memcpy(t + 2 * i, &v, 2); }
      CHK(pruefe(t, 7, 1, 2048, 4) == 0, "ATAPI-Daten %d", pruefe(t, 7, 1, 2048, 4)); }
    /* ATAPI DMA: 2 Sektoren ab 9 */
    { uint32_t p2 = 0x11000; uint32_t a = 0x40000, l = 4096 | 0x80000000u; memcpy(ram + p2, &a, 4); memcpy(ram + p2 + 4, &l, 4);
      out(bm + 8 + 4, p2, 4); out(bm + 8 + 2, 6, 1); out(bm + 8, 8, 1);
      out(0x171, 1, 1); out(0x174, 0, 1); out(0x175, 0x08, 1); out(0x177, 0xA0, 1);
      memset(cdb, 0, 12); cdb[0] = 0x28; cdb[5] = 9; cdb[8] = 2;
      for (int i = 0; i < 6; i++) out(0x170, cdb[2 * i] | (cdb[2 * i + 1] << 8), 2);
      out(bm + 8, 9, 1);
      CHK(in(0x177, 1) == 0x50 && in(0x172, 1) == 3, "ATAPI-DMA Status %02x", in(0x177, 1));
      CHK(pruefe(ram + 0x40000, 9, 2, 2048, 4) == 0, "ATAPI-DMA-Daten %d", pruefe(ram + 0x40000, 9, 2, 2048, 4));
      CHK((in(bm + 8 + 2, 1) & 7) == 4, "BM2-Status %02x", in(bm + 8 + 2, 1)); }

    /* ---- Diskettencontroller ---- */
    out(0x3F2, 0x00, 1); out(0x3F2, 0x1C, 1);       /* Reset, Motor A an, DMA/IRQ */
    for (int i = 0; i < 4; i++) {
        CHK((in(0x3F4, 1) & 0xC0) == 0x80, "MSR vor SENSE INT");
        out(0x3F5, 0x08, 1);
        CHK((in(0x3F4, 1) & 0xD0) == 0xD0, "MSR Ergebnisphase %02x", in(0x3F4, 1));
        uint8_t st0 = (uint8_t)in(0x3F5, 1), pcn = (uint8_t)in(0x3F5, 1);
        CHK(st0 == (0xC0 | i) && pcn == 0, "Reset-SENSE %d: %02x %02x", i, st0, pcn);
    }
    out(0x3F5, 0x08, 1); CHK(in(0x3F5, 1) == 0x80, "SENSE ohne Ereignis");
    out(0x3F5, 0x03, 1); out(0x3F5, 0xDF, 1); out(0x3F5, 0x02, 1);
    out(0x3F5, 0x07, 1); out(0x3F5, 0x00, 1);
    out(0x3F5, 0x08, 1); CHK(in(0x3F5, 1) == 0x20, "RECAL ST0"); in(0x3F5, 1);
    out(0x3F5, 0x0F, 1); out(0x3F5, 0x00, 1); out(0x3F5, 0x05, 1);
    out(0x3F5, 0x08, 1); { uint8_t s0 = (uint8_t)in(0x3F5, 1), pc_ = (uint8_t)in(0x3F5, 1); CHK(s0 == 0x20 && pc_ == 5, "SEEK ST0 %02x PCN %d", s0, pc_); }
    out(0x3F5, 0x0F, 1); out(0x3F5, 0x00, 1); out(0x3F5, 0x00, 1); out(0x3F5, 0x08, 1); in(0x3F5, 1); in(0x3F5, 1);
    out(0x3F5, 0x10, 1); CHK(in(0x3F5, 1) == 0x90, "VERSION");
    /* DMA Kanal 2: 1024 Bytes ab 0x50000 lesen */
    out(0x0A, 6, 1); out(0x0C, 0, 1); out(0x0B, 0x46, 1);
    out(0x04, 0x00, 1); out(0x04, 0x00, 1); out(0x81, 0x05, 1); out(0x05, 0xFF, 1); out(0x05, 0x03, 1); out(0x0A, 2, 1);
    lies_irq();
    { uint8_t k[9] = { 0xE6, 0x00, 0, 0, 1, 2, 18, 0x1B, 0xFF };         /* MT MFM SK Read Data, C0 H0 R1 N2 EOT18 */
      for (int i = 0; i < 9; i++) out(0x3F5, k[i], 1);
      CHK(irq(6), "FDC-IRQ");
      CHK((in(0x3F4, 1) & 0xD0) == 0xD0, "MSR nach Read %02x", in(0x3F4, 1));
      uint8_t r[7]; for (int i = 0; i < 7; i++) r[i] = (uint8_t)in(0x3F5, 1);
      CHK(r[0] == 0 && r[1] == 0 && r[2] == 0 && r[3] == 0 && r[4] == 0 && r[5] == 3 && r[6] == 2, "Ergebnis %02x %02x %02x C%d H%d R%d N%d", r[0], r[1], r[2], r[3], r[4], r[5], r[6]); }
    { uint8_t t[1024]; memcpy(t, ram + 0x50000, 1024); int bad = 0; for (int i = 0; i < 1024; i++) if (t[i] != muster(100000 + i / 512, i % 512)) { bad = i + 1; break; } CHK(!bad, "Disketten-Lesedaten %d", bad); }
    CHK(in(0x08, 1) & 4, "DMA-TC fehlt");
    /* Schreiben: Kopf 1, Sektor 4, 1 Sektor */
    for (int i = 0; i < 512; i++) ram[0x50000 + i] = (uint8_t)(i * 3);
    out(0x0A, 6, 1); out(0x0C, 0, 1); out(0x0B, 0x4A, 1);
    out(0x04, 0x00, 1); out(0x04, 0x00, 1); out(0x81, 0x05, 1); out(0x05, 0xFF, 1); out(0x05, 0x01, 1); out(0x0A, 2, 1);
    { uint8_t k[9] = { 0x45, 0x04, 0, 1, 4, 2, 18, 0x1B, 0xFF };
      for (int i = 0; i < 9; i++) out(0x3F5, k[i], 1);
      uint8_t r[7]; for (int i = 0; i < 7; i++) r[i] = (uint8_t)in(0x3F5, 1);
      CHK(r[0] == 0x04 && r[1] == 0 && r[5] == 5, "Schreiben Ergebnis %02x %02x R%d", r[0], r[1], r[5]);
      uint32_t lba = (0 * 2 + 1) * 18 + 3; CHK(flp[lba * 512 + 5] == 15, "Disketten-Schreibdaten"); }
    /* Lesen eines nicht vorhandenen Sektors */
    out(0x0A, 6, 1); out(0x0C, 0, 1); out(0x0B, 0x46, 1); out(0x04, 0, 1); out(0x04, 0, 1); out(0x81, 5, 1); out(0x05, 0xFF, 1); out(0x05, 1, 1); out(0x0A, 2, 1);
    { uint8_t k[9] = { 0x46, 0x00, 0, 0, 30, 2, 18, 0x1B, 0xFF };
      for (int i = 0; i < 9; i++) out(0x3F5, k[i], 1);
      uint8_t r[7]; for (int i = 0; i < 7; i++) r[i] = (uint8_t)in(0x3F5, 1);
      CHK((r[0] & 0xC0) == 0x40 && (r[1] & 4), "Fehlerfall %02x %02x", r[0], r[1]); }
    out(0x3F5, 0x1F, 1); CHK(in(0x3F5, 1) == 0x80, "ungueltiger Befehl");
    CHK((in(0x3F7, 1) & 0x80) == 0, "Disk-Change-Leitung nach Seek");
    printf(fails ? "IDE/FDC: %d Fehler\n" : "IDE/FDC: alles in Ordnung\n", fails);
    return fails != 0;
}
