/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
#include "sdhci.h"
#include "pci.h"
#include "vmm.h"
#include "timer.h"
#include "serial.h"
#include "string.h"
#include "blockdev.h"
#include "blk_mount.h"
#include "treiber.h"
#include "mmc_kern.h"

/* Registeroffsets (SD Host Controller Simplified Spec) */
#define R_BLKSIZE   0x04
#define R_BLKCNT    0x06
#define R_ARG       0x08
#define R_XFERMODE  0x0C
#define R_CMD       0x0E
#define R_RESP      0x10
#define R_DATA      0x20
#define R_STATE     0x24
#define R_HOSTCTL   0x28
#define R_POWER     0x29
#define R_CLOCK     0x2C
#define R_TIMEOUT   0x2E
#define R_RESET     0x2F
#define R_INT       0x30
#define R_INTEN     0x34
#define R_SIGEN     0x38
#define R_CAPS      0x40
#define R_VERSION   0xFE

#define ST_CMD_INHIBIT 0x1
#define ST_DAT_INHIBIT 0x2
#define ST_CARD_IN     (1u << 16)

#define INT_CMD_DONE   0x0001
#define INT_XFER_DONE  0x0002
#define INT_BUF_WR     0x0010
#define INT_BUF_RD     0x0020
#define INT_ERROR      0x8000

#define CMD_NONE  0x00
#define CMD_R2    0x09
#define CMD_R3    0x02
#define CMD_R1    0x1A
#define CMD_R1B   0x1B

struct sd_slot {
    volatile uint8_t* reg;
    int      belegt;        /* Slot existiert (Controller vorhanden) */
    int      karte;         /* Karte initialisiert und nutzbar */
    int      sdhc;
    uint32_t rca;
    uint64_t sektoren;
    uint32_t basis_mhz;
    uint8_t  version;
    char     buchstaben[12];
    char     tname[16];     /* Treibername: "sdN", bei eMMC "eMMC-Speicher" */
    char     bname[8];
    volatile int sperre;
    int      fehler;
    /* eMMC (Stufe 5) */
    int      mmc;           /* 1 = die Karte ist ein MMC/eMMC-Baustein */
    int      eingebaut;     /* 1 = fest eingebauter Slot: einmal beim Start einrichten, nie auf Entnehmen pruefen */
    int      sondiert;      /* 1 = ein Slot ohne Kartenkontakt wurde einmal auf eingebauten Speicher geprueft */
    int      eingebaut_versucht;
    int      host8bit;      /* Capabilities: 8-Bit-Bus am Controller */
    int      mmc_stufe;     /* 0..MMC_STUFEN-1, siehe mmc_kern.h; steigt bei Fehlern (Rueckfall) */
    uint8_t  spg;           /* Leistungsregisterwert (Spannung) */
    uint8_t  breite;        /* tatsaechliche Busbreite 1/4/8 */
    uint8_t  ext_rev;
    int      sektormodus;
    int      hs;
    uint32_t takt_khz;
    int      sek0_sig;      /* Lesetest: Sektor 0 endet mit 55 AA */
    int      gpt_kopf;      /* Lesetest: Sektor 1 beginnt mit "EFI PART" */
};
static int mmc_zaehler;

static struct sd_slot slots[SD_MAX_LAUFWERKE];
static int slot_anzahl;
static uint64_t letzter_tick;

static uint32_t r32(struct sd_slot* s, int o) { return *(volatile uint32_t*)(s->reg + o); }
static uint16_t r16(struct sd_slot* s, int o) { return *(volatile uint16_t*)(s->reg + o); }
static uint8_t  r8 (struct sd_slot* s, int o) { return *(volatile uint8_t*)(s->reg + o); }
static void w32(struct sd_slot* s, int o, uint32_t v) { *(volatile uint32_t*)(s->reg + o) = v; }
static void w16(struct sd_slot* s, int o, uint16_t v) { *(volatile uint16_t*)(s->reg + o) = v; }
static void w8 (struct sd_slot* s, int o, uint8_t v)  { *(volatile uint8_t*)(s->reg + o) = v; }

static void mmio_mappen(uint64_t phys, uint64_t groesse) {
    uint64_t start = phys & ~0xFFFULL;
    uint64_t ende = (phys + groesse + 0xFFF) & ~0xFFFULL;
    for (uint64_t a = start; a < ende; a += 0x1000ULL)
        vmm_map_page(a, a, PTE_PRESENT | PTE_WRITABLE | PTE_NOCACHE | PTE_WRITETHROUGH);
}

static void sperren(struct sd_slot* s)   { while (__sync_lock_test_and_set(&s->sperre, 1)) { } }
static void freigeben(struct sd_slot* s) { __sync_lock_release(&s->sperre); }

