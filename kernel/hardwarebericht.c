/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
#include "hardwarebericht.h"
#include "geraete_unbekannt.h"
#include "treiber.h"
#include "pci.h"
#include "cpuid.h"
#include "cpu_leistung.h"
#include "usb_msc.h"
#include "ssd_zustand.h"
#include "smp.h"
#include "task.h"
#include "pmm.h"
#include "heap.h"
#include "rtc.h"
#include "acpi.h"
#include "power.h"
#include "framebuffer.h"
#include "fb_wc.h"
#include "xhci.h"
#include "usb.h"
#include "usb_hid_touchpad.h"
#include "i2c_hid_touchpad.h"
#include "blockdev.h"
#include "netdev.h"
#include "audio.h"
#include "vfs.h"
#include "fat32.h"
#include "timer.h"
#include "string.h"
#include "version.h"

/* Siehe hardwarebericht.h */

#define HB_GROESSE (192u * 1024u)
static char* hb; static uint32_t hp;

static void t(const char* s) { while (*s && hp < HB_GROESSE - 3) hb[hp++] = *s++; }
static void nl(void) { if (hp < HB_GROESSE - 2) { hb[hp++] = '\r'; hb[hp++] = '\n'; } }
static void z(uint64_t v) { char r[24]; int n = 0; if (!v) r[n++] = '0'; while (v) { r[n++] = (char)('0' + v % 10); v /= 10; } while (n) { char c[2] = { r[--n], 0 }; t(c); } }
static void hx(uint64_t v, int stellen) { static const char H[] = "0123456789ABCDEF"; for (int i = stellen - 1; i >= 0; i--) { char c[2] = { H[(v >> (i * 4)) & 15], 0 }; t(c); } }
static void z2(unsigned v) { char c[3] = { (char)('0' + (v / 10) % 10), (char)('0' + v % 10), 0 }; t(c); }
static void hb_zeile(const char* s) { t(s); nl(); }
static void kopf(const char* s) { nl(); t("[" ); t(s); t("]"); nl(); }

static void pci_ort(uint8_t b, uint8_t d, uint8_t f) { hx(b, 2); t(":"); hx(d, 2); t("."); hx(f, 1); }

static void abschnitt_prozessor(void) {
    kopf("Prozessor");
    t("Hersteller: "); t(cpuid_hersteller()); nl();
    t("Modell: "); t(cpuid_modell()); nl();
    t("Kerne laut CPUID: "); z(cpuid_kerne()); t(", davon von Win95OS genutzt: "); z((uint64_t)smp_kern_anzahl()); nl();
    t("Merkmale: "); t(cpuid_features()); nl();
    t("Erweiterter Registerzustand (XSAVE/AVX) beim Taskwechsel gesichert: "); t(g_fpu_xsave ? "ja" : "nein");
    t(", AVX2 von Win95OS genutzt: "); t(g_cpu_avx2 ? "ja" : "nein"); nl();
    t("Umgebung: "); t(cpuid_umgebung_text()); nl();
    { char tz[128]; cpu_leistung_details(tz, sizeof tz); t(tz); nl(); }
}

static void abschnitt_speicher(void) {
    kopf("Speicher");
    t("Arbeitsspeicher: "); z(pmm_ram_pages() * 4 / 1024); t(" MB, frei: "); z(pmm_free_pages() * 4 / 1024); t(" MB"); nl();
    t("Kernel-Heap: "); z(heap_total_bytes() / (1024 * 1024)); t(" MB, davon frei: "); z(heap_free_bytes() / (1024 * 1024)); t(" MB"); nl();
}

static void abschnitt_firmware(void) {
    kopf("Firmware und Bildschirm");
    t("ACPI: "); t(acpi_status_text()); t(", OEM: "); t(acpi_oem_id()); nl();
    t("Ausschalten/Neustart: ACPI S5 = SLP_TYP "); z(acpi_get_slp_typa()); t("/"); z(acpi_get_slp_typb());
    t(", PM1a-Steuerung Port "); hx(acpi_get_pm1a_ctrl(), 4); t(", "); t(power_reset_text()); t(", UEFI: "); t(power_efi_text()); nl();
    t("Bildschirm: "); z(fb_get_phys_width()); t(" x "); z(fb_get_phys_height()); nl();
    t("Bildspeicher: "); t(fb_wc_text()); nl();
    t("Ton: "); if (audio_verfuegbar()) t(audio_backend_name()); else t("kein Ausgabegeraet"); nl();
}

