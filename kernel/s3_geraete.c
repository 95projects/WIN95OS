/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
#include "s3.h"
#include "aufwachen.h"
#include "pci.h"
#include "ahci.h"
#include "nvme.h"
#include "usb.h"
#include "i2c_hid_touchpad.h"
#include "ehci.h"
#include "xhci.h"
#include "hda.h"
#include "e1000.h"
#include "rtl8139.h"
#include "rtl8168.h"
#include "rtl8125.h"
#include "igc.h"
#include "virtio_net.h"
#include "bildschirmschoner.h"
#include "wm.h"
#include "framebuffer.h"
#include "timer.h"
#include "serial.h"
#include "io.h"

/*
 * Ruhezustand: Geraete in Ruhe schicken und nach dem Aufwachen neu aufsetzen.
 * Reihenfolge und Hintergrund: siehe RUHEZUSTAND_STATUS.md.
 * Nichts davon ist auf echter Hardware ausprobiert -- in QEMU nur, was QEMU nachbildet.
 */

extern int  keyboard_reenable_scanning(void);
extern int  mouse_write(uint8_t data);
extern uint8_t mouse_read(void);
extern int  touchpad_erkennen_und_einrichten(void);

/* Bochs/QEMU-"std VGA" (DISPI): verliert beim Aufwachen seine Einstellung. */
#define DISPI_INDEX 0x01CE
#define DISPI_DATA  0x01CF
static uint16_t g_dispi[10];
static int      g_dispi_da;

static int dispi_vorhanden(void) {
    for (int i = 0; i < pci_geraete_anzahl(); i++) {
        struct pci_device* d = pci_geraet_get(i);
        if (d->vendor_id == 0x1234 && d->device_id == 0x1111) return 1;
    }
    return 0;
}
static uint16_t dispi_lesen(int r) { outw(DISPI_INDEX, (uint16_t)r); return inw(DISPI_DATA); }
static void dispi_schreiben(int r, uint16_t v) { outw(DISPI_INDEX, (uint16_t)r); outw(DISPI_DATA, v); }

static void dispi_sichern(void) {
    g_dispi_da = dispi_vorhanden();
    if (!g_dispi_da) return;
    for (int r = 1; r <= 9; r++) g_dispi[r] = dispi_lesen(r);
}
static void dispi_wiederherstellen(void) {
    if (!g_dispi_da) return;
    serial_debug_print("[s3] DISPI vorher: ");
    for (int r = 0; r <= 9; r++) { serial_debug_put_hex(g_dispi[r], 4); serial_debug_print(" "); }
    serial_debug_print("| jetzt: ");
    for (int r = 0; r <= 9; r++) { serial_debug_put_hex(dispi_lesen(r), 4); serial_debug_print(" "); }
    serial_debug_print("\n");
    if (dispi_lesen(4) & 1) return;           /* noch eingeschaltet: nichts zu tun */
    dispi_schreiben(4, 0);
    for (int r = 1; r <= 3; r++) dispi_schreiben(r, g_dispi[r]);
    dispi_schreiben(6, g_dispi[6]); dispi_schreiben(7, g_dispi[7]);
    dispi_schreiben(8, g_dispi[8]); dispi_schreiben(9, g_dispi[9]);
    dispi_schreiben(4, g_dispi[4] | 1);       /* aktivieren (mit LFB-Bit wie zuvor) */
    /* VGA-Kern: Bildausgabe freigeben (Attribut-Controller, Bit 5 des Index), sonst bleibt der Schirm
     * "blank", obwohl der DISPI-Modus steht. Nur hier, beim Bochs/QEMU-Adapter. */
    (void)inb(0x3DA);
    outb(0x3C0, 0x20);
    outb(0x3C2, inb(0x3CC) | 0x01);           /* I/O-Adressen im Farbmodus (0x3Dx) */
    serial_debug_print("[s3] DISPI wiederhergestellt: ");
    for (int r = 0; r <= 9; r++) { serial_debug_put_hex(dispi_lesen(r), 4); serial_debug_print(" "); }
    serial_debug_print("\n");
}

