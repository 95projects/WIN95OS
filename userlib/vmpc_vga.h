/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
/* vmpc_vga.h - VGA-Karte: Register, Ebenen-Speicher, Moduswechsel, Bildaufbau (von vmpc.h eingebunden) */

/* ================================================================ Speicher A0000..BFFFF */
static int vm_vga_fenster(vm_pc* pc, uint32_t phys, uint32_t* off) {   /* 1 = im eingeblendeten Fenster */
    uint32_t base, gr;
    switch ((pc->gc[6] >> 2) & 3) {
    case 0: base = 0xA0000; gr = 0x20000; break;
    case 1: base = 0xA0000; gr = 0x10000; break;
    case 2: base = 0xB0000; gr = 0x8000; break;
    default: base = 0xB8000; gr = 0x8000; break;
    }
    if (phys < base || phys >= base + gr) return 0;
    *off = phys - base; return 1;
}

static uint8_t vm_vga_rd8(vm_pc* pc, uint32_t off) {
    uint8_t s4 = pc->seq[4];
    uint32_t o;
    if (s4 & 8) {                                          /* verkettet (Modus 13h) */
        int e = (int)(off & 3); o = (off >> 2) & 0xFFFF;
        for (int i = 0; i < 4; i++) pc->latch[i] = pc->plane[i][o];
        return pc->plane[e][o];
    }
    if (pc->gc[5] & 0x10) {                                /* gerade/ungerade (Text) */
        o = (off >> 1) & 0xFFFF; int e = (int)(off & 1) | (pc->gc[4] & 2);
        for (int i = 0; i < 4; i++) pc->latch[i] = pc->plane[i][o];
        return pc->plane[e][o];
    }
    o = off & 0xFFFF;
    for (int i = 0; i < 4; i++) pc->latch[i] = pc->plane[i][o];
    if (pc->gc[5] & 8) {                                   /* Lesemodus 1: Farbvergleich */
        uint8_t erg = 0xFF;
        for (int i = 0; i < 4; i++) {
            if (!((pc->gc[7] >> i) & 1)) continue;
            uint8_t ref = (pc->gc[2] >> i) & 1 ? 0xFF : 0x00;
            erg &= (uint8_t)~(pc->latch[i] ^ ref);
        }
        return erg;
    }
    return pc->plane[pc->gc[4] & 3][o];
}

static void vm_vga_wr8(vm_pc* pc, uint32_t off, uint8_t v) {
    uint8_t s4 = pc->seq[4], mm = pc->seq[2] & 0xF;
    uint32_t o;
    if (s4 & 8) {                                          /* verkettet */
        int e = (int)(off & 3); o = (off >> 2) & 0xFFFF;
        if ((mm >> e) & 1) pc->plane[e][o] = v;
        return;
    }
    if (!(s4 & 4)) {                                       /* gerade/ungerade */
        o = (off >> 1) & 0xFFFF; int e = (int)(off & 1);
        if ((mm >> e) & 1) pc->plane[e][o] = v;
        if ((mm >> (e + 2)) & 1) pc->plane[e + 2][o] = v;
        return;
    }
    o = off & 0xFFFF;
    int wm = pc->gc[5] & 3, rot = pc->gc[3] & 7, fn = (pc->gc[3] >> 3) & 3;
    uint8_t bm = pc->gc[8], sr = pc->gc[0], esr = pc->gc[1];
    for (int p = 0; p < 4; p++) {
        if (!((mm >> p) & 1)) continue;
        uint8_t d, lat = pc->latch[p], b = bm;
        switch (wm) {
        case 1: pc->plane[p][o] = lat; continue;
        case 2: d = ((v >> p) & 1) ? 0xFF : 0x00; break;
        case 3: { uint8_t r = (uint8_t)((v >> rot) | (v << (8 - rot))); b = (uint8_t)(r & bm); d = ((sr >> p) & 1) ? 0xFF : 0x00; break; }
        default: {
            d = (uint8_t)((v >> rot) | (v << (8 - rot)));
            if ((esr >> p) & 1) d = ((sr >> p) & 1) ? 0xFF : 0x00;
            break; }
        }
        switch (fn) { case 1: d &= lat; break; case 2: d |= lat; break; case 3: d ^= lat; break; default: break; }
        pc->plane[p][o] = (uint8_t)((d & b) | (lat & ~b));
    }
}

