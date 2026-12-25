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
#include "rtc.h"
#include "version.h"
#include "../boot/pruefsumme.h"

extern struct boot_info* global_boot_info;

#define PFAD_CFG        "C:\\EFI\\WIN95OS\\WIEDERH.CFG"
#define PFAD_ZAEHLER    "C:\\EFI\\WIN95OS\\STARTZAEHLER.DAT"
#define PFAD_ERWSTART   "C:\\EFI\\WIN95OS\\ERWSTART.REQ"
#define PFAD_KERNEL     "C:\\kernel.bin"
#define PFAD_BOOT       "C:\\EFI\\WIN95OS\\BOOTX64.EFI"
#define DIR_SICHERUNG   "C:\\WIN95OS\\SICHERUNG"

/* Versionsmarke: Sicherung und Bootmanager lesen daraus die Version eines KERNEL.BIN (sicherung_ordner.h). */
__attribute__((used)) static const char versionsmarke[] = "W95VERSION:" WIN95OS_VERSION;

struct wh_stand { uint32_t kernel_groesse; uint16_t kernel_datum; uint16_t kernel_zeit; };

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

/* Der Kernel ist inzwischen rund 46 MB gross: grosse Bloecke, und je Durchlauf der Hauptschleife so viele, wie in
 * WH_SCHEIBE Ticks (10 ms) passen - die Oberflaeche bleibt bedienbar, die Kopie ist in Sekunden statt Minuten fertig. */
#define WH_BLOCK   65536
#define WH_SCHEIBE 3

/* J_Z_*: Sicherung zurueckspielen (auf das laufende System); J_PRUEF: Staende pruefen (nur lesen) */
enum { J_AUS, J_KERNEL, J_BOOT, J_Z_KERNEL, J_Z_BOOT, J_PRUEF };
#define Z_KERNEL_NEU "C:\\KERNEL.NEU"
#define Z_BOOT_NEU   "C:\\EFI\\WIN95OS\\BOOTX64.NEU"

static int      job = J_AUS, job_art;
static int      job_ein = -1, job_aus = -1;
static uint32_t job_gesamt, job_fertig, job_crc;
static int      job_ergebnis = 1;          /* 1 = noch keiner gelaufen, 0 = ok, -1 = Fehler */
static int      pruef_stand, pruef_datei;
static struct vfs_dirent job_kernel_info;
static struct wh_gen     job_gen;          /* Stand, der gerade angelegt bzw. zurueckgespielt wird */
static struct sg_vsuche  job_version;

/* Eine (winzige) .SUM-Datei uebernehmen; ohne Quelle eine alte (nun falsche) Summe entfernen. */
static void summe_sichern(const char* quelle, const char* ziel) {
    uint8_t buf[96];
    int fd = vfs_open(quelle);
    if (fd < 0) { if (vfs_exists(ziel)) vfs_delete(ziel); return; }
    int n = vfs_read(fd, buf, sizeof(buf));
    vfs_close(fd);
    if (n > 0) datei_schreiben_klein(ziel, buf, (uint32_t)n);
}

/* ── Sicherungsstaende ── */

/* out: <Laufwerk>:\WIN95OS\SICHERUNG[\<name>][\<datei>] */
void wh_gen_pfad(char lw, const struct wh_gen* g, const char* datei, char* out) {
    int p = 0;
    out[p++] = lw;
    for (const char* a = ":\\WIN95OS\\SICHERUNG"; *a; a++) out[p++] = *a;
    if (g && g->name[0]) { out[p++] = '\\'; for (const char* a = g->name; *a; a++) out[p++] = *a; }
    if (datei) { out[p++] = '\\'; while (*datei) out[p++] = *datei++; }
    out[p] = 0;
}

