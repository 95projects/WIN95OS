/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
#ifndef VMPC_FDC_H
#define VMPC_FDC_H
/*
 * vmpc_fdc.h - 8237-DMA-Controller (Kanaele 0-3) und Diskettencontroller (82077AA) auf Registerebene.
 * Ports 0x3F0-0x3F5 und 0x3F7, IRQ 6, DMA-Kanal 2. Laufwerke A:/B: sind lw[0] und lw[1].
 * Die Befehle laufen sofort ab (keine Seek-/Rotationszeiten); die Ergebnisbytes stehen danach bereit.
 */

/* ================================================================ DMA 8237 */
static int vm_dma_kanal_seite(uint16_t p) {               /* Seitenregister -> Kanal, sonst -1 */
    switch (p) { case 0x87: return 0; case 0x83: return 1; case 0x81: return 2; case 0x82: return 3; }
    return -1;
}
static uint8_t vm_dma_lesen(vm_pc* pc, uint16_t p) {
    vm_dma8237* d = &pc->dma;
    if (p < 0x08) {
        int k = p >> 1; uint16_t v = (p & 1) ? d->cnt[k] : d->adr[k];
        uint8_t r = d->ff ? (uint8_t)(v >> 8) : (uint8_t)v; d->ff ^= 1; return r;
    }
    switch (p) {
    case 0x08: { uint8_t s = d->status; d->status &= 0xF0; return s; }
    case 0x0D: return 0;
    case 0x0F: return d->maske | 0xF0;
    }
    return 0;
}
static void vm_dma_schreiben(vm_pc* pc, uint16_t p, uint8_t v) {
    vm_dma8237* d = &pc->dma;
    if (p < 0x08) {
        int k = p >> 1; uint16_t* z = (p & 1) ? &d->cnt[k] : &d->adr[k];
        if (d->ff) *z = (uint16_t)((*z & 0x00FF) | (v << 8)); else *z = (uint16_t)((*z & 0xFF00) | v);
        d->ff ^= 1; d->badr[p >> 1] = d->adr[p >> 1]; d->bcnt[p >> 1] = d->cnt[p >> 1]; return;
    }
    switch (p) {
    case 0x08: d->cmd = v; break;
    case 0x0A: if (v & 4) d->maske |= (uint8_t)(1 << (v & 3)); else d->maske &= (uint8_t)~(1 << (v & 3)); break;
    case 0x0B: d->mode[v & 3] = v; break;
    case 0x0C: d->ff = 0; break;
    case 0x0D: d->ff = 0; d->maske = 0x0F; d->status = 0; d->cmd = 0; break;
    case 0x0E: d->maske = 0; break;
    case 0x0F: d->maske = v & 15; break;
    }
}
/* Ueberragung ueber Kanal k. zum_ram = 1: Geraet -> Speicher. Liefert die Zahl der uebertragenen Bytes; *tc = Endestand erreicht */
static uint32_t vm_dma_uebertragen(vm_pc* pc, int k, uint8_t* puf, uint32_t n, int zum_ram, int* tc) {
    vm_dma8237* d = &pc->dma;
    uint32_t frei = (uint32_t)d->cnt[k] + 1, m = n < frei ? n : frei;
    uint32_t adr = ((uint32_t)d->page[k] << 16) | d->adr[k];
    int dec = (d->mode[k] >> 5) & 1;
    *tc = 0;
    if (!dec && (uint64_t)adr + m > pc->ram_groesse) return 0;
    for (uint32_t i = 0; i < m; i++) {
        uint32_t a = dec ? adr - i : adr + i;
        if (a >= pc->ram_groesse) return i;
        if (zum_ram) pc->ram[a] = puf[i]; else puf[i] = pc->ram[a];
    }
    d->adr[k] = (uint16_t)(dec ? d->adr[k] - m : d->adr[k] + m);
    d->cnt[k] = (uint16_t)(d->cnt[k] - m);
    if (m == frei) { *tc = 1; d->status |= (uint8_t)(1 << k); d->cnt[k] = 0xFFFF; }
    return m;
}

