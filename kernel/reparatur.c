/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
#include "reparatur.h"
#include "wiederherstellung.h"
#include "installer.h"
#include "installer_boot.h"
#include "scandisk.h"
#include "programme.h"
#include "vfs.h"
#include "fat32.h"
#include "wm.h"
#include "widgets.h"
#include "framebuffer.h"
#include "string.h"
#include "serial.h"
#include "sprache.h"
#include "timer.h"

/* ═══ Zustand ═══ */

#define REP_W 580
#define REP_H 430
#define REP_MAX_SYS 6
#define REP_MAX_ZEILEN 18
#define REP_ZEILE_LEN 64
#define REP_UMBRUCH 60
#define REP_SCAN_SEITE 7

enum rep_zustand {
    REP_SUCHE,          /* Suche angefordert (laeuft im naechsten Tick) */
    REP_LISTE,
    REP_AKTION,
    REP_BESTAETIGEN,
    REP_ARBEIT,         /* angeforderte Aktion laeuft im naechsten Tick */
    REP_ERGEBNIS,
    REP_SCAN,
    REP_PLISTE,         /* Auswahl einer Sicherung fuer "Programme wiederherstellen" */
};

enum rep_aktion {
    RA_NICHTS = 0, RA_LOG, RA_SCAN, RA_SYSDATEIEN, RA_BOOTEINTRAG, RA_SICHERUNG, RA_EINSTELL, RA_SCAN_REPARIEREN, RA_PROGRAMME,
};

struct rep_system {
    char lw;               /* Laufwerksbuchstabe, unter dem das System eingehaengt ist */
    int  selbst;           /* 1 = dieses Fenster hat es eingehaengt (und haengt es wieder aus) */
    char bez[72];
    char efi;              /* Laufwerk mit \EFI dieses Systems (== lw ausser bei "EFI + exFAT"; 0 = nicht gefunden) */
    int  efi_selbst;
};

static int  rep_win = -1;
static int  rep_von_start = 0;
static int  rep_tab = 1;              /* 0 = Dieses System, 1 = Andere Installation */
static enum rep_zustand rep_z = REP_SUCHE;
static enum rep_aktion rep_akt = RA_NICHTS;
static struct rep_system rep_sys[REP_MAX_SYS];
static int  rep_sys_n = 0;
static const char* rep_sys_ptr[REP_MAX_SYS];
static struct wg_liste rep_liste;
static int  rep_gewaehlt = -1;      /* Index in rep_sys */

static char rep_erg[REP_MAX_ZEILEN][REP_ZEILE_LEN];
static int  rep_erg_n = 0;
static char rep_titel[REP_ZEILE_LEN];

static struct scandisk_problem rep_probleme[SCANDISK_MAX_PROBLEME];
static int  rep_prob_n = 0;
static uint8_t rep_prob_haken[SCANDISK_MAX_PROBLEME];
static int  rep_prob_seite = 0;

/* ═══ Kleine Text-Helfer (kein sprintf im Kernel) ═══ */

static int ta(char* b, int p, int max, const char* s) {
    while (*s && p < max - 1) b[p++] = *s++;
    b[p] = 0;
    return p;
}

static int tzahl(char* b, int p, int max, uint64_t v) {
    char t[24]; int n = 0;
    if (v == 0) t[n++] = '0';
    while (v && n < 23) { t[n++] = (char)('0' + (v % 10)); v /= 10; }
    while (n && p < max - 1) b[p++] = t[--n];
    b[p] = 0;
    return p;
}

static void zeile_roh(const char* s, int n) {
    if (rep_erg_n >= REP_MAX_ZEILEN) return;
    if (n > REP_ZEILE_LEN - 1) n = REP_ZEILE_LEN - 1;
    for (int i = 0; i < n; i++) rep_erg[rep_erg_n][i] = s[i];
    rep_erg[rep_erg_n][n] = 0;
    rep_erg_n++;
}

/* Eine Zeile, bei Bedarf an Leerzeichen umbrochen (Fensterbreite). */
static void zeile(const char* s) {
    s = tr(s);      /* vor dem Umbrechen uebersetzen - einzelne Zeilenstuecke findet die Tabelle nicht */
    while (*s) {
        int n = (int)strlen(s);
        if (n <= REP_UMBRUCH) { zeile_roh(s, n); return; }
        int cut = REP_UMBRUCH;
        while (cut > 0 && s[cut] != ' ') cut--;
        if (cut == 0) cut = REP_UMBRUCH;
        zeile_roh(s, cut);
        s += cut;
        while (*s == ' ') s++;
    }
}

static void zeile2(const char* a, const char* b) {
    char t[160];
    int p = ta(t, 0, sizeof(t), tr(a));
    ta(t, p, sizeof(t), b);
    zeile(t);
}

/* "EFI + exFAT": System auf paar_sys, \EFI auf paar_efi (0 = EFI-Partition nicht gefunden) */
static char paar_sys, paar_efi;

static void pf(char* out, char lw, const char* rest) {
    int p = 0;
    if (lw == paar_sys && rest[0] == 'E' && rest[1] == 'F' && rest[2] == 'I') lw = paar_efi ? paar_efi : '?';
    out[p++] = lw; out[p++] = ':'; out[p++] = '\\';
    out[p] = 0;
    ta(out, p, VFS_MAX_PATH, rest);
}

/* ═══ Dateien kopieren ═══ */

static uint8_t kopierpuf[16384];

static int kopiere(const char* quelle, const char* ziel) {
    int in = vfs_open(quelle);
    if (in < 0) return -1;
    if (vfs_exists(ziel)) vfs_delete(ziel);
    if (vfs_create(ziel) != 0) { vfs_close(in); return -1; }
    int out = vfs_open(ziel);
    if (out < 0) { vfs_close(in); return -1; }
    int n, fehler = 0;
    while ((n = vfs_read(in, kopierpuf, sizeof(kopierpuf))) > 0) {
        timer_lebenszeichen();
        if (vfs_write(out, kopierpuf, (size_t)n) != n) { fehler = 1; break; }
    }
    if (n < 0) fehler = 1;
    vfs_close(in);
    vfs_close(out);
    return fehler ? -1 : 0;
}

static int ordner_sicherstellen(const char* pfad) {
    if (vfs_exists(pfad)) return 0;
    return vfs_mkdir(pfad) == 0 ? 0 : -1;
}

/* ═══ Suche ═══ */

static struct installer_uebersicht rep_uebersicht;

static char freien_buchstaben(void) {
    for (char b = 'Z'; b >= 'D'; b--) if (!vfs_laufwerk_gemountet(b)) return b;
    return 0;
}

static void aushaengen_alle(void) {
    for (int i = 0; i < rep_sys_n; i++) {
        if (rep_sys[i].selbst) vfs_laufwerk_aushaengen(rep_sys[i].lw);
        if (rep_sys[i].efi && rep_sys[i].efi != rep_sys[i].lw && rep_sys[i].efi_selbst) vfs_laufwerk_aushaengen(rep_sys[i].efi);
    }
    rep_sys_n = 0;
}

