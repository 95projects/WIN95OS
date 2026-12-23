/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
#ifndef VMPC_SND_H
#define VMPC_SND_H
/*
 * vmpc_snd.h - Soundkarte der virtuellen PC: Sound Blaster 16 (DSP, 8-/16-Bit-DMA, IRQ 5, Mixer) und OPL3-FM (AdLib-kompatibel).
 * (Nicht zu verwechseln mit vmpc_sb.h: das ist Secure Boot.)
 *
 * Ports:   0x220-0x22F  Sound Blaster (Basis 0x220)       0x388-0x38B  OPL3 (AdLib), Spiegel 0x220-0x223, 0x228/0x229
 *          0x0C0-0x0DF  zweiter DMA-Controller (16 Bit, Kanaele 4-7), Seitenregister 0x89 0x8A 0x8B 0x8F
 * Zeit:    Die Karte laeuft auf der Gastzeit (pit_takt). Ein Ausgaberahmen = 24 PIT-Takte = 1/49716 s, die Abtastrate des OPL.
 *          Alle Quellen werden auf diese Rate gebracht (lineare Interpolation) und vom Kernel-Mischer weiterverarbeitet.
 * Grenzen: Kein ADPCM (Befehle 0x74-0x77), keine ASP/CSP, kein MPU-401/MIDI-UART. Aufnahme liefert Stille.
 */
#include "vmpc_snd_tab.h"

#define VM_SND_RATE   49716
#define VM_SND_IRQ_STD 5
#define VM_SND_RING   16384                 /* Stereo-Rahmen im Ausgabepuffer (Zweierpotenz) */

typedef struct {
    int mult, ksl, tl, ar, dr, sl, rr, am, vib, egt, ksr, ws;
    uint32_t phase; int env, zustand;       /* zustand: 0 Anstieg, 1 Abfall, 2 Halten, 3 Ausklang */
    uint32_t acc; int out, prout, taste;
} vm_opl_op;
typedef struct { int fnum, block, taste, fb, cnt, links, rechts, vierop_haupt, vierop_zweit; } vm_opl_ch;

typedef struct {
    /* --- OPL --- */
    vm_opl_op op[2][18]; vm_opl_ch ch[2][9];
    uint8_t reg01, reg04b1, neu, nts, tiefe_am, tiefe_vib, rhythmus, rh_bits;
    uint32_t rauschen, zeit_fm;
    uint64_t jetzt; uint8_t adr[2]; uint8_t t1, t2, t_ctl, t_flags; uint64_t t1_start, t2_start; int t1_lauf, t2_lauf;
    /* --- DSP --- */
    uint8_t ein[64]; int ein_k, ein_n;              /* Lesepuffer des DSP */
    uint8_t befehl, param[4]; int params_erw, params_n; uint8_t reset_wert, testreg;
    int sprecher, aktiv_karte;
    int rate, rate_eff, sbpro_stereo_tc;
    struct { int an, bits16, stereo, vorz, wieder, aufnahme, stille, pause, hs; uint32_t blk, rest; } st;
    int bs_blk_8, bs_blk_16;                          /* Blockgroesse aus 0x48 */
    int irq8, irq16;
    uint32_t dsp_phase; int sl0, sr0, sl1, sr1;       /* letzte beiden Abtastwerte (linear interpoliert) */
    uint8_t mix_idx, mix[256];
    vm_dma8237 d16;
    /* --- Ausgabe --- */
    uint64_t rahmen_nr; int zeitbezug_ok;
    int16_t ring[VM_SND_RING * 2]; uint32_t ring_l, ring_s;   /* Lese-/Schreibzaehler in Rahmen */
    int benutzt;                                      /* seit Start irgendetwas angesprochen */
} vm_snd;

static vm_snd g_snd;

/* ================================================================ Mixer */
static void vm_snd_mixer_reset(void) {
    uint8_t* m = g_snd.mix;
    for (int i = 0; i < 256; i++) m[i] = 0;
    for (int i = 0x30; i <= 0x35; i++) m[i] = 0xC0;
    m[0x04] = 0xEE; m[0x22] = 0xEE; m[0x26] = 0xEE; m[0x0E] = 0x11;
    m[0x80] = 0x02; m[0x81] = 0x22; m[0x82] = 0;
}
static int vm_snd_irq_nr(void) {
    uint8_t v = g_snd.mix[0x80];
    if (v & 2) return 5;
    if (v & 1) return 2; if (v & 4) return 7; if (v & 8) return 10;
    return VM_SND_IRQ_STD;
}
static int vm_snd_dma_kanal(int bits16) {
    uint8_t v = g_snd.mix[0x81];
    if (bits16) { if (v & 0x20) return 5; if (v & 0x40) return 6; if (v & 0x80) return 7; return -1; }
    if (v & 2) return 1; if (v & 1) return 0; if (v & 8) return 3;
    return -1;
}
static void vm_snd_mixer_schreiben(uint8_t v) {
    uint8_t i = g_snd.mix_idx; uint8_t* m = g_snd.mix;
    if (i == 0) { vm_snd_mixer_reset(); return; }
    m[i] = v;
    switch (i) {                         /* SB-Pro-Register spiegeln auf die SB16-Register */
    case 0x04: m[0x32] = (uint8_t)((v & 0xF0) | 8); m[0x33] = (uint8_t)(((v & 0x0F) << 4) | 8); break;
    case 0x22: m[0x30] = (uint8_t)((v & 0xF0) | 8); m[0x31] = (uint8_t)(((v & 0x0F) << 4) | 8); break;
    case 0x26: m[0x34] = (uint8_t)((v & 0xF0) | 8); m[0x35] = (uint8_t)(((v & 0x0F) << 4) | 8); break;
    case 0x30: case 0x31: case 0x32: case 0x33: case 0x34: case 0x35: {
        int k = i & 1;                     /* zurueck auf die SB-Pro-Nibbles */
        uint8_t* p = i < 0x32 ? &m[0x22] : (i < 0x34 ? &m[0x04] : &m[0x26]);
        if (!k) *p = (uint8_t)((*p & 0x0F) | (v & 0xF0)); else *p = (uint8_t)((*p & 0xF0) | (v >> 4));
        break; }
    default: break;
    }
}
static uint8_t vm_snd_mixer_lesen(void) {
    uint8_t i = g_snd.mix_idx;
    if (i == 0x82) { return (uint8_t)((g_snd.irq8 ? 1 : 0) | (g_snd.irq16 ? 2 : 0)); }
    return g_snd.mix[i];
}