static uint32_t vm_mmio_lesen(void* ctx, uint32_t phys, int sz) {
    vm_pc* pc = (vm_pc*)ctx; uint32_t r = 0;
    if (pc->tpm_an && phys >= VM_TPM_BASIS && phys < VM_TPM_BASIS + VM_TPM_GROESSE) return vm_tpm_lesen(pc, phys - VM_TPM_BASIS, sz);
    { uint32_t ao; if (vm_ahci_trifft(pc, phys, &ao)) { uint32_t v = vm_ahci_lesen(pc, ao & ~3u) >> (8 * (ao & 3)); return sz >= 4 ? v : v & ((1u << (8 * sz)) - 1); } }
    if (phys >= VM_LAPIC_BASIS && phys < VM_LAPIC_BASIS + 0x1000u) return vm_apic_lesen(pc, phys - VM_LAPIC_BASIS);
    if (phys >= VM_IOAPIC_BASIS && phys < VM_IOAPIC_BASIS + 0x1000u) return vm_ioapic_lesen(pc, phys - VM_IOAPIC_BASIS);
    for (int i = 0; i < sz; i++) {
        uint32_t off; uint8_t b = 0xFF;
        if (phys + (uint32_t)i >= 0xA0000 && phys + (uint32_t)i < 0xC0000 && vm_vga_fenster(pc, phys + (uint32_t)i, &off)) b = vm_vga_rd8(pc, off);
        r |= (uint32_t)b << (8 * i);
    }
    return r;
}
static void vm_mmio_schreiben(void* ctx, uint32_t phys, uint32_t v, int sz) {
    vm_pc* pc = (vm_pc*)ctx;
    if (pc->tpm_an && phys >= VM_TPM_BASIS && phys < VM_TPM_BASIS + VM_TPM_GROESSE) { vm_tpm_schreiben(pc, phys - VM_TPM_BASIS, v, sz); return; }
    { uint32_t ao; if (vm_ahci_trifft(pc, phys, &ao)) { vm_ahci_schreiben(pc, ao & ~3u, v << (8 * (ao & 3))); return; } }
    if (phys >= VM_LAPIC_BASIS && phys < VM_LAPIC_BASIS + 0x1000u) { vm_apic_schreiben(pc, phys - VM_LAPIC_BASIS, v); return; }
    if (phys >= VM_IOAPIC_BASIS && phys < VM_IOAPIC_BASIS + 0x1000u) { vm_ioapic_schreiben(pc, phys - VM_IOAPIC_BASIS, v); return; }
    for (int i = 0; i < sz; i++) {
        uint32_t off;
        if (phys + (uint32_t)i >= 0xA0000 && phys + (uint32_t)i < 0xC0000 && vm_vga_fenster(pc, phys + (uint32_t)i, &off))
            vm_vga_wr8(pc, off, (uint8_t)(v >> (8 * i)));
    }
    pc->video_ver++;
}

/* ================================================================ Ports */
static uint8_t vm_vga_io_lesen(vm_pc* pc, uint16_t p) {
    switch (p) {
    case 0x3C0: return (uint8_t)pc->ac_idx;
    case 0x3C1: return pc->ac_idx < 0x15 ? pc->ac[pc->ac_idx] : 0;
    case 0x3C2: return 0x10;
    case 0x3C4: return (uint8_t)pc->seq_idx;
    case 0x3C5: return pc->seq_idx < 8 ? pc->seq[pc->seq_idx] : 0;
    case 0x3C6: return (uint8_t)pc->dac_maske;
    case 0x3C7: return (uint8_t)(pc->dac_lese_ph ? 3 : 0);
    case 0x3C8: return (uint8_t)pc->dac_schreib_idx;
    case 0x3C9: {
        uint8_t v = pc->dac[pc->dac_lese_idx & 255][pc->dac_lese_ph];
        if (++pc->dac_lese_ph == 3) { pc->dac_lese_ph = 0; pc->dac_lese_idx = (pc->dac_lese_idx + 1) & 255; }
        return v; }
    case 0x3CA: return 0;
    case 0x3CC: return pc->misc;
    case 0x3CE: return (uint8_t)pc->gc_idx;
    case 0x3CF: return pc->gc_idx < 9 ? pc->gc[pc->gc_idx] : 0;
    case 0x3B4: case 0x3D4: return (uint8_t)pc->crtc_idx;
    case 0x3B5: case 0x3D5: return pc->crtc_idx < 0x19 ? pc->crtc[pc->crtc_idx] : 0;
    case 0x3BA: case 0x3DA: {
        pc->ac_ff = 0;
        uint32_t ph = (uint32_t)(pc->pit_takt % 17045u), hz = (uint32_t)(pc->pit_takt % 38u);
        uint8_t v = 0;
        if (ph < 700) v |= 8 | 1;                          /* senkrechter Ruecklauf */
        else if (hz < 8) v |= 1;                           /* waagerechter Ruecklauf */
        return v; }
    default: return 0xFF;
    }
}