static void abschnitt_touch(void) {
    kopf("Touchpad und Touchscreen ueber I2C");
    i2c_hid_hardwarebericht(t, nl);
}

static void abschnitt_geraete(void) {
    kopf("Geraete-Manager (Treiber und Status)");
    for (int k = 0; k < TK_ANZAHL; k++) {
        int erst = 1;
        for (int i = 0; i < treiber_anzahl(); i++) {
            if (treiber_kategorie_von(i) != (enum treiber_kategorie)k) continue;
            if (erst) { t(treiber_kategorie_text((enum treiber_kategorie)k)); t(":"); nl(); erst = 0; }
            t("  "); t(treiber_name(i)); t(" "); t(treiber_version(i)); t(" - "); t(treiber_status_text(treiber_status_von(i)));
            const char* inf = treiber_info(i);
            if (inf && inf[0]) { t(" - "); t(inf); }
            nl();
        }
    }
}

static void abschnitt_pci(void) {
    kopf("PCI-Geraete");
    t("Ort      Hersteller:Geraet  Klasse   Beschreibung"); nl();
    for (int i = 0; i < pci_geraete_anzahl(); i++) {
        struct pci_device* d = pci_geraet_get(i);
        if (!d) continue;
        pci_ort(d->bus, d->device, d->function); t("  ");
        hx(d->vendor_id, 4); t(":"); hx(d->device_id, 4); t("  ");
        hx(d->class_code, 2); hx(d->subclass, 2); hx(d->prog_if, 2); t("   ");
        const char* h = geraete_hersteller_text(d->vendor_id);
        if (h[0]) { t(h); t(" "); }
        t(geraete_klasse_text(d));
        if (d->beansprucht) t(" [Treiber aktiv]");
        if (d->vmd == 0x80) t(" [hinter SATA-RAID eingeblendet]");
        else if (d->vmd) { t(" [hinter VMD "); z(d->vmd); t("]"); }
        nl();
    }
    if (pci_vmd_controller() > 0) {
        t("Intel VMD: "); z((uint64_t)pci_vmd_controller()); t(" Controller, "); z((uint64_t)pci_vmd_geraete());
        t(" Speichergeraete, "); z((uint64_t)pci_vmd_andere()); t(" weitere Geraete dahinter");
        if (pci_vmd_selbst_eingerichtet() > 0) t(" (Domaene von Win95OS selbst eingerichtet, Firmware hatte sie roh gelassen)");
        nl();
    }
    t("[Treiber aktiv] = ein Treiber hat das Geraet ausdruecklich uebernommen. Fehlt die Markierung, kann trotzdem ein"); nl();
    t("Treiber laufen (siehe Geraete-Manager oben); Geraete ganz ohne Treiber stehen unten unter \"Kein Treiber\"."); nl();
}