static int text_lesen(const char* pfad, char* out, int max) {
    int fd = vfs_open(pfad);
    if (fd < 0) { out[0] = 0; return 0; }
    int n = vfs_read(fd, out, (uint32_t)(max - 1));
    vfs_close(fd);
    if (n < 0) n = 0;
    while (n > 0 && (out[n - 1] == '\r' || out[n - 1] == '\n' || out[n - 1] == ' ')) n--;
    out[n] = 0;
    return n;
}

static void zahl2(char* o, int* p, unsigned v) { o[(*p)++] = (char)('0' + (v / 10) % 10); o[(*p)++] = (char)('0' + v % 10); }

/* "TT.MM.JJJJ hh:mm" aus dem Ordnernamen bzw. (alte Sicherung) aus STAND.DAT */
static void gen_beschriften(char lw, struct wh_gen* g) {
    char pfad[160];
    g->datum[0] = 0;
    if (g->name[0]) {
        const char* n = g->name + 10;   /* JJJJ-MM-TT_hh-mm-ss */
        const int von[16] = { 8, 9, -1, 5, 6, -1, 0, 1, 2, 3, -2, 11, 12, -3, 14, 15 };
        for (int i = 0; i < 16; i++)
            g->datum[i] = von[i] >= 0 ? n[von[i]] : (von[i] == -1 ? '.' : (von[i] == -2 ? ' ' : ':'));
        g->datum[16] = 0;
    } else {
        struct wh_stand st;
        wh_gen_pfad(lw, g, "STAND.DAT", pfad);
        int fd = vfs_open(pfad);
        if (fd >= 0) {
            if (vfs_read(fd, &st, sizeof(st)) == (int)sizeof(st)) {
                int p = 0;
                unsigned jahr = 1980u + (st.kernel_datum >> 9);
                zahl2(g->datum, &p, st.kernel_datum & 0x1F); g->datum[p++] = '.';
                zahl2(g->datum, &p, (st.kernel_datum >> 5) & 0xF); g->datum[p++] = '.';
                zahl2(g->datum, &p, jahr / 100); zahl2(g->datum, &p, jahr % 100); g->datum[p++] = ' ';
                zahl2(g->datum, &p, st.kernel_zeit >> 11); g->datum[p++] = ':';
                zahl2(g->datum, &p, (st.kernel_zeit >> 5) & 0x3F);
                g->datum[p] = 0;
            }
            vfs_close(fd);
        }
    }
    wh_gen_pfad(lw, g, "VERSION.TXT", pfad);
    text_lesen(pfad, g->version, sizeof(g->version));
    g->pruef = 0;
}

static int name_ist_stand(const char* n) {
    int i = 0;
    while (i < SG_NAME_N && n[i] && sg_zeichen_passt(i, (unsigned char)n[i])) i++;
    return i == SG_NAME_N && !n[i];
}

int wh_generationen(char lw, struct wh_gen* g, int max) {
    char pfad[160];
    int n = 0;
    wh_gen_pfad(lw, 0, 0, pfad);
    int dh = vfs_opendir(pfad);
    if (dh < 0) return 0;
    struct vfs_dirent e;
    while (vfs_readdir(dh, &e) == 0) {
        if (!(e.attributes & VFS_ATTR_DIRECTORY) || !name_ist_stand(e.name)) continue;
        struct wh_gen neu;
        int i = 0; for (; i < SG_NAME_N; i++) neu.name[i] = e.name[i];
        neu.name[i] = 0;
        int pos = 0;
        while (pos < n && strcmp(neu.name + 10, g[pos].name + 10) < 0) pos++;
        if (pos >= max) continue;
        if (n < max) n++;
        for (int j = n - 1; j > pos; j--) g[j] = g[j - 1];
        g[pos] = neu;
    }
    vfs_closedir(dh);
    int k = 0;   /* nur vollstaendige Staende (mit KERNEL.BIN) */
    for (int i = 0; i < n; i++) {
        wh_gen_pfad(lw, &g[i], "KERNEL.BIN", pfad);
        if (vfs_exists(pfad)) g[k++] = g[i];
    }
    n = k;
    if (n < max) {
        g[n].name[0] = 0;
        wh_gen_pfad(lw, &g[n], "KERNEL.BIN", pfad);
        if (vfs_exists(pfad)) n++;
    }
    for (int i = 0; i < n; i++) gen_beschriften(lw, &g[i]);
    return n;
}