static void vm_vga_io_schreiben(vm_pc* pc, uint16_t p, uint8_t v) {
    pc->video_ver++;
    switch (p) {
    case 0x3C0:
        if (!pc->ac_ff) { pc->ac_idx = v & 0x1F; pc->ac_ff = 1; }
        else { if (pc->ac_idx < 0x15) pc->ac[pc->ac_idx] = v; pc->ac_ff = 0; }
        break;
    case 0x3C2: pc->misc = v; break;
    case 0x3C4: pc->seq_idx = v & 7; break;
    case 0x3C5: pc->seq[pc->seq_idx & 7] = v; break;
    case 0x3C6: pc->dac_maske = v; break;
    case 0x3C7: pc->dac_lese_idx = v; pc->dac_lese_ph = 0; break;
    case 0x3C8: pc->dac_schreib_idx = v; pc->dac_schreib_ph = 0; break;
    case 0x3C9:
        pc->dac[pc->dac_schreib_idx & 255][pc->dac_schreib_ph] = v & 0x3F;
        if (++pc->dac_schreib_ph == 3) { pc->dac_schreib_ph = 0; pc->dac_schreib_idx = (pc->dac_schreib_idx + 1) & 255; }
        break;
    case 0x3CE: pc->gc_idx = v & 0xF; break;
    case 0x3CF: if (pc->gc_idx < 9) pc->gc[pc->gc_idx] = v; break;
    case 0x3B4: case 0x3D4: pc->crtc_idx = v & 0x1F; break;
    case 0x3B5: case 0x3D5: if (pc->crtc_idx < 0x19) pc->crtc[pc->crtc_idx] = v; break;
    default: break;
    }
}

/* ================================================================ Moduswechsel (BIOS) */
static const uint8_t vm_tab_text80[25] = { 0x5F,0x4F,0x50,0x82,0x55,0x81,0xBF,0x1F,0x00,0x4F,0x0D,0x0E,0x00,0x00,0x00,0x00,0x9C,0x8E,0x8F,0x28,0x1F,0x96,0xB9,0xA3,0xFF };
static const uint8_t vm_tab_text40[25] = { 0x2D,0x27,0x28,0x90,0x2B,0x80,0xBF,0x1F,0x00,0x4F,0x0D,0x0E,0x00,0x00,0x00,0x00,0x9C,0x8E,0x8F,0x14,0x1F,0x96,0xB9,0xA3,0xFF };
static const uint8_t vm_tab_m13[25]    = { 0x5F,0x4F,0x50,0x82,0x54,0x80,0xBF,0x1F,0x00,0x41,0x00,0x00,0x00,0x00,0x00,0x00,0x9C,0x0E,0x8F,0x28,0x40,0x96,0xB9,0xA3,0xFF };
static const uint8_t vm_tab_m12[25]    = { 0x5F,0x4F,0x50,0x82,0x54,0x80,0x0B,0x3E,0x00,0x40,0x00,0x00,0x00,0x00,0x00,0x00,0xEA,0x8C,0xDF,0x28,0x00,0xE7,0x04,0xE3,0xFF };
static const uint8_t vm_tab_m10[25]    = { 0x5F,0x4F,0x50,0x82,0x54,0x80,0xBF,0x1F,0x00,0x40,0x00,0x00,0x00,0x00,0x00,0x00,0x83,0x85,0x5D,0x28,0x0F,0x63,0xBA,0xE3,0xFF };
static const uint8_t vm_tab_m0e[25]    = { 0x5F,0x4F,0x50,0x82,0x54,0x80,0xBF,0x1F,0x00,0xC0,0x00,0x00,0x00,0x00,0x00,0x00,0x9C,0x8E,0x8F,0x28,0x00,0x96,0xB9,0xE3,0xFF };
static const uint8_t vm_tab_m0d[25]    = { 0x2D,0x27,0x28,0x90,0x2B,0x80,0xBF,0x1F,0x00,0xC0,0x00,0x00,0x00,0x00,0x00,0x00,0x9C,0x8E,0x8F,0x14,0x00,0x96,0xB9,0xE3,0xFF };