/* ================================================================ 16-Bit-DMA-Controller (Kanaele 4-7) */
static void vm_snd_dma16_schreiben(uint16_t p, uint8_t v) {
    vm_dma8237* d = &g_snd.d16; int q = (p - 0xC0) >> 1;
    if (q < 8) {
        int k = q >> 1; uint16_t* z = (q & 1) ? &d->cnt[k] : &d->adr[k];
        if (d->ff) *z = (uint16_t)((*z & 0x00FF) | (v << 8)); else *z = (uint16_t)((*z & 0xFF00) | v);
        d->ff ^= 1;
        d->badr[k] = d->adr[k]; d->bcnt[k] = d->cnt[k];
        return;
    }
    switch (q) {
    case 0x08: d->cmd = v; break;
    case 0x0A: if (v & 4) d->maske |= (uint8_t)(1 << (v & 3)); else d->maske &= (uint8_t)~(1 << (v & 3)); break;
    case 0x0B: d->mode[v & 3] = v; break;
    case 0x0C: d->ff = 0; break;
    case 0x0D: d->ff = 0; d->maske = 0x0F; d->status = 0; d->cmd = 0; break;
    case 0x0E: d->maske = 0; break;
    case 0x0F: d->maske = v & 15; break;
    }
}
static uint8_t vm_snd_dma16_lesen(uint16_t p) {
    vm_dma8237* d = &g_snd.d16; int q = (p - 0xC0) >> 1;
    if (q < 8) {
        int k = q >> 1; uint16_t v = (q & 1) ? d->cnt[k] : d->adr[k];
        uint8_t r = d->ff ? (uint8_t)(v >> 8) : (uint8_t)v; d->ff ^= 1; return r;
    }
    switch (q) {
    case 0x08: { uint8_t s = d->status; d->status &= 0xF0; return s; }
    case 0x0F: return d->maske | 0xF0;
    }
    return 0;
}

/* Eine Uebertragungseinheit (8 oder 16 Bit) ueber den DMA-Kanal des Gastes. Rueckgabe 0 = Kanal gesperrt (Wert unveraendert) */
static int vm_snd_dma_einheit(vm_pc* pc, int bits16, int kanal, int aufnahme, int* wert) {
    vm_dma8237* d = bits16 ? &g_snd.d16 : &pc->dma; int k = bits16 ? kanal - 4 : kanal;
    if (kanal < 0 || k < 0 || k > 3) return 0;
    if (d->maske & (1 << k)) return 0;
    uint32_t adr = bits16 ? ((((uint32_t)d->page[k]) & 0xFEu) << 16) | ((uint32_t)d->adr[k] << 1)
                          : ((uint32_t)d->page[k] << 16) | d->adr[k];
    int dec = (d->mode[k] >> 5) & 1;
    uint32_t n = bits16 ? 2u : 1u;
    if ((uint64_t)adr + n <= pc->ram_groesse) {
        if (aufnahme) { if (bits16) { pc->ram[adr] = 0; pc->ram[adr + 1] = 0; } else pc->ram[adr] = 0x80; }
        else if (bits16) *wert = (int16_t)(pc->ram[adr] | (pc->ram[adr + 1] << 8));
        else *wert = pc->ram[adr];
    }
    d->adr[k] = (uint16_t)(dec ? d->adr[k] - 1 : d->adr[k] + 1);
    if (d->cnt[k] == 0) {
        d->status |= (uint8_t)(1 << k);
        if (d->mode[k] & 0x10) { d->adr[k] = d->badr[k]; d->cnt[k] = d->bcnt[k]; }
        else { d->maske |= (uint8_t)(1 << k); d->cnt[k] = 0xFFFF; }
    } else d->cnt[k]--;
    return 1;
}

/* ================================================================ DSP */
static void vm_snd_irq(vm_pc* pc, int b16) {
    if (b16) g_snd.irq16 = 1; else g_snd.irq8 = 1;
    vm_irq_heben(pc, vm_snd_irq_nr());
}
static void vm_snd_ein_schieben(uint8_t b) { if (g_snd.ein_n < 64) g_snd.ein[(g_snd.ein_k + g_snd.ein_n++) & 63] = b; }