/* Liste fuer die Oberflaeche: hoechstens einmal je Sekunde neu lesen (nicht bei jedem Zeichnen). */
static struct wh_gen gen[WH_GEN_MAX];
static int gen_n;
static uint64_t gen_zeit;
static int gen_gueltig;

int wh_staende(const struct wh_gen** out) {
    if (job == J_AUS && (!gen_gueltig || timer_get_ticks() - gen_zeit > 100)) {
        uint8_t pruef[WH_GEN_MAX]; char alt[WH_GEN_MAX][32]; int an = gen_n;
        for (int i = 0; i < an; i++) { pruef[i] = gen[i].pruef; memcpy(alt[i], gen[i].name, 32); }
        gen_n = wh_generationen('C', gen, WH_GEN_MAX);
        for (int i = 0; i < gen_n; i++)
            for (int j = 0; j < an; j++) if (!strcmp(gen[i].name, alt[j])) gen[i].pruef = pruef[j];
        gen_zeit = timer_get_ticks();
        gen_gueltig = 1;
    }
    *out = gen;
    return gen_n;
}

/* ── Auftraege im Hintergrund ── */

static void job_abbrechen(int fehler);

static void stand_loeschen(const struct wh_gen* g) {
    static const char* const dateien[] = { "KERNEL.BIN", "KERNEL.NEU", "KERNEL.SUM", "BOOTX64.EFI", "BOOTX64.NEU",
                                           "BOOTX64.SUM", "STAND.DAT", "VERSION.TXT" };
    char pfad[160];
    for (unsigned i = 0; i < sizeof(dateien) / sizeof(dateien[0]); i++) {
        wh_gen_pfad('C', g, dateien[i], pfad);
        if (vfs_exists(pfad)) vfs_delete(pfad);
    }
    if (g->name[0]) { wh_gen_pfad('C', g, 0, pfad); vfs_delete(pfad); }   /* nur wenn leer */
}

static void job_abbrechen(int fehler) {
    if (job_ein >= 0) vfs_close(job_ein);
    if (job_aus >= 0) vfs_close(job_aus);
    job_ein = job_aus = -1;
    if (fehler) {
        if (job == J_KERNEL || job == J_BOOT) stand_loeschen(&job_gen);   /* halber Stand */
        else if (job == J_Z_KERNEL) vfs_delete(Z_KERNEL_NEU);
        else if (job == J_Z_BOOT) vfs_delete(Z_BOOT_NEU);
    }
    job = J_AUS;
    job_ergebnis = fehler ? -1 : 0;
    gen_gueltig = 0;
    wm_mark_dirty();
}

static int job_lesen_oeffnen(const char* von) {
    struct vfs_dirent e;
    if (vfs_stat(von, &e) != 0) return -1;
    job_ein = vfs_open(von);
    if (job_ein < 0) return -1;
    job_gesamt = e.size;
    job_fertig = 0;
    job_crc = 0xFFFFFFFFu;
    return 0;
}

static int job_datei_oeffnen(const char* von, const char* neu) {
    if (job_lesen_oeffnen(von) != 0) return -1;
    vfs_delete(neu);
    if (vfs_create(neu) != 0) { vfs_close(job_ein); job_ein = -1; return -1; }
    job_aus = vfs_open(neu);
    if (job_aus < 0) { vfs_close(job_ein); job_ein = -1; return -1; }
    return 0;
}

static int summe_schreiben(const char* datei) {
    struct ps_summe su = { job_fertig, ~job_crc };
    char z[64];
    int n = ps_format(&su, z);
    char pfad[160];
    wh_gen_pfad('C', &job_gen, datei, pfad);
    return datei_schreiben_klein(pfad, z, (uint32_t)n);
}

