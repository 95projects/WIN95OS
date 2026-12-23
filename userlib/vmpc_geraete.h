/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
static void vm_nullen(void* p, uint32_t n);
static int vm_apic_bereit(vm_pc* pc);
static int vm_apic_bereit_k(vm_pc* pc, int k);
static int vm_apic_ack_k(vm_pc* pc, int k);
static int vm_ap_laeuft(vm_pc* pc);
static int vm_apic_ack(vm_pc* pc);
static int vm_apic_pic_erlaubt(vm_pc* pc);
static void vm_ioapic_puls(vm_pc* pc, int pin);
static void vm_ioapic_pegel(vm_pc* pc, int pin, int lvl);
static uint8_t vm_acpi_io_lesen(vm_pc* pc, uint16_t p);
static void vm_acpi_io_schreiben(vm_pc* pc, uint16_t p, uint8_t v);
static uint8_t vm_ser_lesen(vm_pc* pc, int r);
static void vm_ide_pci_aufbauen(vm_pc* pc);
static int vm_ide_port(vm_pc* pc, uint16_t p, int* k, int* o);
static int vm_ide_bm_port(vm_pc* pc, uint16_t p, int* o);
static uint8_t vm_ide_lesen(vm_pc* pc, int k, int o);
static void vm_ide_schreiben(vm_pc* pc, int k, int o, uint8_t v);
static uint8_t vm_ide_bm_lesen(vm_pc* pc, int o);
static void vm_ide_bm_schreiben(vm_pc* pc, int o, uint8_t v);
static uint32_t vm_ide_daten_lesen(vm_pc* pc, int k, int sz);
static void vm_ide_daten_schreiben(vm_pc* pc, int k, uint32_t v, int sz);
static uint8_t vm_fdc_lesen(vm_pc* pc, uint16_t p);
static void vm_fdc_schreiben(vm_pc* pc, uint16_t p, uint8_t v);
static uint8_t vm_dma_lesen(vm_pc* pc, uint16_t p);
static void vm_dma_schreiben(vm_pc* pc, uint16_t p, uint8_t v);
static int vm_dma_kanal_seite(uint16_t p);
static void vm_ser_schreiben(vm_pc* pc, int r, uint8_t v);
static uint8_t vm_pci_cfg8_lesen(vm_pc* pc, uint32_t adr, int off);
static void vm_pci_cfg8_schreiben(vm_pc* pc, uint32_t adr, int off, uint8_t v);
/* vmpc_geraete.h - Interrupt-Controller, Zeitgeber, Tastatur-/Maus-Controller, CMOS, Port-Verteiler (von vmpc.h eingebunden) */

/* ================================================================ PIC 8259 */
static void vm_pic_aktualisieren(vm_pc* pc);
static uint8_t vm_vga_io_lesen(vm_pc* pc, uint16_t p);
static void vm_vga_io_schreiben(vm_pc* pc, uint16_t p, uint8_t v);

static int vm_pic_wartet(vm_pc* pc, int m) {          /* hoechste anstehende Nummer des Controllers m (0 = Master) oder -1 */
    uint8_t r = (uint8_t)(pc->pic[m].irr & ~pc->pic[m].imr);
    if (m == 0) {                                      /* Kaskade: IRQ2 steht an, wenn der Slave etwas hat */
        int s = 0; { uint8_t rs = (uint8_t)(pc->pic[1].irr & ~pc->pic[1].imr);
            for (int i = 0; i < 8; i++) { if (pc->pic[1].isr & (1 << i)) break; if (rs & (1 << i)) { s = 1; break; } } }
        if (s) r |= 4;
    }
    for (int i = 0; i < 8; i++) {
        if (pc->pic[m].isr & (1 << i)) return -1;
        if (r & (1 << i)) return i;
    }
    return -1;
}
static void vm_pic_aktualisieren(vm_pc* pc) {
    pc->cpu.irq_pending = (vm_pic_wartet(pc, 0) >= 0 && vm_apic_pic_erlaubt(pc)) || vm_apic_bereit(pc);
    if (pc->smp) pc->cpu2.irq_pending = vm_ap_laeuft(pc) && vm_apic_bereit_k(pc, 1);
}
static int vm_pic_quittung2(void* ctx) {
    vm_pc* pc = (vm_pc*)ctx;
    if (!vm_apic_bereit_k(pc, 1)) { vm_pic_aktualisieren(pc); return -1; }
    int v = vm_apic_ack_k(pc, 1); vm_pic_aktualisieren(pc); return v;
}

