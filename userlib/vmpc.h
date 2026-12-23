/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
#ifndef VMPC_H
#define VMPC_H
/*
 * vmpc.h - der virtuelle PC: Speicherplan, Interrupt-Controller (8259), Zeitgeber (8253), Tastatur-/Maus-Controller (8042),
 * CMOS-Uhr, VGA, Laufwerke und ein eingebautes BIOS (Dienste werden vom Programm selbst erledigt, siehe vmpc_bios.h).
 *
 * Reine Rechenschicht ohne Betriebssystem-Aufrufe: alles Aeussere (Dateien, Uhrzeit, Schrift) kommt ueber die Rueckrufe
 * in vm_pc. So laeuft dieselbe Maschine im Programm "Virtuelle Maschine" (userprog/vm.c) und im Host-Test (tools/vmpc_test.c).
 *
 * Stand: Real Mode (DOS, Spiele, Boot-Sektoren). Text-, 256-Farben- und 16-Farben-VGA; Diskette, Festplatte; PS/2-Tastatur
 * und -Maus. Geschuetzter Modus / Paging / Windows 95 und neuer: noch nicht (siehe VM_STATUS.md).
 */
#include "vmcpu.h"
#include "vmpc_uefi_typ.h"

/* Gast-RAM bis 8 GB. Bis 3 GB liegt das RAM ab Adresse 0 am Stueck. Darueber bleibt [3 GB, 4 GB) als PCI-/Geraetefenster frei
 * (APIC, AHCI ... liegen dort), der Rest steht ab 4 GB. Der Puffer des Programms ist adressgleich zum Gast (Gast-Adresse = Offset),
 * das Loch kostet also 1 GB Hostspeicher, wird aber nie als RAM benutzt. */
#define VMPC_RAM_MAX (8ull << 30)
#define VMPC_LOCH_LO 0xC0000000ull
#define VMPC_LOCH_HI 0x100000000ull
static inline uint64_t vm_pc_puffer_bytes(uint64_t ram_gesamt) { return ram_gesamt > VMPC_LOCH_LO ? ram_gesamt + (VMPC_LOCH_HI - VMPC_LOCH_LO) : ram_gesamt; }

typedef struct {
    int      vorhanden;
    int      diskette;              /* 1 = Diskette (A:/B:), 0 = Festplatte */
    uint32_t sektoren;              /* Gesamtzahl 512-Byte-Sektoren */
    uint32_t zyl, koepfe, spt;      /* CHS-Geometrie fuer INT 13h */
    int      nur_lesen;
} vm_laufwerk;

typedef struct vm_pc vm_pc;
typedef struct { uint32_t id, tpr, ldr, dfr, svr, lvt[7], tinit, tdiv, esr, icr_lo, icr_hi, isr[8], irr[8], tmr[8]; uint64_t tstart; int tlaeuft, base_en; } vm_lapic;
/* ---- IDE (ATA/ATAPI) auf Registerebene, 8237-DMA und Diskettencontroller 82077 (siehe vmpc_ide.h, vmpc_fdc.h) ---- */
typedef struct { uint8_t nsect, lbal, lbam, lbah, nsect_h, lbal_h, lbam_h, lbah_h, feat, feat_h, err, status; } vm_ide_reg;
typedef struct {
    vm_ide_reg r[2];                                          /* Registersatz je Laufwerk (Master/Slave) */
    uint8_t dev, ctl, modus, multi, dma_flag, cmd, wr, bm_cmd, bm_st, ent_eot, dma_lauf, pa_art;
    uint8_t cdb[12];
    uint32_t pos, len, rest, pa_rest, pa_off, pa_lba, pa_len, bm_prd, prd_i, ent_adr, ent_rest;
    uint64_t lba;
    uint8_t resp[512];
    uint8_t buf[65536];
} vm_ide_k;
typedef struct { uint16_t adr[4], cnt[4], badr[4], bcnt[4]; uint8_t page[4], mode[4], maske, ff, status, cmd; } vm_dma8237;
typedef struct {                                                  /* virtuelles TPM 2.0 (siehe vmpc_tpm.h) */
    uint8_t in[4096], out[4096]; uint32_t in_n, out_n, out_pos;
    int zustand, lok, seized, pending, gestartet, heruntergefahren;   /* zustand: 0 leerlauf, 1 bereit, 2 Empfang, 4 Antwort */
    uint32_t int_en, int_sts; uint8_t int_vec;
    uint8_t pcr1[24][20], pcr2[24][32]; uint32_t pcr_zaehler, reset_zaehler;
    uint8_t rng[32]; uint64_t rng_zaehler, takt_ms;
} vm_tpm;
typedef struct {
    uint8_t dor, dsr, cfg, spec[2], lock, perp, cmd, nbyte, nerw, par[10], res[10], nres, kres, phase;
    uint8_t pcn[4], wechsel[2], pend_n, pend_st0[4], pend_pcn[4];
} vm_fdc;
struct vm_pc {
    vm_cpu cpu;
    uint8_t* ram; uint64_t ram_groesse;        /* oberes Ende des Puffers (Gast-Adresse) */
    uint64_t ram_tief;                           /* RAM unterhalb des Lochs: min(RAM, 3 GB) */

