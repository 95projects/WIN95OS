/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
#include "wiederherstellung.h"
#include "vfs.h"
#include "fat32.h"
#include "timer.h"
#include "power.h"
#include "systemklaenge.h"
#include "../include/boot_info.h"
#include "string.h"
#include "wm.h"
#include "sicherung_erw.h"

extern struct boot_info* global_boot_info;

#define PFAD_CFG        "C:\\EFI\\WIN95OS\\WIEDERH.CFG"
#define PFAD_ZAEHLER    "C:\\EFI\\WIN95OS\\STARTZAEHLER.DAT"
#define PFAD_ERWSTART   "C:\\EFI\\WIN95OS\\ERWSTART.REQ"
#define PFAD_KERNEL     "C:\\kernel.bin"
#define PFAD_BOOT       "C:\\EFI\\WIN95OS\\BOOTX64.EFI"
#define DIR_SICHERUNG   "C:\\WIN95OS\\SICHERUNG"
#define S_KERNEL        "C:\\WIN95OS\\SICHERUNG\\KERNEL.BIN"
#define S_KERNEL_NEU    "C:\\WIN95OS\\SICHERUNG\\KERNEL.NEU"
#define S_BOOT          "C:\\WIN95OS\\SICHERUNG\\BOOTX64.EFI"
#define S_BOOT_NEU      "C:\\WIN95OS\\SICHERUNG\\BOOTX64.NEU"
#define S_STAND         "C:\\WIN95OS\\SICHERUNG\\STAND.DAT"

static int datei_schreiben_klein(const char* pfad, const void* d, uint32_t n) {
    vfs_delete(pfad);
    if (vfs_create(pfad) != 0) return -1;
    int fd = vfs_open(pfad);
    if (fd < 0) return -1;
    int w = vfs_write(fd, d, n);
    vfs_close(fd);
    return (w == (int)n) ? 0 : -1;
}

uint8_t wh_cfg_laden(void) {
    int fd = vfs_open(PFAD_CFG);
    if (fd < 0) return 0;   /* Standard: alles AUS */
    uint8_t b = 0;
    if (vfs_read(fd, &b, 1) != 1) b = 0;
    vfs_close(fd);
    return b & (WH_AUTO_SICHERN | WH_AUTO_REPARATUR);
}

int wh_cfg_speichern(uint8_t cfg) {
    vfs_mkdir("C:\\EFI");
    vfs_mkdir("C:\\EFI\\WIN95OS");
    return datei_schreiben_klein(PFAD_CFG, &cfg, 1);
}

/* ── Sicherung als Hintergrundauftrag ──
 * Ein 4-MB-Kernel am Stueck zu kopieren wuerde die Oberflaeche je nach
 * Laufwerk Sekunden bis Minuten einfrieren (im Emulator ~2,5 min). Darum
 * kopiert wh_tick() pro Aufruf nur einen kleinen Block. */

#define WH_BLOCK 8192

enum { J_AUS, J_KERNEL, J_BOOT };

static int      job = J_AUS;
static int      job_ein = -1, job_aus = -1;
static uint32_t job_gesamt, job_fertig;
static int      job_ergebnis = 1;          /* 1 = noch keiner gelaufen, 0 = ok, -1 = Fehler */
static struct vfs_dirent job_kernel_info;

static void job_abbrechen(int fehler) {
    if (job_ein >= 0) vfs_close(job_ein);
    if (job_aus >= 0) vfs_close(job_aus);
    job_ein = job_aus = -1;
    if (fehler) {
        if (job == J_KERNEL) vfs_delete(S_KERNEL_NEU);
        else if (job == J_BOOT) vfs_delete(S_BOOT_NEU);
    }
    job = J_AUS;
    job_ergebnis = fehler ? -1 : 0;
    wm_mark_dirty();
}

