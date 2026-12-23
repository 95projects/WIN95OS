/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
#ifndef VMPC_PLAT_H
#define VMPC_PLAT_H
/*
 * vmpc_plat.h - Plattform fuer 64-Bit-Gaeste: serielle Schnittstelle (16550A), PCI-Konfigurationsraum (Mechanismus 1),
 * AHCI-Festplattensteuerung (ein Anschluss) und der Direktstart eines Linux-Kerns (bzImage) mit Startparametern.
 */

#define VM_AHCI_BAR_STD 0xFEBF0000u
#define VM_AHCI_IRQ     11
#define VM_AHCI_LW      2               /* Laufwerk C: der VM */

/* ================================================================ serielle Schnittstelle 16550A (COM1) */
static void vm_ser_aktualisieren(vm_pc* pc) {
    /* IRQ 4 wird als Flanke gehoben, wenn eine freigeschaltete Ursache neu auftritt */
    if (pc->ser.thre_pend && (pc->ser.ier & 2)) vm_irq_heben(pc, 4);
    else if (pc->ser.in_n && (pc->ser.ier & 1)) vm_irq_heben(pc, 4);
}
static uint8_t vm_ser_lesen(vm_pc* pc, int r) {
    int dlab = (pc->ser.lcr >> 7) & 1;
    switch (r) {
    case 0:
        if (dlab) return pc->ser.dll;
        if (pc->ser.in_n) {
            uint8_t v = pc->ser.in[0];
            for (int i = 1; i < pc->ser.in_n; i++) pc->ser.in[i - 1] = pc->ser.in[i];
            pc->ser.in_n--;
            return v;
        }
        return 0;
    case 1: return dlab ? pc->ser.dlm : pc->ser.ier;
    case 2: {
        uint8_t fifo = (pc->ser.fcr & 1) ? 0xC0 : 0;
        if ((pc->ser.ier & 1) && pc->ser.in_n) return (uint8_t)(fifo | 0x04);
        if ((pc->ser.ier & 2) && pc->ser.thre_pend) { pc->ser.thre_pend = 0; return (uint8_t)(fifo | 0x02); }
        return (uint8_t)(fifo | 0x01); }
    case 3: return pc->ser.lcr;
    case 4: return pc->ser.mcr;
    case 5: return (uint8_t)(0x60 | (pc->ser.in_n ? 1 : 0));
    case 6:
        if (pc->ser.mcr & 0x10) {                       /* Schleife: MCR-Ausgaenge erscheinen als Eingaenge */
            uint8_t m = pc->ser.mcr;
            return (uint8_t)(((m & 1) << 5) | ((m & 2) << 3) | ((m & 4) << 4) | ((m & 8) << 4));
        }
        return 0xB0;                                    /* DCD, DSR, CTS */
    case 7: return pc->ser.scr;
    }
    return 0xFF;
}
static void vm_ser_schreiben(vm_pc* pc, int r, uint8_t v) {
    int dlab = (pc->ser.lcr >> 7) & 1;
    switch (r) {
    case 0:
        if (dlab) { pc->ser.dll = v; return; }
        if (pc->ser.mcr & 0x10) { if (pc->ser.in_n < 255) pc->ser.in[pc->ser.in_n++] = v; return; }     /* Schleife */
        pc->ser_aus[pc->ser_w++ & (sizeof pc->ser_aus - 1)] = v;
        pc->ser.thre_pend = 1; vm_ser_aktualisieren(pc);
        break;
    case 1:
        if (dlab) { pc->ser.dlm = v; return; }
        pc->ser.ier = v & 0x0F;
        if ((v & 2)) { pc->ser.thre_pend = 1; }
        vm_ser_aktualisieren(pc);
        break;
    case 2: pc->ser.fcr = v; if (v & 2) pc->ser.in_n = 0; break;
    case 3: pc->ser.lcr = v; break;
    case 4: pc->ser.mcr = v; break;
    case 7: pc->ser.scr = v; break;
    }
}
int vm_pc_seriell_lesen(vm_pc* pc, char* ziel, int max) {
    int n = 0;
    while (pc->ser_r != pc->ser_w && n < max) ziel[n++] = (char)pc->ser_aus[pc->ser_r++ & (sizeof pc->ser_aus - 1)];
    return n;
}
void vm_pc_seriell_senden(vm_pc* pc, int z) {
    if (pc->ser.in_n < 255) pc->ser.in[pc->ser.in_n++] = (uint8_t)z;
    vm_ser_aktualisieren(pc);
}