static void vm_irq_heben(vm_pc* pc, int irq) {
    if (irq < 8) pc->pic[0].irr |= (uint8_t)(1 << irq); else pc->pic[1].irr |= (uint8_t)(1 << (irq - 8));
    vm_pic_aktualisieren(pc);
    vm_ioapic_puls(pc, irq == 0 ? 2 : irq);
}
static void vm_irq_pegel(vm_pc* pc, int irq, int lvl) {      /* Leitung mit Pegel (PCI): steigende Flanke geht auch an den 8259 */
    uint32_t alt = pc->irq_lvl;
    if (lvl && !(alt & (1u << irq))) {
        if (irq < 8) pc->pic[0].irr |= (uint8_t)(1 << irq); else pc->pic[1].irr |= (uint8_t)(1 << (irq - 8));
        vm_pic_aktualisieren(pc);
    }
    vm_ioapic_pegel(pc, irq, lvl);
}

static int vm_pic_quittung(void* ctx) {
    vm_pc* pc = (vm_pc*)ctx;
    if (vm_apic_bereit(pc)) { int v = vm_apic_ack(pc); vm_pic_aktualisieren(pc); return v; }
    int m = vm_pic_wartet(pc, 0);
    if (m < 0 || !vm_apic_pic_erlaubt(pc)) { vm_pic_aktualisieren(pc); return -1; }
    if (m == 2) {
        int s = vm_pic_wartet(pc, 1);
        if (s < 0) { pc->pic[0].isr |= 4; return pc->pic[1].vec + 7; }
        pc->pic[1].irr &= (uint8_t)~(1 << s); pc->pic[1].isr |= (uint8_t)(1 << s);
        pc->pic[0].isr |= 4;
        vm_pic_aktualisieren(pc);
        return pc->pic[1].vec + s;
    }
    pc->pic[0].irr &= (uint8_t)~(1 << m); pc->pic[0].isr |= (uint8_t)(1 << m);
    if (pc->pic[0].auto_eoi) pc->pic[0].isr &= (uint8_t)~(1 << m);
    vm_pic_aktualisieren(pc);
    return pc->pic[0].vec + m;
}

static void vm_pic_schreiben(vm_pc* pc, int m, int port_ungerade, uint8_t v) {
    if (!port_ungerade) {
        if (v & 0x10) {                                /* ICW1 */
            pc->pic[m].init = 1; pc->pic[m].icw_stufe = 1; pc->pic[m].imr = 0; pc->pic[m].icw4 = v & 1;
            pc->pic[m].isr = 0; pc->pic[m].irr = 0; pc->pic[m].auto_eoi = 0; pc->pic[m].lies_isr = 0;
        } else if (v & 0x08) {                         /* OCW3 */
            if (v & 2) pc->pic[m].lies_isr = v & 1;
        } else {                                       /* OCW2 */
            int cmd = v >> 5;
            if (m == 0 && (cmd == 1 || cmd == 3)) pc->kbc_gelesen = 0;   /* Handler fertig: naechstes Byte ist neu */
            if (cmd == 1) {                            /* unspezifisches EOI: hoechste bediente Nummer */
                for (int i = 0; i < 8; i++) if (pc->pic[m].isr & (1 << i)) { pc->pic[m].isr &= (uint8_t)~(1 << i); break; }
            } else if (cmd == 3) pc->pic[m].isr &= (uint8_t)~(1 << (v & 7));
        }
    } else {
        if (pc->pic[m].icw_stufe == 1) { pc->pic[m].vec = v & 0xF8; pc->pic[m].icw_stufe = 2; }
        else if (pc->pic[m].icw_stufe == 2) { pc->pic[m].icw_stufe = pc->pic[m].icw4 ? 3 : 0; }
        else if (pc->pic[m].icw_stufe == 3) { pc->pic[m].auto_eoi = (v >> 1) & 1; pc->pic[m].icw_stufe = 0; }
        else pc->pic[m].imr = v;
    }
    vm_pic_aktualisieren(pc);
}
static uint8_t vm_pic_lesen(vm_pc* pc, int m, int port_ungerade) {
    if (port_ungerade) return pc->pic[m].imr;
    return pc->pic[m].lies_isr ? pc->pic[m].isr : pc->pic[m].irr;
}

