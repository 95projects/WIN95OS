/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
/* vmpc_kern.h - Verkabelung des virtuellen PCs: Start, Laufschleife, Eingaben (von vmpc.h eingebunden) */

static void vm_nullen(void* p, uint32_t n) {
    uint8_t* b = (uint8_t*)p;
    while (n && ((uintptr_t)b & 7)) { *b++ = 0; n--; }
    uint64_t* q = (uint64_t*)b; for (; n >= 8; n -= 8) *q++ = 0;
    b = (uint8_t*)q; while (n--) *b++ = 0;
}

int vm_pc_init(vm_pc* pc, uint8_t* ram, uint64_t ram_gesamt, uint8_t* ebenen) {
    if (ram_gesamt < 0x100000 || ram_gesamt > VMPC_RAM_MAX) return 0;
    uint64_t ram_groesse = vm_pc_puffer_bytes(ram_gesamt);
    uint64_t ram_tief = ram_gesamt > VMPC_LOCH_LO ? VMPC_LOCH_LO : ram_gesamt;
    void* host = pc->host;
    int (*dl)(void*, int, uint32_t, uint32_t, void*) = pc->disk_lesen;
    int (*ds)(void*, int, uint32_t, uint32_t, const void*) = pc->disk_schreiben;
    void (*uz)(void*, int*, int*, int*, int*, int*, int*) = pc->uhrzeit;
    const uint8_t* (*sf)(void*, int) = pc->schrift;
    vm_nullen(pc, sizeof *pc);
    pc->host = host; pc->disk_lesen = dl; pc->disk_schreiben = ds; pc->uhrzeit = uz; pc->schrift = sf;
    pc->ram = ram; pc->ram_groesse = ram_groesse; pc->ram_tief = ram_tief;
    for (int i = 0; i < 4; i++) pc->plane[i] = ebenen + (uint32_t)i * 65536u;
    pc->pit_je_befehl_16 = 13034;                          /* 1193182 Hz / 6 MIPS in 16.16 */
    pc->boot_reihenfolge[0] = 0; pc->boot_reihenfolge[1] = 2; pc->boot_reihenfolge[2] = -1;
    vm_cpu* c = &pc->cpu;
    c->gen = 6; c->fpu = 1; c->cpuid_edx_extra = (1u<<9)|(1u<<24)|(1u<<25)|(1u<<26);
    c->cpuid_ecx_extra = (1u<<0)|(1u<<1)|(1u<<9)|(1u<<19)|(1u<<20)|(1u<<22)|(1u<<23);   /* SSE3, PCLMULQDQ, SSSE3, SSE4.1/4.2, MOVBE, POPCNT */
    c->ncpu = 1; c->apic_id = 0; c->ram = ram; c->ram_size = ram_groesse;
    c->mmio_lo = 0xA0000; c->mmio_hi = 0xC0000; c->ctx = pc;
    if (ram_gesamt > VMPC_LOCH_LO) { c->mmio2_lo = VMPC_LOCH_LO; c->mmio2_hi = VMPC_LOCH_HI; }
    c->mmio_r = vm_mmio_lesen; c->mmio_w = vm_mmio_schreiben;
    c->io_r = vm_io_lesen; c->io_w = vm_io_schreiben;
    c->irq_ack = vm_pic_quittung; c->hle = vm_bios_hle; c->hle_an = 1;
    return 1;
}