static void vm_vga_standard_palette(vm_pc* pc) {
    static const uint8_t ega[16][3] = {
        {0,0,0},{0,0,42},{0,42,0},{0,42,42},{42,0,0},{42,0,42},{42,21,0},{42,42,42},
        {21,21,21},{21,21,63},{21,63,21},{21,63,63},{63,21,21},{63,21,63},{63,63,21},{63,63,63} };
    for (int i = 0; i < 16; i++) for (int k = 0; k < 3; k++) pc->dac[i][k] = ega[i][k];
    static const uint8_t grau[16] = { 0,5,8,11,14,17,20,24,28,32,36,40,45,50,56,63 };
    for (int i = 0; i < 16; i++) for (int k = 0; k < 3; k++) pc->dac[16 + i][k] = grau[i];
    /* 216 Farben: 3 Helligkeitsstufen x 3 Saettigungen x 24 Farbtoene (naeherungsweise nach der IBM-Vorgabe) */
    int idx = 32;
    static const uint8_t hell[3] = { 63, 28, 14 }, sat[3] = { 0, 16, 31 };
    for (int h = 0; h < 3; h++) for (int s = 0; s < 3; s++) {
        int lo = sat[s] * hell[h] / 63, hi = hell[h];
        for (int t = 0; t < 24; t++) {
            int ph = t / 4, f = t % 4;
            int up = lo + (hi - lo) * f / 4, dn = hi - (hi - lo) * f / 4;
            int r, g, b;
            switch (ph) {
            case 0: r = hi; g = lo; b = up; break;         /* Blau steigt */
            case 1: r = dn; g = lo; b = hi; break;
            case 2: r = lo; g = up; b = hi; break;
            case 3: r = lo; g = hi; b = dn; break;
            case 4: r = up; g = hi; b = lo; break;
            default: r = hi; g = dn; b = lo; break;
            }
            pc->dac[idx][0] = (uint8_t)r; pc->dac[idx][1] = (uint8_t)g; pc->dac[idx][2] = (uint8_t)b; idx++;
        }
    }
    while (idx < 256) { for (int k = 0; k < 3; k++) pc->dac[idx][k] = 0; idx++; }
    pc->dac_maske = 0xFF;
}

static void vm_vga_schrift_laden(vm_pc* pc) {
    for (int c = 0; c < 256; c++) {
        const uint8_t* g = pc->schrift ? pc->schrift(pc->host, c) : 0;
        for (int l = 0; l < 32; l++) pc->plane[2][c * 32 + l] = (g && l < 16) ? g[l] : 0;
    }
}