/* ================================================================ PIT 8253 */
#define PIT_HZ 1193182u

static uint32_t vm_pit_periode(vm_pc* pc, int k) { return pc->pit[k].reload ? pc->pit[k].reload : 65536u; }

static uint32_t vm_pit_stand(vm_pc* pc, int k) {       /* aktueller Zaehlerstand */
    if (!pc->pit[k].geladen) return 0;
    uint64_t dt = pc->pit_takt - pc->pit[k].t0;
    uint32_t n = vm_pit_periode(pc, k);
    switch (pc->pit[k].modus) {
    case 0: case 1: return dt >= n ? (uint32_t)((n - (dt % n)) % 65536u) : n - (uint32_t)dt;
    case 3: case 7: { uint32_t p = (uint32_t)((dt * 2) % n); return (n - p) & ~1u; }
    default: return n - (uint32_t)(dt % n);
    }
}
static int vm_pit_ausgang(vm_pc* pc, int k) {
    if (!pc->pit[k].geladen) return 1;
    uint64_t dt = pc->pit_takt - pc->pit[k].t0; uint32_t n = vm_pit_periode(pc, k);
    switch (pc->pit[k].modus) {
    case 0: return dt >= n;
    case 3: case 7: return (dt % n) < (n + 1) / 2;
    case 2: case 6: return (dt % n) != n - 1;
    default: return 1;
    }
}

static void vm_snd_takt(vm_pc* pc);
static uint64_t g_pit_naechste;          /* je PC nur ein System-Zeitgeber noetig, der Wert liegt in pit[0].t0-Ableitung */

static void vm_pit_takt(vm_pc* pc) {                    /* nach Zeitfortschritt: IRQ0 ausloesen */
    vm_snd_takt(pc);
    if (!pc->pit[0].geladen) return;
    uint32_t n = vm_pit_periode(pc, 0);
    int m = pc->pit[0].modus;
    uint64_t dt = pc->pit_takt - pc->pit[0].t0;
    uint64_t soll = dt / n;                              /* so viele Perioden sind seit dem Laden vergangen */
    if (m == 0 || m == 1) soll = dt >= n ? 1 : 0;
    uint64_t schon = pc->pit[0].zustand_hi ? (uint64_t)pc->pit[0].ausgang : 0;   /* Anzahl bereits gemeldeter Ausloesungen */
    if (soll > schon) {
        if (soll - schon > 8) schon = soll - 8;          /* nicht hinterherhetzen */
        for (; schon < soll; schon++) vm_irq_heben(pc, 0);
        pc->pit[0].zustand_hi = 1; pc->pit[0].ausgang = (int)soll;
    }
}

