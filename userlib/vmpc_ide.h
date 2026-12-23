/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
#ifndef VMPC_IDE_H
#define VMPC_IDE_H
/*
 * vmpc_ide.h - IDE-Steuerung (ATA/ATAPI) auf Registerebene wie beim Intel PIIX3 (PCI Geraet 1, Funktion 1):
 *   primaerer Kanal   0x1F0-0x1F7 / 0x3F6, IRQ 14: Master = Festplatte C: (lw 2), Slave = lw 3
 *   sekundaerer Kanal 0x170-0x177 / 0x376, IRQ 15: Master = CD-Laufwerk (lw 5, ATAPI), Slave = lw 4
 *   Busmaster-DMA ueber 16 Ports ab BAR4 (Standard 0xC040).
 * Befehle laufen ohne Verzoegerung ab. Unterstuetzt: IDENTIFY, PIO/DMA lesen und schreiben (28 und 48 Bit, CHS),
 * READ/WRITE MULTIPLE, PACKET (ATAPI, PIO und DMA), Zurücksetzen, Diagnose und die uebliche "nichts zu tun"-Befehle.
 */
#define VM_IDE_BM_STD 0xC040u
static const int vm_ide_lwtab[2][2] = { { 2, 3 }, { 5, 4 } };

static int vm_ide_lw(vm_pc* pc, int k, int dr) { int l = vm_ide_lwtab[k][dr]; return pc->lw[l].vorhanden ? l : -1; }
static int vm_ide_cd(int lw) { return lw == VM_CD_LW; }
static uint32_t vm_ide_bar(vm_pc* pc) { uint8_t* c = pc->pci_cfg[3]; return ((uint32_t)c[0x20] | ((uint32_t)c[0x21] << 8)) & 0xFFF0u; }

static void vm_ide_irq(vm_pc* pc, int k) { if (!(pc->ide[k].ctl & 2)) vm_irq_heben(pc, 14 + k); }
static vm_ide_reg* vm_ide_rg(vm_ide_k* c) { return &c->r[(c->dev >> 4) & 1]; }

static void vm_ide_signatur(vm_pc* pc, int k) {
    vm_ide_k* c = &pc->ide[k];
    for (int dr = 0; dr < 2; dr++) {
        vm_ide_reg* r = &c->r[dr]; int lw = vm_ide_lw(pc, k, dr);
        r->nsect = 1; r->lbal = 1; r->err = 1; r->lbam = 0; r->lbah = 0; r->status = lw < 0 ? 0 : 0x50;
        if (lw >= 0 && vm_ide_cd(lw)) { r->lbam = 0x14; r->lbah = 0xEB; r->status = 0x00; }
    }
}
static void vm_ide_zurueck(vm_pc* pc) {
    for (int k = 0; k < 2; k++) { pc->ide[k].dev = 0xA0; pc->ide[k].multi = 0; vm_ide_signatur(pc, k); }
    pc->pci_cfg[3][0x04] = 0; pc->pci_cfg[3][0x20] = (uint8_t)(VM_IDE_BM_STD | 1); pc->pci_cfg[3][0x21] = (uint8_t)(VM_IDE_BM_STD >> 8);
}
static void vm_ide_pci_aufbauen(vm_pc* pc) {
    uint8_t* a = pc->pci_cfg[3];
    a[0] = 0x86; a[1] = 0x80; a[2] = 0x10; a[3] = 0x70;          /* PIIX3 IDE */
    a[0x06] = 0x80; a[0x08] = 0x00; a[0x09] = 0x80; a[0x0A] = 0x01; a[0x0B] = 0x01; a[0x0E] = 0;   /* Massenspeicher/IDE, Busmaster */
    a[0x10] = 0xF1; a[0x11] = 0x01; a[0x14] = 0xF5; a[0x15] = 0x03; a[0x18] = 0x71; a[0x19] = 0x01; a[0x1C] = 0x75; a[0x1D] = 0x03;
    a[0x20] = (uint8_t)(VM_IDE_BM_STD | 1); a[0x21] = (uint8_t)(VM_IDE_BM_STD >> 8);
    a[0x3C] = 14; a[0x3D] = 0;
    a[0x40] = 0x00; a[0x41] = 0x80; a[0x42] = 0x00; a[0x43] = 0x80;  /* IDETIM: beide Kanaele freigegeben */
}