static int reset_bits(struct sd_slot* s, uint8_t bits) {
    w8(s, R_RESET, bits);
    uint64_t ende = timer_get_ticks() + 50;
    while (r8(s, R_RESET) & bits) if (timer_get_ticks() > ende) return -1;
    return 0;
}

/* Takt einstellen; ziel_khz = gewuenschte Obergrenze. */
static int takt_setzen(struct sd_slot* s, uint32_t ziel_khz) {
    uint32_t basis_khz = s->basis_mhz * 1000;
    uint32_t teil;     /* Wert N, tatsaechlicher Teiler = 2*N (N=0: Basistakt) */
    if (s->version >= 2) {
        teil = (basis_khz + 2 * ziel_khz - 1) / (2 * ziel_khz);
        if (basis_khz <= ziel_khz) teil = 0;
        if (teil > 1023) teil = 1023;
    } else {
        teil = 1;
        if (basis_khz <= ziel_khz) teil = 0;
        else while (teil < 128 && basis_khz / (2 * teil) > ziel_khz) teil <<= 1;
    }
    w16(s, R_CLOCK, 0);
    uint16_t c = (uint16_t)(((teil & 0xFF) << 8) | (((teil >> 8) & 3) << 6) | 1);
    w16(s, R_CLOCK, c);
    uint64_t ende = timer_get_ticks() + 50;
    while (!(r16(s, R_CLOCK) & 2)) if (timer_get_ticks() > ende) return -1;
    w16(s, R_CLOCK, c | 4);
    return 0;
}

/* Ein Kommando. Rueckgabe 0 = ok, -1 = Fehler/Timeout. */
static int kommando(struct sd_slot* s, uint32_t idx, uint32_t arg, uint32_t typ,
                    uint32_t xfermode, int daten, uint32_t* resp) {
    uint64_t ende = timer_get_ticks() + 100;
    uint32_t inh = ST_CMD_INHIBIT | ((daten || typ == CMD_R1B) ? ST_DAT_INHIBIT : 0);
    while (r32(s, R_STATE) & inh) {
        if (timer_get_ticks() > ende) { reset_bits(s, 0x06); return -1; }
    }
    w32(s, R_INT, 0xFFFFFFFFu);
    w32(s, R_ARG, arg);
    if (daten) w16(s, R_XFERMODE, (uint16_t)xfermode);
    else w16(s, R_XFERMODE, 0);
    w16(s, R_CMD, (uint16_t)((idx << 8) | typ | (daten ? 0x20 : 0)));

    ende = timer_get_ticks() + 100;
    uint32_t st;
    for (;;) {
        st = r32(s, R_INT);
        if (st & (INT_ERROR | INT_CMD_DONE)) break;
        if (timer_get_ticks() > ende) { reset_bits(s, 0x06); return -1; }
    }
    if (st & INT_ERROR) {
        w32(s, R_INT, 0xFFFFFFFFu);
        reset_bits(s, 0x06);
        return -1;
    }
    w32(s, R_INT, INT_CMD_DONE);
    if (resp) {
        resp[0] = r32(s, R_RESP);
        if (typ == CMD_R2) { resp[1] = r32(s, R_RESP + 4); resp[2] = r32(s, R_RESP + 8); resp[3] = r32(s, R_RESP + 12); }
    }
    if (typ == CMD_R1B && !daten) {
        ende = timer_get_ticks() + 300;
        for (;;) {
            st = r32(s, R_INT);
            if (st & (INT_ERROR | INT_XFER_DONE)) break;
            if (timer_get_ticks() > ende) { reset_bits(s, 0x06); return -1; }
        }
        w32(s, R_INT, 0xFFFFFFFFu);
        if (st & INT_ERROR) { reset_bits(s, 0x06); return -1; }
    }
    return 0;
}

static int app_kommando(struct sd_slot* s, uint32_t idx, uint32_t arg, uint32_t typ, uint32_t* resp) {
    if (kommando(s, 55, s->rca << 16, CMD_R1, 0, 0, 0) != 0) return -1;
    return kommando(s, idx, arg, typ, 0, 0, resp);
}

static uint32_t csd_bits(const uint32_t* r, int hi, int lo) { return mmc_csd_bits(r, hi, lo); }

static void karte_vergessen(struct sd_slot* s);
static int mmc_starten(struct sd_slot* s);