static void bez_bauen(struct rep_system* s, const char* plattenname, int partnr, uint64_t sektoren) {
    int p = 0;
    char* b = s->bez;
    char lwtxt[4] = { s->lw, ':', 0, 0 };
    p = ta(b, p, sizeof(s->bez), lwtxt);
    p = ta(b, p, sizeof(s->bez), "  Platte ");
    p = ta(b, p, sizeof(s->bez), plattenname);
    if (partnr > 0) {
        p = ta(b, p, sizeof(s->bez), ", Partition ");
        p = tzahl(b, p, sizeof(s->bez), (uint64_t)partnr);
    }
    p = ta(b, p, sizeof(s->bez), "  (");
    uint64_t mb = sektoren / 2048;
    p = tzahl(b, p, sizeof(s->bez), mb);
    ta(b, p, sizeof(s->bez), " MB)");
}

static int sieht_nach_win95os_aus(char lw) {
    char pfad[VFS_MAX_PATH];
    pf(pfad, lw, "WIN95OS\\LIVEMEDIUM.DAT");
    if (vfs_exists(pfad)) return 0;      /* ein anderes Live-Medium, kein installiertes System */
    pf(pfad, lw, "KERNEL.BIN");
    if (vfs_exists(pfad)) return 1;
    pf(pfad, lw, "EFI\\WIN95OS");
    return vfs_exists(pfad) ? 1 : 0;
}

/* Eine Partition (oder eine ganze Platte ohne Tabelle) probieren. */
static void partition_probieren(const struct installer_platte* pl, int partnr, uint64_t start, uint64_t sektoren) {
    if (rep_sys_n >= REP_MAX_SYS) return;

    /* Schon als Laufwerk eingehaengt (z.B. vom Nutzer)? Dann dasselbe nutzen, nicht erneut einhaengen. */
    char l[32]; int ln = vfs_laufwerke_auflisten(l, (int)sizeof l);
    for (int i = 0; i < ln; i++) {
        if (vfs_laufwerk_ata_drive(l[i]) == pl->ata_drive && vfs_laufwerk_partition_lba(l[i]) == (int64_t)start) {
            if (l[i] != 'C' && sieht_nach_win95os_aus(l[i])) {
                struct rep_system* s = &rep_sys[rep_sys_n];
                s->lw = l[i]; s->selbst = 0;
                bez_bauen(s, pl->name, partnr, sektoren);
                rep_sys_n++;
            }
            return;
        }
    }

    char b = freien_buchstaben();
    if (!b) return;
    if (vfs_laufwerk_mounten(b, pl->ata_drive, start) != 0) return;   /* weder FAT32 noch exFAT */
    if (!sieht_nach_win95os_aus(b)) { vfs_laufwerk_aushaengen(b); return; }

    struct rep_system* s = &rep_sys[rep_sys_n];
    s->lw = b; s->selbst = 1;
    bez_bauen(s, pl->name, partnr, sektoren);
    rep_sys_n++;
}

static int hat(char lw, const char* rest) { char t[VFS_MAX_PATH]; paar_sys = 0; pf(t, lw, rest); return vfs_exists(t); }

/* Installationsart "EFI + exFAT": die exFAT-Partition (KERNEL.BIN, ohne \EFI\WIN95OS) und die EFI-Partition desselben
 * Datentraegers (mit \EFI\WIN95OS, ohne KERNEL.BIN) sind EIN System. */
static void paare_bilden(void) {
    for (int i = 0; i < rep_sys_n; i++) rep_sys[i].efi = rep_sys[i].lw;
    for (int i = 0; i < rep_sys_n; i++) {
        struct rep_system* s = &rep_sys[i];
        if (!vfs_laufwerk_exfat(s->lw) || !hat(s->lw, "KERNEL.BIN") || hat(s->lw, "EFI\\WIN95OS")) continue;
        s->efi = 0;
        for (int k = 0; k < rep_sys_n; k++) {
            struct rep_system* e = &rep_sys[k];
            if (k == i || vfs_laufwerk_ata_drive(e->lw) != vfs_laufwerk_ata_drive(s->lw)) continue;
            if (hat(e->lw, "KERNEL.BIN") || !hat(e->lw, "EFI\\WIN95OS")) continue;
            s->efi = e->lw; s->efi_selbst = e->selbst;
            for (int m = k; m + 1 < rep_sys_n; m++) rep_sys[m] = rep_sys[m + 1];
            rep_sys_n--;
            if (k < i) i--;
            break;
        }
    }
}

static void suche_ausfuehren(void) {
    aushaengen_alle();
    installer_platten_ermitteln(&rep_uebersicht);
    for (int i = 0; i < rep_uebersicht.anzahl; i++) {
        const struct installer_platte* pl = &rep_uebersicht.platten[i];
        if (pl->ist_bootmedium) continue;
        if (pl->gpt.gueltig) {
            for (int k = 0; k < pl->gpt.anzahl_partitionen; k++) {
                const struct gpt_partition* gp = &pl->gpt.partitionen[k];
                if (gp->typ != GPT_TYP_ESP && gp->typ != GPT_TYP_MS_BASIC_DATA) continue;
                partition_probieren(pl, k + 1, gp->start_lba, gp->end_lba - gp->start_lba + 1);
            }
        } else {
            partition_probieren(pl, 0, 0, pl->sektoren);
        }
    }
    paare_bilden();
    for (int i = 0; i < rep_sys_n; i++) rep_sys_ptr[i] = rep_sys[i].bez;
    wg_liste_init(&rep_liste, rep_sys_ptr, rep_sys_n);
    rep_gewaehlt = -1;
    rep_z = REP_LISTE;
}

/* ═══ Aktionen ═══ */

static void erg_start(const char* titel) {
    rep_erg_n = 0;
    ta(rep_titel, 0, sizeof(rep_titel), titel);
}

static int schreiben_ok(void) {
    if (vfs_laufwerk_beschreibbar('C')) return 1;
    zeile("Schreiben ist auf diesem Rechner gerade nicht freigegeben");
    zeile("(Selbsttest nicht bestanden oder Medium schreibgeschuetzt).");
    zeile("Es wurde nichts veraendert.");
    return 0;
}