static void vm_snd_dsp_reset(void) {
    g_snd.ein_k = g_snd.ein_n = 0; g_snd.params_erw = 0; g_snd.befehl = 0;
    g_snd.st.an = 0; g_snd.st.pause = 0; g_snd.st.wieder = 0; g_snd.irq8 = g_snd.irq16 = 0;
    g_snd.sprecher = 0; g_snd.rate = 8000; g_snd.sl0 = g_snd.sr0 = g_snd.sl1 = g_snd.sr1 = 0;
    g_snd.bs_blk_8 = g_snd.bs_blk_16 = 0xFFFF;
    vm_snd_ein_schieben(0xAA);
}
static int vm_snd_param_anzahl(uint8_t c) {
    if (c >= 0xB0 && c <= 0xCF) return 3;
    switch (c) {
    case 0x10: case 0x40: case 0xE0: case 0xE2: case 0xE4: case 0x04: case 0x0F: return 1;
    case 0x14: case 0x16: case 0x17: case 0x24: case 0x41: case 0x42: case 0x48: case 0x74: case 0x75: case 0x76: case 0x77:
    case 0x80: case 0x05: case 0x0E: return 2;
    }
    return 0;
}
/* Wandlung zur Uebertragung: Parameter fuer Abspielen/Aufnahme setzen */
static void vm_snd_start(int bits16, int stereo, int vorz, int wieder, int aufnahme, uint32_t laenge, int hs) {
    g_snd.st.an = 1; g_snd.st.bits16 = bits16; g_snd.st.stereo = stereo; g_snd.st.vorz = vorz;
    g_snd.st.wieder = wieder; g_snd.st.aufnahme = aufnahme; g_snd.st.stille = 0; g_snd.st.pause = 0; g_snd.st.hs = hs;
    g_snd.st.blk = g_snd.st.rest = laenge;
    g_snd.rate_eff = (g_snd.sbpro_stereo_tc && stereo && !bits16) ? g_snd.rate / 2 : g_snd.rate;
    g_snd.dsp_phase = 0;
}
static void vm_snd_befehl(vm_pc* pc, uint8_t c, const uint8_t* p) {
    switch (c) {
    case 0x10: { int s = (p[0] - 128) << 8; g_snd.sl1 = g_snd.sr1 = s; g_snd.sl0 = g_snd.sr0 = s; break; }
    case 0x14: case 0x24: {
        int stereo = (g_snd.mix[0x0E] & 2) ? 1 : 0;
        vm_snd_start(0, stereo, 0, 0, c == 0x24, ((uint32_t)p[0] | ((uint32_t)p[1] << 8)) + 1, 0); break; }
    case 0x1C: case 0x2C: case 0x90: case 0x98: {
        int stereo = (g_snd.mix[0x0E] & 2) ? 1 : 0;
        vm_snd_start(0, stereo, 0, 1, c == 0x2C || c == 0x98, (uint32_t)g_snd.bs_blk_8 + 1, c == 0x90 || c == 0x98); break; }
    case 0x91: case 0x99: {
        int stereo = (g_snd.mix[0x0E] & 2) ? 1 : 0;
        vm_snd_start(0, stereo, 0, 0, c == 0x99, (uint32_t)g_snd.bs_blk_8 + 1, 1); break; }
    case 0x40: g_snd.rate = 1000000 / (256 - p[0]); g_snd.sbpro_stereo_tc = 1; break;
    case 0x41: case 0x42: g_snd.rate = (p[0] << 8) | p[1]; g_snd.sbpro_stereo_tc = 0; if (g_snd.rate < 1000) g_snd.rate = 1000; break;
    case 0x48: g_snd.bs_blk_8 = g_snd.bs_blk_16 = (p[0] | (p[1] << 8)); break;
    case 0x80: vm_snd_start(0, 0, 0, 0, 0, ((uint32_t)p[0] | ((uint32_t)p[1] << 8)) + 1, 0); g_snd.st.stille = 1; break;
    case 0xD0: g_snd.st.pause = 1; break;
    case 0xD4: g_snd.st.pause = 0; break;
    case 0xD5: g_snd.st.pause = 1; break;
    case 0xD6: g_snd.st.pause = 0; break;
    case 0xD1: g_snd.sprecher = 1; break;
    case 0xD3: g_snd.sprecher = 0; break;
    case 0xD8: vm_snd_ein_schieben(g_snd.sprecher ? 0xFF : 0x00); break;
    case 0xD9: case 0xDA: g_snd.st.wieder = 0; break;
    case 0xE0: vm_snd_ein_schieben((uint8_t)~p[0]); break;
    case 0xE1: vm_snd_ein_schieben(4); vm_snd_ein_schieben(5); break;
    case 0xE3: { const char* s = "COPYRIGHT (C) CREATIVE TECHNOLOGY LTD, 1992."; for (; *s; s++) vm_snd_ein_schieben((uint8_t)*s); vm_snd_ein_schieben(0); break; }
    case 0xE4: g_snd.testreg = p[0]; break;
    case 0xE8: vm_snd_ein_schieben(g_snd.testreg); break;
    case 0xF2: vm_snd_irq(pc, 0); break;
    case 0xF3: vm_snd_irq(pc, 1); break;
    case 0x20: vm_snd_ein_schieben(0x80); break;
    default:
        if (c >= 0xB0 && c <= 0xBF) {            /* 16 Bit: Bit 2 = Selbstwiederholung, Bit 3 = Aufnahme */
            vm_snd_start(1, (p[0] >> 5) & 1, (p[0] >> 4) & 1, (c >> 2) & 1, (c >> 3) & 1, ((uint32_t)p[1] | ((uint32_t)p[2] << 8)) + 1, 0);
        } else if (c >= 0xC0 && c <= 0xCF) {     /* 8 Bit */
            vm_snd_start(0, (p[0] >> 5) & 1, (p[0] >> 4) & 1, (c >> 2) & 1, (c >> 3) & 1, ((uint32_t)p[1] | ((uint32_t)p[2] << 8)) + 1, 0);
        }
        break;
    }
}
static void vm_snd_dsp_schreiben(vm_pc* pc, uint8_t v) {
    if (g_snd.params_erw > 0) {
        g_snd.param[g_snd.params_n++] = v;
        if (--g_snd.params_erw == 0) vm_snd_befehl(pc, g_snd.befehl, g_snd.param);
        return;
    }
    g_snd.befehl = v; g_snd.params_n = 0; g_snd.params_erw = vm_snd_param_anzahl(v);
    if (g_snd.params_erw == 0) vm_snd_befehl(pc, v, g_snd.param);
}

/* Naechster Abtastwert des DSP (ein Rahmen) in sl1/sr1 */
static void vm_snd_dsp_abtasten(vm_pc* pc) {
    g_snd.sl0 = g_snd.sl1; g_snd.sr0 = g_snd.sr1;
    if (!g_snd.st.an || g_snd.st.pause) return;
    int kan = vm_snd_dma_kanal(g_snd.st.bits16);
    int n = g_snd.st.stereo ? 2 : 1, w[2] = { 0, 0 };
    for (int i = 0; i < n; i++) {
        int v = g_snd.st.bits16 ? 0 : 0x80;
        if (!g_snd.st.stille) {
            if (!vm_snd_dma_einheit(pc, g_snd.st.bits16, kan, g_snd.st.aufnahme, &v)) return;      /* Kanal gesperrt: stehenbleiben */
        }
        if (g_snd.st.bits16) v = g_snd.st.vorz ? v : (int)(int16_t)(v ^ 0x8000);
        else v = g_snd.st.vorz ? (int)(int8_t)v << 8 : (v - 128) << 8;
        if (g_snd.st.stille) v = 0;
        w[i] = v;
        if (g_snd.st.rest && --g_snd.st.rest == 0) {
            vm_snd_irq(pc, g_snd.st.bits16);
            if (g_snd.st.wieder) g_snd.st.rest = g_snd.st.blk; else g_snd.st.an = 0;
        }
    }
    g_snd.sl1 = w[0]; g_snd.sr1 = n == 2 ? w[1] : w[0];
}

