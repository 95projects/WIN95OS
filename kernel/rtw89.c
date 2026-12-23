/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
#include "rtw89.h"
#include "pci.h"
#include "vmm.h"
#include "vfs.h"
#include "serial.h"
#include "string.h"

/* Siehe rtw89.h. Geraete-IDs und Registerlagen wie im Linux-Treiber rtw89 (pci.c,
 * rtw8852b.c, reg.h): R_AX_SYS_CFG1 0x00F0, Chip-Schnitt in Bit 15:12 (0 = A-Cut, 1 = B ...). */

#define R_AX_SYS_CFG1 0x00F0

struct rtw89_modell { uint16_t id; const char* name; const char* fw1; const char* fw2; };
static const struct rtw89_modell modelle[] = {
    { 0x8852, "RTL8852AE", "rtw8852a_fw.bin",  "" },
    { 0xA85A, "RTL8852AE", "rtw8852a_fw.bin",  "" },
    { 0xB852, "RTL8852BE", "rtw8852b_fw-1.bin", "rtw8852b_fw.bin" },
    { 0xB85B, "RTL8852BE", "rtw8852b_fw-1.bin", "rtw8852b_fw.bin" },
    { 0xB520, "RTL8852BE-VT", "rtw8852bt_fw.bin", "" },
    { 0xB521, "RTL8852BE-VT", "rtw8852bt_fw.bin", "" },
    { 0xC852, "RTL8852CE", "rtw8852c_fw-1.bin", "rtw8852c_fw.bin" },
    { 0xB851, "RTL8851BE", "rtw8851b_fw.bin",  "" },
};

static const struct rtw89_modell* g_modell = 0;
static char g_status[160];

const char* rtw89_chip_name(void) { return g_modell ? g_modell->name : ""; }
const char* rtw89_status_text(void) { return g_status; }

static int an(char* b, int p, const char* t) { while (*t && p < (int)sizeof(g_status) - 1) b[p++] = *t++; b[p] = 0; return p; }

static int datei_da(const char* name, char* pfad_aus) {
    if (!name[0]) return 0;
    int p = 0; pfad_aus[0] = 0;
    const char* v = "C:\\"; while (*v) pfad_aus[p++] = *v++;
    while (*name && p < 60) pfad_aus[p++] = *name++;
    pfad_aus[p] = 0;
    int fd = vfs_open(pfad_aus);
    if (fd < 0) return 0;
    vfs_close(fd);
    return 1;
}

int rtw89_init(void) {
    struct pci_device* dev = 0;
    for (int i = 0; i < pci_geraete_anzahl() && !dev; i++) {
        struct pci_device* k = pci_geraet_get(i);
        if (k->vendor_id != 0x10EC) continue;
        for (unsigned m = 0; m < sizeof(modelle) / sizeof(modelle[0]); m++)
            if (modelle[m].id == k->device_id) { dev = k; g_modell = &modelle[m]; break; }
    }
    if (!dev) return 0;

    uint64_t mmio = 0;
    for (int b = 0; b < 6 && !mmio; b++)
        if (pci_bar_ist_mmio(dev->bar[b])) mmio = pci_bar_mmio_adresse(dev, b);
    int p = an(g_status, 0, g_modell->name);
    if (!mmio) { an(g_status, p, " erkannt, aber keine Registerbank (BAR)"); return 1; }
    for (uint64_t a = mmio & ~0xFFFULL; a < mmio + 0x1000; a += 0x1000)
        vmm_map_page(a, a, PTE_PRESENT | PTE_WRITABLE | PTE_NOCACHE | PTE_WRITETHROUGH);
    /* Nur lesen, nichts veraendern (kein Busmaster vor Schritt 4). */
    uint32_t cfg1 = *(volatile uint32_t*)(uintptr_t)(mmio + R_AX_SYS_CFG1);
    p = an(g_status, p, " erkannt");
    if (cfg1 == 0xFFFFFFFFu) p = an(g_status, p, ", Register antworten nicht (Chip schlaeft?)");
    else {
        char cut[3] = { (char)('A' + ((cfg1 >> 12) & 0xF)), 0, 0 };
        p = an(g_status, p, ", Chip-Schnitt "); p = an(g_status, p, cut);
    }
    char pfad[64];
    if (datei_da(g_modell->fw1, pfad) || datei_da(g_modell->fw2, pfad)) { p = an(g_status, p, ", Firmware "); p = an(g_status, p, pfad); }
    else { p = an(g_status, p, ", Firmware fehlt (C:\\"); p = an(g_status, p, g_modell->fw1); p = an(g_status, p, ")"); }
    an(g_status, p, ". WLAN-Treiber im Aufbau (Schritt 1/7), noch keine Verbindung.");
    serial_debug_print("[rtw89] "); serial_debug_print(g_status); serial_debug_print("\n");
    return 1;
}