/* art: 0 Text80 25, 1 Text40, 2 Modus 13h, 3 12h, 4 10h, 5 0Eh, 6 0Dh */
static void vm_vga_modus_setzen(vm_pc* pc, int art, int loeschen) {
    const uint8_t* crt = vm_tab_text80; uint8_t misc = 0x67, s1 = 0x00, s4 = 0x02, g5 = 0x10, g6 = 0x0E, ac10 = 0x0C, g7 = 0x00, ac12 = 0x0F;
    int gfx = 0;
    switch (art) {
    case 1: crt = vm_tab_text40; break;
    case 2: crt = vm_tab_m13; misc = 0x63; s1 = 0x01; s4 = 0x0E; g5 = 0x40; g6 = 0x05; ac10 = 0x41; g7 = 0x0F; gfx = 1; break;
    case 3: crt = vm_tab_m12; misc = 0xE3; s1 = 0x01; s4 = 0x06; g5 = 0x00; g6 = 0x05; ac10 = 0x01; g7 = 0x0F; gfx = 1; break;
    case 4: crt = vm_tab_m10; misc = 0xA3; s1 = 0x01; s4 = 0x06; g5 = 0x00; g6 = 0x05; ac10 = 0x01; g7 = 0x0F; gfx = 1; break;
    case 5: crt = vm_tab_m0e; misc = 0x63; s1 = 0x01; s4 = 0x06; g5 = 0x00; g6 = 0x05; ac10 = 0x01; g7 = 0x0F; gfx = 1; break;
    case 6: crt = vm_tab_m0d; misc = 0x63; s1 = 0x09; s4 = 0x06; g5 = 0x00; g6 = 0x05; ac10 = 0x01; g7 = 0x0F; gfx = 1; break;
    default: break;
    }
    pc->misc = misc;
    pc->seq[0] = 3; pc->seq[1] = s1; pc->seq[2] = 0x0F; pc->seq[3] = 0; pc->seq[4] = s4;
    for (int i = 0; i < 25; i++) pc->crtc[i] = crt[i];
    pc->gc[0] = 0; pc->gc[1] = 0; pc->gc[2] = 0; pc->gc[3] = 0; pc->gc[4] = 0; pc->gc[5] = g5; pc->gc[6] = g6; pc->gc[7] = g7; pc->gc[8] = 0xFF;
    static const uint8_t pal16[16] = { 0,1,2,3,4,5,0x14,7,0x38,0x39,0x3A,0x3B,0x3C,0x3D,0x3E,0x3F };
    for (int i = 0; i < 16; i++) pc->ac[i] = gfx && art == 2 ? (uint8_t)i : pal16[i];
    pc->ac[0x10] = ac10; pc->ac[0x11] = 0; pc->ac[0x12] = ac12; pc->ac[0x13] = 0; pc->ac[0x14] = 0;
    pc->ac_ff = 0; pc->dac_maske = 0xFF;
    vm_vga_standard_palette(pc);
    if (art == 2) { /* 256-Farben: AC-Palette identisch, DAC liefert alles */ }
    if (loeschen) {
        for (int p = 0; p < 4; p++) { if (p == 2 && !gfx) continue; for (int i = 0; i < 65536; i++) pc->plane[p][i] = 0; }
        if (!gfx) for (int i = 0; i < 4000; i++) { pc->plane[0][i] = ' '; pc->plane[1][i] = 0x07; }
    }
    if (!gfx) vm_vga_schrift_laden(pc);
    pc->video_ver++;
}

/* ================================================================ Bildaufbau */
static inline uint32_t vm_vga_farbe(vm_pc* pc, int dac_index) {
    const uint8_t* c = pc->dac[dac_index & pc->dac_maske & 255];
    uint32_t r = (uint32_t)(c[0] << 2) | (c[0] >> 4), g = (uint32_t)(c[1] << 2) | (c[1] >> 4), b = (uint32_t)(c[2] << 2) | (c[2] >> 4);
    return (r << 16) | (g << 8) | b;
}
static inline int vm_vga_ac_farbe(vm_pc* pc, int v) {   /* Attributwert 0..15 -> DAC-Index */
    int x = pc->ac[v & 15] & 0x3F;
    if (pc->ac[0x10] & 0x80) x = (x & 0xCF) | ((pc->ac[0x14] & 3) << 4);
    x |= (pc->ac[0x14] & 0x0C) << 4;
    return x;
}