static void vm_pit_laden(vm_pc* pc, int k, uint32_t wert) {
    pc->pit[k].reload = (uint16_t)wert; pc->pit[k].t0 = pc->pit_takt; pc->pit[k].geladen = 1;
    if (k == 0) { pc->pit[0].zustand_hi = 1; pc->pit[0].ausgang = 0; pc->pic[0].irr &= (uint8_t)~1; }
}
static void vm_pit_schreiben(vm_pc* pc, int port, uint8_t v) {
    if (port == 3) {
        int sc = v >> 6, rw = (v >> 4) & 3;
        if (sc == 3) return;                             /* Read-Back: nicht unterstuetzt */
        if (rw == 0) { pc->pit[sc].latch = (uint16_t)vm_pit_stand(pc, sc); pc->pit[sc].latch_da = 1; pc->pit[sc].latch_hi = 0; return; }
        pc->pit[sc].zugriff = rw; pc->pit[sc].modus = (v >> 1) & 7; pc->pit[sc].bcd = v & 1;
        pc->pit[sc].geladen = 0; pc->pit[sc].sch_hi = 0; pc->pit[sc].lese_hi = 0;
        if (sc == 0) { pc->pit[0].zustand_hi = 1; pc->pit[0].ausgang = 0; }
        return;
    }
    int k = port;
    int rw = pc->pit[k].zugriff;
    if (rw == 1) vm_pit_laden(pc, k, v ? v : 0);
    else if (rw == 2) vm_pit_laden(pc, k, (uint32_t)v << 8);
    else {
        if (!pc->pit[k].sch_hi) { pc->pit[k].schreibe_lo = v; pc->pit[k].sch_hi = 1; }
        else { pc->pit[k].sch_hi = 0; vm_pit_laden(pc, k, ((uint32_t)v << 8) | pc->pit[k].schreibe_lo); }
    }
}
static uint8_t vm_pit_lesen(vm_pc* pc, int port) {
    if (port == 3) return 0xFF;
    int k = port; uint32_t w;
    if (pc->pit[k].latch_da) w = pc->pit[k].latch; else w = vm_pit_stand(pc, k);
    int rw = pc->pit[k].zugriff; uint8_t r;
    if (rw == 1) { r = (uint8_t)w; pc->pit[k].latch_da = 0; }
    else if (rw == 2) { r = (uint8_t)(w >> 8); pc->pit[k].latch_da = 0; }
    else {
        if (!pc->pit[k].lese_hi) { r = (uint8_t)w; pc->pit[k].lese_hi = 1; }
        else { r = (uint8_t)(w >> 8); pc->pit[k].lese_hi = 0; pc->pit[k].latch_da = 0; }
    }
    return r;
}

/* ================================================================ 8042: Tastatur und Maus */
static void vm_kbc_irq(vm_pc* pc) {
    if (pc->kbc_k == pc->kbc_n) return;
    if (pc->kbc_aus_quelle[pc->kbc_k]) { if (pc->kbc_config & 2) vm_irq_heben(pc, 12); }
    else if (pc->kbc_config & 1) vm_irq_heben(pc, 1);
}
static void vm_kbc_push(vm_pc* pc, uint8_t b, int aux) {
    int n = (pc->kbc_n + 1) & 63;
    if (n == pc->kbc_k) return;                            /* voll: verwerfen */
    int war_leer = pc->kbc_k == pc->kbc_n;
    pc->kbc_aus[pc->kbc_n] = b; pc->kbc_aus_quelle[pc->kbc_n] = (uint8_t)aux; pc->kbc_n = n;
    if (war_leer) vm_kbc_irq(pc);
}
static uint8_t vm_kbc_pop(vm_pc* pc) {
    if (pc->kbc_k == pc->kbc_n) return 0;
    uint8_t b = pc->kbc_aus[pc->kbc_k]; pc->kbc_k = (pc->kbc_k + 1) & 63;
    vm_kbc_irq(pc);                                        /* weitere Bytes: naechste Meldung */
    return b;
}
static uint8_t vm_kbc_status(vm_pc* pc) {
    uint8_t s = 0x14;
    if (pc->kbc_k != pc->kbc_n) { s |= 1; if (pc->kbc_aus_quelle[pc->kbc_k]) s |= 0x20; }
    return s;
}

static void vm_a20_setzen(vm_pc* pc, int an) { pc->a20 = an; pc->cpu.a20 = an; pc->cpu.phys_mask = an ? VM_PHYS_A20 : 0x000FFFFFu; }