/* ================================================================ PCI */
static void vm_pci_aufbauen(vm_pc* pc) {
    for (int d = 0; d < 4; d++) vm_nullen(pc->pci_cfg[d], 256);
    uint8_t* h = pc->pci_cfg[0];                        /* Host-Bruecke (Intel 440FX) */
    h[0] = 0x86; h[1] = 0x80; h[2] = 0x37; h[3] = 0x12; h[0x0A] = 0x00; h[0x0B] = 0x06; h[0x0E] = 0;
    uint8_t* i = pc->pci_cfg[1];                        /* ISA-Bruecke (PIIX3) */
    i[0] = 0x86; i[1] = 0x80; i[2] = 0x00; i[3] = 0x70; i[0x0A] = 0x01; i[0x0B] = 0x06; i[0x0E] = 0;
    uint8_t* a = pc->pci_cfg[2];                        /* SATA-Steuerung im AHCI-Modus (Intel ICH9) */
    a[0] = 0x86; a[1] = 0x80; a[2] = 0x22; a[3] = 0x29; a[0x04] = 0x00; a[0x06] = 0x10; a[0x08] = 0x02;
    a[0x09] = 0x01; a[0x0A] = 0x06; a[0x0B] = 0x01; a[0x0E] = 0;
    a[0x24] = (uint8_t)VM_AHCI_BAR_STD; a[0x25] = (uint8_t)(VM_AHCI_BAR_STD >> 8);
    a[0x26] = (uint8_t)(VM_AHCI_BAR_STD >> 16); a[0x27] = (uint8_t)(VM_AHCI_BAR_STD >> 24);
    a[0x3C] = VM_AHCI_IRQ; a[0x3D] = 1;
    if (pc->ide_modus) { i[0x0E] = 0x80; vm_ide_pci_aufbauen(pc); }          /* ISA-Bruecke mit mehreren Funktionen: Funktion 1 = IDE */
}
static uint32_t vm_ahci_bar(vm_pc* pc) {
    uint8_t* a = pc->pci_cfg[2];
    return (uint32_t)a[0x24] | ((uint32_t)a[0x25] << 8) | ((uint32_t)a[0x26] << 16) | ((uint32_t)a[0x27] << 24);
}
static int vm_pci_idx(vm_pc* pc, uint32_t adr) {
    int bus = (adr >> 16) & 255, dev = (adr >> 11) & 31, fn = (adr >> 8) & 7;
    if (bus != 0) return -1;
    if (fn == 0) { if (dev == 2 && pc->ide_modus) return -1; return dev <= 2 ? dev : -1; }
    if (fn == 1 && dev == 1 && pc->ide_modus) return 3;
    return -1;
}
static uint8_t vm_pci_cfg8_lesen(vm_pc* pc, uint32_t adr, int off) {
    if (!(adr & 0x80000000u)) return 0xFF;
    int reg = (int)(adr & 0xFC) + off, dev = vm_pci_idx(pc, adr);
    if (dev < 0) return 0xFF;
    uint8_t v = pc->pci_cfg[dev][reg];
    if (dev == 2 && reg >= 0x24 && reg <= 0x27) {            /* BAR5: 4 KB groesse -> untere 12 Bit 0 */
        uint32_t b = vm_ahci_bar(pc) & 0xFFFFF000u;
        v = (uint8_t)(b >> (8 * (reg - 0x24)));
    }
    return v;
}
static void vm_pci_cfg8_schreiben(vm_pc* pc, uint32_t adr, int off, uint8_t v) {
    if (!(adr & 0x80000000u)) return;
    int reg = (int)(adr & 0xFC) + off, dev = vm_pci_idx(pc, adr);
    if (dev < 0) return;
    uint8_t* c = pc->pci_cfg[dev];
    if (dev == 3) {                                            /* IDE: Befehlsregister, BAR4, Zeitregister */
        if (reg == 0x04) c[reg] = (uint8_t)(v & 5);
        else if (reg == 0x20) c[reg] = (uint8_t)((v & 0xF0) | 1);
        else if (reg == 0x21) c[reg] = v;
        else if ((reg >= 0x40 && reg < 0x50) || reg == 0x3C) c[reg] = v;
        return;
    }
    if (reg == 0x04 || reg == 0x05) { c[reg] = (uint8_t)(v & (reg == 0x04 ? 0x47 : 0x04)); return; }
    if (dev == 2 && ((reg >= 0x24 && reg <= 0x27) || reg == 0x3C)) { c[reg] = v; return; }
    if (dev == 2 && reg == 0x10) return;
    if (reg == 0x0C || reg == 0x0D) c[reg] = v;                   /* Cache-Zeilengroesse, Latenz */
}