/* ================================================================ OPL */
static const uint8_t vm_opl_slot_op[32] = {
    0, 1, 2, 3, 4, 5, 255, 255, 6, 7, 8, 9, 10, 11, 255, 255, 12, 13, 14, 15, 16, 17, 255, 255, 255, 255, 255, 255, 255, 255, 255, 255 };
static const uint8_t vm_opl_mult2[16] = { 1, 2, 4, 6, 8, 10, 12, 14, 16, 18, 20, 20, 24, 24, 30, 30 };
static const uint8_t vm_opl_ksl_rom[16] = { 0, 32, 40, 45, 48, 51, 53, 55, 56, 58, 59, 60, 61, 62, 63, 64 };
static const uint8_t vm_opl_ksl_shift[4] = { 8, 1, 2, 0 };

static void vm_opl_zuruecksetzen(void) {
    for (int b = 0; b < 2; b++) {
        for (int i = 0; i < 18; i++) { vm_opl_op* o = &g_snd.op[b][i]; o->env = 511; o->zustand = 3; o->phase = 0; o->acc = 0; o->out = o->prout = 0; o->taste = 0; o->mult = o->ksl = o->tl = o->ar = o->dr = o->sl = o->rr = o->am = o->vib = o->egt = o->ksr = o->ws = 0; }
        for (int i = 0; i < 9; i++) { vm_opl_ch* c = &g_snd.ch[b][i]; c->fnum = c->block = c->taste = c->fb = c->cnt = 0; c->links = c->rechts = 1; c->vierop_haupt = c->vierop_zweit = 0; }
    }
    g_snd.reg01 = g_snd.reg04b1 = g_snd.neu = g_snd.nts = g_snd.tiefe_am = g_snd.tiefe_vib = g_snd.rhythmus = g_snd.rh_bits = 0;
    g_snd.rauschen = 1; g_snd.zeit_fm = 0; g_snd.t_flags = 0; g_snd.t1_lauf = g_snd.t2_lauf = 0; g_snd.t_ctl = 0;
}
static void vm_opl_taste_op(vm_opl_op* o, int an) {
    if (an && !o->taste) { o->zustand = 0; o->phase = 0; o->acc = 0; }
    else if (!an && o->taste) o->zustand = 3;
    o->taste = an;
}
static void vm_opl_vierop_neu(void) {                  /* Paarung aus Register 0x104 */
    for (int b = 0; b < 2; b++) for (int i = 0; i < 9; i++) { g_snd.ch[b][i].vierop_haupt = g_snd.ch[b][i].vierop_zweit = 0; }
    for (int i = 0; i < 6; i++) if (g_snd.reg04b1 & (1 << i)) {
        int b = i / 3, k = i % 3;
        g_snd.ch[b][k].vierop_haupt = 1; g_snd.ch[b][k + 3].vierop_zweit = 1;
    }
}
static void vm_opl_ch_taste(int b, int k, int an) {
    vm_opl_ch* c = &g_snd.ch[b][k]; c->taste = an;
    if (b == 0 && g_snd.rhythmus && k >= 6) return;       /* Schlagzeug: Tasten kommen aus Register 0xBD */
    vm_opl_taste_op(&g_snd.op[b][(k / 3) * 6 + k % 3], an);
    vm_opl_taste_op(&g_snd.op[b][(k / 3) * 6 + k % 3 + 3], an);
}
static void vm_opl_rhythmus_tasten(void) {
    if (!g_snd.rhythmus) return;
    uint8_t r = g_snd.rh_bits; vm_opl_op* o = g_snd.op[0];
    vm_opl_taste_op(&o[12], (r >> 4) & 1); vm_opl_taste_op(&o[15], (r >> 4) & 1);     /* Bass: Kanal 6 */
    vm_opl_taste_op(&o[13], r & 1);        /* Hi-Hat */
    vm_opl_taste_op(&o[16], (r >> 3) & 1); /* Snare */
    vm_opl_taste_op(&o[14], (r >> 2) & 1); /* Tom */
    vm_opl_taste_op(&o[17], (r >> 1) & 1); /* Becken */
}
static void vm_opl_schreiben(int b, uint8_t reg, uint8_t v) {
    g_snd.benutzt = 1;
    if (reg == 0x01 && b == 0) { g_snd.reg01 = v; return; }
    if (reg == 0x02 && b == 0) { g_snd.t1 = v; return; }
    if (reg == 0x03 && b == 0) { g_snd.t2 = v; return; }
    if (reg == 0x04 && b == 0) {
        if (v & 0x80) { g_snd.t_flags = 0; return; }
        if ((v & 1) && !(g_snd.t_ctl & 1)) { g_snd.t1_start = g_snd.jetzt; g_snd.t1_lauf = 1; }
        if ((v & 2) && !(g_snd.t_ctl & 2)) { g_snd.t2_start = g_snd.jetzt; g_snd.t2_lauf = 1; }
        g_snd.t_ctl = v;
        return;
    }
    if (reg == 0x04 && b == 1) { g_snd.reg04b1 = v & 0x3F; vm_opl_vierop_neu(); return; }
    if (reg == 0x05 && b == 1) { g_snd.neu = v & 1; return; }
    if (reg == 0x08 && b == 0) { g_snd.nts = (v >> 6) & 1; return; }
    if (reg == 0xBD && b == 0) {
        int alt = g_snd.rhythmus;
        g_snd.tiefe_am = (v >> 7) & 1; g_snd.tiefe_vib = (v >> 6) & 1; g_snd.rhythmus = (v >> 5) & 1; g_snd.rh_bits = v & 0x1F;
        if (alt && !g_snd.rhythmus) { vm_opl_taste_op(&g_snd.op[0][12], g_snd.ch[0][6].taste); vm_opl_taste_op(&g_snd.op[0][15], g_snd.ch[0][6].taste);
            vm_opl_taste_op(&g_snd.op[0][13], g_snd.ch[0][7].taste); vm_opl_taste_op(&g_snd.op[0][16], g_snd.ch[0][7].taste);
            vm_opl_taste_op(&g_snd.op[0][14], g_snd.ch[0][8].taste); vm_opl_taste_op(&g_snd.op[0][17], g_snd.ch[0][8].taste); }
        vm_opl_rhythmus_tasten();
        return;
    }
    if (reg >= 0x20 && reg <= 0x95 && (reg & 0x1F) < 0x16 && vm_opl_slot_op[reg & 0x1F] != 255 && ((reg & 0xE0) == 0x20 || (reg & 0xE0) == 0x40 || (reg & 0xE0) == 0x60 || (reg & 0xE0) == 0x80)) {
        vm_opl_op* o = &g_snd.op[b][vm_opl_slot_op[reg & 0x1F]];
        switch (reg & 0xE0) {
        case 0x20: o->am = (v >> 7) & 1; o->vib = (v >> 6) & 1; o->egt = (v >> 5) & 1; o->ksr = (v >> 4) & 1; o->mult = v & 15; break;
        case 0x40: o->ksl = v >> 6; o->tl = v & 63; break;
        case 0x60: o->ar = v >> 4; o->dr = v & 15; break;
        case 0x80: o->sl = v >> 4; o->rr = v & 15; break;
        }
        return;
    }
    if (reg >= 0xE0 && reg <= 0xF5 && vm_opl_slot_op[reg & 0x1F] != 255) { g_snd.op[b][vm_opl_slot_op[reg & 0x1F]].ws = v & 7; return; }
    if (reg >= 0xA0 && reg <= 0xA8) { vm_opl_ch* c = &g_snd.ch[b][reg - 0xA0]; c->fnum = (c->fnum & 0x300) | v; return; }
    if (reg >= 0xB0 && reg <= 0xB8) {
        int k = reg - 0xB0; vm_opl_ch* c = &g_snd.ch[b][k];
        c->fnum = (c->fnum & 0xFF) | ((v & 3) << 8); c->block = (v >> 2) & 7;
        vm_opl_ch_taste(b, k, (v >> 5) & 1);
        return;
    }
    if (reg >= 0xC0 && reg <= 0xC8) {
        vm_opl_ch* c = &g_snd.ch[b][reg - 0xC0];
        c->cnt = v & 1; c->fb = (v >> 1) & 7; c->links = (v >> 4) & 1; c->rechts = (v >> 5) & 1;
        return;
    }
}