static void akt_log(char lw) {
    erg_start("Startprotokoll");
    char pfad[VFS_MAX_PATH];
    pf(pfad, lw, "BOOTLOG.TXT");
    int fd = vfs_open(pfad);
    if (fd < 0) {
        zeile("Auf diesem System gibt es keine BOOTLOG.TXT.");
        zeile("(Sie wird nur geschrieben, wenn das Startprotokoll eingeschaltet war.)");
        return;
    }
    static char puf[24576];
    int len = 0, n;
    while ((n = vfs_read(fd, kopierpuf, sizeof(kopierpuf))) > 0) {
        timer_lebenszeichen();
        if (len + n > (int)sizeof(puf)) {          /* nur das Ende behalten */
            int weg = len + n - (int)sizeof(puf);
            if (weg > len) weg = len;
            memmove(puf, puf + weg, (size_t)(len - weg));
            len -= weg;
            if (n > (int)sizeof(puf)) { memcpy(puf, kopierpuf + (n - (int)sizeof(puf)), sizeof(puf)); len = sizeof(puf); continue; }
        }
        memcpy(puf + len, kopierpuf, (size_t)n);
        len += n;
    }
    vfs_close(fd);
    if (len == 0) { zeile("Die BOOTLOG.TXT ist leer."); return; }

    /* Letzte Zeilen suchen */
    const int wunsch = REP_MAX_ZEILEN - 2;
    int starts[REP_MAX_ZEILEN * 2]; int sn = 0;
    int zs = 0;
    for (int i = 0; i <= len; i++) {
        if (i == len || puf[i] == '\n') {
            if (i > zs) {
                if (sn < REP_MAX_ZEILEN * 2) starts[sn++] = zs; else { memmove(starts, starts + 1, sizeof(int) * (REP_MAX_ZEILEN * 2 - 1)); starts[REP_MAX_ZEILEN * 2 - 1] = zs; }
            }
            zs = i + 1;
        }
    }
    zeile("Letzte Zeilen der BOOTLOG.TXT:");
    int von = sn > wunsch ? sn - wunsch : 0;
    for (int k = von; k < sn && rep_erg_n < REP_MAX_ZEILEN; k++) {
        int a = starts[k], p = 0;
        char* z = rep_erg[rep_erg_n];
        while (a < len && puf[a] != '\n' && puf[a] != '\r' && p < REP_ZEILE_LEN - 1) {
            char c = puf[a++];
            z[p++] = (c >= 32 && c < 127) ? c : '?';
        }
        z[p] = 0;
        rep_erg_n++;
    }
}

static void pruefung_melden(char lw) {
    struct installer_pruefung pr;
    installer_kopie_pruefen_getrennt(lw, paar_efi ? paar_efi : '?', &pr);
    if (pr.abweichung) {
        zeile2("Pruefsumme stimmt NICHT: ", pr.datei);
        zeile("Die Datei auf dem Ziel weicht von der Pruefsumme ab.");
    } else if (pr.geprueft > 0) {
        char t[160]; int p = tzahl(t, 0, sizeof(t), (uint64_t)pr.geprueft);
        ta(t, p, sizeof(t), " Datei(en) gegen die Pruefsumme geprueft: in Ordnung.");
        zeile(t);
    } else {
        zeile("Keine Pruefsummen auf dem Medium: es wurde nichts geprueft.");
    }
}

static void boot_entry_teil(char lw) {
    int fb_kopiert = 0, fb_konflikt = 0;
    (void)lw;
    if (!paar_efi) {
        zeile("Die EFI-Partition dieses Systems wurde nicht gefunden.");
        zeile("Bootloader und Bootmanager wurden nicht geschrieben.");
        return;
    }
    if (installer_bootfaehig_machen(paar_efi, &fb_kopiert, &fb_konflikt) != 0) {
        zeile("FEHLER: Bootloader/Bootmanager konnten nicht kopiert werden");
        zeile("oder die Markierung SETBOOT.REQ konnte nicht angelegt werden.");
        return;
    }
    zeile("Bootloader und Bootmanager kopiert, SETBOOT.REQ angelegt.");
    zeile("(Der Boot-Eintrag wird beim naechsten Start dieses Systems von der Firmware angelegt.)");
    if (fb_kopiert) zeile("Zusaetzlich: Rueckfallpfad EFI\\BOOT\\BOOTX64.EFI angelegt.");
    if (fb_konflikt) zeile("EFI\\BOOT\\BOOTX64.EFI existierte schon und wurde NICHT veraendert.");
}

static void akt_sysdateien(char lw) {
    erg_start("Systemdateien erneuern");
    if (!schreiben_ok()) return;
    if (!vfs_exists("C:\\KERNEL.BIN")) { zeile("Auf diesem Medium fehlt C:\\KERNEL.BIN. Es wurde nichts veraendert."); return; }

    char alt[VFS_MAX_PATH], ziel[VFS_MAX_PATH], t[VFS_MAX_PATH];
    pf(t, lw, "WIN95OS");
    int e1 = ordner_sicherstellen(t);
    pf(t, lw, "WIN95OS\\REPARATUR");
    int e2 = e1 == 0 ? ordner_sicherstellen(t) : -1;
    if (e2 != 0) { zeile("Ordner \\WIN95OS\\REPARATUR konnte nicht angelegt werden."); zeile("Es wurde nichts veraendert."); return; }

    pf(ziel, lw, "KERNEL.BIN");
    if (vfs_exists(ziel)) {
        pf(alt, lw, "WIN95OS\\REPARATUR\\KERNEL.ALT");
        if (kopiere(ziel, alt) != 0) {
            zeile("Der alte Kernel konnte nicht nach \\WIN95OS\\REPARATUR\\KERNEL.ALT kopiert werden.");
            zeile("Es wurde nichts veraendert.");
            return;
        }
        zeile("Alter Kernel gesichert: \\WIN95OS\\REPARATUR\\KERNEL.ALT");
    } else {
        zeile("Auf dem System lag kein Kernel (KERNEL.BIN fehlte).");
    }
    if (kopiere("C:\\KERNEL.BIN", ziel) != 0) {
        zeile("FEHLER beim Kopieren von KERNEL.BIN. Der Kernel auf dem System kann");
        zeile("unvollstaendig sein; die Sicherung liegt in \\WIN95OS\\REPARATUR\\KERNEL.ALT.");
        return;
    }
    zeile("KERNEL.BIN kopiert.");
    pf(ziel, lw, "KERNEL.SUM");
    if (vfs_exists("C:\\KERNEL.SUM")) {
        if (kopiere("C:\\KERNEL.SUM", ziel) == 0) zeile("KERNEL.SUM kopiert.");
        else zeile("KERNEL.SUM konnte nicht kopiert werden.");
    } else if (vfs_exists(ziel)) {
        vfs_delete(ziel);
        zeile("Das Medium hat keine KERNEL.SUM; die alte (nun falsche) Summe wurde entfernt.");
    }
    boot_entry_teil(lw);
    pruefung_melden(lw);
}

static void akt_booteintrag(char lw) {
    erg_start("Boot-Eintrag neu anlegen");
    if (!schreiben_ok()) return;
    boot_entry_teil(lw);
    pruefung_melden(lw);
}

static void summe_zurueck(const char* von, const char* nach) {
    if (vfs_exists(von)) kopiere(von, nach);
    else if (vfs_exists(nach)) vfs_delete(nach);
}

static struct wh_gen rep_gen[2];
static int rep_gen_n, rep_gen_wahl;

