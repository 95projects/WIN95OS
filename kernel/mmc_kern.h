/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
#ifndef MMC_KERN_H
#define MMC_KERN_H
/*
 * eMMC/MMC: reine Rechenteile (Stufe 5, Dez 2026), ohne Kernel-Abhaengigkeit, damit sie am PC getestet werden koennen
 * (tools/mmc_test.c). Nach JEDEC JESD84 (eMMC-Standard) geschrieben; die Registerlage des EXT_CSD und der Befehle ist dort oeffentlich
 * beschrieben. NICHT an echter eMMC-Hardware geprueft (siehe MMC_STATUS.md).
 */
#include <stdint.h>

#define MMC_EXT_CSD_LAENGE 512

/* EXT_CSD-Bytes (JESD84, Tabelle "Extended CSD register") */
#define MMC_EXT_PARTITION_CONFIG 179   /* Bits 2:0 PARTITION_ACCESS: 0 = Nutzdatenbereich */
#define MMC_EXT_BUS_WIDTH        183   /* 0 = 1 Bit, 1 = 4 Bit, 2 = 8 Bit */
#define MMC_EXT_HS_TIMING        185   /* 0 = kompatibel, 1 = High-Speed */
#define MMC_EXT_REV              192
#define MMC_EXT_KARTENTYP        196   /* Bit 0: HS 26 MHz, Bit 1: HS 52 MHz */
#define MMC_EXT_SEC_COUNT        212   /* 4 Bytes, kleinstes Byte zuerst */

/* CMD6 SWITCH: Zugriffsart 3 = Byte schreiben */
static inline uint32_t mmc_switch_arg(uint8_t index, uint8_t wert) {
    return (3u << 24) | ((uint32_t)index << 16) | ((uint32_t)wert << 8);
}

/* CMD1-Argument: Sektormodus-Bit (30) und Spannungsfenster. spannungscode = Wert aus dem SDHCI-Leistungsregister (0x0A = 1,8 V). */
static inline uint32_t mmc_cmd1_arg(uint8_t spannungscode) {
    return (spannungscode & 0x0E) == 0x0A ? 0x40000080u : 0x40FF8000u;
}

static inline int mmc_ocr_fertig(uint32_t ocr) { return (ocr & 0x80000000u) != 0; }                 /* Bit 31: Hochfahren beendet */
static inline int mmc_ocr_sektormodus(uint32_t ocr) { return ((ocr >> 29) & 3) == 2; }            /* Bits 30:29 = 10b */

static inline uint32_t mmc_csd_bits(const uint32_t* r, int hi, int lo) {
    /* CSD-Bit b steht im Antwortregister an Position b-8 (der Controller liefert die CRC-Stelle nicht mit) */
    hi -= 8; lo -= 8;
    uint32_t v = 0;
    for (int b = hi; b >= lo; b--) v = (v << 1) | ((r[b >> 5] >> (b & 31)) & 1);
    return v;
}

/* Klassisches CSD: C_SIZE = 0xFFF heisst "Groesse steht im EXT_CSD" (ab 2 GB). Sonst Groesse in 512-Byte-Sektoren, 0 bei Unsinn. */
static inline int mmc_csd_groesse_im_ext(const uint32_t* csd) { return mmc_csd_bits(csd, 73, 62) == 0xFFF; }
static inline uint64_t mmc_csd_sektoren(const uint32_t* csd) {
    uint32_t c_size = mmc_csd_bits(csd, 73, 62), mult = mmc_csd_bits(csd, 49, 47), bl = mmc_csd_bits(csd, 83, 80);
    if (bl < 9 || bl > 15) return 0;
    return ((uint64_t)(c_size + 1) << (mult + 2)) * ((uint64_t)1 << bl) / 512;
}

static inline uint32_t mmc_ext_sec_count(const uint8_t* e) {
    return (uint32_t)e[MMC_EXT_SEC_COUNT] | ((uint32_t)e[MMC_EXT_SEC_COUNT + 1] << 8) |
           ((uint32_t)e[MMC_EXT_SEC_COUNT + 2] << 16) | ((uint32_t)e[MMC_EXT_SEC_COUNT + 3] << 24);
}

/* Taugt dieses EXT_CSD? Revision mindestens 1 (MMC 4.x), im Sektormodus eine Groesse ungleich 0. */
static inline int mmc_ext_csd_gueltig(const uint8_t* e, int sektormodus) {
    if (e[MMC_EXT_REV] < 1 || e[MMC_EXT_REV] > 10) return 0;
    if (sektormodus && mmc_ext_sec_count(e) == 0) return 0;
    return 1;
}

/* Zieltakt fuer High-Speed in kHz, 0 = High-Speed nicht angeboten */
static inline uint32_t mmc_hs_takt_khz(const uint8_t* e) {
    if (e[MMC_EXT_KARTENTYP] & 2) return 52000;
    if (e[MMC_EXT_KARTENTYP] & 1) return 26000;
    return 0;
}

/* Antwort R1 auf CMD13 nach einem SWITCH: Bit 7 = SWITCH_ERROR */
static inline int mmc_switch_fehler(uint32_t r1) { return (r1 & 0x80u) != 0; }

/* PARTITION_CONFIG so, dass der Nutzdatenbereich gewaehlt ist; die uebrigen Bits (Boot-Einstellungen) bleiben unveraendert. */
static inline uint8_t mmc_partition_config_nutzdaten(uint8_t cfg) { return (uint8_t)(cfg & ~7u); }

/* Stufenfolge bei Fehlern: 0 = 8 Bit + High-Speed, 1 = 4 Bit + High-Speed, 2 = 4 Bit ohne High-Speed, 3 = 1 Bit ohne High-Speed */
#define MMC_STUFEN 4
static inline int mmc_stufe_breite(int stufe) { return stufe == 0 ? 8 : (stufe <= 2 ? 4 : 1); }
static inline int mmc_stufe_hs(int stufe) { return stufe <= 1; }

#endif