/* ================================================================ Diskettencontroller */
#define VM_FDC_IRQ 6
static void vm_fdc_irq(vm_pc* pc) { if (pc->fdc.dor & 8) vm_irq_heben(pc, VM_FDC_IRQ); }
static void vm_fdc_pend(vm_pc* pc, uint8_t st0, uint8_t pcn) {
    vm_fdc* f = &pc->fdc;
    if (f->pend_n < 4) { f->pend_st0[f->pend_n] = st0; f->pend_pcn[f->pend_n] = pcn; f->pend_n++; }
    vm_fdc_irq(pc);
}
static void vm_fdc_zurueck(vm_pc* pc, int mit_irq) {
    vm_fdc* f = &pc->fdc;
    f->phase = 0; f->nbyte = 0; f->nres = 0; f->kres = 0; f->pend_n = 0;
    for (int i = 0; i < 4; i++) f->pcn[i] = 0;
    if (mit_irq) { for (int i = 0; i < 4; i++) { f->pend_st0[i] = (uint8_t)(0xC0 | i); f->pend_pcn[i] = 0; } f->pend_n = 4; vm_fdc_irq(pc); }
}

static int vm_fdc_parlen(uint8_t b) {
    switch (b) {
    case 0x94: return 0;                                      /* LOCK */
    }
    switch (b & 0x1F) {
    case 0x03: return 2; case 0x04: return 1; case 0x05: case 0x06: case 0x09: case 0x0C: case 0x11: case 0x16: case 0x19: case 0x1D: return 8;
    case 0x07: return 1; case 0x08: return 0; case 0x0A: return 1; case 0x0D: return 5; case 0x0E: return 0; case 0x0F: return 2;
    case 0x10: return 0; case 0x12: return 1; case 0x13: return 3; case 0x14: return 0; case 0x18: return 0;
    }
    return -1;
}
static void vm_fdc_res(vm_fdc* f, const uint8_t* r, int n) {
    for (int i = 0; i < n; i++) f->res[i] = r[i];
    f->nres = (uint8_t)n; f->kres = 0; f->phase = n ? 2 : 0;
}
static int vm_fdc_lage(vm_pc* pc, int lw, int c, int h, int r, uint32_t* lba) {    /* CHS -> Sektornummer, 0 = ungueltig */
    vm_laufwerk* d = &pc->lw[lw];
    if (!d->vorhanden || r < 1 || (uint32_t)r > d->spt || (uint32_t)h >= d->koepfe || (uint32_t)c >= d->zyl) return 0;
    *lba = ((uint32_t)c * d->koepfe + (uint32_t)h) * d->spt + (uint32_t)r - 1; return 1;
}
static void vm_fdc_daten(vm_pc* pc) {                       /* READ/WRITE DATA, VERIFY */
    vm_fdc* f = &pc->fdc;
    int schreib = (f->cmd & 0x1F) == 0x05 || (f->cmd & 0x1F) == 0x09;
    int verify = (f->cmd & 0x1F) == 0x16;
    int mt = (f->cmd >> 7) & 1;
    int drv = f->par[0] & 3, h = (f->par[0] >> 2) & 1, c = f->par[1], hh = f->par[2], r = f->par[3], n = f->par[4], eot = f->par[5];
    uint8_t st0 = (uint8_t)((h << 2) | drv), st1 = 0, st2 = 0;
    uint8_t res[7];
    int tc = 0, ok = 1;
    static uint8_t sek[512];
    if (drv > 1 || !pc->lw[drv].vorhanden || !(f->dor & (0x10 << drv))) { st0 |= 0x48; ok = 0; }
    else if (n != 2 || hh != h) { st0 |= 0x40; st1 |= 0x04; ok = 0; }
    else if (schreib && pc->lw[drv].nur_lesen) { st0 |= 0x40; st1 |= 0x02; ok = 0; }
    int fertig = 0;
    while (ok && !fertig) {
        uint32_t lba;
        if (!vm_fdc_lage(pc, drv, c, h, r, &lba)) { st0 |= 0x40; st1 |= 0x04; ok = 0; break; }
        if (verify) { tc = 0; }
        else if (schreib) {
            uint32_t m = vm_dma_uebertragen(pc, 2, sek, 512, 0, &tc);
            if (m < 512) { st0 |= 0x40; st1 |= 0x10; ok = 0; break; }                      /* Ueberlauf */
            if (!pc->disk_schreiben || !pc->disk_schreiben(pc->host, drv, lba, 1, sek)) { st0 |= 0x40; st1 |= 0x20; st2 |= 0x20; ok = 0; break; }
        } else {
            if (!pc->disk_lesen || !pc->disk_lesen(pc->host, drv, lba, 1, sek)) { st0 |= 0x40; st1 |= 0x20; st2 |= 0x20; ok = 0; break; }
            uint32_t m = vm_dma_uebertragen(pc, 2, sek, 512, 1, &tc);
            if (m < 512 && !tc) { st0 |= 0x40; st1 |= 0x10; ok = 0; break; }
        }
        /* naechster Sektor */
        if (r >= eot) {
            if (tc) { r = 1; if (mt && h == 0) h = 1; else { if (mt) h = 0; c++; } fertig = 1; }
            else if (mt && h == 0) { h = 1; r = 1; }
            else { st0 |= 0x40; st1 |= 0x80; r = 1; c++; if (mt) h = 0; fertig = 1; }       /* Spurende ohne Endesignal */
        } else { r++; if (tc) fertig = 1; }
    }
    res[0] = st0; res[1] = st1; res[2] = st2; res[3] = (uint8_t)c; res[4] = (uint8_t)h; res[5] = (uint8_t)r; res[6] = 2;
    vm_fdc_res(f, res, 7);
    vm_fdc_irq(pc);
}
static void vm_fdc_formatieren(vm_pc* pc) {
    vm_fdc* f = &pc->fdc;
    int drv = f->par[0] & 3, h = (f->par[0] >> 2) & 1, sc = f->par[2], fuell = f->par[4];
    uint8_t st0 = (uint8_t)((h << 2) | drv), st1 = 0;
    uint8_t res[7]; int tc;
    static uint8_t kopf[4 * 64], sek[512];
    if (drv > 1 || !pc->lw[drv].vorhanden || !(f->dor & (0x10 << drv))) st0 |= 0x48;
    else if (pc->lw[drv].nur_lesen) { st0 |= 0x40; st1 = 0x02; }
    else {
        vm_laufwerk* d = &pc->lw[drv];
        if (sc > 64) sc = 64;
        vm_dma_uebertragen(pc, 2, kopf, (uint32_t)sc * 4, 0, &tc);
        for (int i = 0; i < 512; i++) sek[i] = (uint8_t)fuell;
        for (int i = 0; i < sc; i++) {
            uint32_t lba; int sr = kopf[i * 4 + 2];
            if (vm_fdc_lage(pc, drv, f->pcn[drv] < d->zyl ? f->pcn[drv] : 0, h, sr, &lba)) pc->disk_schreiben(pc->host, drv, lba, 1, sek);
        }
    }
    res[0] = st0; res[1] = st1; res[2] = 0; res[3] = f->pcn[drv]; res[4] = (uint8_t)h; res[5] = 1; res[6] = 2;
    vm_fdc_res(f, res, 7);
    vm_fdc_irq(pc);
}
static void vm_fdc_ausfuehren(vm_pc* pc) {
    vm_fdc* f = &pc->fdc;
    uint8_t res[10]; int drv;
    switch (f->cmd & 0x1F) {
    case 0x03: f->spec[0] = f->par[0]; f->spec[1] = f->par[1]; f->phase = 0; break;
    case 0x04: drv = f->par[0] & 3;
        res[0] = (uint8_t)(0x28 | (f->pcn[drv] == 0 ? 0x10 : 0) | ((f->par[0] & 4)) | drv | (drv < 2 && pc->lw[drv].vorhanden && pc->lw[drv].nur_lesen ? 0x40 : 0) | (drv < 2 && pc->lw[drv].vorhanden ? 0x20 : 0));
        vm_fdc_res(f, res, 1); break;
    case 0x07: drv = f->par[0] & 3; f->pcn[drv] = 0; if (drv < 2) f->wechsel[drv] = 0; f->phase = 0;
        vm_fdc_pend(pc, (uint8_t)((drv >= 2 || !pc->lw[drv].vorhanden) ? (0x70 | drv) : (0x20 | drv)), 0); break;
    case 0x08:
        if (f->pend_n) {
            res[0] = f->pend_st0[0]; res[1] = f->pend_pcn[0];
            for (int i = 1; i < 4; i++) { f->pend_st0[i - 1] = f->pend_st0[i]; f->pend_pcn[i - 1] = f->pend_pcn[i]; }
            f->pend_n--;
            vm_fdc_res(f, res, 2);
        } else { res[0] = 0x80; vm_fdc_res(f, res, 1); }
        break;
    case 0x0F: drv = f->par[0] & 3; f->pcn[drv] = f->par[1]; if (drv < 2) f->wechsel[drv] = 0; f->phase = 0;
        vm_fdc_pend(pc, (uint8_t)(0x20 | (f->par[0] & 7)), f->par[1]); break;
    case 0x0A: {
        drv = f->par[0] & 3; int h = (f->par[0] >> 2) & 1;
        uint8_t st0 = (uint8_t)((h << 2) | drv);
        if (drv > 1 || !pc->lw[drv].vorhanden || !(f->dor & (0x10 << drv))) st0 |= 0x48;
        res[0] = st0; res[1] = 0; res[2] = 0; res[3] = f->pcn[drv]; res[4] = (uint8_t)h; res[5] = 1; res[6] = 2;
        vm_fdc_res(f, res, 7); vm_fdc_irq(pc); break; }
    case 0x05: case 0x06: case 0x09: case 0x0C: case 0x16: vm_fdc_daten(pc); break;
    case 0x0D: vm_fdc_formatieren(pc); break;
    case 0x0E: res[0] = f->pcn[0]; res[1] = f->pcn[1]; res[2] = f->pcn[2]; res[3] = f->pcn[3]; res[4] = f->spec[0]; res[5] = f->spec[1];
        res[6] = 0; res[7] = (uint8_t)((f->lock << 7) | f->perp); res[8] = f->cfg; res[9] = 0; vm_fdc_res(f, res, 10); break;
    case 0x10: res[0] = 0x90; vm_fdc_res(f, res, 1); break;
    case 0x12: f->perp = f->par[0]; f->phase = 0; break;
    case 0x13: f->cfg = f->par[1]; f->phase = 0; break;
    case 0x14: f->lock = (f->cmd == 0x94); res[0] = (uint8_t)(f->lock << 4); vm_fdc_res(f, res, 1); break;
    default: res[0] = 0x80; vm_fdc_res(f, res, 1); break;
    }
}
static uint8_t vm_fdc_lesen(vm_pc* pc, uint16_t p) {
    vm_fdc* f = &pc->fdc;
    switch (p) {
    case 0x3F0: case 0x3F1: return 0;
    case 0x3F2: return f->dor;
    case 0x3F3: return 0;
    case 0x3F4: return f->phase == 2 ? 0xD0 : (f->phase == 1 ? 0x90 : 0x80);
    case 0x3F5:
        if (f->phase != 2) return 0xFF;
        { uint8_t v = f->res[f->kres++]; if (f->kres >= f->nres) { f->phase = 0; f->nres = 0; } return v; }
    case 0x3F7: { int d = f->dor & 3; return (uint8_t)((d < 2 && f->wechsel[d]) ? 0x80 : 0); }
    }
    return 0xFF;
}
static void vm_fdc_schreiben(vm_pc* pc, uint16_t p, uint8_t v) {
    vm_fdc* f = &pc->fdc;
    switch (p) {
    case 0x3F2: {
        uint8_t alt = f->dor; f->dor = v;
        if (!(v & 4)) { f->phase = 0; f->pend_n = 0; }
        else if (!(alt & 4)) vm_fdc_zurueck(pc, 1);
        break; }
    case 0x3F4:
        f->dsr = v;
        if (v & 0x80) vm_fdc_zurueck(pc, 1);
        break;
    case 0x3F5:
        if (!(f->dor & 4)) return;
        if (f->phase == 2) return;
        if (f->phase == 0) {
            int n = vm_fdc_parlen(v);
            f->cmd = v; f->nbyte = 0; f->nerw = 0;
            if (n < 0) { uint8_t r = 0x80; vm_fdc_res(f, &r, 1); return; }
            f->nerw = (uint8_t)n;
            if (n == 0) vm_fdc_ausfuehren(pc); else f->phase = 1;
        } else {
            f->par[f->nbyte++] = v;
            if (f->nbyte >= f->nerw) vm_fdc_ausfuehren(pc);
        }
        break;
    case 0x3F7: break;
    }
}
#endif
