/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
#include "aufwachen.h"
#include "mobilfunk.h"
#include "modem.h"
#include "usb.h"
#include "usb_seriell.h"
#include "xhci.h"
#include "pci.h"
#include "power.h"
#include "acpi.h"
#include "prw_kern.h"
#include "serial.h"
#include "string.h"
#include "timer.h"

/* Siehe aufwachen.h. UNGETESTET AUF ECHTER HARDWARE. */

static char g_status[96] = "Aufwecken durch das Modem: aus.";
static int g_bereit;                    /* 1 = Weckweg gesetzt, muss in aufwachen_nach_wecken() geloest werden */
static int g_vport = -1;
static int g_bus, g_dev, g_fn, g_gpe = -1;
static char g_letzter[64] = "";

static void status(const char* a, const char* b) {
    int n = 0;
    while (a[n] && n < (int)sizeof g_status - 1) { g_status[n] = a[n]; n++; }
    for (int i = 0; b && b[i] && n < (int)sizeof g_status - 1; i++) g_status[n++] = b[i];
    g_status[n] = 0;
}

static void zahl_an(char* d, int max, uint32_t v) {
    int n = 0; while (d[n]) n++;
    char t[12]; int k = 0;
    if (!v) t[k++] = '0';
    while (v) { t[k++] = (char)('0' + v % 10); v /= 10; }
    while (k && n < max - 1) d[n++] = t[--k];
    d[n] = 0;
}

/* Modem-USB-Geraet finden */
static struct usb_geraet* modem_geraet(void) {
    if (!modem_vorhanden()) return 0;
    for (int s = 0; s < 8; s++) {
        if (!usb_seriell_vorhanden(s) || !usb_seriell_belegt(s)) continue;
        int a = usb_seriell_geraet_adresse(s);
        if (a > 0) return usb_geraet_finden((uint8_t)a);
    }
    return 0;
}

/* Einen AT-Befehl abschicken und bis zu 2 s auf das Ergebnis warten (die Hauptschleife laeuft im Standby-Ablauf nicht) */
static void at_warten(const char* befehl) {
    int k = modem_anfrage(befehl, 0);
    if (k <= 0) return;
    uint64_t ende = timer_get_ticks() + 200;
    int klasse, code; char antw[8];
    while (timer_get_ticks() < ende) {
        modem_tick();
        if (modem_ergebnis(k, &klasse, &code, antw, sizeof antw)) return;
        timer_busy_delay_ms(5);
    }
}

void aufwachen_vor_usb_ruhen(void) {
    g_bereit = 0; g_vport = -1; g_gpe = -1;
    int w = mobilfunk_wecken_lesen();
    if (!(w & 1)) { status("Aufwecken durch das Modem: aus.", 0); return; }
    struct usb_geraet* g = modem_geraet();
    if (!g) { status("Aufwecken: kein Modem am USB-Anschluss.", 0); return; }
    if (g->route_tiefe != 0) { status("Aufwecken: Modem haengt an einem Hub (fehlt).", 0); return; }

    /* Das Modem muss Remote-Wakeup anbieten (Konfigurationsdeskriptor, bmAttributes Bit 5) */
    uint8_t d[9]; uint8_t setup[8];
    usb_setup_paket_bauen(setup, 0x80, 0x06, 0x0200, 0, 9);
    if (usb_control_transfer(g->adresse, g->max_paketgroesse0, setup, d, 9, 1, g->lowspeed) < 9) { status("Aufwecken: Modem-Konfiguration nicht lesbar.", 0); return; }
    if (!(d[7] & 0x20)) { status("Aufwecken: Modem bietet kein Remote-Wakeup an.", 0); return; }

    if (!(w & 2)) at_warten("AT+CNMI=0,0,0,0,0");               /* SMS nicht melden: nur Anrufe wecken */
    usb_setup_paket_bauen(setup, 0x00, 0x03, 0x0001, 0, 0);       /* SET_FEATURE(DEVICE_REMOTE_WAKEUP) */
    if (usb_control_transfer(g->adresse, g->max_paketgroesse0, setup, 0, 0, 0, g->lowspeed) < 0) { status("Aufwecken: Modem lehnt Remote-Wakeup ab.", 0); return; }
    g_vport = g->root_hub_port;
    status("Aufwecken: vorbereitet.", 0);
}