static void vm_aux_paket(vm_pc* pc) {
    if (!pc->aux_modus_strom || (pc->kbc_config & 0x20)) return;
    int dx = pc->maus_dx, dy = pc->maus_dy, wh = pc->maus_cnt_y;
    (void)wh;
    if (dx > 255) dx = 255; if (dx < -256) dx = -256; if (dy > 255) dy = 255; if (dy < -256) dy = -256;
    int ay = -dy;                                          /* PS/2: nach oben positiv */
    uint8_t b0 = (uint8_t)(0x08 | (pc->maus_tasten & 7) | ((dx < 0) ? 0x10 : 0) | ((ay < 0) ? 0x20 : 0));
    vm_kbc_push(pc, b0, 1); vm_kbc_push(pc, (uint8_t)dx, 1); vm_kbc_push(pc, (uint8_t)ay, 1);
    if (pc->aux_id == 3) vm_kbc_push(pc, (uint8_t)(int8_t)pc->maus_cnt_x, 1);   /* Rad (maus_cnt_x traegt hier das Rad) */
    pc->maus_dx = 0; pc->maus_dy = 0; pc->maus_cnt_x = 0;
}

static void vm_aux_befehl(vm_pc* pc, uint8_t v) {
    if (pc->aux_cmd) {                                     /* Argument eines vorherigen Befehls */
        int c = pc->aux_cmd; pc->aux_cmd = 0;
        vm_kbc_push(pc, 0xFA, 1);
        if (c == 0xF3) {
            pc->aux_abtastrate = v;
            pc->aux_abtast_folge[0] = pc->aux_abtast_folge[1]; pc->aux_abtast_folge[1] = pc->aux_abtast_folge[2]; pc->aux_abtast_folge[2] = v;
            if (pc->aux_abtast_folge[0] == 200 && pc->aux_abtast_folge[1] == 100 && pc->aux_abtast_folge[2] == 80) pc->aux_id = 3;   /* IntelliMouse */
        } else if (c == 0xE8) pc->aux_aufl = v;
        return;
    }
    switch (v) {
    case 0xFF: pc->aux_id = 0; pc->aux_modus_strom = 0; pc->aux_abtastrate = 100; pc->aux_abtast_folge[0] = pc->aux_abtast_folge[1] = pc->aux_abtast_folge[2] = 0;
               vm_kbc_push(pc, 0xFA, 1); vm_kbc_push(pc, 0xAA, 1); vm_kbc_push(pc, 0x00, 1); break;
    case 0xF6: pc->aux_modus_strom = 0; pc->aux_abtastrate = 100; vm_kbc_push(pc, 0xFA, 1); break;
    case 0xF5: pc->aux_modus_strom = 0; vm_kbc_push(pc, 0xFA, 1); break;
    case 0xF4: pc->aux_modus_strom = 1; vm_kbc_push(pc, 0xFA, 1); break;
    case 0xF3: case 0xE8: pc->aux_cmd = v; vm_kbc_push(pc, 0xFA, 1); break;
    case 0xF2: vm_kbc_push(pc, 0xFA, 1); vm_kbc_push(pc, (uint8_t)pc->aux_id, 1); break;
    case 0xE9: vm_kbc_push(pc, 0xFA, 1); vm_kbc_push(pc, (uint8_t)((pc->aux_modus_strom ? 0x20 : 0) | (pc->maus_tasten & 7)), 1);
               vm_kbc_push(pc, (uint8_t)pc->aux_aufl, 1); vm_kbc_push(pc, (uint8_t)pc->aux_abtastrate, 1); break;
    case 0xEB: vm_kbc_push(pc, 0xFA, 1); { int m = pc->aux_modus_strom; pc->aux_modus_strom = 1; vm_aux_paket(pc); pc->aux_modus_strom = m; } break;
    default: vm_kbc_push(pc, 0xFA, 1); break;              /* E6, E7, EA, EC, EE ... */
    }
}