static void akt_sicherung(char lw) {
    erg_start("Sicherung zurueckspielen");
    if (!schreiben_ok()) return;
    char von[VFS_MAX_PATH], nach[VFS_MAX_PATH];
    if (rep_gen_wahl >= rep_gen_n) {
        zeile("Es gibt keine Sicherung (\\WIN95OS\\SICHERUNG).");
        zeile("Es wurde nichts veraendert.");
        return;
    }
    const struct wh_gen* g = &rep_gen[rep_gen_wahl];
    wh_gen_pfad(lw, g, "KERNEL.BIN", von);
    pf(nach, lw, "KERNEL.BIN");
    if (kopiere(von, nach) != 0) { zeile("FEHLER: Kernel konnte nicht zurueckgespielt werden!"); return; }
    zeile("Kernel zurueckgespielt.");
    char v2[VFS_MAX_PATH], n2[VFS_MAX_PATH];
    wh_gen_pfad(lw, g, "KERNEL.SUM", v2); pf(n2, lw, "KERNEL.SUM");
    summe_zurueck(v2, n2);
    wh_gen_pfad(lw, g, "BOOTX64.EFI", v2); pf(n2, lw, "EFI\\WIN95OS\\BOOTX64.EFI");
    if (vfs_exists(v2)) {
        if (kopiere(v2, n2) == 0) zeile("Bootloader zurueckgespielt.");
        else zeile("FEHLER: Bootloader konnte nicht zurueckgespielt werden!");
        wh_gen_pfad(lw, g, "BOOTX64.SUM", v2); pf(n2, lw, "EFI\\WIN95OS\\BOOTX64.SUM");
        summe_zurueck(v2, n2);
    } else {
        zeile("Die Sicherung enthaelt keinen Bootloader; er wurde nicht angefasst.");
    }
}


/* ═══ Ordner "Programme" aus einer erweiterten Sicherung ═══
 * Sicherungen: <lw>:\WIN95OS\SICHERUNGEN\<Datum_Uhrzeit>\DATEN\... (Art G oder M; siehe sicherung_erw.h).
 * Angeboten werden nur vollstaendige Sicherungen (STAND.TXT), die den Ordner Programme enthalten. */

#define PG_MAX 16
static struct { char name[16]; char zeile[72]; } pg_s[PG_MAX];
static const char* pg_ptr[PG_MAX];
static int pg_n = 0, pg_ohne = 0, pg_unvollst = 0, pg_gewaehlt = -1;
static struct wg_liste pg_liste;

static void pg_suchen(char lw) {
    pg_n = 0; pg_ohne = 0; pg_unvollst = 0; pg_gewaehlt = -1;
    char wurzel[VFS_MAX_PATH];
    pf(wurzel, lw, "WIN95OS\\SICHERUNGEN");
    int d = vfs_opendir(wurzel);
    if (d >= 0) {
        static struct vfs_dirent e;
        while (vfs_readdir(d, &e) == 0) {
            if (!(e.attributes & VFS_ATTR_DIRECTORY) || e.name[0] == '.' || strlen(e.name) != 15) continue;
            char b[VFS_MAX_PATH], t[VFS_MAX_PATH];
            int p = ta(b, 0, sizeof(b), wurzel); p = ta(b, p, sizeof(b), "\\"); ta(b, p, sizeof(b), e.name);
            p = ta(t, 0, sizeof(t), b); ta(t, p, sizeof(t), "\\STAND.TXT");
            int fd = vfs_open(t);
            char art = 0;
            if (fd >= 0) {
                char buf[96]; int n = vfs_read(fd, buf, sizeof(buf) - 1); vfs_close(fd);
                for (int i = 0; i + 4 < n; i++)
                    if (buf[i] == 'A' && buf[i+1] == 'R' && buf[i+2] == 'T' && buf[i+3] == '=') { art = buf[i+4]; break; }
            }
            if (art != 'K' && art != 'G' && art != 'M') { pg_unvollst++; continue; }
            p = ta(t, 0, sizeof(t), b); ta(t, p, sizeof(t), "\\DATEN\\Programme");
            if (!vfs_exists(t)) { pg_ohne++; continue; }
            if (pg_n >= PG_MAX) continue;
            const char* n = e.name;
            char* z = pg_s[pg_n].zeile; int q = 0;
            z[q++] = n[6]; z[q++] = n[7]; z[q++] = '.'; z[q++] = n[4]; z[q++] = n[5]; z[q++] = '.';
            z[q++] = n[0]; z[q++] = n[1]; z[q++] = n[2]; z[q++] = n[3]; z[q++] = ' ';
            z[q++] = n[9]; z[q++] = n[10]; z[q++] = ':'; z[q++] = n[11]; z[q++] = n[12]; z[q] = 0;
            ta(z, q, sizeof(pg_s[0].zeile), art == 'G' ? "   Ganze Platte" : "   Manuell");
            ta(pg_s[pg_n].name, 0, sizeof(pg_s[0].name), e.name);
            pg_n++;
        }
        vfs_closedir(d);
    }
    for (int i = 1; i < pg_n; i++) {                 /* neueste zuerst */
        char tn[16], tz[72]; ta(tn, 0, 16, pg_s[i].name); ta(tz, 0, 72, pg_s[i].zeile);
        int j = i - 1;
        while (j >= 0 && strcmp(pg_s[j].name, tn) < 0) {
            ta(pg_s[j + 1].name, 0, 16, pg_s[j].name); ta(pg_s[j + 1].zeile, 0, 72, pg_s[j].zeile); j--;
        }
        ta(pg_s[j + 1].name, 0, 16, tn); ta(pg_s[j + 1].zeile, 0, 72, tz);
    }
    for (int i = 0; i < pg_n; i++) pg_ptr[i] = pg_s[i].zeile;
    wg_liste_init(&pg_liste, pg_ptr, pg_n);
}

/* Ordner zusammenfuehren: fehlende Ordner anlegen, gleichnamige Dateien ersetzen, Rest bleibt. */
static uint32_t pg_dateien, pg_fehler;
static void pg_baum(const char* von, const char* nach, int tiefe) {
    if (tiefe > 16) { pg_fehler++; return; }
    if (ordner_sicherstellen(nach) != 0) { pg_fehler++; return; }
    int d = vfs_opendir(von);
    if (d < 0) { pg_fehler++; return; }
    static struct vfs_dirent e;
    struct vfs_dirent le;
    while (vfs_readdir(d, &le) == 0) {
        e = le;
        if (strcmp(e.name, ".") == 0 || strcmp(e.name, "..") == 0) continue;
        char v2[VFS_MAX_PATH], n2[VFS_MAX_PATH];
        int p = ta(v2, 0, sizeof(v2), von); p = ta(v2, p, sizeof(v2), "\\"); ta(v2, p, sizeof(v2), e.name);
        p = ta(n2, 0, sizeof(n2), nach); p = ta(n2, p, sizeof(n2), "\\"); ta(n2, p, sizeof(n2), e.name);
        timer_lebenszeichen();
        if (e.attributes & VFS_ATTR_DIRECTORY) {
            /* Zaehler/Handle bleiben bei der Rekursion erhalten, weil jeder Aufruf sein eigenes Handle hat */
            pg_baum(v2, n2, tiefe + 1);
        } else if (kopiere(v2, n2) == 0) pg_dateien++;
        else pg_fehler++;
    }
    vfs_closedir(d);
}

