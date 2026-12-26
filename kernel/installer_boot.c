/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
#include "../boot/pruefsumme.h"
#include "installer_boot.h"
#include "vfs.h"
#include "timer.h"
#include "heap.h"

/* Quelle auf dem Live-Medium — siehe Makefile-Regel
 * "mcopy -i build/esp.img build/BOOTX64.EFI ::/EFI/BOOT/BOOTX64.EFI"
 * und mdir-Pruefung in PHASE9_STATUS.md (Schritt 7). */
#define QUELLE_BOOTX64  "C:\\EFI\\BOOT\\BOOTX64.EFI"

/* Analoge Quelle fuer den Bootmanager (Bootmanager-Schritt 6) — liegt
 * seit der Makefile-Erweiterung genauso auf dem Live-Medium wie
 * QUELLE_BOOTX64, nur unter EFI\BOOT\BOOTMGR.EFI statt BOOTX64.EFI. */
#define QUELLE_BOOTMGR  "C:\\EFI\\BOOT\\BOOTMGR.EFI"
/* Pruefsumme des Loaders (boot/pruefsumme.h), liegt auf dem Live-Medium neben BOOTX64.EFI. */
#define QUELLE_BOOTX64_SUM "C:\\EFI\\BOOT\\BOOTX64.SUM"
/* Pruefsumme des Bootmanagers, liegt neben BOOTMGR.EFI */
#define QUELLE_BOOTMGR_SUM "C:\\EFI\\BOOT\\BOOTMGR.SUM"

/* Alle hier gebrauchten Pfade sind kurz und im Voraus bekannt
 * ("Z:\EFI\WIN95OS\BOOTX64.EFI" u.ae.) — 48 Byte reichen bequem, ganz
 * ohne die volle VFS_MAX_PATH-Reserve wie in installer_copy.c, wo
 * beliebig tiefe Nutzerpfade vorkommen koennen. */
#define PFAD_PUFFER 48

/* Wie installer_copy.c:kopiere_datei(), aber bewusst eigenstaendig statt
 * dort exportiert — dieses Modul soll ohne Fortschritts-Callback und
 * ohne installer_kopier_status auskommen, das waere hier nur Ballast
 * fuer zwei kleine, feste Dateien. */
static void text_kopieren_klein(char* ziel, const char* quelle, int max) {
    int i = 0;
    while (quelle[i] && i < max - 1) { ziel[i] = quelle[i]; i++; }
    ziel[i] = 0;
}

static int kopiere_datei_einfach(const char* quelle, const char* ziel) {
    int fd_in = vfs_open(quelle);
    if (fd_in < 0) return -1;

    if (vfs_exists(ziel)) vfs_delete(ziel);   /* Reparatur: vorhandene Datei ersetzen, kein doppelter Eintrag */
    if (vfs_create(ziel) != 0) { vfs_close(fd_in); return -1; }
    int fd_out = vfs_open(ziel);
    if (fd_out < 0) { vfs_close(fd_in); return -1; }

    uint8_t puffer[16384];
    int n;
    int fehler = 0;
    while ((n = vfs_read(fd_in, puffer, sizeof(puffer))) > 0) {
        timer_lebenszeichen();   /* langes Kopieren != Haenger (Notbremse, timer.c) */
        if (vfs_write(fd_out, puffer, (size_t)n) != n) { fehler = 1; break; }
    }
    if (n < 0) fehler = 1;

    vfs_close(fd_in);
    vfs_close(fd_out);
    return fehler ? -1 : 0;
}

/* "<laufwerk>:\<a>" bzw. "<laufwerk>:\<a>\<b>" von Hand zusammensetzen —
 * kein sprintf() in diesem Freestanding-Kernel (wie ueberall sonst im
 * Projekt, siehe installer_copy.c). */
static void pfad2(char laufwerk, const char* a, char* out) {
    int p = 0;
    out[p++] = laufwerk;
    out[p++] = ':';
    out[p++] = '\\';
    int i = 0;
    while (a[i] && p < PFAD_PUFFER - 1) out[p++] = a[i++];
    out[p] = 0;
}

