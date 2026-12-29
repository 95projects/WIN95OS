/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
#include "spielnetz.h"
#include "framebuffer.h"
#include "richtlinien.h"
#include "fb_wc.h"
#include "font.h"
#include "console.h"
#include "gdt.h"
#include "idt.h"
#include "pic.h"
#include "timer.h"
#include "keyboard.h"
#include "mouse.h"
#include "touchpad.h"
#include "usbcfg.h"
#include "tastcfg.h"
#include "skalierung.h"
#include "monitore.h"
#include "fb_wc.h"
#include "osk.h"
#include "sprache.h"
#include "wiederherstellung.h"
#include "cursor.h"
#include "pmm.h"
#include "vmm.h"
#include "heap.h"
#include "wm.h"
#include "widgets.h"
#include "bildschirmfoto.h"
#include "ata.h"
#include "blockdev.h"
#include "ramdisk.h"
#include "syscall_gui.h"
#include "smp_lock.h"
#include "ahci.h"
#include "nvme.h"
#include "ac97.h"
#include "hda.h"
#include "systemklaenge.h"
#include "medienwiedergabe.h"
#include "videoplayer.h"
#include "bildschirmschoner.h"
#include "reparatur.h"
#include "apic.h"
#include "smp.h"
#include "treiber_laden.h"
#include "pci.h"
#include "dma.h"
#include "uhci.h"
#include "usb.h"
#include "xhci.h"
#include "ehci.h"
#include "ohci.h"
#include "usb_net.h"
#include "usb_audio.h"
#include "uvc.h"
#include "usb_mikro.h"
#include "sdhci.h"
#include "modem.h"
#include "mobilfunk.h"
#include "rtsx.h"
#include "watchdog.h"
void linux_kernel_bereich(uint64_t von, uint64_t bis);
#include "zusatzgeraete.h"
#include "bt.h"
#include "webgeraete.h"
#include "usb_msc.h"
#include "usb_mux.h"
#include "usb_hid.h"
#include "fat32.h"
#include "vfs.h"
#include "installer.h"
#include "task.h"
#include "syscall.h"
#include "userspace.h"
#include "elf.h"
#include "desktop.h"
#include "schnellstart.h"
#include "rtc.h"
#include "zeitabgleich.h"
#include "acpi.h"
#include "aml.h"
#include "helligkeit.h"
#include "akku.h"
#include "energie.h"
#include "deckel.h"
#include "usb_hid_touchpad.h"
#include "i2c_hid_touchpad.h"
#include "serial.h"
#include "display.h"
#include "cpuid.h"
#include "treiber.h"
#include "sermouse.h"
#include "power.h"
#include "taskmgr.h"
#include "programme.h"
#include "geraetekrypto.h"
#include "tresor.h"
#include "shell.h"
#include "batch.h"
#include "konten.h"
#include "manifest.h"
#include "io.h"
#include "string.h"
#include "netdev.h"
#include "rtl8139.h"
#include "e1000.h"
#include "igc.h"
#include "rtl8125.h"
#include "rtl8168.h"
#include "virtio_net.h"
#include "wlan80211.h"
#include "ath5k.h"
#include "ath9k.h"
#include "rtl8822be.h"
#include "rtw89.h"
#include "iwlwifi.h"
#include "mt7922.h"
#include "eth.h"
#include "ip.h"
#include "ip6.h"
#include "icmp.h"
#include "udp.h"
#include "tcp.h"
#include "dns.h"
#include "tls.h"
#include "dhcp.h"
#include "browser.h"
#include "geraete_unbekannt.h"
#include "haenger.h"
#include "../include/boot_info.h"

/* Linker-Symbole */
extern uint8_t kernel_start_marker;
extern uint8_t _kernel_end;

/* Globaler BootInfo-Pointer (fuer Apps) */
struct boot_info* global_boot_info = 0;

/*
 * Boot-Splash anzeigen
 */
static void draw_boot_splash(void) {
    fb_clear(0x00000000);

    uint32_t w = fb_get_width();
    uint32_t center_col = (w / FONT_WIDTH - 13) / 2;

    console_set_color(COLOR_WHITE, COLOR_BLACK);
    console_set_pos(center_col, fb_get_height() / FONT_HEIGHT / 2 - 2);
    console_print("W i n 9 5 O S");

    console_set_color(COLOR_LIGHT_GREY, COLOR_BLACK);
    console_set_pos(center_col, fb_get_height() / FONT_HEIGHT / 2);
    console_print("Starting...");
}

/* ── Erweiterter Start (Bootmanager, einmalig pro Start) ──────────────
 * g_bf = Bitmaske BF_* (include/boot_info.h), gesetzt am Anfang von kmain(). */
static uint32_t g_bf = 0;

/* Startprotokoll (BF_STARTPROTOKOLL): alle COM1-Ausgaben werden mitgeschnitten
 * (serial_tee_start) und, sobald C: beschreibbar ist, in C:\BOOTLOG.TXT gesichert
 * — beim Mounten, danach alle 40 Zeilen und am Ende des Boots. */
#define BOOTLOG_MAX 32768
static char g_bootlog[BOOTLOG_MAX];
static int g_bootlog_bereit = 0;
static int g_bootlog_aktiv = 0;

static void bootlog_sichern(void) {
    if (!(g_bf & BF_STARTPROTOKOLL) || !g_bootlog_bereit || g_bootlog_aktiv) return;
    g_bootlog_aktiv = 1;   /* VFS-Schreibzugriffe duerfen den Hook nicht rekursiv ausloesen */
    uint32_t n = 0;
    const char* inhalt = serial_tee_inhalt(&n);
    if (inhalt && n) {
        vfs_delete("C:\\BOOTLOG.TXT");
        if (vfs_create("C:\\BOOTLOG.TXT") == 0) {
            int fd = vfs_open("C:\\BOOTLOG.TXT");
            if (fd >= 0) { vfs_write(fd, inhalt, n); vfs_close(fd); }
        }
    }
    g_bootlog_aktiv = 0;
}

/* Schrittweise Bestaetigung (BF_SCHRITTWEISE): fragt vor einer Treibergruppe
 * auf dem Bildschirm nach. J/Enter = laden, N/Esc = ueberspringen, A = alle
 * weiteren ohne Nachfrage. Vor sti() laeuft keine Tastatur-IRQ — deshalb
 * wird der PS/2-Controller direkt abgefragt (Scancode-Satz 1, wie
 * keyboard.c ihn nach der Controller-Uebersetzung sieht). Keine Eingabe
 * nach ~30 s: laden (nie dauerhaft haengen). */
static int g_schritt_alle = 0;
static int schritt_ok(const char* name) {
    if (!(g_bf & BF_SCHRITTWEISE) || g_schritt_alle) return 1;
    console_set_color(COLOR_YELLOW, COLOR_BLACK);
    serial_debug_print("  Laden: ");   /* serial_debug_* spiegelt auf den Bildschirm UND ins Startprotokoll */
    serial_debug_print(name);
    serial_debug_print("?  [J]a  [N]ein  [A]lle weiteren ohne Nachfrage\n");
    console_set_color(COLOR_LIGHT_GREY, COLOR_BLACK);
    for (int t = 0; t < 30000; t++) {          /* 30000 x 1 ms */
        if (inb(0x64) & 0x01) {
            int aux = (inb(0x64) & 0x20) != 0;
            uint8_t sc = inb(0x60);
            if (aux) continue;                  /* Mausbyte verwerfen */
            if (sc == 0x24 || sc == 0x1C) return 1;                 /* J / Enter */
            if (sc == 0x31 || sc == 0x01) {                         /* N / Esc */
                serial_debug_print("[Erweiterter Start] uebersprungen: ");
                serial_debug_print(name);
                serial_debug_putc('\n');
                return 0;
            }
            if (sc == 0x1E) { g_schritt_alle = 1; return 1; }       /* A */
        }
        timer_busy_delay_ms(1);
    }
    return 1;
}

static void boot_log(const char* msg) {
    console_set_color(COLOR_LIGHT_GREY, COLOR_BLACK);
    console_print("[");
    console_set_color(COLOR_GREEN, COLOR_BLACK);
    console_print("OK");
    console_set_color(COLOR_LIGHT_GREY, COLOR_BLACK);
    console_print("] ");
    console_print(msg);
    console_print("\n");

    /* Dieselbe Meldung ueber die serielle Leitung — auf echter
     * Hardware oft die einzige Sicht auf den Bootvorgang. */
    serial_debug_print("[OK] ");
    serial_debug_print(msg);
    serial_debug_putc('\n');
    bootlog_sichern();
}

/*
 * KERNEL MAIN
 */
/* Boot-Medium auf allen Laufwerken suchen: die vom Bootloader
 * durchgereichte GPT-Partitions-GUID in jeder registrierten Platte
 * (ATA/AHCI/NVMe/USB) nachschlagen. Rueckgabe 1 = gefunden, dann sind
 * *drive (ata_drive-Nummer) und *start_lba (erster Sektor der
 * Partition, laut GPT-Eintrag) gesetzt.
 *
 * Warum: bis 01.10. war C: stur "das erste ATA/AHCI/NVMe-Laufwerk bei
 * Sektor 2048". Auf einem PC mit interner NVMe und USB-Stick als
 * Bootmedium war C: damit die NVMe -- der Kernel hat sein eigenes
 * Startmedium nie gemountet (kein LIVEMEDIUM.DAT, kein Programme-
 * Ordner, Konten/SYSTEM.DAT landeten auf der internen Platte, der
 * Installer hielt die NVMe fuer das Bootmedium). Nur 512-Byte-Sektoren
 * (projektweite Annahme, siehe gpt.h). Nur Lesen, keine CRC-Pruefung
 * noetig -- es wird nur eine GUID verglichen. */
static uint8_t bm_sektor[512] __attribute__((aligned(16)));

/* Rueckgabe: 0 = nicht gefunden, 1 = gefunden UND Bus passt (oder Bus
 * unbekannt), 2 = GUID nur auf einem Laufwerk mit ANDEREM Bus gefunden
 * (z.B. Stick nicht lesbar, aber alte Kopie auf der internen NVMe). */
static int boot_medium_suchen(const struct boot_info* bi, int* drive, uint64_t* start_lba,
                              const char** name) {
    int n = blockdev_anzahl();
    int reserve = 0; int r_drive = -1; uint64_t r_lba = 0; const char* r_name = "";
    for (int i = 0; i < n; i++) {
        const struct blockdev* bd = blockdev_get(i);
        if (!bd) continue;
        serial_debug_print("[boot] Boot-Medium-Suche: pruefe "); serial_debug_print(bd->name);
        if (bd->sector_size != 512) { serial_debug_print(" (Sektorgroesse != 512, uebersprungen)\n"); continue; }
        /* 4Kn (Nov 2026): die GPT steht in echten Sektoren (Kopf bei Byte 4096, LBAs in 4096er-Einheiten);
         * gelesen wird in 512-Byte-Einheiten, darum alles mal f */
        uint64_t f = bd->nativ_sektor >= 512 ? bd->nativ_sektor / 512 : 1;
        if (ata_read_sectors(bd->ata_drive, f, 1, bm_sektor) != 0) { serial_debug_print(" (LBA 1 nicht lesbar)\n"); continue; }

        static const char sig[8] = { 'E','F','I',' ','P','A','R','T' };
        int ok = 1;
        for (int k = 0; k < 8; k++) if (bm_sektor[k] != (uint8_t)sig[k]) { ok = 0; break; }
        if (!ok) { serial_debug_print(" (keine GPT)\n"); continue; }
        serial_debug_print(" (GPT ok)\n");

        uint64_t eintr_lba; uint32_t anzahl, groesse;
        memcpy(&eintr_lba, bm_sektor + 72, 8);
        memcpy(&anzahl,    bm_sektor + 80, 4);
        memcpy(&groesse,   bm_sektor + 84, 4);
        if (groesse < 128 || groesse > 512 || (512 % groesse) != 0) continue;
        if (anzahl > 128) anzahl = 128;
        uint32_t pro_sektor = 512 / groesse;

        for (uint32_t e = 0; e < anzahl; e += pro_sektor) {
            if (ata_read_sectors(bd->ata_drive, eintr_lba * f + e / pro_sektor, 1, bm_sektor) != 0) break;
            for (uint32_t k = 0; k < pro_sektor && e + k < anzahl; k++) {
                const uint8_t* eintrag = bm_sektor + k * groesse;
                int gleich = 1;
                for (int b = 0; b < 16; b++) {
                    if (eintrag[16 + b] != bi->boot_part_guid[b]) { gleich = 0; break; }
                }
                if (gleich) {
                    uint64_t erster;
                    memcpy(&erster, eintrag + 32, 8);
                    erster *= f;

                    int bus_passt = 1;
                    if (bi->boot_bus_typ == 1) bus_passt = (bd->name[0] == 'u');                 /* usbN */
                    else if (bi->boot_bus_typ == 2) bus_passt = (bd->name[0] == 'n');            /* nvmeNnM */
                    else if (bi->boot_bus_typ == 3) bus_passt = (bd->name[0] == 'a');            /* ataN/ahciN */

                    serial_debug_print("[boot] GUID-Treffer auf ");
                    serial_debug_print(bd->name);
                    serial_debug_print(bus_passt ? " (Bus passt)\n" : " (anderer Bus)\n");

                    if (bus_passt) {
                        *drive = bd->ata_drive;
                        *start_lba = erster;
                        *name = bd->name;
                        return 1;
                    }
                    if (!reserve) {
                        reserve = 1; r_drive = bd->ata_drive; r_lba = erster; r_name = bd->name;
                    }
                    break;   /* naechste Platte */
                }
            }
        }
    }
    if (reserve) {
        *drive = r_drive; *start_lba = r_lba; *name = r_name;
        return 2;
    }
    return 0;
}

static char boot_c_quelle[40] = "?";
static void boot_c_quelle_setzen(const char* t) {
    int i = 0;
    while (t[i] && i < (int)sizeof(boot_c_quelle) - 1) { boot_c_quelle[i] = t[i]; i++; }
    boot_c_quelle[i] = 0;
}

/* USB-Controller starten + Geraete enumerieren (frueher inline in kmain()).
 * Wird je nach PS/2-Lage entweder frueh (vor dem Mounten von C:) oder
 * SPAET (nach dem Mounten, wenn USBCFG.DAT gelesen werden kann) gerufen.
 * Setzt voraus, dass vfs_init() schon gelaufen ist — NICHT hier erneut
 * rufen, das wuerde ein bereits gemountetes C: wieder loeschen. */