static void akt_programme(char lw) {
    erg_start("Ordner Programme wiederherstellen");
    if (!schreiben_ok()) return;
    if (pg_gewaehlt < 0 || pg_gewaehlt >= pg_n) { zeile("Keine Sicherung gewaehlt. Es wurde nichts veraendert."); return; }
    char von[VFS_MAX_PATH], nach[VFS_MAX_PATH], rest[96];
    int p = ta(rest, 0, sizeof(rest), "WIN95OS\\SICHERUNGEN\\"); p = ta(rest, p, sizeof(rest), pg_s[pg_gewaehlt].name);
    ta(rest, p, sizeof(rest), "\\DATEN\\Programme");
    pf(von, lw, rest);
    pf(nach, lw, "Programme");
    pg_dateien = 0; pg_fehler = 0;
    pg_baum(von, nach, 0);
    char z[96]; int q = tzahl(z, 0, sizeof(z), pg_dateien); ta(z, q, sizeof(z), " Datei(en) zurueckgespielt.");
    zeile(z);
    if (pg_fehler) {
        q = tzahl(z, 0, sizeof(z), pg_fehler); ta(z, q, sizeof(z), " Fehler (Datei oder Ordner liess sich nicht kopieren).");
        zeile(z);
    }
}

static void akt_einstell(char lw) {
    erg_start("Einstellungen zuruecksetzen");
    if (!schreiben_ok()) return;
    static const char* dateien[] = {
        "EFI\\WIN95OS\\ANZEIGE.CFG", "EFI\\WIN95OS\\BOOTMGR.CFG", "EFI\\WIN95OS\\BOOTEINTR.CFG",
        "WIN95OS\\USBCFG.DAT", "WIN95OS\\NETWORK.CFG", "WIN95OS\\UPDATE.CFG", "SYSTEM\\USBCFG.DAT", "SYSTEM\\NETWORK.CFG", "SYSTEM\\UPDATE.CFG", "WIN95OS\\TOENE.DAT",
        "WIN95OS\\BSCHIRM.DAT",
        "WIN95OS\\SYSTEM\\USBCFG.DAT", "WIN95OS\\SYSTEM\\NETWORK.CFG", "WIN95OS\\SYSTEM\\UPDATE.CFG",
        "WIN95OS\\SYSTEM\\TOENE.DAT", "WIN95OS\\SYSTEM\\BSCHIRM.DAT",
    };
    char t[VFS_MAX_PATH];
    pf(t, lw, "WIN95OS");
    if (ordner_sicherstellen(t) != 0) { zeile("Ordner \\WIN95OS nicht anlegbar. Es wurde nichts veraendert."); return; }
    pf(t, lw, "WIN95OS\\ZURUECKGESETZT");
    if (ordner_sicherstellen(t) != 0) { zeile("Ordner \\WIN95OS\\ZURUECKGESETZT nicht anlegbar. Es wurde nichts veraendert."); return; }
    int n = 0;
    for (unsigned i = 0; i < sizeof(dateien) / sizeof(dateien[0]); i++) {
        char q[VFS_MAX_PATH], z[VFS_MAX_PATH];
        pf(q, lw, dateien[i]);
        if (!vfs_exists(q)) continue;
        const char* name = dateien[i];
        for (const char* c = dateien[i]; *c; c++) if (*c == '\\') name = c + 1;
        pf(z, lw, "WIN95OS\\ZURUECKGESETZT\\");
        ta(z, strlen(z), VFS_MAX_PATH, name);
        if (kopiere(q, z) == 0 && vfs_delete(q) == 0) { zeile2("zurueckgesetzt: ", dateien[i]); n++; }
        else zeile2("FEHLER bei ", dateien[i]);
    }
    char s[160]; int p = tzahl(s, 0, sizeof(s), (uint64_t)n);
    ta(s, p, sizeof(s), " Datei(en) zurueckgesetzt. Konten, Passwoerter und Ihre Dateien blieben unberuehrt.");
    zeile(s);
}

static void akt_scan(char lw) {
    erg_start("Dateisystem pruefen");
    int n;
    if (vfs_laufwerk_exfat(lw)) n = scandisk_pruefen_exfat(lw, rep_probleme, SCANDISK_MAX_PROBLEME);   /* exFAT: eigene Pruefung */
    else if (vfs_laufwerk_fat32_aktivieren(lw) != 0) {
        zeile("Dieses Laufwerk ist weder FAT32 noch exFAT (z. B. Netzlaufwerk) - es wurde nichts geprueft.");
        return;
    } else n = scandisk_pruefen(rep_probleme, SCANDISK_MAX_PROBLEME);
    if (n < 0) { zeile("Die Pruefung konnte nicht durchgefuehrt werden (Speicher oder Dateisystem unlesbar)."); return; }
    rep_prob_n = n;
    memset(rep_prob_haken, 0, sizeof(rep_prob_haken));
    rep_prob_seite = 0;
    if (n == 0) { zeile("Es wurden keine Fehler im Dateisystem gefunden."); return; }
    rep_z = REP_SCAN;
}

static void akt_scan_reparieren(char lw) {
    erg_start("Dateisystem reparieren");
    if (!schreiben_ok()) return;
    int ok = 0, fehl = 0;
    for (int i = 0; i < rep_prob_n; i++) {
        if (!rep_prob_haken[i]) continue;
        if (rep_probleme[i].typ != SCANDISK_EXFAT && vfs_laufwerk_fat32_aktivieren(lw) != 0) { fehl++; continue; }   /* FAT32: Laufwerk aktivieren */
        if (scandisk_reparieren(&rep_probleme[i]) == 0) ok++; else fehl++;
    }
    char s[160]; int p = tzahl(s, 0, sizeof(s), (uint64_t)ok);
    ta(s, p, sizeof(s), " Punkt(e) repariert.");
    zeile(s);
    if (fehl) { p = tzahl(s, 0, sizeof(s), (uint64_t)fehl); ta(s, p, sizeof(s), " Punkt(e) konnten NICHT repariert werden."); zeile(s); }
    if (!ok && !fehl) zeile("Es war nichts angehakt; es wurde nichts veraendert.");
    zeile("Eine neue Pruefung zeigt, was uebrig ist.");
}

