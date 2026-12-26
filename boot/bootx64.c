/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
/*
 * Win95OS UEFI Bootloader
 *
 * 1. GOP Framebuffer einrichten
 * 2. Kernel-Binary laden (AllocateAnyPages)
 * 3. Page Tables bauen:
 *    - Identity Map: erste 4 GB (phys = virt) für Hardware/Framebuffer
 *    - Kernel Map: 0xFFFFFFFF80000000 → physische Kernel-Adresse
 * 4. CR3 setzen, ExitBootServices, Kernel anspringen
 */

#include <efi.h>
#include <efilib.h>
#include "sicherung_efi.h"
#include "pruefsumme.h"
#include "pruefsumme_efi.h"
#include "exfat_efi.h"

#define BOOT_MAGIC 0x57393545
#define MAX_MEMORY_MAP_ENTRIES 256

/* Kernel wird an diese virtuelle Adresse gemappt */
#define MAX_VIDEO_MODES 32
#define MAX_MONITORS    8
#define KERNEL_VIRT_BASE 0xFFFFFFFF80000000ULL

/* Page Table Flags */
#define PT_PRESENT  (1ULL << 0)
#define PT_WRITABLE (1ULL << 1)
#define PT_HUGE     (1ULL << 7)   /* 2 MB Page */

struct memory_map_entry {
    UINT64 physical_start;
    UINT64 num_pages;
    UINT32 type;
    UINT32 padding;
};

struct framebuffer_info {
    UINT64 base_addr;
    UINT32 width;
    UINT32 height;
    UINT32 pitch;
    UINT32 bpp;
};

struct boot_info {
    UINT32 magic;
    UINT32 memory_map_count;
    struct framebuffer_info fb;
    struct memory_map_entry memory_map[MAX_MEMORY_MAP_ENTRIES];
    UINT64 kernel_phys_base;   /* Wo der Kernel physisch liegt */
    UINT64 kernel_virt_base;   /* 0xFFFFFFFF80000000 */
    UINT64 kernel_size;        /* Kernel-Größe in Bytes */
    /* MUSS mit include/boot_info.h uebereinstimmen — neue Felder
     * immer ANHAENGEN, nie dazwischen einfuegen! */
    UINT64 acpi_rsdp;          /* ACPI RSDP-Adresse (0 = nicht gefunden) */

    /* Phase 8c: verfuegbare Aufloesungen */
    UINT32 video_mode_count;
    UINT32 video_mode_active;
    struct {
        UINT32 width;
        UINT32 height;
        UINT32 gop_index;
    } video_modes[MAX_VIDEO_MODES];
    UINT32 fb_pixel_format;    /* 0 = BGR, 1 = RGB */

    /* Bootmanager-Schritt 5: 0 = normal, 1 = Abgesicherter Modus,
     * 2 = Offline-Modus. Siehe lies_bootmodus_marker() unten sowie
     * BOOTMANAGER_STATUS.md. */
    UINT32 boot_modus;

    /* Boot-Medium — siehe include/boot_info.h */
    UINT32 boot_part_guid_gueltig;
    UINT64 boot_part_start_lba;
    UINT8  boot_part_guid[16];
    UINT32 boot_bus_typ;       /* 0 unbekannt, 1 USB, 2 NVMe, 3 SATA/ATA */
    UINT64 ramdisk_phys;       /* RAM-Abbild der Boot-Partition, siehe include/boot_info.h */
    UINT64 ramdisk_bytes;
    UINT32 boot_flags;         /* Erweiterter Start, siehe include/boot_info.h (BF_*) */
    UINT32 esp_part_guid_gueltig;   /* "EFI + exFAT", siehe include/boot_info.h */
    UINT8  esp_part_guid[16];
    /* Mehrere Bildschirme — siehe include/boot_info.h */
    UINT32 monitor_count;
    struct monitor_info {
        UINT64 base_addr;
        UINT32 width;
        UINT32 height;
        UINT32 pitch;
        UINT32 pixel_format;
    } monitors[MAX_MONITORS];
};

#define BF_USB_AUS             (1u << 0)
#define BF_USB_ERZWINGEN       (1u << 1)
#define BF_NUR_SHELL           (1u << 2)
#define BF_STARTPROTOKOLL      (1u << 3)
#define BF_NIEDRIGE_AUFLOESUNG (1u << 4)
#define BF_SCHRITTWEISE        (1u << 5)
#define BF_OHNE_AUDIO          (1u << 6)
#define BF_EIN_KERN            (1u << 7)
#define BF_VIA_BOOTMGR         (1u << 8)   /* Start ueber den Bootmanager (Marker vorhanden) */
/* Der Bootmanager startet einen gesicherten Loader nur, wenn er die Sicherungsordner kennt. */
__attribute__((used)) static const char loader_marke[] = "W95SICHERUNG2";
#define BF_AUS_SICHERUNG       (1u << 9)   /* Kernel stammt aus \WIN95OS\SICHERUNG (letzte funktionierende Version) */

static struct boot_info* binfo;
typedef void (*kernel_entry_t)(struct boot_info*);

/* ═══════════════════════════════════════════
 * GOP
 * ═══════════════════════════════════════════ */

/*
 * Gewuenschte Aufloesung aus EFI\WIN95OS\ANZEIGE.CFG lesen.
 *
 * Format: eine Zeile, z.B. "1920x1080". Fehlt die Datei, wird
 * die beste verfuegbare Aufloesung gewaehlt.
 *
 * Warum eine Datei? Ein Moduswechsel geht nur VOR
 * ExitBootServices. Die Systemsteuerung kann die Aufloesung
 * also nicht direkt umstellen — sie schreibt den Wunsch hierher,
 * und beim naechsten Start wird er umgesetzt.
 */
extern EFI_HANDLE LibImageHandle;   /* gnu-efi: von InitializeLib() gesetzt */
static void lies_anzeige_cfg(UINT32* wunsch_w, UINT32* wunsch_h) {
    *wunsch_w = 0;
    *wunsch_h = 0;

    EFI_SIMPLE_FILE_SYSTEM_PROTOCOL* fs;
    EFI_FILE* root;
    EFI_FILE* datei;
    EFI_GUID fs_guid = EFI_SIMPLE_FILE_SYSTEM_PROTOCOL_GUID;

    /* Das Dateisystem, von dem DIESER Loader gestartet wurde (dort schreibt das System ANZEIGE.CFG hin).
     * Frueher: LocateProtocol = irgendein (erstes) Dateisystem im PC -- auf Rechnern mit mehreren Platten/Stick
     * war das oft ein anderes Laufwerk, der Aufloesungswunsch wurde nie gefunden. */
    EFI_LOADED_IMAGE* li = NULL;
    EFI_GUID lip_guid = EFI_LOADED_IMAGE_PROTOCOL_GUID;
    EFI_STATUS status = uefi_call_wrapper(BS->HandleProtocol, 3, LibImageHandle, &lip_guid, (void**)&li);
    if (!EFI_ERROR(status) && li && li->DeviceHandle)
        status = uefi_call_wrapper(BS->HandleProtocol, 3, li->DeviceHandle, &fs_guid, (void**)&fs);
    else
        status = uefi_call_wrapper(BS->LocateProtocol, 3, &fs_guid, NULL, (void**)&fs);
    if (EFI_ERROR(status)) return;

    status = uefi_call_wrapper(fs->OpenVolume, 2, fs, &root);
    if (EFI_ERROR(status)) return;

    status = uefi_call_wrapper(root->Open, 5, root, &datei,
                               L"\\EFI\\WIN95OS\\ANZEIGE.CFG",
                               EFI_FILE_MODE_READ, 0);
    if (EFI_ERROR(status)) {
        uefi_call_wrapper(root->Close, 1, root);
        return;
    }

    CHAR8 puffer[32];
    UINTN groesse = sizeof(puffer) - 1;
    status = uefi_call_wrapper(datei->Read, 3, datei, &groesse, puffer);
    uefi_call_wrapper(datei->Close, 1, datei);
    uefi_call_wrapper(root->Close, 1, root);

    if (EFI_ERROR(status) || groesse == 0) return;
    puffer[groesse] = 0;

    /* "1920x1080" zerlegen */
    UINT32 w = 0, h = 0;
    UINTN i = 0;
    while (i < groesse && puffer[i] >= '0' && puffer[i] <= '9') {
        w = w * 10 + (puffer[i] - '0');
        i++;
    }
    if (i < groesse && (puffer[i] == 'x' || puffer[i] == 'X')) {
        i++;
        while (i < groesse && puffer[i] >= '0' && puffer[i] <= '9') {
            h = h * 10 + (puffer[i] - '0');
            i++;
        }
    }

    if (w >= 640 && h >= 480) {
        *wunsch_w = w;
        *wunsch_h = h;
    }
}