static int karte_starten(struct sd_slot* s, int nr, int nur_mmc) {
    uint32_t resp[4];
    s->karte = 0; s->sdhc = 0; s->rca = 0; s->sektoren = 0; s->mmc = 0;

    w8(s, R_HOSTCTL, r8(s, R_HOSTCTL) & ~0x26);   /* 1 Bit (auch 8 Bit aus), Normalgeschwindigkeit */
    if (takt_setzen(s, 400) != 0) return -1;
    timer_busy_delay_ms(10);

    if (kommando(s, 0, 0, CMD_NONE, 0, 0, 0) != 0) return -1;
    timer_busy_delay_ms(2);
    if (nur_mmc) return mmc_starten(s);          /* Sonde an einem Slot ohne Kartenkontakt: nur eingebauter Speicher zaehlt */
    int v2 = (kommando(s, 8, 0x1AA, CMD_R1, 0, 0, resp) == 0 && (resp[0] & 0xFFF) == 0x1AA);
    if (!v2) { kommando(s, 0, 0, CMD_NONE, 0, 0, 0); timer_busy_delay_ms(2); }

    uint32_t ocr = 0;
    uint64_t ende = timer_get_ticks() + 200;
    int erster = 1;
    for (;;) {
        if (app_kommando(s, 41, 0x00FF8000u | (v2 ? (1u << 30) : 0), CMD_R3, resp) != 0) {
            /* Kein CMD8-Echo und CMD55/ACMD41 unbeantwortet: keine SD-Karte. Naechster Versuch: MMC/eMMC (JESD84: CMD1). */
            if (erster && !v2) return mmc_starten(s);
            return -1;
        }
        erster = 0;
        ocr = resp[0];
        if (ocr & 0x80000000u) break;
        if (timer_get_ticks() > ende) return -1;
        timer_busy_delay_ms(10);
    }
    s->sdhc = (ocr & (1u << 30)) ? 1 : 0;

    if (kommando(s, 2, 0, CMD_R2, 0, 0, resp) != 0) return -1;
    if (kommando(s, 3, 0, CMD_R1, 0, 0, resp) != 0) return -1;
    s->rca = resp[0] >> 16;
    if (kommando(s, 9, s->rca << 16, CMD_R2, 0, 0, resp) != 0) return -1;

    if (csd_bits(resp, 127, 126) == 0) {
        uint32_t c_size = csd_bits(resp, 73, 62);
        uint32_t mult = csd_bits(resp, 49, 47);
        uint32_t bl = csd_bits(resp, 83, 80);
        s->sektoren = ((uint64_t)(c_size + 1) << (mult + 2)) * ((uint64_t)1 << bl) / 512;
    } else {
        s->sektoren = ((uint64_t)csd_bits(resp, 69, 48) + 1) * 1024;
    }
    if (s->sektoren == 0) return -1;

    if (kommando(s, 7, s->rca << 16, CMD_R1B, 0, 0, resp) != 0) return -1;
    if (!s->sdhc && kommando(s, 16, 512, CMD_R1, 0, 0, resp) != 0) return -1;

    /* 4-Bit-Bus (alle SD-Karten muessen das koennen) */
    if (app_kommando(s, 6, 2, CMD_R1, resp) == 0) w8(s, R_HOSTCTL, r8(s, R_HOSTCTL) | 0x02);
    if (takt_setzen(s, 25000) != 0) return -1;

    s->karte = 1;
    (void)nr;
    return 0;
}

/* Gemeinsamer Datenpfad (SD und MMC): idx = Kommandonummer (SD/MMC: 17/18 lesen, 24/25 schreiben, MMC zusaetzlich 8 = EXT_CSD lesen) */
static int daten_transfer(struct sd_slot* s, uint32_t idx, uint32_t arg, uint32_t count, void* buf, int schreiben) {
    uint32_t* p = (uint32_t*)buf;
    w16(s, R_BLKSIZE, 0x7000 | 512);
    w16(s, R_BLKCNT, (uint16_t)count);
    w8(s, R_TIMEOUT, 0x0E);
    uint32_t mode = 0x02;                       /* Block-Count-Enable */
    if (!schreiben) mode |= 0x10;               /* Richtung: lesen */
    if (count > 1) mode |= 0x20 | 0x04;         /* Multi-Block + Auto-CMD12 */
    if (kommando(s, idx, arg, CMD_R1, mode, 1, 0) != 0) return -1;

    uint32_t flag = schreiben ? INT_BUF_WR : INT_BUF_RD;
    for (uint32_t b = 0; b < count; b++) {
        uint64_t ende = timer_get_ticks() + 300;
        uint32_t st;
        for (;;) {
            st = r32(s, R_INT);
            if (st & (INT_ERROR | flag)) break;
            if (timer_get_ticks() > ende) { reset_bits(s, 0x06); return -1; }
        }
        if (st & INT_ERROR) { w32(s, R_INT, 0xFFFFFFFFu); reset_bits(s, 0x06); return -1; }
        w32(s, R_INT, flag);
        if (schreiben) for (int i = 0; i < 128; i++) w32(s, R_DATA, p[b * 128 + i]);
        else           for (int i = 0; i < 128; i++) p[b * 128 + i] = r32(s, R_DATA);
    }
    uint64_t ende = timer_get_ticks() + 500;
    for (;;) {
        uint32_t st = r32(s, R_INT);
        if (st & INT_ERROR) { w32(s, R_INT, 0xFFFFFFFFu); reset_bits(s, 0x06); return -1; }
        if (st & INT_XFER_DONE) break;
        if (timer_get_ticks() > ende) { reset_bits(s, 0x06); return -1; }
    }
    w32(s, R_INT, INT_XFER_DONE);
    return 0;
}