static void pfad3(char laufwerk, const char* a, const char* b, char* out) {
    int p = 0;
    out[p++] = laufwerk;
    out[p++] = ':';
    out[p++] = '\\';
    int i = 0;
    while (a[i] && p < PFAD_PUFFER - 2) out[p++] = a[i++];
    out[p++] = '\\';
    i = 0;
    while (b[i] && p < PFAD_PUFFER - 1) out[p++] = b[i++];
    out[p] = 0;
}

static void pfad4(char laufwerk, const char* a, const char* b, const char* c, char* out) {
    int p = 0;
    out[p++] = laufwerk;
    out[p++] = ':';
    out[p++] = '\\';
    int i = 0;
    while (a[i] && p < PFAD_PUFFER - 3) out[p++] = a[i++];
    out[p++] = '\\';
    i = 0;
    while (b[i] && p < PFAD_PUFFER - 2) out[p++] = b[i++];
    out[p++] = '\\';
    i = 0;
    while (c[i] && p < PFAD_PUFFER - 1) out[p++] = c[i++];
    out[p] = 0;
}

static int datei_enthaelt_utf16(const char* pfad, const char* name) {
    int treffer = 0;
    uint32_t len = 0;
    while (name[len]) len++;
    len *= 2;
    struct vfs_dirent d;
    if (vfs_stat(pfad, &d) != 0 || d.size == 0 || d.size > 8u * 1024u * 1024u) return 0;
    uint8_t* p = (uint8_t*)kmalloc(d.size);
    int fd = p ? vfs_open(pfad) : -1;
    if (fd >= 0) {
        uint32_t n = 0; int g;
        while (n < d.size && (g = vfs_read(fd, p + n, d.size - n)) > 0) n += (uint32_t)g;
        vfs_close(fd);
        for (uint32_t i = 0; !treffer && i + len <= n; i++) {
            uint32_t k = 0;
            while (k < len && p[i + k] == ((k & 1) ? 0 : (uint8_t)name[k / 2])) k++;
            treffer = k == len;
        }
    }
    if (p) kfree(p);
    return treffer;
}

int win95os_efi_art(const char* pfad) {
    if (datei_enthaelt_utf16(pfad, "Win95OS Bootmanager")) return WIN95OS_EFI_MANAGER;
    if (datei_enthaelt_utf16(pfad, "SETBOOT.REQ gefunden")) return WIN95OS_EFI_LADER;
    return WIN95OS_EFI_FREMD;
}

int win95os_lader_setzt_reihenfolge(const char* pfad) {
    return datei_enthaelt_utf16(pfad, "Boot-Reihenfolge: Win95OS");
}

