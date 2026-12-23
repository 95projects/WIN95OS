/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
#ifndef BOOT_INFO_H
#define BOOT_INFO_H

#include <stdint.h>

/*
 * BootInfo — Datenstruktur die der UEFI-Bootloader füllt
 * und an den Kernel übergibt.
 *
 * Enthält alles was der Kernel braucht:
 * - Framebuffer-Infos (Adresse, Auflösung, Pitch)
 * - Memory Map (welcher Speicher ist frei/belegt)
 */

#define BOOT_MAGIC 0x57393545  /* "W95E" */

#define MAX_VIDEO_MODES 32
#define MAX_MONITORS    8      /* mehr Bildschirme als dieser Wert werden ignoriert */
#define MAX_MEMORY_MAP_ENTRIES 256

/* EFI Memory Types (vereinfacht) */
#define EFI_CONVENTIONAL_MEMORY   7
#define EFI_BOOT_SERVICES_CODE    3
#define EFI_BOOT_SERVICES_DATA    4
#define EFI_LOADER_CODE           1
#define EFI_LOADER_DATA           2

struct memory_map_entry {
    uint64_t physical_start;
    uint64_t num_pages;        /* Seiten à 4096 Bytes */
    uint32_t type;             /* EFI Memory Type */
    uint32_t padding;
};

struct framebuffer_info {
    uint64_t base_addr;        /* Physische Adresse des Framebuffers */
    uint32_t width;            /* Pixel horizontal */
    uint32_t height;           /* Pixel vertikal */
    uint32_t pitch;            /* Bytes pro Zeile (kann > width*4 sein!) */
    uint32_t bpp;              /* Bits per Pixel (normalerweise 32) */
    /* Pixel-Format: BGRA (Blue, Green, Red, Reserved) — UEFI Standard */
};

struct boot_info {
    uint32_t magic;            /* Muss BOOT_MAGIC sein */
    uint32_t memory_map_count;
    struct framebuffer_info fb;
    struct memory_map_entry memory_map[MAX_MEMORY_MAP_ENTRIES];
    uint64_t kernel_phys_base; /* Wo der Kernel physisch liegt */
    uint64_t kernel_virt_base; /* 0xFFFFFFFF80000000 */
    uint64_t kernel_size;      /* Kernel-Größe in Bytes */
    /* ── Ab hier neue Felder IMMER anhängen, nie einfügen! ──
     * Sonst verschieben sich die Offsets aller folgenden Felder
     * und Bootloader und Kernel reden aneinander vorbei. */
    uint64_t acpi_rsdp;        /* Adresse der ACPI RSDP (0 = nicht gefunden).
                                * Muss VOR ExitBootServices geholt werden! */

    /* ── Phase 8c: verfügbare Bildschirmauflösungen ──
     * Der Bootloader fragt UEFI GOP nach allen Modi, die die
     * Grafikkarte beherrscht, und reicht sie durch. Ein Wechsel
     * ist nur VOR ExitBootServices möglich — die Systemsteuerung
     * speichert die Wahl deshalb in eine Datei, der Bootloader
     * liest sie beim nächsten Start. */
    uint32_t video_mode_count;
    uint32_t video_mode_active;      /* Index in der Liste unten */
    struct video_mode {
        uint32_t width;
        uint32_t height;
        uint32_t gop_index;          /* Modusnummer für UEFI */
    } video_modes[MAX_VIDEO_MODES];

    /* Byte-Reihenfolge des Framebuffers.
     * 0 = BGR: Byte0=Blau, Byte1=Gruen, Byte2=Rot.
     *     Ein uint32 gelesen ergibt dann 0x00RRGGBB — die
     *     COLOR_*-Konstanten passen direkt, ohne Umsortierung.
     * 1 = RGB: Byte0=Rot. Dann muessen R und B getauscht werden. */
    uint32_t fb_pixel_format;

    /* Bootmanager-Schritt 5: 0 = normal, 1 = Abgesicherter Modus,
     * 2 = Offline-Modus. Siehe boot/bootx64.c:lies_bootmodus_marker()
     * sowie BOOTMANAGER_STATUS.md. */
    uint32_t boot_modus;