static void vm_kb_befehl(vm_pc* pc, uint8_t v) {
    if (pc->kb_cmd) { int c = pc->kb_cmd; pc->kb_cmd = 0; vm_kbc_push(pc, 0xFA, 0); if (c == 0xF0 && v == 0) vm_kbc_push(pc, 0x43, 0); return; }
    switch (v) {
    case 0xED: case 0xF3: case 0xF0: pc->kb_cmd = v; vm_kbc_push(pc, 0xFA, 0); break;
    case 0xEE: vm_kbc_push(pc, 0xEE, 0); break;
    case 0xF2: vm_kbc_push(pc, 0xFA, 0); vm_kbc_push(pc, 0xAB, 0); vm_kbc_push(pc, 0x83, 0); break;
    case 0xF4: pc->kb_aktiv = 1; vm_kbc_push(pc, 0xFA, 0); break;
    case 0xF5: case 0xF6: vm_kbc_push(pc, 0xFA, 0); break;
    case 0xFF: pc->kb_aktiv = 1; vm_kbc_push(pc, 0xFA, 0); vm_kbc_push(pc, 0xAA, 0); break;
    default: vm_kbc_push(pc, 0xFA, 0); break;
    }
}

static void vm_kbc_cmd_schreiben(vm_pc* pc, uint8_t v) {
    switch (v) {
    case 0x20: vm_kbc_push(pc, pc->kbc_config, 0); break;
    case 0x60: case 0xD1: case 0xD2: case 0xD3: case 0xD4: pc->kbc_cmd = v; pc->kbc_cmd_wartet = 1; break;
    case 0xA7: pc->kbc_config |= 0x20; break;
    case 0xA8: pc->kbc_config &= (uint8_t)~0x20; break;
    case 0xA9: vm_kbc_push(pc, 0x00, 0); break;
    case 0xAA: vm_kbc_push(pc, 0x55, 0); break;
    case 0xAB: vm_kbc_push(pc, 0x00, 0); break;
    case 0xAD: pc->kbc_config |= 0x10; break;
    case 0xAE: pc->kbc_config &= (uint8_t)~0x10; break;
    case 0xC0: vm_kbc_push(pc, 0x00, 0); break;
    case 0xD0: vm_kbc_push(pc, (uint8_t)(0x01 | (pc->a20 ? 2 : 0)), 0); break;
    case 0xDD: vm_a20_setzen(pc, 0); break;
    case 0xDF: vm_a20_setzen(pc, 1); break;
    case 0xFE: pc->neustart_angefordert = 1; break;
    default: break;
    }
}
static void vm_kbc_daten_schreiben(vm_pc* pc, uint8_t v) {
    if (pc->kbc_cmd_wartet) {
        pc->kbc_cmd_wartet = 0;
        switch (pc->kbc_cmd) {
        case 0x60: pc->kbc_config = v; break;
        case 0xD1: vm_a20_setzen(pc, (v >> 1) & 1); if (!(v & 1)) pc->neustart_angefordert = 1; break;
        case 0xD2: vm_kbc_push(pc, v, 0); break;
        case 0xD3: vm_kbc_push(pc, v, 1); break;
        case 0xD4: vm_aux_befehl(pc, v); break;
        }
        return;
    }
    vm_kb_befehl(pc, v);
}

/* ================================================================ CMOS / Uhr */
static uint8_t vm_bcd(int v) { return (uint8_t)(((v / 10) << 4) | (v % 10)); }
static uint8_t vm_cmos_lesen(vm_pc* pc) {
    int i = pc->cmos_idx & 0x7F;
    int J = 2026, Mo = 1, T = 1, h = 0, mi = 0, s = 0;
    if (i <= 9 || i == 0x32) {
        if (pc->uhrzeit) pc->uhrzeit(pc->host, &J, &Mo, &T, &h, &mi, &s);
        switch (i) {
        case 0: return vm_bcd(s); case 2: return vm_bcd(mi); case 4: return vm_bcd(h);
        case 6: { int y = J, m = Mo; static const int t[] = {0,3,2,5,0,3,5,1,4,6,2,4}; if (m < 3) y--; int w = (y + y/4 - y/100 + y/400 + t[m-1] + T) % 7; return (uint8_t)(w + 1); }
        case 7: return vm_bcd(T); case 8: return vm_bcd(Mo); case 9: return vm_bcd(J % 100); case 0x32: return vm_bcd(J / 100);
        default: return 0;
        }
    }
    if (i == 0x0A) return 0x26;
    if (i == 0x0B) return pc->cmos[0x0B] | 0x02;
    if (i == 0x0C) return 0;
    if (i == 0x0D) return 0x80;
    return pc->cmos[i];
}