static int vm_opl_exp(int pegel) { if (pegel > 0x1FFF) return 0; return ((int)vm_snd_exp[pegel & 0xFF] << 1) >> (pegel >> 8); }
static int vm_opl_sinus(int ws, uint32_t p, int daempf) {
    int pegel, neg = 0;
    p &= 0x3FF;
    switch (ws) {
    case 0: neg = (p >> 9) & 1; pegel = vm_snd_logsin[(p & 0x100) ? (~p & 0xFF) : (p & 0xFF)]; break;
    case 1: if (p & 0x200) return 0; pegel = vm_snd_logsin[(p & 0x100) ? (~p & 0xFF) : (p & 0xFF)]; break;
    case 2: pegel = vm_snd_logsin[(p & 0x100) ? (~p & 0xFF) : (p & 0xFF)]; break;
    case 3: if (p & 0x100) return 0; pegel = vm_snd_logsin[p & 0xFF]; break;
    case 4: if (p & 0x200) return 0; { uint32_t q = (p << 1) & 0x3FF; neg = (q >> 9) & 1; pegel = vm_snd_logsin[(q & 0x100) ? (~q & 0xFF) : (q & 0xFF)]; } break;
    case 5: if (p & 0x200) return 0; { uint32_t q = (p << 1) & 0x3FF; pegel = vm_snd_logsin[(q & 0x100) ? (~q & 0xFF) : (q & 0xFF)]; } break;
    case 6: neg = (p >> 9) & 1; pegel = 0; break;
    default: neg = (p >> 9) & 1; pegel = (int)(((p & 0x200) ? ((p & 0x1FF) ^ 0x1FF) : (p & 0x1FF)) << 3); break;
    }
    int a = vm_opl_exp(pegel + (daempf << 3));
    return neg ? -a : a;
}
static int vm_opl_rate(vm_opl_op* o, const vm_opl_ch* c, int r) {
    if (r == 0) return 0;
    int note = (c->block << 1) | (g_snd.nts ? ((c->fnum >> 8) & 1) : ((c->fnum >> 9) & 1));
    int v = r * 4 + (o->ksr ? note : note >> 2);
    return v > 63 ? 63 : v;
}
/* Huellkurve und Phase eines Operators um einen Abtastschritt weiterdrehen */
static void vm_opl_op_tick(vm_opl_op* o, const vm_opl_ch* c, int vib_pos, int eff_fnum) {
    int rate;
    switch (o->zustand) {
    case 0: rate = vm_opl_rate(o, c, o->ar); break;
    case 1: rate = vm_opl_rate(o, c, o->dr); break;
    case 2: rate = o->egt ? 0 : vm_opl_rate(o, c, o->rr); break;
    default: rate = vm_opl_rate(o, c, o->rr); break;
    }
    if (o->zustand == 0 && (rate >> 2) >= 15) { o->env = 0; }
    else if (rate) {
        int rh = rate >> 2, rl = rate & 3;
        o->acc += (uint32_t)(4 + rl) << (rh + 1);
        uint32_t st = o->acc >> 16; o->acc &= 0xFFFF;
        if (st > 64) st = 64;
        if (o->zustand == 0) { while (st-- && o->env > 0) { o->env -= (o->env >> 3) + 1; if (o->env < 0) o->env = 0; } }
        else { o->env += (int)st; if (o->env > 511) o->env = 511; }
    }
    if (o->zustand == 0 && o->env == 0) o->zustand = 1;
    if (o->zustand == 1) { int sl = o->sl == 15 ? 31 : o->sl; if (o->env >= (sl << 4)) { o->env = o->env > (sl << 4) ? (sl << 4) : o->env; o->zustand = 2; } }
    /* Phase */
    int fnum = eff_fnum;
    if (o->vib) {
        int rg = (fnum >> 7) & 7;
        if (!(vib_pos & 3)) rg = 0; else if (vib_pos & 1) rg >>= 1;
        if (!g_snd.tiefe_vib) rg >>= 1;
        if (vib_pos & 4) rg = -rg;
        fnum += rg;
    }
    uint32_t grund = (uint32_t)((fnum << c->block) >> 0);
    o->phase += (grund * vm_opl_mult2[o->mult & 15]) >> 1;
}
static int vm_opl_op_aus(const vm_opl_op* o, const vm_opl_ch* c, int mod, int phase10, int trem) {
    int ksl = (vm_opl_ksl_rom[c->fnum >> 6] << 2) - ((8 - c->block) << 5);
    if (ksl < 0) ksl = 0;
    ksl >>= vm_opl_ksl_shift[o->ksl & 3];
    int eg = o->env + (o->tl << 2) + ksl + (o->am ? trem : 0);
    if (eg > 511) eg = 511;
    int ws = (g_snd.neu || (g_snd.reg01 & 0x20)) ? o->ws : 0;
    if (!g_snd.neu) ws &= 3;
    return vm_opl_sinus(ws, (uint32_t)(phase10 + mod), eg);
}