static EFI_STATUS setup_gop(void) {
    EFI_GUID gop_guid = EFI_GRAPHICS_OUTPUT_PROTOCOL_GUID;
    EFI_GRAPHICS_OUTPUT_PROTOCOL* gop;
    EFI_STATUS status;

    status = uefi_call_wrapper(BS->LocateProtocol, 3,
                               &gop_guid, NULL, (void**)&gop);
    if (EFI_ERROR(status)) return status;

    UINT32 wunsch_w, wunsch_h;
    lies_anzeige_cfg(&wunsch_w, &wunsch_h);
    int niedrig = (binfo->boot_flags & BF_NIEDRIGE_AUFLOESUNG) != 0;
    if (niedrig) {   /* Erweiterter Start: gespeicherten Wunsch einmalig ignorieren */
        wunsch_w = 0; wunsch_h = 0;
        Print(L"Erweiterter Start: niedrige Aufloesung\n");
    }

    if (wunsch_w) {
        Print(L"Anzeige-Wunsch: %dx%d\n", wunsch_w, wunsch_h);
    }

    UINT32 best_mode  = gop->Mode->Mode;
    UINT32 best_flaeche = 0;
    UINT32 treffer    = 0;

    binfo->video_mode_count  = 0;
    binfo->video_mode_active = 0;

    /* Alle Modi durchgehen: brauchbare in die Liste, besten merken */
    for (UINT32 i = 0; i < gop->Mode->MaxMode; i++) {
        EFI_GRAPHICS_OUTPUT_MODE_INFORMATION* info;
        UINTN info_size;
        status = uefi_call_wrapper(gop->QueryMode, 4, gop, i,
                                   &info_size, &info);
        if (EFI_ERROR(status)) continue;

        /* Nur 32-Bit-Formate — der Kernel zeichnet nur solche */
        if (info->PixelFormat != PixelBlueGreenRedReserved8BitPerColor &&
            info->PixelFormat != PixelRedGreenBlueReserved8BitPerColor) {
            continue;
        }

        UINT32 w = info->HorizontalResolution;
        UINT32 h = info->VerticalResolution;

        if (w < 640 || h < 480) continue;      /* zu klein fuer den Desktop */

        /* In die Liste fuer die Systemsteuerung */
        if (binfo->video_mode_count < MAX_VIDEO_MODES) {
            UINT32 k = binfo->video_mode_count;
            binfo->video_modes[k].width     = w;
            binfo->video_modes[k].height    = h;
            binfo->video_modes[k].gop_index = i;
            binfo->video_mode_count++;
        }

        /* Gewuenschte Aufloesung? Dann nehmen wir genau die. */
        if (wunsch_w && w == wunsch_w && h == wunsch_h) {
            best_mode = i;
            treffer = 1;
            binfo->video_mode_active = binfo->video_mode_count - 1;
        }

        /* Ohne Wunsch: 1024x768 bevorzugen.
         *
         * Nicht die groesste! Ein Fenster groesser als der
         * Bildschirm ist unbrauchbar, und alles wird per CPU
         * gezeichnet — 1920x1200 sind viermal so viele Pixel
         * wie 1024x768. Wer mehr will, stellt es mit "mode" ein. */
        if (!treffer) {
            UINT32 punkte = 0;

            if (niedrig && w == 800 && h == 600)       punkte = 5000;
            else if (niedrig && w == 640 && h == 480)  punkte = 4000;
            else if (w == 1024 && h == 768)      punkte = 1000;   /* ideal */
            else if (w == 800  && h == 600) punkte = 900;
            else if (w == 1280 && h == 1024) punkte = 800;
            else if (w == 1280 && h == 720)  punkte = 800;
            else if (w <= 1280 && h <= 1024) punkte = 700;
            else if (w == 640  && h == 480)  punkte = 600;
            else                             punkte = 100;   /* Notnagel */

            if (punkte > best_flaeche) {
                best_flaeche = punkte;
                best_mode = i;
                binfo->video_mode_active = binfo->video_mode_count - 1;
            }
        }
    }

    if (wunsch_w && !treffer) {
        Print(L"  Nicht verfuegbar - nehme beste Aufloesung\n");
    }

    uefi_call_wrapper(gop->SetMode, 2, gop, best_mode);

    binfo->fb.base_addr = gop->Mode->FrameBufferBase;
    binfo->fb.width     = gop->Mode->Info->HorizontalResolution;
    binfo->fb.height    = gop->Mode->Info->VerticalResolution;
    binfo->fb.pitch     = gop->Mode->Info->PixelsPerScanLine * 4;
    binfo->fb.bpp       = 32;

    /* Pixelformat melden — damit sich die Farbfrage klaeren laesst.
     * BGR: niedrigstes Byte ist Blau.  RGB: niedrigstes Byte ist Rot. */
    switch (gop->Mode->Info->PixelFormat) {
        case PixelRedGreenBlueReserved8BitPerColor:
            binfo->fb_pixel_format = 1;
            Print(L"Pixelformat: RGB (Byte0 = Rot) - Tausch noetig\n");
            break;
        case PixelBlueGreenRedReserved8BitPerColor:
            binfo->fb_pixel_format = 0;
            Print(L"Pixelformat: BGR (Byte0 = Blau) - kein Tausch\n");
            break;
        default:
            binfo->fb_pixel_format = 0;
            Print(L"Pixelformat: unbekannt (%d), nehme BGR\n",
                  gop->Mode->Info->PixelFormat);
            break;
    }

    Print(L"GOP: %dx%d, FB @ 0x%lx (%d Modi verfuegbar)\n",
          binfo->fb.width, binfo->fb.height, binfo->fb.base_addr,
          binfo->video_mode_count);

    return EFI_SUCCESS;
}

/* ═══════════════════════════════════════════
 * Mehrere Bildschirme (Dez 2026)
 *
 * Jedes Anzeigegeraet, dem die Firmware einen EIGENEN Framebuffer gegeben hat, hat ein eigenes
 * GraphicsOutput-Handle. Nicht dazu gehoert das Sammel-Handle der Konsole ("ConSplitter"):
 * es bildet nur ueber Blt auf die echten ab (Format "BltOnly" bzw. Adresse 0) oder wiederholt bei
 * nur einem Geraet dessen Adresse -- beides wird uebersprungen. Ohne GPU-Treiber gibt es nur das,
 * was die Firmware schon eingeschaltet hat (z.B. iGPU + Grafikkarte, wenn im BIOS beide aktiv sind;
 * ein zweiter Anschluss derselben Karte erscheint meist NICHT als eigenes Handle).
 * ═══════════════════════════════════════════ */
static UINT32 bester_modus_fuer(EFI_GRAPHICS_OUTPUT_PROTOCOL* gop, int niedrig) {
    UINT32 best = gop->Mode->Mode, beste_punkte = 0;
    for (UINT32 i = 0; i < gop->Mode->MaxMode; i++) {
        EFI_GRAPHICS_OUTPUT_MODE_INFORMATION* info; UINTN is;
        if (EFI_ERROR(uefi_call_wrapper(gop->QueryMode, 4, gop, i, &is, &info))) continue;
        if (info->PixelFormat != PixelBlueGreenRedReserved8BitPerColor &&
            info->PixelFormat != PixelRedGreenBlueReserved8BitPerColor) continue;
        UINT32 w = info->HorizontalResolution, h = info->VerticalResolution, punkte;
        if (w < 640 || h < 480) continue;
        /* gleiche Wertung wie beim Hauptbildschirm (setup_gop): 1024x768 bevorzugt */
        if (niedrig && w == 800 && h == 600)       punkte = 5000;
        else if (niedrig && w == 640 && h == 480)  punkte = 4000;
        else if (w == 1024 && h == 768)            punkte = 1000;
        else if (w == 800  && h == 600)            punkte = 900;
        else if (w == 1280 && h == 1024)           punkte = 800;
        else if (w == 1280 && h == 720)            punkte = 800;
        else if (w <= 1280 && h <= 1024)           punkte = 700;
        else if (w == 640  && h == 480)            punkte = 600;
        else                                       punkte = 100;
        if (punkte > beste_punkte) { beste_punkte = punkte; best = i; }
    }
    return best;
}

static void setup_weitere_gops(void) {
    EFI_GUID gg = EFI_GRAPHICS_OUTPUT_PROTOCOL_GUID;
    UINTN n = 0; EFI_HANDLE* h = 0;
    int niedrig = (binfo->boot_flags & BF_NIEDRIGE_AUFLOESUNG) != 0;

    /* Eintrag 0 = Hauptbildschirm (so, wie setup_gop ihn schon eingestellt hat) */
    binfo->monitors[0].base_addr    = binfo->fb.base_addr;
    binfo->monitors[0].width        = binfo->fb.width;
    binfo->monitors[0].height       = binfo->fb.height;
    binfo->monitors[0].pitch        = binfo->fb.pitch;
    binfo->monitors[0].pixel_format = binfo->fb_pixel_format;
    binfo->monitor_count = 1;

    if (EFI_ERROR(uefi_call_wrapper(BS->LocateHandleBuffer, 5, ByProtocol, &gg, NULL, &n, &h)) || !h) return;
    for (UINTN i = 0; i < n && binfo->monitor_count < MAX_MONITORS; i++) {
        EFI_GRAPHICS_OUTPUT_PROTOCOL* gop;
        if (EFI_ERROR(uefi_call_wrapper(BS->HandleProtocol, 3, h[i], &gg, (void**)&gop)) || !gop || !gop->Mode || !gop->Mode->Info) continue;
        if (gop->Mode->Info->PixelFormat == PixelBltOnly || gop->Mode->FrameBufferBase == 0 || gop->Mode->FrameBufferSize == 0) continue;

        int doppelt = 0;
        for (UINT32 k = 0; k < binfo->monitor_count; k++)
            if (binfo->monitors[k].base_addr == gop->Mode->FrameBufferBase) doppelt = 1;
        if (doppelt) continue;

        UINT32 modus = bester_modus_fuer(gop, niedrig);
        if (modus != gop->Mode->Mode) uefi_call_wrapper(gop->SetMode, 2, gop, modus);
        EFI_GRAPHICS_OUTPUT_MODE_INFORMATION* info = gop->Mode->Info;
        if (info->PixelFormat != PixelBlueGreenRedReserved8BitPerColor &&
            info->PixelFormat != PixelRedGreenBlueReserved8BitPerColor) continue;   /* nur 32 Bit pro Pixel */
        if (info->HorizontalResolution < 640 || info->VerticalResolution < 480) continue;

        struct monitor_info* m = &binfo->monitors[binfo->monitor_count];
        m->base_addr    = gop->Mode->FrameBufferBase;
        m->width        = info->HorizontalResolution;
        m->height       = info->VerticalResolution;
        m->pitch        = info->PixelsPerScanLine * 4;
        m->pixel_format = (info->PixelFormat == PixelRedGreenBlueReserved8BitPerColor) ? 1 : 0;
        Print(L"Bildschirm %d: %dx%d, FB @ 0x%lx\n", (int)binfo->monitor_count + 1, (int)m->width, (int)m->height, m->base_addr);
        binfo->monitor_count++;
    }
    uefi_call_wrapper(BS->FreePool, 1, h);
}

/* ═══════════════════════════════════════════
 * Pruefsumme (boot/pruefsumme.h): kleine Hilfen fuer die .SUM-Begleitdatei
 * ═══════════════════════════════════════════ */


/* Liest bis zu max Bytes (die .SUM ist nur eine Zeile). 1 = Datei existiert. */
static int ps_datei_lesen(EFI_FILE* root, const CHAR16* pfad, UINT8* puf, UINTN max, UINTN* n) {
    EFI_FILE* f;
    *n = 0;
    if (EFI_ERROR(uefi_call_wrapper(root->Open, 5, root, &f, (CHAR16*)pfad, EFI_FILE_MODE_READ, 0))) return 0;
    UINTN len = max;
    if (!EFI_ERROR(uefi_call_wrapper(f->Read, 3, f, &len, (void*)puf))) *n = len;
    uefi_call_wrapper(f->Close, 1, f);
    return 1;
}

/* Summe neu schreiben (Taste A im Dialog). 1 = ok. */
static int ps_summe_schreiben(EFI_FILE* root, const CHAR16* pfad, const struct ps_summe* s) {
    EFI_FILE* f;
    char zeile[64];
    UINTN n = (UINTN)ps_format(s, zeile);
    EFI_STATUS st = uefi_call_wrapper(root->Open, 5, root, &f, (CHAR16*)pfad,
                                      EFI_FILE_MODE_READ | EFI_FILE_MODE_WRITE | EFI_FILE_MODE_CREATE, 0);
    if (EFI_ERROR(st)) return 0;
    /* alte (evtl. laengere) Datei auf Laenge 0: Position 0 + SetInfo waere umstaendlich,
     * die Zeile hat immer dieselbe Form; Rest einer laengeren alten Datei ueberschreibt
     * ps_parse() nicht, weil nur die erste Zeile gelesen wird. */
    UINTN len = n;
    st = uefi_call_wrapper(f->Write, 3, f, &len, (void*)zeile);
    uefi_call_wrapper(f->Flush, 1, f);
    uefi_call_wrapper(f->Close, 1, f);
    return !EFI_ERROR(st) && len == n;
}