static void usb_hochfahren(void) {
    int usb_controller_gefunden = 0;
    int usb_ist_xhci = 0;

    int eh_da = ehci_init();
    int oh_da = ohci_init();
    if (xhci_init()) {
        boot_log("xHCI (USB 3.x)");
        treiber_eintragen("xhci", "1.0",
                          "Mehrere Controller, bis zu 8 Geraete je Controller", TR_LAEUFT, TK_USB_CONTROLLER);
        if (eh_da || oh_da) {
            usb_mux_hinzufuegen(&xhci_ops);
            if (eh_da) {
                boot_log("EHCI (USB 2.0)");
                treiber_eintragen("ehci", "1.0", "USB 2.0, Highspeed", TR_LAEUFT, TK_USB_CONTROLLER);
                usb_mux_hinzufuegen(&ehci_ops);
            }
            if (oh_da) {
                boot_log("OHCI (USB 1.1)");
                treiber_eintragen("ohci", "1.0", "USB 1.1, Full-/Low-Speed", TR_LAEUFT, TK_USB_CONTROLLER);
                usb_mux_hinzufuegen(&ohci_ops);
            }
            usb_hc_registrieren(&usb_mux_ops);
        } else {
            usb_hc_registrieren(&xhci_ops);
        }
        usb_controller_gefunden = 1;
        usb_ist_xhci = 1;

        /* TEMPORAERE DIAGNOSE — manche Boards (gerade AM5-Chipsaetze)
         * haben MEHR als einen xHCI-Controller (CPU + Chipsatz),
         * physische Buchsen koennen auf verschiedene Controller
         * aufgeteilt sein. Zeigt, wie viele gefunden wurden und
         * welcher (Bus:Geraet.Funktion, Vendor:Device-ID) genommen
         * wurde — falls mehr als 1 Kandidat da ist, koennte das
         * schon die Erklaerung fuer "0 Geraete" sein. */
        {
            uint8_t bus, device, function;
            uint16_t vendor_id, device_id;
            xhci_diagnose_gewaehlter_controller(&bus, &device, &function, &vendor_id, &device_id);
            console_printf("       xHCI-Kandidaten gefunden: %d  Davon gestartet: %d  "
                           "(erster: %x:%x.%x Vendor=%x Device=%x)\n",
                           xhci_diagnose_kandidaten(), xhci_controller_anzahl(),
                           (uint64_t)bus, (uint64_t)device, (uint64_t)function,
                           (uint64_t)vendor_id, (uint64_t)device_id);
            /* NEU (24.09.): ALLE gestarteten Controller einzeln auflisten
             * -- Tastatur/Maus koennen an einem anderen haengen als
             * Massenspeicher/Hub (siehe xhci.c, Mehr-Controller-Umbau). */
            for (int ci = 0; ci < xhci_controller_anzahl(); ci++) {
                uint8_t cb, cd, cf; uint16_t cv, cdv;
                xhci_controller_waehlen(ci);
                xhci_diagnose_gewaehlter_controller(&cb, &cd, &cf, &cv, &cdv);
                console_printf("       Controller %d: %x:%x.%x  %x:%x  Ports=%d (virt. ab %d)  "
                               "Geraete-Maske=%x\n",
                               ci + 1, (uint64_t)cb, (uint64_t)cd, (uint64_t)cf,
                               (uint64_t)cv, (uint64_t)cdv,
                               xhci_diagnose_port_anzahl_lokal(), xhci_diagnose_port_basis(),
                               (uint64_t)xhci_diagnose_ccs_maske());
            }
            xhci_controller_waehlen(0);
            /* mmio_phys auf dem Bildschirm — entscheidet, ob die BAR
             * unter oder ueber 4 GB liegt (Cache-Attribut-Verdacht,
             * siehe XHCI_REAL_HARDWARE_BUG.md). Bisher nur ueber
             * serial_debug_print sichtbar, auf Hardware ohne serielle
             * Konsole also gar nicht einsehbar. */
            console_printf("       mmio_phys=%x  (< 4GB? %s)\n",
                           xhci_diagnose_mmio_phys(),
                           xhci_diagnose_mmio_phys() < 0x100000000ULL ? "JA" : "nein");
            /* Rohe PTE fuer die MFINDEX-Adresse (Runtime-Register,
             * RTSOFF-Offset 0x0) zeigen — beweist auf dem Bildschirm,
             * ob das Huge-Page-Splitting + NOCACHE wirklich griff,
             * statt es nur zu vermuten. Bit 4 = NOCACHE, Bit 7 = HUGE
             * (falls HUGE noch gesetzt ist, hat das Splitting NICHT
             * stattgefunden). */
            {
                uint64_t mfindex_addr = xhci_diagnose_mmio_phys() + xhci_diagnose_rtsoff() + 0x0;
                uint64_t roh_pte = vmm_get_raw_pte(mfindex_addr);
                console_printf("       MFINDEX-PTE=%x  NOCACHE(PCD)=%s  WRITETHROUGH(PWT)=%s  "
                               "PAT-Index=%s  HUGE(noch nicht gesplittet)=%s\n",
                               roh_pte,
                               (roh_pte & (1ULL << 4)) ? "ja" : "NEIN",
                               (roh_pte & (1ULL << 3)) ? "ja" : "NEIN",
                               ((roh_pte & (1ULL << 4)) && (roh_pte & (1ULL << 3))) ? "3=UC(stark)"
                                   : (roh_pte & (1ULL << 4)) ? "2=UC-(schwach!)" : "?",
                               (roh_pte & (1ULL << 7)) ? "JA(!)" : "nein");
            }
            console_printf("       MSI-X-Capability gefunden und Enable-Bit gesetzt: %s\n",
                           xhci_diagnose_msix_aktiviert() ? "ja" : "NEIN (keine MSI-X-Cap?)");
            console_printf("       PCI-Power-Zyklus (D0->D3hot->D0) durchgefuehrt: %s\n",
                           xhci_diagnose_power_cycle() ? "ja" : "NEIN (keine PM-Cap?)");
        }
    } else if (eh_da || oh_da) {
        if (eh_da) {
            boot_log("EHCI (USB 2.0)");
            treiber_eintragen("ehci", "1.0", "USB 2.0, Highspeed", TR_LAEUFT, TK_USB_CONTROLLER);
        }
        if (oh_da) {
            boot_log("OHCI (USB 1.1)");
            treiber_eintragen("ohci", "1.0", "USB 1.1, Full-/Low-Speed", TR_LAEUFT, TK_USB_CONTROLLER);
        }
        if (eh_da && oh_da) {
            usb_mux_hinzufuegen(&ehci_ops);
            usb_mux_hinzufuegen(&ohci_ops);
            usb_hc_registrieren(&usb_mux_ops);
        } else {
            usb_hc_registrieren(eh_da ? &ehci_ops : &ohci_ops);
        }
        usb_controller_gefunden = 1;
    } else if (uhci_init()) {
        boot_log("UHCI (USB 1.1)");
        treiber_eintragen("uhci", "1.0",
                          "Nur Control-Transfers bisher", TR_LAEUFT, TK_USB_CONTROLLER);
        usb_hc_registrieren(&uhci_ops);
        usb_controller_gefunden = 1;
    } else {
        treiber_eintragen("usb", "1.0", "Kein USB-Controller gefunden",
                          TR_KEIN_GERAET, TK_USB_CONTROLLER);
    }


    if (usb_controller_gefunden) {
        usb_init();

        int usb_anzahl = usb_geraete_anzahl();

        /* Port-Diagnose IMMER anzeigen, auch (gerade!) wenn 0 Geraete
         * gefunden wurden — genau der Fall auf Hardware ohne serielle
         * Konsole, wo sich sonst gar nicht unterscheiden liesse, ob
         * der Controller schon keinen einzigen Port als "verbunden"
         * sieht (Bitmaske komplett 0) oder ob die Enumeration danach
         * fehlschlaegt (Bit gesetzt, trotzdem keine Geraete). */
        /* Die Zusammenfassung (Bildschirm leeren, Zeilen, Lesepausen von
         * zusammen bis zu 14 s) nur noch, wenn jemand sie braucht: bei
         * Startprotokoll / Erweiterter Start, oder wenn KEIN USB-Geraet
         * gefunden wurde (dann ist sie die einzige Diagnose ohne seriellen
         * Anschluss). Im Normalstart laeuft der Boot ohne Wartezeit weiter. */
        int zeigen = xhci_diagnose_modus || usb_anzahl == 0;
        if (usb_anzahl == 0) xhci_diagnose_modus = 1;   /* damit xhci_debug_pause hier wirklich wartet */
        if (zeigen && console_ist_bereit()) {
            console_clear();
            console_print("[xhci] === Port-/Adressierungs-Zusammenfassung (siehe oben fuer Details) ===\n");
        }
        xhci_debug_pause("[xhci] Bereit fuer die Zusammenfassung.");

        if (zeigen) console_printf("       Ports gemeldet: %d  Verbunden-Maske: %x\n",
                       usb_diagnose_anzahl_ports(), (uint64_t)usb_diagnose_verbunden_maske());
        if (zeigen) console_printf("       Nach Reset noch verbunden: %x  Enumeration versucht: %x  "
                       "Enumeration erfolgreich: %x\n",
                       (uint64_t)usb_diagnose_nach_reset_maske(),
                       (uint64_t)usb_diagnose_enumeriert_versucht_maske(),
                       (uint64_t)usb_diagnose_enumeriert_erfolg_maske());

        /* Letzter, gezielter Blick: der ROHE PORTSC-Wert der urspruenglich
         * verbundenen Ports, JETZT (nach allen Reset-Versuchen). Zeigt
         * z.B., ob PRC (Bit 21, Reset abgeschlossen) je gesetzt war,
         * und den Speed-Code (Bits 13:10) — SuperSpeed-Ports brauchen
         * laut xHCI-Spezifikation einen anderen Reset-Mechanismus
         * (Warm statt Hot Reset) als USB2. Nur fuer PCI-xHCI (Struct
         * xhci_ops), UHCI kennt das nicht. */
        if (zeigen && usb_ist_xhci) {
            /* Pro Controller (siehe xhci.c, Mehr-Controller-Umbau): die
             * Port-Nummern hier sind LOKAL zum jeweiligen Controller.
             * Details nur fuer Controller mit angeschlossenen Geraeten,
             * damit der Bildschirm bei vier Controllern nicht ueberlaeuft. */
            for (int ci = 0; ci < xhci_controller_anzahl(); ci++) {
                xhci_controller_waehlen(ci);
                uint32_t cm = xhci_diagnose_ccs_maske();
                if (!cm) continue;
                console_printf("       Controller %d (Ports ab virt. %d): Verbunden-Maske=%x  "
                               "SuperSpeed-Maske=%x  Scratchpad=%d  BIOS-Handoff-Zeitlimit=%s\n",
                               ci + 1, xhci_diagnose_port_basis(), (uint64_t)cm,
                               (uint64_t)xhci_diagnose_superspeed_port_maske(),
                               (int)xhci_diagnose_max_scratchpad(),
                               xhci_diagnose_bios_handoff_timeout() ? "JA (Problem!)" : "nein");
                for (int p = 0; p < 32; p++) {
                    if (!(cm & (1u << p))) continue;
                    console_printf("         Port %d: BSR=%d Sonde=%d Sonde-Compl=%d Bringup=%d "
                                   "PORTSC nach Reset=%x danach=%x\n",
                                   p, xhci_diagnose_bsr_code(p),
                                   xhci_diagnose_sonde_ergebnis(p),
                                   xhci_diagnose_sonde_completion(p),
                                   xhci_diagnose_bringup_code(p),
                                   (uint64_t)xhci_diagnose_reset_portsc(p),
                                   (uint64_t)xhci_diagnose_portsc_nach_versuch(p));
                }
            }
            xhci_controller_waehlen(0);
        }

        if (usb_anzahl > 0) {
            boot_log("USB-Geraete enumeriert");
            treiber_eintragen("usb", "1.0",
                              usb_anzahl == 1 ? "1 Geraet" : "Mehrere Geraete",
                              TR_LAEUFT, TK_USB_CONTROLLER);

            /* Pro-Geraet-Details ZUSAETZLICH auf den Bildschirm — bisher
             * ging das nur ueber serial_debug_print in usb.c, das auf
             * Boards ohne physischen Seriell-Port (z.B. B850 Pro-A,
             * kein Serial-Header) fuer den Nutzer unsichtbar bleibt.
             * Diese Zeilen stehen anschliessend so lange auf dem
             * Bildschirm, bis der Desktop startet (siehe Lesepause
             * gleich danach) — der einzige Diagnoseweg, der auf
             * Hardware ganz ohne serielle Konsole funktioniert. */
            for (int i = 0; zeigen && i < usb_anzahl; i++) {
                struct usb_geraet* g = usb_geraet_get(i);
                if (!g) continue;
                console_printf("       Geraet %d: VID=%x PID=%x IF-Klasse=%x "
                               "IF-Protokoll=%x Interrupt-EP=%x (%s)\n",
                               i, (uint64_t)g->dev_desc.idVendor, (uint64_t)g->dev_desc.idProduct,
                               (uint64_t)g->interface_klasse, (uint64_t)g->interface_protokoll,
                               (uint64_t)g->interrupt_ep_adresse,
                               g->interrupt_ep_eingerichtet ? "eingerichtet" : "NICHT eingerichtet");
            }
        } else {
            treiber_eintragen("usb", "1.0", "Keine Geraete angeschlossen",
                              TR_KEIN_GERAET, TK_USB_CONTROLLER);
        }

        /* Kurze Lesepause vorm Desktop-Start — auf Boards ohne PS/2
         * (B850 Pro-A) und ohne funktionierendes USB waere sonst gar
         * keine Moeglichkeit da, die Zeilen oben ueberhaupt zu lesen,
         * bevor der Desktop den Bildschirm uebernimmt. Eigene
         * Zaehlschleife statt timer_sleep_ms(), weil wir hier VOR
         * sti() laufen (siehe busy_delay-Muster in usb.c/uhci.c/
         * xhci.c an derselben Boot-Stelle). Jetzt AUSSERHALB des
         * usb_anzahl>0-Zweigs, damit die Pause auch beim
         * "0 Geraete"-Fall greift — genau der Fall, den wir gerade
         * diagnostizieren muessen. */
        /* Kurze Lesepause vorm Desktop-Start — auf Boards ohne PS/2
         * (B850 Pro-A) und ohne funktionierendes USB waere sonst gar
         * keine Moeglichkeit da, die Zeilen oben ueberhaupt zu lesen,
         * bevor der Desktop den Bildschirm uebernimmt. timer_busy_delay_ms()
         * statt einer Zaehlschleife — die haengt sonst von der
         * CPU-Taktrate ab und war auf schneller Hardware viel zu kurz
         * (siehe Kommentar bei timer_busy_delay_ms in timer.c). 8
         * Sekunden, echte Zeit, unabhaengig vom Prozessor. */
        if (zeigen) timer_busy_delay_ms(8000);
    }
}