/* ================================================================ Port-Verteiler */
static uint32_t vm_io_lesen(void* ctx, uint16_t p, int sz);
static void vm_io_schreiben(void* ctx, uint16_t p, uint32_t v, int sz);
void vm_uefi_io(vm_pc* pc, uint32_t v);
static uint8_t vm_io_lesen8(vm_pc* pc, uint16_t p);
static void vm_io_schreiben8(vm_pc* pc, uint16_t p, uint8_t v);
static uint8_t vm_snd_lesen(vm_pc* pc, uint16_t p, int* behandelt);
static int vm_snd_schreiben(vm_pc* pc, uint16_t p, uint8_t v);

static uint32_t vm_io_lesen(void* ctx, uint16_t p, int sz) {
    vm_pc* pc = (vm_pc*)ctx; uint32_t r = 0;
    { int k, o; if (sz > 1 && vm_ide_port(pc, p, &k, &o) && o == 0) return vm_ide_daten_lesen(pc, k, sz); }
    for (int i = 0; i < sz; i++) r |= (uint32_t)vm_io_lesen8(pc, (uint16_t)(p + i)) << (8 * i);
    return r;
}
static void vm_io_schreiben(void* ctx, uint16_t p, uint32_t v, int sz) {
    vm_pc* pc = (vm_pc*)ctx;
    if (p == 0xE9 && sz == 1 && pc->uefi.an) { vm_uefi_io(pc, v); return; }
    if (p == 0xCF9 && sz == 1) { if (v & 4) pc->neustart_angefordert = 1; return; }       /* Reset-Register (nicht Teil von 0xCF8) */
    { int k, o; if (sz > 1 && vm_ide_port(pc, p, &k, &o) && o == 0) { vm_ide_daten_schreiben(pc, k, v, sz); return; } }
    for (int i = 0; i < sz; i++) vm_io_schreiben8(pc, (uint16_t)(p + i), (uint8_t)(v >> (8 * i)));
}