/* Bootmanager (BOOTMGR.EFI) gegen BOOTMGR.SUM pruefen -- gleicher Dialog wie beim Kernel.
 * Der Loader laeuft NACH dem Bootmanager; die Pruefung faengt also Schaeden, die den
 * Bootmanager nicht am Starten hindern (z.B. ein halb geschriebenes Update, ein Bitfehler
 * oder ein Hex-Edit). Ist der Bootmanager so beschaedigt, dass er gar nicht startet, kommt
 * diese Pruefung nie zum Zug. Fehlt BOOTMGR.EFI oder die Summe: kein Urteil, keine Meldung.
 * Rueckgabe 1 = weiter, 0 = Nutzer hat abgebrochen. Eine falsche Summe blockiert nie von selbst. */
static int bootmgr_summe_pruefen(EFI_FILE* root) {
    static const CHAR16* mgr_pfade[2] = { L"\\EFI\\WIN95OS\\BOOTMGR.EFI", L"\\EFI\\BOOT\\BOOTMGR.EFI" };
    static const CHAR16* sum_pfade[2] = { L"\\EFI\\WIN95OS\\BOOTMGR.SUM", L"\\EFI\\BOOT\\BOOTMGR.SUM" };
    for (int w = 0; w < 2; w++) {
        EFI_FILE* f;
        if (EFI_ERROR(uefi_call_wrapper(root->Open, 5, root, &f, (CHAR16*)mgr_pfade[w], EFI_FILE_MODE_READ, 0))) continue;
        UINT8 sumtext[96]; UINTN sumlen = 0;
        int hat_sum = ps_datei_lesen(root, sum_pfade[w], sumtext, sizeof(sumtext), &sumlen);
        if (!hat_sum) { uefi_call_wrapper(f->Close, 1, f); return 1; }
        EFI_FILE_INFO* fi; UINTN fis = sizeof(EFI_FILE_INFO) + 256; EFI_GUID fig = EFI_FILE_INFO_ID;
        if (EFI_ERROR(uefi_call_wrapper(BS->AllocatePool, 3, EfiLoaderData, fis, (void**)&fi))) { uefi_call_wrapper(f->Close, 1, f); return 1; }
        if (EFI_ERROR(uefi_call_wrapper(f->GetInfo, 4, f, &fig, &fis, fi))) { uefi_call_wrapper(f->Close, 1, f); return 1; }
        UINTN n = fi->FileSize;
        UINT8* d;
        if (EFI_ERROR(uefi_call_wrapper(BS->AllocatePool, 3, EfiLoaderData, n ? n : 1, (void**)&d))) { uefi_call_wrapper(f->Close, 1, f); return 1; }
        UINTN gel = n;
        EFI_STATUS st = uefi_call_wrapper(f->Read, 3, f, &gel, (void*)d);
        uefi_call_wrapper(f->Close, 1, f);
        if (EFI_ERROR(st)) return 1;
        struct ps_summe soll = {0, 0}, ist = {0, 0};
        int erg = ps_pruefen(d, (unsigned long long)gel, (const char*)sumtext, sumlen, &soll, &ist);
        int unlesbar = (erg == PS_FEHLT);
        if (erg == PS_FALSCH || unlesbar) {
            int dlg = psd_zeigen(mgr_pfade[w], sum_pfade[w], !unlesbar, &soll, &ist, 0, 1);
            if (dlg == PSD_ABBRECHEN) return 0;
            psd_leeren();
            if (dlg == PSD_AKTUALISIEREN) {
                if (ps_summe_schreiben(root, sum_pfade[w], &ist)) Print(L"Pruefsumme erneuert (%s).\n", sum_pfade[w]);
                else Print(L"WARNUNG: Pruefsumme konnte nicht geschrieben werden (Datentraeger schreibgeschuetzt?).\n");
            }
            Print(L"Start trotz Pruefsummen-Warnung (Entscheidung des Nutzers).\n");
        }
        return 1;
    }
    return 1;
}

/* ═══════════════════════════════════════════
 * Kernel laden (einfach, Flat Binary)
 * ═══════════════════════════════════════════ */

static EFI_PHYSICAL_ADDRESS kernel_phys;
static UINTN kernel_size;
static UINTN kernel_pages;

static int exf_genutzt;           /* KERNEL.BIN kam von der exFAT-Partition */
static UINT64 exf_start;
static UINT8 exf_guid[16];

