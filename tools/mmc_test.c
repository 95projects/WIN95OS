/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
/* Host-Test fuer kernel/mmc_kern.h:  gcc -O2 -Wall -Wextra -iquote kernel -o /tmp/mmc_test tools/mmc_test.c && /tmp/mmc_test
 * Alle Testwerte sind erfunden und von Hand aus JESD84 abgeleitet; keine echten Kennungen. */
#include <stdio.h>
#include <string.h>
#include "mmc_kern.h"

static int fehler = 0, pruef = 0;
#define PR(b, msg) do { pruef++; if (!(b)) { fehler++; printf("FEHLER: %s\n", msg); } } while (0)

static void csd_setzen(uint32_t* r, int hi, int lo, uint32_t v) {   /* Bit b liegt an Position b-8 */
    for (int b = lo; b <= hi; b++) {
        int p = b - 8; uint32_t bit = (v >> (b - lo)) & 1;
        r[p >> 5] = (r[p >> 5] & ~(1u << (p & 31))) | (bit << (p & 31));
    }
}

int main(void) {
    /* CMD6-Argumente: BUS_WIDTH (183) = 2 -> 0x03B70200 ; HS_TIMING (185) = 1 -> 0x03B90100 ; PARTITION_CONFIG (179) = 0x48 -> 0x03B34800 */
    PR(mmc_switch_arg(183, 2) == 0x03B70200u, "switch bus 8 bit");
    PR(mmc_switch_arg(185, 1) == 0x03B90100u, "switch hs");
    PR(mmc_switch_arg(179, 0x48) == 0x03B34800u, "switch partition");

    /* CMD1 */
    PR(mmc_cmd1_arg(0x0E) == 0x40FF8000u, "cmd1 3,3 V");
    PR(mmc_cmd1_arg(0x0C) == 0x40FF8000u, "cmd1 3,0 V");
    PR(mmc_cmd1_arg(0x0A) == 0x40000080u, "cmd1 1,8 V");
    PR(mmc_ocr_fertig(0xC0FF8080u) && !mmc_ocr_fertig(0x40FF8080u), "ocr fertig");
    PR(mmc_ocr_sektormodus(0xC0FF8080u), "sektormodus");
    PR(!mmc_ocr_sektormodus(0x80FF8080u), "bytemodus");
    PR(!mmc_ocr_sektormodus(0xE0FF8080u), "bits 30:29 = 11 ist kein Sektormodus");

    /* EXT_CSD: erfundene 60-GiB-Karte */
    uint8_t e[512]; memset(e, 0, sizeof e);
    e[MMC_EXT_REV] = 8; e[MMC_EXT_KARTENTYP] = 0x57;
    e[212] = 0x00; e[213] = 0x00; e[214] = 0x40; e[215] = 0x07;
    PR(mmc_ext_sec_count(e) == 0x07400000u, "sec_count");
    PR((uint64_t)mmc_ext_sec_count(e) * 512 == 62277025792ull, "bytes");
    PR(mmc_ext_csd_gueltig(e, 1), "ext gueltig");
    PR(mmc_hs_takt_khz(e) == 52000, "52 MHz");
    e[MMC_EXT_KARTENTYP] = 0x01; PR(mmc_hs_takt_khz(e) == 26000, "26 MHz");
    e[MMC_EXT_KARTENTYP] = 0x00; PR(mmc_hs_takt_khz(e) == 0, "kein HS");
    e[MMC_EXT_REV] = 0; PR(!mmc_ext_csd_gueltig(e, 1), "rev 0");
    e[MMC_EXT_REV] = 8; e[212] = e[213] = e[214] = e[215] = 0; PR(!mmc_ext_csd_gueltig(e, 1), "groesse 0 im sektormodus");
    PR(mmc_ext_csd_gueltig(e, 0), "groesse 0 im bytemodus ist egal");
    e[MMC_EXT_REV] = 200; PR(!mmc_ext_csd_gueltig(e, 0), "rev unsinnig");

    /* CSD klassisch: 1 GiB (C_SIZE 4095? nein: C_SIZE=2047, MULT=7, READ_BL_LEN=9 -> 2048 * 512 * 512 B...) */
    uint32_t csd[4]; memset(csd, 0, sizeof csd);
    csd_setzen(csd, 127, 126, 3); csd_setzen(csd, 83, 80, 9); csd_setzen(csd, 73, 62, 2047); csd_setzen(csd, 49, 47, 7);
    PR(mmc_csd_bits(csd, 73, 62) == 2047, "csd c_size");
    PR(mmc_csd_bits(csd, 127, 126) == 3, "csd struktur");
    PR(!mmc_csd_groesse_im_ext(csd), "csd klein");
    PR(mmc_csd_sektoren(csd) == (uint64_t)2048 * 512 * 512 / 512 * 1, "csd sektoren");   /* (2047+1) << 9 = 1048576 Bloecke zu 512 B */
    PR(mmc_csd_sektoren(csd) == 1048576u, "csd sektoren 512 MiB");
    csd_setzen(csd, 73, 62, 0xFFF); PR(mmc_csd_groesse_im_ext(csd), "csd groesse im ext");
    csd_setzen(csd, 83, 80, 3); PR(mmc_csd_sektoren(csd) == 0, "csd read_bl_len unsinnig");
    csd_setzen(csd, 83, 80, 10); csd_setzen(csd, 73, 62, 100); csd_setzen(csd, 49, 47, 0);
    PR(mmc_csd_sektoren(csd) == (101ull << 2) * 1024 / 512, "csd 1024-Byte-Block");

    PR(mmc_switch_fehler(0x00000880u), "switch error bit 7 (+ ready)");
    PR(!mmc_switch_fehler(0x00000900u), "kein switch error");
    PR(mmc_partition_config_nutzdaten(0x4B) == 0x48, "partition config: Boot-Bits bleiben");
    PR(mmc_partition_config_nutzdaten(0x00) == 0x00, "partition config leer");

    PR(mmc_stufe_breite(0) == 8 && mmc_stufe_breite(1) == 4 && mmc_stufe_breite(2) == 4 && mmc_stufe_breite(3) == 1, "stufen breite");
    PR(mmc_stufe_hs(0) && mmc_stufe_hs(1) && !mmc_stufe_hs(2) && !mmc_stufe_hs(3), "stufen hs");

    printf("%d Pruefungen, %d Fehler\n", pruef, fehler);
    if (!fehler) printf("alles ok\n");
    return fehler != 0;
}