/* Ein Abtastwert (links/rechts) des FM-Teils */
static void vm_opl_rahmen(int* ol, int* orr) {
    int summe_l = 0, summe_r = 0;
    uint32_t t = g_snd.zeit_fm++;
    int vib_pos = (int)((t >> 10) & 7);
    int tp = (int)((t >> 6) % 210); if (tp >= 105) tp = 210 - tp;
    int trem = tp >> (g_snd.tiefe_am ? 2 : 4);
    uint32_t n = g_snd.rauschen; { uint32_t bit = ((n >> 14) ^ n) & 1; g_snd.rauschen = (n >> 1) | (bit << 22); }
    int rausch = (int)(g_snd.rauschen & 1);
    int fertig[2][9]; for (int b = 0; b < 2; b++) for (int k = 0; k < 9; k++) fertig[b][k] = 0;

    for (int b = 0; b < 2; b++) {
        if (b == 1 && !g_snd.neu) break;
        for (int k = 0; k < 9; k++) {
            vm_opl_ch* c = &g_snd.ch[b][k];
            int grp = (k / 3) * 6 + k % 3;
            vm_opl_op* m = &g_snd.op[b][grp]; vm_opl_op* ca = &g_snd.op[b][grp + 3];
            if (c->vierop_zweit) continue;                   /* wird mit dem Hauptkanal berechnet */
            int still = m->env >= 511 && ca->env >= 511 && m->zustand >= 2 && ca->zustand >= 2;
            int rh_kanal = b == 0 && g_snd.rhythmus && k >= 6;
            if (c->vierop_haupt) {
                vm_opl_ch* c2 = &g_snd.ch[b][k + 3];
                vm_opl_op* o1 = m; vm_opl_op* o2 = ca; vm_opl_op* o3 = &g_snd.op[b][(k + 3) / 3 * 6 + (k + 3) % 3]; vm_opl_op* o4 = o3 + 3;
                if (still && o3->env >= 511 && o4->env >= 511 && o3->zustand >= 2 && o4->zustand >= 2) continue;
                vm_opl_op_tick(o1, c, vib_pos, c->fnum); vm_opl_op_tick(o2, c, vib_pos, c->fnum);
                vm_opl_op_tick(o3, c2, vib_pos, c2->fnum); vm_opl_op_tick(o4, c2, vib_pos, c2->fnum);
                int fb1 = c->fb ? (o1->out + o1->prout) >> (9 - c->fb) : 0;
                int a1 = vm_opl_op_aus(o1, c, fb1, (int)(o1->phase >> 10) & 0x3FF, trem);
                o1->prout = o1->out; o1->out = a1;
                int a2 = vm_opl_op_aus(o2, c, c->cnt ? 0 : a1 >> 1, (int)(o2->phase >> 10) & 0x3FF, trem);
                o2->prout = o2->out; o2->out = a2;
                int a3 = vm_opl_op_aus(o3, c2, a2 >> 1, (int)(o3->phase >> 10) & 0x3FF, trem);
                o3->prout = o3->out; o3->out = a3;
                int a4 = vm_opl_op_aus(o4, c2, c2->cnt ? 0 : a3 >> 1, (int)(o4->phase >> 10) & 0x3FF, trem);
                o4->prout = o4->out; o4->out = a4;
                int s = a4 + (c->cnt ? a1 : 0) + (c2->cnt ? a3 : 0);
                fertig[b][k] = s;
                continue;
            }
            if (rh_kanal) continue;                           /* unten */
            if (still) continue;
            vm_opl_op_tick(m, c, vib_pos, c->fnum); vm_opl_op_tick(ca, c, vib_pos, c->fnum);
            int fb = c->fb ? (m->out + m->prout) >> (9 - c->fb) : 0;
            int am = vm_opl_op_aus(m, c, fb, (int)(m->phase >> 10) & 0x3FF, trem);
            m->prout = m->out; m->out = am;
            int ac = vm_opl_op_aus(ca, c, c->cnt ? 0 : am >> 1, (int)(ca->phase >> 10) & 0x3FF, trem);
            ca->prout = ca->out; ca->out = ac;
            fertig[b][k] = c->cnt ? am + ac : ac;
        }
    }
    if (g_snd.rhythmus) {                                      /* Kanaele 6-8 der ersten Bank */
        vm_opl_op* o = g_snd.op[0];
        vm_opl_ch* c6 = &g_snd.ch[0][6]; vm_opl_ch* c7 = &g_snd.ch[0][7]; vm_opl_ch* c8 = &g_snd.ch[0][8];
        vm_opl_op* bd1 = &o[12]; vm_opl_op* bd2 = &o[15]; vm_opl_op* hh = &o[13]; vm_opl_op* sd = &o[16]; vm_opl_op* tom = &o[14]; vm_opl_op* tc = &o[17];
        vm_opl_op_tick(bd1, c6, vib_pos, c6->fnum); vm_opl_op_tick(bd2, c6, vib_pos, c6->fnum);
        vm_opl_op_tick(hh, c7, vib_pos, c7->fnum); vm_opl_op_tick(sd, c7, vib_pos, c7->fnum);
        vm_opl_op_tick(tom, c8, vib_pos, c8->fnum); vm_opl_op_tick(tc, c8, vib_pos, c8->fnum);
        int fb = c6->fb ? (bd1->out + bd1->prout) >> (9 - c6->fb) : 0;
        int a1 = vm_opl_op_aus(bd1, c6, fb, (int)(bd1->phase >> 10) & 0x3FF, trem);
        bd1->prout = bd1->out; bd1->out = a1;
        int a2 = vm_opl_op_aus(bd2, c6, c6->cnt ? 0 : a1 >> 1, (int)(bd2->phase >> 10) & 0x3FF, trem);
        bd2->prout = bd2->out; bd2->out = a2;
        fertig[0][6] = (c6->cnt ? a1 + a2 : a2);
        int hhp = (int)(hh->phase >> 10) & 0x3FF, tcp = (int)(tc->phase >> 10) & 0x3FF;
        int hb2 = (hhp >> 2) & 1, hb3 = (hhp >> 3) & 1, hb7 = (hhp >> 7) & 1, hb8 = (hhp >> 8) & 1;
        int tb3 = (tcp >> 3) & 1, tb5 = (tcp >> 5) & 1;
        int rm = (hb2 ^ hb7) | (hb3 ^ tb5) | (tb3 ^ tb5);
        int ph_hh = (rm << 9) | ((rm ^ rausch) ? 0xD0 : 0x34);
        int ph_sd = (hb8 << 9) | ((hb8 ^ rausch) << 8);
        int ph_tc = (rm << 9) | 0x80;
        hh->out = vm_opl_op_aus(hh, c7, 0, ph_hh, trem);
        sd->out = vm_opl_op_aus(sd, c7, 0, ph_sd, trem);
        tom->out = vm_opl_op_aus(tom, c8, 0, (int)(tom->phase >> 10) & 0x3FF, trem);
        tc->out = vm_opl_op_aus(tc, c8, 0, ph_tc, trem);
        fertig[0][7] = (hh->out + sd->out) * 2;
        fertig[0][8] = (tom->out + tc->out) * 2;
    }
    for (int b = 0; b < 2; b++) for (int k = 0; k < 9; k++) {
        int s = fertig[b][k]; if (!s) continue;
        vm_opl_ch* c = &g_snd.ch[b][k];
        if (g_snd.neu) {
            int l = c->links, r = c->rechts;
            if (c->vierop_haupt) { vm_opl_ch* c2 = &g_snd.ch[b][k + 3]; l |= c2->links; r |= c2->rechts; }
            if (l) summe_l += s;
            if (r) summe_r += s;
        } else { summe_l += s; summe_r += s; }
    }
    *ol = summe_l * 2; *orr = summe_r * 2;
}