int vm_pc_bild(vm_pc* pc, uint32_t* ziel, int ziel_max_pixel, int* w, int* h) {
    if (pc->uefi_modus && pc->uefi.an && pc->uefi.gop_aktiv) {
        long np = (long)pc->uefi.gop_w * (long)pc->uefi.gop_h;
        if (np > ziel_max_pixel) { *w = 0; *h = 0; return 0; }
        *w = (int)pc->uefi.gop_w; *h = (int)pc->uefi.gop_h;
        for (long i = 0; i < np; i++) ziel[i] = ((uint32_t*)(pc->ram + pc->uefi.fb_base))[i];
        return 1;
    }
    int gfx = pc->ac[0x10] & 1;
    int vde = pc->crtc[0x12] | ((pc->crtc[7] & 2) << 7) | ((pc->crtc[7] & 0x40) << 3);
    int hoehe = vde + 1;
    int start = (pc->crtc[0xC] << 8) | pc->crtc[0xD];
    int stride = pc->crtc[0x13] * 2;
    if (!(pc->seq[1] & 0x20) == 0) { /* Bildschirm aus */ }
    if (!gfx) {
        int cols = pc->crtc[1] + 1, zh = (pc->crtc[9] & 0x1F) + 1;
        int zb = (pc->seq[1] & 1) ? 8 : 9;
        int rows = hoehe / zh; if (rows < 1) rows = 1;
        int bw = cols * zb, bh = rows * zh;
        if (bw * bh > ziel_max_pixel || bw < 8 || bh < 8) { *w = 0; *h = 0; return 0; }
        *w = bw; *h = bh;
        int blink_an = (pc->ac[0x10] & 8) != 0;
        int phase = (int)((pc->pit_takt >> 19) & 1), cph = (int)((pc->pit_takt >> 18) & 1);
        int curs_pos = ((pc->crtc[0xE] << 8) | pc->crtc[0xF]) - start;
        int curs_an = !(pc->crtc[0xA] & 0x20) && cph, cs = pc->crtc[0xA] & 0x1F, ce = pc->crtc[0xB] & 0x1F;
        int linien9 = (pc->ac[0x10] & 4) != 0;
        if (stride <= 0) stride = cols;
        for (int r = 0; r < rows; r++) for (int c = 0; c < cols; c++) {
            uint32_t a = (uint32_t)(start + r * stride + c) & 0xFFFF;
            uint8_t ch = pc->plane[0][a], at = pc->plane[1][a];
            int fg = at & 15, bg = at >> 4, sichtbar = 1;
            if (blink_an) { bg &= 7; if ((at & 0x80) && phase) sichtbar = 0; }
            uint32_t cf = vm_vga_farbe(pc, vm_vga_ac_farbe(pc, fg)), cb = vm_vga_farbe(pc, vm_vga_ac_farbe(pc, bg));
            int cur = curs_an && (r * stride + c) == curs_pos;
            for (int l = 0; l < zh; l++) {
                uint8_t bits = (l < 32) ? pc->plane[2][ch * 32 + l] : 0;
                if (!sichtbar) bits = 0;
                if (cur && l >= cs && l <= ce) bits = 0xFF;
                uint32_t* z = ziel + (r * zh + l) * bw + c * zb;
                for (int k = 0; k < 8; k++) z[k] = ((bits >> (7 - k)) & 1) ? cf : cb;
                if (zb == 9) { int b9 = (linien9 && ch >= 0xC0 && ch <= 0xDF) ? (bits & 1) : 0; z[8] = b9 ? cf : cb; }
            }
        }
        return 1;
    }
    /* 256 Farben: ein Bildpunkt dauert zwei Punkttakte, ein Zeichentakt liefert also nur 4 Punkte (Modus 13h und
     * Mode X: 320 breit). Mit 8 stand jede Zeile doppelt nebeneinander (Dez 2026, Dune II). */
    int bw = (pc->crtc[1] + 1) * ((pc->gc[5] & 0x40) ? 4 : 8) / ((pc->seq[1] & 8) ? 2 : 1);
    int div = ((pc->crtc[9] & 0x1F) + 1) * ((pc->crtc[9] & 0x80) ? 2 : 1);
    int bh = hoehe / div;
    if (bw * bh > ziel_max_pixel || bw < 8 || bh < 8) { *w = 0; *h = 0; return 0; }
    *w = bw; *h = bh;
    if (pc->gc[5] & 0x40) {                                /* 256 Farben */
        if (pc->seq[4] & 8) {
            for (int y = 0; y < bh; y++) for (int x = 0; x < bw; x++) {
                uint32_t lin = (uint32_t)start * 4 + (uint32_t)y * (uint32_t)stride * 4 + (uint32_t)x;
                uint8_t px = pc->plane[lin & 3][(lin >> 2) & 0xFFFF];
                ziel[y * bw + x] = vm_vga_farbe(pc, px);
            }
        } else {
            for (int y = 0; y < bh; y++) for (int x = 0; x < bw; x++) {
                uint32_t o = ((uint32_t)start + (uint32_t)y * (uint32_t)stride + (uint32_t)(x >> 2)) & 0xFFFF;
                ziel[y * bw + x] = vm_vga_farbe(pc, pc->plane[x & 3][o]);
            }
        }
        return 1;
    }
    for (int y = 0; y < bh; y++) {                          /* 16 Farben, vier Ebenen */
        const uint32_t zeile = ((uint32_t)start + (uint32_t)y * (uint32_t)stride) & 0xFFFF;
        for (int x = 0; x < bw; x++) {
            uint32_t o = (zeile + (uint32_t)(x >> 3)) & 0xFFFF; int bit = 7 - (x & 7);
            int v = ((pc->plane[0][o] >> bit) & 1) | (((pc->plane[1][o] >> bit) & 1) << 1) | (((pc->plane[2][o] >> bit) & 1) << 2) | (((pc->plane[3][o] >> bit) & 1) << 3);
            v &= pc->ac[0x12] & 0xF;
            ziel[y * bw + x] = vm_vga_farbe(pc, vm_vga_ac_farbe(pc, v));
        }
    }
    return 1;
}