static void abschnitt_usb(void) {
    kopf("USB-Controller (xHCI)");
    int kandidaten = 0;
    for (int i = 0; i < pci_geraete_anzahl(); i++) { struct pci_device* d = pci_geraet_get(i); if (d && d->class_code == 0x0C && d->subclass == 0x03 && d->prog_if == 0x30) kandidaten++; }
    int laufen = xhci_controller_anzahl();
    t("Auf dem PCI-Bus: "); z((uint64_t)kandidaten); t(", angelaufen: "); z((uint64_t)laufen); nl();
    for (int c = 0; c < laufen; c++) {
        xhci_controller_waehlen(c);
        uint8_t b = 0, dv = 0, f = 0; uint16_t ven = 0, dev = 0;
        xhci_diagnose_gewaehlter_controller(&b, &dv, &f, &ven, &dev);
        t("Controller "); z((uint64_t)c + 1); t(": "); pci_ort(b, dv, f); t(" "); hx(ven, 4); t(":"); hx(dev, 4);
        int n = xhci_diagnose_port_anzahl_lokal();
        uint32_t m = xhci_diagnose_ccs_maske();
        t(", Ports "); z((uint64_t)n); t(" (USB-Nummern "); z((uint64_t)xhci_diagnose_port_basis() + 1); t("-"); z((uint64_t)(xhci_diagnose_port_basis() + n)); t(")");
        t(", mit Geraet beim Start: ");
        int irgend = 0;
        for (int p = 0; p < n && p < 32; p++) if (m & (1u << p)) { if (irgend) t(","); z((uint64_t)p + 1); irgend = 1; }
        if (!irgend) t("keine");
        t(", MSI-X: "); t(xhci_diagnose_msix_aktiviert() ? "an" : "aus");
        if (xhci_diagnose_bios_handoff_timeout()) t(", BIOS-Uebergabe: Zeitueberschreitung");
        t(", USBSTS="); hx(xhci_diagnose_reg_usbsts(), 8);
        nl();
    }
    xhci_controller_waehlen(0);
    {
        int usb_aus = 0;
        for (int i = 0; i < treiber_anzahl(); i++) if (!strcmp(treiber_name(i), "usb") && treiber_status_von(i) == TR_AUS) usb_aus = 1;
        if (usb_aus && laufen == 0) { t("USB wurde nicht gestartet (absichtlich, Grund im Geraete-Manager oben, Eintrag usb)."); nl(); }
        else if (kandidaten > laufen) { t("Nicht angelaufen: "); z((uint64_t)(kandidaten - laufen)); t(" Controller (Startprotokoll: Zeilen [xhci] \"Kandidat lief nicht an\")."); nl(); }
    }

    kopf("USB-Geraete");
    int ng = usb_geraete_anzahl();
    if (ng == 0) { t("keine"); nl(); }
    for (int i = 0; i < ng; i++) {
        struct usb_geraet* g = usb_geraet_get(i);
        if (!g) continue;
        t("Adresse "); z(g->adresse); t(": "); hx(g->dev_desc.idVendor, 4); t(":"); hx(g->dev_desc.idProduct, 4);
        t(", Klasse "); hx(g->interface_klasse, 2); t("/"); hx(g->interface_subklasse, 2); t("/"); hx(g->interface_protokoll, 2);
        t(g->interface_klasse == 0x03 ? " (Eingabe)" : g->interface_klasse == 0x08 ? " (Massenspeicher)" : g->interface_klasse == 0x09 ? " (Hub)" :
          g->interface_klasse == 0x01 ? " (Audio)" : g->interface_klasse == 0x0E ? " (Video)" : g->interface_klasse == 0xE0 ? " (Funk/Bluetooth)" :
          g->interface_klasse == 0x02 || g->interface_klasse == 0x0A ? " (Netzwerk)" : "");
        t(", "); t(g->lowspeed ? "Low-Speed" : g->highspeed ? "High-Speed" : "Full/Super-Speed");
        t(", USB-Port "); z((uint64_t)g->root_hub_port + 1);
        if (g->route_tiefe) { t(" ueber "); z((uint64_t)g->route_tiefe); t(" Hub(s)"); }
        if (g->interface_klasse == 0x08)
            t(g->uas_aktiv ? ", Uebertragung UAS" : g->uas_vorhanden ? ", Uebertragung Bulk-Only (UAS angeboten, nicht genutzt)" : ", Uebertragung Bulk-Only");
        nl();
        if (g->interface_klasse == 0x03) { char u[160]; if (usb_hid_diagnose(i, u, sizeof u)) { t("  "); t(u); nl(); } }
    }
    { char u[128]; if (usb_msc_uas_info(u, sizeof u)) { t("UAS: "); t(u); nl(); } }
}