int installer_bootfaehig_machen(char ziel_laufwerk, int* out_fallback_kopiert,
                                 int* out_fallback_konflikt) {
    if (out_fallback_kopiert)  *out_fallback_kopiert = 0;
    if (out_fallback_konflikt) *out_fallback_konflikt = 0;

    char efi_ordner[PFAD_PUFFER];       /* "<L>:\EFI" */
    char win95os_ordner[PFAD_PUFFER];   /* "<L>:\EFI\WIN95OS" */
    char ziel_bootx64[PFAD_PUFFER];     /* "<L>:\EFI\WIN95OS\BOOTX64.EFI" */
    char ziel_bootmgr[PFAD_PUFFER];     /* "<L>:\EFI\WIN95OS\BOOTMGR.EFI" */
    char ziel_marker[PFAD_PUFFER];      /* "<L>:\EFI\WIN95OS\SETBOOT.REQ" */

    pfad2(ziel_laufwerk, "EFI", efi_ordner);
    pfad3(ziel_laufwerk, "EFI", "WIN95OS", win95os_ordner);
    pfad4(ziel_laufwerk, "EFI", "WIN95OS", "BOOTX64.EFI", ziel_bootx64);
    pfad4(ziel_laufwerk, "EFI", "WIN95OS", "BOOTMGR.EFI", ziel_bootmgr);
    pfad4(ziel_laufwerk, "EFI", "WIN95OS", "SETBOOT.REQ", ziel_marker);

    /* vfs_mkdir() ist nicht rekursiv (siehe vfs.c:vfs_mkdir_impl —
     * verlangt eine bereits vorhandene Elternebene), deshalb Ebene fuer
     * Ebene: erst EFI\, dann EFI\WIN95OS\. Beide koennen von einer
     * vorigen, unvollstaendig abgebrochenen Installation schon existieren
     * — deshalb jeweils nur anlegen, wenn noch nicht vorhanden (wie
     * installer_copy.c es an jeder Stelle handhabt). */
    if (!vfs_exists(efi_ordner) && vfs_mkdir(efi_ordner) != 0) return -1;
    if (!vfs_exists(win95os_ordner) && vfs_mkdir(win95os_ordner) != 0) return -1;

    if (kopiere_datei_einfach(QUELLE_BOOTX64, ziel_bootx64) != 0) return -1;

    /* Pruefsumme des Loaders mitkopieren (Best effort: fehlt sie, startet der Bootmanager
     * den Loader einfach ungeprueft; ein Kopierfehler hier ist deshalb nicht fatal). */
    if (vfs_exists(QUELLE_BOOTX64_SUM)) {
        char ziel_sum[PFAD_PUFFER];
        pfad4(ziel_laufwerk, "EFI", "WIN95OS", "BOOTX64.SUM", ziel_sum);
        kopiere_datei_einfach(QUELLE_BOOTX64_SUM, ziel_sum);
    }

    /* Bootmanager-Schritt 6: BOOTMGR.EFI genauso verbindlich wie
     * BOOTX64.EFI selbst — der spaeter (in bootx64.c,
     * process_setboot_request()) angelegte NVRAM-Eintrag zeigt auf
     * GENAU diese Datei. Fehlt sie, zeigt der Eintrag ins Leere; deshalb
     * hier kein Best-effort, sondern derselbe harte Fehlerfall wie oben. */
    if (kopiere_datei_einfach(QUELLE_BOOTMGR, ziel_bootmgr) != 0) return -1;
    /* Pruefsumme des Bootmanagers (Best effort wie bei BOOTX64.SUM): der Loader prueft sie beim Start. */
    if (vfs_exists(QUELLE_BOOTMGR_SUM)) {
        char ziel_msum[PFAD_PUFFER];
        pfad4(ziel_laufwerk, "EFI", "WIN95OS", "BOOTMGR.SUM", ziel_msum);
        kopiere_datei_einfach(QUELLE_BOOTMGR_SUM, ziel_msum);
    }

    /* SETBOOT.REQ: nur die Existenz ist das Signal fuer den Bootloader,
     * der Inhalt ist voellig belanglos — deshalb leer angelegt. */
    if (vfs_exists(ziel_marker)) vfs_delete(ziel_marker);
    if (vfs_create(ziel_marker) != 0) return -1;

    /* Rueckfallebene: der Loader auch am firmware-weiten Standardpfad EFI\BOOT\BOOTX64.EFI - nur wenn dort
     * nichts oder ein eigenes Startprogramm liegt (siehe installer_boot.h). Ein Fehlschlag ist nicht fatal. */
    char efi_boot_ordner[PFAD_PUFFER];  /* "<L>:\EFI\BOOT" */
    char ziel_fallback[PFAD_PUFFER];    /* "<L>:\EFI\BOOT\BOOTX64.EFI" */
    pfad3(ziel_laufwerk, "EFI", "BOOT", efi_boot_ordner);
    pfad4(ziel_laufwerk, "EFI", "BOOT", "BOOTX64.EFI", ziel_fallback);

    if (vfs_exists(ziel_fallback) && win95os_efi_art(ziel_fallback) == WIN95OS_EFI_FREMD) {
        if (out_fallback_konflikt) *out_fallback_konflikt = 1;
    } else {
        if (!vfs_exists(efi_boot_ordner)) vfs_mkdir(efi_boot_ordner);
        if (kopiere_datei_einfach(QUELLE_BOOTX64, ziel_fallback) == 0) {
            if (out_fallback_kopiert) *out_fallback_kopiert = 1;
        }
        /* Scheitert dieser Rueckfall (z.B. weil EFI\BOOT\ nicht angelegt
         * werden konnte), bleibt das absichtlich folgenlos fuer den
         * Rueckgabewert — siehe Doc-Kommentar in installer_boot.h. */
    }

    return 0;
}

/* ─── Pruefung der Kopie (siehe installer_boot.h) ─── */