    /* Boot-Medium (ECHTER BEFUND auf Hardware, 01.10.): der Kernel
     * wusste bisher NICHT, von welchem Datentraeger er gestartet
     * wurde, und nahm als C: stur das erste ATA/AHCI/NVMe-Laufwerk --
     * auf einem PC mit interner NVMe und USB-Stick als Bootmedium war
     * C: damit die NVMe, nie der Stick. Der Bootloader reicht deshalb
     * die eindeutige GPT-Partitions-GUID (aus dem UEFI-Geraetepfad,
     * HD()-Knoten) der Partition durch, aus der er selbst geladen
     * wurde; der Kernel sucht sie auf allen Laufwerken. */
    uint32_t boot_part_guid_gueltig;   /* 1 = die zwei Felder darunter sind gesetzt */
    uint64_t boot_part_start_lba;      /* Start-LBA laut UEFI-Geraetepfad */
    uint8_t  boot_part_guid[16];       /* GPT-Partition-GUID, On-Disk-Byte-Reihenfolge */

    /* Bus, ueber den das Bootmedium haengt (aus dem UEFI-Geraetepfad):
     * 0 = unbekannt, 1 = USB, 2 = NVMe, 3 = SATA/ATA. Noetig, weil die
     * Partitions-GUID allein NICHT eindeutig ist, sobald z.B. auf einer
     * internen Platte eine aeltere Kopie desselben Images liegt (gleiche
     * GUID) -- der Kernel bevorzugt dann das Laufwerk mit passendem Bus. */
    uint32_t boot_bus_typ;

    /* RAM-Abbild des Startmediums (Live-Stick): der Bootloader liest die
     * Boot-Partition VOR ExitBootServices ueber UEFI (BlockIO) komplett in
     * den Speicher (unter 4 GB, EfiLoaderData). Der Kernel nimmt sie als
     * C:, wenn er den Stick mit seinen eigenen USB-Treibern nicht findet
     * (ECHTER BEFUND 01.10.: auf der Hardware sieht der Kernel den Stick
     * nicht). 0 = kein Abbild. Das Abbild BEGINNT mit dem FAT32-Bootsektor
     * der Partition (also "Superfloppy", Start-LBA 0). */
    uint64_t ramdisk_phys;
    uint64_t ramdisk_bytes;

    /* Erweiterter Start (Bootmanager, einmalig fuer diesen Start): Bitmaske
     * aus BF_* unten. Siehe boot/bootx64.c:lies_bootmodus_marker(). */
    uint32_t boot_flags;

    /* Installationsart "EFI + exFAT" (Nov 2026): boot_part_guid ist dann die exFAT-Partition mit KERNEL.BIN
     * (wird C:), die EFI-Systempartition mit den Startdateien steht hier (wird D:). 0 = normale Installation. */
    uint32_t esp_part_guid_gueltig;
    uint8_t  esp_part_guid[16];

    /* Mehrere Bildschirme (Dez 2026): jedes angeschlossene Anzeigegeraet, das die Firmware als EIGENEN
     * UEFI-Framebuffer (GOP) meldet. Ohne GPU-Treiber gibt es nur, was die Firmware schon eingeschaltet hat;
     * Ein-/Ausstecken oder Aufloesungswechsel nach dem Start sind nicht moeglich. Eintrag 0 ist der
     * Hauptbildschirm (identisch mit fb oben); monitor_count = 0 bei aelteren Bootloadern (dann gilt nur fb). */
    uint32_t monitor_count;
    struct monitor_info {
        uint64_t base_addr;        /* physische Adresse des Framebuffers */
        uint32_t width;
        uint32_t height;
        uint32_t pitch;            /* Bytes pro Zeile */
        uint32_t pixel_format;     /* 0 = BGR, 1 = RGB (wie fb_pixel_format) */
    } monitors[MAX_MONITORS];
};

#define BF_USB_AUS             (1u << 0)   /* USB-Treiber gar nicht starten */
#define BF_USB_ERZWINGEN       (1u << 1)   /* USB starten, auch bei bestaetigter PS/2-Maus */
#define BF_NUR_SHELL           (1u << 2)   /* nur Eingabeaufforderung (maximiert) */
#define BF_STARTPROTOKOLL      (1u << 3)   /* C:\BOOTLOG.TXT schreiben */
#define BF_NIEDRIGE_AUFLOESUNG (1u << 4)   /* 800x600 bzw. 640x480 */
#define BF_SCHRITTWEISE        (1u << 5)   /* Treibergruppen einzeln bestaetigen */
#define BF_OHNE_AUDIO          (1u << 6)   /* Audio-Treiber ueberspringen */
#define BF_EIN_KERN            (1u << 7)   /* SMP aus */
#define BF_VIA_BOOTMGR         (1u << 8)   /* Start ueber den Bootmanager (Marker vorhanden) */
#define BF_AUS_SICHERUNG       (1u << 9)   /* Kernel aus \\WIN95OS\\SICHERUNG (letzte funktionierende Version) */

#endif /* BOOT_INFO_H */