static int daten_lesen_schreiben(struct sd_slot* s, uint32_t lba, uint32_t count, void* buf, int schreiben) {
    uint32_t arg = s->sdhc ? lba : lba * 512;
    uint32_t idx = schreiben ? (count > 1 ? 25 : 24) : (count > 1 ? 18 : 17);
    return daten_transfer(s, idx, arg, count, buf, schreiben);
}

/* ───────── MMC / eMMC (Stufe 5, Dez 2026) ─────────
 * Nach JEDEC JESD84 geschrieben, auf echter eMMC-Hardware NICHT geprueft (QEMU kann am x86-SDHCI keine eMMC nachbilden; siehe MMC_STATUS.md).
 * Nicht umgesetzt: HS200/HS400 (1,8 V, Tuning), DDR, Boot-Partitionen, RPMB, Befehls-Warteschlange. Der Treiber formatiert und partitioniert nie selbst.
 */
static int mmc_status_pruefen(struct sd_slot* s) {
    uint32_t r1 = 0;
    if (kommando(s, 13, s->rca << 16, CMD_R1, 0, 0, &r1) != 0) return -1;
    return mmc_switch_fehler(r1) ? -1 : 0;
}

/* CMD6 SWITCH: ein Byte im EXT_CSD setzen und das Ergebnis pruefen */
static int mmc_switch(struct sd_slot* s, uint8_t index, uint8_t wert) {
    if (kommando(s, 6, mmc_switch_arg(index, wert), CMD_R1B, 0, 0, 0) != 0) return -1;
    return mmc_status_pruefen(s);
}

static int mmc_ext_csd_lesen(struct sd_slot* s, uint8_t* ext) {
    return daten_transfer(s, 8, 0, 1, ext, 0);     /* CMD8 mit 512-Byte-Datenphase */
}

/* Lesetest nach einem Umschalten: EXT_CSD nochmal lesen, Revision und Groesse muessen gleich sein */
static int mmc_lesetest(struct sd_slot* s, const uint8_t* ext0, int hs_erwartet) {
    uint32_t t32[128]; uint8_t* t = (uint8_t*)t32;
    if (mmc_ext_csd_lesen(s, t) != 0) return -1;
    if (t[MMC_EXT_REV] != ext0[MMC_EXT_REV] || mmc_ext_sec_count(t) != mmc_ext_sec_count(ext0)) return -1;
    if (hs_erwartet && t[MMC_EXT_HS_TIMING] != 1) return -1;
    return 0;
}