/* Zweiter Kern: Start-IPI -> Real-Mode-Einsprung bei vec * 0x1000 */
static void vm_ap_start(vm_pc* pc, uint32_t vec) {
    vm_cpu* c = &pc->cpu2; vm_cpu* b = &pc->cpu;
    vm_nullen(c, sizeof *c);
    c->gen = b->gen; c->fpu = b->fpu; c->cpuid_edx_extra = b->cpuid_edx_extra; c->cpuid_ecx_extra = b->cpuid_ecx_extra;
    c->ncpu = 2; c->apic_id = 1; c->ram = b->ram; c->ram_size = b->ram_size;
    c->mmio_lo = b->mmio_lo; c->mmio_hi = b->mmio_hi; c->mmio2_lo = b->mmio2_lo; c->mmio2_hi = b->mmio2_hi; c->ctx = pc;
    c->mmio_r = b->mmio_r; c->mmio_w = b->mmio_w; c->io_r = b->io_r; c->io_w = b->io_w;
    c->irq_ack = vm_pic_quittung2; c->hle = 0; c->hle_an = 0;
    vm_cpu_reset(c);
    c->a20 = pc->a20; c->phys_mask = pc->a20 ? VM_PHYS_A20 : 0x000FFFFFu;
    vm_cpu_seg_real(c, VM_CS, (uint16_t)(vec << 8)); c->eip = 0; c->halted = 0; c->tsc = b->tsc;
    pc->ap_zustand = 2;
    vm_pic_aktualisieren(pc);
}

int vm_pc_laufwerk_setzen(vm_pc* pc, int lw, uint32_t sektoren, int diskette, int nur_lesen) {
    if (lw < 0 || lw >= 6 || sektoren == 0) return 0;
    vm_laufwerk* d = &pc->lw[lw];
    d->vorhanden = 1; d->diskette = diskette; d->sektoren = sektoren; d->nur_lesen = nur_lesen;
    vm_laufwerk_geometrie(pc, lw);
    return 1;
}
void vm_pc_laufwerk_entfernen(vm_pc* pc, int lw) { if (lw >= 0 && lw < 6) pc->lw[lw].vorhanden = 0; }