    /* ---- Rueckrufe des Programms ---- */
    void* host;
    int      (*disk_lesen)(void* host, int lw, uint32_t lba, uint32_t n, void* puffer);
    int      (*disk_schreiben)(void* host, int lw, uint32_t lba, uint32_t n, const void* puffer);
    void     (*uhrzeit)(void* host, int* jahr, int* monat, int* tag, int* std, int* min, int* sek);
    const uint8_t* (*schrift)(void* host, int zeichen);     /* 16 Bytes, 8x16 (CP437), 0 = leer */

    /* ---- Laufwerke: 0/1 = A:/B:, 2.. = Festplatten 0x80.. ---- */
    vm_laufwerk lw[6];
    int boot_reihenfolge[3];        /* 0 = A:, 2 = C:, 5 = CD (Index in lw) */
    int emu_aktiv, emu_lw; uint32_t emu_versatz; vm_laufwerk emu_alt;   /* El Torito: Diskette/Platte aus dem CD-Abbild (Versatz in 512-Byte-Sektoren) */

    /* ---- Zeit ---- */
    uint64_t pit_takt;              /* 1,193182 MHz seit Reset */
    uint32_t pit_je_befehl_16;      /* 16.16 Festkomma: PIT-Takte pro Befehl */
    uint64_t pit_rest;              /* Bruchteil */
    uint64_t befehle;