static void abschnitt_laufwerke(void) {
    kopf("Laufwerke");
    for (int i = 0; i < blockdev_anzahl(); i++) {
        const struct blockdev* b = blockdev_get(i);
        if (!b) continue;
        t(b->name); t(": "); z(b->sectors * b->sector_size / (1024 * 1024)); t(" MB ("); z(b->sectors); t(" Sektoren zu "); z(b->sector_size); t(" Byte)"); nl();
    }
    if (blockdev_anzahl() == 0) { t("keine"); nl(); }
    for (int nr = 0; nr < 4; nr++) ssd_zustand_zeilen(nr, hb_zeile);   /* NVMe-Gesundheit (ssd_zustand.c) */
}

static void abschnitt_netz(void) {
    kopf("Netzwerk");
    int n = netdev_anzahl();
    if (n == 0) { t("keine Netzwerkkarte"); nl(); }
    for (int i = 0; i < n; i++) {
        struct netdev* d = netdev_get(i);
        if (!d) continue;
        t(d->name); t(": MAC ");
        for (int k = 0; k < 6; k++) { if (k) t(":"); hx(d->mac[k], 2); }
        t(d->entfernt ? ", entfernt" : d->verbunden ? ", Verbindung" : ", keine Verbindung (Kabel?)");
        t(", gesendet "); z(d->tx_ok); t(" Rahmen (Fehler "); z(d->tx_fehl); t("), empfangen "); z(d->rx_rahmen); t(" Rahmen, Neustarts "); z(d->neustarts);
        nl();
    }
}

static void abschnitt_zusammenfassung(void) {
    kopf("Zusammenfassung");
    int f = 0, k = 0;
    t("Fehler beim Start:"); nl();
    for (int i = 0; i < treiber_anzahl(); i++) if (treiber_status_von(i) == TR_FEHLER) { t("  "); t(treiber_name(i)); t(" - "); t(treiber_info(i)); nl(); f++; }
    if (!f) { t("  keine"); nl(); }
    t("Kein Treiber (Geraet vorhanden, wird nicht unterstuetzt):"); nl();
    for (int i = 0; i < treiber_anzahl(); i++) if (treiber_status_von(i) == TR_KEIN_TREIBER) { t("  "); t(treiber_info(i)); nl(); k++; }
    if (!k) { t("  keine"); nl(); }
}

int hardwarebericht_schreiben(void) {
    if (!vfs_laufwerk_beschreibbar('C')) return -1;
    hb = (char*)kmalloc(HB_GROESSE);
    if (!hb) return -1;
    hp = 0;
    struct rtc_time r; rtc_read(&r);
    t("Win95OS Hardware-Bericht"); nl();
    t("Version "); t(WIN95OS_VERSION); t(", erstellt "); z2(r.day); t("."); z2(r.month); t("."); z(r.year); t(" "); z2(r.hours); t(":"); z2(r.minutes);
    t(", "); z(timer_get_ticks() / 100); t(" s nach dem Start"); nl();
    t("Dieser Bericht enthaelt nur Angaben zur Hardware (keine Dateien, Namen oder Kennwoerter; MAC-Adressen der Netzwerkkarten stehen drin)."); nl();
    abschnitt_prozessor();
    abschnitt_speicher();
    abschnitt_firmware();
    abschnitt_geraete();
    abschnitt_pci();
    abschnitt_usb();
    abschnitt_touch();
    abschnitt_laufwerke();
    abschnitt_netz();
    abschnitt_zusammenfassung();

    vfs_mkdir("C:\\WIN95OS");
    vfs_delete(HARDWAREBERICHT_PFAD);
    int erg = -1;
    if (vfs_create(HARDWAREBERICHT_PFAD) == 0) {
        int fd = vfs_open(HARDWAREBERICHT_PFAD);
        if (fd >= 0) { erg = vfs_write(fd, hb, hp) == (int)hp ? 0 : -1; vfs_close(fd); }
    }
    kfree(hb); hb = 0;
    return erg;
}

void hardwarebericht_tick(void) {
    static int erledigt = 0;
    if (erledigt || timer_get_ticks() < 2000) return;   /* ~20 s: USB-Geraete und DHCP sind dann in aller Regel da */
    erledigt = 1;
    hardwarebericht_schreiben();
}
