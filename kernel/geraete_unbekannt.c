/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
#include "geraete_unbekannt.h"
#include "treiber.h"
#include "pci.h"

static const char HEX[] = "0123456789ABCDEF";

static int an(char* b, int p, int max, const char* t) {
    while (*t && p < max - 1) b[p++] = *t++;
    b[p] = 0;
    return p;
}

static int hex4(char* b, int p, int max, unsigned v) {
    for (int s = 12; s >= 0 && p < max - 1; s -= 4) b[p++] = HEX[(v >> s) & 0xF];
    b[p] = 0;
    return p;
}

static const char* hersteller(unsigned v) {
    switch (v) {
        case 0x8086: return "Intel";
        case 0x10DE: return "NVIDIA";
        case 0x1002: return "AMD/ATI";
        case 0x1022: return "AMD";
        case 0x10EC: return "Realtek";
        case 0x14E4: return "Broadcom";
        case 0x168C: return "Atheros";
        case 0x1969: return "Atheros";
        case 0x14C3: return "MediaTek";
        case 0x1B21: return "ASMedia";
        case 0x15B7: return "SanDisk";
        case 0x144D: return "Samsung";
        case 0x1C5C: return "SK hynix";
        case 0x126F: return "SMI";
        case 0x1987: return "Phison";
        case 0x1E0F: return "KIOXIA";
        case 0x1B4B: return "Marvell";
        case 0x1912: return "Renesas";
        case 0x104C: return "TI";
        case 0x1106: return "VIA";
        case 0x1180: return "Ricoh";
        case 0x1217: return "O2 Micro";
        case 0x10EE: return "Xilinx";
        case 0x1AF4: return "virtio";
        case 0x1234: return "QEMU";
        case 0x15AD: return "VMware";
        case 0x80EE: return "VirtualBox";
        default:     return 0;
    }
}

static const char* klasse(const struct pci_device* d) {
    switch (d->class_code) {
        case 0x00: return "Geraet (alt)";
        case 0x01:
            switch (d->subclass) {
                case 0x01: return "IDE-Controller";
                case 0x04: return "RAID-Controller";
                case 0x06: return "SATA-Controller";
                case 0x08: return "NVMe-Controller";
                default:   return "Speichercontroller";
            }
        case 0x02: return d->subclass == 0x80 ? "Netzwerk (WLAN/sonst.)" : "Ethernet-Controller";
        case 0x03: return "Grafikkarte (Bild via UEFI)";
        case 0x04: return d->subclass == 0x03 ? "Audio-Controller" : "Multimedia";
        case 0x05: return "Speichercontroller (RAM)";
        case 0x07: return "Kommunikationscontroller";
        case 0x08: return d->subclass == 0x05 ? "SD-Kartenleser" : "Systembaustein";
        case 0x09: return "Eingabegeraet";
        case 0x0B: return "Prozessor";
        case 0x0C:
            switch (d->subclass) {
                case 0x03:
                    switch (d->prog_if) {
                        case 0x00: return "USB-Controller (UHCI)";
                        case 0x10: return "USB-Controller (OHCI)";
                        case 0x20: return "USB-Controller (EHCI)";
                        case 0x30: return "USB-Controller (xHCI)";
                        case 0x40: return "USB4-Controller";
                        default:   return "USB-Controller";
                    }
                case 0x05: return "SMBus-Controller";
                case 0x80: return "Serieller Bus (I2C/sonst.)";
                default:   return "Serieller Bus";
            }
        case 0x0D: return "Funkcontroller (Bluetooth/sonst.)";
        case 0x11: return "Signalverarbeitung";
        case 0x12: return "Beschleuniger";
        default:   return "PCI-Geraet";
    }
}

/* Klassen, die ein fester Treiber des Systems unabhaengig vom Hersteller bedient
 * (die Treiber suchen selbst nach Klasse; sie melden ihren Fund selbst). */
static int klassen_treiber(const struct pci_device* d) {
    if (d->class_code == 0x01 && (d->subclass == 0x01 || d->subclass == 0x06 || d->subclass == 0x08)) return 1;
    if (d->class_code == 0x04 && (d->subclass == 0x01 || d->subclass == 0x03)) return 1;
    if (d->class_code == 0x0C && d->subclass == 0x03 && (d->prog_if == 0x00 || d->prog_if == 0x30)) return 1;
    if (d->class_code == 0x0C && d->subclass == 0x80) return 1;   /* I2C-Controller (DesignWare) */
    return 0;
}

void geraete_unbekannt_registrieren(void) {
    int bruecken = 0, unbekannt = 0, ausgelassen = 0;
    int n = pci_geraete_anzahl();

    for (int i = 0; i < n; i++) {
        struct pci_device* d = pci_geraet_get(i);
        if (!d || d->beansprucht) continue;
        if (klassen_treiber(d)) continue;
        if (d->class_code == 0x06) { bruecken++; continue; }   /* Host-/PCI-/ISA-Bruecken */

        if (treiber_anzahl() >= TREIBER_MAX - 2) { ausgelassen++; continue; }

        char name[16]; int p = 0;
        p = an(name, p, 16, d->vmd ? "vmd-" : "pci-");
        name[p++] = HEX[(d->bus >> 4) & 0xF]; name[p++] = HEX[d->bus & 0xF];
        name[p++] = ':';
        name[p++] = HEX[(d->device >> 4) & 0xF]; name[p++] = HEX[d->device & 0xF];
        name[p++] = '.';
        name[p++] = HEX[d->function & 0xF];
        name[p] = 0;

        char info[48]; p = 0;
        p = an(info, p, 48, "[");
        p = hex4(info, p, 48, d->vendor_id);
        p = an(info, p, 48, ":");
        p = hex4(info, p, 48, d->device_id);
        p = an(info, p, 48, "] ");
        const char* h = hersteller(d->vendor_id);
        if (h) { p = an(info, p, 48, h); p = an(info, p, 48, " "); }
        an(info, p, 48, klasse(d));

        treiber_eintragen(name, "-", info, TR_KEIN_TREIBER, TK_UNBEKANNT);
        unbekannt++;
    }

    if (bruecken > 0) {
        char info[48]; int p = 0;
        p = an(info, p, 48, "PCI-Bruecken/Host: ");
        char z[4]; int zl = 0;
        if (bruecken >= 100) z[zl++] = (char)('0' + bruecken / 100);
        if (bruecken >= 10)  z[zl++] = (char)('0' + (bruecken / 10) % 10);
        z[zl++] = (char)('0' + bruecken % 10); z[zl] = 0;
        p = an(info, p, 48, z);
        an(info, p, 48, " (kein Treiber noetig)");
        treiber_eintragen("pci-bruecken", "-", info, TR_LAEUFT, TK_SYSTEMGERAETE);
    }
    if (ausgelassen > 0) {
        treiber_eintragen("pci-weitere", "-", "weitere Geraete nicht aufgelistet", TR_KEIN_TREIBER, TK_UNBEKANNT);
    }
    (void)unbekannt;
}

/* Fuer den Hardware-Bericht (hardwarebericht.c): dieselben Namen wie im Geraete-Manager */
const char* geraete_hersteller_text(unsigned vendor) { const char* h = hersteller(vendor); return h ? h : ""; }
const char* geraete_klasse_text(const struct pci_device* d) { return klasse(d); }