static EFI_STATUS load_kernel(EFI_HANDLE image_handle) {
    EFI_STATUS status;
    EFI_LOADED_IMAGE* loaded_image;
    EFI_SIMPLE_FILE_SYSTEM_PROTOCOL* fs;
    EFI_FILE* root;
    EFI_FILE* kernel_file;
    EFI_GUID lip_guid = EFI_LOADED_IMAGE_PROTOCOL_GUID;
    EFI_GUID fs_guid = EFI_SIMPLE_FILE_SYSTEM_PROTOCOL_GUID;

neu_laden:   /* Sprungziel: Taste B im Pruefsummen-Dialog (Sicherung statt \kernel.bin) */
    status = uefi_call_wrapper(BS->HandleProtocol, 3,
                               image_handle, &lip_guid, (void**)&loaded_image);
    if (EFI_ERROR(status)) return status;
    status = uefi_call_wrapper(BS->HandleProtocol, 3,
                               loaded_image->DeviceHandle, &fs_guid, (void**)&fs);
    if (EFI_ERROR(status)) return status;
    status = uefi_call_wrapper(fs->OpenVolume, 2, fs, &root);
    if (EFI_ERROR(status)) return status;
    /* Installationsart "EFI + exFAT": auf der EFI-Partition liegt kein \kernel.bin - dann die exFAT-Partition
     * desselben Datentraegers nehmen (boot/exfat_efi.h, nur lesend). */
    {
        EFI_FILE* probe;
        if (EFI_ERROR(uefi_call_wrapper(root->Open, 5, root, &probe, L"\\kernel.bin", EFI_FILE_MODE_READ, 0))) {
            EFI_FILE* xr = 0; UINT8 g[16]; UINT64 st = 0;
            if (exf_systempartition(loaded_image->DeviceHandle, &xr, g, &st)) {
                Print(L"System auf exFAT-Partition (Start-LBA %lu)\n", st);
                uefi_call_wrapper(root->Close, 1, root);
                root = xr;
                exf_genutzt = 1; exf_start = st;
                for (int i = 0; i < 16; i++) exf_guid[i] = g[i];
            }
        } else {
            uefi_call_wrapper(probe->Close, 1, probe);
        }
    }
    /* Wiederherstellung: "Letzte funktionierende Version" (Bootmanager) laedt
     * den gesicherten Kernel statt \kernel.bin. Fehlt die Sicherung, wird
     * NICHT still auf den normalen Kernel ausgewichen, sondern gemeldet. */
    static struct sg_efi staende[SG_EFI_MAX];
    static CHAR16 sg_kernel[96], sg_summe[96];
    int staende_n = sg_efi_liste(root, staende, SG_EFI_MAX), stand = 0;
    if (staende_n > 1) {   /* der Bootmanager nennt den gewaehlten Stand in WAHL.TXT */
        UINT8 wahl[32]; UINTN wl = 0;
        if (ps_datei_lesen(root, L"\\WIN95OS\\SICHERUNG\\WAHL.TXT", wahl, sizeof(wahl) - 1, &wl))
            for (int i = 0; i < staende_n; i++) {
                UINTN k = 0;
                while (k < wl && staende[i].name[k] == (char)wahl[k]) k++;
                if (k == wl && !staende[i].name[k]) stand = i;
            }
    }
    if (staende_n) { sg_efi_pfad(&staende[stand], L"KERNEL.BIN", sg_kernel); sg_efi_pfad(&staende[stand], L"KERNEL.SUM", sg_summe); }
    const CHAR16* kernel_pfad = !(binfo->boot_flags & BF_AUS_SICHERUNG) ? L"\\kernel.bin"
                                : staende_n ? sg_kernel : L"\\WIN95OS\\SICHERUNG\\KERNEL.BIN";
    if (binfo->boot_flags & BF_AUS_SICHERUNG) Print(L"Letzte funktionierende Version: Kernel aus der Sicherung\n");
    status = uefi_call_wrapper(root->Open, 5, root, &kernel_file,
                               (CHAR16*)kernel_pfad, EFI_FILE_MODE_READ, 0);
    if (EFI_ERROR(status)) {
        Print(L"FEHLER: %s nicht gefunden!\n", kernel_pfad);
        return status;
    }

    EFI_FILE_INFO* file_info;
    UINTN info_size = sizeof(EFI_FILE_INFO) + 256;
    EFI_GUID fi_guid = EFI_FILE_INFO_ID;
    status = uefi_call_wrapper(BS->AllocatePool, 3,
                               EfiLoaderData, info_size, (void**)&file_info);
    if (EFI_ERROR(status)) return status;
    status = uefi_call_wrapper(kernel_file->GetInfo, 4,
                               kernel_file, &fi_guid, &info_size, file_info);
    if (EFI_ERROR(status)) return status;

    UINTN file_size = file_info->FileSize;
    Print(L"Kernel: %lu Bytes\n", file_size);

    /* ELF komplett in Buffer laden */
    UINT8* elf;
    status = uefi_call_wrapper(BS->AllocatePool, 3,
                               EfiLoaderData, file_size, (void**)&elf);
    if (EFI_ERROR(status)) return status;
    status = uefi_call_wrapper(kernel_file->Read, 3,
                               kernel_file, &file_size, (void*)elf);
    if (EFI_ERROR(status)) return status;
    uefi_call_wrapper(kernel_file->Close, 1, kernel_file);

    /* Pruefsumme (<kernel>.SUM neben der Datei). Fehlt sie: kein Urteil, normaler Start.
     * Stimmt sie nicht: Dialog (pruefsumme_efi.h) -- der Nutzer entscheidet, nichts
     * wird still blockiert. */
    {
        int in_sicherung = (binfo->boot_flags & BF_AUS_SICHERUNG) != 0;
        const CHAR16* sum_pfad = !in_sicherung ? L"\\kernel.sum" : staende_n ? sg_summe : L"\\WIN95OS\\SICHERUNG\\KERNEL.SUM";
        UINT8 sumtext[96];
        UINTN sumlen = 0;
        int hat_sum = ps_datei_lesen(root, sum_pfad, sumtext, sizeof(sumtext), &sumlen);
        struct ps_summe soll = {0, 0}, ist = {0, 0};
        int erg = ps_pruefen(elf, (unsigned long long)file_size,
                             hat_sum ? (const char*)sumtext : 0, sumlen, &soll, &ist);
        int unlesbar = (hat_sum && erg == PS_FEHLT);
        if (erg == PS_FALSCH || unlesbar) {
            int sicher_ok = !in_sicherung && staende_n > 0;
            int d = psd_zeigen(kernel_pfad, sum_pfad, !unlesbar, &soll, &ist, sicher_ok, 1);
            if (d == PSD_ABBRECHEN) {
                uefi_call_wrapper(root->Close, 1, root);
                Print(L"\nAbgebrochen. Beliebige Taste druecken...\n");
                UINTN idx; EFI_INPUT_KEY k;
                uefi_call_wrapper(BS->WaitForEvent, 3, 1, &ST->ConIn->WaitForKey, &idx);
                uefi_call_wrapper(ST->ConIn->ReadKeyStroke, 2, ST->ConIn, &k);
                return EFI_ABORTED;
            }
            if (d == PSD_SICHERUNG) {
                uefi_call_wrapper(root->Close, 1, root);
                binfo->boot_flags |= BF_AUS_SICHERUNG;
                psd_leeren();
                goto neu_laden;
            }
            psd_leeren();
            if (d == PSD_AKTUALISIEREN) {
                if (ps_summe_schreiben(root, sum_pfad, &ist))
                    Print(L"Pruefsumme erneuert (%s).\n", sum_pfad);
                else
                    Print(L"WARNUNG: Pruefsumme konnte nicht geschrieben werden (Datentraeger schreibgeschuetzt?).\n");
            }
            Print(L"Start trotz Pruefsummen-Warnung (Entscheidung des Nutzers).\n");
        }
    }
    if (!bootmgr_summe_pruefen(root)) {
        uefi_call_wrapper(root->Close, 1, root);
        Print(L"\nAbgebrochen. Beliebige Taste druecken...\n");
        UINTN idx; EFI_INPUT_KEY k;
        uefi_call_wrapper(BS->WaitForEvent, 3, 1, &ST->ConIn->WaitForKey, &idx);
        uefi_call_wrapper(ST->ConIn->ReadKeyStroke, 2, ST->ConIn, &k);
        return EFI_ABORTED;
    }
    uefi_call_wrapper(root->Close, 1, root);

    if (elf[0]!=0x7F || elf[1]!='E' || elf[2]!='L' || elf[3]!='F') {
        Print(L"Kein gueltiges ELF!\n");
        return EFI_LOAD_ERROR;
    }

    UINT64 e_entry   = *(UINT64*)(elf + 24);
    UINT64 e_phoff   = *(UINT64*)(elf + 32);
    UINT16 e_phsize  = *(UINT16*)(elf + 54);
    UINT16 e_phnum   = *(UINT16*)(elf + 56);

    Print(L"ELF Entry: 0x%lx, %d Segments\n", e_entry, e_phnum);

    /* Gesamtgroesse berechnen über physische Adressen (p_paddr) */
    UINT64 total = 0;
    for (UINT16 i = 0; i < e_phnum; i++) {
        UINT8* ph = elf + e_phoff + i * e_phsize;
        if (*(UINT32*)ph != 1) continue;  /* PT_LOAD */
        UINT64 p_paddr = *(UINT64*)(ph + 24);
        UINT64 p_memsz = *(UINT64*)(ph + 40);
        UINT64 end = p_paddr + p_memsz;
        if (end > total) total = end;
    }
    /*
     * Der Kernel wird in ganzen 2-MB-Seiten abgebildet, und der
     * Stack liegt am oberen Ende dieses Bereichs (siehe
     * entry.asm). Deshalb wird die Groesse auf ein Vielfaches
     * von 2 MB aufgerundet — sonst haelt die Speicherverwaltung
     * den Bereich zwischen Kernelende und Stack fuer frei und
     * vergibt ihn weiter. Dann ueberschreiben Seitentabellen den
     * Kernel-Stack oder umgekehrt.
     */
    UINT64 zwei_mb = 2 * 1024 * 1024;
    /* STACK-RESERVE: der Stack waechst vom oberen Ende dieses Bereichs nach unten
     * (entry.asm) -- ohne Reserve blieb zwischen Kernelende (.bss) und Bereichsende
     * je nach Kernelgroesse beliebig wenig Platz (gemessen: 20 KB!). Ein TLS-Handshake
     * braucht deutlich mehr; der Stack lief dann in die .bss und zerstoerte TCP-Daten
     * (Page-Fault in memmove). Jetzt immer mindestens 512 KB Stack. */
    total += 512 * 1024;
    total = ((total + zwei_mb - 1) / zwei_mb) * zwei_mb;

    kernel_pages = (total + 4095) / 4096;

    /* Extra Pages allokieren für 2 MB Alignment */
    UINTN alloc_pages = kernel_pages + 512;  /* +2 MB für Alignment */
    EFI_PHYSICAL_ADDRESS raw_addr;

    status = uefi_call_wrapper(BS->AllocatePages, 4,
                               AllocateAnyPages, EfiLoaderData,
                               alloc_pages, &raw_addr);
    if (EFI_ERROR(status)) {
        Print(L"Kein Speicher!\n");
        return status;
    }

    /* Auf 2 MB aufrunden */
    kernel_phys = (raw_addr + 0x1FFFFF) & ~0x1FFFFFULL;
    Print(L"Allokiert: 0x%lx, aligned: 0x%lx\n", raw_addr, kernel_phys);

    /* Nullen */
    for (UINTN i = 0; i < kernel_pages * 4096; i++)
        ((UINT8*)kernel_phys)[i] = 0;

    /* Segmente kopieren: physische Adresse (p_paddr) relativ zu kernel_phys */
    for (UINT16 i = 0; i < e_phnum; i++) {
        UINT8* ph = elf + e_phoff + i * e_phsize;
        if (*(UINT32*)ph != 1) continue;
        UINT64 p_offset = *(UINT64*)(ph + 8);
        UINT64 p_vaddr  = *(UINT64*)(ph + 16);
        UINT64 p_paddr  = *(UINT64*)(ph + 24);
        UINT64 p_filesz = *(UINT64*)(ph + 32);

        UINT64 dest = kernel_phys + p_paddr;
        Print(L"  LOAD: virt 0x%lx phys +0x%lx -> 0x%lx (%lu B)\n",
              p_vaddr, p_paddr, dest, p_filesz);

        for (UINT64 j = 0; j < p_filesz; j++)
            ((UINT8*)dest)[j] = elf[p_offset + j];
    }

    kernel_size = total;
    binfo->kernel_phys_base = kernel_phys;
    binfo->kernel_virt_base = KERNEL_VIRT_BASE;
    binfo->kernel_size = kernel_size;

    Print(L"Kernel @ phys 0x%lx, mapped to virt 0x%lx\n",
          kernel_phys, KERNEL_VIRT_BASE);

    return EFI_SUCCESS;
}

/* ═══════════════════════════════════════════
 * Page Tables bauen
 * ═══════════════════════════════════════════ */

static UINT64* alloc_page_table(void) {
    EFI_PHYSICAL_ADDRESS addr;
    EFI_STATUS status = uefi_call_wrapper(BS->AllocatePages, 4,
                                           AllocateAnyPages, EfiLoaderData,
                                           1, &addr);
    if (EFI_ERROR(status)) return NULL;

    /* Nullen */
    UINT64* table = (UINT64*)addr;
    for (int i = 0; i < 512; i++)
        table[i] = 0;

    return table;
}

/*
 * Bildet einen physischen Bereich identisch ab (phys = virt), mit
 * 2-MB-Huge-Pages. Läuft PML4 → PDPT → PD und legt fehlende
 * Tabellen an; vorhandene (z. B. die 4-GB-Identity-Map) werden
 * wiederverwendet statt überschrieben.
 *
 * Gebraucht für den Framebuffer: auf echter Hardware liegt er oft
 * weit über 4 GB (z. B. 0xF800000000 bei "Above 4G Decoding" /
 * Resizable BAR), während die normale Identity-Map nur die ersten
 * 4 GB abdeckt. Ohne diese Zusatzabbildung führt jeder Schreibzugriff
 * auf den Framebuffer zu einem Page Fault — und weil die
 * Exception-Handler zu dem Zeitpunkt noch nicht stehen, zu einem
 * stillen Triple Fault (schwarzes Bild, keine Fehlermeldung).
 */
static EFI_STATUS map_identity_range(UINT64* pml4, UINT64 base, UINT64 size) {
    UINT64 start = base & ~0x1FFFFFULL;
    UINT64 end   = (base + size + 0x1FFFFF) & ~0x1FFFFFULL;

    for (UINT64 addr = start; addr < end; addr += 0x200000ULL) {
        UINT64 pml4_idx = (addr >> 39) & 0x1FF;
        UINT64 pdpt_idx = (addr >> 30) & 0x1FF;
        UINT64 pd_idx   = (addr >> 21) & 0x1FF;

        UINT64* pdpt;
        if (pml4[pml4_idx] & PT_PRESENT) {
            pdpt = (UINT64*)(pml4[pml4_idx] & ~0xFFFULL);
        } else {
            pdpt = alloc_page_table();
            if (!pdpt) return EFI_OUT_OF_RESOURCES;
            pml4[pml4_idx] = (UINT64)pdpt | PT_PRESENT | PT_WRITABLE;
        }

        UINT64* pd;
        if (pdpt[pdpt_idx] & PT_PRESENT) {
            pd = (UINT64*)(pdpt[pdpt_idx] & ~0xFFFULL);
        } else {
            pd = alloc_page_table();
            if (!pd) return EFI_OUT_OF_RESOURCES;
            pdpt[pdpt_idx] = (UINT64)pd | PT_PRESENT | PT_WRITABLE;
        }

        pd[pd_idx] = addr | PT_PRESENT | PT_WRITABLE | PT_HUGE;
    }
    return EFI_SUCCESS;
}