void vm_pc_neustart(vm_pc* pc) {
    vm_snd_start_neu();
    pc->uefi.an = 0;
    if (pc->emu_aktiv) { pc->lw[pc->emu_lw] = pc->emu_alt; pc->emu_aktiv = 0; }   /* Emulation vom letzten CD-Start aufheben */
    uint8_t* pl[4]; for (int i = 0; i < 4; i++) pl[i] = pc->plane[i];
    uint32_t von = (uint32_t)((uint8_t*)&pc->pit_takt - (uint8_t*)pc);
    uint32_t bis = (uint32_t)(((uint8_t*)&pc->meldung - (uint8_t*)pc) + sizeof pc->meldung);
    vm_nullen((uint8_t*)pc + von, bis - von);
    for (int i = 0; i < 4; i++) { pc->plane[i] = pl[i]; vm_nullen(pl[i], 65536); }
    pc->pit_je_befehl_16 = pc->pit_je_befehl_16 ? pc->pit_je_befehl_16 : 13034;
    vm_nullen(pc->ram, (uint32_t)(pc->ram_tief > 0x40000000ull ? 0x40000000ull : pc->ram_tief));   /* bei viel RAM nur das erste GB: der Rest wird vom Gast ohnehin nicht als Null vorausgesetzt */
    /* PIC */
    pc->pic[0].vec = 0x08; pc->pic[1].vec = 0x70; pc->pic[0].imr = 0xB8; pc->pic[1].imr = 0x00;
    /* PIT: Kanal 0 mit 18,2 Hz, Kanal 2 fuer den Lautsprecher/Zeitmessung */
    for (int k = 0; k < 3; k++) { pc->pit[k].modus = 3; pc->pit[k].zugriff = 3; pc->pit[k].gate = k != 2; pc->pit[k].geladen = k == 0; pc->pit[k].t0 = 0; }
    /* Tastatur-/Maus-Controller */
    pc->kbc_config = 0x47; pc->kb_aktiv = 1; pc->aux_aktiv = 0; pc->m_groesse = 3; pc->m_n = 0; pc->m_in_handler = 0; pc->m_seg = pc->m_off = 0; pc->mick_x = pc->mick_y = 0;
    pc->aux_abtastrate = 100; pc->aux_aufl = 2; pc->aux_skalierung = 1;
    pc->maus_ein = 1; pc->maus_max_x = 639; pc->maus_max_y = 199; pc->maus_x = 320; pc->maus_y = 100;
    pc->maus_min_x = pc->maus_min_y = 0; pc->maus_sichtbar = 0; pc->maus_host_w = 640; pc->maus_host_h = 200; pc->maus_gx = 320; pc->maus_gy = 100;
    pc->m33_mask = 0; pc->m33_seg = pc->m33_off = 0; pc->m33_ev = pc->m33_in = pc->m33_mx = pc->m33_my = 0; pc->m33_aus = 0;
    pc->m33_ratio_x = 8; pc->m33_ratio_y = 16; pc->m33_dbl = 64; pc->m33_sens_x = pc->m33_sens_y = 50; pc->m33_sens_dbl = 50;
    vm_a20_setzen(pc, 1);
    vm_cpu_reset(&pc->cpu);
    pc->cpu.ncpu = pc->smp ? 2 : 1; pc->cpu2.halted = 1;
    pc->cpu.a20 = 1; pc->cpu.phys_mask = VM_PHYS_A20;
    vm_a20_setzen(pc, 1);
    pc->cpu.ram = pc->ram; pc->cpu.ram_size = pc->ram_groesse;
    for (int i = 0; i < 6; i++) if (pc->lw[i].vorhanden) vm_laufwerk_geometrie(pc, i);
    vm_pci_aufbauen(pc); vm_ahci_zurueck(pc); vm_ide_zurueck(pc); pc->dma.maske = 0x0F; pc->fdc.dor = 0x0C; pc->fdc.wechsel[0] = pc->fdc.wechsel[1] = 1; vm_apic_zurueck(pc); vm_acpi_aufbauen(pc);
    if (pc->tpm_an) { vm_tpm_reset(pc, pc->cpu.tsc); pc->tpm.gestartet = 1; }          /* die Firmware hat TPM2_Startup(CLEAR) bereits ausgefuehrt */
    vm_vga_standard_palette(pc);
    pc->vga_font_geaendert = 1;
    if (pc->uefi_modus) { vm_uefi_start(pc); vm_pic_aktualisieren(pc); return; }
    vm_bios_einrichten(pc);
    vm_v_modus(pc, 3, 1);
    vm_v_text_ausgabe(pc, "Win95OS VM BIOS 1.0\r\n\r\n");
    vm_pic_aktualisieren(pc);
    vm_int19(pc);
    pc->video_ver++;
}

/* Zeit ohne Befehle weiterlaufen lassen */
void vm_pc_zeit_vor(vm_pc* pc, uint64_t takte) {
    pc->pit_takt += takte;
    vm_pit_takt(pc); vm_apic_zeit(pc);
}