static int job_datei_oeffnen(const char* von, const char* neu) {
    struct vfs_dirent e;
    if (vfs_stat(von, &e) != 0) return -1;
    job_ein = vfs_open(von);
    if (job_ein < 0) return -1;
    vfs_delete(neu);
    if (vfs_create(neu) != 0) { vfs_close(job_ein); job_ein = -1; return -1; }
    job_aus = vfs_open(neu);
    if (job_aus < 0) { vfs_close(job_ein); job_ein = -1; return -1; }
    job_gesamt = e.size;
    job_fertig = 0;
    return 0;
}

int wh_sicherung_starten(void) {
    if (job != J_AUS) return 0;   /* laeuft schon */
    if (!vfs_laufwerk_beschreibbar('C')) { job_ergebnis = -1; return -1; }
    if (vfs_stat(PFAD_KERNEL, &job_kernel_info) != 0) { job_ergebnis = -1; return -1; }
    vfs_mkdir("C:\\WIN95OS");
    vfs_mkdir(DIR_SICHERUNG);
    job = J_KERNEL;
    if (job_datei_oeffnen(PFAD_KERNEL, S_KERNEL_NEU) != 0) { job_abbrechen(1); return -1; }
    job_ergebnis = 1;
    wm_mark_dirty();
    return 0;
}

int wh_sicherung_laeuft(void) { return job != J_AUS; }
int wh_sicherung_ergebnis(void) { return job_ergebnis; }
int wh_sicherung_prozent(void) {
    if (job == J_AUS) return job_ergebnis == 0 ? 100 : 0;
    if (!job_gesamt) return 0;
    return (int)(((uint64_t)job_fertig * 100) / job_gesamt);
}

#define S_KERNEL_SUM    "C:\\WIN95OS\\SICHERUNG\\KERNEL.SUM"
#define S_BOOT_SUM      "C:\\WIN95OS\\SICHERUNG\\BOOTX64.SUM"

/* Eine (winzige) .SUM-Datei in die Sicherung uebernehmen. */
static void summe_sichern(const char* quelle, const char* ziel) {
    uint8_t buf[96];
    int fd = vfs_open(quelle);
    if (fd < 0) { if (vfs_exists(ziel)) vfs_delete(ziel); return; }
    int n = vfs_read(fd, buf, sizeof(buf));
    vfs_close(fd);
    if (n > 0) datei_schreiben_klein(ziel, buf, (uint32_t)n);
}

struct wh_stand { uint32_t kernel_groesse; uint16_t kernel_datum; uint16_t kernel_zeit; };

static void job_schritt(void) {
    static uint8_t puf[WH_BLOCK];
    int alt = wh_sicherung_prozent();
    int n = vfs_read(job_ein, puf, sizeof(puf));
    if (n < 0) { job_abbrechen(1); return; }
    if (n > 0) {
        if (vfs_write(job_aus, puf, (size_t)n) != n) { job_abbrechen(1); return; }
        job_fertig += (uint32_t)n;
        if (wh_sicherung_prozent() != alt) wm_mark_dirty();
        return;
    }
    /* Datei fertig: Handles zu, altes Ziel loeschen, Hilfsnamen umbenennen. */
    vfs_close(job_ein); vfs_close(job_aus);
    job_ein = job_aus = -1;
    if (job == J_KERNEL) {
        vfs_delete(S_KERNEL);
        if (vfs_rename(S_KERNEL_NEU, "KERNEL.BIN") != 0) { job_abbrechen(1); return; }
        if (vfs_exists(PFAD_BOOT)) {
            job = J_BOOT;
            if (job_datei_oeffnen(PFAD_BOOT, S_BOOT_NEU) != 0) { job_abbrechen(1); return; }
            return;
        }
    } else {
        vfs_delete(S_BOOT);
        if (vfs_rename(S_BOOT_NEU, "BOOTX64.EFI") != 0) { job_abbrechen(1); return; }
    }
    /* Pruefsummen (boot/pruefsumme.h) mitsichern; ohne Quelle eine alte Sicherungs-Summe
     * entfernen, sonst meldete der Loader spaeter einen falschen Alarm. */
    summe_sichern("C:\\kernel.sum", S_KERNEL_SUM);
    summe_sichern("C:\\EFI\\WIN95OS\\BOOTX64.SUM", S_BOOT_SUM);
    struct wh_stand st = { job_kernel_info.size, job_kernel_info.date, job_kernel_info.time };
    int r = datei_schreiben_klein(S_STAND, &st, sizeof(st));
    job = J_AUS;
    job_abbrechen(r != 0);
}