static EFI_STATUS setup_page_tables(UINT64* out_cr3) {
    /*
     * PML4 Layout:
     *   PML4[0]   → Identity Map (erste 4 GB, 2MB Huge Pages)
     *   PML4[511] → Kernel Map (0xFFFFFFFF80000000 → kernel_phys)
     *   (dynamisch) → Framebuffer-Map, falls dieser außerhalb der
     *                 ersten 4 GB liegt (siehe map_identity_range)
     *
     * Virtuelle Adresse 0xFFFFFFFF80000000:
     *   PML4 Index  = (addr >> 39) & 0x1FF = 511
     *   PDPT Index  = (addr >> 30) & 0x1FF = 510
     *   PD Index    = (addr >> 21) & 0x1FF = 0
     */

    UINT64* pml4 = alloc_page_table();
    if (!pml4) return EFI_OUT_OF_RESOURCES;

    /* ─── Identity Map: erste 4 GB ─── */
    UINT64* pdpt_identity = alloc_page_table();
    if (!pdpt_identity) return EFI_OUT_OF_RESOURCES;

    pml4[0] = (UINT64)pdpt_identity | PT_PRESENT | PT_WRITABLE;

    /* 4 × 1 GB, jeweils mit 512 × 2 MB Huge Pages */
    for (int gb = 0; gb < 4; gb++) {
        UINT64* pd = alloc_page_table();
        if (!pd) return EFI_OUT_OF_RESOURCES;

        pdpt_identity[gb] = (UINT64)pd | PT_PRESENT | PT_WRITABLE;

        for (int mb = 0; mb < 512; mb++) {
            UINT64 phys_addr = (UINT64)gb * 0x40000000ULL + (UINT64)mb * 0x200000ULL;
            pd[mb] = phys_addr | PT_PRESENT | PT_WRITABLE | PT_HUGE;
        }
    }

    /* ─── Kernel Map: 0xFFFFFFFF80000000 → kernel_phys ─── */
    UINT64* pdpt_kernel = alloc_page_table();
    if (!pdpt_kernel) return EFI_OUT_OF_RESOURCES;

    pml4[511] = (UINT64)pdpt_kernel | PT_PRESENT | PT_WRITABLE;

    UINT64* pd_kernel = alloc_page_table();
    if (!pd_kernel) return EFI_OUT_OF_RESOURCES;

    /* PDPT Index 510 (von 0xFFFFFFFF80000000) */
    pdpt_kernel[510] = (UINT64)pd_kernel | PT_PRESENT | PT_WRITABLE;

    /* Kernel mappen: so viele 2 MB Pages wie nötig */
    UINTN kernel_2mb_pages = (kernel_pages * 4096 + 0x1FFFFF) / 0x200000;
    if (kernel_2mb_pages < 1) kernel_2mb_pages = 1;
    if (kernel_2mb_pages > 512) kernel_2mb_pages = 512;

    for (UINTN i = 0; i < kernel_2mb_pages; i++) {
        UINT64 phys = kernel_phys + i * 0x200000ULL;
        pd_kernel[i] = phys | PT_PRESENT | PT_WRITABLE | PT_HUGE;
    }

    Print(L"Page Tables: Identity 4 GB + Kernel %lu x 2 MB\n", kernel_2mb_pages);
    Print(L"  PML4    @ 0x%lx\n", (UINT64)pml4);
    Print(L"  Kernel  @ virt 0x%lx -> phys 0x%lx\n",
          KERNEL_VIRT_BASE, kernel_phys);

    /* ─── Framebuffer-Map: nur nötig, falls über 4 GB ─── */
    UINT64 fb_base = binfo->fb.base_addr;
    UINT64 fb_size = (UINT64)binfo->fb.pitch * (UINT64)binfo->fb.height;

    if (fb_base >= 0x100000000ULL) {
        EFI_STATUS fb_status = map_identity_range(pml4, fb_base, fb_size);
        if (EFI_ERROR(fb_status)) {
            Print(L"Framebuffer-Mapping fehlgeschlagen!\n");
            return fb_status;
        }
        Print(L"Framebuffer @ 0x%lx (%lu Bytes) zusaetzlich gemappt"
              L" — liegt ausserhalb der 4-GB-Identity-Map\n",
              fb_base, fb_size);
    }

    /* ─── weitere Bildschirme: Framebuffer ueber 4 GB ebenfalls abbilden ─── */
    for (UINT32 mi = 1; mi < binfo->monitor_count; mi++) {
        UINT64 mb = binfo->monitors[mi].base_addr;
        UINT64 ms = (UINT64)binfo->monitors[mi].pitch * (UINT64)binfo->monitors[mi].height;
        if (mb >= 0x100000000ULL) {
            if (EFI_ERROR(map_identity_range(pml4, mb, ms))) {
                Print(L"Bildschirm %d: Mapping fehlgeschlagen, wird nicht benutzt\n", (int)mi + 1);
                for (UINT32 k = mi; k + 1 < binfo->monitor_count; k++) binfo->monitors[k] = binfo->monitors[k + 1];
                binfo->monitor_count--; mi--;
            }
        }
    }

    /* ─── RAM-Abbild des Startmediums: liegt es (teilweise) ueber 4 GB, zusaetzlich abbilden ─── */
    if (binfo->ramdisk_bytes && binfo->ramdisk_phys + binfo->ramdisk_bytes > 0x100000000ULL) {
        UINT64 rb = binfo->ramdisk_phys, re = rb + binfo->ramdisk_bytes;
        if (rb < 0x100000000ULL) rb = 0x100000000ULL;   /* der Teil darunter ist schon abgebildet */
        EFI_STATUS rd_status = map_identity_range(pml4, rb, re - rb);
        if (EFI_ERROR(rd_status)) {
            Print(L"RAM-Abbild-Mapping fehlgeschlagen!\n");
            return rd_status;
        }
        Print(L"RAM-Abbild @ 0x%lx (%lu MB) zusaetzlich gemappt\n", binfo->ramdisk_phys, binfo->ramdisk_bytes >> 20);
    }

    *out_cr3 = (UINT64)pml4;
    return EFI_SUCCESS;
}

/* ═══════════════════════════════════════════
 * Memory Map
 * ═══════════════════════════════════════════ */

static EFI_STATUS get_memory_map(UINTN* map_key) {
    EFI_STATUS status;
    EFI_MEMORY_DESCRIPTOR* efi_map = NULL;
    UINTN map_size = 0;
    UINTN desc_size;
    UINT32 desc_version;

    status = uefi_call_wrapper(BS->GetMemoryMap, 5,
                               &map_size, efi_map, map_key, &desc_size, &desc_version);
    map_size += 2 * desc_size;

    status = uefi_call_wrapper(BS->AllocatePool, 3,
                               EfiLoaderData, map_size, (void**)&efi_map);
    if (EFI_ERROR(status)) return status;

    status = uefi_call_wrapper(BS->GetMemoryMap, 5,
                               &map_size, efi_map, map_key, &desc_size, &desc_version);
    if (EFI_ERROR(status)) return status;

    UINTN entries = map_size / desc_size;
    UINT32 count = 0;

    for (UINTN i = 0; i < entries && count < MAX_MEMORY_MAP_ENTRIES; i++) {
        EFI_MEMORY_DESCRIPTOR* desc =
            (EFI_MEMORY_DESCRIPTOR*)((UINT8*)efi_map + i * desc_size);
        binfo->memory_map[count].physical_start = desc->PhysicalStart;
        binfo->memory_map[count].num_pages      = desc->NumberOfPages;
        binfo->memory_map[count].type           = (UINT32)desc->Type;
        binfo->memory_map[count].padding        = 0;
        count++;
    }

    binfo->memory_map_count = count;
    Print(L"Memory Map: %d Eintraege\n", count);

    return EFI_SUCCESS;
}

/* ═══════════════════════════════════════════
 * Boot-Eintrag: SETBOOT.REQ verarbeiten (Phase 9 Schritt 7)
 * ═══════════════════════════════════════════
 *
 * Der Installer kann NVRAM-SetVariable() nicht selbst aufrufen, um einen
 * Boot-Eintrag anzulegen — das laeuft im laengst gebooteten Kernel, weit
 * nach ExitBootServices() (siehe PHASE9_PLAN.md Abschnitt 7: die
 * Boot-Services, zu denen SetVariable() zaehlt, sind danach nicht mehr
 * verfuegbar). Stattdessen legt der Installer nur eine leere
 * Auftragsdatei EFI\WIN95OS\SETBOOT.REQ auf der Ziel-ESP ab
 * (installer_boot.c). Dieser Bootloader prueft bei JEDEM Start (billig:
 * ein Oeffnungsversuch), ob diese Datei auf der ESP liegt, von der er
 * selbst gerade startet, und legt falls ja den NVRAM-Eintrag an — das
 * MUSS hier, vor ExitBootServices, passieren.
 *
 * Bewusst best-effort und robust gegen Teilfehler: Egal ob das Anlegen
 * des Boot-Eintrags klappt oder nicht, wird die Marker-Datei am Ende in
 * jedem Fall geloescht (Label marker_loeschen) — sonst wuerde bei jedem
 * weiteren Boot erneut derselbe aussichtslose Versuch unternommen und
 * der Nutzer haengt in einer stillen Endlosschleife fest. Schlaegt das
 * NVRAM-SetVariable() fehl (z.B. voller NVRAM-Speicher, exotische
 * Firmware), bootet dieser Bootloader trotzdem normal weiter — er laeuft
 * schliesslich JETZT bereits von genau der Platte, die bootfaehig
 * gemacht werden sollte; nur der komfortable Firmware-Boot-Eintrag
 * fehlt dann.
 *
 * Das Umschreiben von NVRAM ist auf echter Hardware nicht folgenlos
 * (anders als in QEMU/OVMF, wo NVRAM nur die virtuelle OVMF_VARS.fd ist)
 * — genau deshalb testet PHASE9_PLAN.md Abschnitt 10 diesen Schritt
 * zuerst ausfuehrlich in QEMU und erst zuletzt auf echter Hardware, mit
 * abgeklemmten anderen Platten.
 */
/* Legt NVRAM-Eintrag Boot#### fuer <pfad> auf der Partition von dev an (EFI_LOAD_OPTION, hinten
 * in BootOrder). Gibt es schon einen Eintrag mit demselben Geraete-/Dateipfad, passiert nichts
 * (keine Dubletten bei wiederholtem SETBOOT.REQ). Best effort: Fehler werden gemeldet, nie fatal.
 * Rueckgabe 1 = angelegt, 2 = war schon da, 0 = nicht moeglich. */