/* Zeitgeber des OPL: Flaggen bei Ablauf, Aufruf beim Lesen des Status */
static void vm_opl_zeitgeber(vm_pc* pc) {
    uint64_t jetzt = pc->pit_takt;
    for (int k = 0; k < 2; k++) {
        int bit = k ? 2 : 1, lauf = (g_snd.t_ctl & bit) != 0;
        int* l = k ? &g_snd.t2_lauf : &g_snd.t1_lauf; uint64_t* s = k ? &g_snd.t2_start : &g_snd.t1_start;
        if (!lauf) { *l = 0; continue; }
        uint64_t per = (uint64_t)(256 - (k ? g_snd.t2 : g_snd.t1)) * (k ? 320u : 80u) * 1193182u / 1000000u;
        if (!per) per = 1;
        if (!*l) { *l = 1; *s = jetzt; continue; }
        if (jetzt < *s) *s = jetzt;
        if (jetzt - *s >= per) {
            uint64_t n = (jetzt - *s) / per; *s += n * per;
            if (!(g_snd.t_ctl & (k ? 0x20 : 0x40))) g_snd.t_flags |= (uint8_t)(k ? 0x20 : 0x40);
        }
    }
}
static uint8_t vm_opl_status(vm_pc* pc) {
    vm_opl_zeitgeber(pc);
    uint8_t s = g_snd.t_flags & 0x60;
    if (s) s |= 0x80;
    return s;
}

/* ================================================================ Port-Anbindung */
static int vm_snd_gehoert(uint16_t p) {
    return (p >= 0x220 && p <= 0x22F) || (p >= 0x388 && p <= 0x38B) || (p >= 0xC0 && p <= 0xDF) || p == 0x89 || p == 0x8A || p == 0x8B || p == 0x8F;
}
/* Rueckgabe: *behandelt = 1, wenn der Port zu dieser Karte gehoert */
static uint8_t vm_snd_lesen(vm_pc* pc, uint16_t p, int* behandelt) {
    *behandelt = 0;
    if (!vm_snd_gehoert(p)) return 0;
    *behandelt = 1;
    if (p >= 0xC0 && p <= 0xDF) return (p & 1) ? 0xFF : vm_snd_dma16_lesen(p);
    if (p == 0x89 || p == 0x8A || p == 0x8B || p == 0x8F) return g_snd.d16.page[p == 0x8F ? 0 : (p == 0x8B ? 1 : (p == 0x89 ? 2 : 3))];
    if (p >= 0x388 && p <= 0x38B) { if (!(p & 1)) return vm_opl_status(pc); return 0xFF; }
    switch (p - 0x220) {
    case 0: case 2: case 8: return vm_opl_status(pc);
    case 1: case 3: case 9: return 0xFF;
    case 5: return vm_snd_mixer_lesen();
    case 0xA: if (g_snd.ein_n) { uint8_t b = g_snd.ein[g_snd.ein_k]; g_snd.ein_k = (g_snd.ein_k + 1) & 63; g_snd.ein_n--; return b; } return 0xFF;
    case 0xC: return 0x00;
    case 0xE: g_snd.irq8 = 0; return (uint8_t)((g_snd.ein_n ? 0x80 : 0x00) | 0x7F);
    case 0xF: g_snd.irq16 = 0; return 0xFF;
    case 4: return g_snd.mix_idx;
    }
    return 0xFF;
}
static int vm_snd_schreiben(vm_pc* pc, uint16_t p, uint8_t v) {
    if (!vm_snd_gehoert(p)) return 0;
    g_snd.jetzt = pc->pit_takt;
    if (p >= 0xC0 && p <= 0xDF) { if (!(p & 1)) vm_snd_dma16_schreiben(p, v); return 1; }
    if (p == 0x89 || p == 0x8A || p == 0x8B || p == 0x8F) { g_snd.d16.page[p == 0x8F ? 0 : (p == 0x8B ? 1 : (p == 0x89 ? 2 : 3))] = v; return 1; }
    int offs; int bank = 0;
    if (p >= 0x388) { offs = (int)(p - 0x388); }
    else { offs = (int)(p - 0x220); if (offs == 8) offs = 0; else if (offs == 9) offs = 1; else if (offs >= 4) offs = -1; }
    if (offs >= 0 && offs < 4) {
        bank = offs >> 1;
        g_snd.benutzt = 1;
        if (!(offs & 1)) { g_snd.adr[bank] = v; }
        else vm_opl_schreiben(bank, g_snd.adr[bank], v);
        return 1;
    }
    g_snd.benutzt = 1;
    switch (p - 0x220) {
    case 4: g_snd.mix_idx = v; break;
    case 5: vm_snd_mixer_schreiben(v); break;
    case 6:
        if (g_snd.reset_wert == 1 && v == 0) vm_snd_dsp_reset();
        g_snd.reset_wert = v; break;
    case 0xC: vm_snd_dsp_schreiben(pc, v); break;
    }
    return 1;
}