/* ================================================================ AHCI (Anschluss 0: Festplatte C:, Anschluss 1: CD-Laufwerk) */
#define VM_CD_LW 5
static void vm_ahci_irq(vm_pc* pc) {
    for (int i = 0; i < 2; i++) if (pc->ahci.p[i].pis & pc->ahci.p[i].pie) pc->ahci.is |= 1u << i;
    vm_irq_pegel(pc, VM_AHCI_IRQ, (pc->ahci.ghc & 2) && pc->ahci.is);
}
static int vm_ahci_lw(int port) { return port == 0 ? VM_AHCI_LW : VM_CD_LW; }
static void vm_ahci_zurueck(vm_pc* pc) {
    uint32_t keep = pc->ahci.ghc & 0x80000000u;
    vm_nullen(&pc->ahci, sizeof pc->ahci);
    pc->ahci.ghc = keep ? keep : 0;
    for (int i = 0; i < 2; i++) {
        pc->ahci.p[i].sig = 0xFFFFFFFFu; pc->ahci.p[i].tfd = 0x7F;
        if (pc->lw[vm_ahci_lw(i)].vorhanden) { pc->ahci.p[i].sig = i ? 0xEB140101u : 0x00000101u; pc->ahci.p[i].tfd = 0x50; pc->ahci.p[i].ssts = 0x113; }
    }
}
static uint32_t vm_ahci_ph(vm_pc* pc, int n, uint32_t o) {            /* Anschlussregister */
    typeof(pc->ahci.p[0])* q = &pc->ahci.p[n];
    switch (o) {
    case 0x00: return q->clb;  case 0x04: return q->clbu;
    case 0x08: return q->fb;   case 0x0C: return q->fbu;
    case 0x10: return q->pis;  case 0x14: return q->pie;
    case 0x18: {
        uint32_t c = q->cmd & ~(0x4000u | 0x8000u);
        if (c & 1) c |= 0x8000u;
        if (c & 0x10) c |= 0x4000u;
        if (n == 1) c |= 0x1000000u;                           /* ATAPI */
        return c | 0x6; }                                     /* POD, SUD */
    case 0x20: return q->tfd;  case 0x24: return q->sig;
    case 0x28: return q->ssts; case 0x2C: return q->sctl;
    case 0x30: return q->serr; case 0x34: return q->sact;
    case 0x38: return q->ci;
    default: return 0;
    }
}
static uint32_t vm_ahci_lesen(vm_pc* pc, uint32_t off) {
    if (off >= 0x100) return off < 0x200 ? vm_ahci_ph(pc, (int)((off - 0x100) >> 7), (off - 0x100) & 0x7F) : 0;
    switch (off) {
    case 0x00: return (1u << 0) | (2u << 20) | (1u << 18) | (0x1Fu << 8);   /* 2 Anschluesse, 32 Befehle, nur AHCI, 3 Gbit/s */
    case 0x04: return pc->ahci.ghc | 0x80000000u;
    case 0x08: return pc->ahci.is;
    case 0x0C: return 3;
    case 0x10: return 0x00010000u;
    default: return 0;
    }
}

static int vm_ahci_prdt(vm_pc* pc, uint32_t ctba, int prdtl, uint32_t* off, uint8_t* puffer, uint32_t n, int schreiben) {
    /* kopiert n Bytes zwischen Puffer und dem Gastspeicher laut PRDT, beginnend bei Byte *off; schreiben=1: Puffer -> Gast */
    uint32_t pos = 0, gelaufen = 0;
    for (int i = 0; i < prdtl && pos < n; i++) {
        uint8_t* e = pc->ram + ctba + 0x80 + 16u * (uint32_t)i;
        if (ctba + 0x80 + 16u * (uint32_t)(i + 1) > pc->ram_groesse) return 0;
        uint32_t dba; __builtin_memcpy(&dba, e, 4);
        uint32_t dbc; __builtin_memcpy(&dbc, e + 12, 4);
        uint32_t len = (dbc & 0x3FFFFF) + 1;
        if (gelaufen + len <= *off) { gelaufen += len; continue; }
        uint32_t von = *off > gelaufen ? *off - gelaufen : 0;
        uint32_t m = len - von; if (m > n - pos) m = n - pos;
        if ((uint64_t)dba + von + m > pc->ram_groesse) return 0;
        if (schreiben) __builtin_memcpy(pc->ram + dba + von, puffer + pos, m);
        else __builtin_memcpy(puffer + pos, pc->ram + dba + von, m);
        pos += m; gelaufen += len;
    }
    *off += pos;
    return pos == n;
}

static void vm_ata_text(uint16_t* w, int ab, int n, const char* s) {     /* ATA-Zeichenkette: je Wort High-Byte zuerst, mit Leerzeichen aufgefuellt */
    int l = 0; while (s[l]) l++;
    for (int i = 0; i < n; i++) {
        char a = 2 * i < l ? s[2 * i] : ' '; char b = 2 * i + 1 < l ? s[2 * i + 1] : ' ';
        w[ab + i] = (uint16_t)(((uint8_t)a << 8) | (uint8_t)b);
    }
}

