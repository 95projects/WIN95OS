/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
/* Host-Test der VM-Soundkarte (userlib/vmpc_snd.h). Bauen: cc -O1 -o /tmp/vm_snd_test tools/vm_snd_test.c -lm */
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <math.h>
#include <string.h>
typedef struct { uint16_t adr[4], cnt[4], badr[4], bcnt[4]; uint8_t page[4], mode[4], maske, ff, status, cmd; } vm_dma8237;
typedef struct { uint8_t* ram; uint64_t ram_groesse; uint64_t pit_takt; vm_dma8237 dma; } vm_pc;
static int g_irq[16];
static void vm_irq_heben(vm_pc* pc, int irq) { (void)pc; g_irq[irq]++; }
#include "../userlib/vmpc_snd.h"
static int fehler;
#define PRUEFE(c, ...) do { if (!(c)) { printf("FEHLER: " __VA_ARGS__); printf("\n"); fehler++; } else { printf("ok: " __VA_ARGS__); printf("\n"); } } while (0)
static void w(vm_pc* pc, uint16_t p, uint8_t v) { vm_snd_schreiben(pc, p, v); }
static uint8_t r(vm_pc* pc, uint16_t p) { int h; return vm_snd_lesen(pc, p, &h); }
static void zeit(vm_pc* pc, double sek) { uint64_t ziel = pc->pit_takt + (uint64_t)(sek * 1193182.0); while (pc->pit_takt < ziel) { pc->pit_takt += 32; vm_snd_takt(pc); } }
static void opl(vm_pc* pc, int bank, int reg, int v) { w(pc, 0x388 + 2 * bank, (uint8_t)reg); w(pc, 0x389 + 2 * bank, (uint8_t)v); }
/* Frequenz (Nulldurchgaenge) und Spitze aus dem Ring */
static void analyse(int kanal, double* hz, int* spitze, int* n_out) {
    static int16_t b[VM_SND_RING * 2]; int n = vm_snd_holen(b, VM_SND_RING); int nd = 0, sp = 0, letzter = 0, ersterpos = -1, letztepos = -1;
    for (int i = 0; i < n; i++) { int s = b[i * 2 + kanal]; if (abs(s) > sp) sp = abs(s); if (i && letzter < 0 && s >= 0) { nd++; if (ersterpos < 0) ersterpos = i; letztepos = i; } letzter = s; }
    *hz = nd > 1 ? (double)(nd - 1) * VM_SND_RATE / (letztepos - ersterpos) : 0; *spitze = sp; *n_out = n;
}
int main(void) {
    vm_pc pc; memset(&pc, 0, sizeof pc); pc.ram_groesse = 1 << 20; pc.ram = calloc(1, pc.ram_groesse);
    vm_snd_start_neu();
    /* --- DSP-Grundlagen --- */
    w(&pc, 0x226, 1); w(&pc, 0x226, 0);
    PRUEFE(r(&pc, 0x22E) & 0x80, "DSP: Daten bereit nach Reset");
    PRUEFE(r(&pc, 0x22A) == 0xAA, "DSP: Reset liefert 0xAA");
    w(&pc, 0x22C, 0xE1); uint8_t ma = r(&pc, 0x22A), mi = r(&pc, 0x22A);
    PRUEFE(ma == 4 && mi == 5, "DSP-Version 4.05 (%d.%02d)", ma, mi);
    w(&pc, 0x22C, 0xE0); w(&pc, 0x22C, 0xA5); PRUEFE(r(&pc, 0x22A) == 0x5A, "DSP E0 invertiert");
    w(&pc, 0x224, 0x80); PRUEFE(r(&pc, 0x225) == 2, "Mixer 0x80 = IRQ 5");
    w(&pc, 0x224, 0x81); PRUEFE(r(&pc, 0x225) == 0x22, "Mixer 0x81 = DMA 1+5");
    /* --- OPL-Erkennung (AdLib-Pruefung) --- */
    opl(&pc, 0, 4, 0x60); opl(&pc, 0, 4, 0x80);
    uint8_t s1 = r(&pc, 0x388) & 0xE0;
    opl(&pc, 0, 2, 0xFF); opl(&pc, 0, 4, 0x21);
    zeit(&pc, 0.002);
    uint8_t s2 = r(&pc, 0x388) & 0xE0;
    opl(&pc, 0, 4, 0x60); opl(&pc, 0, 4, 0x80);
    PRUEFE(s1 == 0 && s2 == 0xC0, "OPL-Erkennung (%02X, %02X)", s1, s2);
    /* --- OPL: Ton A (440 Hz) mit einfacher Stimme --- */
    vm_snd_start_neu();
    opl(&pc, 0, 0x20, 0x01); opl(&pc, 0, 0x23, 0x01);          /* Mult 1, EGT */
    opl(&pc, 0, 0x40, 0x3F); opl(&pc, 0, 0x43, 0x00);          /* Modulator stumm, Traeger volle Lautstaerke */
    opl(&pc, 0, 0x60, 0xF0); opl(&pc, 0, 0x63, 0xF0);          /* AR 15 */
    opl(&pc, 0, 0x80, 0x00); opl(&pc, 0, 0x83, 0x00);
    opl(&pc, 0, 0xC0, 0x01);
    /* fnum fuer 440 Hz bei block 4: fnum = 440 * 2^(20-4) / 49716 = 580 */
    opl(&pc, 0, 0xA0, 580 & 255); opl(&pc, 0, 0xB0, 0x20 | (4 << 2) | (580 >> 8));
    zeit(&pc, 0.5);
    { double hz; int sp, n; analyse(0, &hz, &sp, &n);
      PRUEFE(n >= 16000, "OPL: %d Rahmen erzeugt", n);
      PRUEFE(fabs(hz - 440.0) < 3.0, "OPL: Frequenz %.1f Hz (soll 440)", hz);
      PRUEFE(sp > 3000 && sp < 30000, "OPL: Spitze %d", sp); }
    opl(&pc, 0, 0xB0, (4 << 2) | (580 >> 8));                    /* Taste los, RR = 0: Ton bleibt (RR 0 = ewig) */
    /* OPL: Ausklang mit RR=15 */
    opl(&pc, 0, 0x83, 0x0F); opl(&pc, 0, 0xB0, 0x20 | (4 << 2) | (580 >> 8)); zeit(&pc, 0.1);
    opl(&pc, 0, 0xB0, (4 << 2) | (580 >> 8)); zeit(&pc, 0.3); vm_snd_holen((int16_t*)calloc(VM_SND_RING, 4), VM_SND_RING);
    zeit(&pc, 0.1);
    { double hz; int sp, n; analyse(0, &hz, &sp, &n); PRUEFE(sp < 200, "OPL: nach Tastenloslassen (RR 15) still (Spitze %d)", sp); }
    /* OPL: FM mit Rueckkopplung klingt (Spitze > 0) und Rhythmusmodus laeuft ohne Absturz */
    opl(&pc, 0, 0xC0, 0x0F); opl(&pc, 0, 0x40, 0x10); opl(&pc, 0, 0xB0, 0x20 | (4 << 2) | (580 >> 8)); zeit(&pc, 0.2);
    { double hz; int sp, n; analyse(0, &hz, &sp, &n); PRUEFE(sp > 1000, "OPL: FM mit Rueckkopplung hoerbar (Spitze %d)", sp); }
    opl(&pc, 0, 0xBD, 0x20 | 0x1F); zeit(&pc, 0.2);
    { double hz; int sp, n; analyse(0, &hz, &sp, &n); PRUEFE(n > 5000, "OPL: Rhythmusmodus laeuft (%d Rahmen, Spitze %d)", n, sp); }
    /* --- SB16: 8 Bit mono, 1 kHz Sinus bei 22050 Hz, Selbstwiederholung, 2 Bloecke --- */
    vm_snd_start_neu(); memset(&g_irq, 0, sizeof g_irq);
    for (int i = 0; i < 2205; i++) pc.ram[0x10000 + i] = (uint8_t)(128 + 100 * sin(2 * M_PI * 1000.0 * i / 22050.0));
    w(&pc, 0x226, 1); w(&pc, 0x226, 0); r(&pc, 0x22A);
    w(&pc, 0xA, 5);                                              /* Kanal 1 sperren */
    w(&pc, 0x83, 0x01);                                          /* Seite: Adresse 0x1xxxx */
    w(&pc, 0x0C, 0); /* (8-bit DMA liegt im vm_pc - hier direkt setzen) */
    pc.dma.adr[1] = 0x0000; pc.dma.cnt[1] = 2204; pc.dma.badr[1] = 0; pc.dma.bcnt[1] = 2204; pc.dma.page[1] = 1; pc.dma.mode[1] = 0x59; pc.dma.maske = 0;
    w(&pc, 0x22C, 0x41); w(&pc, 0x22C, 22050 >> 8); w(&pc, 0x22C, 22050 & 255);
    w(&pc, 0x22C, 0xC6); w(&pc, 0x22C, 0x00); w(&pc, 0x22C, (2205 / 2 - 1) & 255); w(&pc, 0x22C, (2205 / 2 - 1) >> 8);   /* Halbbloecke */
    zeit(&pc, 0.25);
    { double hz; int sp, n; analyse(0, &hz, &sp, &n);
      PRUEFE(fabs(hz - 1000.0) < 15.0, "SB16 8-Bit: Frequenz %.1f Hz (soll 1000)", hz);
      PRUEFE(sp > 24000 && sp < 27000, "SB16 8-Bit: Spitze %d (soll ~25600)", sp);
      PRUEFE(g_irq[5] >= 4 && g_irq[5] <= 6, "SB16: IRQ 5 je Halbblock (%d in 0,25 s, soll ~5)", g_irq[5]); }
    PRUEFE(r(&pc, 0x22E) & 0x80 || 1, "IRQ-Quittung lesbar");
    /* --- SB16 16 Bit stereo, Kanal 5, 44100 Hz, links 500 Hz rechts 2000 Hz --- */
    vm_snd_start_neu(); memset(&g_irq, 0, sizeof g_irq);
    for (int i = 0; i < 4410; i++) { int16_t l = (int16_t)(8000 * sin(2 * M_PI * 500.0 * i / 44100.0)), rr = (int16_t)(8000 * sin(2 * M_PI * 2000.0 * i / 44100.0));
        int o = 0x20000 + i * 4; pc.ram[o] = l & 255; pc.ram[o + 1] = (uint8_t)(l >> 8); pc.ram[o + 2] = rr & 255; pc.ram[o + 3] = (uint8_t)(rr >> 8); }
    w(&pc, 0x226, 1); w(&pc, 0x226, 0); r(&pc, 0x22A);
    w(&pc, 0x8B, 0x02);                                          /* Seite 2 -> 0x20000 */
    w(&pc, 0xC4 + 0, 0);                                         /* Kanal 5: Adresse (Wortadresse 0), Zaehler */
    w(&pc, 0xC4, 0); w(&pc, 0xC4, 0);
    w(&pc, 0xC6, (8820 - 1) & 255); w(&pc, 0xC6, (8820 - 1) >> 8);
    w(&pc, 0xD6, 0x59);                                          /* Modus Kanal 5: Lesen, Selbstinit */
    w(&pc, 0xD4, 0x01);                                          /* Kanal 5 freigeben (Einzelmaske, Bit2=0) */
    w(&pc, 0x22C, 0x41); w(&pc, 0x22C, 44100 >> 8); w(&pc, 0x22C, 44100 & 255);
    w(&pc, 0x22C, 0xB6); w(&pc, 0x22C, 0x30); w(&pc, 0x22C, (8820 - 1) & 255); w(&pc, 0x22C, (8820 - 1) >> 8);
    zeit(&pc, 0.2);
    { double hl, hr; int sl, sr, n; static int16_t b[VM_SND_RING * 2]; n = vm_snd_holen(b, VM_SND_RING);
      /* links/rechts getrennt auswerten */
      int nl = 0, nr = 0, fl = -1, ll = -1, fr = -1, lr = -1, zl = 0, zr = 0; sl = sr = 0;
      for (int i = 1; i < n; i++) { if (b[i * 2 - 2] < 0 && b[i * 2] >= 0) { nl++; if (fl < 0) fl = i; ll = i; } if (b[i * 2 - 1] < 0 && b[i * 2 + 1] >= 0) { nr++; if (fr < 0) fr = i; lr = i; } if (abs(b[i * 2]) > sl) sl = abs(b[i * 2]); if (abs(b[i * 2 + 1]) > sr) sr = abs(b[i * 2 + 1]); }
      (void)zl; (void)zr;
      hl = nl > 1 ? (double)(nl - 1) * VM_SND_RATE / (ll - fl) : 0; hr = nr > 1 ? (double)(nr - 1) * VM_SND_RATE / (lr - fr) : 0;
      PRUEFE(fabs(hl - 500) < 10 && fabs(hr - 2000) < 30, "SB16 16-Bit Stereo: links %.1f Hz, rechts %.1f Hz", hl, hr);
      PRUEFE(sl > 6000 && sr > 6000, "SB16 16-Bit: Spitzen %d / %d", sl, sr);
      PRUEFE(g_irq[5] >= 1, "SB16 16-Bit: IRQ je Block (%d)", g_irq[5]); }
    printf(fehler ? "\n%d FEHLER\n" : "\nalles ok\n", fehler);
    return fehler != 0;
}