int wh_sicherung_starten(void) {
    if (job != J_AUS) return 0;   /* laeuft schon */
    job_art = WH_ART_SICHERN;
    if (!vfs_laufwerk_beschreibbar('C') || vfs_stat(PFAD_KERNEL, &job_kernel_info) != 0) { job_ergebnis = -1; return -1; }
    struct rtc_time t;
    rtc_read(&t);
    int p = 0;
    for (const char* a = "Sicherung_"; *a; a++) job_gen.name[p++] = *a;
    zahl2(job_gen.name, &p, t.year / 100u); zahl2(job_gen.name, &p, t.year % 100u); job_gen.name[p++] = '-';
    zahl2(job_gen.name, &p, t.month); job_gen.name[p++] = '-'; zahl2(job_gen.name, &p, t.day); job_gen.name[p++] = '_';
    zahl2(job_gen.name, &p, t.hours); job_gen.name[p++] = '-'; zahl2(job_gen.name, &p, t.minutes); job_gen.name[p++] = '-';
    zahl2(job_gen.name, &p, t.seconds); job_gen.name[p] = 0;
    char ordner[160], ziel[160];
    vfs_mkdir("C:\\WIN95OS");
    vfs_mkdir(DIR_SICHERUNG);
    wh_gen_pfad('C', &job_gen, 0, ordner);
    vfs_mkdir(ordner);
    wh_gen_pfad('C', &job_gen, "KERNEL.NEU", ziel);
    memset(&job_version, 0, sizeof(job_version));
    job = J_KERNEL;
    if (job_datei_oeffnen(PFAD_KERNEL, ziel) != 0) { job_abbrechen(1); return -1; }
    job_ergebnis = 1;
    wm_mark_dirty();
    return 0;
}

int wh_zurueckspielen_starten(const char* name) {
    if (job != J_AUS) return -1;
    job_art = WH_ART_ZURUECK;
    int i = 0; for (; name[i] && i < 31; i++) job_gen.name[i] = name[i];
    job_gen.name[i] = 0;
    char von[160];
    wh_gen_pfad('C', &job_gen, "KERNEL.BIN", von);
    if (!vfs_laufwerk_beschreibbar('C') || !vfs_exists(von)) { job_ergebnis = -1; return -1; }
    job = J_Z_KERNEL;
    if (job_datei_oeffnen(von, Z_KERNEL_NEU) != 0) { job_abbrechen(1); return -1; }
    job_ergebnis = 1;
    wm_mark_dirty();
    return 0;
}

/* Naechste Datei der Pruefung oeffnen; 0 = laeuft weiter, sonst ist alles geprueft. */
static int pruef_naechste(void) {
    char pfad[160];
    for (; pruef_stand < gen_n; pruef_stand++, pruef_datei = 0) {
        for (; pruef_datei < 2; pruef_datei++) {
            wh_gen_pfad('C', &gen[pruef_stand], pruef_datei ? "BOOTX64.EFI" : "KERNEL.BIN", pfad);
            if (!vfs_exists(pfad)) continue;
            if (job_lesen_oeffnen(pfad) == 0) return 0;
            gen[pruef_stand].pruef = WH_PRUEF_KAPUTT;
        }
    }
    return 1;
}

int wh_pruefen_starten(void) {
    if (job != J_AUS) return -1;
    const struct wh_gen* g;
    gen_gueltig = 0;
    if (wh_staende(&g) == 0) return -1;
    for (int i = 0; i < gen_n; i++) gen[i].pruef = 0;
    job_art = WH_ART_PRUEFEN;
    pruef_stand = 0; pruef_datei = 0;
    job_ergebnis = 1;
    job = J_PRUEF;
    if (pruef_naechste()) job_abbrechen(0);
    wm_mark_dirty();
    return 0;
}