int vm_pc_laufen(vm_pc* pc, uint32_t max_befehle) {
    vm_cpu* c = &pc->cpu;
    uint32_t n = 0;
    uint64_t je = pc->pit_je_befehl_16;
    uint32_t teil = 0;
    pc->warte = 0;
    while (n < max_befehle) {
        if (pc->aus_angefordert) return (int)n;
        if (pc->neustart_angefordert) { pc->neustart_angefordert = 0; if (pc->lx_modus) { pc->aus_angefordert = 2; return (int)n; } vm_pc_neustart(pc); }
        int leer = c->halted && !(c->irq_pending && (c->eflags & VMF_IF));
        if (c->shutdown) { vm_v_text_ausgabe(pc, ""); pc->meldung[0] = 'S'; pc->meldung[1] = 'T'; pc->meldung[2] = 0; return (int)n; }
        int ap_a = pc->smp && pc->ap_zustand == 2;
        int ap_leer = !ap_a || (pc->cpu2.halted && !(pc->cpu2.irq_pending && (pc->cpu2.eflags & VMF_IF)));
        if (leer && ap_leer) {                             /* HLT: Zeit bis zum naechsten Ereignis verstreichen lassen */
            uint32_t schritt = 2000; if (schritt > max_befehle - n) schritt = max_befehle - n;
            vm_pc_zeit_vor(pc, ((uint64_t)schritt * je) >> 16);
            n += schritt; c->tsc += schritt; if (ap_a) pc->cpu2.tsc = c->tsc; pc->warte = 1; vm_apic_zeit(pc);
            continue;
        }
        if (!leer && !ap_a) {                              /* Stapellauf bis zur naechsten Zeitmarke (alle 32 Befehle) */
            uint32_t lim = 32 - (teil & 31); if (lim > max_befehle - n) lim = max_befehle - n;
            int stopp = 0;
            uint32_t m = vm_cpu_laufen(c, lim, &pc->warte, &pc->aus_angefordert, &pc->neustart_angefordert, &stopp);
            if (stopp) m--;                                /* BIOS wartet: dieser Befehl zaehlt nicht (wie beim Einzelschritt) */
            n += m; pc->befehle += m; pc->pit_rest += (uint64_t)m * je; teil += m;
            if (stopp) {
                uint32_t schritt = 2000; if (schritt > max_befehle - n) schritt = max_befehle - n;
                vm_pc_zeit_vor(pc, ((uint64_t)schritt * je) >> 16);
                n += schritt; c->tsc += schritt;
                continue;
            }
            if (m && (teil & 31) == 0) {
                pc->pit_takt += pc->pit_rest >> 16; pc->pit_rest &= 0xFFFF;
                vm_pit_takt(pc); vm_apic_zeit(pc);
            }
            continue;
        }
        if (leer) c->tsc++; else vm_cpu_schritt(c);
        if (ap_a) {
            pc->cpu2.tsc = c->tsc;
            pc->cur = 1; vm_cpu_schritt(&pc->cpu2); pc->cur = 0;
            if (pc->cpu2.shutdown) pc->ap_zustand = 0;
        }
        if (pc->warte) {                                   /* BIOS wartet auf Taste/Zeit: Zeit weiterdrehen, aber Eingaben zulassen */
            uint32_t schritt = 2000; if (schritt > max_befehle - n) schritt = max_befehle - n;
            vm_pc_zeit_vor(pc, ((uint64_t)schritt * je) >> 16);
            n += schritt; c->tsc += schritt;
            continue;
        }
        n++;
        pc->befehle++;
        pc->pit_rest += je;
        if ((++teil & 31) == 0) {
            pc->pit_takt += pc->pit_rest >> 16; pc->pit_rest &= 0xFFFF;
            vm_pit_takt(pc); vm_apic_zeit(pc);
        }
    }
    pc->pit_takt += pc->pit_rest >> 16; pc->pit_rest &= 0xFFFF;
    vm_pit_takt(pc); vm_apic_zeit(pc);
    return (int)n;
}

void vm_pc_taste(vm_pc* pc, int sc, int gedrueckt, int erweitert) {
    if (!pc->kb_aktiv) return;
    if (erweitert) vm_kbc_push(pc, 0xE0, 0);
    vm_kbc_push(pc, (uint8_t)((sc & 0x7F) | (gedrueckt ? 0 : 0x80)), 0);
}

/* Ereignisse fuer den Handler des Gastes (INT 33h/0Ch): Bit 0 Bewegung, 1/2 links gedrueckt/losgelassen, 3/4 rechts, 5/6 Mitte.
 * Zugestellt wird ueber IRQ 12 (Vektor 74h): dort ruft das BIOS den Handler auf (siehe vmpc_bios.h). */
static void vm_m33_ereignis(vm_pc* pc, int ev) {
    if (ev) pc->m33_ev_n++;
    ev &= pc->m33_mask;
    if (!ev || !pc->m33_mask || pc->aux_modus_strom || pc->m33_aus) return;
    pc->m33_ev |= ev;
    pc->pic[1].imr &= (uint8_t)~(1 << 4); pc->pic[0].imr &= (uint8_t)~(1 << 2);   /* IRQ 12 und die Kaskade freigeben */
    if (!pc->m33_in) vm_irq_heben(pc, 12);
}