static int mmc_starten(struct sd_slot* s) {
    uint32_t resp[4];
    uint32_t e32[128]; uint8_t* ext = (uint8_t*)e32;
    s->mmc = 0;
    if (kommando(s, 0, 0, CMD_NONE, 0, 0, 0) != 0) return -1;
    timer_busy_delay_ms(2);

    uint32_t ocr = 0;
    uint64_t ende = timer_get_ticks() + 150;               /* JESD84: hoechstens etwa 1 s */
    for (;;) {
        if (kommando(s, 1, mmc_cmd1_arg(s->spg), CMD_R3, 0, 0, resp) != 0) return -1;
        ocr = resp[0];
        if (mmc_ocr_fertig(ocr)) break;
        if (timer_get_ticks() > ende) return -1;
        timer_busy_delay_ms(10);
    }
    s->sektormodus = mmc_ocr_sektormodus(ocr);
    s->sdhc = s->sektormodus;                              /* "Blockadressierung": derselbe Datenpfad wie SDHC */

    if (kommando(s, 2, 0, CMD_R2, 0, 0, resp) != 0) return -1;
    s->rca = 1;                                            /* bei MMC vergibt der Host die Adresse (ungleich 0) */
    if (kommando(s, 3, s->rca << 16, CMD_R1, 0, 0, resp) != 0) return -1;
    if (kommando(s, 9, s->rca << 16, CMD_R2, 0, 0, resp) != 0) return -1;
    uint32_t csd[4] = { resp[0], resp[1], resp[2], resp[3] };
    if (kommando(s, 7, s->rca << 16, CMD_R1B, 0, 0, resp) != 0) return -1;
    if (!s->sektormodus && kommando(s, 16, 512, CMD_R1, 0, 0, resp) != 0) return -1;

    /* Langsame Stufe (1 Bit, 400 kHz) steht noch: EXT_CSD lesen */
    if (mmc_ext_csd_lesen(s, ext) != 0) return -1;
    if (!mmc_ext_csd_gueltig(ext, s->sektormodus)) return -1;
    s->ext_rev = ext[MMC_EXT_REV];
    if (s->sektormodus || mmc_csd_groesse_im_ext(csd)) s->sektoren = mmc_ext_sec_count(ext);
    else s->sektoren = mmc_csd_sektoren(csd);
    if (s->sektoren == 0) return -1;

    /* Nur der Nutzdatenbereich: PARTITION_ACCESS auf 0. Boot1, Boot2 und RPMB werden nie angesprochen. */
    uint8_t cfg = ext[MMC_EXT_PARTITION_CONFIG];
    if (cfg & 7) {
        if (mmc_switch(s, MMC_EXT_PARTITION_CONFIG, mmc_partition_config_nutzdaten(cfg)) != 0) return -1;
        if (mmc_ext_csd_lesen(s, ext) != 0 || (ext[MMC_EXT_PARTITION_CONFIG] & 7)) return -1;
    }

    /* Busbreite: Stufenfolge 8 -> 4 -> 1 Bit, High-Speed erst nach einem Lesetest. Bei einem Fehler zaehlt die Stufe hoch,
     * die Karte wird neu aufgesetzt (der Aufrufer wiederholt). */
    int stufe = s->mmc_stufe;
    if (stufe == 0 && !s->host8bit) stufe = 1;
    int breite = mmc_stufe_breite(stufe);
    s->breite = 1; s->hs = 0; s->takt_khz = 400;
    if (breite > 1) {
        if (mmc_switch(s, MMC_EXT_BUS_WIDTH, breite == 8 ? 2 : 1) != 0) { s->mmc_stufe = stufe + 1; return -1; }
        uint8_t hc = r8(s, R_HOSTCTL) & ~0x22;
        w8(s, R_HOSTCTL, (uint8_t)(hc | (breite == 8 ? 0x20 : 0x02)));
        if (mmc_lesetest(s, ext, 0) != 0) { s->mmc_stufe = stufe + 1; return -1; }
        s->breite = (uint8_t)breite;
    }
    uint32_t hs_khz = mmc_stufe_hs(stufe) ? mmc_hs_takt_khz(ext) : 0;
    if (hs_khz) {
        if (mmc_switch(s, MMC_EXT_HS_TIMING, 1) != 0) { s->mmc_stufe = stufe + 1; return -1; }
        w8(s, R_HOSTCTL, r8(s, R_HOSTCTL) | 0x04);
        if (takt_setzen(s, hs_khz) != 0 || mmc_lesetest(s, ext, 1) != 0) { s->mmc_stufe = stufe + 1; return -1; }
        s->hs = 1; s->takt_khz = hs_khz;
    } else {
        if (takt_setzen(s, 20000) != 0 || mmc_lesetest(s, ext, 0) != 0) { s->mmc_stufe = stufe + 1; return -1; }
        s->takt_khz = 20000;
    }

    /* Nur Lesen zuerst: Sektor 0 und 1 lesen (Signatur, GPT-Kopf). Das Ergebnis steht hinter "Details >>" in der Festplattenverwaltung. */
    uint32_t b32[256]; uint8_t* b = (uint8_t*)b32;
    if (daten_lesen_schreiben(s, 0, 2, b, 0) != 0) { s->mmc_stufe = stufe + 1; return -1; }
    s->sek0_sig = (b[510] == 0x55 && b[511] == 0xAA);
    s->gpt_kopf = (memcmp(b + 512, "EFI PART", 8) == 0);

    s->mmc = 1; s->eingebaut = 1; s->karte = 1;
    return 0;
}

static struct sd_slot* slot_von(int drive) {
    int i = drive - SD_DRIVE_BASIS;
    if (i < 0 || i >= SD_MAX_LAUFWERKE || !slots[i].belegt) return 0;
    return &slots[i];
}

int sdhci_device_present(int drive) {
    struct sd_slot* s = slot_von(drive);
    return s && s->karte;
}