/* ATAPI: ein Paketbefehl des CD-Laufwerks. Liefert die Zahl der Datenbytes (-1 = Fehler, Sense in pc->cd_sense) */
static void vm_cd_sense(vm_pc* pc, int key, int asc, int ascq) { pc->cd_sense[0] = (uint8_t)key; pc->cd_sense[1] = (uint8_t)asc; pc->cd_sense[2] = (uint8_t)ascq; }
static int vm_cd_paket(vm_pc* pc, const uint8_t* cdb, uint8_t* aus, uint32_t aus_max) {
    vm_laufwerk* d = &pc->lw[VM_CD_LW];
    uint32_t sek2k = d->vorhanden ? d->sektoren / 4 : 0;
    vm_nullen(aus, aus_max > 512 ? 512 : aus_max);
    switch (cdb[0]) {
    case 0x00:                                            /* TEST UNIT READY */
        if (!d->vorhanden) { vm_cd_sense(pc, 2, 0x3A, 0); return -1; }
        if (pc->cd_wechsel) { pc->cd_wechsel = 0; vm_cd_sense(pc, 6, 0x28, 0); return -1; }
        vm_cd_sense(pc, 0, 0, 0); return 0;
    case 0x03: {                                          /* REQUEST SENSE */
        aus[0] = 0x70; aus[2] = pc->cd_sense[0]; aus[7] = 10; aus[12] = pc->cd_sense[1]; aus[13] = pc->cd_sense[2];
        vm_cd_sense(pc, 0, 0, 0); return 18; }
    case 0x12: {                                          /* INQUIRY */
        aus[0] = 5; aus[1] = 0x80; aus[2] = 5; aus[3] = 2; aus[4] = 31;
        const char* v = "Win95OS "; const char* pr = "Virtuelles CD    "; const char* r = "1.0 ";
        for (int i = 0; i < 8; i++) aus[8 + i] = (uint8_t)v[i];
        for (int i = 0; i < 16; i++) aus[16 + i] = (uint8_t)pr[i];
        for (int i = 0; i < 4; i++) aus[32 + i] = (uint8_t)r[i];
        return 36; }
    case 0x1A: case 0x5A: {                               /* MODE SENSE: leere Seite */
        aus[1] = 6; return cdb[0] == 0x1A ? 8 : 8; }
    case 0x1B: case 0x1E: return 0;                       /* START STOP UNIT, Sperre */
    case 0x25: {                                          /* READ CAPACITY */
        if (!d->vorhanden) { vm_cd_sense(pc, 2, 0x3A, 0); return -1; }
        uint32_t l = sek2k - 1;
        aus[0] = (uint8_t)(l >> 24); aus[1] = (uint8_t)(l >> 16); aus[2] = (uint8_t)(l >> 8); aus[3] = (uint8_t)l; aus[6] = 8;
        return 8; }
    case 0x43: {                                          /* READ TOC (eine Spur, Format 0) */
        if (!d->vorhanden) { vm_cd_sense(pc, 2, 0x3A, 0); return -1; }
        int fmt = cdb[2] & 15; if (fmt == 0 && (cdb[9] >> 6)) fmt = cdb[9] >> 6;
        int msf = (cdb[1] >> 1) & 1;
        if (fmt == 0 || fmt == 2) {
            aus[1] = 18; aus[2] = 1; aus[3] = 1;
            aus[5] = 0x14; aus[6] = 1;
            uint32_t le = sek2k;
            aus[13] = 0x14; aus[14] = 0xAA;
            if (msf) { uint32_t f = le + 150; aus[21] = (uint8_t)(f / 75 / 60); aus[22] = (uint8_t)(f / 75 % 60); aus[23] = (uint8_t)(f % 75); aus[9] = 0; aus[10] = 2; aus[11] = 0; }
            else { aus[20] = (uint8_t)(le >> 24); aus[21] = (uint8_t)(le >> 16); aus[22] = (uint8_t)(le >> 8); aus[23] = (uint8_t)le; }
            if (fmt == 2) { aus[1] = 10 + 0; }
            return 20; }
        aus[1] = 10; aus[2] = 1; aus[3] = 1; return 12; }
    case 0x46: {                                          /* GET CONFIGURATION */
        aus[3] = 8; aus[7] = d->vorhanden ? 0x10 : 0; return 8; }
    case 0x4A: {                                          /* GET EVENT STATUS NOTIFICATION (Medienwechsel) */
        aus[1] = 6; aus[2] = 4; aus[3] = 0x10; aus[4] = pc->cd_wechsel ? 2 : 0; aus[5] = d->vorhanden ? 2 : 0;
        if (pc->cd_wechsel) { aus[4] = 2; pc->cd_wechsel = 0; }
        return 8; }
    case 0x51: return -1;
    case 0xBD: return 0;
    case 0x28: case 0xA8: {                               /* READ (10) / READ (12) */
        if (!d->vorhanden) { vm_cd_sense(pc, 2, 0x3A, 0); return -1; }
        uint32_t lba = ((uint32_t)cdb[2] << 24) | ((uint32_t)cdb[3] << 16) | ((uint32_t)cdb[4] << 8) | cdb[5];
        uint32_t n = cdb[0] == 0x28 ? (((uint32_t)cdb[7] << 8) | cdb[8]) : (((uint32_t)cdb[6] << 24) | ((uint32_t)cdb[7] << 16) | ((uint32_t)cdb[8] << 8) | cdb[9]);
        if ((uint64_t)lba + n > sek2k) { vm_cd_sense(pc, 5, 0x21, 0); return -1; }
        return (int)(n * 2048u) < 0 ? -1 : (int)(n * 2048u) + 0x40000000;      /* Markierung: Daten werden vom Aufrufer gelesen */
    }
    default:
        vm_cd_sense(pc, 5, 0x20, 0); return -1;
    }
}

