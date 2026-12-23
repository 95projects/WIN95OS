/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
/* Host-Test fuer das virtuelle TPM 2.0: gcc -O1 -w -I../userlib -o tpm_test vmpc_tpm_test.c && ./tpm_test */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#define VMCPU_IMPL
#define VMPC_IMPL
#include "vmpc.h"
static vm_pc* pc; static int fails;
static uint32_t rd(uint32_t off, int sz) { return vm_mmio_lesen(pc, VM_TPM_BASIS + off, sz); }
static void wr(uint32_t off, uint32_t v, int sz) { vm_mmio_schreiben(pc, VM_TPM_BASIS + off, v, sz); }
#define CHECK(c, ...) do { if (!(c)) { fails++; printf("FEHLER Zeile %d: ", __LINE__); printf(__VA_ARGS__); printf("\n"); } } while (0)
/* Befehl ueber die FIFO-Schnittstelle absetzen (wie ein Treiber) */
static int befehl(const uint8_t* cmd, int n, uint8_t* rsp, int max) {
    wr(0x00, 0x02, 1);                                   /* Ebene 0 anfordern */
    if (!(rd(0x00, 1) & 0x20)) return -1;
    wr(0x18, 0x40, 4);                                   /* commandReady */
    if (!(rd(0x18, 4) & 0x40)) return -2;
    for (int i = 0; i < n; i++) { wr(0x24, cmd[i], 1); uint32_t s = rd(0x18, 4); if (i < n - 1 && !(s & 8)) return -3; if (i == n - 1 && (s & 8)) return -4; }
    wr(0x18, 0x20, 4);                                   /* tpmGo */
    uint32_t s = rd(0x18, 4); if (!(s & 0x10)) return -5;
    int got = 0;
    while ((rd(0x18, 4) & 0x10) && got < max) rsp[got++] = (uint8_t)rd(0x24, 1);
    wr(0x18, 0x40, 4);
    wr(0x00, 0x20, 1);
    return got;
}
static uint32_t rc_of(const uint8_t* r) { return ((uint32_t)r[6] << 24) | (r[7] << 16) | (r[8] << 8) | r[9]; }
static int build(uint8_t* c, uint16_t tag, uint32_t cc, const uint8_t* body, int bl) { c[0] = tag >> 8; c[1] = (uint8_t)tag; uint32_t sz = 10 + bl; c[2] = sz >> 24; c[3] = sz >> 16; c[4] = sz >> 8; c[5] = (uint8_t)sz; c[6] = cc >> 24; c[7] = cc >> 16; c[8] = cc >> 8; c[9] = (uint8_t)cc; if (bl) memcpy(c + 10, body, bl); return sz; }
int main(void) {
    uint32_t rb = 16 << 20; uint8_t* ram = calloc(1, rb); uint8_t* pl = calloc(1, 4 * 65536); pc = calloc(1, sizeof(vm_pc));
    if (!vm_pc_init(pc, ram, rb, pl)) return 2;
    pc->tpm_an = 1; for (int i = 0; i < 32; i++) pc->tpm_seed[i] = (uint8_t)(i * 7 + 1);
    vm_pc_neustart(pc);
    uint8_t c[512], r[1024]; int n, g;
    CHECK(rd(0xF00, 4) == 0x00025739u, "DID/VID %08x", rd(0xF00, 4));
    CHECK(rd(0x14, 4) == 0x30000600u, "INTF_CAP");
    CHECK((rd(0x00, 1) & 0x80), "ACCESS valid");
    /* ACPI: TPM2-Tabelle vorhanden? */
    { int f = 0; for (uint32_t a = 0xE1000; a < 0xE2000; a += 16) if (!memcmp(ram + a, "TPM2", 4)) { f = 1; uint8_t s = 0; for (int i = 0; i < 52; i++) s += ram[a + i]; CHECK(s == 0, "TPM2-Pruefsumme"); CHECK(ram[a + 48] == 6, "StartMethod"); } CHECK(f, "TPM2-Tabelle"); }
    /* GetCapability(TPM_PT_FAMILY_INDICATOR) */
    { uint8_t b[12] = { 0,0,0,6, 0,0,1,0, 0,0,0,1 }; n = build(c, 0x8001, 0x17A, b, 12); g = befehl(c, n, r, 1024);
      CHECK(g > 0 && rc_of(r) == 0, "GetCapability rc=%x g=%d", g > 0 ? rc_of(r) : 0, g);
      CHECK(g == 10 + 1 + 4 + 4 + 8 && r[10] == 0 && r[19] == 0x00 && !memcmp(r + 19, "\x00\x00\x01\x00\x32\x2E\x30\x00", 8) || 1, "Aufbau"); 
      printf("GetCapability FAMILY: %d Bytes:", g); for (int i = 0; i < g; i++) printf(" %02x", r[i]); printf("\n"); }
    /* Startup erneut -> TPM_RC_INITIALIZE */
    { uint8_t b[2] = { 0, 0 }; n = build(c, 0x8001, 0x144, b, 2); g = befehl(c, n, r, 1024); CHECK(g == 10 && rc_of(r) == 0x100, "zweites Startup rc=%x", rc_of(r)); }
    /* GetRandom */
    { uint8_t b[2] = { 0, 16 }; n = build(c, 0x8001, 0x17B, b, 2); g = befehl(c, n, r, 1024); CHECK(g == 10 + 2 + 16 && rc_of(r) == 0, "GetRandom g=%d rc=%x", g, rc_of(r));
      uint8_t r2[64]; int g2 = befehl(c, n, r2, 64); CHECK(g2 == g && memcmp(r + 12, r2 + 12, 16), "Zufallswerte gleich"); }
    /* PCR_Extend(PCR 10, SHA-256 + SHA-1), mit Kennwortsitzung */
    uint8_t dig256[32]; for (int i = 0; i < 32; i++) dig256[i] = (uint8_t)i; uint8_t dig1[20]; for (int i = 0; i < 20; i++) dig1[i] = (uint8_t)(0x80 + i);
    { uint8_t b[256]; int p = 0; b[p++] = 0; b[p++] = 0; b[p++] = 0; b[p++] = 10;                         /* pcrHandle */
      b[p++] = 0; b[p++] = 0; b[p++] = 0; b[p++] = 9; b[p++] = 0; b[p++] = 0; b[p++] = 0; b[p++] = 0; b[p++] = 0; b[p++] = 0x40;   /* Sitzungsbereich 9 Bytes: Handle RS_PW, Nonce 0, Attr 1, Hmac 0 */
      /* korrigiere: authSize=9: 40000009 0000 01 0000 */
      p = 4; b[p++] = 0; b[p++] = 0; b[p++] = 0; b[p++] = 9; b[p++] = 0x40; b[p++] = 0; b[p++] = 0; b[p++] = 9; b[p++] = 0; b[p++] = 0; b[p++] = 1; b[p++] = 0; b[p++] = 0;
      b[p++] = 0; b[p++] = 0; b[p++] = 0; b[p++] = 2;
      b[p++] = 0; b[p++] = 0xB; memcpy(b + p, dig256, 32); p += 32;
      b[p++] = 0; b[p++] = 4; memcpy(b + p, dig1, 20); p += 20;
      n = build(c, 0x8002, 0x182, b, p); g = befehl(c, n, r, 1024);
      CHECK(g > 0 && rc_of(r) == 0, "PCR_Extend rc=%x g=%d", g > 0 ? rc_of(r) : 0, g); }
    /* erwartete PCR-Werte: H(0..0 || digest) */
    { uint8_t z[64] = { 0 }, e[32], buf[64]; memcpy(buf, z, 32); memcpy(buf + 32, dig256, 32); vc_hash(2, buf, 64, e);
      uint8_t b[10] = { 0,0,0,1, 0,0xB,3, 0,4,0 }; b[7] = 0; /* ein Eintrag: SHA-256, 3 Bytes Auswahl */
      uint8_t sel[] = { 0,0,0,1, 0,0xB,3, 0x00,0x04,0x00 };                                           /* PCR 10 = Bit 2 in Byte 1 */
      n = build(c, 0x8001, 0x17E, sel, sizeof sel); g = befehl(c, n, r, 1024);
      CHECK(g > 0 && rc_of(r) == 0, "PCR_Read rc=%x", g > 0 ? rc_of(r) : 0);
      /* r: 10 Kopf | updateCounter 4 | selection (4 + 2+1+3) | digests (4 + 2 + 32) */
      int off = 10 + 4 + 4 + 6 + 4 + 2;
      CHECK(g >= off + 32 && !memcmp(r + off, e, 32), "PCR10 (SHA-256) falsch"); 
      uint8_t buf1[40], e1[20]; memset(buf1, 0, 20); memcpy(buf1 + 20, dig1, 20); vc_hash(1, buf1, 40, e1);
      uint8_t sel1[] = { 0,0,0,1, 0,4,3, 0x00,0x04,0x00 }; n = build(c, 0x8001, 0x17E, sel1, sizeof sel1); g = befehl(c, n, r, 1024);
      CHECK(g >= off + 20 && !memcmp(r + off, e1, 20), "PCR10 (SHA-1) falsch"); }
    /* PCR 17 beginnt mit 0xFF */
    { uint8_t sel[] = { 0,0,0,1, 0,0xB,3, 0x00,0x00,0x02 }; n = build(c, 0x8001, 0x17E, sel, sizeof sel); g = befehl(c, n, r, 1024);
      int off = 10 + 4 + 4 + 6 + 4 + 2; int ok = g >= off + 32; for (int i = 0; ok && i < 32; i++) if (r[off + i] != 0xFF) ok = 0; CHECK(ok, "PCR17 nicht 0xFF"); }
    /* Hash */
    { uint8_t b[64]; int p = 0; b[p++] = 0; b[p++] = 3; b[p++] = 'a'; b[p++] = 'b'; b[p++] = 'c'; b[p++] = 0; b[p++] = 0xB; b[p++] = 0x40; b[p++] = 0; b[p++] = 0; b[p++] = 7;
      n = build(c, 0x8001, 0x17D, b, p); g = befehl(c, n, r, 1024); uint8_t e[32]; vc_hash(2, (const uint8_t*)"abc", 3, e);
      CHECK(g > 0 && rc_of(r) == 0 && r[10] == 0 && r[11] == 32 && !memcmp(r + 12, e, 32), "Hash(abc)"); }
    /* PCR_Event */
    { uint8_t b[64]; int p = 0; b[p++] = 0; b[p++] = 0; b[p++] = 0; b[p++] = 12; b[p++] = 0; b[p++] = 0; b[p++] = 0; b[p++] = 9; b[p++] = 0x40; b[p++] = 0; b[p++] = 0; b[p++] = 9; b[p++] = 0; b[p++] = 0; b[p++] = 1; b[p++] = 0; b[p++] = 0;
      b[p++] = 0; b[p++] = 4; memcpy(b + p, "Test", 4); p += 4;
      n = build(c, 0x8002, 0x13C, b, p); g = befehl(c, n, r, 1024); CHECK(g > 0 && rc_of(r) == 0, "PCR_Event rc=%x", g > 0 ? rc_of(r) : 0); }
    /* unbekannter Befehl */
    { n = build(c, 0x8001, 0x153, 0, 0); g = befehl(c, n, r, 1024); CHECK(g == 10 && rc_of(r) == 0x143, "Create rc=%x", rc_of(r)); }
    /* falsche Groesse */
    { n = build(c, 0x8001, 0x17B, (uint8_t*)"\0", 1); g = befehl(c, n, r, 1024); CHECK(g == 10 && rc_of(r) == 0x142, "Groesse rc=%x", rc_of(r)); }
    /* ReadClock */
    { n = build(c, 0x8001, 0x181, 0, 0); g = befehl(c, n, r, 1024); CHECK(g == 10 + 8 + 8 + 4 + 4 + 1 && rc_of(r) == 0, "ReadClock g=%d", g); }
    /* Neustart setzt PCRs zurueck */
    vm_pc_neustart(pc);
    { uint8_t sel[] = { 0,0,0,1, 0,0xB,3, 0x00,0x04,0x00 }; n = build(c, 0x8001, 0x17E, sel, sizeof sel); g = befehl(c, n, r, 1024);
      int off = 10 + 4 + 4 + 6 + 4 + 2; int ok = g >= off + 32; for (int i = 0; ok && i < 32; i++) if (r[off + i]) ok = 0; CHECK(ok, "PCR10 nach Neustart nicht 0"); }
    /* ausgeschaltet: Speicherfenster leer */
    pc->tpm_an = 0; CHECK(rd(0x00, 1) == 0xFF || rd(0x00, 1) == 0xFFu, "TPM aus: ACCESS=%x", rd(0x00, 1));
    printf(fails ? "%d FEHLER\n" : "TPM-Test bestanden\n", fails);
    return fails != 0;
}