/* ---------------------------------------------------------------- Hilfen */
static void vm_ide_fehler(vm_pc* pc, int k, uint8_t err) {
    vm_ide_k* c = &pc->ide[k]; vm_ide_reg* r = vm_ide_rg(c);
    r->status = 0x51; r->err = err; c->modus = 0; c->dma_lauf = 0;
    vm_ide_irq(pc, k);
}
static void vm_ide_geo(vm_laufwerk* d, uint32_t* z, uint32_t* h, uint32_t* s) {
    *h = 16; *s = 63; uint32_t zz = d->sektoren / (16 * 63); if (zz > 16383) zz = 16383; if (zz < 1) zz = 1; *z = zz;
}
static uint64_t vm_ide_lba_lesen(vm_ide_k* c, vm_ide_reg* r, int ext, int lw_ok, vm_laufwerk* d, int* fehl) {
    *fehl = 0;
    if (ext) return (uint64_t)r->lbal | ((uint64_t)r->lbam << 8) | ((uint64_t)r->lbah << 16) | ((uint64_t)r->lbal_h << 24) | ((uint64_t)r->lbam_h << 32) | ((uint64_t)r->lbah_h << 40);
    if (c->dev & 0x40) return (uint64_t)r->lbal | ((uint64_t)r->lbam << 8) | ((uint64_t)r->lbah << 16) | ((uint64_t)(c->dev & 15) << 24);
    uint32_t z, h, s; vm_ide_geo(d, &z, &h, &s); (void)lw_ok;
    uint32_t cy = (uint32_t)r->lbam | ((uint32_t)r->lbah << 8), hh = c->dev & 15, ss = r->lbal;
    if (ss < 1 || ss > s || hh >= h || cy >= z) { *fehl = 1; return 0; }
    return ((uint64_t)cy * h + hh) * s + ss - 1;
}
static void vm_ide_reg_setzen(vm_ide_k* c, vm_ide_reg* r, uint64_t lba, uint32_t rest) {     /* Register nach Abschluss/Fortschritt */
    if (c->dev & 0x40) { r->lbal = (uint8_t)lba; r->lbam = (uint8_t)(lba >> 8); r->lbah = (uint8_t)(lba >> 16); c->dev = (uint8_t)((c->dev & 0xF0) | ((lba >> 24) & 15)); }
    r->nsect = (uint8_t)rest;
}