static int transfer(int drive, uint32_t lba, uint32_t count, void* buf, int schreiben) {
    struct sd_slot* s = slot_von(drive);
    if (!s || !s->karte) return -1;
    if ((uint64_t)lba + count > s->sektoren) return -1;
    /* eMMC: Schreiben erst, wenn der Lesetest (EXT_CSD, Sektor 0/1) fehlerfrei war und bisher kein Fehler auftrat */
    if (schreiben && s->mmc && s->fehler != 0) return -1;
    sperren(s);
    int rc = 0;
    uint8_t* p = (uint8_t*)buf;
    while (count && rc == 0) {
        uint32_t n = count > 128 ? 128 : count;
        rc = daten_lesen_schreiben(s, lba, n, p, schreiben);
        if (rc != 0) {   /* ein Wiederholungsversuch */
            uint32_t resp;
            kommando(s, 12, 0, CMD_R1B, 0, 0, &resp);
            rc = daten_lesen_schreiben(s, lba, n, p, schreiben);
        }
        lba += n; count -= n; p += n * 512;
    }
    if (rc != 0) s->fehler++;
    freigeben(s);
    return rc;
}

int sdhci_read_sectors(int drive, uint32_t lba, uint32_t count, void* buf) {
    return transfer(drive, lba, count, buf, 0);
}
int sdhci_write_sectors(int drive, uint32_t lba, uint32_t count, const void* buf) {
    return transfer(drive, lba, count, (void*)buf, 1);
}

static void zahl_an(char* d, int* p, uint64_t v) {
    char t[24]; int n = 0;
    if (!v) t[n++] = '0';
    while (v) { t[n++] = (char)('0' + v % 10); v /= 10; }
    while (n) d[(*p)++] = t[--n];
}
static void text_an(char* d, int* p, const char* t) { while (*t) d[(*p)++] = *t++; }

static void eintrag(struct sd_slot* s, int nr) {
    char info[80]; int p = 0;
    if (s->karte) {
        text_an(info, &p, s->mmc ? "eMMC, " : (s->sdhc ? "SDHC/SDXC, " : "SD, "));
        uint64_t mb = s->sektoren / 2048;
        if (mb >= 1024) { zahl_an(info, &p, mb / 1024); text_an(info, &p, " GB"); }
        else { zahl_an(info, &p, mb); text_an(info, &p, " MB"); }
        if (s->buchstaben[0]) {
            text_an(info, &p, ", ");
            for (int i = 0; s->buchstaben[i]; i++) { info[p++] = s->buchstaben[i]; info[p++] = ':'; }
        } else text_an(info, &p, ", kein FAT32/exFAT erkannt");
        if (s->mmc) text_an(info, &p, ", ungetestet auf echter Hardware");
        info[p] = 0;
        treiber_eintragen(s->tname, "1.0", info, TR_LAEUFT, s->mmc ? TK_LAUFWERKE : TK_LAUFWERKCONTROLLER);
    } else {
        treiber_eintragen(s->tname, "1.0", "SD-Kartenleser, keine Karte", TR_KEIN_GERAET, TK_LAUFWERKCONTROLLER);
    }
    (void)nr;
}

static void karte_vergessen(struct sd_slot* s) {
    int nr = (int)(s - slots);
    blk_aushaengen(s->buchstaben);
    s->buchstaben[0] = 0;
    blockdev_entfernen(SD_DRIVE_BASIS + nr);
    s->karte = 0;
    eintrag(s, nr);
}

/* modus 0: Karte nach dem Kartenkontakt (Normalfall, Wechselmedien)
 * modus 1: eingebauter Slot (Capabilities melden "eingebaut"): ohne Kartenkontakt, einmal beim Start
 * modus 2: Sonde an einem Slot ohne Kartenkontakt: nur ein eingebauter MMC/eMMC-Baustein zaehlt, ein Fehlschlag bleibt still */