static void vm_ahci_befehl(vm_pc* pc, int port, int slot) {
    typeof(pc->ahci.p[0])* q = &pc->ahci.p[port];
    int lwn = vm_ahci_lw(port);
    uint32_t clb = q->clb;
    if ((uint64_t)clb + 32u * (uint32_t)(slot + 1) > pc->ram_groesse) return;
    uint8_t* h = pc->ram + clb + 32u * (uint32_t)slot;
    uint32_t dw0; __builtin_memcpy(&dw0, h, 4);
    uint32_t ctba; __builtin_memcpy(&ctba, h + 8, 4);
    int prdtl = (int)(dw0 >> 16);
    if ((uint64_t)ctba + 0x80 > pc->ram_groesse) return;
    uint8_t* f = pc->ram + ctba;
    uint8_t cmd = f[2], dev = f[7];
    uint64_t lba; uint32_t cnt;
    uint8_t st = 0x50, err = 0; uint32_t bytes = 0;
    vm_laufwerk* d = &pc->lw[lwn];
    static uint8_t puf[512 * 128];
    uint32_t off = 0;
    if (!d->vorhanden && port == 0) { st = 0x51; err = 4; goto fertig; }
    if (port == 1 && cmd != 0xA0 && cmd != 0xA1 && cmd != 0x08 && cmd != 0xEF && cmd != 0xE7 && cmd != 0x90 && cmd != 0xEC) { st = 0x51; err = 4; goto fertig; }
    switch (cmd) {
    case 0xEC: {                                         /* IDENTIFY DEVICE */
        if (port == 1) { st = 0x51; err = 4; break; }
        uint16_t w[256]; vm_nullen(w, sizeof w);
        w[0] = 0x0040;
        vm_ata_text(w, 10, 10, "WIN95OSVM0001");
        vm_ata_text(w, 23, 4, "1.0");
        vm_ata_text(w, 27, 20, "Win95OS virtuelle Festplatte");
        w[47] = 0x8001; w[49] = 0x0300; w[53] = 0x0007; w[59] = 0x0100;
        uint32_t s28 = d->sektoren > 0x0FFFFFFFu ? 0x0FFFFFFFu : d->sektoren;
        w[60] = (uint16_t)s28; w[61] = (uint16_t)(s28 >> 16);
        w[63] = 0x0007; w[64] = 0x0003; w[80] = 0x00F0; w[81] = 0x0000;
        w[82] = 0x4000; w[83] = 0x7400; w[84] = 0x4000; w[85] = 0x4000; w[86] = 0x7400; w[87] = 0x4000; w[88] = 0x207F;
        w[93] = 0x4000; w[100] = (uint16_t)d->sektoren; w[101] = (uint16_t)(d->sektoren >> 16);
        w[106] = 0x4000; w[222] = 0x1000;
        bytes = 512;
        if (!vm_ahci_prdt(pc, ctba, prdtl, &off, (uint8_t*)w, 512, 1)) { st = 0x51; err = 4; bytes = 0; }
        break; }
    case 0xA1: {                                         /* IDENTIFY PACKET DEVICE */
        if (port != 1) { st = 0x51; err = 4; break; }
        uint16_t w[256]; vm_nullen(w, sizeof w);
        w[0] = 0x8580;                                   /* ATAPI, CD-ROM, Wechselmedium, 12-Byte-Pakete */
        vm_ata_text(w, 10, 10, "WIN95OSCD0001");
        vm_ata_text(w, 23, 4, "1.0");
        vm_ata_text(w, 27, 20, "Win95OS virtuelles CD-Laufwerk");
        w[49] = 0x0300; w[53] = 0x0007; w[63] = 0x0007; w[64] = 0x0003; w[80] = 0x00F0; w[82] = 0x4014; w[83] = 0x4000; w[84] = 0x4000; w[85] = 0x4014; w[86] = 0x4000; w[87] = 0x4000; w[88] = 0x203F; w[93] = 0x4000;
        bytes = 512;
        if (!vm_ahci_prdt(pc, ctba, prdtl, &off, (uint8_t*)w, 512, 1)) { st = 0x51; err = 4; bytes = 0; }
        break; }
    case 0xA0: {                                         /* PACKET: Paketbefehl steht im ACMD-Bereich */
        if (port != 1) { st = 0x51; err = 4; break; }
        uint8_t* cdb = pc->ram + ctba + 0x40;
        static uint8_t aus[512];
        int r = vm_cd_paket(pc, cdb, aus, 512);
        if (r < 0) { st = 0x51; err = (uint8_t)(pc->cd_sense[0] << 4); break; }
        if (r >= 0x40000000) {                           /* Daten direkt von der Abbilddatei lesen (2048-Byte-Sektoren) */
            uint32_t n = (uint32_t)(r - 0x40000000);
            uint32_t lba2 = ((uint32_t)cdb[2] << 24) | ((uint32_t)cdb[3] << 16) | ((uint32_t)cdb[4] << 8) | cdb[5];
            uint32_t fertig = 0;
            while (fertig < n) {
                uint32_t m = n - fertig; if (m > sizeof puf) m = sizeof puf;
                if (!pc->disk_lesen(pc->host, VM_CD_LW, lba2 * 4u + fertig / 512u, m / 512u, puf)) { st = 0x51; err = 0x30; vm_cd_sense(pc, 3, 0x11, 0); break; }
                if (!vm_ahci_prdt(pc, ctba, prdtl, &off, puf, m, 1)) { st = 0x51; err = 4; break; }
                fertig += m;
            }
            bytes = fertig;
        } else if (r > 0) {
            uint32_t al = ((uint32_t)cdb[7] << 8) | cdb[8];
            uint32_t n = (uint32_t)r;
            if (cdb[0] == 0x12 || cdb[0] == 0x03) al = cdb[4]; else if (cdb[0] == 0x1A) al = cdb[4]; else if (cdb[0] == 0x25) al = 8;
            if (al && al < n) n = al;
            if (!vm_ahci_prdt(pc, ctba, prdtl, &off, aus, n, 1)) { st = 0x51; err = 4; break; }
            bytes = n;
        }
        break; }
    case 0x25: case 0x35: case 0xC8: case 0xCA: case 0x20: case 0x30: case 0x24: case 0x34: {
        int lba48 = (cmd == 0x25 || cmd == 0x35 || cmd == 0x24 || cmd == 0x34);
        int wr = (cmd == 0x35 || cmd == 0xCA || cmd == 0x30 || cmd == 0x34);
        if (lba48) {
            lba = (uint64_t)f[4] | ((uint64_t)f[5] << 8) | ((uint64_t)f[6] << 16) | ((uint64_t)f[8] << 24) | ((uint64_t)f[9] << 32) | ((uint64_t)f[10] << 40);
            cnt = (uint32_t)f[12] | ((uint32_t)f[13] << 8); if (!cnt) cnt = 65536;
        } else {
            lba = (uint64_t)f[4] | ((uint64_t)f[5] << 8) | ((uint64_t)f[6] << 16) | ((uint64_t)(dev & 15) << 24);
            cnt = f[12]; if (!cnt) cnt = 256;
        }
        if (lba + cnt > d->sektoren || !d->vorhanden) { st = 0x51; err = 0x10; break; }
        if (wr && d->nur_lesen) { st = 0x51; err = 0x04; break; }
        uint32_t fertig = 0;
        while (fertig < cnt) {
            uint32_t n = cnt - fertig; if (n > 128) n = 128;
            if (wr) {
                if (!vm_ahci_prdt(pc, ctba, prdtl, &off, puf, n * 512, 0)) { st = 0x51; err = 4; break; }
                if (!pc->disk_schreiben(pc->host, lwn, (uint32_t)lba + fertig, n, puf)) { st = 0x51; err = 0x40; break; }
            } else {
                if (!pc->disk_lesen(pc->host, lwn, (uint32_t)lba + fertig, n, puf)) { st = 0x51; err = 0x40; break; }
                if (!vm_ahci_prdt(pc, ctba, prdtl, &off, puf, n * 512, 1)) { st = 0x51; err = 4; break; }
            }
            fertig += n;
        }
        bytes = fertig * 512;
        break; }
    case 0xE7: case 0xEA: case 0xEF: case 0x91: case 0xE0: case 0xE1: case 0xE2: case 0xE3: case 0xE5: case 0xB0: case 0x90:
        break;                                           /* FLUSH, SET FEATURES, Energiesparen usw.: nichts zu tun */
    default:
        st = 0x51; err = 0x04; break;                    /* nicht unterstuetzt: abgebrochen */
    }
fertig:
    /* Ergebnis: PRDBC, D2H-Register-FIS, Statusregister */
    __builtin_memcpy(h + 4, &bytes, 4);
    if (q->cmd & 0x10) {
        uint32_t fb = q->fb;
        if ((uint64_t)fb + 0x100 <= pc->ram_groesse) {
            uint8_t* r = pc->ram + fb + 0x40;
            vm_nullen(r, 20); r[0] = 0x34; r[1] = 0x40; r[2] = st; r[3] = err; r[7] = dev; r[12] = f[12];
        }
    }
    q->tfd = (uint32_t)st | ((uint32_t)err << 8);
    q->ci &= ~(1u << slot);
    q->pis |= 1u;                                        /* D2H-Register-FIS empfangen */
    if (st & 1) q->pis |= 0x40000000u;                   /* Task-File-Fehler */
}
static void vm_ahci_ci(vm_pc* pc, int port) {
    if (!(pc->ahci.p[port].cmd & 1)) return;
    for (int s = 0; s < 32; s++) if (pc->ahci.p[port].ci & (1u << s)) vm_ahci_befehl(pc, port, s);
    vm_ahci_irq(pc);
}
static void vm_ahci_ph_schreiben(vm_pc* pc, int n, uint32_t o, uint32_t v) {
    typeof(pc->ahci.p[0])* q = &pc->ahci.p[n];
    switch (o) {
    case 0x00: q->clb = v & ~0x3FFu; break;
    case 0x04: q->clbu = v; break;
    case 0x08: q->fb = v & ~0xFFu; break;
    case 0x0C: q->fbu = v; break;
    case 0x10: q->pis &= ~v; break;
    case 0x14: q->pie = v; vm_ahci_irq(pc); break;
    case 0x18: q->cmd = v; if (!(v & 1)) q->ci = 0; break;
    case 0x2C: {
        uint32_t alt = q->sctl; q->sctl = v;
        if ((alt & 15) == 1 && (v & 15) == 0 && pc->lw[vm_ahci_lw(n)].vorhanden) {      /* COMRESET beendet */
            q->ssts = 0x113; q->sig = n ? 0xEB140101u : 0x101; q->tfd = 0x50; q->pis |= 0x10000u;
        }
        break; }
    case 0x30: q->serr &= ~v; break;
    case 0x34: q->sact |= v; break;
    case 0x38: q->ci |= v; vm_ahci_ci(pc, n); break;
    }
}
static void vm_ahci_schreiben(vm_pc* pc, uint32_t off, uint32_t v) {
    if (off >= 0x100) { if (off < 0x200) vm_ahci_ph_schreiben(pc, (int)((off - 0x100) >> 7), (off - 0x100) & 0x7F, v); return; }
    switch (off) {
    case 0x04:
        if (v & 1) vm_ahci_zurueck(pc);
        pc->ahci.ghc = (pc->ahci.ghc & ~0x2u) | (v & 2) | 0x80000000u;
        vm_ahci_irq(pc);
        break;
    case 0x08: pc->ahci.is &= ~v; vm_ahci_irq(pc); break;
    }
}
static int vm_ahci_trifft(vm_pc* pc, uint32_t phys, uint32_t* off) {
    if (pc->ide_modus) return 0;
    if (!(pc->pci_cfg[2][4] & 2)) return 0;
    uint32_t b = vm_ahci_bar(pc) & 0xFFFFF000u;
    if (!b || phys < b || phys >= b + 0x1000u) return 0;
    *off = phys - b; return 1;
}