static uint8_t vm_io_lesen8(vm_pc* pc, uint16_t p) {
    { int h; uint8_t r = vm_snd_lesen(pc, p, &h); if (h) return r; }
    { int k, o; if (vm_ide_port(pc, p, &k, &o)) return vm_ide_lesen(pc, k, o); if (vm_ide_bm_port(pc, p, &o)) return vm_ide_bm_lesen(pc, o); }
    if ((p >= 0x3F0 && p <= 0x3F5) || p == 0x3F7) return vm_fdc_lesen(pc, p);
    if (p < 0x10) return vm_dma_lesen(pc, p);
    if (p >= 0x80 && p < 0x90) { int k = vm_dma_kanal_seite(p); return k >= 0 ? pc->dma.page[k] : 0; }
    if (p >= 0x3B0 && p <= 0x3DF) return vm_vga_io_lesen(pc, p);
    if (p >= 0x3F8 && p <= 0x3FF) return vm_ser_lesen(pc, p - 0x3F8);
    if (p >= 0x600 && p < 0x60C) return vm_acpi_io_lesen(pc, p);
    if (p >= 0xCF8 && p <= 0xCFB) return (uint8_t)(pc->pci_adr >> (8 * (p - 0xCF8)));
    if (p >= 0xCFC && p <= 0xCFF) return vm_pci_cfg8_lesen(pc, pc->pci_adr, p - 0xCFC);
    switch (p) {
    case 0x20: case 0x21: return vm_pic_lesen(pc, 0, p & 1);
    case 0xA0: case 0xA1: return vm_pic_lesen(pc, 1, p & 1);
    case 0x40: case 0x41: case 0x42: case 0x43: return vm_pit_lesen(pc, p - 0x40);
    case 0x60: {
        /* Wie die echte Hardware: Das Ausgaberegister behaelt den letzten Wert. Hat ein Gast-Treiber
         * das Byte schon gelesen, sieht der danach weitergereichte BIOS-Handler (INT 9) dasselbe Byte. */
        if (pc->kbc_k == pc->kbc_n) return pc->kbc_latch;
        uint8_t b = vm_kbc_pop(pc); pc->kbc_latch = b; pc->kbc_gelesen = 1; return b; }
    case 0x61: {
        uint8_t v = (uint8_t)(pc->port61 & 0x0F);
        v |= (uint8_t)((((pc->pit_takt / 18) & 1) << 4));
        v |= (uint8_t)(vm_pit_ausgang(pc, 2) << 5);
        return v; }
    case 0x64: return vm_kbc_status(pc);
    case 0x70: return (uint8_t)pc->cmos_idx;
    case 0x71: return vm_cmos_lesen(pc);
    case 0x92: return (uint8_t)(pc->a20 ? 2 : 0);
    case 0x80: return 0;
    default: return 0xFF;
    }
}
static void vm_io_schreiben8(vm_pc* pc, uint16_t p, uint8_t v) {
    if (vm_snd_schreiben(pc, p, v)) return;
    { int k, o; if (vm_ide_port(pc, p, &k, &o)) { vm_ide_schreiben(pc, k, o, v); return; } if (vm_ide_bm_port(pc, p, &o)) { vm_ide_bm_schreiben(pc, o, v); return; } }
    if (p == 0x3F4 || p == 0x3F5 || p == 0x3F2 || p == 0x3F7) { vm_fdc_schreiben(pc, p, v); return; }
    if (p < 0x10) { vm_dma_schreiben(pc, p, v); return; }
    if (p >= 0x80 && p < 0x90) { int k = vm_dma_kanal_seite(p); if (k >= 0) pc->dma.page[k] = v; return; }
    if (p >= 0x3B0 && p <= 0x3DF) { vm_vga_io_schreiben(pc, p, v); return; }
    if (p >= 0x3F8 && p <= 0x3FF) { vm_ser_schreiben(pc, p - 0x3F8, v); return; }
    if (p >= 0x600 && p < 0x60C) { vm_acpi_io_schreiben(pc, p, v); return; }
    if (p >= 0xCF8 && p <= 0xCFB) { int sh = 8 * (p - 0xCF8); pc->pci_adr = (pc->pci_adr & ~(0xFFu << sh)) | ((uint32_t)v << sh); return; }
    if (p >= 0xCFC && p <= 0xCFF) { vm_pci_cfg8_schreiben(pc, pc->pci_adr, p - 0xCFC, v); return; }
    switch (p) {
    case 0x20: case 0x21: vm_pic_schreiben(pc, 0, p & 1, v); break;
    case 0xA0: case 0xA1: vm_pic_schreiben(pc, 1, p & 1, v); break;
    case 0x40: case 0x41: case 0x42: case 0x43: vm_pit_schreiben(pc, p - 0x40, v); break;
    case 0x60: vm_kbc_daten_schreiben(pc, v); break;
    case 0x61: pc->port61 = v; pc->pit[2].gate = v & 1; break;
    case 0x64: vm_kbc_cmd_schreiben(pc, v); break;
    case 0x70: pc->cmos_idx = v & 0x7F; break;
    case 0x71: pc->cmos[pc->cmos_idx & 0x7F] = v; break;
    case 0x92: vm_a20_setzen(pc, (v >> 1) & 1); if (v & 1) pc->neustart_angefordert = 1; break;
    default: break;
    }
}