/* Groesse + CRC-32 einer Datei, blockweise gelesen (kernel.bin ist mehrere MB gross). */
static int datei_summe_berechnen(const char* pfad, struct ps_summe* s) {
    static uint8_t puf[16384];
    int fd = vfs_open(pfad);
    if (fd < 0) return -1;
    unsigned crc = 0xFFFFFFFFu;
    unsigned long long n = 0;
    int r;
    while ((r = vfs_read(fd, puf, sizeof(puf))) > 0) {
        timer_lebenszeichen();
        crc = ps_crc_teil(crc, puf, (unsigned long long)r);
        n += (unsigned long long)r;
    }
    vfs_close(fd);
    if (r < 0) return -1;
    s->groesse = n;
    s->crc = ~crc;
    return 0;
}

/* Eine Datei gegen ihre .SUM auf dem Ziel pruefen.
 * quelle_sum: die Summe auf dem Live-Medium (gibt es sie dort nicht, ist nichts zu pruefen). */
static void ein_paar_pruefen(const char* quelle_sum, const char* ziel_datei, const char* ziel_sum,
                             const char* anzeige_datei, const char* anzeige_sum,
                             struct installer_pruefung* out) {
    if (!vfs_exists(quelle_sum)) return;              /* Medium ohne Summe: nichts zu pruefen */
    if (out->abweichung) return;                       /* erste Abweichung genuegt fuer die Meldung */

    uint8_t text[96];
    int fd = vfs_open(ziel_sum);
    int n = -1;
    if (fd >= 0) { n = vfs_read(fd, text, sizeof(text)); vfs_close(fd); }
    struct ps_summe soll = {0, 0}, ist = {0, 0};
    if (n <= 0 || !ps_parse((const char*)text, (unsigned long long)n, &soll)) {
        out->abweichung = 1;                           /* Summe nicht (lesbar) mitkopiert */
        text_kopieren_klein(out->datei, anzeige_sum, sizeof(out->datei));
        return;
    }
    if (datei_summe_berechnen(ziel_datei, &ist) != 0 || ist.groesse != soll.groesse || ist.crc != soll.crc) {
        out->abweichung = 1;
        text_kopieren_klein(out->datei, anzeige_datei, sizeof(out->datei));
        return;
    }
    out->geprueft++;
}

void installer_kopie_pruefen(char ziel_laufwerk, struct installer_pruefung* out) {
    installer_kopie_pruefen_getrennt(ziel_laufwerk, ziel_laufwerk, out);
}

/* Installationsart "EFI + exFAT": Kernel auf kern_laufwerk (exFAT), Loader/Bootmanager auf efi_laufwerk */
void installer_kopie_pruefen_getrennt(char ziel_laufwerk, char efi_laufwerk, struct installer_pruefung* out) {
    out->geprueft = 0;
    out->abweichung = 0;
    out->datei[0] = 0;

    char kernel[PFAD_PUFFER], kernel_sum[PFAD_PUFFER], loader[PFAD_PUFFER], loader_sum[PFAD_PUFFER];
    pfad2(ziel_laufwerk, "KERNEL.BIN", kernel);
    pfad2(ziel_laufwerk, "KERNEL.SUM", kernel_sum);
    pfad4(efi_laufwerk, "EFI", "WIN95OS", "BOOTX64.EFI", loader);
    pfad4(efi_laufwerk, "EFI", "WIN95OS", "BOOTX64.SUM", loader_sum);

    ein_paar_pruefen("C:\\KERNEL.SUM", kernel, kernel_sum, "KERNEL.BIN", "KERNEL.SUM", out);
    ein_paar_pruefen(QUELLE_BOOTX64_SUM, loader, loader_sum, "BOOTX64.EFI", "BOOTX64.SUM", out);

    char mgr[PFAD_PUFFER], mgr_sum[PFAD_PUFFER];
    pfad4(efi_laufwerk, "EFI", "WIN95OS", "BOOTMGR.EFI", mgr);
    pfad4(efi_laufwerk, "EFI", "WIN95OS", "BOOTMGR.SUM", mgr_sum);
    ein_paar_pruefen(QUELLE_BOOTMGR_SUM, mgr, mgr_sum, "BOOTMGR.EFI", "BOOTMGR.SUM", out);
}