void aufwachen_nach_usb_ruhen(void) {
    if (g_vport < 0) return;
    if (xhci_port_suspendieren(g_vport, &g_bus, &g_dev, &g_fn) != 0) { status("Aufwecken: USB-Anschluss nicht in den Suspend.", 0); g_vport = -1; return; }

    /* GPE des Controllers aus _PRW (DSDT und SSDTs) */
    uint32_t adr = ((uint32_t)g_dev << 16) | (uint32_t)g_fn, gpe = 0, zst = 0;
    int gefunden = 0;
    uint64_t dsdt = acpi_get_dsdt();
    if (dsdt) {
        const uint8_t* t = (const uint8_t*)dsdt; uint32_t len = *(const uint32_t*)(t + 4);
        if (len > 36) gefunden = prw_fuer_pci(t + 36, len - 36, adr, &gpe, &zst);
    }
    uint64_t ss[16];
    int sn = acpi_alle_tabellen_sammeln("SSDT", ss, 16);
    for (int i = 0; i < sn && !gefunden; i++) {
        const uint8_t* t = (const uint8_t*)ss[i]; uint32_t len = *(const uint32_t*)(t + 4);
        if (len > 36) gefunden = prw_fuer_pci(t + 36, len - 36, adr, &gpe, &zst);
    }
    if (g_bus != 0) { status("Aufwecken: Controller nicht am Hauptbus (fehlt).", 0); g_vport = -1; return; }
    if (!gefunden || zst < 3) { status("Aufwecken: die Plattform nennt keinen Weg (_PRW).", 0); g_vport = -1; return; }
    int rc = pci_pme_setzen((uint8_t)g_bus, (uint8_t)g_dev, (uint8_t)g_fn, 1, 0);
    if (rc != 0) { status(rc == -2 ? "Aufwecken: Controller meldet PME aus D0 nicht." : "Aufwecken: Controller ohne PME-Verwaltung.", 0); g_vport = -1; return; }
    if (power_gpe_wecken((int)gpe, 1, 0) != 0) { pci_pme_setzen((uint8_t)g_bus, (uint8_t)g_dev, (uint8_t)g_fn, 0, 0); status("Aufwecken: GPE ausserhalb des GPE0-Blocks (fehlt).", 0); g_vport = -1; return; }
    g_gpe = (int)gpe;
    g_bereit = 1;
    status("Aufwecken: Weg gesetzt.", 0);
    serial_debug_print("[aufwachen] Weckweg gesetzt, GPE "); { char z[12] = ""; zahl_an(z, sizeof z, gpe); serial_debug_print(z); } serial_debug_print("\n");
}

void aufwachen_nach_wecken(void) {
    if (!g_bereit) return;
    int pme = 0, gpe_gesetzt = 0;
    pci_pme_setzen((uint8_t)g_bus, (uint8_t)g_dev, (uint8_t)g_fn, 0, &pme);
    power_gpe_wecken(g_gpe, 0, &gpe_gesetzt);
    g_bereit = 0;
    const char* t = (pme || gpe_gesetzt) ? "Zuletzt geweckt: ein USB-Ereignis (PME/GPE gesetzt)." : "Zuletzt geweckt: nicht durch das Modem.";
    int n = 0; while (t[n] && n < (int)sizeof g_letzter - 1) { g_letzter[n] = t[n]; n++; } g_letzter[n] = 0;
    serial_debug_print(pme || gpe_gesetzt ? "[aufwachen] geweckt durch USB-Ereignis\n" : "[aufwachen] nicht durch das Modem geweckt\n");
}

const char* aufwachen_status_text(void) { return g_letzter[0] ? g_letzter : g_status; }