static void karte_pruefen(struct sd_slot* s, int nr, int modus) {
    int da = modus ? 1 : ((r32(s, R_STATE) & ST_CARD_IN) != 0);
    if (da && !s->karte) {
        if (modus == 0) {
            timer_busy_delay_ms(100);   /* Kontakte prellen lassen */
            if (!(r32(s, R_STATE) & ST_CARD_IN)) return;
        }
        sperren(s);
        int rc = -1;
        /* Strom neu setzen: eine frisch eingelegte Karte beginnt im Ausgangszustand */
        w8(s, R_POWER, 0);
        timer_busy_delay_ms(20);
        uint32_t caps = r32(s, R_CAPS);
        /* SDHCI: Capabilities Bit 24 = 3,3 V, 25 = 3,0 V, 26 = 1,8 V; Leistungsregister (Bits 3:1) 111 = 3,3 V, 110 = 3,0 V, 101 = 1,8 V.
         * Gewaehlt wird die hoechste gemeldete Spannung. (Vorher waren 3,3 V und 1,8 V vertauscht: ein Controller nur mit 3,3 V bekam
         * den 1,8-V-Wert, einer nur mit 1,8 V den 3,3-V-Wert. Controller mit beiden bekamen und bekommen 3,3 V.) */
        uint8_t spg = (caps & (1u << 24)) ? 0x0E : (caps & (1u << 25)) ? 0x0C : (caps & (1u << 26)) ? 0x0A : 0x0E;
        s->spg = spg;
        w8(s, R_POWER, (uint8_t)(spg | 1));
        timer_busy_delay_ms(20);
        int versuche = (modus == 2) ? 1 : 2 + MMC_STUFEN;   /* MMC: nach jedem Fehler eine Stufe weiter zurueck */
        for (int versuch = 0; versuch < versuche && rc != 0; versuch++) {
            rc = karte_starten(s, nr, modus == 2);
            if (rc != 0 && !s->mmc_stufe && versuch >= 1) break;
        }
        freigeben(s);
        if (rc == 0) {
            if (s->mmc) {
                /* Der Treibername wechselt von "sdN" auf "eMMC-Speicher"; der Controller bleibt als "sdN" stehen. */
                treiber_aktualisieren(s->tname, "Controller fuer eingebauten Speicher (siehe eMMC-Speicher)", TR_LAEUFT);
                char* t = s->tname; const char* n = "eMMC-Speicher"; int i = 0; while (n[i]) { t[i] = n[i]; i++; } t[i] = 0;
            }
            char name[8]; int p = 0;
            if (s->mmc) { name[p++] = 'm'; name[p++] = 'm'; name[p++] = 'c'; name[p++] = (char)('0' + (mmc_zaehler++ % 10)); }
            else { name[p++] = 's'; name[p++] = 'd'; name[p++] = (char)('0' + nr); }
            name[p] = 0;
            blockdev_registrieren(name, s->sektoren, 512, SD_DRIVE_BASIS + nr);
            blk_einhaengen(SD_DRIVE_BASIS + nr, s->buchstaben, (int)sizeof(s->buchstaben));
            serial_debug_print(s->mmc ? "[sd] eMMC eingerichtet.\n" : "[sd] Karte eingelegt und eingerichtet.\n");
        } else if (modus == 2) {
            s->karte = 0;     /* nichts Eingebautes gefunden: still bleiben, der Slot gilt weiter als leer */
            return;
        } else {
            serial_debug_print("[sd] Karte erkannt, Initialisierung fehlgeschlagen.\n");
            s->karte = 0;
            treiber_eintragen(s->tname, "1.0", modus == 1 ? "Eingebauter Speicher antwortet nicht" : "Karte nicht lesbar", modus == 1 ? TR_KEIN_GERAET : TR_FEHLER, TK_LAUFWERKCONTROLLER);
            return;
        }
        eintrag(s, nr);
    } else if (!da && s->karte) {
        serial_debug_print("[sd] Karte entnommen.\n");
        karte_vergessen(s);
    } else if (!da && !s->karte) {
        /* nichts */
    }
}

void sdhci_tick(void) {
    if (!slot_anzahl) return;
    uint64_t jetzt = timer_get_ticks();
    if (jetzt < letzter_tick + 50) return;
    letzter_tick = jetzt;
    for (int i = 0; i < SD_MAX_LAUFWERKE; i++) {
        struct sd_slot* s = &slots[i];
        if (!s->belegt) continue;
        if (s->eingebaut) {
            /* Eingebauter Slot: einmal einrichten, danach nie auf Entnehmen pruefen (kein Kartenkontakt) */
            if (!s->karte && !s->eingebaut_versucht) { s->eingebaut_versucht = 1; karte_pruefen(s, i, 1); }
            continue;
        }
        /* Fehlgeschlagene Initialisierung nicht jede halbe Sekunde wiederholen:
         * nur bei Wechsel des Einlege-Zustands neu versuchen */
        int da = (r32(s, R_STATE) & ST_CARD_IN) != 0;
        static int vorher[SD_MAX_LAUFWERKE];
        if (!da && !s->karte && !s->sondiert) {
            /* Kein Kartenkontakt: einmal pruefen, ob dort fester Speicher (eMMC) sitzt. Der Capabilities-Slottyp stimmt nicht bei jedem Controller. */
            s->sondiert = 1;
            karte_pruefen(s, i, 2);
            if (s->karte) continue;
        }
        if (da && !s->karte && vorher[i]) continue;
        if (!da && !s->karte) { vorher[i] = 0; continue; }
        karte_pruefen(s, i, 0);
        vorher[i] = da;
    }
}