/* IDENTIFY DEVICE / IDENTIFY PACKET DEVICE */
static void vm_ide_identify(vm_pc* pc, int lw, uint16_t* w) {
    vm_laufwerk* d = &pc->lw[lw]; vm_nullen(w, 512);
    if (vm_ide_cd(lw)) {
        w[0] = 0x8580;
        vm_ata_text(w, 10, 10, "WIN95OSCD0001"); vm_ata_text(w, 23, 4, "1.0"); vm_ata_text(w, 27, 20, "Win95OS virtuelles CD-Laufwerk");
        w[49] = 0x0B00; w[53] = 0x0007; w[63] = 0x0007; w[64] = 0x0003; w[67] = 0x0078; w[68] = 0x0078;
        w[80] = 0x00F0; w[82] = 0x4014; w[83] = 0x4000; w[84] = 0x4000; w[85] = 0x4014; w[86] = 0x4000; w[87] = 0x4000; w[93] = 0x4000;
        return;
    }
    uint32_t z, h, s; vm_ide_geo(d, &z, &h, &s);
    w[0] = 0x0040; w[1] = (uint16_t)z; w[3] = (uint16_t)h; w[6] = (uint16_t)s;
    vm_ata_text(w, 10, 10, lw == 2 ? "WIN95OSVM0001" : lw == 3 ? "WIN95OSVM0002" : "WIN95OSVM0003");
    vm_ata_text(w, 23, 4, "1.0"); vm_ata_text(w, 27, 20, "Win95OS virtuelle Festplatte");
    w[47] = 0x8010; w[49] = 0x0B00; w[53] = 0x0007;
    w[54] = (uint16_t)z; w[55] = (uint16_t)h; w[56] = (uint16_t)s;
    uint32_t chs = z * h * s; w[57] = (uint16_t)chs; w[58] = (uint16_t)(chs >> 16);
    w[59] = pc->ide[0].multi ? (uint16_t)(0x0100 | pc->ide[0].multi) : 0x0100;
    uint32_t s28 = d->sektoren > 0x0FFFFFFFu ? 0x0FFFFFFFu : d->sektoren;
    w[60] = (uint16_t)s28; w[61] = (uint16_t)(s28 >> 16);
    w[63] = 0x0407; w[64] = 0x0003; w[65] = 0x0078; w[66] = 0x0078; w[67] = 0x0078; w[68] = 0x0078;
    w[80] = 0x00F0; w[82] = 0x4000; w[83] = 0x7400; w[84] = 0x4000; w[85] = 0x4000; w[86] = 0x7400; w[87] = 0x4000;
    w[93] = 0x4000; w[100] = (uint16_t)d->sektoren; w[101] = (uint16_t)(d->sektoren >> 16);
}

/* ---------------------------------------------------------------- Busmaster-DMA */
static int vm_ide_prd_daten(vm_pc* pc, int k, uint8_t* p, uint32_t n, int zum_gast) {
    vm_ide_k* c = &pc->ide[k];
    while (n) {
        if (!c->ent_rest) {
            if (c->ent_eot) return 0;
            if ((uint64_t)c->bm_prd + 8u * (c->prd_i + 1) > pc->ram_groesse) return 0;
            uint8_t* e = pc->ram + c->bm_prd + 8u * c->prd_i; c->prd_i++;
            uint32_t a; uint16_t l, f; __builtin_memcpy(&a, e, 4); __builtin_memcpy(&l, e + 4, 2); __builtin_memcpy(&f, e + 6, 2);
            c->ent_adr = a; c->ent_rest = l ? l : 65536u; c->ent_eot = (uint8_t)(f >> 15);
        }
        uint32_t m = n < c->ent_rest ? n : c->ent_rest;
        if ((uint64_t)c->ent_adr + m > pc->ram_groesse) return 0;
        if (zum_gast) __builtin_memcpy(pc->ram + c->ent_adr, p, m); else __builtin_memcpy(p, pc->ram + c->ent_adr, m);
        c->ent_adr += m; c->ent_rest -= m; p += m; n -= m;
    }
    return 1;
}
static void vm_ide_dma_ende(vm_pc* pc, int k, int ok) {
    vm_ide_k* c = &pc->ide[k]; vm_ide_reg* r = vm_ide_rg(c);
    c->dma_lauf = 0; c->modus = 0;
    int pa = c->pa_art; c->pa_art = 0;
    c->bm_st = (uint8_t)((c->bm_st & ~1) | 4 | (ok ? 0 : 2));
    c->bm_cmd &= (uint8_t)~1;
    if (ok) { r->status = 0x50; r->nsect = pa ? 3 : 0; } else { r->status = 0x51; r->err = 0x04; }
    vm_ide_irq(pc, k);
}
static void vm_ide_dma_los(vm_pc* pc, int k) {                  /* Busmaster gestartet, Befehl wartet */
    vm_ide_k* c = &pc->ide[k]; vm_ide_reg* r = vm_ide_rg(c);
    int lw = vm_ide_lw(pc, k, (c->dev >> 4) & 1);
    c->prd_i = 0; c->ent_rest = 0; c->ent_eot = 0;
    if (lw < 0) { vm_ide_dma_ende(pc, k, 0); return; }
    if (c->pa_art) {                                             /* ATAPI-Daten (nur Lesen von CD) */
        uint32_t fertig = 0;
        while (fertig < c->pa_rest) {
            uint32_t m = c->pa_rest - fertig; if (m > 65536) m = 65536;
            if (c->pa_len == 1) {                               /* CD-Sektoren von der Abbilddatei */
                if (!pc->disk_lesen(pc->host, VM_CD_LW, c->pa_lba * 4u + (c->pa_off + fertig) / 512u, m / 512u, c->buf)) { vm_ide_dma_ende(pc, k, 0); return; }
            } else __builtin_memcpy(c->buf, c->resp + c->pa_off + fertig, m);
            if (!vm_ide_prd_daten(pc, k, c->buf, m, 1)) { vm_ide_dma_ende(pc, k, 0); return; }
            fertig += m;
        }
        c->pa_rest = 0; vm_ide_dma_ende(pc, k, 1); return;
    }
    vm_laufwerk* d = &pc->lw[lw];
    while (c->rest) {
        uint32_t n = c->rest > 128 ? 128 : c->rest;
        if (c->lba + n > d->sektoren) { vm_ide_dma_ende(pc, k, 0); return; }
        if (c->wr) {
            if (!vm_ide_prd_daten(pc, k, c->buf, n * 512, 0)) { vm_ide_dma_ende(pc, k, 0); return; }
            if (!pc->disk_schreiben(pc->host, lw, (uint32_t)c->lba, n, c->buf)) { vm_ide_dma_ende(pc, k, 0); return; }
        } else {
            if (!pc->disk_lesen(pc->host, lw, (uint32_t)c->lba, n, c->buf)) { vm_ide_dma_ende(pc, k, 0); return; }
            if (!vm_ide_prd_daten(pc, k, c->buf, n * 512, 1)) { vm_ide_dma_ende(pc, k, 0); return; }
        }
        c->lba += n; c->rest -= n;
    }
    vm_ide_reg_setzen(c, r, c->lba, 0);
    vm_ide_dma_ende(pc, k, 1);
}