static int stand_lesen(struct wh_stand* st) {
    int fd = vfs_open(S_STAND);
    if (fd < 0) return 0;
    int n = vfs_read(fd, st, sizeof(*st));
    vfs_close(fd);
    return n == (int)sizeof(*st);
}

static void zahl2(char* o, int* p, unsigned v) { o[(*p)++] = (char)('0' + (v / 10) % 10); o[(*p)++] = (char)('0' + v % 10); }

int wh_sicherung_vorhanden(char* datum_out) {
    if (!vfs_exists(S_KERNEL)) return 0;
    if (datum_out) {
        datum_out[0] = 0;
        struct wh_stand st;
        if (stand_lesen(&st)) {
            int p = 0;
            unsigned tag = st.kernel_datum & 0x1F, mon = (st.kernel_datum >> 5) & 0xF;
            unsigned jahr = 1980u + (st.kernel_datum >> 9);
            unsigned std = st.kernel_zeit >> 11, min = (st.kernel_zeit >> 5) & 0x3F;
            zahl2(datum_out, &p, tag); datum_out[p++] = '.';
            zahl2(datum_out, &p, mon); datum_out[p++] = '.';
            zahl2(datum_out, &p, jahr / 100); zahl2(datum_out, &p, jahr % 100);
            datum_out[p++] = ' ';
            zahl2(datum_out, &p, std); datum_out[p++] = ':'; zahl2(datum_out, &p, min);
            datum_out[p] = 0;
        }
    }
    return 1;
}

int wh_via_bootmanager(void) {
    return global_boot_info && (global_boot_info->boot_flags & BF_VIA_BOOTMGR);
}

int wh_neustart_in(char art) {
    if (!vfs_laufwerk_beschreibbar('C')) return -1;
    vfs_mkdir("C:\\EFI");
    vfs_mkdir("C:\\EFI\\WIN95OS");
    if (datei_schreiben_klein(PFAD_ERWSTART, &art, 1) != 0) return -1;
    systemklang_abspielen_und_warten(SYSTEMKLANG_HERUNTERFAHREN);
    power_reboot();
    return -1;
}

void wh_tick(void) {
    static int erledigt = 0;
    if (job != J_AUS) job_schritt();
    sicherung_erw_tick();
    if (erledigt) return;
    if (timer_get_ticks() < 3000) return;   /* ~30 s nach dem Start gilt der Start als gelungen */
    erledigt = 1;
    if (!vfs_laufwerk_beschreibbar('C')) return;

    if (vfs_exists(PFAD_ZAEHLER)) {   /* Fehlstart-Zaehler des Bootmanagers zuruecksetzen */
        uint8_t null = 0;
        datei_schreiben_klein(PFAD_ZAEHLER, &null, 1);
    }

    if ((wh_cfg_laden() & WH_AUTO_SICHERN)
        && global_boot_info && !(global_boot_info->boot_flags & BF_AUS_SICHERUNG)) {
        struct vfs_dirent ke;
        struct wh_stand st;
        int aktuell = vfs_stat(PFAD_KERNEL, &ke) == 0 && stand_lesen(&st)
                      && st.kernel_groesse == ke.size && st.kernel_datum == ke.date && st.kernel_zeit == ke.time
                      && vfs_exists(S_KERNEL);
        if (!aktuell) wh_sicherung_starten();
    }
}