static int boot_eintrag_anlegen(EFI_HANDLE dev, CHAR16* pfad, CHAR16* beschreibung, UINT16* out_slot) {
    EFI_STATUS status;
    EFI_GUID global_guid = EFI_GLOBAL_VARIABLE;
    static const CHAR16 hex[] = L"0123456789ABCDEF";
    EFI_DEVICE_PATH* filepath = FileDevicePath(dev, pfad);
    if (filepath == NULL) {
        Print(L"WARNUNG: Geraetepfad fehlgeschlagen, Boot-Eintrag '%s' uebersprungen.\n", beschreibung);
        return 0;
    }
    UINTN dp_size = DevicePathSize(filepath);
    UINTN besch_bytes = (StrLen(beschreibung) + 1) * sizeof(CHAR16);
    UINTN option_size = sizeof(UINT32) + sizeof(UINT16) + besch_bytes + dp_size;
    UINT8* option;
    int erg = 0;
    status = uefi_call_wrapper(BS->AllocatePool, 3, EfiLoaderData, option_size, (void**)&option);
    if (EFI_ERROR(status)) {
        Print(L"WARNUNG: Speicher fuer Boot-Eintrag fehlgeschlagen.\n");
        uefi_call_wrapper(BS->FreePool, 1, filepath);
        return 0;
    }
    UINT8* p = option;
    *(UINT32*)p = LOAD_OPTION_ACTIVE; p += sizeof(UINT32);
    *(UINT16*)p = (UINT16)dp_size;    p += sizeof(UINT16);
    for (UINTN i = 0; i < besch_bytes; i++) p[i] = ((UINT8*)beschreibung)[i];
    p += besch_bytes;
    for (UINTN i = 0; i < dp_size; i++) p[i] = ((UINT8*)filepath)[i];

    /* Freien Slot suchen; unterwegs vorhandene Eintraege mit gleichem Pfad erkennen
     * (die ersten 256 Slots, dort legen Firmware und wir ueblicherweise an). */
    UINT16 slot = 0xFFFF;
    CHAR16 slotname[16], freiname[16];
    int schon_da = 0;
    for (UINT32 k = 0; k <= 0xFFFE && !schon_da; k++) {
        slotname[0]=L'B'; slotname[1]=L'o'; slotname[2]=L'o'; slotname[3]=L't';
        slotname[4] = hex[(k >> 12) & 0xF]; slotname[5] = hex[(k >> 8) & 0xF];
        slotname[6] = hex[(k >> 4) & 0xF];  slotname[7] = hex[k & 0xF];
        slotname[8] = 0;
        UINTN vn = 0;
        VOID* v = LibGetVariable(slotname, &global_guid);
        if (v == NULL) { if (slot == 0xFFFF) { slot = (UINT16)k; for (int q = 0; q < 16; q++) freiname[q] = slotname[q]; } if (k >= 0xFF) break; continue; }
        /* LibGetVariable liefert die Groesse nicht; Vergleich ueber Beschreibung + Pfadbytes
         * an der erwarteten Stelle (gleiche Beschreibung => gleiche Offsets). */
        UINT8* o = (UINT8*)v;
        UINT16 fpl = *(UINT16*)(o + 4);
        if (fpl == dp_size) {
            UINTN off = 6, same = 1;
            for (UINTN i = 0; i < besch_bytes && same; i++) if (o[off + i] != ((UINT8*)beschreibung)[i]) same = 0;
            off += besch_bytes;
            for (UINTN i = 0; i < dp_size && same; i++) if (o[off + i] != ((UINT8*)filepath)[i]) same = 0;
            if (same) { schon_da = 1; if (out_slot) *out_slot = (UINT16)k; }
        }
        (void)vn;
        uefi_call_wrapper(BS->FreePool, 1, v);
        if (k >= 0xFF && slot != 0xFFFF) break;
    }
    if (schon_da) {
        Print(L"Boot-Eintrag '%s' ist schon vorhanden.\n", beschreibung);
        erg = 2;
    } else if (slot == 0xFFFF) {
        Print(L"WARNUNG: Kein freier Boot####-Slot gefunden.\n");
    } else {
        /* RT->SetVariable direkt (NV|BS|RT): LibSetVariable() laesst NV weg, OVMF lehnt ab. */
        status = uefi_call_wrapper(RT->SetVariable, 5, freiname, &global_guid,
                                   EFI_VARIABLE_NON_VOLATILE | EFI_VARIABLE_BOOTSERVICE_ACCESS |
                                   EFI_VARIABLE_RUNTIME_ACCESS, option_size, option);
        if (EFI_ERROR(status)) {
            Print(L"WARNUNG: NVRAM-Boot-Eintrag '%s' konnte nicht angelegt werden (%r).\n", beschreibung, status);
        } else {
            LibInsertToTailOfBootOrder(slot, FALSE);
            if (out_slot) *out_slot = slot;
            Print(L"Boot-Eintrag '%s' angelegt (%s).\n", beschreibung, freiname);
            erg = 1;
        }
    }
    uefi_call_wrapper(BS->FreePool, 1, option);
    uefi_call_wrapper(BS->FreePool, 1, filepath);
    return erg;
}

/* Setzt Boot<slot> an die erste Stelle der BootOrder. Ein Eintrag hinten in der Liste nuetzt nichts: manche Firmware
 * startet dann immer ihren eigenen Standardeintrag (EFI\BOOT, "UEFI OS") oder ein anderes System davor. */
static void boot_order_nach_vorn(UINT16 slot) {
    EFI_GUID global_guid = EFI_GLOBAL_VARIABLE;
    UINTN groesse = 0;
    UINT16* alt = (UINT16*)LibGetVariableAndSize(L"BootOrder", &global_guid, &groesse);
    UINTN n = alt ? groesse / 2 : 0;
    UINT16 neu[128];
    UINTN m = 0;
    neu[m++] = slot;
    for (UINTN i = 0; i < n && m < 128; i++) if (alt[i] != slot) neu[m++] = alt[i];
    if (alt) FreePool(alt);
    EFI_STATUS status = uefi_call_wrapper(RT->SetVariable, 5, L"BootOrder", &global_guid,
                                          EFI_VARIABLE_NON_VOLATILE | EFI_VARIABLE_BOOTSERVICE_ACCESS |
                                          EFI_VARIABLE_RUNTIME_ACCESS, m * 2, neu);
    if (EFI_ERROR(status)) Print(L"WARNUNG: Boot-Reihenfolge konnte nicht geaendert werden (%r).\n", status);
    else Print(L"Boot-Reihenfolge: Win95OS steht an erster Stelle.\n");
}

static void process_setboot_request(EFI_HANDLE image_handle) {
    EFI_STATUS status;
    EFI_LOADED_IMAGE* loaded_image;
    EFI_SIMPLE_FILE_SYSTEM_PROTOCOL* fs;
    EFI_FILE* root;
    EFI_FILE* marker;
    EFI_GUID lip_guid = EFI_LOADED_IMAGE_PROTOCOL_GUID;
    EFI_GUID fs_guid = EFI_SIMPLE_FILE_SYSTEM_PROTOCOL_GUID;

    status = uefi_call_wrapper(BS->HandleProtocol, 3,
                               image_handle, &lip_guid, (void**)&loaded_image);
    if (EFI_ERROR(status)) return;
    status = uefi_call_wrapper(BS->HandleProtocol, 3,
                               loaded_image->DeviceHandle, &fs_guid, (void**)&fs);
    if (EFI_ERROR(status)) return;
    status = uefi_call_wrapper(fs->OpenVolume, 2, fs, &root);
    if (EFI_ERROR(status)) return;

    /* Gleich mit Lese+Schreibzugriff oeffnen: existiert die Datei, wird
     * genau dieses Handle spaeter fuer Delete() weiterverwendet — kein
     * zweites Open() noetig. Existiert sie nicht, ist das der normale
     * Fall bei jedem gewoehnlichen Boot nach einer bereits erfolgten
     * Einrichtung, und es passiert schlicht nichts. */
    status = uefi_call_wrapper(root->Open, 5, root, &marker,
                               L"\\EFI\\WIN95OS\\SETBOOT.REQ",
                               EFI_FILE_MODE_READ | EFI_FILE_MODE_WRITE, 0);
    if (EFI_ERROR(status)) {
        uefi_call_wrapper(root->Close, 1, root);
        return;
    }

    Print(L"SETBOOT.REQ gefunden - richte Boot-Eintrag ein...\n");

    /* Device-Path fuer EFI\WIN95OS\BOOTMGR.EFI auf DIESER ESP bauen.
     * FileDevicePath() haengt automatisch den vollen Geraetepfad
     * (Controller/Partition, aus loaded_image->DeviceHandle) vor den
     * Dateipfad — genau das "diese exakte Datei auf dieser exakten
     * Partition", das ein Boot#### NVRAM-Eintrag braucht.
     *
     * Bootmanager-Schritt 6: zeigt seit hier auf BOOTMGR.EFI statt
     * direkt auf BOOTX64.EFI — der NVRAM-Eintrag startet also kuenftig
     * zuerst das Bootmanager-Menue (installer_boot.c legt BOOTMGR.EFI
     * gleichzeitig mit BOOTX64.EFI auf der Ziel-ESP ab), das seinerseits
     * \EFI\WIN95OS\BOOTX64.EFI chainlaedt. */
    /* Haupteintrag: BOOTMGR.EFI. Danach (best effort) ein zweiter Eintrag, der den
     * Bootmanager umgeht und den Loader direkt startet: ist BOOTMGR.EFI defekt, bleibt
     * "Win95OS (direkt)" im Firmware-Bootmenue waehlbar. Er steht im BootOrder HINTER dem
     * Haupteintrag (Standardstart aendert sich nicht). */
    UINT16 haupt = 0xFFFF;
    boot_eintrag_anlegen(loaded_image->DeviceHandle, L"\\EFI\\WIN95OS\\BOOTMGR.EFI", L"Win95OS", &haupt);
    boot_eintrag_anlegen(loaded_image->DeviceHandle, L"\\EFI\\WIN95OS\\BOOTX64.EFI", L"Win95OS (direkt)", 0);
    if (haupt != 0xFFFF) boot_order_nach_vorn(haupt);

    /* Delete() schliesst das Handle in UEFI automatisch mit — kein
     * separates Close() noetig oder erlaubt. */
    uefi_call_wrapper(marker->Delete, 1, marker);
    uefi_call_wrapper(root->Close, 1, root);
}

/*
 * Bootmanager-Schritt 5: liest \EFI\WIN95OS\BOOTMODUS.REQ (falls
 * vorhanden), eine einzige ASCII-Ziffer '0'/'1'/'2', und setzt
 * binfo->boot_modus entsprechend. Die Datei wird von BOOTMGR.EFI kurz
 * vor dem Chainload geschrieben, wenn "Abgesicherter Modus" oder
 * "Offline-Modus" gewaehlt wurde — genau wie SETBOOT.REQ oben gilt sie
 * nur fuer DIESEN einen bevorstehenden Start und wird sofort wieder
 * geloescht, kein dauerhafter Zustand. Fehlt die Datei (normaler
 * Start ohne Bootmanager, oder "normal starten" gewaehlt), bleibt
 * binfo->boot_modus auf 0 (schon beim Nullen des gesamten Structs
 * gesetzt).
 */