/* ---------------------------------------------------------------- PIO-Blockuebertragung */
static void vm_ide_lese_block(vm_pc* pc, int k, int lw) {
    vm_ide_k* c = &pc->ide[k]; vm_ide_reg* r = vm_ide_rg(c);
    uint32_t blk = c->cmd == 0xC4 ? (c->multi ? c->multi : 1u) : 1u;
    uint32_t n = c->rest < blk ? c->rest : blk;
    if (c->lba + n > pc->lw[lw].sektoren || !pc->disk_lesen(pc->host, lw, (uint32_t)c->lba, n, c->buf)) { vm_ide_fehler(pc, k, 0x40); return; }
    c->len = n * 512; c->pos = 0; c->lba += n; c->rest -= n; r->status = 0x58; c->modus = 1;
    vm_ide_reg_setzen(c, r, c->lba, c->rest);
    vm_ide_irq(pc, k);
}
static void vm_ide_schreib_block(vm_pc* pc, int k) {            /* Puffer fuer den naechsten Block vorbereiten */
    vm_ide_k* c = &pc->ide[k]; vm_ide_reg* r = vm_ide_rg(c);
    uint32_t blk = c->cmd == 0xC5 ? (c->multi ? c->multi : 1u) : 1u;
    uint32_t n = c->rest < blk ? c->rest : blk;
    c->len = n * 512; c->pos = 0; r->status = 0x58; c->modus = 2;
}