    /* ---- PIC ---- */
    struct { uint8_t irr, isr, imr, vec, icw_stufe, icw4, lies_isr, init, auto_eoi; } pic[2];
    /* ---- PIT ---- */
    struct {
        uint16_t reload; uint32_t zaehler; int modus, zugriff, bcd, zustand_hi, gate, ausgang;
        uint16_t latch; int latch_da, latch_hi; uint64_t t0; int geladen; int lese_hi; uint16_t schreibe_lo; int sch_hi;
    } pit[3];
    uint8_t port61;
    /* ---- 8042 ---- */
    uint8_t kbc_aus[64]; uint8_t kbc_aus_quelle[64]; int kbc_n, kbc_k; uint8_t kbc_latch; int kbc_gelesen;   /* Ausgabepuffer-Warteschlange */
    uint8_t kbc_cmd; int kbc_cmd_wartet; uint8_t kbc_config; uint8_t kbc_ausgang;
    int kb_cmd, aux_cmd, aux_modus_strom, aux_abtastrate, aux_aufl, aux_id, aux_wrap, aux_skalierung;
    int aux_abtast_folge[3];
    int kb_aktiv, aux_aktiv;
    /* ---- CMOS ---- */
    uint8_t cmos[128]; int cmos_idx;
    /* ---- VGA ---- */
    uint8_t* plane[4];              /* vier Ebenen zu je 64 KB */
    uint8_t  seq[8], gc[9], crtc[0x19], ac[0x15], misc; uint8_t dac[256][3];
    int seq_idx, gc_idx, crtc_idx, ac_idx, ac_ff, dac_lese_idx, dac_schreib_idx, dac_lese_ph, dac_schreib_ph, dac_maske;
    uint8_t latch[4];
    uint8_t vga_status_wechsel; int vga_font_geaendert;
    uint8_t schrift_ebene2[8192];
    /* ---- Tastatur (BIOS) ---- */
    int mod_stand;                  /* umschalt/strg/alt-Zustand fuer INT 9 */
    int e0_prefix;
    /* ---- Maus (eingebauter INT 33h) ---- */
    int maus_x, maus_y, maus_tasten, maus_min_x, maus_max_x, maus_min_y, maus_max_y, maus_sichtbar, maus_dx, maus_dy;
    int maus_ein;
    uint16_t b13_log[64][6]; int b13_n; uint32_t b13_zahl[256]; uint32_t b13_schreib_n, b13_lese_n;   /* Fehlersuche INT 13h: die ersten 64 fehlgeschlagenen Aufrufe (AX,CX,DX davor, Status, Laufwerk, Emulation), Zaehler je Funktion */
    uint16_t m33_log[48][6]; int m33_log_n, m33_ev_n, m33_irq_n; int m33_ivt_n; uint32_t m33_ivt_alt;   /* Vektor-Waechter: wie oft der Gast INT 33h umgebogen hat, zuletzt gefundener Wert */   /* Aufzeichnung der letzten INT-33h-Aufrufe (AX,BX,CX,DX davor; AX,BX danach) */
    int maus_cnt_x, maus_cnt_y, maus_presse[3], maus_loslass[3];
    int mick_x, mick_y;                                   /* INT 33h/0Bh: Bewegung seit dem letzten Abruf */
    int maus_host_w, maus_host_h, maus_gx, maus_gy;       /* Zeigerlage im Fenster des Wirts (Bildpunkte) -> wird auf den Bereich des Treibers (07h/08h) abgebildet */
    uint16_t m33_mask, m33_seg, m33_off;                  /* INT 33h/0Ch: Ereignis-Handler des Gastes (Maske, Adresse) */
    int m33_ev, m33_in, m33_mx, m33_my;                   /* anstehende Ereignisse, Handler laeuft, Bewegung seit dem letzten Aufruf */
    uint64_t m33_r[8]; vm_seg m33_s[4];                   /* Register des unterbrochenen Programms waehrend des Handlers (ES, DS, FS, GS) */
    int m33_ratio_x, m33_ratio_y, m33_dbl, m33_sens_x, m33_sens_y, m33_sens_dbl, m33_aus;   /* 0Fh, 13h, 1Ah/1Bh, 1Fh/20h */
    uint16_t m_seg, m_off; int m_groesse, m_n, m_in_handler; uint8_t m_paket[8];   /* INT 15h/C2h: Zeigegeraet-Handler */
    /* ---- BIOS ---- */
    int a20;
    int warte;                      /* 1 = ein BIOS-Dienst wartet (z.B. Tastatur): Host darf Zeit vergehen lassen */
    int in_int8;
    int neustart_angefordert;
    int angehalten_dauer;
    /* ---- 64-Bit-Plattform: serielle Schnittstelle, PCI, AHCI (siehe vmpc_plat.h) ---- */
    struct { uint8_t ier, lcr, mcr, msr, scr, dll, dlm, fcr; int thre_pend; uint8_t in[256]; int in_n; } ser;
    uint8_t  ser_aus[16384]; uint32_t ser_w, ser_r;          /* Ausgabe der seriellen Schnittstelle (Host liest) */
    uint32_t pci_adr;
    uint8_t  pci_cfg[4][256];                                 /* 0 Host-Bruecke, 1 ISA-Bruecke, 2 AHCI, 3 IDE (Geraet 1, Funktion 1) */
    struct {
        uint32_t ghc, is;
        struct { uint32_t clb, clbu, fb, fbu, pis, pie, cmd, tfd, sig, ssts, sctl, serr, sact, ci; } p[2];
    } ahci;
    uint8_t  cd_sense[3]; int cd_wechsel;                     /* CD-Laufwerk: letzte Fehlerangabe, Medium gewechselt */
    vm_lapic apic, apic2;                                     /* Local-APIC: BSP und zweiter Kern */
    int cur, ap_zustand;                                      /* cur: Kern, der gerade ausgefuehrt wird (0/1); ap_zustand: 0 aus, 1 wartet auf Start-IPI, 2 laeuft */
    struct { uint32_t idx, id, remote; uint64_t red[24]; } ioapic;
    uint32_t irq_lvl;                                         /* Pegel der Interrupt-Leitungen (Bit = Eingang) */
    vm_ide_k ide[2];                                          /* primaerer/sekundaerer IDE-Kanal */
    vm_dma8237 dma;
    vm_fdc fdc;
    vm_tpm tpm;
    uint16_t pm_sts, pm_en;
    int      aus_angefordert;                                 /* Gast hat per ACPI ausgeschaltet */
    int      lx_modus;                                        /* 1 = Linux per Direktstart (keine BIOS-Dienste) */
    uint32_t video_ver;             /* zaehlt jede Aenderung am Bildspeicher/Register (Host: Neuzeichnen) */
    char meldung[96];
    vm_uefi uefi;                       /* UEFI-Firmware-Zustand (steht hinter meldung: wird bei neustart nicht mitgeloescht) */
    int uefi_modus;                     /* 1 = UEFI-Start statt BIOS */
    vm_cpu cpu2;                        /* zweiter Kern (nur mit smp = 1; Zustand wird beim Start-IPI aufgebaut) */
    int smp;                            /* 1 = zwei Kerne anbieten (MADT, CPUID) */
    int ide_modus;                      /* 1 = IDE-Steuerung (PIIX3) statt AHCI anbieten */
    int tpm_an; uint8_t tpm_seed[32];   /* 1 = TPM 2.0 anbieten (ACPI-Tabelle, Speicherfenster bei 0xFED40000); tpm_seed: Zufallsquelle vom Host */
    uint8_t* nv_buf; uint32_t nv_n; int nv_neu;   /* NVRAM der Firmware (Host-Puffer VM_NV_MAX Bytes; nv_neu = Host soll speichern) */
    const uint8_t* sb_bund; uint32_t sb_bund_n;   /* Secure-Boot-Schluesseldatei des Benutzers (W95SBK01) */
    char uefi_cmd[512];                 /* Startoptionen fuer EFI-Programme (LoadOptions), z. B. Linux-Kommandozeile */
};