static void lies_bootmodus_marker(EFI_HANDLE image_handle) {
    EFI_STATUS status;
    EFI_LOADED_IMAGE* loaded_image;
    EFI_SIMPLE_FILE_SYSTEM_PROTOCOL* fs;
    EFI_FILE* root;
    EFI_FILE* marker;
    EFI_GUID lip_guid = EFI_LOADED_IMAGE_PROTOCOL_GUID;
    EFI_GUID fs_guid = EFI_SIMPLE_FILE_SYSTEM_PROTOCOL_GUID;

    status = uefi_call_wrapper(BS->HandleProtocol, 3,
                               image_handle, &lip_guid, (void**)&loaded_image);
    if (EFI_ERROR(status)) return;
    status = uefi_call_wrapper(BS->HandleProtocol, 3,
                               loaded_image->DeviceHandle, &fs_guid, (void**)&fs);
    if (EFI_ERROR(status)) return;
    status = uefi_call_wrapper(fs->OpenVolume, 2, fs, &root);
    if (EFI_ERROR(status)) return;

    status = uefi_call_wrapper(root->Open, 5, root, &marker,
                               L"\\EFI\\WIN95OS\\BOOTMODUS.REQ",
                               EFI_FILE_MODE_READ | EFI_FILE_MODE_WRITE, 0);
    if (EFI_ERROR(status)) {
        uefi_call_wrapper(root->Close, 1, root);
        return;
    }

    /* Format: erstes Zeichen = Modusziffer, danach beliebig viele
     * Optionsbuchstaben (Erweiterter Start): N=USB aus, U=USB erzwingen,
     * S=nur Shell, L=Startprotokoll, V=niedrige Aufloesung,
     * C=schrittweise, A=ohne Audio, K=ein CPU-Kern. */
    CHAR8 mpuf[24];
    UINTN gelesen = sizeof(mpuf);
    for (UINTN i = 0; i < sizeof(mpuf); i++) mpuf[i] = 0;
    uefi_call_wrapper(marker->Read, 3, marker, &gelesen, mpuf);
    CHAR8 ziffer = mpuf[0] ? mpuf[0] : '0';
    binfo->boot_flags |= BF_VIA_BOOTMGR;   /* der Bootmanager hat gestartet (Marker existiert) */
    for (UINTN i = 1; i < gelesen && i < sizeof(mpuf); i++) {
        switch (mpuf[i]) {
            case 'N': binfo->boot_flags |= BF_USB_AUS; break;
            case 'U': binfo->boot_flags |= BF_USB_ERZWINGEN; break;
            case 'S': binfo->boot_flags |= BF_NUR_SHELL; break;
            case 'L': binfo->boot_flags |= BF_STARTPROTOKOLL; break;
            case 'V': binfo->boot_flags |= BF_NIEDRIGE_AUFLOESUNG; break;
            case 'C': binfo->boot_flags |= BF_SCHRITTWEISE; break;
            case 'A': binfo->boot_flags |= BF_OHNE_AUDIO; break;
            case 'K': binfo->boot_flags |= BF_EIN_KERN; break;
            case 'B': binfo->boot_flags |= BF_AUS_SICHERUNG; break;
        }
    }
    if (binfo->boot_flags & ~BF_VIA_BOOTMGR) Print(L"BOOTMODUS.REQ: Erweiterter Start (Optionen 0x%x).\n", binfo->boot_flags);

    if (ziffer == '1') {
        binfo->boot_modus = 1;
        Print(L"BOOTMODUS.REQ gefunden - Abgesicherter Modus.\n");
    } else if (ziffer == '2') {
        binfo->boot_modus = 2;
        Print(L"BOOTMODUS.REQ gefunden - Offline-Modus.\n");
    }
    /* jede andere/keine Ziffer: bleibt bei 0 (normal) */

    /* Nur fuer diesen einen Start gueltig — sofort loeschen, sonst
     * bliebe der gewaehlte Modus faelschlich fuer jeden weiteren Boot
     * ohne Bootmanager bestehen. */
    uefi_call_wrapper(marker->Delete, 1, marker);
    uefi_call_wrapper(root->Close, 1, root);
}

/*
 * Boot-Medium ermitteln: eindeutige GPT-Partitions-GUID (und Start-LBA)
 * der Partition, aus der DIESES Image geladen wurde, aus dem UEFI-
 * Geraetepfad (HD()-Knoten, Signatur-Typ 2 = GPT). Der Kernel sucht
 * sie spaeter auf allen Laufwerken und mountet genau sie als C: --
 * siehe include/boot_info.h fuer den Hardware-Befund dahinter. Ohne
 * GPT-Signatur (z.B. MBR-Medium, oder Firmware ohne HD()-Knoten) bleibt
 * boot_part_guid_gueltig bei 0 und der Kernel faellt auf sein
 * bisheriges Verhalten zurueck.
 */
static void ermittle_bootpartition(EFI_HANDLE image_handle) {
    EFI_LOADED_IMAGE* loaded_image;
    EFI_GUID lip_guid = EFI_LOADED_IMAGE_PROTOCOL_GUID;

    EFI_STATUS status = uefi_call_wrapper(BS->HandleProtocol, 3,
                                          image_handle, &lip_guid, (void**)&loaded_image);
    if (EFI_ERROR(status)) return;

    EFI_DEVICE_PATH* dp = DevicePathFromHandle(loaded_image->DeviceHandle);
    while (dp && !IsDevicePathEnd(dp)) {
        if (DevicePathType(dp) == MESSAGING_DEVICE_PATH) {
            UINT8 st = DevicePathSubType(dp);
            if (st == MSG_USB_DP)              binfo->boot_bus_typ = 1;
            else if (st == 0x17)               binfo->boot_bus_typ = 2;   /* NVMe-Namespace */
            else if (st == 0x12 || st == MSG_ATAPI_DP) binfo->boot_bus_typ = 3;  /* SATA / ATA */
        }
        if (DevicePathType(dp) == MEDIA_DEVICE_PATH &&
            DevicePathSubType(dp) == MEDIA_HARDDRIVE_DP) {
            HARDDRIVE_DEVICE_PATH* hd = (HARDDRIVE_DEVICE_PATH*)dp;
            if (hd->SignatureType == 2) {   /* 2 = GPT-Partitions-GUID */
                for (int i = 0; i < 16; i++) binfo->boot_part_guid[i] = hd->Signature[i];
                binfo->boot_part_start_lba = hd->PartitionStart;
                binfo->boot_part_guid_gueltig = 1;
                Print(L"Boot-Partition: GPT, Start-LBA %lu, Bus %d (1=USB 2=NVMe 3=SATA)\n",
                      hd->PartitionStart, (int)binfo->boot_bus_typ);
                if (exf_genutzt) {   /* C: = exFAT-Partition mit dem System, die EFI-Partition wird D: */
                    for (int i = 0; i < 16; i++) { binfo->esp_part_guid[i] = binfo->boot_part_guid[i]; binfo->boot_part_guid[i] = exf_guid[i]; }
                    binfo->esp_part_guid_gueltig = 1;
                    binfo->boot_part_start_lba = exf_start;
                    Print(L"System-Partition (exFAT): Start-LBA %lu\n", exf_start);
                }
            } else {
                Print(L"Boot-Partition: keine GPT-Signatur (Typ %d)\n", (int)hd->SignatureType);
            }
            return;
        }
        dp = NextDevicePathNode(dp);
    }
    Print(L"Boot-Partition: kein HD()-Knoten im Geraetepfad\n");
}


/*
 * RAM-Abbild des Startmediums (nur Live-Stick ueber USB).
 *
 * Hardware-Befund 01.10.: Auf dem Zielrechner startet die Firmware den
 * Kernel vom USB-Stick, der Kernel selbst sieht den Stick danach aber
 * nicht (eigene xHCI/USB-MSC-Treiber) -- ohne C: kein Programme-Ordner,
 * kein LIVEMEDIUM.DAT, kein Installer. Solange die Firmware noch laeuft,
 * ist der Stick aber lesbar: die Partition wird deshalb komplett in den
 * Speicher gelesen und dem Kernel als Notnagel mitgegeben (er bevorzugt
 * weiterhin den echten Stick, wenn er ihn findet).
 *
 * Nur wenn: Bus = USB, Partition mit LIVEMEDIUM.DAT (also ein Live-Medium,
 * kein installiertes System) UND ohne \EFI\WIN95OS\BOOTX64.EFI (Kennzeichen einer
 * Installation), 512-Byte-Bloecke, <= 4 GB (Nov 2026: frueher 256 MB -- ein Stick mit den Linux-Teilen ist
 * 2 GB gross und wurde deshalb nie als RAM-Abbild gelesen). Der Speicher kommt bevorzugt unter 4 GB, sonst von
 * darueber; dann bildet setup_page_tables() ihn zusaetzlich ab (map_identity_range).
 */
#define RAMDISK_MAX_BYTES (4ULL * 1024 * 1024 * 1024)
static void lade_bootpartition_in_ram(EFI_HANDLE image_handle) {
    if (binfo->boot_bus_typ != 1) return;

    EFI_LOADED_IMAGE* loaded_image;
    EFI_GUID lip_guid = EFI_LOADED_IMAGE_PROTOCOL_GUID;
    EFI_GUID fs_guid = EFI_SIMPLE_FILE_SYSTEM_PROTOCOL_GUID;
    EFI_GUID bio_guid = EFI_BLOCK_IO_PROTOCOL_GUID;
    EFI_STATUS status = uefi_call_wrapper(BS->HandleProtocol, 3,
                                          image_handle, &lip_guid, (void**)&loaded_image);
    if (EFI_ERROR(status)) return;
    EFI_HANDLE dev = loaded_image->DeviceHandle;

    /* Live-Medium? (\WIN95OS\LIVEMEDIUM.DAT vorhanden) */
    EFI_SIMPLE_FILE_SYSTEM_PROTOCOL* fs;
    status = uefi_call_wrapper(BS->HandleProtocol, 3, dev, &fs_guid, (void**)&fs);
    if (EFI_ERROR(status)) return;
    EFI_FILE* root;
    status = uefi_call_wrapper(fs->OpenVolume, 2, fs, &root);
    if (EFI_ERROR(status)) return;
    EFI_FILE* f;
    /* Installiertes System? Dann NIE ein RAM-Abbild anlegen, selbst wenn LIVEMEDIUM.DAT
     * versehentlich mitgelangt waere: \EFI\WIN95OS\BOOTX64.EFI schreibt nur der Installer
     * (installer_boot.c); das Live-Medium hat nur \EFI\BOOT\. */
    status = uefi_call_wrapper(root->Open, 5, root, &f, L"\\EFI\\WIN95OS\\BOOTX64.EFI",
                               EFI_FILE_MODE_READ, 0);
    if (!EFI_ERROR(status)) {
        uefi_call_wrapper(f->Close, 1, f);
        uefi_call_wrapper(root->Close, 1, root);
        return;
    }
    status = uefi_call_wrapper(root->Open, 5, root, &f, L"\\WIN95OS\\LIVEMEDIUM.DAT",
                               EFI_FILE_MODE_READ, 0);
    uefi_call_wrapper(root->Close, 1, root);
    if (EFI_ERROR(status)) return;
    uefi_call_wrapper(f->Close, 1, f);

    EFI_BLOCK_IO_PROTOCOL* bio;
    status = uefi_call_wrapper(BS->HandleProtocol, 3, dev, &bio_guid, (void**)&bio);
    if (EFI_ERROR(status) || !bio || !bio->Media || !bio->Media->MediaPresent) {
        Print(L"RAM-Abbild: kein BlockIO fuer die Boot-Partition.\n");
        return;
    }
    if (bio->Media->BlockSize != 512) {
        Print(L"RAM-Abbild: Blockgroesse %u != 512, uebersprungen.\n", (UINT32)bio->Media->BlockSize);
        return;
    }
    UINT64 bloecke = bio->Media->LastBlock + 1;
    UINT64 bytes = bloecke * 512ULL;
    if (bytes > RAMDISK_MAX_BYTES) {
        Print(L"RAM-Abbild: Partition mit %lu MB zu gross, uebersprungen.\n", bytes >> 20);
        return;
    }

    UINTN seiten = (UINTN)((bytes + 4095) / 4096);
    EFI_PHYSICAL_ADDRESS addr = 0xFFFFFFFFULL;   /* bevorzugt unter 4 GB: dort liegt die Identity-Map */
    status = uefi_call_wrapper(BS->AllocatePages, 4, AllocateMaxAddress, EfiLoaderData, seiten, &addr);
    if (EFI_ERROR(status)) {
        /* kein zusammenhaengender Block unter 4 GB: irgendwo (meist darueber); der Kernel bekommt die Abbildung in setup_page_tables() */
        addr = 0;
        status = uefi_call_wrapper(BS->AllocatePages, 4, AllocateAnyPages, EfiLoaderData, seiten, &addr);
        if (EFI_ERROR(status)) {
            Print(L"RAM-Abbild: kein freier Speicher fuer %lu MB.\n", bytes >> 20);
            return;
        }
    }

    Print(L"RAM-Abbild der Boot-Partition (%lu MB) wird gelesen ", bytes >> 20);
    const UINT64 chunk = 2048;   /* 1 MiB je Lesevorgang */
    UINT64 pos = 0;
    UINT64 naechste_marke = 0;
    while (pos < bloecke) {
        UINT64 n = bloecke - pos;
        if (n > chunk) n = chunk;
        status = uefi_call_wrapper(bio->ReadBlocks, 5, bio, bio->Media->MediaId,
                                   pos, (UINTN)(n * 512), (UINT8*)addr + pos * 512);
        if (EFI_ERROR(status)) break;
        pos += n;
        if (pos >= naechste_marke) { Print(L"."); naechste_marke += 16384; }   /* alle 8 MB */
    }
    if (pos < bloecke) {
        Print(L"\nRAM-Abbild: Lesefehler bei Block %lu (Status %lx) - verworfen.\n", pos, (UINT64)status);
        uefi_call_wrapper(BS->FreePages, 2, addr, seiten);
        return;
    }
    Print(L" fertig.\n");
    binfo->ramdisk_phys = addr;
    binfo->ramdisk_bytes = bytes;
}