/* ATAPI: naechstes Stueck Daten fuer den Host bereitstellen (PIO) oder Befehl beenden */
static void vm_ide_pa_ende(vm_pc* pc, int k) {
    vm_ide_k* c = &pc->ide[k]; vm_ide_reg* r = vm_ide_rg(c);
    c->modus = 0; r->status = 0x50; r->nsect = 3; r->lbam = 0; r->lbah = 0; c->pa_art = 0;
    vm_ide_irq(pc, k);
}
static void vm_ide_pa_stueck(vm_pc* pc, int k) {
    vm_ide_k* c = &pc->ide[k]; vm_ide_reg* r = vm_ide_rg(c);
    if (!c->pa_rest) { vm_ide_pa_ende(pc, k); return; }
    uint32_t lim = (uint32_t)r->lbam | ((uint32_t)r->lbah << 8);
    if (lim == 0 || lim == 0xFFFF) lim = 0xFFFE;
    if (lim >= 2048) lim &= ~2047u; else lim &= ~1u;
    if (!lim) lim = 2;
    uint32_t n = c->pa_rest < lim ? c->pa_rest : lim;
    if (c->pa_len == 1) {
        if (!pc->disk_lesen(pc->host, VM_CD_LW, c->pa_lba * 4u + c->pa_off / 512u, (n + 511) / 512u, c->buf)) { vm_cd_sense(pc, 3, 0x11, 0); vm_ide_fehler(pc, k, 0x30); return; }
    } else __builtin_memcpy(c->buf, c->resp + c->pa_off, n);
    c->pa_off += n; c->pa_rest -= n;
    c->len = n; c->pos = 0; c->modus = 4;
    r->lbam = (uint8_t)n; r->lbah = (uint8_t)(n >> 8); r->nsect = 2; r->status = 0x58;
    vm_ide_irq(pc, k);
}
static void vm_ide_paket(vm_pc* pc, int k) {
    vm_ide_k* c = &pc->ide[k]; vm_ide_reg* r = vm_ide_rg(c);
    const uint8_t* cdb = c->cdb;
    int dma = c->dma_flag;
    c->pa_art = 0; c->pa_rest = 0; c->pa_off = 0; c->pa_len = 0;
    int v = vm_cd_paket(pc, cdb, c->resp, 512);
    if (v < 0) {
        r->err = (uint8_t)(pc->cd_sense[0] << 4); r->status = 0x51; r->nsect = 3; c->modus = 0;
        vm_ide_irq(pc, k); return;
    }
    uint32_t n = 0;
    if (v >= 0x40000000) {
        n = (uint32_t)(v - 0x40000000);
        c->pa_lba = ((uint32_t)cdb[2] << 24) | ((uint32_t)cdb[3] << 16) | ((uint32_t)cdb[4] << 8) | cdb[5]; c->pa_len = 1;
    } else if (v > 0) {
        uint32_t al = ((uint32_t)cdb[7] << 8) | cdb[8]; n = (uint32_t)v;
        if (cdb[0] == 0x12 || cdb[0] == 0x03) al = cdb[4]; else if (cdb[0] == 0x1A) al = cdb[4]; else if (cdb[0] == 0x25) al = 8;
        if (al && al < n) n = al;
        c->pa_len = 0;
    }
    if (!n) { vm_ide_pa_ende(pc, k); return; }
    c->pa_rest = n; c->pa_art = 1;
    if (dma) { c->modus = 5; r->status = 0x58; if (c->bm_cmd & 1) vm_ide_dma_los(pc, k); return; }
    vm_ide_pa_stueck(pc, k);
}