/* Texte vor der Ausfuehrung: ehrlich, was passiert. */
static void beschreibung(enum rep_aktion a, char lw) {
    rep_erg_n = 0;
    char l[4] = { lw, ':', 0, 0 };
    switch (a) {
    case RA_SYSDATEIEN:
        ta(rep_titel, 0, sizeof(rep_titel), "Systemdateien erneuern");
        zeile2("Auf Laufwerk ", l);
        zeile("KERNEL.BIN (+KERNEL.SUM), BOOTX64.EFI und BOOTMGR.EFI werden durch die Versionen DIESES Mediums ersetzt, SETBOOT.REQ wird angelegt.");
        zeile("Der bisherige Kernel wird vorher nach \\WIN95OS\\REPARATUR\\KERNEL.ALT kopiert.");
        zeile("Einstellungen, Konten und Dateien werden nicht angefasst.");
        zeile("Ist das System neuer als dieses Medium, wird es auf den Stand des Mediums gesetzt.");
        break;
    case RA_BOOTEINTRAG:
        ta(rep_titel, 0, sizeof(rep_titel), "Boot-Eintrag neu anlegen");
        zeile2("Auf Laufwerk ", l);
        zeile("BOOTX64.EFI und BOOTMGR.EFI werden vom Medium kopiert (sie ersetzen die vorhandenen), SETBOOT.REQ wird angelegt; die Firmware legt den Boot-Eintrag beim naechsten Start des Systems an.");
        zeile("KERNEL.BIN bleibt unveraendert.");
        break;
    case RA_SICHERUNG:
        ta(rep_titel, 0, sizeof(rep_titel), "Sicherung zurueckspielen");
        zeile2("Auf Laufwerk ", l);
        zeile("KERNEL.BIN und, falls gesichert, BOOTX64.EFI werden durch den angehakten Sicherungsstand ersetzt (angelegt in der Systemsteuerung unter Wiederherstellung).");
        rep_gen_n = wh_generationen(lw, rep_gen, 2);
        rep_gen_wahl = 0;
        zeile("Die dabei ersetzten Dateien werden NICHT zusaetzlich gesichert.");
        break;
    case RA_PROGRAMME:
        ta(rep_titel, 0, sizeof(rep_titel), "Ordner Programme wiederherstellen");
        zeile2("Auf Laufwerk ", l);
        zeile2("Aus der Sicherung vom ", pg_s[pg_gewaehlt].zeile);
        zeile("Der Ordner \\Programme wird aus dieser Sicherung zurueckgespielt: fehlende Dateien und Ordner kommen wieder, vorhandene Dateien gleichen Namens werden durch die gesicherten ERSETZT. Dateien, die es nur jetzt gibt, bleiben unberuehrt.");
        zeile("Alles andere (Kernel, Einstellungen, Konten) wird nicht angefasst.");
        break;
    case RA_EINSTELL:
        ta(rep_titel, 0, sizeof(rep_titel), "Einstellungen zuruecksetzen");
        zeile2("Auf Laufwerk ", l);
        zeile("Die Einstellungsdateien fuer Anzeige, Bootmanager (inkl. Eintraege), USB, Netzwerk, Updates, Toene und Bildschirmschoner werden entfernt. Kopien landen in \\WIN95OS\\ZURUECKGESETZT.");
        zeile("Konten, Passwoerter und Ihre Dateien bleiben unberuehrt.");
        break;
    default: break;
    }
}

static void aktion_ausfuehren(void) {
    char lw = rep_sys[rep_gewaehlt].lw;
    paar_sys = lw; paar_efi = rep_sys[rep_gewaehlt].efi;
    rep_z = REP_ERGEBNIS;
    switch (rep_akt) {
    case RA_LOG: akt_log(lw); break;
    case RA_SCAN: akt_scan(lw); break;       /* kann rep_z auf REP_SCAN setzen */
    case RA_SYSDATEIEN: akt_sysdateien(lw); break;
    case RA_BOOTEINTRAG: akt_booteintrag(lw); break;
    case RA_SICHERUNG: akt_sicherung(lw); break;
    case RA_EINSTELL: akt_einstell(lw); break;
    case RA_PROGRAMME: akt_programme(lw); break;
    case RA_SCAN_REPARIEREN: akt_scan_reparieren(lw); break;
    default: break;
    }
    rep_akt = RA_NICHTS;
    wm_mark_dirty();
}

void reparatur_tick(void) {
    if (rep_win < 0 || rep_tab != 1) return;
    if (rep_z == REP_SUCHE) { suche_ausfuehren(); wm_mark_dirty(); }
    else if (rep_z == REP_ARBEIT) aktion_ausfuehren();
}

/* ═══ Oberflaeche ═══ */

#define KNOPF_B 260
#define KNOPF_ABST 12

static const struct { enum rep_aktion a; const char* text; } rep_knoepfe[7] = {
    { RA_LOG, "Startprotokoll anzeigen" },
    { RA_SCAN, "Dateisystem pruefen" },
    { RA_SYSDATEIEN, "Systemdateien erneuern" },
    { RA_BOOTEINTRAG, "Boot-Eintrag neu anlegen" },
    { RA_SICHERUNG, "Sicherung zurueckspielen" },
    { RA_EINSTELL, "Einstellungen zuruecksetzen" },
    { RA_PROGRAMME, "Ordner Programme wiederherstellen" },
};

static void knopf_pos(int i, int32_t* x, int32_t* y) {
    *x = 12 + (i % 2) * (KNOPF_B + KNOPF_ABST);
    *y = 74 + (i / 2) * (WG_KNOPF_H + 10);
}

static const char* haken_text(int i) {
    static char puf[REP_SCAN_SEITE][60];
    int slot = i % REP_SCAN_SEITE;
    int p = 0;
    const char* b = rep_probleme[i].beschreibung;
    while (b[p] && p < 56) { puf[slot][p] = b[p]; p++; }
    puf[slot][p] = 0;
    return puf[slot];
}

#define REITER_H 30
#define REP_Y_STAND 200
static const char* stand_text(int i) {
    static char t[2][64];
    int n = 0;
    for (const char* a = rep_gen[i].datum[0] ? rep_gen[i].datum : "?"; *a; a++) t[i][n++] = *a;
    if (rep_gen[i].version[0]) { t[i][n++] = ','; t[i][n++] = ' '; t[i][n++] = 'v'; for (const char* a = rep_gen[i].version; *a; a++) t[i][n++] = *a; }
    t[i][n] = 0;
    return t[i];
}
#define REITER_B 200