#define LA(pc)   ((pc)->cur ? &(pc)->apic2 : &(pc)->apic)
#define CPUK(pc) ((pc)->cur ? &(pc)->cpu2 : &(pc)->cpu)

/* ---- Schnittstelle ---- */
void     vm_uefi_start(vm_pc* pc);
void     vm_uefi_nv_export(vm_pc* pc);
void     vm_uefi_io(vm_pc* pc, uint32_t v);
int      vm_pc_init(vm_pc* pc, uint8_t* ram, uint64_t ram_gesamt, uint8_t* ebenen /* 4*64 KB */);   /* ram: vm_pc_puffer_bytes(ram_gesamt) Bytes */
void     vm_pc_neustart(vm_pc* pc);                       /* Reset + Start vom ersten startfaehigen Laufwerk (INT 19h) */
int      vm_pc_laufwerk_setzen(vm_pc* pc, int lw, uint32_t sektoren, int diskette, int nur_lesen);
void     vm_pc_laufwerk_entfernen(vm_pc* pc, int lw);
int      vm_pc_laufen(vm_pc* pc, uint32_t max_befehle);    /* liefert die Zahl ausgefuehrter Befehle; 0 = nichts (angehalten/wartet) */
void     vm_pc_taste(vm_pc* pc, int scancode_set1, int gedrueckt, int erweitert);
void     vm_pc_maus(vm_pc* pc, int dx, int dy, int tasten /* Bit0 links, 1 rechts, 2 mitte */);
void     vm_pc_maus_abs(vm_pc* pc, int x, int y, int tasten);   /* absolute Lage im Gastbildschirm (fuer INT 33h-Anwendungen) */
int      vm_pc_bild(vm_pc* pc, uint32_t* ziel, int ziel_max_pixel, int* w, int* h);   /* Bild des Gast-Bildschirms (Spalten x Zeilen) */
typedef int (*vm_lies_fn)(void* h, int was /* 0 Kern, 1 Initrd */, uint32_t pos, void* ziel, uint32_t n);
int      vm_pc_linux_start(vm_pc* pc, vm_lies_fn lies, void* lh, uint32_t klen, uint32_t ilen, const char* cmdline);   /* 64-Bit-Linux (bzImage) direkt starten */
int      vm_pc_seriell_lesen(vm_pc* pc, char* ziel, int max);   /* Ausgabe der seriellen Schnittstelle abholen */
void     vm_pc_seriell_senden(vm_pc* pc, int zeichen);
int      vm_snd_holen(int16_t* ziel, int max_rahmen);        /* Soundkarte: erzeugte Stereo-Rahmen (16 Bit, vm_snd_rate() Hz) abholen */
int      vm_snd_bereit(void);
int      vm_snd_benutzt(void);
int      vm_snd_rate(void);
void     vm_snd_start_neu(void);
void     vm_pc_zeit_vor(vm_pc* pc, uint64_t pit_takte);    /* Zeit weiterlaufen lassen ohne Befehle (Gast wartet) */

#ifdef VMPC_IMPL
#include "vmpc_geraete.h"
#include "vmpc_dsdt.h"
#include "vmpc_tpm.h"
#include "vmpc_apic.h"
#include "vmpc_plat.h"
#include "vmpc_ide.h"
#include "vmpc_fdc.h"
#include "vmpc_snd.h"
#include "vmpc_vga.h"
#include "vmpc_bios.h"
#include "vmpc_fs.h"
#include "vmpc_uefi.h"
#include "vmpc_kern.h"
#endif
#endif