/* ---------------------------------------------------------------- Befehle */
static void vm_ide_befehl(vm_pc* pc, int k, uint8_t cmd) {
    vm_ide_k* c = &pc->ide[k]; vm_ide_reg* r = vm_ide_rg(c);
    int dr = (c->dev >> 4) & 1, lw = vm_ide_lw(pc, k, dr);
    if (lw < 0) return;
    int cd = vm_ide_cd(lw);
    vm_laufwerk* d = &pc->lw[lw];
    c->cmd = cmd; c->dma_lauf = 0; c->pa_art = 0; c->modus = 0; r->err = 0;
    c->dma_flag = r->feat & 1;
    if (cd && cmd != 0xA0 && cmd != 0xA1 && cmd != 0x08 && cmd != 0x90 && cmd != 0xEF && cmd != 0xE7 && cmd != 0xE0 && cmd != 0xE1 && cmd != 0xE5 && cmd != 0xE3 && cmd != 0xE2 && cmd != 0x00) {
        if (cmd == 0xEC) { r->lbam = 0x14; r->lbah = 0xEB; r->nsect = 1; r->lbal = 1; }       /* ATAPI antwortet auf IDENTIFY mit der Signatur und bricht ab */
        vm_ide_fehler(pc, k, 0x04); return;
    }
    switch (cmd) {
    case 0xEC: case 0xA1: {                              /* IDENTIFY (PACKET) DEVICE */
        if ((cmd == 0xA1) != cd) { vm_ide_fehler(pc, k, 0x04); return; }
        { uint16_t w[256]; vm_ide_identify(pc, lw, w); __builtin_memcpy(c->buf, w, 512); }
        c->len = 512; c->pos = 0; c->rest = 0; r->status = 0x58; c->modus = 1; vm_ide_irq(pc, k); return; }
    case 0x20: case 0x21: case 0x24: case 0xC4: case 0x30: case 0x31: case 0x34: case 0xC5:
    case 0xC8: case 0xCA: case 0x25: case 0x35: {
        int ext = (cmd == 0x24 || cmd == 0x34 || cmd == 0x25 || cmd == 0x35);
        int wr = (cmd == 0x30 || cmd == 0x31 || cmd == 0x34 || cmd == 0xC5 || cmd == 0xCA || cmd == 0x35);
        int dma = (cmd == 0xC8 || cmd == 0xCA || cmd == 0x25 || cmd == 0x35);
        if ((cmd == 0xC4 || cmd == 0xC5) && !c->multi) { vm_ide_fehler(pc, k, 0x04); return; }
        int fehl;
        uint64_t lba = vm_ide_lba_lesen(c, r, ext, 1, d, &fehl);
        uint32_t cnt = ext ? ((uint32_t)r->nsect | ((uint32_t)r->nsect_h << 8)) : r->nsect;
        if (!cnt) cnt = ext ? 65536u : 256u;
        if (fehl || lba + cnt > d->sektoren) { vm_ide_fehler(pc, k, 0x10); return; }
        if (wr && d->nur_lesen) { vm_ide_fehler(pc, k, 0x04); return; }
        c->lba = lba; c->rest = cnt; c->wr = (uint8_t)wr;
        if (dma) { c->modus = 5; c->pa_art = 0; r->status = 0x58; if (c->bm_cmd & 1) vm_ide_dma_los(pc, k); return; }
        if (wr) vm_ide_schreib_block(pc, k); else vm_ide_lese_block(pc, k, lw);
        return; }
    case 0xA0:                                           /* PACKET */
        c->len = 12; c->pos = 0; c->modus = 3; r->status = 0x58; r->nsect = 1; return;
    case 0x08:                                           /* DEVICE RESET (ATAPI) */
        vm_ide_signatur(pc, k); return;
    case 0x90: vm_ide_signatur(pc, k); r->err = 1; r->status = 0x50; vm_ide_irq(pc, k); return;
    case 0xC6: if (r->nsect > 16 || (r->nsect & (r->nsect - 1))) { vm_ide_fehler(pc, k, 0x04); return; }
        c->multi = r->nsect; r->status = 0x50; vm_ide_irq(pc, k); return;
    case 0xF8: case 0x27: {                              /* READ NATIVE MAX ADDRESS */
        uint64_t m = d->sektoren - 1;
        r->lbal = (uint8_t)m; r->lbam = (uint8_t)(m >> 8); r->lbah = (uint8_t)(m >> 16);
        if (cmd == 0x27) { r->lbal_h = (uint8_t)(m >> 24); r->lbam_h = (uint8_t)(m >> 32); r->lbah_h = (uint8_t)(m >> 40); }
        else c->dev = (uint8_t)((c->dev & 0xF0) | ((m >> 24) & 15));
        r->status = 0x50; vm_ide_irq(pc, k); return; }
    case 0xE5: case 0x98: r->nsect = 0xFF; r->status = 0x50; vm_ide_irq(pc, k); return;
    case 0xE7: case 0xEA: case 0xEF: case 0x91: case 0xE0: case 0xE1: case 0xE2: case 0xE3: case 0xE6: case 0x70: case 0x00:
    case 0x10: case 0x11: case 0x12: case 0x13: case 0x14: case 0x15: case 0x16: case 0x17: case 0x18: case 0x19: case 0x1A: case 0x1B: case 0x1C: case 0x1D: case 0x1E: case 0x1F:
    case 0x40: case 0x41: case 0x42: case 0xB0:
        if (cmd == 0xB0) { vm_ide_fehler(pc, k, 0x04); return; }
        r->status = 0x50; vm_ide_irq(pc, k); return;
    default: vm_ide_fehler(pc, k, 0x04); return;
    }
}