/* ================================================================ Linux-Direktstart (bzImage, 32-Bit-Einstieg) */
static uint16_t vm_lx_r16(const uint8_t* p) { return (uint16_t)(p[0] | (p[1] << 8)); }
static uint32_t vm_lx_r32(const uint8_t* p) { return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24); }
static void vm_lx_w32(uint8_t* p, uint32_t v) { p[0] = (uint8_t)v; p[1] = (uint8_t)(v >> 8); p[2] = (uint8_t)(v >> 16); p[3] = (uint8_t)(v >> 24); }

int vm_pc_linux_start(vm_pc* pc, vm_lies_fn lies, void* lh, uint32_t klen, uint32_t ilen, const char* cmdline) {
    static uint8_t kh[0x400];
    const uint8_t* kern = kh;
    if (klen < 0x400 || !lies(lh, 0, 0, kh, 0x400) || kern[0x202] != 'H' || kern[0x203] != 'd' || kern[0x204] != 'r' || kern[0x205] != 'S') return 0;
    uint16_t ver = vm_lx_r16(kern + 0x206);
    if (ver < 0x0206) return 0;
    uint32_t setup = kern[0x1F1] ? kern[0x1F1] : 4u;
    uint32_t pm_off = (setup + 1) * 512u;
    if (pm_off >= klen) return 0;
    uint32_t pm_len = klen - pm_off;
    uint32_t init_size = ver >= 0x0207 ? vm_lx_r32(kern + 0x260) : pm_len;
    uint32_t last = (uint32_t)pc->ram_tief;
    uint32_t last_ok = ver >= 0x0203 ? vm_lx_r32(kern + 0x22C) : 0x37FFFFFFu;
    uint32_t last_k = last - 1 > last_ok ? last_ok : last - 1;
    uint32_t lade = 0x1000000u;                           /* bevorzugte Ladeadresse */
    if ((uint64_t)lade + init_size + 0x100000u > last || (uint64_t)lade + pm_len > last) lade = 0x100000u;
    if ((uint64_t)lade + init_size + 0x100000u > last) return 0;
    vm_pc_neustart(pc);                                   /* Geraete zuruecksetzen; BIOS-Daten bleiben unter 1 MB */
    pc->lx_modus = 1;
    pc->pit_je_befehl_16 = 782;                           /* etwa 100 Millionen Befehle je Sekunde Gastzeit */
    pc->cpu.hle_an = 0;
    vm_nullen(pc->ram + 0x10000, 0x2000);
    uint8_t* bp = pc->ram + 0x10000;                      /* Nullseite (boot_params) */
    uint32_t hl = 0x202u + (uint32_t)kern[0x201]; if (hl > 0x1F1u + 0x80u) hl = 0x1F1u + 0x80u;
    __builtin_memcpy(bp + 0x1F1, kern + 0x1F1, hl - 0x1F1);
    bp[0x210] = 0xFF;                                     /* Lader-Kennung: unbekannt */
    bp[0x211] = (uint8_t)((kern[0x211] | 0x01 | 0x80) & ~0x20 & ~0x40);   /* hoch geladen, Heap nutzbar, kein "quiet" */
    vm_lx_w32(bp + 0x224, 0xE000u - 0x200u);              /* heap_end_ptr */
    /* Kommandozeile */
    char* cl = (char*)pc->ram + 0x20000; uint32_t cn = 0;
    while (cmdline && cmdline[cn] && cn < 2000) { cl[cn] = cmdline[cn]; cn++; }
    cl[cn] = 0;
    vm_lx_w32(bp + 0x228, 0x20000u);
    /* Kern */
    if (!lies(lh, 0, pm_off, pc->ram + lade, pm_len)) return 0;
    /* Initrd ganz oben */
    if (ilen) {
        uint32_t ob = (last_k + 1 - ilen) & ~0xFFFu;
        if (ob < lade + init_size + 0x100000u) return 0;
        if (!lies(lh, 1, 0, pc->ram + ob, ilen)) return 0;
        vm_lx_w32(bp + 0x218, ob); vm_lx_w32(bp + 0x21C, ilen);
    }
    /* Bildschirmangaben (VGA-Text 80x25) */
    bp[6] = 3; bp[7] = 80; bp[0xE] = 25; bp[0xF] = 1; bp[0x10] = 16;
    /* E820 */
    uint8_t* e = bp + 0x2D0; int n = 0;
    #define E820(b, l, t) do { uint64_t bb = (b), ll = (l); __builtin_memcpy(e + 20 * n, &bb, 8); __builtin_memcpy(e + 20 * n + 8, &ll, 8); vm_lx_w32(e + 20 * n + 16, (t)); n++; } while (0)
    E820(0, 0x9F000, 1);
    E820(0x9F000, 0x41000, 2);
    E820(0xE0000, 0x10000, 3);                            /* ACPI-Tabellen */
    E820(0xF0000, 0x10000, 2);
    E820(0x100000, pc->ram_tief - 0x100000, 1);
    if (pc->ram_groesse > VMPC_LOCH_HI) E820(VMPC_LOCH_HI, pc->ram_groesse - VMPC_LOCH_HI, 1);
    #undef E820
    bp[0x1E8] = (uint8_t)n;
    /* GDT und Prozessor: 32-Bit, flach, Paging aus */
    uint8_t* g = pc->ram + 0x5000;
    vm_nullen(g, 32);
    static const uint8_t gd[16] = { 0xFF,0xFF,0,0,0,0x9B,0xCF,0, 0xFF,0xFF,0,0,0,0x93,0xCF,0 };
    __builtin_memcpy(g + 16, gd, 16);
    vm_cpu* c = &pc->cpu;
    vm_cpu_reset(c);
    c->a20 = 1; c->phys_mask = VM_PHYS_A20;
    c->cr0 |= 1; vm_mode(c);
    c->gdt_base = 0x5000; c->gdt_limit = 31;
    vm_flat_seg(&c->s[VM_CS], 0x10, 1, 0, 0);
    for (int i = 0; i < 6; i++) if (i != VM_CS) vm_flat_seg(&c->s[i], 0x18, 0, 0, 0);
    c->cpl = 0; c->eflags = 2;
    for (int i = 0; i < 16; i++) c->r[i] = 0;
    c->r[VM_ESI] = 0x10000; c->r[VM_ESP] = 0x9000;
    c->eip = lade;
    c->halted = 0;
    return 1;
}

#endif