static void ps2_wecken(void) {
    /* Controller: Port 1 und 2 an, IRQ1/IRQ12 an. Fehlt der Controller, sind alle Lesewerte 0xFF. */
    if (inb(0x64) == 0xFF) return;
    int t = 100000;
    while ((inb(0x64) & 0x02) && --t > 0);
    outb(0x64, 0xA8);
    t = 100000; while ((inb(0x64) & 0x02) && --t > 0);
    outb(0x64, 0xAE);
    t = 100000; while ((inb(0x64) & 0x02) && --t > 0);
    outb(0x64, 0x20);
    t = 300000; while (!(inb(0x64) & 0x01) && --t > 0);
    uint8_t cfg = (inb(0x64) & 0x01) ? inb(0x60) : 0x47;
    cfg |= 0x03; cfg &= (uint8_t)~0x30;
    t = 100000; while ((inb(0x64) & 0x02) && --t > 0);
    outb(0x64, 0x60);
    t = 100000; while ((inb(0x64) & 0x02) && --t > 0);
    outb(0x60, cfg);
    t = 1000; while ((inb(0x64) & 0x01) && --t > 0) inb(0x60);

    keyboard_reenable_scanning();

    if (mouse_write(0xF6)) {
        (void)mouse_read();
        touchpad_erkennen_und_einrichten();    /* scheitert auf gewoehnlichen Mäusen folgenlos */
        if (mouse_write(0xF4)) (void)mouse_read();
    }
}

void s3_geraete_ruhen(void) {
    serial_debug_print("[s3] Geraete ruhen\n");
    bildschirmschoner_aktivitaet_melden();
    aufwachen_vor_usb_ruhen();      /* nur mit eingeschalteter Option: Modem fuer das Aufwecken vorbereiten (vor dem Abziehen) */
    usb_s3_ruhen();
    ahci_s3_ruhen();
    nvme_s3_ruhen();
    hda_s3_ruhen();
    i2c_hid_touchpad_s3_ruhen();
    dispi_sichern();
    pci_s3_sichern();
    aufwachen_nach_usb_ruhen();     /* Root-Port in den Suspend, PME und GPE freigeben (nach dem PCI-Schnappschuss) */
}

/* Laeuft mit eingeschalteten Interrupts, Zusatzkerne noch geparkt. */
void s3_geraete_wecken(void) {
    serial_debug_print("[s3] Geraete wecken\n");
    aufwachen_nach_wecken();        /* Weckweg sperren, merken, wer geweckt hat (vor der PCI-Wiederherstellung) */
    int n = pci_s3_wiederherstellen();
    serial_debug_print("[s3] PCI-Geraete angefasst: "); serial_debug_put_hex((uint64_t)n, 4); serial_debug_print("\n");
    dispi_wiederherstellen();
    ahci_s3_wecken();
    nvme_s3_wecken();
    i2c_hid_touchpad_s3_wecken();   /* nach der PCI-Wiederherstellung: I2C-Controller + I2C-Touchpad/-Touchscreen */
    xhci_s3_wecken();
    ehci_s3_wecken();
    usb_s3_neu_erkennen();
    hda_s3_wecken();
    e1000_s3_wecken();
    rtl8139_s3_wecken();
    rtl8168_s3_wecken();
    rtl8125_s3_wecken();
    igc_s3_wecken();
    virtio_net_s3_wecken();
    ps2_wecken();
    bildschirmschoner_aktivitaet_melden();
    fb_neu_zeichnen_erzwingen();
    fb_present();      /* Bildspeicher kann leer sein: den ganzen Zeichenpuffer wieder auf den Schirm */
    wm_mark_dirty();
    serial_debug_print("[s3] Geraete geweckt\n");
}