/* ---------------------------------------------------------------- Registerzugriff */
static uint32_t vm_ide_daten_lesen(vm_pc* pc, int k, int sz) {
    vm_ide_k* c = &pc->ide[k]; vm_ide_reg* r = vm_ide_rg(c);
    if (c->modus != 1 && c->modus != 4) return 0xFFFFFFFFu;
    uint32_t v = 0;
    for (int i = 0; i < sz; i++) { v |= (uint32_t)(c->pos < c->len ? c->buf[c->pos] : 0) << (8 * i); c->pos++; }
    if (c->pos >= c->len) {
        if (c->modus == 4) { if (c->pa_rest) vm_ide_pa_stueck(pc, k); else vm_ide_pa_ende(pc, k); }
        else if (c->rest) { int lw = vm_ide_lw(pc, k, (c->dev >> 4) & 1); if (lw >= 0) vm_ide_lese_block(pc, k, lw); else vm_ide_fehler(pc, k, 4); }
        else { r->status = 0x50; c->modus = 0; }
    }
    return v;
}
static void vm_ide_daten_schreiben(vm_pc* pc, int k, uint32_t v, int sz) {
    vm_ide_k* c = &pc->ide[k]; vm_ide_reg* r = vm_ide_rg(c);
    if (c->modus != 2 && c->modus != 3) return;
    uint8_t* z = c->modus == 3 ? c->cdb : c->buf;
    for (int i = 0; i < sz; i++) { if (c->pos < (c->modus == 3 ? 12u : sizeof c->buf)) z[c->pos] = (uint8_t)(v >> (8 * i)); c->pos++; }
    if (c->pos < c->len) return;
    if (c->modus == 3) { r->status = 0x50; c->modus = 0; vm_ide_paket(pc, k); return; }
    int lw = vm_ide_lw(pc, k, (c->dev >> 4) & 1);
    uint32_t n = c->len / 512;
    if (lw < 0 || !pc->disk_schreiben(pc->host, lw, (uint32_t)c->lba, n, c->buf)) { vm_ide_fehler(pc, k, 0x40); return; }
    c->lba += n; c->rest -= n; vm_ide_reg_setzen(c, r, c->lba, c->rest);
    if (c->rest) { vm_ide_schreib_block(pc, k); vm_ide_irq(pc, k); }
    else { r->status = 0x50; c->modus = 0; vm_ide_irq(pc, k); }
}
/* o: 0 Daten, 1..7 Register; 8 = Steuerregister/Alternativstatus */
static uint8_t vm_ide_lesen(vm_pc* pc, int k, int o) {
    vm_ide_k* c = &pc->ide[k]; vm_ide_reg* r = vm_ide_rg(c);
    int lw = vm_ide_lw(pc, k, (c->dev >> 4) & 1);
    int hob = c->ctl & 0x80;
    if (lw < 0 && o != 6) return 0x00;
    switch (o) {
    case 0: return (uint8_t)vm_ide_daten_lesen(pc, k, 1);
    case 1: return r->err;
    case 2: return hob ? r->nsect_h : r->nsect;
    case 3: return hob ? r->lbal_h : r->lbal;
    case 4: return hob ? r->lbam_h : r->lbam;
    case 5: return hob ? r->lbah_h : r->lbah;
    case 6: return c->dev | 0xA0;
    case 7: return r->status;
    case 8: return r->status;
    }
    return 0xFF;
}
static void vm_ide_schreiben(vm_pc* pc, int k, int o, uint8_t v) {
    vm_ide_k* c = &pc->ide[k]; vm_ide_reg* r = vm_ide_rg(c);
    switch (o) {
    case 0: vm_ide_daten_schreiben(pc, k, v, 1); return;
    case 1: r->feat_h = r->feat; r->feat = v; return;
    case 2: r->nsect_h = r->nsect; r->nsect = v; return;
    case 3: r->lbal_h = r->lbal; r->lbal = v; return;
    case 4: r->lbam_h = r->lbam; r->lbam = v; return;
    case 5: r->lbah_h = r->lbah; r->lbah = v; return;
    case 6: c->dev = v | 0xA0; return;
    case 7: vm_ide_befehl(pc, k, v); return;
    case 8: {
        uint8_t alt = c->ctl; c->ctl = v;
        if ((v & 4) && !(alt & 4)) { c->modus = 0; for (int i = 0; i < 2; i++) { c->r[i].status = 0x80; } }
        if (!(v & 4) && (alt & 4)) { c->modus = 0; vm_ide_signatur(pc, k); c->dev = 0xA0; }
        return; }
    }
}