static void vm_snd_ring_schieben(int l, int r) {
    if (l > 32767) l = 32767; if (l < -32768) l = -32768;
    if (r > 32767) r = 32767; if (r < -32768) r = -32768;
    uint32_t i = g_snd.ring_s & (VM_SND_RING - 1);
    g_snd.ring[i * 2] = (int16_t)l; g_snd.ring[i * 2 + 1] = (int16_t)r;
    g_snd.ring_s++;
    if (g_snd.ring_s - g_snd.ring_l > VM_SND_RING) g_snd.ring_l = g_snd.ring_s - VM_SND_RING;     /* Ueberlauf: Aeltestes verwerfen */
}
static int vm_snd_gain(int reg) { return vm_snd_sbvol[(g_snd.mix[reg] >> 3) & 31]; }

/* Nach jedem Zeitfortschritt: Ausgaberahmen bis zur aktuellen Gastzeit erzeugen */
static void vm_snd_takt(vm_pc* pc) {
    if (!g_snd.benutzt) return;
    uint64_t ziel = pc->pit_takt / 24;
    if (!g_snd.zeitbezug_ok || ziel < g_snd.rahmen_nr) { g_snd.rahmen_nr = ziel; g_snd.zeitbezug_ok = 1; return; }
    if (ziel - g_snd.rahmen_nr > 4096) g_snd.rahmen_nr = ziel - 4096;
    int gm_l = vm_snd_gain(0x30), gm_r = vm_snd_gain(0x31);
    int gv_l = vm_snd_gain(0x32), gv_r = vm_snd_gain(0x33);
    int gf_l = vm_snd_gain(0x34), gf_r = vm_snd_gain(0x35);
    while (g_snd.rahmen_nr < ziel) {
        g_snd.rahmen_nr++;
        int fl = 0, fr = 0;
        vm_opl_rahmen(&fl, &fr);
        g_snd.dsp_phase += (uint32_t)(g_snd.st.an ? g_snd.rate_eff : 0);
        while (g_snd.dsp_phase >= VM_SND_RATE) { g_snd.dsp_phase -= VM_SND_RATE; vm_snd_dsp_abtasten(pc); }
        int f = (int)((g_snd.dsp_phase * 256u) / VM_SND_RATE);
        int dl = g_snd.sl0 + (((g_snd.sl1 - g_snd.sl0) * f) >> 8);
        int dr = g_snd.sr0 + (((g_snd.sr1 - g_snd.sr0) * f) >> 8);
        if (!g_snd.st.an) { g_snd.sl1 = g_snd.sl1 * 1020 / 1024; g_snd.sr1 = g_snd.sr1 * 1020 / 1024; g_snd.sl0 = g_snd.sl1; g_snd.sr0 = g_snd.sr1; dl = g_snd.sl1; dr = g_snd.sr1; }
        int l = (int)(((int64_t)dl * gv_l >> 15) + ((int64_t)fl * gf_l >> 15));
        int r = (int)(((int64_t)dr * gv_r >> 15) + ((int64_t)fr * gf_r >> 15));
        l = (int)((int64_t)l * gm_l >> 15); r = (int)((int64_t)r * gm_r >> 15);
        vm_snd_ring_schieben(l, r);
    }
}

/* Aufruf aus vm.c: bereitliegende Rahmen abholen (interleaved Stereo, 16 Bit). Rueckgabe: Zahl der Rahmen */
int vm_snd_holen(int16_t* ziel, int max_rahmen) {
    int n = 0;
    while (n < max_rahmen && g_snd.ring_l != g_snd.ring_s) {
        uint32_t i = g_snd.ring_l & (VM_SND_RING - 1);
        ziel[n * 2] = g_snd.ring[i * 2]; ziel[n * 2 + 1] = g_snd.ring[i * 2 + 1];
        g_snd.ring_l++; n++;
    }
    return n;
}
int vm_snd_bereit(void) { return (int)(g_snd.ring_s - g_snd.ring_l); }
int vm_snd_benutzt(void) { return g_snd.benutzt; }
int vm_snd_rate(void) { return VM_SND_RATE; }
void vm_snd_start_neu(void) {                 /* beim (Neu-)Start des Gastes */
    uint8_t* z = (uint8_t*)&g_snd; for (uint32_t i = 0; i < sizeof g_snd; i++) z[i] = 0;
    vm_snd_mixer_reset(); vm_opl_zuruecksetzen(); g_snd.rate = 8000; g_snd.d16.maske = 0x0F;
    g_snd.bs_blk_8 = g_snd.bs_blk_16 = 0xFFFF;
}
#endif