static int vm_maus_tasten_aendern(vm_pc* pc, int tasten) {
    int alt = pc->maus_tasten, ev = 0;
    for (int k = 0; k < 3; k++) {
        int a = (alt >> k) & 1, b = (tasten >> k) & 1;
        if (!a && b) { pc->maus_presse[k]++; ev |= 2 << (k * 2); }
        if (a && !b) { pc->maus_loslass[k]++; ev |= 4 << (k * 2); }
    }
    pc->maus_tasten = tasten & 7;
    return ev;
}

void vm_pc_maus(vm_pc* pc, int dx, int dy, int tasten) {
    int ev = vm_maus_tasten_aendern(pc, tasten);
    int ax = pc->maus_x, ay = pc->maus_y;
    pc->maus_x += dx; pc->maus_y += dy;
    if (pc->maus_x < pc->maus_min_x) pc->maus_x = pc->maus_min_x;
    if (pc->maus_x > pc->maus_max_x) pc->maus_x = pc->maus_max_x;
    if (pc->maus_y < pc->maus_min_y) pc->maus_y = pc->maus_min_y;
    if (pc->maus_y > pc->maus_max_y) pc->maus_y = pc->maus_max_y;
    if (pc->maus_x != ax || pc->maus_y != ay) ev |= 1;
    pc->maus_dx += dx; pc->maus_dy += dy; pc->mick_x += dx; pc->mick_y += dy; pc->m33_mx += dx; pc->m33_my += dy;
    if (pc->aux_modus_strom) vm_aux_paket(pc);
    else { pc->maus_dx = 0; pc->maus_dy = 0; vm_m33_ereignis(pc, ev); }
}

/* Absolute Lage des Wirts (Bildpunkte des Gastfensters): auf den Bereich abbilden, den das Programm ueber INT 33h/07h und 08h
 * eingestellt hat (Standard 0..639 x 0..199 bzw. die Bildschirmhoehe), damit der Zeiger des Spiels unter dem echten Zeiger liegt. */
void vm_pc_maus_abs(vm_pc* pc, int x, int y, int tasten) {
    int dx = x - pc->maus_gx, dy = y - pc->maus_gy;
    int ev = vm_maus_tasten_aendern(pc, tasten);
    pc->maus_gx = x; pc->maus_gy = y;
    int hw = pc->maus_host_w > 1 ? pc->maus_host_w : 640, hh = pc->maus_host_h > 1 ? pc->maus_host_h : 200;
    int ax = pc->maus_x, ay = pc->maus_y;
    if (pc->aux_modus_strom) { pc->maus_x = x; pc->maus_y = y; }
    else {
        int nx = pc->maus_min_x + (int)((int64_t)x * (pc->maus_max_x - pc->maus_min_x) / (hw - 1));
        int ny = pc->maus_min_y + (int)((int64_t)y * (pc->maus_max_y - pc->maus_min_y) / (hh - 1));
        if (nx < pc->maus_min_x) nx = pc->maus_min_x; if (nx > pc->maus_max_x) nx = pc->maus_max_x;
        if (ny < pc->maus_min_y) ny = pc->maus_min_y; if (ny > pc->maus_max_y) ny = pc->maus_max_y;
        pc->maus_x = nx; pc->maus_y = ny;
    }
    if (pc->maus_x != ax || pc->maus_y != ay) ev |= 1;
    pc->maus_dx += dx; pc->maus_dy += dy; pc->mick_x += dx; pc->mick_y += dy; pc->m33_mx += dx; pc->m33_my += dy;
    if (pc->aux_modus_strom) vm_aux_paket(pc); else { pc->maus_dx = 0; pc->maus_dy = 0; vm_m33_ereignis(pc, ev); }
}