/* ═══════════════════════════════════════════
 * EFI Main
 * ═══════════════════════════════════════════ */

EFI_STATUS
EFIAPI
efi_main(EFI_HANDLE image_handle, EFI_SYSTEM_TABLE* system_table) {
    EFI_STATUS status;
    UINTN map_key;
    UINT64 new_cr3;

    InitializeLib(image_handle, system_table);
    uefi_call_wrapper(ST->ConOut->ClearScreen, 1, ST->ConOut);

    Print(L"=== Win95OS UEFI Bootloader ===\n\n");

    /* BootInfo allokieren */
    status = uefi_call_wrapper(BS->AllocatePool, 3,
                               EfiLoaderData, sizeof(struct boot_info), (void**)&binfo);
    if (EFI_ERROR(status)) return status;

    for (UINTN i = 0; i < sizeof(struct boot_info); i++)
        ((UINT8*)binfo)[i] = 0;
    binfo->magic = BOOT_MAGIC;

    /* 0. Bootmodus-Marker + Erweiterter-Start-Optionen: FRUEH lesen, weil
     * "niedrige Aufloesung" die GOP-Wahl beeinflusst. */
    lies_bootmodus_marker(image_handle);

    /* 1. GOP */
    Print(L"[1/5] GOP Framebuffer...\n");
    status = setup_gop();
    if (EFI_ERROR(status)) return status;
    setup_weitere_gops();

    /* 2. Kernel laden */
    Print(L"[2/5] Kernel laden...\n");
    status = load_kernel(image_handle);
    if (EFI_ERROR(status)) return status;

    /* 2b. Boot-Eintrag: SETBOOT.REQ pruefen (Phase 9 Schritt 7) — muss
     * vor ExitBootServices passieren, siehe process_setboot_request().
     * Kein eigener Fortschrittsschritt in der Anzeige (1-5 bleibt wie
     * gehabt), weil das im Normalfall (keine Auftragsdatei) unsichtbar
     * bleiben soll und nur bei frisch installierten Systemen einmalig
     * greift. */
    process_setboot_request(image_handle);

    /* 2c. Bootmanager-Schritt 5: Abgesicherter/Offline-Modus-Marker
     * pruefen — muss ebenfalls vor ExitBootServices passieren, siehe
     * lies_bootmodus_marker(). */
    ermittle_bootpartition(image_handle);
    lade_bootpartition_in_ram(image_handle);

    /* 3. Page Tables */
    Print(L"[3/5] Page Tables bauen...\n");
    status = setup_page_tables(&new_cr3);
    if (EFI_ERROR(status)) {
        Print(L"KRITISCH: Page Tables fehlgeschlagen!\n");
        return status;
    }

    /* 4. Memory Map */
    /* ── ACPI RSDP aus der UEFI-Konfigurationstabelle holen ──
     * MUSS vor ExitBootServices passieren — danach ist die
     * Systemtabelle nicht mehr zuverlaessig erreichbar.
     * ACPI 2.0 (EFI_ACPI_20_TABLE_GUID) wird bevorzugt, weil nur
     * dort die XSDT mit 64-Bit-Zeigern haengt. */
    {
        /* GUIDs als rohe Bytes — unabhaengig von gnu-efi-Helfern */
        static const UINT8 guid_acpi20[16] = {
            0x71, 0xe8, 0x68, 0x88, 0xf1, 0xe4, 0xd3, 0x11,
            0xbc, 0x22, 0x00, 0x80, 0xc7, 0x3c, 0x88, 0x81 };
        static const UINT8 guid_acpi10[16] = {
            0x30, 0x2d, 0x9d, 0xeb, 0x88, 0x2d, 0xd3, 0x11,
            0x9a, 0x16, 0x00, 0x90, 0x27, 0x3f, 0xc1, 0x4d };

        binfo->acpi_rsdp = 0;

        for (UINTN i = 0; i < ST->NumberOfTableEntries; i++) {
            UINT8* g = (UINT8*)&ST->ConfigurationTable[i].VendorGuid;

            int is20 = 1, is10 = 1;
            for (int b = 0; b < 16; b++) {
                if (g[b] != guid_acpi20[b]) is20 = 0;
                if (g[b] != guid_acpi10[b]) is10 = 0;
            }

            if (is20) {
                binfo->acpi_rsdp =
                    (UINT64)ST->ConfigurationTable[i].VendorTable;
                break;                    /* 2.0 gefunden — fertig */
            }
            if (is10 && binfo->acpi_rsdp == 0) {
                binfo->acpi_rsdp =
                    (UINT64)ST->ConfigurationTable[i].VendorTable;
                /* weitersuchen, vielleicht kommt noch 2.0 */
            }
        }

        if (binfo->acpi_rsdp)
            Print(L"ACPI RSDP @ 0x%lx\n", binfo->acpi_rsdp);
        else
            Print(L"ACPI RSDP nicht gefunden (Shutdown per Halt)\n");
    }

    Print(L"[4/5] Memory Map holen...\n");
    status = get_memory_map(&map_key);
    if (EFI_ERROR(status)) return status;

    /* 5. ExitBootServices + Kernel starten */
    Print(L"[5/5] ExitBootServices...\n");

    UINT64 kernel_entry_virt = KERNEL_VIRT_BASE;
    Print(L"\nKernel Entry: 0x%lx (virt)\n", kernel_entry_virt);
    Print(L"Kernel Phys:  0x%lx\n", kernel_phys);
    Print(L"CR3:          0x%lx\n\n", new_cr3);

    /* Memory Map DIREKT vor ExitBootServices holen — dazwischen NICHTS */
    {
        EFI_MEMORY_DESCRIPTOR* emap = NULL;
        UINTN esize = 0, ekey, edesc;
        UINT32 ever;

        /* Größe ermitteln */
        uefi_call_wrapper(BS->GetMemoryMap, 5,
                          &esize, emap, &ekey, &edesc, &ever);
        esize += 4 * edesc;
        uefi_call_wrapper(BS->AllocatePool, 3,
                          EfiLoaderData, esize, (void**)&emap);
        /* Map holen */
        status = uefi_call_wrapper(BS->GetMemoryMap, 5,
                                   &esize, emap, &ekey, &edesc, &ever);
        if (EFI_ERROR(status)) return status;

        /* SOFORT ExitBootServices — kein Print, kein Alloc dazwischen! */
        status = uefi_call_wrapper(BS->ExitBootServices, 2, image_handle, ekey);
        if (EFI_ERROR(status)) {
            /* Zweiter Versuch */
            esize = 0;
            uefi_call_wrapper(BS->GetMemoryMap, 5,
                              &esize, emap, &ekey, &edesc, &ever);
            esize += 4 * edesc;
            uefi_call_wrapper(BS->AllocatePool, 3,
                              EfiLoaderData, esize, (void**)&emap);
            uefi_call_wrapper(BS->GetMemoryMap, 5,
                              &esize, emap, &ekey, &edesc, &ever);
            status = uefi_call_wrapper(BS->ExitBootServices, 2, image_handle, ekey);
            if (EFI_ERROR(status)) return status;
        }
    }

    /* === AB HIER: Kein UEFI mehr === */

    /*
     * Wir müssen CR3 setzen und zum Kernel springen in einem
     * atomaren Block. Der Stack muss auch gewechselt werden
     * weil der UEFI-Stack nach dem CR3-Wechsel ungültig sein könnte.
     *
     * Kernel-Stack: 0xFFFFFFFF80040000 (256 KB nach Kernel-Start)
     * Kernel-Entry: 0xFFFFFFFF80000000
     * Argument (rdi): binfo Pointer (physische Adresse, identity-mapped)
     */
    __asm__ volatile(
        /* CR3 setzen */
        "mov %0, %%cr3\n"

        /* Stack auf Kernel-Adresse wechseln */
        "mov $0xFFFFFFFF80040000, %%rsp\n"

        /* boot_info als erstes Argument (rdi) */
        "mov %1, %%rdi\n"

        /* Zum Kernel springen (absolute Adresse) */
        "mov $0xFFFFFFFF80000000, %%rax\n"
        "jmp *%%rax\n"
        :
        : "r"(new_cr3), "r"((UINT64)binfo)
        : "memory"
    );

    while (1) __asm__ volatile("hlt");
    return EFI_SUCCESS;
}