static int slot_einrichten(struct pci_device* dev, int bar, int nr) {
    uint64_t phys = pci_bar_mmio_adresse(dev, bar);
    if (!phys) return -1;
    struct sd_slot* s = &slots[nr];
    memset(s, 0, sizeof(*s));
    mmio_mappen(phys, 0x100);
    s->reg = (volatile uint8_t*)(uintptr_t)phys;
    s->version = (uint8_t)(r16(s, R_VERSION) & 0xFF);
    if (r16(s, R_VERSION) == 0xFFFF) return -1;
    uint32_t caps = r32(s, R_CAPS);
    s->basis_mhz = (s->version >= 2) ? ((caps >> 8) & 0xFF) : ((caps >> 8) & 0x3F);
    if (!s->basis_mhz) s->basis_mhz = 50;
    if (reset_bits(s, 0x01) != 0) return -1;
    w32(s, R_INTEN, 0xFFFFFFFFu & ~0x00000100u & ~0x40000000u);   /* Card-IRQ/Re-tuning weg; Rest fuer Polling */
    w32(s, R_SIGEN, 0);
    s->tname[0] = 's'; s->tname[1] = 'd'; s->tname[2] = (char)('0' + nr); s->tname[3] = 0;
    s->host8bit = (caps & (1u << 18)) != 0;                 /* 8-Bit-Bus fuer eingebaute Speicher */
    s->eingebaut = (((caps >> 30) & 3) == 1);               /* Slottyp 01 = eingebaut (nicht jeder Controller setzt das richtig, siehe sdhci_tick) */
    s->belegt = 1;
    return 0;
}

void sdhci_init(void) {
    memset(slots, 0, sizeof(slots));
    slot_anzahl = 0;
    for (int ab = 0; slot_anzahl < SD_MAX_LAUFWERKE; ) {
        struct pci_device* d = pci_finde_klasse(0x08, 0x05, ab);
        if (!d) break;
        int idx = -1;
        for (int i = 0; i < pci_geraete_anzahl(); i++) if (pci_geraet_get(i) == d) { idx = i; break; }
        ab = idx + 1;
        if (idx < 0) break;
        if (d->prog_if > 1) continue;   /* 0 = ohne DMA, 1 = mit DMA; 2 = Vendor-spezifisch */

        uint8_t info = pci_read8(d->bus, d->device, d->function, 0x40);
        int erster = info & 7;
        int anzahl = ((info >> 4) & 7) + 1;
        if (anzahl > 6) anzahl = 1;
        uint16_t cmd = pci_read16(d->bus, d->device, d->function, 0x04);
        pci_write16(d->bus, d->device, d->function, 0x04, (uint16_t)(cmd | 0x06));   /* Memory-Space + Bus-Master */
        int ok = 0;
        for (int sl = 0; sl < anzahl && slot_anzahl < SD_MAX_LAUFWERKE; sl++) {
            if (slot_einrichten(d, erster + sl, slot_anzahl) == 0) { slot_anzahl++; ok = 1; }
        }
        if (ok) pci_beanspruchen(d);
    }
    if (!slot_anzahl) {
        serial_debug_print("[sd] Kein SDHCI-Controller gefunden.\n");
        return;
    }
    for (int i = 0; i < slot_anzahl; i++) {
        treiber_eintragen(slots[i].tname, "1.0", "SD-Kartenleser, keine Karte", TR_KEIN_GERAET, TK_LAUFWERKCONTROLLER);
    }
    serial_debug_print("[sd] SDHCI-Controller eingerichtet.\n");
}

/* Zeile fuer "Details >>" der Festplattenverwaltung (nur eMMC, sonst 0). Technische Werte stehen nie ausserhalb von "Details >>". */
int sdhci_mmc_details(int drive, char* out, int max) {
    struct sd_slot* s = slot_von(drive);
    if (!s || !s->karte || !s->mmc || max < 16) return 0;
    int p = 0;
    text_an(out, &p, "eMMC: ");
    char t[12]; int n = 0; uint32_t v = s->breite; if (!v) v = 1;
    while (v) { t[n++] = (char)('0' + v % 10); v /= 10; }
    while (n) out[p++] = t[--n];
    text_an(out, &p, " Bit, ");
    v = s->takt_khz / 1000; n = 0; if (!v) t[n++] = '0';
    while (v) { t[n++] = (char)('0' + v % 10); v /= 10; }
    while (n) out[p++] = t[--n];
    text_an(out, &p, s->hs ? " MHz (High-Speed), Stufe " : " MHz, Stufe ");
    out[p++] = (char)('0' + s->mmc_stufe);
    text_an(out, &p, s->sek0_sig ? ", Sektor 0: 55AA" : ", Sektor 0: ohne 55AA");
    text_an(out, &p, s->gpt_kopf ? ", GPT-Kopf da" : ", kein GPT-Kopf");
    if (p > max - 1) p = max - 1;
    out[p] = 0;
    return p;
}