int wh_auftrag_art(void) { return job_art; }
int wh_sicherung_laeuft(void) { return job != J_AUS; }
int wh_sicherung_ergebnis(void) { return job_ergebnis; }
int wh_sicherung_prozent(void) {
    if (job == J_AUS) return job_ergebnis == 0 ? 100 : 0;
    if (!job_gesamt) return 0;
    return (int)(((uint64_t)job_fertig * 100) / job_gesamt);
}

/* Eine geprueft gelesene Datei mit ihrer .SUM vergleichen. Schlechtestes Ergebnis zaehlt. */
static void pruef_werten(void) {
    char pfad[160], t[96];
    wh_gen_pfad('C', &gen[pruef_stand], pruef_datei ? "BOOTX64.SUM" : "KERNEL.SUM", pfad);
    int n = text_lesen(pfad, t, sizeof(t));
    struct ps_summe soll;
    int erg = WH_PRUEF_OHNE_SUMME;
    if (n > 0 && ps_parse(t, (unsigned long long)n, &soll))
        erg = (soll.groesse == job_fertig && soll.crc == ~job_crc) ? WH_PRUEF_OK : WH_PRUEF_KAPUTT;
    if (job_fertig != job_gesamt) erg = WH_PRUEF_KAPUTT;
    if (erg > gen[pruef_stand].pruef) gen[pruef_stand].pruef = (uint8_t)erg;
}

static int gleiche_summe(const struct wh_gen* a, const struct wh_gen* b, const char* datei) {
    char pa[160], pb[160], ta[96], tb[96];
    wh_gen_pfad('C', a, datei, pa);
    wh_gen_pfad('C', b, datei, pb);
    int na = text_lesen(pa, ta, sizeof(ta)), nb = text_lesen(pb, tb, sizeof(tb));
    return na == nb && na > 0 && !strcmp(ta, tb);
}

/* Nach einer gelungenen Sicherung: zwei Staende bleiben - der neue und der juengste, der sich von ihm
 * unterscheidet. Ein inhaltsgleicher Stand wird ersetzt, damit zweimal Sichern nicht den guten aelteren
 * verdraengt. Unvollstaendige Staende und Reste werden entfernt. */
static void aufraeumen(void) {
    struct wh_gen l[8];
    int n = wh_generationen('C', l, 8), andere = 0;
    for (int i = 0; i < n; i++) {
        if (!strcmp(l[i].name, job_gen.name)) continue;
        if (gleiche_summe(&l[i], &job_gen, "KERNEL.SUM") && gleiche_summe(&l[i], &job_gen, "BOOTX64.SUM")) stand_loeschen(&l[i]);
        else if (andere++ >= 1) stand_loeschen(&l[i]);
    }
    if (vfs_exists(DIR_SICHERUNG "\\KERNEL.NEU")) vfs_delete(DIR_SICHERUNG "\\KERNEL.NEU");
    if (vfs_exists(DIR_SICHERUNG "\\BOOTX64.NEU")) vfs_delete(DIR_SICHERUNG "\\BOOTX64.NEU");
}

static void sicherung_abschliessen(void) {
    char neu[160], ziel[160];
    struct wh_stand st = { job_kernel_info.size, job_kernel_info.date, job_kernel_info.time };
    int r = 0;
    wh_gen_pfad('C', &job_gen, "STAND.DAT", ziel);
    r |= datei_schreiben_klein(ziel, &st, sizeof(st));
    if (job_version.fertig) {
        wh_gen_pfad('C', &job_gen, "VERSION.TXT", ziel);
        r |= datei_schreiben_klein(ziel, job_version.v, (uint32_t)job_version.n);
    }
    wh_gen_pfad('C', &job_gen, "KERNEL.NEU", neu);   /* erst jetzt zaehlt der Stand */
    if (r != 0 || vfs_rename(neu, "KERNEL.BIN") != 0) { job_abbrechen(1); return; }
    aufraeumen();
    job_abbrechen(0);
}