#include "mkfs_fat32.h"
#include "blockdev.h"
#include "vfs.h"
#include "ata.h"
#include "serial.h"
void kmain(struct boot_info* binfo) {
    if (!binfo || binfo->magic != BOOT_MAGIC) {
        for (;;) __asm__ volatile("hlt");
    }

    global_boot_info = binfo;
    g_bf = binfo->boot_flags;
    if (g_bf & BF_STARTPROTOKOLL) serial_tee_start(g_bootlog, BOOTLOG_MAX, bootlog_sichern);
    xhci_diagnose_modus = (g_bf & (BF_STARTPROTOKOLL | BF_SCHRITTWEISE)) != 0;
    serial_debug_zeitmarken((g_bf & (BF_STARTPROTOKOLL | BF_SCHRITTWEISE)) != 0);

    /* 1. Framebuffer & Konsole */
    fb_init(&binfo->fb);

    /* Byte-Reihenfolge aus dem Bootloader übernehmen.
     * BGR (Normalfall) braucht keine Umsortierung, RGB schon. */
    fb_set_swap_rb(binfo->fb_pixel_format == 1);
    console_init();

    /* Serielle Konsole so frueh wie moeglich — auf echter Hardware
     * ist sie oft die einzige Moeglichkeit, ein Boot-Log zu sehen. */
    serial_debug_init();
    treiber_eintragen("serial", "1.0",
                      "UART 16550 auf COM1", TR_LAEUFT, TK_ANSCHLUESSE);
    if (g_bf) {
        serial_debug_print("[Erweiterter Start] Optionen:");
        if (g_bf & BF_USB_AUS)             serial_debug_print(" USB-aus");
        if (g_bf & BF_USB_ERZWINGEN)       serial_debug_print(" USB-erzwingen");
        if (g_bf & BF_NUR_SHELL)           serial_debug_print(" nur-Eingabeaufforderung");
        if (g_bf & BF_STARTPROTOKOLL)      serial_debug_print(" Startprotokoll");
        if (g_bf & BF_NIEDRIGE_AUFLOESUNG) serial_debug_print(" niedrige-Aufloesung");
        if (g_bf & BF_SCHRITTWEISE)        serial_debug_print(" schrittweise");
        if (g_bf & BF_OHNE_AUDIO)          serial_debug_print(" ohne-Audio");
        if (g_bf & BF_EIN_KERN)            serial_debug_print(" ein-CPU-Kern");
        serial_debug_putc('\n');
    }
    draw_boot_splash();
    for (volatile int i = 0; i < 50000000; i++);

    /* Boot-Log */
    console_clear();
    console_set_color(COLOR_WHITE, COLOR_BLACK);
    console_print("Win95OS Phase 2 - Boot Sequence\n");
    console_print("Build-Marker: HID-49-MFINDEX-ROH\n");   /* TEMPORAER — zur
                                                        * Bestaetigung, dass
                                                        * wirklich der neueste
                                                        * Build laeuft. Steht
                                                        * dieser Text NICHT
                                                        * auf dem Bildschirm,
                                                        * lief ein alter Build. */
    console_print("================================\n\n");

    { extern void fpu_kern_init(void); fpu_kern_init(); }   /* FPU/SSE fuer Programme */
    /* 2. GDT */
    gdt_init();
    boot_log("GDT initialized (64-Bit Long Mode)");

    /* Prozessor abfragen — liefert auch, ob und worin
     * virtualisiert wird. Siehe cpuid.c */
    cpuid_init();
    boot_log("Prozessor erkannt");
    console_printf("       %s\n", cpuid_modell()[0]
                                  ? cpuid_modell() : cpuid_hersteller());
    console_printf("       %s\n", cpuid_umgebung_text());

    /* 3. PIC */
    pic_init();
    boot_log("PIC remapped (IRQ 0-15 -> ISR 32-47)");

    /* 4. IDT */
    idt_init();
    boot_log("IDT loaded (256 entries)");

    /* 5. PMM */
    /* kernel_start_marker und _kernel_end sind virtuelle Adressen
     * (0xFFFFFFFF80000000+). PMM braucht physische Adressen.
     * Wir nutzen die Info vom Bootloader. */
    uint64_t kern_phys_start = binfo->kernel_phys_base;
    uint64_t kern_phys_end   = binfo->kernel_phys_base + binfo->kernel_size;
    linux_kernel_bereich(kern_phys_start, kern_phys_end);
    console_printf("PMM init: kern 0x%x - 0x%x, %d map entries\n",
                   (unsigned int)kern_phys_start,
                   (unsigned int)kern_phys_end,
                   binfo->memory_map_count);
    pmm_init(binfo, kern_phys_start, kern_phys_end);
    boot_log("Physical Memory Manager initialized");
    console_printf("       %u MB RAM, %u MB free\n",
                   (unsigned int)(pmm_ram_pages() * 4 / 1024),
                   (unsigned int)(pmm_free_pages() * 4 / 1024));

    /* 6. VMM */
    vmm_init();
    boot_log("Virtual Memory (4-Level Paging, 4GB identity map)");
    {   /* RAM oberhalb von 4 GB: abbilden und fuer Programmspeicher freigeben (Abgesichert/Offline: wie frueher nur bis 3,5 GB) */
        uint64_t hoch = vmm_hohes_ram_abbilden();
        if (hoch) {
            boot_log("RAM oberhalb 4 GB abgebildet (Programmspeicher)");
            console_printf("       +%u MB oberhalb 4 GB, jetzt %u MB frei\n", (unsigned int)(hoch >> 20),
                           (unsigned int)(pmm_free_pages() * 4 / 1024));
        } else if (binfo->boot_modus != 0) {
            boot_log("RAM oberhalb 4 GB nicht genutzt (Abgesichert/Offline)");
        }
    }

    /* 7. Heap
     *
     * Von 4 auf 16 MB vergroessert, weil der Doppelpufferungs-
     * Zeichenpuffer (framebuffer.c) bei hoeheren Aufloesungen (bis
     * 1920x1080x4 Byte ≈ 8 MB) allein schon einen grossen Teil des
     * alten 4-MB-Heaps braucht — zusammen mit allem anderen (Paints
     * 1,2-MB-Leinwand, Task-Stacks, Netzwerkpuffer, ...) waere das zu
     * knapp geworden. 16 MB ist bei 512 MB verfuegbarem RAM
     * (Makefile) weiterhin ein winziger Bruchteil, mit reichlich Luft
     * nach oben.
     *
     * KORREKTUR (2026-09-26, siehe Chat-Verlauf "flimmert so arg"):
     * diese Vergroesserung wurde seinerzeit als Fix fuer genau das
     * Flimmer-Symptom eingefuehrt, das erst jetzt WIRKLICH gefunden
     * wurde (siehe fb_back_aktivieren() in framebuffer.c) — die
     * eigentliche Ursache war eine Boot-Reihenfolge, bei der fb_init()
     * seinen kmalloc()-Aufruf machte, BEVOR ueberhaupt ein Heap
     * existierte, unabhaengig von dessen spaeterer Groesse. Die
     * Vergroesserung selbst bleibt trotzdem sinnvoll (siehe oben),
     * hat das Flimmern damals aber nicht beheben koennen.
     *
     * ZWEITE KORREKTUR (2026-09-27, siehe Chat-Verlauf "Diese Bugs
     * sind aufgetreten"): die Heap-Startadresse wurde bisher blind aus
     * "Kernel-Ende + 2 MB" berechnet, OHNE jede Ruecksprache mit der
     * PMM-Speicherkarte. Der Bootloader (boot/bootx64.c,
     * alloc_page_table()) legt seine eigenen Seitentabellen per
     * UEFI AllocatePages(EfiLoaderData) an -- typischerweise genau in
     * dem Speicher, der direkt hinter dem Kernel-Image als naechstes
     * frei ist, also potenziell GENAU in diesem "Kernel-Ende + 2 MB"-
     * Bereich. Diese Seitentabellen bleiben nach ExitBootServices die
     * AKTIV BENUTZTEN (CR3 zeigt weiterhin darauf, der Kernel baut sie
     * nie neu) -- ein grossflaechiger Schreibzugriff in den derart
     * blind platzierten Heap (z.B. ein memset() beim Nullen eines
     * kmalloc()-Puffers) konnte deshalb die eigenen, gerade aktiven
     * Seitentabellen ueberschreiben und einen sofortigen System-Reset
     * ausloesen (beobachtet beim Versuch, fb_back in framebuffer.c zu
     * nullen -- siehe dortigen Kommentar).
     *
     * Fix: der Heap wird jetzt per pmm_alloc_pages() aus der PMM
     * reserviert statt blind berechnet. Die PMM kennt die komplette
     * EFI-Speicherkarte und schliesst EfiLoaderData (== die
     * Seitentabellen, siehe oben) von vornherein von "frei" aus (siehe
     * pmm_init(), Schritt 4) -- ein Ueberlappen ist dadurch
     * grundsaetzlich ausgeschlossen, nicht nur an dieser einen Stelle.
     * Bonus: pmm_alloc_pages() nullt den zurueckgegebenen Speicher
     * bereits selbst, der Heap startet also nicht mehr mit Alt-RAM-
     * Muell (behebt nebenbei die Rauschen-Ursache in fb_back_aktivieren()
     * vollstaendig, ohne den dort gescheiterten expliziten memset()). */
    /* 32 MB: Programmfenster haben je einen eigenen Pixelpuffer
     * (syscall_gui.c, ca. 1-2 MB pro Fenster). Reicht der Platz nicht
     * zusammenhaengend, faellt der Heap auf die frueheren 16 MB zurueck. */
    /* Webseiten brauchen viel: Der DOM einer grossen Seite belegt Zehntausende kleiner Bloecke. Deshalb
     * zuerst 64 MB versuchen, dann 32, zuletzt die frueheren 16 MB. */
    /* nur bei mindestens 384 MB freiem Speicher: kleine Rechner behalten mehr RAM fuer Programme */
    /* Ab 1 GB freiem Speicher 256 MB: grosse Webseiten (z.B. YouTube: ~11 MB Skript, ~43 MB Engine-Speicher allein fuers Uebersetzen). */
    /* Ab 2,5 GB freiem Speicher 512 MB (17.10.2026: RAM bis 64 GB, der Heap muss aber wie die DMA-Puffer der Treiber unter 4 GB
     * liegen -- Geraete bekommen oft nur 32-Bit-Adressen -- und am Stueck: deshalb waechst er nur, soweit dort Platz bleibt). */
    uint64_t KERNEL_HEAP_GROESSE = pmm_free_pages() * PAGE_SIZE >= 2560ULL * 1024 * 1024 ? 512ULL * 1024 * 1024 :
                                   pmm_free_pages() * PAGE_SIZE >= 1024ULL * 1024 * 1024 ? 256ULL * 1024 * 1024 :
                                   pmm_free_pages() * PAGE_SIZE >= 512ULL * 1024 * 1024 ? 128ULL * 1024 * 1024 :
                                   pmm_free_pages() * PAGE_SIZE >= 384ULL * 1024 * 1024 ? 64ULL * 1024 * 1024 : 32ULL * 1024 * 1024;
    void* heap_mem = pmm_alloc_pages(KERNEL_HEAP_GROESSE / PAGE_SIZE);
    if (!heap_mem && KERNEL_HEAP_GROESSE > 256ULL * 1024 * 1024) { KERNEL_HEAP_GROESSE = 256ULL * 1024 * 1024; heap_mem = pmm_alloc_pages(KERNEL_HEAP_GROESSE / PAGE_SIZE); }
    if (!heap_mem && KERNEL_HEAP_GROESSE > 64ULL * 1024 * 1024) { KERNEL_HEAP_GROESSE = 128ULL * 1024 * 1024; heap_mem = pmm_alloc_pages(KERNEL_HEAP_GROESSE / PAGE_SIZE); }
    if (!heap_mem && KERNEL_HEAP_GROESSE > 64ULL * 1024 * 1024) { KERNEL_HEAP_GROESSE = 64ULL * 1024 * 1024; heap_mem = pmm_alloc_pages(KERNEL_HEAP_GROESSE / PAGE_SIZE); }
    if (!heap_mem && KERNEL_HEAP_GROESSE > 32ULL * 1024 * 1024) { KERNEL_HEAP_GROESSE = 32ULL * 1024 * 1024; heap_mem = pmm_alloc_pages(KERNEL_HEAP_GROESSE / PAGE_SIZE); }
    if (!heap_mem) { KERNEL_HEAP_GROESSE = 16ULL * 1024 * 1024; heap_mem = pmm_alloc_pages(KERNEL_HEAP_GROESSE / PAGE_SIZE); }
    if (heap_mem) {
        heap_init((uint64_t)(uintptr_t)heap_mem, KERNEL_HEAP_GROESSE);
        boot_log(KERNEL_HEAP_GROESSE >= 512ULL * 1024 * 1024 ? "Kernel Heap (512 MB)" : KERNEL_HEAP_GROESSE >= 256ULL * 1024 * 1024 ? "Kernel Heap (256 MB)" : KERNEL_HEAP_GROESSE >= 128ULL * 1024 * 1024 ? "Kernel Heap (128 MB)" :
                 KERNEL_HEAP_GROESSE >= 64ULL * 1024 * 1024 ? "Kernel Heap (64 MB)" :
                 KERNEL_HEAP_GROESSE >= 32ULL * 1024 * 1024 ? "Kernel Heap (32 MB)" : "Kernel Heap (16 MB)");
    } else {
        /* Design-Regel 5: nie schweigend nichts tun. Ohne Heap bleibt
         * kmalloc() ueberall im System auf den jeweils dokumentierten
         * "kein Absturz, nur Funktionseinschraenkung"-Rueckfall
         * angewiesen (siehe z.B. fb_back_aktivieren()) -- sehr
         * unwahrscheinlich bei 512 MB RAM und einer laut Bootlog kurz
         * zuvor gemeldeten deutlich groesseren freien Menge, aber
         * ehrlich sichtbar machen statt zu verschleiern. */
        boot_log("WARNUNG: Kernel Heap konnte NICHT reserviert werden (RAM zu knapp/fragmentiert)");
    }

    /* Doppelpuffer JETZT aktivieren, nicht in fb_init() (Boot-Schritt 1)
     * -- siehe framebuffer.c fuer den echten Fehler (fb_back blieb bis
     * jetzt IMMER NULL, weil der Heap zum Zeitpunkt von fb_init() noch
     * gar nicht existierte). Das war die tatsaechliche Ursache des vom
     * Nutzer gemeldeten Flimmerns bei jedem Redraw. */
    monitore_init(binfo);   /* Liste aller Bildschirme (Bootloader, Dez 2026) */
    fb_back_aktivieren();
    boot_log("Framebuffer-Doppelpuffer aktiviert");
    /* Framebuffer als Write-Combining (vor dem Start weiterer Kerne), siehe fb_wc.c */
    fb_wc_einrichten(fb_get_base(), (uint64_t)fb_get_pitch() * fb_get_height());
    for (int mi = 1; mi < monitore_zahl() && fb_mehrere_bildschirme(); mi++) fb_wc_zusatz(monitor_hole(mi)->base, (uint64_t)monitor_hole(mi)->pitch * monitor_hole(mi)->hoehe);
    boot_log("Framebuffer-Speichertyp");

    /* 8. Timer */
    timer_init(100);
    boot_log("PIT Timer @ 100 Hz");
    treiber_eintragen("timer", "1.0", "PIT, 100 Hz", TR_LAEUFT, TK_SYSTEMGERAETE);

    /* 9. PS/2 Controller — wird komplett in keyboard_init() gemacht.
     * Der frühere Self-Test-Block hier wurde entfernt: Er konfigurierte
     * den Controller ein DRITTES Mal (zusätzlich zu keyboard_init und
     * mouse_init), was QEMUs i8042 durcheinanderbrachte. */
    boot_log("PS/2 Controller (Init in keyboard_init)");

    /* 10. Tastatur */
    /* SANFTE Initialisierung: erbt den Zustand, den UEFI
     * hinterlassen hat, und setzt nur das IRQ1-Bit.
     *
     * Die aufwendige Variante keyboard_init() liefert zwar auf
     * jeden Befehl die richtige Antwort, danach kommen aber keine
     * Scancodes mehr an. In der EFI-Shell davor funktioniert das
     * Tippen — also zerstoert offenbar unsere eigene Init den
     * funktionierenden Zustand. */
    uint8_t kb_cfg = keyboard_init_sanft();
    keyboard_ps2_pruefen();   /* Echo-Probe: ist ueberhaupt eine PS/2-Tastatur dran? (Bildschirmtastatur, osk.h) */
    boot_log("PS/2 Keyboard (sanfte Init)");
    /* Dez 2026: nur "laeuft", wenn die Echo-Probe eine Tastatur gefunden hat - Boards ohne PS/2 (z.B. ASRock B850)
     * zeigten sonst eine PS/2-Tastatur, obwohl alles ueber USB laeuft. Kommen spaeter doch PS/2-Tasten an, zieht
     * keyboard_ps2_eintrag_tick() den Eintrag nach. USB-Tastaturen traegt usb_hid.c selbst ein. */
    if (keyboard_ps2_da())
        treiber_eintragen("keyboard", "1.2",
                          (keyboard_get_scancode_set() == 1)
                              ? "PS/2, Scancode-Satz 1"
                              : "PS/2, Scancode-Satz 2",
                          TR_LAEUFT, TK_TASTATUREN);
    else
        treiber_eintragen("keyboard", "1.2", "PS/2: keine Tastatur geantwortet", TR_KEIN_GERAET, TK_TASTATUREN);
    console_printf("       Config: %x\n", (unsigned int)kb_cfg);

    /* 11. Maus */
    mouse_init();
    boot_log("PS/2 Mouse");
    /* Dez 2026: nur "laeuft" mit echtem ACK der Maus (mouse_ps2_bestaetigt), sonst ehrlich "kein Geraet" */
    if (mouse_ps2_bestaetigt())
        treiber_eintragen("mouse", "1.1", "PS/2-Maus, 3 Tasten", TR_LAEUFT, TK_MAEUSE);
    else
        treiber_eintragen("mouse", "1.1", "PS/2: keine Maus geantwortet", TR_KEIN_GERAET, TK_MAEUSE);

    /* Synaptics-Touchpad (Phase 9.5) — haengt am selben PS/2-Port,
     * eigener Geraete-Manager-Eintrag, damit sichtbar wird, OB die
     * Erkennung angeschlagen hat (siehe touchpad.c). */
    if (touchpad_aktiv()) {
        treiber_eintragen("touchpad", "1.0",
                          "Synaptics, Absolut-Modus, Tippen+Kantenscroll",
                          TR_LAEUFT, TK_MAEUSE);
    }
    {
        uint8_t c = keyboard_read_config();
        console_printf("       Config nach mouse_init:    %x\n",
                       (unsigned int)c);
    }

    /* 11a. Bildschirmauflösungen aus dem Bootloader übernehmen */
    display_init(binfo);
    {
        char aufl[16];
        display_current_text(aufl, sizeof(aufl));
        boot_log("Anzeige");
        treiber_eintragen("display", "1.1",
                          "UEFI GOP-Framebuffer", TR_LAEUFT, TK_GRAFIK);
        console_printf("       %s (%u Aufloesungen verfuegbar)\n",
                       aufl, (unsigned int)display_mode_count());
    }

    /* 11b. Serielle Maus suchen (COM1, dann COM2).
     * COM1 ist normalerweise die Debug-Konsole — nur wenn dort
     * wirklich eine Maus antwortet, wird sie uebernommen. */
    {
        int found = 0;
        if (sermouse_init(COM2)) {
            pic_unmask(3);
            found = 2;
        } else if (sermouse_init(COM1)) {
            pic_unmask(4);
            found = 1;
        }

        if (found) {
            treiber_eintragen("sermouse", "1.0",
                              "Serielle Maus gefunden", TR_LAEUFT, TK_MAEUSE);
            boot_log("Serielle Maus gefunden");
            console_printf("       COM%d%s\n", found,
                           sermouse_has_middle()
                               ? ", mit mittlerer Taste" : "");
        }
        if (!found) {
            /* Kein Fehler — in virtuellen Maschinen ist das
             * der Normalfall. */
            treiber_eintragen("sermouse", "1.0",
                              "COM1-COM4 abgesucht", TR_KEIN_GERAET, TK_MAEUSE);
        }
    }

    /* PIC-Status prüfen */
    {
        uint8_t m1 = inb(0x21);
        uint8_t m2 = inb(0xA1);
        console_printf("       PIC Master-Maske: %x  Slave-Maske: %x\n",
                       (unsigned int)m1, (unsigned int)m2);
    }

    /* 11. Cursor */
    cursor_init();
    boot_log("Mouse cursor");
    treiber_eintragen("cursor", "1.1",
                      "Zeiger mit Hintergrundsicherung", TR_LAEUFT, TK_GRAFIK);

    /* 12. Window Manager */
    wm_init();
    boot_log("Window Manager");
    treiber_eintragen("wm", "1.3",
                      "Fenster, Menues, Kontextmenues", TR_LAEUFT, TK_GRAFIK);

    /* 13. PCI-Enumeration (Phase 8a, Grundlage fuer USB — spaeter
     * auch Netzwerkkarte und AHCI/NVMe). Reiner Bus-Scan, findet noch
     * keine Treiber — das kommt mit uhci.c usw. erst noch. */
    pci_init();
    {
        int anzahl = pci_geraete_anzahl();
        char info[48];
        int p = 0;
        const char* txt = "Geraete gefunden: ";
        int i = 0; while (txt[i]) info[p++] = txt[i++];
        if (anzahl >= 100) info[p++] = (char)('0' + anzahl / 100);
        if (anzahl >= 10) info[p++] = (char)('0' + (anzahl / 10) % 10);
        info[p++] = (char)('0' + anzahl % 10);
        info[p] = 0;

        boot_log("PCI-Bus");
        treiber_eintragen("pci", "1.0", info,
                          anzahl > 0 ? TR_LAEUFT : TR_KEIN_GERAET, TK_SYSTEMGERAETE);
        console_printf("       %s\n", info);

        /* Ausfuehrliche Liste NUR ueber die serielle Leitung (wie
         * boot_log) — auf den Grafik-Bildschirm passt das nicht ohne
         * alles andere wegzuscrollen, und seriell laesst es sich
         * bequem kopieren. */
        {
            const char* hex_ziffern = "0123456789ABCDEF";
            for (int i = 0; i < anzahl; i++) {
                struct pci_device* g = pci_geraet_get(i);
                if (!g) continue;

                char zeile[64];
                int p = 0;
                zeile[p++] = ' '; zeile[p++] = ' ';
                zeile[p++] = hex_ziffern[(g->bus >> 4) & 0xF];
                zeile[p++] = hex_ziffern[g->bus & 0xF];
                zeile[p++] = ':';
                zeile[p++] = hex_ziffern[(g->device >> 4) & 0xF];
                zeile[p++] = hex_ziffern[g->device & 0xF];
                zeile[p++] = '.';
                zeile[p++] = hex_ziffern[g->function & 0xF];
                zeile[p++] = ' '; zeile[p++] = 'V'; zeile[p++] = 'I'; zeile[p++] = 'D'; zeile[p++] = '=';
                zeile[p++] = hex_ziffern[(g->vendor_id >> 12) & 0xF];
                zeile[p++] = hex_ziffern[(g->vendor_id >> 8) & 0xF];
                zeile[p++] = hex_ziffern[(g->vendor_id >> 4) & 0xF];
                zeile[p++] = hex_ziffern[g->vendor_id & 0xF];
                zeile[p++] = ' '; zeile[p++] = 'D'; zeile[p++] = 'I'; zeile[p++] = 'D'; zeile[p++] = '=';
                zeile[p++] = hex_ziffern[(g->device_id >> 12) & 0xF];
                zeile[p++] = hex_ziffern[(g->device_id >> 8) & 0xF];
                zeile[p++] = hex_ziffern[(g->device_id >> 4) & 0xF];
                zeile[p++] = hex_ziffern[g->device_id & 0xF];
                zeile[p++] = ' '; zeile[p++] = 'K'; zeile[p++] = 'l'; zeile[p++] = 'a'; zeile[p++] = 's'; zeile[p++] = 's'; zeile[p++] = 'e'; zeile[p++] = '=';
                zeile[p++] = hex_ziffern[(g->class_code >> 4) & 0xF];
                zeile[p++] = hex_ziffern[g->class_code & 0xF];
                zeile[p++] = ' '; zeile[p++] = 'S'; zeile[p++] = 'u'; zeile[p++] = 'b'; zeile[p++] = '=';
                zeile[p++] = hex_ziffern[(g->subclass >> 4) & 0xF];
                zeile[p++] = hex_ziffern[g->subclass & 0xF];
                zeile[p++] = ' '; zeile[p++] = 'P'; zeile[p++] = 'I'; zeile[p++] = 'F'; zeile[p++] = '=';
                zeile[p++] = hex_ziffern[(g->prog_if >> 4) & 0xF];
                zeile[p++] = hex_ziffern[g->prog_if & 0xF];
                zeile[p] = 0;

                serial_debug_print(zeile);
                serial_debug_putc('\n');
            }
        }
    }

    /* 13. DMA-Speicherverwaltung — noetig fuer UHCI (als naechstes),
     * spaeter auch AHCI/NVMe (8c) und Netzwerkkarte (8b). */
    dma_init();
    boot_log("DMA-Speicherverwaltung");
    treiber_eintragen("dma", "1.0",
                      "Seitenweise, unterhalb 4 GB", TR_LAEUFT, TK_SYSTEMGERAETE);

    /* ACPI + AML-Katalog JETZT (vor USB), nicht erst spaeter: der xHCI-
     * Bring-up fuehrt per AML die Stromversorgung (_PR0/_PS0) der
     * Controller aus (xhci.c, acpi_power.c) und braucht dafuer den
     * fertigen Katalog. Bis 01.10. lief acpi_init()/aml_katalog_aufbauen()
     * erst NACH dem USB-Init -- der Katalog war dort immer leer, die
     * _PS0-Ausfuehrung in xhci.c lief auf echter Hardware nie
     * (Hardware-Befund: Controller hinter abgeschalteten Ports lasen
     * nur Einsen). Voraussetzungen (PCI, Timer, Heap) stehen hier. */
    /* ACPI — Shutdown-Werte aus den Firmware-Tabellen lesen.
     * Schlaegt das fehl, greifen in power_off() die Emulator-Ports
     * bzw. am Ende der Halt. */
    acpi_init(binfo->acpi_rsdp);
    power_efi_suchen(binfo);   /* UEFI ResetSystem fuer Ausschalten/Neustart (power.c) */

    /* Erst jetzt gibt es die ACPI-Herstellerkennung — damit
     * laesst sich die Umgebung genauer bestimmen als mit CPUID
     * allein. Siehe cpuid_umgebung_verfeinern(). */
    cpuid_umgebung_verfeinern(acpi_oem_id());

    boot_log("ACPI");
    treiber_eintragen("acpi", "1.0", acpi_status_text(),
                      (acpi_get_pm1a_ctrl() != 0)
                          ? TR_LAEUFT : TR_KEIN_GERAET, TK_SYSTEMGERAETE);
    console_printf("       %s\n", acpi_status_text());

    /* AML-Namespace-Katalog (Stufe 1, siehe Chat-Verlauf) — baut EINMAL
     * einen flachen Katalog aller Device()-Objekte in DSDT+SSDTs auf,
     * mit _HID/_CID (falls vorhanden) und rohen _CRS-Bytes (Stufe 4
     * wertet die noch nicht aus). Akku/Deckel/Touchpad NUTZEN das noch
     * nicht (das waere jeweils ein eigener Umbauschritt) — hier erstmal
     * nur aufbauen und die Anzahl ins Log schreiben, zur Kontrolle auf
     * echter Hardware. */
    int aml_geraete = aml_katalog_aufbauen();
    {
        char text[48];
        int p = 0;
        const char* praefix = "AML: ";
        for (int i = 0; praefix[i]; i++) text[p++] = praefix[i];
        char ziffern[8]; int zi = 0; int w = aml_geraete;
        if (w == 0) ziffern[zi++] = '0';
        while (w > 0) { ziffern[zi++] = (char)('0' + w % 10); w /= 10; }
        while (zi > 0) text[p++] = ziffern[--zi];
        const char* suffix = " Geraet(e) im Namespace gefunden";
        for (int i = 0; suffix[i]; i++) text[p++] = suffix[i];
        text[p] = 0;
        boot_log(text);
        treiber_eintragen("aml", "1.0", text, aml_geraete > 0 ? TR_LAEUFT : TR_KEIN_GERAET, TK_SYSTEMGERAETE);
    }

    /* 13. USB-Controller — xHCI zuerst (das hat echte Hardware,
     * siehe Ruecksprache mit dem Nutzer), UHCI als Rueckfall (aeltere
     * Boards/QEMU-i440fx ohne xHCI). usb_init() macht die eigentliche
     * Geraete-Enumeration (Port-Reset -> Adresse 0 -> Device-
     * Descriptor -> Adresse vergeben -> Konfiguration lesen/setzen,
     * siehe usb.c) — unveraendert fuer beide Controller, dank
     * usb_hc_ops.
     *
     * BIOS-PS/2-Emulation vs. xHCI-BIOS-Handoff (Ruecksprache mit dem
     * Nutzer, Intel-Board mit "PS/2 Emulation" im BIOS): xhci_init()
     * entzieht der Firmware zwingend die Kontrolle ueber den
     * Controller (bios_handoff(), siehe xhci.c) — das zerstoert eine
     * funktionierende BIOS-PS/2-Emulation, selbst wenn der eigene
     * USB-HID-Treiber (usb_hid.c) das Geraet danach nicht genauso
     * zuverlaessig uebernimmt. Deshalb: WENN die PS/2-Maus beim Init
     * bereits mit einem echten ACK geantwortet hat (siehe
     * mouse_ps2_bestaetigt(), mouse.h — nur die Maus, nicht die
     * Tastatur, siehe usbcfg.h fuer die Begruendung), wird xHCI/UHCI
     * standardmaessig UEBERSPRUNGEN — funktionierende Eingabe geht
     * vor ungewisser USB-Uebernahme. Siehe usbcfg.h fuer den
     * expliziten Schalter, der das uebersteuert ("Der Nutzer hat das
     * letzte Wort, immer" — z.B. weil USB-Massenspeicher gebraucht
     * wird). Auf Systemen ganz ohne PS/2-Maus (mouse_ps2_bestaetigt()
     * == 0, der QEMU-Testfall genauso wie ein Board ganz ohne PS/2-
     * Anschluss) bleibt das Verhalten UNVERAENDERT — USB wird ganz
     * normal initialisiert, es gibt ja nichts PS/2-Funktionierendes
     * zu schuetzen. */
    /* USB-Start bei bestaetigter PS/2-Maus ZURUECKGESTELLT bis nach dem
     * Mounten von C:: nur dann kann C:\SYSTEM\USBCFG.DAT ("USB trotz
     * PS/2 erzwingen") ueberhaupt gelesen werden (Fehler vom 01.10.: die
     * Datei wurde frueher VOR dem Mounten gelesen, der Schalter konnte nie
     * greifen). Wer von einem USB-Stick startet (boot_bus_typ == 1),
     * braucht USB zwingend sofort, um sein eigenes Startmedium zu lesen.
     * Ohne bestaetigte PS/2-Maus bleibt alles wie bisher. */
    int usb_unterdrueckt = (g_bf & BF_USB_AUS) != 0;
    /* "USB erzwingen" startet USB ebenfalls erst NACH dem Mounten von C: (ausser
     * beim Start von einem USB-Stick) — so kann das Startprotokoll die xHCI-
     * Ausgaben schon waehrend eines Haengers auf C: sichern. */
    int usb_zurueckgestellt = !usb_unterdrueckt
                              && (mouse_ps2_bestaetigt() || (g_bf & BF_USB_ERZWINGEN))
                              && binfo->boot_bus_typ != 1;
    if (mouse_ps2_bestaetigt() && binfo->boot_bus_typ == 1) {
        boot_log("USB trotz PS/2-Maus aktiv: Start erfolgte von einem USB-Stick");
    }

    vfs_init();

    if (usb_unterdrueckt) {
        treiber_eintragen("usb", "1.0", "Aus (Erweiterter Start)", TR_AUS, TK_USB_CONTROLLER);
        boot_log("USB ausgeschaltet (Erweiterter Start)");
        if (binfo->boot_bus_typ == 1)
            boot_log("WARNUNG: Start von USB-Stick ohne USB-Treiber - C: kommt aus dem RAM-Abbild");
    } else if (usb_zurueckgestellt) {
        boot_log("USB zurueckgestellt (PS/2-Maus bestaetigt, Einstellung folgt nach C:)");
    } else if (schritt_ok("USB-Controller (xHCI/UHCI) und USB-Geraete")) {
        if (g_bf & BF_USB_ERZWINGEN) boot_log("USB erzwungen (Erweiterter Start)");
        usb_net_abschalten(binfo->boot_modus == 2);
        usb_hochfahren();
    }

    /* 13. ATA-Treiber */
    ata_init();

    /* AHCI (Phase 8c) — direkt nach ATA, bevor irgendwas versucht,
     * C: zu mounten: moderne SATA-Platten/SSDs zeigen sich nie im
     * alten ATA-PIO-Bereich, nur hier. */
    ahci_init();
    if (ahci_device_present(AHCI_DRIVE_BASIS)) {
        treiber_eintragen("ahci", "1.0",
                          "AHCI (SATA), 48-Bit-LBA", TR_LAEUFT, TK_LAUFWERKCONTROLLER);
        boot_log("AHCI-Laufwerk erkannt");
    }

    /* Intel RST: SATA im RAID-Modus, VMD und hinter dem SATA-Controller eingeblendete NVMe-Platten
     * (Erkennung in pci_init). Hier nur die Geraete-Manager-Eintraege -- die Laufwerke selbst
     * kommen ueber ahci_init()/nvme_init(). Texte beschreiben nur, was gefunden wurde. */
    if (pci_vmd_controller() > 0) {
        if (pci_vmd_geraete() > 0)
            treiber_eintragen("intel-vmd", "1.1", pci_vmd_selbst_eingerichtet() > 0
                                  ? "Intel VMD: Speichergeraete gefunden (Domaene selbst eingerichtet)"
                                  : "Intel VMD: Speichergeraete hinter VMD gefunden",
                              TR_LAEUFT, TK_LAUFWERKCONTROLLER);
        else
            treiber_eintragen("intel-vmd", "1.0", "Intel VMD: keine Laufwerke dahinter gefunden",
                              TR_KEIN_GERAET, TK_LAUFWERKCONTROLLER);
        boot_log("Intel-VMD-Controller erkannt");
    }
    if (pci_raid_modus_sata() > 0) {
        treiber_eintragen("intel-rst", "1.0", "SATA im RAID-Modus: Einzelplatten, kein Verbund",
                          TR_LAEUFT, TK_LAUFWERKCONTROLLER);
        boot_log("Intel-SATA im RAID-Modus erkannt");
    }
    if (pci_remap_nvme() > 0) {
        treiber_eintragen("intel-remap", "1.0", "NVMe hinter dem SATA-Controller (Remap)",
                          TR_LAEUFT, TK_LAUFWERKCONTROLLER);
        boot_log("Intel-NVMe-Remap erkannt");
    }

    /* NVMe (Phase 8c) — moderne PCIe-SSDs, dritte moegliche Quelle
     * fuer C: neben ATA-PIO und AHCI. */
    nvme_init();
    sdhci_init();
    rtsx_init();   /* Realtek-Kartenleser (RTS5227/522A) */   /* SD-Kartenleser (Karten werden in der Hauptschleife eingehaengt) */
    if (nvme_device_present(NVME_DRIVE_BASIS)) {
        treiber_eintragen("nvme", "1.0",
                          "NVMe, Admin+eine I/O-Warteschlange", TR_LAEUFT, TK_LAUFWERKCONTROLLER);
        boot_log("NVMe-Laufwerk erkannt");
    }

    /* Audio (Phase 10a) — AC'97 zuerst (in QEMU gut testbar), HDA
     * danach (Ziel: echte, aktuelle Hardware). Beide registrieren sich
     * bei Erfolg selbst in audio.c; ist beides vorhanden, gewinnt HDA
     * (hoehere Prioritaet, siehe audio_backend_registrieren()). Reine
     * PCI/DMA-Abhaengigkeit, deshalb hier und nicht erst bei den
     * Anwendungen platziert. */
    if (g_bf & BF_OHNE_AUDIO) {
        boot_log("Audio uebersprungen (Erweiterter Start)");
    } else if (schritt_ok("Audio (AC'97 / Intel HD Audio)")) {
    if (ac97_init() > 0) {
        treiber_eintragen("ac97", "1.0",
                          "AC'97-Audiocontroller, PCM-Ausgabe", TR_LAEUFT, TK_AUDIO);
        boot_log("AC'97-Audiocontroller erkannt");
    }
    if (hda_init() > 0) {
        treiber_eintragen("hda", "1.0",
                          "Intel HD Audio, PCM-Ausgabe", TR_LAEUFT, TK_AUDIO);
        boot_log("Intel-HDA-Audiocontroller erkannt");
    }
    }

    /* TOENE.DAT erst NACH den beiden audio_backend_registrieren()-
     * Aufrufen oben laden — die darin gespeicherte Lautstaerke wird
     * sofort per audio_set_volume() angewendet (siehe systemklaenge.c),
     * das braucht einen bereits aktiven Backend, um zu wirken. */
    /* systemklaenge_laden()/bildschirmschoner_laden() lesen Dateien von C: —
     * sie laufen deshalb weiter unten, NACH dem Mounten von C:. */

    /* Netzwerk (Phase 8b) — Zwischenstand: netdev/Ethernet/ARP/IPv4/
     * ICMP fertig ("ping funktioniert" ist der erste Meilenstein laut
     * Plan-Abschnitt 14), UDP/TCP/DNS/DHCP folgen. Reihenfolge der
     * init()-Aufrufe entspricht der Schichtenreihenfolge (jede Schicht
     * ruft in ihrem Header nur nach oben durch, nie nach unten). */
    netdev_init();
    eth_init();
    ip_init();
    ip6_init();
    icmp_init();
    udp_init();
    tcp_init();
    dns_init();
    tls_init();   /* Phase 11 — braucht tcp_*() (siehe tls.c), deshalb erst nach tcp_init() */
    dhcp_init();

    /* Bootmanager-Schritt 5: im Offline-Modus (2) werden gar keine
     * Netzwerk-/WLAN-Adapter initialisiert — "kein Netzwerk" heisst
     * hier bewusst auch kein Kabel-Ethernet, nicht nur kein WLAN,
     * siehe BOOTMANAGER_STATUS.md. Der Abgesicherte Modus (1) laesst
     * Netzwerk/WLAN dagegen bewusst an (Quadrats Vorgabe: "wie
     * Windows", WLAN/Internet bleibt im Abgesicherten Modus normal
     * verfuegbar). Die Protokollschicht oben (tcp_init() usw.) laeuft
     * in jedem Fall — ohne erkannte Hardware passiert dort ohnehin
     * nichts. */
    if (binfo->boot_modus != 2 && schritt_ok("Netzwerk- und WLAN-Treiber")) {
    int rtl_karten = rtl8139_init();
    if (rtl_karten > 0) {
        treiber_eintragen("rtl8139", "1.0",
                          "RTL8139-Netzwerkkarte(n), Ringpuffer-Empfang", TR_LAEUFT, TK_NETZWERKADAPTER);
        boot_log("RTL8139-Netzwerkkarte erkannt");
    }
    int e1000_karten = e1000_init();
    if (e1000_karten > 0) {
        treiber_eintragen("e1000", "1.0",
                          "Intel e1000/I219-Netzwerkkarte(n), Legacy-Deskriptoren", TR_LAEUFT, TK_NETZWERKADAPTER);
        boot_log("e1000-Netzwerkkarte erkannt");
    }
    int igc_karten = igc_init();
    if (igc_karten > 0) {
        treiber_eintragen("igc", "1.0",
                          "Intel I225/I226 (2,5GbE), Advanced-Deskriptoren", TR_LAEUFT, TK_NETZWERKADAPTER);
        boot_log("Intel-I225/I226-Netzwerkkarte erkannt");
    }
    int rtl8125_karten = rtl8125_init();
    if (rtl8125_karten > 0) {
        treiber_eintragen("rtl8125", "1.1", rtl8125_treiber_text(), TR_LAEUFT, TK_NETZWERKADAPTER);
        boot_log("Realtek-RTL8125/8126-Netzwerkkarte erkannt");
    }
    int rtl8168_karten = rtl8168_init();
    if (rtl8168_karten > 0) {
        treiber_eintragen("rtl8168", "1.0",
                          "Realtek RTL8168/8111 (Gigabit), Basisbetrieb", TR_LAEUFT, TK_NETZWERKADAPTER);
        boot_log("RTL8168-Netzwerkkarte erkannt");
    }
    int virtio_karten = virtio_net_init();
    if (virtio_karten > 0) {
        treiber_eintragen("virtio-net", "1.0",
                          "virtio-net (Legacy-Transport), Split-Virtqueues", TR_LAEUFT, TK_NETZWERKADAPTER);
        boot_log("virtio-net-Karte erkannt");
    }
    int ath5k_karten = ath5k_init();
    if (ath5k_karten > 0) {
        treiber_eintragen("ath5k", "1.0",
                          "Atheros AR5211/AR5212 WLAN, ohne PHY-Kalibrierung", TR_LAEUFT, TK_NETZWERKADAPTER);
        boot_log("ath5k-WLAN-Karte erkannt");
    }
    int ath9k_karten = ath9k_init();
    if (ath9k_karten > 0) {
        treiber_eintragen("ath9k", "1.0",
                          "Atheros AR5416/AR92xx WLAN (802.11n), ohne PHY-Kalibrierung", TR_LAEUFT, TK_NETZWERKADAPTER);
        boot_log("ath9k-WLAN-Karte erkannt");
    }
    /* RTL8822BE — alle 7 Schritte umgesetzt, inklusive BB/RF-
     * Kalibrierung (rtw8822b_table.c, alle 11 Tabellen, echtes Efuse-
     * Auslesen, echte Registerschreibvorgaenge). Siehe WLAN_STATUS.md
     * fuer die vollstaendige Herleitung und die letzten verbleibenden,
     * ehrlich benannten Unsicherheiten (Herkunft von "pkg", nie auf
     * echter Hardware getestet). */
    if (rtl8822be_init()) {
        treiber_eintragen("rtl8822be", "0.1",
                          "Realtek RTL8822BE erkannt (Software-Datenpfad + BB/RF-Kalibrierung vollstaendig, nie auf echter Hardware getestet, siehe WLAN_STATUS.md)",
                          TR_LAEUFT, TK_NETZWERKADAPTER);
        boot_log("RTL8822BE-WLAN-Chip erkannt (Grundgeruest)");

        /* Schritt 3 (Firmware-Download) — bewusst NUR die Vorbereitung
         * testen (Groessenpruefung, CPU anhalten, Register sichern/
         * wiederherstellen), der eigentliche Bytetransfer wartet auf
         * Schritt 5 (TX-Ring), siehe WLAN_STATUS.md. Gibt aktuell immer
         * 0 zurueck -- das ist erwartet, kein Fehlschlag. */
        rtl8822be_firmware_herunterladen();

        /* Schritt 4 (Power-On-Sequenz + MAC-Init) — siehe WLAN_STATUS.md
         * fuer den Umfang (MAC-Schicht vollstaendig). */
        rtl8822be_mac_baseband_init();

        /* BB/RF-Kalibrierung (rtw8822b_table.c, alle 11 Tabellen) --
         * echtes Efuse-Auslesen, echter rfe_option-Wert, echter
         * cut_version-Wert, echte Bytecode-Interpretation mit echten
         * Registerschreibvorgaengen. Siehe WLAN_STATUS.md fuer die
         * vollstaendige Herleitung (inkl. rfe_option-Byteposition
         * 0xCA, gegen zwei Kommentar-Ankerpunkte in rtw8822b.h
         * bestaetigt). */
        rtl8822be_bb_rf_kalibrierung_anwenden(rtl8822be_chip_cut_version());

        /* Schritt 5 (TX/RX-DMA-Ringe) — Ring-Infrastruktur, siehe
         * WLAN_STATUS.md fuer die Abgrenzung (keine 802.11-Sende-/
         * Empfangslogik, das braucht zusaetzlich das TX-Paket-
         * Deskriptor-Format aus tx.c/tx.h). */
        int rtl_ringe_ok = rtl8822be_ringe_anlegen();
        if (rtl_ringe_ok) {
            rtl8822be_ringe_programmieren();
            rtl8822be_dma_zuruecksetzen();
        }
        /* Der Netzwerkadapter wird IMMER angemeldet (CMD, WLAN-Programm
         * und Netzwerk-Dialoge sehen ihn), auch wenn die Ringe nicht
         * angelegt werden konnten -- dann wird das offen im Geraete-
         * Manager gemeldet statt die Karte still zu verstecken. */
        int rtl_netz_ok = rtl8822be_wlan_einrichten();
        if (!rtl_ringe_ok) {
            treiber_aktualisieren("rtl8822be",
                "Realtek RTL8822BE erkannt, aber DMA-Ringe nicht anlegbar: Senden/Empfangen nicht moeglich (Details: serieller Log)",
                TR_FEHLER);
        } else if (!rtl_netz_ok) {
            treiber_aktualisieren("rtl8822be",
                "Realtek RTL8822BE erkannt, Netzwerkadapter konnte nicht angemeldet werden",
                TR_FEHLER);
        }
    }

    /* MT7922 (MediaTek RZ616, WiFi 6E) — zweiter WLAN-Chip-Treiber,
     * Schritt 1 von N: PCI-Erkennung, BAR0-Mapping, L1-Remap-
     * Registerfenster, Chip-ID/Revision als Smoke-Test. Noch KEINE
     * Firmware/MAC-Init/echte WLAN-Funktion — analog zu RTL8822BEs
     * eigenem Schritt 1. Siehe mt7922.h/WLAN_STATUS.md. */
    if (mt7922_init()) {
        treiber_eintragen("mt7922", "0.1",
                          "MediaTek MT7922 erkannt (Firmware-Download + Datenpfad + BSS_INFO/STA_REC-Basiskonfiguration, siehe WLAN_STATUS.md)",
                          TR_LAEUFT, TK_NETZWERKADAPTER);
        boot_log("MT7922-WLAN-Chip erkannt (Grundgeruest)");

        /* Schritt 7 (Anbindung an wlan80211.c) — Software-Datenpfad
         * (Schritt 6a) + BSS_INFO/STA_REC-Firmwarekonfiguration
         * vollstaendig, siehe WLAN_STATUS.md fuer den ehrlichen
         * Gesamtstand (u.a. fehlendes STA_REC_WTBL, kein Kanalwechsel) --
         * genau wie bei RTL8822BE bedeutet diese Zeile allein noch nicht
         * "vollstaendig auf echter Hardware getestet". */
        int mt_netz_ok = mt7922_wlan_einrichten();
        const char* mt_text = mt7922_zustand_text();
        if (mt_text) treiber_aktualisieren("mt7922", mt_text, TR_FEHLER);
        else if (!mt_netz_ok) treiber_aktualisieren("mt7922", "MediaTek MT7922 erkannt, Netzwerkadapter konnte nicht angemeldet werden", TR_FEHLER);
    }

    /* Intel-WLAN: Erkennung, eingebundene Firmware starten, NVM lesen (Stufe 1/2a); noch kein Suchen/Verbinden. */
    iwlwifi_init();
    } else {
        boot_log("Netzwerk-/WLAN-Adapter uebersprungen (Offline-Modus bzw. Erweiterter Start)");
    }

    /* USB-Enumeration ist durch: ab jetzt nur noch Fehler/Warnungen
     * loggen (siehe serial_debug_viel) -- sonst wird jeder Sektor-Read
     * vom Boot-Stick zur 10-Zeilen-Logorgie. */
    serial_debug_viel = 0;

    /* Boot-Laufwerk fuer C: bestimmen — ATA zuerst (klassischer Fall),
     * sonst AHCI, sonst NVMe (siehe test-ahci/test-nvme im Makefile:
     * dasselbe Abbild, nur ueber einen anderen Controller angehaengt
     * — die Partitionslage aendert sich dadurch nicht, nur WOHER die
     * Sektoren kommen). Vorher wurde hier ausschliesslich
     * ATA_PRIMARY_MASTER geprueft — ein per AHCI/NVMe angehaengtes
     * Abbild wurde als Laufwerk zwar erkannt (siehe blockdev-Eintrag),
     * aber nie als C: gemountet. */
    int boot_drive = -1;
    if (binfo->ramdisk_bytes) ramdisk_init(binfo->ramdisk_phys, binfo->ramdisk_bytes);
    const char* boot_drive_info = "";
    uint64_t c_start_lba = 2048;   /* WIN95OS_ESP_START_LBA, Standardlage unserer Images */
    int c_schreibschutz = 0;       /* 1 = C: ist NICHT sicher das Startmedium -> nicht beschreiben */

    /* Zuerst: das ECHTE Boot-Medium (GPT-GUID vom Bootloader). */
    if (binfo->boot_part_guid_gueltig) {
        int bm_drive = -1; uint64_t bm_lba = 0; const char* bm_name = "";
        int bm_ergebnis = boot_medium_suchen(binfo, &bm_drive, &bm_lba, &bm_name);
        if (bm_ergebnis == 1) {
            boot_drive = bm_drive;
            c_start_lba = bm_lba;
            boot_drive_info = bm_name;
            boot_c_quelle_setzen("Bootmedium");
        } else if (bm_ergebnis == 2) {
            boot_drive = bm_drive;
            c_start_lba = bm_lba;
            boot_drive_info = bm_name;
            boot_c_quelle_setzen("GUID-aber-anderer-Bus!");
            c_schreibschutz = 1;
            console_set_color(COLOR_YELLOW, COLOR_BLACK);
            console_print("[!!] Startmedium selbst nicht lesbar - C: ist eine Kopie mit gleicher "
                          "Partitions-GUID auf einem ANDEREN Datentraeger!\n");
            console_set_color(COLOR_LIGHT_GREY, COLOR_BLACK);
            if (ramdisk_present()) {
                boot_drive = -1; c_schreibschutz = 0;   /* RAM-Abbild ist besser, siehe unten */
            }
        } else {
            console_set_color(COLOR_YELLOW, COLOR_BLACK);
            console_print("[!!] Boot-Medium (laut UEFI) auf keinem erkannten Laufwerk gefunden "
                          "- Startmedium vom Kernel nicht lesbar? C: wird NUR LESEND vom ersten "
                          "ATA/AHCI/NVMe-Laufwerk genommen.\n");
            c_schreibschutz = 1;
            console_set_color(COLOR_LIGHT_GREY, COLOR_BLACK);
            if (ramdisk_present()) c_schreibschutz = 0;   /* RAM-Abbild, siehe unten */
        }
    }

    /* Notnagel: der Kernel sieht den Boot-Stick nicht (USB-Treiber), aber
     * der Bootloader hat das Startmedium per UEFI in den RAM gelesen. Das
     * Abbild BEGINNT mit dem FAT32-Bootsektor (Start-LBA 0). Aenderungen
     * leben nur im RAM. */
    if (boot_drive < 0 && ramdisk_present()) {
        boot_drive = RAMDISK_DRIVE;
        c_start_lba = 0;
        boot_drive_info = "RAM-Abbild des Startmediums";
        boot_c_quelle_setzen("RAMDISK");
        console_set_color(COLOR_YELLOW, COLOR_BLACK);
        console_print("[!!] Startstick vom Kernel nicht lesbar - C: ist ein RAM-Abbild davon. "
                      "Aenderungen gehen beim Ausschalten verloren.\n");
        console_set_color(COLOR_LIGHT_GREY, COLOR_BLACK);
    }

    /* Fallback (altes Verhalten): ATA zuerst, sonst AHCI, sonst NVMe.
     * Ist das Boot-Medium laut UEFI aber BEKANNT und wurde nur nicht
     * gefunden (c_schreibschutz), wird dieses Laufwerk NICHT beschrieben:
     * es ist sehr wahrscheinlich NICHT das Medium, von dem gestartet
     * wurde (z.B. interne Platte mit fremden Daten) -- stilles Schreiben
     * dorthin (SYSTEM.DAT, Konten, Selbsttest-Cluster) war der Fehler. */
    if (boot_drive < 0) {
        if (ata_device_present(ATA_PRIMARY_MASTER)) {
            boot_drive = ATA_PRIMARY_MASTER;
            boot_drive_info = "ATA Primary Master";
            boot_c_quelle_setzen("FALLBACK-ATA");
        } else if (ahci_device_present(AHCI_DRIVE_BASIS)) {
            boot_drive = AHCI_DRIVE_BASIS;
            boot_drive_info = "AHCI";
            boot_c_quelle_setzen("FALLBACK-AHCI");
        } else if (nvme_device_present(NVME_DRIVE_BASIS)) {
            boot_drive = NVME_DRIVE_BASIS;
            boot_drive_info = "NVMe";
            boot_c_quelle_setzen("FALLBACK-NVMe");
        }
    }

    if (boot_drive >= 0) {
        boot_log("Boot-Laufwerk erkannt");
        console_printf("       Quelle: %s\n", boot_drive_info);
        if (boot_drive == ATA_PRIMARY_MASTER) {
            struct ata_device* dev = ata_get_device(ATA_PRIMARY_MASTER);
            treiber_eintragen("ata", "1.1", "ATA-PIO, Primary Master", TR_LAEUFT, TK_LAUFWERKCONTROLLER);
            console_printf("       Modell: %s\n", dev->model);
            console_printf("       Sektoren: %u\n", (unsigned int)dev->sectors);
        }

        /* FAT32 mounten, als Laufwerk C: (siehe vfs.h — mehrere
         * Laufwerke moeglich seit der Hub/USB-Massenspeicher-Arbeit).
         *
         * Bis Phase 5.66 war das Image eine reine FAT32-Flaeche ohne
         * Partitionstabelle ("Superfloppy") — die Partition begann
         * direkt bei Sektor 0. Seit dem Umstieg auf echte GPT mit
         * EFI-Systempartition (Makefile: ESP_START) liegt die
         * eigentliche FAT32-Partition erst ab Sektor 2048. Ohne
         * diese Anpassung versucht der Treiber, den GPT-Header als
         * FAT32-Bootsektor zu lesen — daher "kein Dateisystem". */
        #define WIN95OS_ESP_START_LBA 2048
        int c_mount_ok = (vfs_laufwerk_mounten('C', boot_drive, c_start_lba) == 0);
        /* Hardware-Befund 08.10. (Intel): der Kernel findet den Startstick ueber USB (GUID passt),
         * kann das Dateisystem darauf aber nicht lesen. Das RAM-Abbild des Bootloaders war dann
         * vorhanden, wurde aber nie benutzt, weil der "echte" Stick Vorrang hatte. Jetzt: scheitert
         * das Einhaengen, und ein RAM-Abbild liegt vor, wird dieses genommen (Aenderungen leben
         * nur im RAM; die Meldung sagt das). */
        if (!c_mount_ok && boot_drive != RAMDISK_DRIVE && ramdisk_present()) {
            console_set_color(COLOR_YELLOW, COLOR_BLACK);
            console_print("[!!] Dateisystem auf dem Startmedium nicht lesbar - C: ist stattdessen ein "
                          "RAM-Abbild des Startmediums. Aenderungen gehen beim Ausschalten verloren.\n");
            console_set_color(COLOR_LIGHT_GREY, COLOR_BLACK);
            boot_log("Startmedium nicht lesbar - wechsle auf RAM-Abbild");
            boot_drive = RAMDISK_DRIVE;
            c_start_lba = 0;
            c_schreibschutz = 0;
            boot_drive_info = "RAM-Abbild des Startmediums (Stick nicht lesbar)";
            boot_c_quelle_setzen("RAMDISK-nach-Mountfehler");
            c_mount_ok = (vfs_laufwerk_mounten('C', boot_drive, c_start_lba) == 0);
        }
        if (c_mount_ok) {
            boot_log(vfs_laufwerk_dateisystem('C') && vfs_laufwerk_dateisystem('C')[0] == 'e'
                     ? "exFAT Dateisystem gemountet" : "FAT32 Dateisystem gemountet");
            /* Installationsart "EFI + exFAT": C: ist die exFAT-Partition, die EFI-Systempartition mit den
             * Startdateien wird D: (Aushaengen geht z. B. mit diskpart). */
            if (binfo->esp_part_guid_gueltig) {
                static struct boot_info esp_suche;
                esp_suche = *binfo;
                memcpy(esp_suche.boot_part_guid, binfo->esp_part_guid, 16);
                int e_drive = -1; uint64_t e_lba = 0; const char* e_name = "";
                if (boot_medium_suchen(&esp_suche, &e_drive, &e_lba, &e_name) >= 1 && e_drive == boot_drive &&
                    vfs_laufwerk_mounten('D', e_drive, e_lba) == 0) {
                    vfs_esp_umleitung_setzen('D');
                    boot_log("EFI-Systempartition als D: eingehaengt");
                }
                else boot_log("EFI-Systempartition nicht gefunden");
            }
            treiber_eintragen("fat32", "1.3",
                              "FAT32, lange Dateinamen", TR_LAEUFT, TK_LAUFWERKE);

            /* Phase 5.12: Schreib-Selbsttest.
             * Belegt einen Cluster, schreibt ein Muster, liest
             * zurueck, vergleicht, gibt wieder frei. Besteht er
             * nicht, bleibt das Schreiben ausgeschaltet. */
            /* Nov 2026: C: kann exFAT sein (Installationsart "EFI + exFAT"). Dann gelten Schutz und Selbsttest fuer
             * den exFAT-Treiber; der FAT32-Selbsttest unten wuerde sonst ein ANDERES Laufwerk pruefen (die
             * EFI-Partition D:), und der Schutz griffe auf C: gar nicht. */
            const char* c_fs = vfs_laufwerk_dateisystem('C');
            int c_ex = c_fs && c_fs[0] == 'e';
            if (c_ex) treiber_eintragen("exfat", "1.0", "exFAT, lange Dateinamen, Dateien ueber 4 GB", TR_LAEUFT, TK_LAUFWERKE);
            if (c_schreibschutz) {
                if (c_ex) vfs_laufwerk_schreibschutz('C', 1);
                console_set_color(COLOR_YELLOW, COLOR_BLACK);
                console_print("[!!] C: bleibt SCHREIBGESCHUETZT (nicht das Startmedium) - "
                              "Konten/Einstellungen werden nicht gespeichert.\n");
                console_set_color(COLOR_LIGHT_GREY, COLOR_BLACK);
            } else if (c_ex) {
                if (vfs_selbsttest_schreiben('C') == 0) boot_log("exFAT Schreibzugriff (Selbsttest bestanden)");
                else {
                    vfs_laufwerk_schreibschutz('C', 1);
                    console_set_color(COLOR_YELLOW, COLOR_BLACK);
                    console_print("[!!] exFAT Selbsttest FEHLGESCHLAGEN - Schreiben auf C: bleibt aus\n");
                    console_set_color(COLOR_LIGHT_GREY, COLOR_BLACK);
                }
                /* FAT32-Treiber fuer weitere FAT32-Laufwerke (EFI-Partition, USB-Sticks): mit Selbsttest, wenn eines
                 * eingehaengt ist (EFI-Partition), sonst freigeben - wie bisher bei einer FAT32-C:. */
                if (vfs_laufwerk_fat32_aktivieren('D') == 0) { if (fat32_write_selftest()) fat32_enable_write(1); }
                else fat32_enable_write(1);
            } else if (vfs_laufwerk_fat32_aktivieren('C') == 0 && fat32_write_selftest()) {
                /* ausdruecklich C: pruefen: ist die EFI-Partition schon als D: eingehaengt, stand sonst DEREN Zustand im Treiber */
                fat32_enable_write(1);
                boot_log("FAT32 Schreibzugriff (Selbsttest bestanden)");
                treiber_aktualisieren("fat32",
                                      "FAT32, schreibend, lange Namen",
                                      TR_LAEUFT);

                /* FSInfo einmal aufbauen bzw. auffrischen.
                 * Manche Formatierwerkzeuge legen den Sektor gar
                 * nicht an; ohne diesen Aufruf bliebe er leer, bis
                 * zufaellig eine Datei geschrieben wird. */
                if (fat32_update_fsinfo() == 0) {
                    boot_log("FSInfo aktualisiert");
                } else {
                    boot_log("FSInfo NICHT geschrieben");
                }

            } else {
                console_set_color(COLOR_YELLOW, COLOR_BLACK);
                console_print("[!!] FAT32 Selbsttest FEHLGESCHLAGEN "
                              "- Schreiben bleibt aus\n");
                console_set_color(COLOR_LIGHT_GREY, COLOR_BLACK);
            }
        } else {
            boot_log("FAT32: Kein Dateisystem gefunden");
        }
    } else {
        boot_log("Kein Boot-Laufwerk erkannt (ATA/AHCI/NVMe)");
        treiber_eintragen("ata", "1.1",
                          "ATA-PIO, kein Laufwerk", TR_KEIN_GERAET, TK_LAUFWERKCONTROLLER);
    }

    /* Einstellungen von C: laden (TOENE.DAT, BSCHIRM.DAT). Audio-Backends
     * sind schon registriert (weiter oben), C: ist jetzt gemountet. Vorher
     * war die Datei beim Laden nie lesbar -> Einstellungen wurden bei jedem
     * Start auf die Vorgaben zurueckgesetzt. */
    /* Ordner aus frueheren Versionen umziehen, VOR dem ersten Lesen einer Einstellung */
    system_ordner_umziehen();   /* auch bei schreibgeschuetztem C:, dann gelten die alten Orte weiter */

    systemklaenge_laden();
    bildschirmschoner_laden();

    /* Zurueckgestellter USB-Start (siehe oben): jetzt ist C: gemountet,
     * USBCFG.DAT laesst sich lesen. "Der Nutzer hat das letzte Wort." */
    /* Startprotokoll ab jetzt in die Datei sichern (C: ist gemountet) */
    if (g_bf & BF_STARTPROTOKOLL) {
        g_bootlog_bereit = vfs_laufwerk_beschreibbar('C') ? 1 : 0;
        if (g_bootlog_bereit) bootlog_sichern();
        else boot_log("Startprotokoll: C: nicht beschreibbar - keine BOOTLOG.TXT");
    }

    sprache_laden();
    tastcfg_laden();   /* gespeichertes Tastaturlayout (vor der Anmeldung) */
    skalierung_laden();   /* gespeicherte UI-Skalierung (vor der Anmeldung) */
    monitore_haupt_laden();   /* gewaehlter Hauptbildschirm (nur mit mehreren Bildschirmen) */

    if (usb_zurueckgestellt) {
        struct usb_einstellungen usb_cfg;
        usb_einstellungen_laden(&usb_cfg);
        if ((usb_cfg.usb_trotz_ps2_erzwingen || (g_bf & BF_USB_ERZWINGEN)) && schritt_ok("USB-Controller (xHCI/UHCI) und USB-Geraete")) {
            boot_log((g_bf & BF_USB_ERZWINGEN) ? "USB erzwungen (Erweiterter Start)"
                                               : "USB trotz PS/2-Maus (Einstellung Systemsteuerung > USB)");
            usb_net_abschalten(binfo->boot_modus == 2);
            usb_hochfahren();
        } else {
            treiber_eintragen("usb", "1.0",
                              "Uebersprungen: PS/2-Maus bestaetigt (Systemsteuerung > USB)",
                              TR_AUS, TK_USB_CONTROLLER);
            boot_log("USB uebersprungen (PS/2-Maus bestaetigt)");
        }
    }

    /* 14. VFS — Grundzustand wurde weiter oben schon initialisiert
     * (siehe Kommentar dort), hier nur noch die Boot-Log-Meldung. */
    boot_log("Virtual File System");
    treiber_eintragen("vfs", "1.1", "Dateisystem-Zwischenschicht",
                      TR_LAEUFT, TK_LAUFWERKE);

    /* 15. Syscall-Interface */
    syscall_init();
    extern void gui_events_init(void);
    gui_events_init();
    boot_log("Syscall Interface (INT 0x80 + GUI)");

    /* 16. NX-Bit (No Execute) */
    if (userspace_init_nx()) {
        boot_log("NX-Bit (No Execute) aktiviert");
    } else {
        boot_log("NX-Bit nicht unterstuetzt (kein Schutz)");
    }

    /* 17. Task-Management */
    task_init();
    boot_log("Task Manager (Preemptives Multitasking)");

    /* 17. RTC */
    struct rtc_time rtc;
    rtc_read(&rtc);
    boot_log("Real Time Clock");
    treiber_eintragen("rtc", "1.0", "CMOS-Echtzeituhr", TR_LAEUFT, TK_SYSTEMGERAETE);

    /* Akkustand (Phase 9.5, Abschnitt 3.2) — braucht acpi_get_dsdt(),
     * deshalb erst NACH acpi_init(). Kein Akku/kein "-device battery"
     * (siehe akku.h)? akku_vorhanden() bleibt 0, keine Anzeige, kein
     * Fehler — wie auf einem gewoehnlichen Desktop-PC. */
    akku_init();
    boot_log("Akkustand");
    treiber_eintragen("akku", "1.0", akku_status_text(),
                      akku_vorhanden() ? TR_LAEUFT : TR_KEIN_GERAET, TK_SYSTEMGERAETE);
    console_printf("       %s\n", akku_status_text());

    /* Deckel-Verhalten (Phase 9.5, Abschnitt 3.3) — ebenfalls erst
     * nach acpi_init() moeglich (braucht acpi_get_dsdt()). */
    deckel_init();
    boot_log("Deckelschalter");
    treiber_eintragen("deckel", "1.0",
                      deckel_vorhanden() ? "Lid-Geraet gefunden" : "kein Lid-Geraet im DSDT gefunden",
                      deckel_vorhanden() ? TR_LAEUFT : TR_KEIN_GERAET, TK_SYSTEMGERAETE);

    /* I2C-HID-Touchpad (Ruecksprache mit dem Nutzer — modernes
     * Laptop-Touchpad ohne PS/2, siehe HID_TOUCHPAD_STATUS.md).
     * Braucht sowohl pci_init() (I2C-Controller finden) als auch
     * acpi_init() (I2C-Adresse suchen) — beide sind an dieser Stelle
     * bereits gelaufen. */
    i2c_hid_touchpad_init();
    boot_log("I2C-HID-Touchpad");
    treiber_eintragen("i2c_hid_touchpad", "1.0",
                      i2c_hid_touchpad_vorhanden() ? "Touchpad gefunden" : "kein I2C-HID-Touchpad gefunden",
                      i2c_hid_touchpad_vorhanden() ? TR_LAEUFT : TR_KEIN_GERAET, TK_SYSTEMGERAETE);
    treiber_eintragen("i2c_hid_touchscreen", "1.0",
                      i2c_hid_touchscreen_vorhanden() ? "Touchscreen gefunden" : "kein I2C-HID-Touchscreen gefunden",
                      i2c_hid_touchscreen_vorhanden() ? TR_LAEUFT : TR_KEIN_GERAET, TK_SYSTEMGERAETE);

    /* Bildschirmhelligkeit (Stufe 5 des AML-Interpreters, siehe
     * AML_STATUS.md) — braucht nur den AML-Katalog, kein eigenes
     * PCI-/Bytestrom-Grundgeruest wie Akku/Touchpad. */
    helligkeit_init();
    /* Realtek WiFi 6 (rtw89): erst nach dem C:-Mount, weil nach der Firmware-Datei gesucht wird. */
    if (rtw89_init()) {
        treiber_eintragen("rtw89", "0.1", rtw89_status_text(), TR_FEHLER, TK_NETZWERKADAPTER);
        boot_log("Realtek-WiFi-6-Chip (rtw89) erkannt - Treiber im Aufbau");
    }
    zusatzgeraete_init();   /* Fingerabdruck, ISH, Thunderbolt/USB4, USB-C: Erkennung (Dez 2026) */
    energie_init();   /* nach C:-Mount (ENERGIE.DAT) und nach acpi/akku/deckel/helligkeit */
    boot_log("Bildschirmhelligkeit");
    treiber_eintragen("helligkeit", "1.0",
                      helligkeit_vorhanden() ? "Geraet mit _BCL/_BCM/_BQC gefunden" : "kein regelbares Display gefunden",
                      helligkeit_vorhanden() ? TR_LAEUFT : TR_KEIN_GERAET, TK_SYSTEMGERAETE);

    /* APIC statt PIC (Phase 8c, optional aber sauberer — siehe
     * apic.h) — braucht die MADT, die erst ab hier (nach acpi_init())
     * ueberhaupt auffindbar ist. Laeuft noch komplett vor dem ersten
     * sti() weiter unten, also ohne jedes Race-Risiko bei der
     * PIC->APIC-Umschaltung. Schlaegt es fehl, bleibt der PIC einfach
     * unveraendert aktiv (siehe idt.c). */
    if (apic_init()) {
        treiber_eintragen("apic", "1.0",
                          "Local APIC + I/O APIC (statt PIC)", TR_LAEUFT, TK_SYSTEMGERAETE);
        boot_log("APIC aktiv");

        /* Minimal-SMP (Phase 8, Plan-Abschnitt 18, optional) — braucht
         * einen aktiven Local APIC fuer die INIT-SIPI-SIPI-Sequenz,
         * deshalb erst HIER, nie ohne apic_init()-Erfolg. Laeuft noch
         * vor sti() weiter unten (busy_delay statt sti-abhaengigem
         * sleep, siehe smp.c). */
        int weitere_kerne = 0;
        if (g_bf & BF_EIN_KERN) boot_log("SMP uebersprungen - nur ein CPU-Kern (Erweiterter Start)");
        else if (schritt_ok("Zusaetzliche CPU-Kerne (SMP)")) weitere_kerne = smp_init();
        if (weitere_kerne > 0) {
            char text[64];
            int p = 0;
            const char* praefix = "SMP: ";
            for (int i = 0; praefix[i]; i++) text[p++] = praefix[i];
            int gesamt = smp_kern_anzahl();
            char ziffern[4]; int zi = 0;
            int w = gesamt;
            if (w == 0) ziffern[zi++] = '0';
            while (w > 0) { ziffern[zi++] = (char)('0' + w % 10); w /= 10; }
            while (zi > 0) text[p++] = ziffern[--zi];
            const char* suffix = " Kern(e) aktiv";
            for (int i = 0; suffix[i]; i++) text[p++] = suffix[i];
            text[p] = 0;
            treiber_eintragen("smp", "1.0", text, TR_LAEUFT, TK_SYSTEMGERAETE);
            boot_log(text);

            /* Schritt B (siehe SMP_STATUS.md) — das eigentliche
             * Freischalten (smp_scheduling_aktivieren()) passiert
             * bewusst NICHT schon hier, sondern erst unten, direkt vor
             * dem eigenen sti() des BSP (siehe dortigen Kommentar,
             * gefunden beim Laptop-Freeze-Bughunt: sobald diese
             * Funktion laeuft, aktivieren die betroffenen APs SOFORT
             * ihren eigenen Verdraengungs-Timer + eigenes sti() und
             * fangen an, echt parallel zum BSP zu laufen und zu
             * planen — vorher lief der BSP ab hier aber noch ein
             * gutes Stueck sequenziellen, NICHT mit kernel_lock()
             * abgesicherten Boot-Code (VFS-Mount, Treiber laden,
             * Netzwerkkonfiguration, ...), der von einem parallel
             * schon planenden AP theoretisch gestoert werden konnte —
             * ein bisher unentdecktes Zeitfenster fuer genau die Art
             * von Einfrieren, die auf echter Mehrkern-Hardware
             * (anders als in QEMUs bisher immer nur einkernigen
             * Testumgebung) erstmals auftreten kann.) */
        } else {
            treiber_eintragen("smp", "1.0", "nur ein Kern (MADT/Timeout)", TR_KEIN_GERAET, TK_SYSTEMGERAETE);
        }
    } else {
        treiber_eintragen("apic", "1.0", "keine MADT/I/O-APIC, PIC bleibt aktiv",
                          TR_KEIN_GERAET, TK_SYSTEMGERAETE);
    }
    console_printf("       %u.%u.%u %u:%u:%u\n",
                   (unsigned int)rtc.day, (unsigned int)rtc.month,
                   (unsigned int)rtc.year,
                   (unsigned int)rtc.hours, (unsigned int)rtc.minutes,
                   (unsigned int)rtc.seconds);

    /* 18. Desktop-Icons */
    desktop_init();
    schnellstart_standard();
    boot_log("Desktop Icons");
    /* Startklang NICHT hier: Interrupts sind noch aus und die Zusatzkerne
     * planen noch nicht — eine hier erzeugte Klang-Task lief auf einem AP
     * parallel zum restlichen Boot-Code (Einfrieren). Siehe weiter unten. */

    /* 19. Ersteinrichtung oder Login (Phase 6)
     *
     * Erst NACH desktop_init(), damit der Desktop im Hintergrund
     * schon steht — und VOR dem Einschalten der Interrupts weiter
     * unten, damit keine Maus-/Tastatureingabe verlorengeht oder
     * (schlimmer) ein Desktop-Icon anklickbar ist, bevor das
     * modale Fenster ueberhaupt gezeichnet ist. wm_modal_setzen()
     * in den beiden Fenstern sorgt zusaetzlich dafuer, dass sich
     * das nicht durch einen schnellen Klick umgehen laesst, sobald
     * Eingaben wieder ankommen.
     *
     * Ohne funktionierendes Dateisystem (kein Laufwerk erkannt,
     * FAT32-Mount fehlgeschlagen) macht beides keinen Sinn — dann
     * gaebe es nirgends eine SYSTEM.DAT zum Lesen oder Schreiben,
     * und der Assistent haette keinen Ort zum Speichern. In dem
     * Fall lieber ganz ohne Anmeldung durchstarten als ein Fenster
     * zeigen, dessen "Weiter"-Knopf zwangslaeufig fehlschlaegt. */
    /* Diagnose fuer den Bugreport "Installer-Fenster erscheint nicht,
     * nur Ersteinrichtung" -- auf echter Hardware wird offenbar der
     * Live-Medium-Zweig unten NICHT genommen, obwohl LIVEMEDIUM.DAT im
     * Image steckt (in QEMU gefunden, siehe Test-Log). Bevor geraten
     * wird WARUM (fat32_write_enabled() falsch? konten_laden() findet
     * faelschlich eine SYSTEM.DAT? vfs_exists() schlaegt auf echter
     * Hardware fehl, z.B. durch denselben Speicher-Lesefehler wie beim
     * separat gemeldeten NVMe-Bug?), erst mal alle drei Werte einzeln
     * geloggt -- sichtbar auf dem Bildschirm, kein serielles Kabel
     * noetig (siehe serial.c: serial_debug_print() spiegelt auch auf
     * die Konsole). */
    /* Erweiterter Start "Nur Eingabeaufforderung": Shell-Fenster VOR dem
     * Login-Fenster anlegen (Login liegt dann oben und bleibt modal),
     * maximiert. "exit" schliesst die Shell und zeigt den normalen Desktop
     * ("Der Nutzer hat das letzte Wort"). */
    if (g_bf & BF_NUR_SHELL) {
        shell_open();
        int sid = shell_fenster_id();
        if (sid >= 0) wm_maximize_window(sid);
        boot_log("Nur Eingabeaufforderung (Erweiterter Start)");
    }

    int diag_fat32_schreibbar = vfs_laufwerk_beschreibbar('C');   /* FAT32 oder exFAT */
    serial_debug_print("[boot] C: beschreibbar=");
    serial_debug_put_hex((uint32_t)diag_fat32_schreibbar, 2);
    serial_debug_putc('\n');

    if (diag_fat32_schreibbar) {
        { extern void temp_ordner_sicherstellen(void); temp_ordner_sicherstellen(); }   /* C:\TEMP, siehe tempordner.h */
        struct systemdaten sys;
        int diag_konten_ergebnis = konten_laden(SYSTEM_DAT_PFAD, &sys);
        serial_debug_print("[boot] konten_laden(SYSTEM_DAT_PFAD)=");
        serial_debug_put_hex((uint32_t)diag_konten_ergebnis, 8);
        serial_debug_putc('\n');

        int diag_livemedium_da = vfs_exists(INSTALLER_LIVEMEDIUM_PFAD);
        serial_debug_print("[boot] vfs_exists(LIVEMEDIUM.DAT)=");
        serial_debug_put_hex((uint32_t)diag_livemedium_da, 2);
        serial_debug_putc('\n');

        /* Phase 9, ECHTER DESIGNFEHLER (gefunden per Hardware-Foto
         * 01.10.: konten_laden=00000000, d.h. auf dem Medium lag schon
         * eine gueltige SYSTEM.DAT): die Startauswahl (Installieren vs.
         * Ausprobieren) erschien frueher NUR, wenn KEINE SYSTEM.DAT
         * existierte. Sobald auf dem Live-Medium einmal ein Konto
         * angelegt war -- auch durch einen blossen Testlauf --, war der
         * Installer damit DAUERHAFT unerreichbar (er hat keinen anderen
         * Einstieg, siehe programm_startauswahl_open()).
         *
         * Jetzt: traegt das Medium die Marker-Datei LIVEMEDIUM.DAT
         * (vom Image-Build, siehe installer.h/PHASE9_STATUS.md), kommt
         * die Startauswahl IMMER zuerst -- wie bei einem Linux-Live-
         * Stick. "Live-System ausprobieren" setzt dann den normalen
         * Ablauf fort (Ersteinrichtung bzw. Anmeldung, siehe
         * programm_live_weiter()). Eine installierte Platte hat die
         * Marker-Datei bewusst nicht (der Installer kopiert sie nicht)
         * und verhaelt sich unveraendert. */
        if (diag_livemedium_da) {
            boot_log("Live-Medium erkannt - Startauswahl");
            programm_startauswahl_open();
        } else if (diag_konten_ergebnis != 0) {
            boot_log("Keine SYSTEM.DAT - Ersteinrichtung");
            programm_ersteinrichtung_open();
        } else if (sys.anmeldung_erforderlich) {
            boot_log("Anmeldung erforderlich");
            programm_login_open();
        } else {
            boot_log("Ohne Anmeldung - Profil des ersten Kontos");
            programm_ohne_anmeldung(sys.konten_anzahl > 0 ? sys.konten[0].name : "Standard");
        }
    } else {
        boot_log("Kein FAT32-Schreibzugriff - Anmeldung uebersprungen");
    }

    /* Eigene Treiber (Phase 8.6, C:\TREIBER) — nach der Anmeldung,
     * weil der Schalter (Ein-Boot-Flag-Datei, siehe treiber_laden.c)
     * ohnehin nur bei einem bereits eingerichteten/laufenden System
     * ueberhaupt gesetzt worden sein kann. Macht nichts, wenn kein
     * FAT32-Schreibzugriff besteht oder kein Ordner existiert.
     *
     * Bootmanager-Schritt 5: im Abgesicherten Modus (1) und im
     * Offline-Modus (2) werden eigene Treiber bewusst NICHT geladen —
     * genau die Sorte instabiler/unbekannter Drittanbieter-Erweiterung,
     * die ein abgesicherter Start umgehen soll. */
    if (binfo->boot_modus == 0 && schritt_ok("Eigene Treiber (C:\\TREIBER)")) {
        treiber_verzeichnis_laden();
    } else {
        boot_log("Eigene Treiber (C:\\TREIBER) uebersprungen (Abgesichert/Offline/Erweiterter Start)");
    }

    /* Netzwerk-Konfiguration (Phase 8b) — muss NACH dem FAT32-Mount
     * stehen (siehe oben), sonst findet vfs_open() in ip_konfig_laden()
     * noch kein Laufwerk C:. Faellt harmlos auf "unkonfiguriert"
     * zurueck, wenn nie eingerichtet oder kein Schreibzugriff. */
    ip_konfig_laden();

    /* Interrupts AN — ab hier laufen Timer, Tastatur und Maus */
    /* Verdraengendes Umschalten einschalten.
     *
     * War seit 5.23 aus, weil der Kontextwechsel aus dem Timer
     * heraus den EOI verschluckte und damit alle Interrupts
     * lahmlegte. Das ist behoben — pic_send_eoi() laeuft jetzt
     * VOR dem Handler.
     *
     * Gebraucht wird es von Programmen mit eigener
     * Ereignisschleife: Ohne Verdraengung bekommen sie nach dem
     * ersten task_yield() nie wieder Rechenzeit.
     *
     * Falls doch etwas klemmt: in der Eingabeaufforderung
     * "preempt off" eingeben. */
    /* AUS — und zwar mit Grund.
     *
     * Der EOI-Fehler ist behoben, trotzdem legt verdraengendes
     * Umschalten das System lahm. Damit ist klar: Der
     * Kontextwechsel aus dem Interrupt heraus stimmt noch nicht.
     * Er erwartet, dass jeder Task-Stack exakt so aufgebaut ist
     * wie der Interrupt-Einsprung ihn hinterlaesst — mit
     * vollstaendigem Registersatz und Interrupt-Rahmen. Bei
     * frisch erzeugten Tasks ist das offenbar nicht der Fall.
     *
     * Das gehoert sauber gemacht, nicht per Schalter erzwungen.
     * Bis dahin laeuft Umschalten nur freiwillig ueber
     * task_yield(). Zum Ausprobieren: "preempt on". */
    /* Verdraengendes Umschalten — zweiter Anlauf.
     *
     * Zwei weitere Fehler wurden gefunden, die genau hier
     * zuschlagen:
     *   - tasks[0].cr3 war 0, der Adressraum wurde beim
     *     Zurueckwechseln also nie wiederhergestellt. Der Kernel
     *     lief in den Seitentabellen des zuletzt gelaufenen
     *     Programms.
     *   - task_schedule() konnte sich selbst unterbrechen und
     *     auf einem halb gesicherten Stack landen.
     *
     * Falls es trotzdem klemmt: "preempt off" in der
     * Eingabeaufforderung. */
    /*
     * Verdraengendes Umschalten — laeuft.
     *
     * Neun Fehler standen dem im Weg. Der letzte und
     * hartnaeckigste war kein Scheduler-Fehler, sondern ein
     * Stack-Ueberlauf: Der Kernel-Stack lag fest auf
     * 0xFFFFFFFF80040000, und als der Kernel ueber 256 KB wuchs,
     * ueberschrieb er beim Hinunterwachsen die .bss — unter
     * anderem die IDT.
     *
     * Deshalb brachte keiner der vorherigen Fixes etwas: Die
     * Datenstrukturen des Schedulers wurden unter ihm
     * weggeschrieben. Siehe entry.asm.
     *
     * Falls doch etwas klemmt: "preempt off". Und wenn die
     * Hauptschleife haengt, schaltet die Notbremse nach drei
     * Sekunden selbst ab.
     */
    timer_set_preemption(1);

    /* Zusaetzliche Kerne (falls vorhanden, siehe smp_init() weiter
     * oben) werden ERST HIER freigeschaltet, unmittelbar vor dem
     * eigenen sti() des BSP direkt darunter — nicht schon direkt nach
     * smp_init() wie urspruenglich. Grund: ab dem Aufruf laufen die
     * betroffenen APs sofort mit eigenem Timer + eigenem sti() echt
     * parallel und beginnen zu planen (siehe smp.c); vorher lief
     * hier oben aber noch viel sequenzieller Boot-Code (VFS-Mount,
     * Treiber laden, Netzwerkkonfiguration, ...), der NICHT ueber
     * kernel_lock() gegen einen parallel schon aktiven AP abgesichert
     * ist. Diese Verschiebung schliesst dieses Zeitfenster praktisch
     * vollstaendig, statt es ueber einen guten Teil des Boot-Vorgangs
     * offen zu lassen — gefunden beim Laptop-Freeze-Bughunt (Boot bis
     * zum Desktop, ein Neuzeichnen, dann Stillstand): ein bisher nie
     * in QEMU (immer nur ein Kern) reproduzierbares Zeitfenster. */
    geraete_unbekannt_registrieren();   /* PCI-Geraete ohne Treiber -> Geraete-Manager "Unbekannt" */
    smp_scheduling_aktivieren();
    bootlog_sichern();

    __asm__ volatile("sti");

    fb_wc_messen();
    treiber_aktualisieren("display", fb_wc_text(), TR_LAEUFT);
    serial_debug_print("[fb] "); serial_debug_print(fb_wc_text()); serial_debug_print("\n");

    console_print("\n");
    console_set_color(COLOR_YELLOW, COLOR_BLACK);
    console_print("All systems ready. Starting desktop...\n");

    /* Kurze Pause */
    for (volatile int delay = 0; delay < 1000000; delay++);

    /* ═══ DESKTOP ═══ */

    /* Erster Redraw — Desktop zeichnen */
    wm_redraw_all();
    bootlog_sichern();   /* letzter Stand des Startprotokolls (falls aktiv) */

    /* Startklang erst jetzt: Interrupts + Planer laufen, Boot-Code ist durch. */
    systemklang_abspielen_async(SYSTEMKLANG_START);

    struct mouse_state ms = mouse_get_state();
    cursor_draw(ms.x, ms.y);

    /* ═══ HAUPTSCHLEIFE ═══ */
    uint64_t last_redraw = 0;
    int letzte_angezeigte_minute = -1;   /* siehe "Uhr in der Taskbar" unten */
    int letzte_angezeigte_sekunde = -1;

    watchdog_init();      /* Hardware-Watchdog (standardmaessig an): erst jetzt, wo der Start durch ist */
    console_sperren(1);   /* ab hier nur noch GUI: Debug-Spiegelung auf dem Bildschirm waere sichtbarer Muell */
    { extern int par_kerne(void); par_kerne(); }   /* Helfer fuer paralleles Arbeiten jetzt starten (das Praesentieren startet sie selbst nicht) */
    while (1) {
        watchdog_kick();
        /* KERNEL-SPERRE FUER DIE GANZE HAUPTSCHLEIFE.
         * smp_lock.h verspricht: immer nur EIN Kern im Kernel-Code
         * (Syscall, Interrupt-Handler, Hauptschleife). Die Hauptschleife
         * hielt die Sperre aber bisher nie — Fenstermanager, Maus-/
         * Tastatur-Auswertung, Neuzeichnen und VFS liefen so parallel zu
         * den Syscalls der Programme auf den Zusatzkernen (win_create,
         * gfx_*, Events, Datei-Zugriff). Auf echter Hardware (echte
         * Parallelitaet) fuehrte das zu Datenrennen: Einfrieren,
         * sobald man mit einem Programm interagiert, und Abstuerze
         * bei mehreren Programmen. Die Sperre wird nur um task_yield()
         * und hlt freigegeben, damit die anderen Kerne dran kommen. */
        kernel_lock();

        uint64_t now = timer_get_ticks();
        int maus_bewegt = 0;

        {   /* Programmfenster: 1x pro Sekunde REDRAW (Zeitanzeigen u.ae.) */
            static uint64_t gui_letzte_sek = 0;
            uint64_t gs = timer_get_ticks() / 100;
            if (gs != gui_letzte_sek) { gui_letzte_sek = gs; gui_sekundentakt(); }
        }

        /* Lebenszeichen an die Notbremse — siehe timer.c */
        timer_lebenszeichen();
        haenger_schleife_beginn();

        /* USB-HID (Tastatur/Maus) — speist bei neuen Berichten in
         * dieselben Einstiegspunkte ein, die PS/2 gleich danach
         * sowieso ausliest (mouse_get_state()/keyboard_getchar()) —
         * deshalb hier davor aufrufen, nicht danach. */
        usb_hid_poll(); haenger_marke("usb_hid_poll");
        usb_audio_tick();
        uvc_tick();
        usb_mikro_tick();
        sdhci_tick();
        akku_tick();     /* vor modem_tick(): ein RP2040 mit Akku-Daten soll nicht als Modem angesprochen werden */
        modem_tick();
        mobilfunk_tick();
        mobilfunk_ui_tick();
        rtsx_tick();
        usb_msc_tick();
        bt_tick();
        wgw_tick();
        if (usb_hotplug_tick()) wm_mark_dirty();   /* Ein-/Ausstecken (Root- und Hub-Ports) */
        haenger_marke("usb_hotplug");
        netdev_poll_alle(); haenger_marke("netdev_poll_alle");
        serial_nachschieben();   /* COM1-Ringpuffer ohne Warten weiter ausgeben */
        smp_bsp_heartbeat_tick(); haenger_marke("smp_bsp_heartbeat_tick");
        treiber_eigene_poll(); haenger_marke("treiber_eigene_poll");
        programm_ressourcenmonitor_tick(); haenger_marke("programm_ressourcenmonitor_tick");
        programm_scandisk_tick(); haenger_marke("programm_scandisk_tick");
        geraetekrypto_tick(); gk_ui_tick(); tresor_tick(); gk_ui_tresor_start(); haenger_marke("geraetekrypto_tick");
        programm_virenscan_tick(); haenger_marke("programm_virenscan_tick");
        batch_tick(); haenger_marke("batch_tick");
        reparatur_tick(); haenger_marke("reparatur_tick");
        programm_netzwerk_tick(); haenger_marke("programm_netzwerk_tick");
        wlan_ui_tick();
        { extern void drucker_ui_tick(void); drucker_ui_tick(); }
        freigabe_ui_tick();
        dateifreigabe_ui_tick();
        spielnetz_tick();
        { extern void update_reste_tick(void); update_reste_tick(); }
        { extern void hardwarebericht_tick(void); hardwarebericht_tick(); }
        { extern void zeitabgleich_tick(void); zeitabgleich_tick(); }
        { extern void ssd_zustand_tick(void); ssd_zustand_tick(); }
        { extern void shell_befehle_tick(void); shell_befehle_tick(); }
        programm_browser_tick(); haenger_marke("programm_browser_tick");
        programm_defrag_tick(); haenger_marke("programm_defrag_tick");
        programm_medienwiedergabe_tick(); haenger_marke("programm_medienwiedergabe_tick");
        { extern void terminal_tick(void); terminal_tick(); haenger_marke("terminal_tick"); }   /* Dez 2026: serielles Terminal */
        programm_videoplayer_tick(); haenger_marke("programm_videoplayer_tick");
        hda_tick(); haenger_marke("hda_tick");
        wh_tick(); haenger_marke("wh_tick");
        touchpad_tick(); haenger_marke("touchpad_tick");
        usb_hid_touchpad_tick(); haenger_marke("usb_hid_touchpad_tick");
        i2c_hid_touchpad_tick(); haenger_marke("i2c_hid_touchpad_tick");
        osk_tick();   /* Bildschirmtastatur: Tastatur-Lage, Tastenwiederholung beim Halten */
        deckel_tick(); haenger_marke("deckel_tick");
        energie_tick(); haenger_marke("energie_tick");
        zusatzgeraete_tick();
        bildschirmzeit_tick();   /* Richtlinie Bildschirmzeit */

        /* Maus */
        ms = mouse_get_state();
        if (ms.updated) {
            if (wm_bildschirm_ist_aus()) wm_bildschirm_aus_setzen(0);   /* Aktivitaet weckt auf, wie auf echten Laptops */
            bildschirmschoner_aktivitaet_melden();
            haenger_marke("Schleifenrest");
            {   /* Schaden auf die betroffenen Fenster eingrenzen (statt pauschal alles neu) */
                int ziel = wm_fenster_bei(ms.x, ms.y);
                wm_ereignis_beginn();
                wm_handle_mouse(ms.x, ms.y, ms.buttons & 0x07, ms.prev_buttons & 0x07);
                int ziel2 = wm_fenster_bei(ms.x, ms.y);
                wm_ereignis_ende(ziel >= 0 ? ziel : ziel2);
            }
            {   /* Seitentasten: nur die Flanke "gerade gedrueckt" */
                uint8_t neu = (uint8_t)(ms.buttons & ~ms.prev_buttons);
                if (neu & MOUSE_BACK)    wm_handle_seitentaste(ms.x, ms.y, -1);
                if (neu & MOUSE_FORWARD) wm_handle_seitentaste(ms.x, ms.y, +1);
            }
            haenger_marke("Mausklick/-bewegung");
            maus_bewegt = 1;
        }
        {   /* Mausrad (eigene Abholung: ein reines Radsignal setzt nicht zwingend "updated") */
            int rad = mouse_wheel_take();
            if (rad) {
                if (wm_bildschirm_ist_aus()) wm_bildschirm_aus_setzen(0);
                bildschirmschoner_aktivitaet_melden();
                wm_handle_wheel(ms.x, ms.y, rad);
            }
        }

        /* Tastatur */
        char c = keyboard_getchar();
        while (c) {
            if (wm_bildschirm_ist_aus()) wm_bildschirm_aus_setzen(0);
            bildschirmschoner_aktivitaet_melden();
            haenger_marke("Schleifenrest");
            wm_ereignis_beginn();
            wm_handle_key(c);
            haenger_marke("Tastendruck");
            wm_mark_dirty_tastendruck();   /* pauschal, aber eingegrenzt: Fokusfenster + Geaendertes (wm.c) */
            wm_ereignis_ende(wm_fokus_fenster());
            c = keyboard_getchar();
        }

        /* Bildschirmschoner hat Vorrang vor dem normalen Neuzeichnen,
         * solange er aktiv ist — siehe bildschirmschoner.h fuer die
         * Begruendung (animiert, zeichnet direkt in den Framebuffer
         * und ruft dabei selbst fb_present() auf). */
        if (bildschirmschoner_tick()) {
            kernel_lock_ganz_freigeben();
            task_yield();
            smp_hlt_als_leerlauf();   /* Schlaf der Hauptschleife zaehlt als Leerlauf, nicht als Arbeit (Ressourcenmonitor) */
            continue;
        }

        /* Uhr in der Taskbar.
         *
         * Frueher: einmal PRO SEKUNDE ein volles wm_mark_dirty() —
         * das loeste (mangels Dirty-Rect-Tracking, siehe wm_update())
         * jedes Mal ein KOMPLETTES Neuzeichnen des gesamten Desktops
         * aus, obwohl die Anzeige (HH:MM, siehe wm_draw_taskbar()) sich
         * so gut wie nie aendert — sie zeigt ja nur die Minute, nicht
         * die Sekunde. Ergebnis: 59 von 60 Neuzeichnungen pro Minute
         * waren komplett unnoetig und sorgten nur fuer ein staendiges,
         * auf Dauer anstrengendes Aufblitzen des ganzen Bildschirms
         * (gemeldet als "extremes Flimmern").
         *
         * Jetzt: nur noch neu zeichnen, wenn sich die ANGEZEIGTE Minute
         * tatsaechlich geaendert hat — die Uhr bleibt exakt so aktuell
         * wie vorher (sie zeigt ja ohnehin nur Minuten), aber der
         * Leerlauf-Bildschirm bleibt fast die ganze Zeit ruhig stehen
         * statt sekuendlich zu flackern. Ein Neuzeichnen alle 100 Ticks
         * (1s) wird trotzdem weiterhin GEPRUEFT (nicht seltener), damit
         * ein echtes Einfrieren — an dem ja genau diese Pruefung selbst
         * haengenbleiben wuerde — weiterhin so schnell wie vorher
         * sichtbar wird (die Uhr springt dann einfach nicht mehr auf
         * die naechste Minute), nur die tatsaechliche BILDSCHIRM-
         * AKTUALISIERUNG passiert jetzt seltener. */
        /* Mit Sekundenanzeige oefter pruefen, damit keine Sekunde ausgelassen wird; neu gezeichnet wird dann nur das Uhrfeld */
        if (now - last_redraw >= (uhr_sekunden_an() ? 10u : 100u) || last_redraw == 0) {
            last_redraw = now;
            struct rtc_time rtc_jetzt;
            rtc_read(&rtc_jetzt);
            if (rtc_jetzt.minutes != letzte_angezeigte_minute) {
                letzte_angezeigte_minute = rtc_jetzt.minutes;
                wm_mark_dirty();
            } else if (uhr_sekunden_an() && rtc_jetzt.seconds != letzte_angezeigte_sekunde) {
                wm_uhr_neu_zeichnen();
            }
            letzte_angezeigte_sekunde = rtc_jetzt.seconds;
        }

        /*
         * Neuzeichnen — aber nur so viel wie noetig.
         *
         * Frueher wurde bei jeder Mausbewegung der ganze Bildschirm
         * neu aufgebaut. Das flimmerte sichtbar, weil zwischen dem
         * Loeschen und dem Neuzeichnen ein leeres Bild stand.
         *
         * Jetzt gilt: Hat sich wirklich etwas geaendert (Fenster,
         * Menue, Tastendruck, Uhr), wird alles neu gezeichnet.
         * Bewegt sich nur der Zeiger, setzt er sich selbst um und
         * stellt dabei den Hintergrund wieder her.
         */
        /* Hat die Notbremse ausgeloest? Einmal Bescheid sagen. */
        static int notbremse_gemeldet = 0;
        if (!notbremse_gemeldet && timer_notbremse_ausgeloest()) {
            notbremse_gemeldet = 1;
            programm_hinweis_open(
                "Multitasking abgeschaltet",
                "Die Verdraengung hat das System angehalten.",
                "Sie wurde selbsttaetig abgeschaltet.",
                "Wieder einschalten: preempt on");
            wm_mark_dirty();
        }

        bildschirmfoto_tick();
        { extern void ausfuehren_tick(void); ausfuehren_tick(); }
        { extern void wintasten_tick(void); wintasten_tick(); }
        wm_knopf_tick();
        wm_menue_takt();
        if (!maus_bewegt) wm_zeiger_auffrischen(ms.x, ms.y);
        int32_t db_x, db_y, db_w, db_h;
        int db_art = wm_take_dirty_bereich(&db_x, &db_y, &db_w, &db_h);
        if (db_art == 2) wg_reg_leeren();
        else if (db_art == 1) wg_reg_bereich_leeren(db_x, db_y, db_w, db_h);
        if (db_art == 2) {
            cursor_hide();                  /* Zeiger vom Bild nehmen */
            haenger_marke("Schleifenrest"); wm_update(); haenger_marke("Neuzeichnen (komplett)");                    /* alles neu aufbauen */
            if (!wm_bildschirm_ist_aus()) cursor_draw(ms.x, ms.y);   /* Zeiger wieder drauf, ausser Bildschirm ist aus (Deckel zu, siehe deckel.c) */
            fb_present();                   /* fertiges Bild in einem Rutsch anzeigen — siehe framebuffer.c */
            haenger_marke("fb_present (komplett)");
        } else if (db_art == 1) {
            /* Nur ein Teil hat sich geaendert (Fenster ziehen, Groesse
             * aendern, Programm zeichnet): nur diesen Ausschnitt neu
             * aufbauen (Schnittbereich, siehe framebuffer.c) und nur die
             * betroffenen Zeilen anzeigen. Der Zeiger wird vor dem
             * Zeichnen vom Bild genommen und danach neu gesetzt; seine
             * alte und neue Zeilen werden ebenfalls angezeigt. */
            int32_t alt_x, alt_y;
            cursor_letzte_pos(&alt_x, &alt_y);
            cursor_hide();
            fb_clip_setzen((uint32_t)db_x, (uint32_t)db_y, (uint32_t)db_w, (uint32_t)db_h);
            haenger_marke("Schleifenrest"); wm_update(); haenger_marke("Neuzeichnen");
            fb_clip_aufheben();
            if (!wm_bildschirm_ist_aus()) cursor_draw(ms.x, ms.y);
            fb_present_area((uint32_t)db_x, (uint32_t)db_y, (uint32_t)db_w, (uint32_t)db_h);
            haenger_marke("fb_present (Teil)");
            int32_t sh = (int32_t)cursor_max_sprite_hoehe();
            int32_t cy0 = (alt_y < ms.y ? alt_y : ms.y) - (int32_t)cursor_max_hotspot();
            int32_t cy1 = (alt_y > ms.y ? alt_y : ms.y) + sh;
            if (cy0 < 0) cy0 = 0;
            if (cy1 > (int32_t)fb_desk_height()) cy1 = (int32_t)fb_desk_height();
            if (cy1 > cy0) fb_present_rect((uint32_t)cy0, (uint32_t)(cy1 - cy0));
        } else if (maus_bewegt || cursor_form_geaendert()) {
            /* Reine Mausbewegung aendert NUR den kleinen Streifen, den
             * der Zeiger an alter und neuer Position ueberdeckt — ein
             * kompletter fb_present() (volle 3-MB-VRAM-Kopie) bei
             * JEDER Mausbewegung war auf echter Hardware der Grund
             * fuer die gemeldete "~3 Sekunden Reaktionszeit" (VRAM-
             * Schreibzugriffe sind dort, anders als in QEMUs Software-
             * Framebuffer, sehr viel langsamer als normaler RAM-
             * Zugriff — siehe framebuffer.c/console.c fuer denselben
             * Befund beim Boot-Log). Nur den betroffenen Zeilenbereich
             * praesentieren, statt jedes Mal den ganzen Bildschirm. */
            int32_t alt_x, alt_y;
            cursor_letzte_pos(&alt_x, &alt_y);
            if (!wm_bildschirm_ist_aus()) cursor_draw(ms.x, ms.y);        /* nur den Zeiger umsetzen */

            int32_t sprite_h = (int32_t)cursor_max_sprite_hoehe();
            int32_t oben = ((alt_y < ms.y) ? alt_y : ms.y) - (int32_t)cursor_max_hotspot();
            int32_t unten = ((alt_y > ms.y) ? alt_y : ms.y) + sprite_h;
            if (oben < 0) oben = 0;
            if ((uint32_t)unten > fb_desk_height()) unten = (int32_t)fb_desk_height();
            if (unten > oben) {
                fb_present_rect((uint32_t)oben, (uint32_t)(unten - oben));
            }
        }

        /*
         * Anderen Tasks Rechenzeit geben.
         *
         * Vier Fehler standen dem im Weg — alle behoben:
         *   1. Der EOI im Timer-Handler kam nach dem Kontext-
         *      wechsel, also nie. (idt.c)
         *   2. setup_kernel_stack() legte die Register verkehrt
         *      herum ab; popfq schaltete dabei die Interrupts aus.
         *      (task.c)
         *   3. TSS.RSP0 wurde nie gesetzt — der erste Interrupt
         *      in Ring 3 legte das System lahm. (gdt.c)
         *   4. Die Leerlauf-Task war eine Sackgasse: nur
         *      "while (1) hlt;" ohne Abgeben. Wer dorthin
         *      wechselte, kam nie zurueck. (task.c)
         */
        kernel_lock_ganz_freigeben();   /* andere Tasks/Kerne duerfen jetzt in den Kernel */
        task_yield();
        kernel_lock();
        /* Hat ein Benutzerprogramm waehrend task_yield() gezeichnet?
         * Dann den beschriebenen Streifen jetzt auf den Bildschirm
         * bringen (Zeiger zuerst wieder obenauf) — siehe
         * syscall_gui.c, gui_zeichnen_offen(). */
        {
            uint32_t gy, gh;
            if (gui_zeichnen_offen(&gy, &gh)) {
                if (!wm_bildschirm_ist_aus()) cursor_draw(ms.x, ms.y);
                fb_present_rect(gy, gh);
            }
        }

        kernel_lock_ganz_freigeben();   /* nicht schlafend die Sperre halten */
        smp_hlt_als_leerlauf();         /* Schlaf der Hauptschleife zaehlt als Leerlauf, nicht als Arbeit (Ressourcenmonitor) */
    }
}