/* Busmaster-Register: 16 Ports ab BAR4 */
static uint8_t vm_ide_bm_lesen(vm_pc* pc, int o) {
    int k = o >> 3; vm_ide_k* c = &pc->ide[k];
    switch (o & 7) {
    case 0: return c->bm_cmd;
    case 2: { uint8_t s = c->bm_st; return (uint8_t)(s | 0x60); }
    case 4: case 5: case 6: case 7: return (uint8_t)(c->bm_prd >> (8 * ((o & 7) - 4)));
    }
    return 0;
}
static void vm_ide_bm_schreiben(vm_pc* pc, int o, uint8_t v) {
    int k = o >> 3; vm_ide_k* c = &pc->ide[k];
    switch (o & 7) {
    case 0: {
        uint8_t alt = c->bm_cmd; c->bm_cmd = v & 9;
        if ((v & 1) && !(alt & 1)) { c->bm_st |= 1; if (c->modus == 5) vm_ide_dma_los(pc, k); }
        if (!(v & 1) && (alt & 1)) c->bm_st &= (uint8_t)~1;
        break; }
    case 2: c->bm_st = (uint8_t)((c->bm_st & ~0x60) | (v & 0x60)); c->bm_st &= (uint8_t)~(v & 6); break;
    case 4: case 5: case 6: case 7: {
        int sh = 8 * ((o & 7) - 4); uint32_t m = 0xFFu << sh; if ((o & 7) == 4) m &= ~3u;
        c->bm_prd = (c->bm_prd & ~m) | (((uint32_t)v << sh) & m); break; }
    }
}

/* Port-Verteiler: liefert 1, wenn der Port zur IDE-Steuerung gehoert */
static int vm_ide_port(vm_pc* pc, uint16_t p, int* k, int* o) {
    if (!pc->ide_modus) return 0;
    if (p >= 0x1F0 && p <= 0x1F7) { *k = 0; *o = p - 0x1F0; return 1; }
    if (p >= 0x170 && p <= 0x177) { *k = 1; *o = p - 0x170; return 1; }
    if (p == 0x3F6) { *k = 0; *o = 8; return 1; }
    if (p == 0x376) { *k = 1; *o = 8; return 1; }
    return 0;
}
static int vm_ide_bm_port(vm_pc* pc, uint16_t p, int* o) {
    if (!pc->ide_modus || !(pc->pci_cfg[3][4] & 1)) return 0;
    uint32_t b = vm_ide_bar(pc);
    if (!b || p < b || p >= b + 16u) return 0;
    *o = p - b; return 1;
}
#endif