static void job_schritt(void) {
    static uint8_t puf[WH_BLOCK];
    int alt = wh_sicherung_prozent();
    int n = vfs_read(job_ein, puf, sizeof(puf));
    if (n < 0) {
        if (job == J_PRUEF) { gen[pruef_stand].pruef = WH_PRUEF_KAPUTT; n = 0; }
        else { job_abbrechen(1); return; }
    }
    if (n > 0) {
        if (job_aus >= 0 && vfs_write(job_aus, puf, (size_t)n) != n) { job_abbrechen(1); return; }
        job_crc = ps_crc_teil(job_crc, puf, (unsigned long long)n);
        if (job == J_KERNEL) sg_vsuchen(&job_version, puf, (unsigned long long)n);
        job_fertig += (uint32_t)n;
        if (wh_sicherung_prozent() != alt) wm_mark_dirty();
        return;
    }
    /* Datei fertig */
    vfs_close(job_ein);
    if (job_aus >= 0) vfs_close(job_aus);
    job_ein = job_aus = -1;
    char von[160], ziel[160];
    if (job == J_PRUEF) {
        pruef_werten();
        pruef_datei++;
        if (pruef_naechste()) job_abbrechen(0);
        wm_mark_dirty();
        return;
    }
    if (job != J_Z_KERNEL && job != J_Z_BOOT && job_fertig != job_gesamt) { job_abbrechen(1); return; }
    if (job == J_Z_KERNEL) {
        vfs_delete(PFAD_KERNEL);
        if (vfs_rename(Z_KERNEL_NEU, "kernel.bin") != 0) { job_abbrechen(1); return; }
        wh_gen_pfad('C', &job_gen, "KERNEL.SUM", von);
        summe_sichern(von, "C:\\kernel.sum");
        wh_gen_pfad('C', &job_gen, "BOOTX64.EFI", von);
        if (vfs_exists(von)) {
            job = J_Z_BOOT;
            if (job_datei_oeffnen(von, Z_BOOT_NEU) != 0) job_abbrechen(1);
            return;
        }
        job_abbrechen(0);
        return;
    }
    if (job == J_Z_BOOT) {
        vfs_delete(PFAD_BOOT);
        if (vfs_rename(Z_BOOT_NEU, "BOOTX64.EFI") != 0) { job_abbrechen(1); return; }
        wh_gen_pfad('C', &job_gen, "BOOTX64.SUM", von);
        summe_sichern(von, "C:\\EFI\\WIN95OS\\BOOTX64.SUM");
        job_abbrechen(0);
        return;
    }
    if (job == J_KERNEL) {
        if (summe_schreiben("KERNEL.SUM") != 0) { job_abbrechen(1); return; }
        if (vfs_exists(PFAD_BOOT)) {
            wh_gen_pfad('C', &job_gen, "BOOTX64.EFI", ziel);
            job = J_BOOT;
            if (job_datei_oeffnen(PFAD_BOOT, ziel) != 0) job_abbrechen(1);
            return;
        }
    } else if (summe_schreiben("BOOTX64.SUM") != 0) { job_abbrechen(1); return; }
    sicherung_abschliessen();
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
    if (job != J_AUS) {
        uint64_t t0 = timer_get_ticks();
        do job_schritt(); while (job != J_AUS && timer_get_ticks() - t0 < WH_SCHEIBE);
    }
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
        struct wh_gen g[WH_GEN_MAX];
        char pfad[160];
        int aktuell = 0;
        int n = wh_generationen('C', g, WH_GEN_MAX);
        if (n > 0 && vfs_stat(PFAD_KERNEL, &ke) == 0) {
            wh_gen_pfad('C', &g[0], "STAND.DAT", pfad);
            int fd = vfs_open(pfad);
            if (fd >= 0) {
                aktuell = vfs_read(fd, &st, sizeof(st)) == (int)sizeof(st) && st.kernel_groesse == ke.size
                          && st.kernel_datum == ke.date && st.kernel_zeit == ke.time;
                vfs_close(fd);
            }
        }
        if (!aktuell) wh_sicherung_starten();
    }
}