static void seite_anderes(uint32_t x, uint32_t y, uint32_t w, uint32_t h) {
    int32_t by = (int32_t)h - 12 - WG_KNOPF_H;

    switch (rep_z) {
    case REP_SUCHE:
        wg_text(x + 12, y + 12, "Andere Installation", 0);
        wg_text(x + 12, y + 36, "Suche installierte Systeme auf den anderen Platten...", 1);
        break;
    case REP_LISTE:
        wg_text(x + 12, y + 8, "Andere Installation", 0);
        if (rep_sys_n == 0) {
            wg_text(x + 12, y + 32, "Kein installiertes Win95OS auf den anderen Platten gefunden.", 1);
            wg_text(x + 12, y + 48, "(Gesucht: FAT32/exFAT mit KERNEL.BIN oder EFI\\WIN95OS. Das Start-", 1);
            wg_text(x + 12, y + 61, "medium dieses Systems wird nie angeboten.)", 1);
        } else {
            wg_text(x + 12, y + 28, "Gefundene Systeme - zum Reparieren eines auswaehlen:", 1);
            wg_liste_zeichnen(&rep_liste, x + 12, y + 46, w - 24, 140);
        }
        wg_knopf(x + 12, y + by, 120, WG_KNOPF_H, "Weiter", 0, rep_gewaehlt >= 0 || rep_liste.ausgewaehlt >= 0);
        wg_knopf(x + 144, y + by, 120, WG_KNOPF_H, "Neu suchen", 0, 1);
        wg_knopf(x + w - 12 - 120, y + by, 120, WG_KNOPF_H, "Schliessen", 0, 1);
        break;
    case REP_AKTION:
        wg_text(x + 12, y + 8, "Wiederherstellung von:", 0);
        wg_text(x + 12, y + 26, rep_sys[rep_gewaehlt].bez, 1);
        wg_text(x + 12, y + 46, "Aktion waehlen. Vor Aenderungen wird gezeigt, was passiert.", 1);
        for (int i = 0; i < 7; i++) {
            int32_t kx, ky; knopf_pos(i, &kx, &ky);
            wg_knopf(x + kx, y + ky, KNOPF_B, WG_KNOPF_H, rep_knoepfe[i].text, 0, 1);
        }
        wg_text(x + 12, y + 74 + 4 * (WG_KNOPF_H + 10) + 6, "Konten und Passwoerter aendert die Wiederherstellung nie.", 1);
        wg_knopf(x + 12, y + by, 120, WG_KNOPF_H, "Zurueck", 0, 1);
        break;
    case REP_PLISTE: {
        wg_text(x + 12, y + 8, "Ordner Programme wiederherstellen", 0);
        wg_text(x + 12, y + 28, "Sicherung waehlen (neueste zuerst; nur solche mit dem Ordner Programme):", 1);
        wg_liste_zeichnen(&pg_liste, x + 12, y + 46, w - 24, 150);
        char z[96]; int q = 0;
        if (pg_ohne) { q = tzahl(z, 0, sizeof(z), (uint64_t)pg_ohne); ta(z, q, sizeof(z), " weitere Sicherung(en) enthalten Programme nicht."); wg_text(x + 12, y + 204, z, 1); }
        wg_knopf(x + 12, y + by, 120, WG_KNOPF_H, "Weiter", 0, pg_liste.ausgewaehlt >= 0);
        wg_knopf(x + w - 12 - 120, y + by, 120, WG_KNOPF_H, "Zurueck", 0, 1);
        break;
    }
    case REP_BESTAETIGEN:
        wg_text(x + 12, y + 8, rep_titel, 0);
        for (int i = 0; i < rep_erg_n; i++) wg_text(x + 12, y + 32 + i * 14, rep_erg[i],0);
        if (rep_akt == RA_SICHERUNG)
            for (int k = 0; k < rep_gen_n; k++)
                wg_haekchen(x + 12, y + REP_Y_STAND + k * 22, stand_text(k), k == rep_gen_wahl, 1);
        wg_knopf(x + 12, y + by, 140, WG_KNOPF_H, "Ausfuehren", 0, 1);
        wg_knopf(x + 164, y + by, 140, WG_KNOPF_H, "Abbrechen", 0, 1);
        break;
    case REP_ARBEIT:
        wg_text(x + 12, y + 12, "Bitte warten...", 0);
        wg_text(x + 12, y + 32, "Das Fenster reagiert in dieser Zeit nicht.", 1);
        break;
    case REP_ERGEBNIS:
        wg_text(x + 12, y + 8, rep_titel, 0);
        for (int i = 0; i < rep_erg_n; i++) wg_text(x + 12, y + 30 + i * 14, rep_erg[i],0);
        wg_knopf(x + 12, y + by, 120, WG_KNOPF_H, "Zurueck", 0, 1);
        break;
    case REP_SCAN: {
        wg_text(x + 12, y + 8, "Dateisystem pruefen - gefundene Punkte", 0);
        char s[REP_ZEILE_LEN]; int p = tzahl(s, 0, sizeof(s), (uint64_t)rep_prob_n);
        ta(s, p, sizeof(s), " Punkt(e). Repariert wird NUR, was angehakt ist.");
        wg_text(x + 12, y + 24, s, 1);
        int von = rep_prob_seite * REP_SCAN_SEITE;
        for (int i = 0; i < REP_SCAN_SEITE && von + i < rep_prob_n; i++) {
            wg_haekchen(x + 12, y + 44 + i * 22, haken_text(von + i), rep_prob_haken[von + i], 1);
        }
        wg_text(x + 12, y + 44 + REP_SCAN_SEITE * 22 + 4, "Querverweis: Eine der beiden betroffenen Dateien verliert", 1);
        wg_text(x + 12, y + 44 + REP_SCAN_SEITE * 22 + 17, "beim Reparieren Daten.", 1);
        wg_knopf(x + 12, y + by, 190, WG_KNOPF_H, "Angehakte reparieren", 0, 1);
        wg_knopf(x + 214, y + by, 80, WG_KNOPF_H, "< Seite", 0, rep_prob_seite > 0);
        wg_knopf(x + 300, y + by, 80, WG_KNOPF_H, "Seite >", 0, (rep_prob_seite + 1) * REP_SCAN_SEITE < rep_prob_n);
        wg_knopf(x + w - 12 - 90, y + by, 90, WG_KNOPF_H, "Zurueck", 0, 1);
        break;
    }
    }
}

/* Vom Startmenue des Live-Mediums aus gibt es nur die zweite Seite ("Dieses System" waere das Medium selbst). */
static void rep_paint(int id, uint32_t x, uint32_t y, uint32_t w, uint32_t h) {
    (void)id;
    fb_fill_rect(x, y, w, h, WG_HINTERGRUND);
    if (!rep_von_start) {
        wg_knopf(x + 12, y + 6, REITER_B, WG_KNOPF_H, "Dieses System", rep_tab == 0, 1);
        wg_knopf(x + 12 + REITER_B, y + 6, REITER_B, WG_KNOPF_H, "Andere Installation", rep_tab == 1, 1);
        y += REITER_H + 6; h -= REITER_H + 6;
    }
    if (rep_tab == 0) wh_seite_zeichnen(x + 12, y + 4, w - 24, h - 4);
    else seite_anderes(x, y, w, h);
}

static void rep_schliessen(int id) {
    aushaengen_alle();
    wm_destroy_window(id);
    rep_win = -1;
    int von_start = rep_von_start;
    rep_von_start = 0;
    if (von_start) {
        wm_modal_aufheben();
        programm_startauswahl_open();
    }
}

static void rep_event(int id, int type, int p1, int p2) {
    if (type == WM_EVENT_CLOSE) { rep_schliessen(id); return; }
    if (type == WM_EVENT_SCROLL && rep_tab == 1 && rep_z == REP_LISTE) { wg_liste_rollen(&rep_liste, p1); wm_mark_dirty(); return; }
    if (type == WM_EVENT_SCROLL && rep_tab == 1 && rep_z == REP_PLISTE) { wg_liste_rollen(&pg_liste, p1); wm_mark_dirty(); return; }
    if (type != WM_EVENT_CLICK) return;

    int32_t ox, oy; wm_client_offset(id, &ox, &oy);
    int32_t rx = p1 - ox, ry = p2 - oy;
    int32_t cx, cy; uint32_t cw, ch; wm_get_client_rect(id, &cx, &cy, &cw, &ch);
    wm_mark_dirty();
    if (!rep_von_start) {
        if (wg_knopf_getroffen(12, 6, REITER_B, WG_KNOPF_H, rx, ry)) { rep_tab = 0; return; }
        if (wg_knopf_getroffen(12 + REITER_B, 6, REITER_B, WG_KNOPF_H, rx, ry)) { rep_tab = 1; return; }
        ry -= REITER_H + 6; ch -= REITER_H + 6;
    }
    if (rep_tab == 0) { wh_seite_klick(rx - 12, ry - 4); return; }
    int32_t by = (int32_t)ch - 12 - WG_KNOPF_H;

    switch (rep_z) {
    case REP_LISTE:
        if (rep_sys_n > 0 && wg_liste_klick(&rep_liste, 12, 46, cw - 24, 140, rx, ry) >= 0) {
            rep_gewaehlt = rep_liste.ausgewaehlt;
            return;
        }
        if (wg_knopf_getroffen(12, by, 120, WG_KNOPF_H, rx, ry)) {
            if (rep_liste.ausgewaehlt >= 0 && rep_liste.ausgewaehlt < rep_sys_n) {
                rep_gewaehlt = rep_liste.ausgewaehlt;
                rep_z = REP_AKTION;
            }
        } else if (wg_knopf_getroffen(144, by, 120, WG_KNOPF_H, rx, ry)) {
            rep_z = REP_SUCHE;
        } else if (wg_knopf_getroffen((int32_t)cw - 12 - 120, by, 120, WG_KNOPF_H, rx, ry)) {
            rep_schliessen(id);
        }
        break;
    case REP_AKTION:
        if (wg_knopf_getroffen(12, by, 120, WG_KNOPF_H, rx, ry)) { rep_z = REP_LISTE; break; }
        for (int i = 0; i < 7; i++) {
            int32_t kx, ky; knopf_pos(i, &kx, &ky);
            if (!wg_knopf_getroffen(kx, ky, KNOPF_B, WG_KNOPF_H, rx, ry)) continue;
            rep_akt = rep_knoepfe[i].a;
            if (rep_akt == RA_PROGRAMME) {
                pg_suchen(rep_sys[rep_gewaehlt].lw);
                if (pg_n == 0) {
                    erg_start("Ordner Programme wiederherstellen");
                    zeile("Keine passende Sicherung gefunden. Es wurde nichts veraendert.");
                    zeile("Gesucht: \\WIN95OS\\SICHERUNGEN (angelegt in der Systemsteuerung unter Wiederherstellung > Erweiterte Sicherung) mit dem Ordner Programme.");
                    if (pg_ohne) { char z[96]; int q = tzahl(z, 0, sizeof(z), (uint64_t)pg_ohne); ta(z, q, sizeof(z), " vorhandene Sicherung(en) enthalten Programme nicht (z.B. Art \"Nur Kernel + Bootloader\")."); zeile(z); }
                    if (pg_unvollst) { char z[96]; int q = tzahl(z, 0, sizeof(z), (uint64_t)pg_unvollst); ta(z, q, sizeof(z), " Sicherung(en) sind unvollstaendig und werden nicht angeboten."); zeile(z); }
                    rep_akt = RA_NICHTS;
                    rep_z = REP_ERGEBNIS;
                } else rep_z = REP_PLISTE;
                break;
            }
            if (rep_akt == RA_LOG || rep_akt == RA_SCAN) {
                rep_z = REP_ARBEIT;                 /* nur lesen: ohne Rueckfrage */
            } else {
                beschreibung(rep_akt, rep_sys[rep_gewaehlt].lw);
                rep_z = REP_BESTAETIGEN;
            }
            break;
        }
        break;
    case REP_PLISTE:
        if (wg_liste_klick(&pg_liste, 12, 46, cw - 24, 150, rx, ry) >= 0) return;
        if (wg_knopf_getroffen(12, by, 120, WG_KNOPF_H, rx, ry) && pg_liste.ausgewaehlt >= 0) {
            pg_gewaehlt = pg_liste.ausgewaehlt;
            rep_akt = RA_PROGRAMME;
            beschreibung(rep_akt, rep_sys[rep_gewaehlt].lw);
            rep_z = REP_BESTAETIGEN;
        } else if (wg_knopf_getroffen((int32_t)cw - 12 - 120, by, 120, WG_KNOPF_H, rx, ry)) { rep_akt = RA_NICHTS; rep_z = REP_AKTION; }
        break;
    case REP_BESTAETIGEN:
        if (rep_akt == RA_SICHERUNG)
            for (int i = 0; i < rep_gen_n; i++)
                if (wg_haekchen_getroffen(12, REP_Y_STAND + i * 22, stand_text(i), rx, ry)) { rep_gen_wahl = i; return; }
        if (wg_knopf_getroffen(12, by, 140, WG_KNOPF_H, rx, ry)) rep_z = REP_ARBEIT;
        else if (wg_knopf_getroffen(164, by, 140, WG_KNOPF_H, rx, ry)) { rep_akt = RA_NICHTS; rep_z = REP_AKTION; }
        break;
    case REP_ERGEBNIS:
        if (wg_knopf_getroffen(12, by, 120, WG_KNOPF_H, rx, ry)) rep_z = REP_AKTION;
        break;
    case REP_SCAN: {
        int von = rep_prob_seite * REP_SCAN_SEITE;
        for (int i = 0; i < REP_SCAN_SEITE && von + i < rep_prob_n; i++) {
            if (wg_haekchen_getroffen(12, 44 + i * 22, haken_text(von + i), rx, ry)) {
                rep_prob_haken[von + i] ^= 1;
                return;
            }
        }
        if (wg_knopf_getroffen(12, by, 190, WG_KNOPF_H, rx, ry)) { rep_akt = RA_SCAN_REPARIEREN; rep_z = REP_ARBEIT; }
        else if (wg_knopf_getroffen(214, by, 80, WG_KNOPF_H, rx, ry) && rep_prob_seite > 0) rep_prob_seite--;
        else if (wg_knopf_getroffen(300, by, 80, WG_KNOPF_H, rx, ry) && (rep_prob_seite + 1) * REP_SCAN_SEITE < rep_prob_n) rep_prob_seite++;
        else if (wg_knopf_getroffen((int32_t)cw - 12 - 90, by, 90, WG_KNOPF_H, rx, ry)) rep_z = REP_AKTION;
        break;
    }
    default: break;
    }
}

static void fenster_open(int von_startauswahl, int tab) {
    if (rep_win >= 0) { rep_tab = tab; wm_focus_window(rep_win); wm_mark_dirty(); return; }
    uint32_t fw = fb_get_width(), fh = fb_get_height();
    int32_t px = fw > REP_W ? (int32_t)((fw - REP_W) / 2) : 10;
    int32_t py = fh > REP_H ? (int32_t)((fh - REP_H) / 2) : 10;
    rep_win = wm_create_window("Wiederherstellung", px, py, REP_W, REP_H, WF_NO_MIN_MAX);
    if (rep_win < 0) return;
    rep_von_start = von_startauswahl;
    rep_tab = tab;
    rep_z = REP_SUCHE;
    rep_akt = RA_NICHTS;
    rep_sys_n = 0;
    rep_gewaehlt = -1;
    wm_set_paint_callback(rep_win, rep_paint);
    wm_set_event_callback(rep_win, rep_event);
    if (von_startauswahl) wm_modal_setzen(rep_win);
}

void reparatur_open(int von_startauswahl) { fenster_open(von_startauswahl, 1); }
void wiederherstellung_fenster_open(void) { fenster_open(0, 0); }
