/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
#include "sicherung_erw.h"
#include "vfs.h"
#include "fat32.h"
#include "widgets.h"
#include "framebuffer.h"
#include "wm.h"
#include "rtc.h"
#include "string.h"

#define SE_ROOT      "C:\\WIN95OS\\SICHERUNGEN"
#define SE_PFAD      260
#define SE_MAX_SEL   64
#define SE_DIRQ      256
#define SE_BLOCK     8192
#define SE_MAX_LISTE 64
#define SE_MAX_EINTR 128

enum { ART_K = 0, ART_G = 1, ART_M = 2 };
enum { PH_AUS = 0, PH_SCAN, PH_BEREIT, PH_KOPIE };

/* ═══ kleine Textwerkzeuge (kein sprintf im Kernel) ═══ */
static int t_an(char* o, int p, const char* t, int max) {
    while (*t && p < max - 1) o[p++] = *t++;
    o[p] = 0;
    return p;
}
static int z_an(char* o, int p, uint64_t v, int max) {
    char z[24]; int n = 0;
    if (v == 0) z[n++] = '0';
    while (v > 0 && n < 23) { z[n++] = (char)('0' + v % 10); v /= 10; }
    while (n > 0 && p < max - 1) o[p++] = z[--n];
    o[p] = 0;
    return p;
}
/* Groesse mit einer Nachkommastelle: "12,3 MB" */
static int gr_an(char* o, int p, uint64_t b, int max) {
    const char* e = " Byte";
    uint64_t ganz = b, zehntel = 0;
    if (b >= (1ull << 30))      { ganz = b >> 30; zehntel = ((b & ((1ull << 30) - 1)) * 10) >> 30; e = " GB"; }
    else if (b >= (1ull << 20)) { ganz = b >> 20; zehntel = ((b & ((1ull << 20) - 1)) * 10) >> 20; e = " MB"; }
    else if (b >= 1024)         { ganz = b >> 10; zehntel = ((b & 1023) * 10) >> 10; e = " KB"; }
    p = z_an(o, p, ganz, max);
    if (e[1] != 'B' || e[2] != 'y') { p = t_an(o, p, ",", max); p = z_an(o, p, zehntel, max); }
    return t_an(o, p, e, max);
}
static int ci_gleich(const char* a, const char* b) {
    for (;; a++, b++) {
        char x = *a, y = *b;
        if (x >= 'a' && x <= 'z') x = (char)(x - 32);
        if (y >= 'a' && y <= 'z') y = (char)(y - 32);
        if (x != y) return 0;
        if (!x) return 1;
    }
}
static void pfad_zusammen(const char* dir, const char* name, char* out) {
    int p = t_an(out, 0, dir, SE_PFAD);
    if (p > 0 && out[p - 1] != '\\') p = t_an(out, p, "\\", SE_PFAD);
    t_an(out, p, name, SE_PFAD);
}
static void zwei(char* o, int* p, unsigned v) { o[(*p)++] = (char)('0' + (v / 10) % 10); o[(*p)++] = (char)('0' + v % 10); }

/* ═══ Zustand des Auftrags ═══ */
static int  phase = PH_AUS;
static int  j_art;
static char j_name[20];
static char j_ziel[96];                 /* ...\<name>\DATEN */
static char roots[SE_MAX_SEL][SE_PFAD];
static int  roots_n, root_i;
static char dirq[SE_DIRQ][SE_PFAD];
static int  dq_n;
static int  dh = -1;
static char dirpfad[SE_PFAD];
static int  fd_in = -1, fd_out = -1;
static char f_ziel[SE_PFAD];
static char letzter_vater[SE_PFAD];
static uint64_t f_gesamt, f_fertig;   /* 64 Bit: exFAT-Dateien ueber 4 GB */
static uint64_t dateien, bytes;                 /* aktueller Durchlauf */
static uint64_t sc_dateien, sc_bytes;           /* Ergebnis der Groessenermittlung (Ganze Platte) */
static uint32_t unlesbar;
static int  ergebnis = 1;                       /* 1 = noch keiner, 0 = ok, -1 = Fehler/abgebrochen */
static char meldung[200];

static const char* const k_dateien[] = {
    "C:\\kernel.bin", "C:\\kernel.sum", "C:\\EFI\\WIN95OS\\BOOTX64.EFI", "C:\\EFI\\WIN95OS\\BOOTX64.SUM",
};

static void mkdir_p(const char* pfad) {
    char t[SE_PFAD];
    int n = 0;
    while (pfad[n] && n < SE_PFAD - 1) { t[n] = pfad[n]; n++; }
    t[n] = 0;
    if (n > 3 && t[n - 1] == '\\') t[--n] = 0;
    for (int i = 4; i < n; i++) {                 /* nach "C:\x" */
        if (t[i] == '\\') { t[i] = 0; vfs_mkdir(t); t[i] = '\\'; }
    }
    vfs_mkdir(t);
}

static void ziel_von(const char* quelle, char* out) {       /* "C:\a\b" -> j_ziel + "\a\b" */
    int p = t_an(out, 0, j_ziel, SE_PFAD);
    t_an(out, p, quelle + 2, SE_PFAD);
}

static void handles_zu(void) {
    if (fd_in >= 0) { vfs_close(fd_in); fd_in = -1; }
    if (fd_out >= 0) { vfs_close(fd_out); fd_out = -1; }
    if (dh >= 0) { vfs_closedir(dh); dh = -1; }
}

static void sicherung_ordner_pfad(char* out) {
    int p = t_an(out, 0, SE_ROOT, 120);
    p = t_an(out, p, "\\", 120);
    t_an(out, p, j_name, 120);
}

static void fehler_beenden(const char* text, const char* datei) {
    handles_zu();
    if (fd_out < 0 && f_ziel[0] && phase == PH_KOPIE) vfs_delete(f_ziel);
    if (phase == PH_KOPIE) {
        char ord[120]; sicherung_ordner_pfad(ord);
        vfs_loeschen_baum(ord);
    }
    int p = t_an(meldung, 0, text, sizeof(meldung));
    if (datei) {
        p = t_an(meldung, p, " ", sizeof(meldung));
        int l = (int)strlen(datei), st = l > 60 ? l - 60 : 0;
        t_an(meldung, p, datei + st, sizeof(meldung));
    }
    phase = PH_AUS;
    ergebnis = -1;
    wm_mark_dirty();
}

static void abschliessen(void) {
    char ord[120]; sicherung_ordner_pfad(ord);
    char st[SE_PFAD];
    int p = t_an(st, 0, ord, SE_PFAD);
    t_an(st, p, "\\STAND.TXT", SE_PFAD);
    char txt[160]; int q = 0;
    q = t_an(txt, q, "ART=", sizeof(txt));
    txt[q++] = j_art == ART_K ? 'K' : (j_art == ART_G ? 'G' : 'M'); txt[q] = 0;
    q = t_an(txt, q, "\nDATEIEN=", sizeof(txt)); q = z_an(txt, q, dateien, sizeof(txt));
    q = t_an(txt, q, "\nBYTES=", sizeof(txt));   q = z_an(txt, q, bytes, sizeof(txt));
    q = t_an(txt, q, "\n", sizeof(txt));
    vfs_delete(st);
    int ok = 0;
    if (vfs_create(st) == 0) {
        int fd = vfs_open(st);
        if (fd >= 0) { ok = vfs_write(fd, txt, (size_t)q) == q; vfs_close(fd); }
    }
    if (!ok) { fehler_beenden("Der Abschluss der Sicherung konnte nicht geschrieben werden.", 0); return; }
    int m = t_an(meldung, 0, "Sicherung angelegt: ", sizeof(meldung));
    m = z_an(meldung, m, dateien, sizeof(meldung));
    m = t_an(meldung, m, " Dateien, ", sizeof(meldung));
    m = gr_an(meldung, m, bytes, sizeof(meldung));
    if (unlesbar) { m = t_an(meldung, m, "; nicht lesbar: ", sizeof(meldung)); m = z_an(meldung, m, unlesbar, sizeof(meldung)); }
    t_an(meldung, m, ".", sizeof(meldung));
    phase = PH_AUS;
    ergebnis = 0;
    wm_mark_dirty();
}

/* Eine Datei behandeln: im Scan zaehlen, sonst Kopie beginnen. */
static void datei_behandeln(const char* pfad, uint64_t groesse) {   /* Nov 2026: 64 Bit (exFAT-Dateien ueber 4 GB) */
    if (phase == PH_SCAN) { dateien++; bytes += groesse; return; }
    char ziel[SE_PFAD];
    ziel_von(pfad, ziel);
    /* Vaterordner nur anlegen, wenn er sich vom letzten unterscheidet */
    char vater[SE_PFAD];
    t_an(vater, 0, ziel, SE_PFAD);
    int l = (int)strlen(vater);
    while (l > 0 && vater[l - 1] != '\\') l--;
    if (l > 0) vater[l - 1] = 0;
    if (strcmp(vater, letzter_vater) != 0) { mkdir_p(vater); t_an(letzter_vater, 0, vater, SE_PFAD); }

    if (groesse > vfs_max_dateigroesse(ziel)) { unlesbar++; return; }   /* Ziel FAT32, Datei ueber 4 GB: auslassen statt "Platte voll" */
    int fi = vfs_open(pfad);
    if (fi < 0) { unlesbar++; return; }
    vfs_delete(ziel);
    if (vfs_create(ziel) != 0) { vfs_close(fi); fehler_beenden("Anlegen nicht moeglich:", ziel); return; }
    int fo = vfs_open(ziel);
    if (fo < 0) { vfs_close(fi); vfs_delete(ziel); fehler_beenden("Oeffnen nicht moeglich:", ziel); return; }
    t_an(f_ziel, 0, ziel, SE_PFAD);
    fd_in = fi; fd_out = fo;
    f_gesamt = groesse; f_fertig = 0;
    dateien++;
}

static int ausgenommen(const char* pfad) { return ci_gleich(pfad, SE_ROOT); }

static void walk(int einheiten) {
    static uint8_t puf[SE_BLOCK];
    static struct vfs_dirent de, sd;
    while (einheiten-- > 0 && (phase == PH_SCAN || phase == PH_KOPIE)) {
        if (fd_in >= 0) {
            int n = vfs_read(fd_in, puf, sizeof(puf));
            if (n < 0) {                         /* Quelle nicht lesbar: nur diese Datei auslassen */
                vfs_close(fd_in); fd_in = -1; vfs_close(fd_out); fd_out = -1;
                vfs_delete(f_ziel); unlesbar++; dateien--; continue;
            }
            if (n == 0) { vfs_close(fd_in); fd_in = -1; vfs_close(fd_out); fd_out = -1; f_ziel[0] = 0; wm_mark_dirty(); continue; }
            if (vfs_write(fd_out, puf, (size_t)n) != n) {
                vfs_close(fd_in); fd_in = -1; vfs_close(fd_out); fd_out = -1;
                fehler_beenden("Schreiben fehlgeschlagen (Platte voll oder schreibgeschuetzt) bei", f_ziel);
                return;
            }
            f_fertig += (uint64_t)n;
            bytes += (uint64_t)n;
            continue;
        }
        if (dh >= 0) {
            if (vfs_readdir(dh, &de) != 0) { vfs_closedir(dh); dh = -1; continue; }
            if (strcmp(de.name, ".") == 0 || strcmp(de.name, "..") == 0) continue;
            if (de.attributes & VFS_ATTR_VOLUME) continue;
            char voll[SE_PFAD];
            pfad_zusammen(dirpfad, de.name, voll);
            if (de.attributes & VFS_ATTR_DIRECTORY) {
                if (ausgenommen(voll)) continue;
                if (dq_n >= SE_DIRQ) { fehler_beenden("Zu viele verschachtelte Ordner auf einmal bei", voll); return; }
                t_an(dirq[dq_n++], 0, voll, SE_PFAD);
                continue;
            }
            if (phase == PH_SCAN) { dateien++; bytes += de.groesse ? de.groesse : de.size; continue; }
            if ((de.groesse ? de.groesse : de.size) == 0) {                     /* leere Datei: nur anlegen */
                datei_behandeln(voll, 0);
                if (phase != PH_KOPIE) return;
                if (fd_in >= 0) { vfs_close(fd_in); fd_in = -1; vfs_close(fd_out); fd_out = -1; f_ziel[0] = 0; }
                continue;
            }
            datei_behandeln(voll, de.groesse ? de.groesse : de.size);
            if (phase != PH_KOPIE) return;
            continue;
        }
        if (dq_n > 0) {
            dq_n--;
            t_an(dirpfad, 0, dirq[dq_n], SE_PFAD);
            if (phase == PH_KOPIE) {
                char z[SE_PFAD]; ziel_von(dirpfad, z); mkdir_p(z);
                letzter_vater[0] = 0;
            }
            dh = vfs_opendir(dirpfad);
            if (dh < 0) unlesbar++;
            continue;
        }
        if (root_i < roots_n) {
            const char* r = roots[root_i++];
            if (strcmp(r, "C:\\") == 0) { t_an(dirq[dq_n++], 0, r, SE_PFAD); continue; }
            if (vfs_stat(r, &sd) != 0) { if (j_art == ART_M) unlesbar++; continue; }   /* K: fehlende Zusatzdateien (z.B. .SUM) sind normal */
            if (sd.attributes & VFS_ATTR_DIRECTORY) {
                if (!ausgenommen(r)) t_an(dirq[dq_n++], 0, r, SE_PFAD);
                continue;
            }
            datei_behandeln(r, sd.groesse ? sd.groesse : sd.size);
            if (phase != PH_KOPIE) return;
            if (phase == PH_KOPIE && fd_in >= 0 && f_gesamt == 0) { vfs_close(fd_in); fd_in = -1; vfs_close(fd_out); fd_out = -1; f_ziel[0] = 0; }
            continue;
        }
        /* alles abgearbeitet */
        if (phase == PH_SCAN) {
            sc_dateien = dateien; sc_bytes = bytes;
            phase = PH_BEREIT;
            wm_mark_dirty();
        } else {
            abschliessen();
        }
        return;
    }
}

/* ═══ Steuerung ═══ */
static void zaehler_null(void) { dateien = 0; bytes = 0; unlesbar = 0; root_i = 0; dq_n = 0; f_ziel[0] = 0; letzter_vater[0] = 0; }

static int kopie_beginnen(void) {
    struct rtc_time jt; rtc_read(&jt);
    int p = 0;
    j_name[p++] = (char)('0' + (jt.year / 1000) % 10); j_name[p++] = (char)('0' + (jt.year / 100) % 10);
    j_name[p++] = (char)('0' + (jt.year / 10) % 10);   j_name[p++] = (char)('0' + jt.year % 10);
    zwei(j_name, &p, jt.month); zwei(j_name, &p, jt.day);
    j_name[p++] = '_';
    zwei(j_name, &p, jt.hours); zwei(j_name, &p, jt.minutes); zwei(j_name, &p, jt.seconds);
    j_name[p] = 0;
    vfs_mkdir("C:\\WIN95OS");
    vfs_mkdir(SE_ROOT);
    char ord[120]; sicherung_ordner_pfad(ord);
    if (vfs_mkdir(ord) != 0 && !vfs_exists(ord)) { t_an(meldung, 0, "Der Sicherungsordner konnte nicht angelegt werden.", sizeof(meldung)); ergebnis = -1; return -1; }
    int q = t_an(j_ziel, 0, ord, sizeof(j_ziel));
    t_an(j_ziel, q, "\\DATEN", sizeof(j_ziel));
    vfs_mkdir(j_ziel);
    zaehler_null();
    phase = PH_KOPIE;
    return 0;
}

static int sel_n;
static char sel[SE_MAX_SEL][SE_PFAD];

static void se_starten(int art) {
    if (phase != PH_AUS) return;
    meldung[0] = 0;
    if (!vfs_laufwerk_beschreibbar('C')) {
        t_an(meldung, 0, "Schreiben auf C: ist nicht freigeschaltet - es wurde nichts gesichert.", sizeof(meldung));
        ergebnis = -1; return;
    }
    j_art = art;
    roots_n = 0;
    if (art == ART_K) {
        for (unsigned i = 0; i < sizeof(k_dateien) / sizeof(k_dateien[0]); i++) t_an(roots[roots_n++], 0, k_dateien[i], SE_PFAD);
    } else if (art == ART_G) {
        t_an(roots[roots_n++], 0, "C:\\", SE_PFAD);
    } else {
        if (sel_n == 0) { t_an(meldung, 0, "Es ist nichts angehakt - es wurde nichts gesichert.", sizeof(meldung)); ergebnis = -1; return; }
        for (int i = 0; i < sel_n; i++) t_an(roots[roots_n++], 0, sel[i], SE_PFAD);
    }
    ergebnis = 1;
    if (art == ART_G) { zaehler_null(); phase = PH_SCAN; }
    else kopie_beginnen();
    wm_mark_dirty();
}

static void se_bestaetigt(void) {          /* "Trotzdem sichern" */
    if (phase != PH_BEREIT) return;
    kopie_beginnen();
    wm_mark_dirty();
}

static void se_abbrechen(void) {
    if (phase == PH_AUS) return;
    int war_kopie = phase == PH_KOPIE;
    if (fd_out >= 0 && f_ziel[0]) { vfs_close(fd_out); fd_out = -1; vfs_delete(f_ziel); }
    handles_zu();
    if (war_kopie) { char ord[120]; sicherung_ordner_pfad(ord); vfs_loeschen_baum(ord); }
    phase = PH_AUS;
    ergebnis = -1;
    t_an(meldung, 0, war_kopie ? "Abgebrochen. Die unvollstaendige Sicherung wurde entfernt." : "Abgebrochen. Es wurde nichts angelegt.", sizeof(meldung));
    wm_mark_dirty();
}

void sicherung_erw_tick(void) {
    if (phase == PH_SCAN) { walk(64); wm_mark_dirty(); }
    else if (phase == PH_KOPIE) { walk(8); wm_mark_dirty(); }
}

/* ═══ vorhandene Sicherungen ═══ */
struct se_eintrag {
    char name[20];
    char art;                 /* 'K','G','M' oder 0 = unvollstaendig */
    uint64_t dateien, bytes;
};
static struct se_eintrag liste[SE_MAX_LISTE];
static int liste_n;
static char zeilen[SE_MAX_LISTE][96];
static const char* zeigerliste[SE_MAX_LISTE];
static struct wg_liste wl;

static uint64_t zahl_nach(const char* s) { uint64_t v = 0; while (*s >= '0' && *s <= '9') v = v * 10 + (uint64_t)(*s++ - '0'); return v; }

static void liste_laden(void) {
    liste_n = 0;
    int d = vfs_opendir(SE_ROOT);
    if (d >= 0) {
        static struct vfs_dirent e;
        while (vfs_readdir(d, &e) == 0 && liste_n < SE_MAX_LISTE) {
            if (!(e.attributes & VFS_ATTR_DIRECTORY) || e.name[0] == '.') continue;
            if (strlen(e.name) != 15) continue;
            struct se_eintrag* s = &liste[liste_n];
            memset(s, 0, sizeof(*s));
            t_an(s->name, 0, e.name, sizeof(s->name));
            char sp[SE_PFAD]; int p = t_an(sp, 0, SE_ROOT, SE_PFAD); p = t_an(sp, p, "\\", SE_PFAD); p = t_an(sp, p, e.name, SE_PFAD);
            t_an(sp, p, "\\STAND.TXT", SE_PFAD);
            int fd = vfs_open(sp);
            if (fd >= 0) {
                char b[200]; int n = vfs_read(fd, b, sizeof(b) - 1); vfs_close(fd);
                if (n > 0) {
                    b[n] = 0;
                    for (int i = 0; i < n; i++) {
                        if (b[i] == 'A' && b[i+1] == 'R' && b[i+2] == 'T' && b[i+3] == '=') s->art = b[i+4];
                        if (b[i] == 'D' && b[i+1] == 'A' && b[i+2] == 'T' && b[i+3] == 'E' && b[i+4] == 'I' && b[i+5] == 'E' && b[i+6] == 'N' && b[i+7] == '=') s->dateien = zahl_nach(b + i + 8);
                        if (b[i] == 'B' && b[i+1] == 'Y' && b[i+2] == 'T' && b[i+3] == 'E' && b[i+4] == 'S' && b[i+5] == '=') s->bytes = zahl_nach(b + i + 6);
                    }
                }
            }
            liste_n++;
        }
        vfs_closedir(d);
    }
    for (int i = 1; i < liste_n; i++) {              /* neueste zuerst */
        struct se_eintrag t = liste[i]; int j = i - 1;
        while (j >= 0 && strcmp(liste[j].name, t.name) < 0) { liste[j + 1] = liste[j]; j--; }
        liste[j + 1] = t;
    }
    for (int i = 0; i < liste_n; i++) {
        struct se_eintrag* s = &liste[i];
        char* z = zeilen[i]; int p = 0; const char* n = s->name;
        p = t_an(z, p, "", 96);
        z[p++] = n[6]; z[p++] = n[7]; z[p++] = '.'; z[p++] = n[4]; z[p++] = n[5]; z[p++] = '.';
        z[p++] = n[0]; z[p++] = n[1]; z[p++] = n[2]; z[p++] = n[3]; z[p++] = ' ';
        z[p++] = n[9]; z[p++] = n[10]; z[p++] = ':'; z[p++] = n[11]; z[p++] = n[12]; z[p] = 0;
        if (!s->art) { p = t_an(z, p, "   unvollstaendig (wird nicht angeboten)", 96); }
        else {
            p = t_an(z, p, s->art == 'K' ? "   Kernel + Bootloader" : (s->art == 'G' ? "   Ganze Platte" : "   Manuell"), 96);
            p = t_an(z, p, ", ", 96); p = z_an(z, p, s->dateien, 96); p = t_an(z, p, " Dateien, ", 96); gr_an(z, p, s->bytes, 96);
        }
        zeigerliste[i] = z;
    }
    int alt = wl.ausgewaehlt;
    wg_liste_init(&wl, zeigerliste, liste_n);
    wl.ausgewaehlt = (alt >= 0 && alt < liste_n) ? alt : -1;
}

/* ═══ Fenster ═══ */
#define W_BREITE   560
#define W_HOEHE    470
#define Y_MODUS    0
#define Y_BESCHR   62
#define Y_BROWSER  100
#define B_ZEILEN   11
#define B_ZEILE_H  16
#define Y_AKTION   330
#define Y_STATUS   364
#define X_SB       520
#define X_OEFFNEN  448

static int win_id = -1;
WM_ID_REG(win_id)
static int ansicht = 0;                 /* 0 neue Sicherung, 1 vorhandene */
static int modus = ART_K;
static int loesch_frage = 0;            /* 1 = "Wirklich loeschen?" laeuft fuer die gewaehlte Sicherung */

/* Browser (Manuell) */
static char b_pfad[SE_PFAD] = "C:\\";
struct b_eintrag { char name[VFS_MAX_NAME]; uint8_t ordner; };
static struct b_eintrag b_e[SE_MAX_EINTR];
static int b_n, b_erster, b_abgeschnitten;

static void browser_laden(void) {
    b_n = 0; b_erster = 0; b_abgeschnitten = 0;
    int d = vfs_opendir(b_pfad);
    if (d < 0) return;
    static struct vfs_dirent e;
    while (vfs_readdir(d, &e) == 0) {
        if (strcmp(e.name, ".") == 0 || strcmp(e.name, "..") == 0) continue;
        if (e.attributes & VFS_ATTR_VOLUME) continue;
        if (b_n >= SE_MAX_EINTR) { b_abgeschnitten = 1; break; }
        t_an(b_e[b_n].name, 0, e.name, VFS_MAX_NAME);
        b_e[b_n].ordner = (e.attributes & VFS_ATTR_DIRECTORY) ? 1 : 0;
        b_n++;
    }
    vfs_closedir(d);
}
static void b_voll(int i, char* out) { pfad_zusammen(b_pfad, b_e[i].name, out); }
static int sel_index(const char* pfad) { for (int i = 0; i < sel_n; i++) if (ci_gleich(sel[i], pfad)) return i; return -1; }
static void sel_umschalten(const char* pfad) {
    int i = sel_index(pfad);
    if (i >= 0) { for (int k = i; k + 1 < sel_n; k++) memcpy(sel[k], sel[k + 1], SE_PFAD); sel_n--; return; }
    if (sel_n >= SE_MAX_SEL) { t_an(meldung, 0, "Mehr als 64 Eintraege lassen sich nicht anhaken.", sizeof(meldung)); return; }
    t_an(sel[sel_n++], 0, pfad, SE_PFAD);
}
static void b_hoch(void) {
    int l = (int)strlen(b_pfad);
    if (l <= 3) return;
    if (b_pfad[l - 1] == '\\') l--;
    while (l > 3 && b_pfad[l - 1] != '\\') l--;
    b_pfad[l > 3 ? l - 1 : 3] = 0;
    if (l <= 3) t_an(b_pfad, 0, "C:\\", SE_PFAD);
    browser_laden();
}

static void status_zeilen(uint32_t x, uint32_t y) {
    char z[200]; int p;
    if (phase == PH_SCAN) {
        p = t_an(z, 0, "Groesse wird ermittelt... ", sizeof(z)); p = z_an(z, p, dateien, sizeof(z)); t_an(z, p, " Dateien", sizeof(z));
        wg_text(x, y, z, 0);
    } else if (phase == PH_KOPIE) {
        p = t_an(z, 0, "Sicherung laeuft... ", sizeof(z));
        if (j_art == ART_G && sc_bytes) { p = z_an(z, p, bytes * 100 / sc_bytes, sizeof(z)); p = t_an(z, p, " % (", sizeof(z)); }
        p = z_an(z, p, dateien, sizeof(z)); p = t_an(z, p, " Dateien, ", sizeof(z)); p = gr_an(z, p, bytes, sizeof(z));
        if (j_art == ART_G && sc_bytes) t_an(z, p, ")", sizeof(z));
        wg_text(x, y, z, 0);
    } else if (meldung[0]) {
        wg_text(x, y, meldung, 0);
        /* zweite Zeile bei langen Meldungen */
        if (strlen(meldung) > 62) wg_text(x, y + 14, meldung + 62, 0);
    }
}

static void paint(int id, uint32_t x, uint32_t y, uint32_t w, uint32_t h) {
    (void)id;
    fb_fill_rect(x, y, w, h, WG_HINTERGRUND);
    int laeuft = phase != PH_AUS;

    wg_knopf(x, y, 250, WG_KNOPF_H, "Neue Sicherung", ansicht == 0, 1);
    wg_knopf(x + 256, y, 250, WG_KNOPF_H, "Vorhandene Sicherungen", ansicht == 1, 1);
    y += 32;

    if (ansicht == 1) {
        char kopf[80]; int p = t_an(kopf, 0, "Liegen in C:\\WIN95OS\\SICHERUNGEN (", sizeof(kopf));
        p = z_an(kopf, p, liste_n, sizeof(kopf)); t_an(kopf, p, " Stueck):", sizeof(kopf));
        wg_text(x, y, kopf, 0);
        wg_liste_zeichnen(&wl, x, y + 16, 506, 220);
        int sel_ok = wl.ausgewaehlt >= 0 && wl.ausgewaehlt < liste_n;
        if (!loesch_frage) {
            wg_knopf(x, y + 244, 150, WG_KNOPF_H, "Loeschen...", 0, sel_ok && !laeuft);
        } else {
            wg_text(x, y + 240, "Diese Sicherung wird endgueltig geloescht.", 0);
            wg_knopf(x, y + 258, 150, WG_KNOPF_H, "Ja, loeschen", 0, 1);
            wg_knopf(x + 160, y + 258, 150, WG_KNOPF_H, "Nein", 0, 1);
        }
        wg_text(x, y + 292, "Zurueckgespielt wird im Bootmanager:", 1);
        wg_text(x, y + 306, "Wiederherstellung > Erweiterte Sicherung zurueckspielen.", 1);
        if (meldung[0] && !laeuft) wg_text(x, y + 324, meldung, 0);
        return;
    }

    wg_punkt(x, y + Y_MODUS,      "1. Nur Kernel + Bootloader", modus == ART_K, !laeuft);
    wg_punkt(x, y + Y_MODUS + 18, "2. Ganze Platte (C:)",      modus == ART_G, !laeuft);
    wg_punkt(x, y + Y_MODUS + 36, "3. Manuell (selbst auswaehlen)", modus == ART_M, !laeuft);

    if (modus == ART_K) {
        wg_text(x, y + Y_BESCHR, "Kopiert \\kernel.bin und \\EFI\\WIN95OS\\BOOTX64.EFI (mit .SUM, falls da)", 1);
        wg_text(x, y + Y_BESCHR + 14, "nach C:\\WIN95OS\\SICHERUNGEN. Die Sicherung liegt auf derselben Platte.", 1);
    } else if (modus == ART_G) {
        wg_text(x, y + Y_BESCHR, "Kopiert alles auf C: (ausser den erweiterten Sicherungen selbst) auf", 1);
        wg_text(x, y + Y_BESCHR + 14, "dieselbe Platte. Vorher wird die Groesse ermittelt und angezeigt.", 1);
    } else {
        char z[96]; int p = t_an(z, 0, "Angehakt: ", sizeof(z)); p = z_an(z, p, sel_n, sizeof(z));
        p = t_an(z, p, " (Ordner werden mit allem Inhalt gesichert, Auswahl wird nicht gemerkt)", sizeof(z));
        wg_text(x, y + Y_BESCHR, "Haken setzen, Ordner mit \"Oeffnen\" betreten.", 1);
        wg_text(x, y + Y_BESCHR + 14, z, 1);
        wg_text(x, y + Y_BROWSER - 14, b_pfad, 0);
        fb_fill_rect(x, y + Y_BROWSER, 518, B_ZEILEN * B_ZEILE_H + 2, WG_FELD);
        fb_draw_rect(x, y + Y_BROWSER, 518, B_ZEILEN * B_ZEILE_H + 2, 0x00808080);
        for (int r = 0; r < B_ZEILEN; r++) {
            int i = b_erster + r;
            if (i >= b_n) break;
            char voll[SE_PFAD]; b_voll(i, voll);
            char nm[VFS_MAX_NAME + 2]; int p2 = t_an(nm, 0, b_e[i].name, sizeof(nm));
            if (b_e[i].ordner) t_an(nm, p2, "\\", sizeof(nm));
            wg_haekchen(x + 3, y + Y_BROWSER + 1 + r * B_ZEILE_H, nm, sel_index(voll) >= 0, !laeuft);
            if (b_e[i].ordner) wg_knopf(x + X_OEFFNEN, y + Y_BROWSER + 1 + r * B_ZEILE_H, 66, B_ZEILE_H, "Oeffnen", 0, !laeuft);
        }
        wg_rollbalken_zeichnen(x + X_SB, y + Y_BROWSER, B_ZEILEN * B_ZEILE_H + 2, b_n, B_ZEILEN, b_erster);
        wg_knopf(x, y + Y_BROWSER + B_ZEILEN * B_ZEILE_H + 6, 150, 20, "Eine Ebene hoch", 0, !laeuft && strlen(b_pfad) > 3);
        if (b_abgeschnitten) wg_text(x + 160, y + Y_BROWSER + B_ZEILEN * B_ZEILE_H + 10, "(Ordner hat mehr als 128 Eintraege - nur die ersten)", 1);
    }

    if (phase == PH_BEREIT) {
        uint64_t gesamt = 0, frei = 0;
        vfs_laufwerk_platz('C', &gesamt, &frei);
        char z[200]; int p;
        p = t_an(z, 0, "Ganze Platte: ", sizeof(z)); p = z_an(z, p, sc_dateien, sizeof(z)); p = t_an(z, p, " Dateien, ", sizeof(z)); p = gr_an(z, p, sc_bytes, sizeof(z));
        wg_text(x, y + Y_AKTION, z, 0);
        p = t_an(z, 0, "Frei auf C: ", sizeof(z)); p = gr_an(z, p, frei, sizeof(z));
        p = t_an(z, p, ". Die Sicherung belegt auf derselben Platte mindestens so viel.", sizeof(z));
        wg_text(x, y + Y_AKTION + 14, z, 0);
        if (sc_bytes > frei) wg_text(x, y + Y_AKTION + 28, "Nach dieser Rechnung reicht der Platz nicht; die Sicherung bricht dann ab und wird entfernt.", 0);
        wg_knopf(x, y + Y_AKTION + 48, 150, WG_KNOPF_H, "Trotzdem sichern", 0, 1);
        wg_knopf(x + 160, y + Y_AKTION + 48, 150, WG_KNOPF_H, "Abbrechen", 0, 1);
        return;
    }
    if (laeuft) wg_knopf(x, y + Y_AKTION, 150, WG_KNOPF_H, "Abbrechen", 0, 1);
    else        wg_knopf(x, y + Y_AKTION, 150, WG_KNOPF_H, "Sicherung starten", 0, 1);
    status_zeilen(x, y + Y_STATUS - 4 + 0);
}

static void event(int id, int type, int p1, int p2) {
    if (type == WM_EVENT_CLOSE) { wm_destroy_window(id); win_id = -1; return; }
    if (type == WM_EVENT_SCROLL) {
        if (ansicht == 0 && modus == ART_M) {
            b_erster += p1 * 3;
            if (b_erster > b_n - B_ZEILEN) b_erster = b_n - B_ZEILEN;
            if (b_erster < 0) b_erster = 0;
            wm_mark_dirty();
        }
        return;
    }
    if (type != WM_EVENT_CLICK) return;
    int32_t ox, oy; wm_client_offset(id, &ox, &oy);
    int32_t rx = p1 - ox, ry = p2 - oy;
    int laeuft = phase != PH_AUS;

    if (wg_knopf_getroffen(0, 0, 250, WG_KNOPF_H, rx, ry)) { ansicht = 0; wm_mark_dirty(); return; }
    if (wg_knopf_getroffen(256, 0, 250, WG_KNOPF_H, rx, ry)) { ansicht = 1; loesch_frage = 0; liste_laden(); wm_mark_dirty(); return; }
    ry -= 32;

    if (ansicht == 1) {
        if (!loesch_frage) {
            if (wg_liste_klick(&wl, 0, 16, 506, 220, rx, ry) >= 0) { wm_mark_dirty(); return; }
            int sel_ok = wl.ausgewaehlt >= 0 && wl.ausgewaehlt < liste_n;
            if (sel_ok && !laeuft && wg_knopf_getroffen(0, 244, 150, WG_KNOPF_H, rx, ry)) { loesch_frage = 1; meldung[0] = 0; wm_mark_dirty(); }
        } else {
            if (wg_knopf_getroffen(0, 258, 150, WG_KNOPF_H, rx, ry)) {
                int i = wl.ausgewaehlt;
                if (i >= 0 && i < liste_n) {
                    char ord[SE_PFAD]; int p = t_an(ord, 0, SE_ROOT, SE_PFAD); p = t_an(ord, p, "\\", SE_PFAD); t_an(ord, p, liste[i].name, SE_PFAD);
                    if (vfs_loeschen_baum(ord) == 0) t_an(meldung, 0, "Sicherung geloescht.", sizeof(meldung));
                    else t_an(meldung, 0, "Die Sicherung liess sich nicht vollstaendig loeschen.", sizeof(meldung));
                }
                loesch_frage = 0; wl.ausgewaehlt = -1; liste_laden(); wm_mark_dirty();
            } else if (wg_knopf_getroffen(160, 258, 150, WG_KNOPF_H, rx, ry)) { loesch_frage = 0; wm_mark_dirty(); }
        }
        return;
    }

    if (phase == PH_BEREIT) {
        if (wg_knopf_getroffen(0, Y_AKTION + 48, 150, WG_KNOPF_H, rx, ry)) se_bestaetigt();
        else if (wg_knopf_getroffen(160, Y_AKTION + 48, 150, WG_KNOPF_H, rx, ry)) se_abbrechen();
        return;
    }
    if (!laeuft) {
        if (wg_punkt_getroffen(0, Y_MODUS, "1. Nur Kernel + Bootloader", rx, ry)) { modus = ART_K; meldung[0] = 0; wm_mark_dirty(); return; }
        if (wg_punkt_getroffen(0, Y_MODUS + 18, "2. Ganze Platte (C:)", rx, ry)) { modus = ART_G; meldung[0] = 0; wm_mark_dirty(); return; }
        if (wg_punkt_getroffen(0, Y_MODUS + 36, "3. Manuell (selbst auswaehlen)", rx, ry)) {
            modus = ART_M; meldung[0] = 0;
            if (b_n == 0 && !b_abgeschnitten) browser_laden();
            wm_mark_dirty(); return;
        }
    }
    if (wg_knopf_getroffen(0, Y_AKTION, 150, WG_KNOPF_H, rx, ry)) {
        if (laeuft) se_abbrechen(); else se_starten(modus);
        wm_mark_dirty();
        return;
    }
    if (modus == ART_M && !laeuft) {
        if (wg_knopf_getroffen(0, Y_BROWSER + B_ZEILEN * B_ZEILE_H + 6, 150, 20, rx, ry) && strlen(b_pfad) > 3) { b_hoch(); wm_mark_dirty(); return; }
        int pos = b_erster, zv = -1;
        if (wg_rollbalken_klick(X_SB, Y_BROWSER, B_ZEILEN * B_ZEILE_H + 2, b_n, B_ZEILEN, 1, &pos, &zv, rx, ry)) { b_erster = pos; wm_mark_dirty(); return; }
        for (int r = 0; r < B_ZEILEN; r++) {
            int i = b_erster + r;
            if (i >= b_n) break;
            int zy = Y_BROWSER + 1 + r * B_ZEILE_H;
            if (b_e[i].ordner && wg_knopf_getroffen(X_OEFFNEN, zy, 66, B_ZEILE_H, rx, ry)) {
                char voll[SE_PFAD]; b_voll(i, voll);
                t_an(b_pfad, 0, voll, SE_PFAD);
                browser_laden(); wm_mark_dirty(); return;
            }
            char nm[VFS_MAX_NAME + 2]; int p2 = t_an(nm, 0, b_e[i].name, sizeof(nm));
            if (b_e[i].ordner) t_an(nm, p2, "\\", sizeof(nm));
            if (wg_haekchen_getroffen(3, zy, nm, rx, ry)) {
                char voll[SE_PFAD]; b_voll(i, voll);
                meldung[0] = 0;
                sel_umschalten(voll); wm_mark_dirty(); return;
            }
        }
    }
}

void programm_sicherung_erw_open(void) {
    if (win_id >= 0) { wm_focus_window(win_id); return; }
    win_id = wm_create_window("Erweiterte Sicherung", 120, 20, W_BREITE, W_HOEHE, 0);
    if (win_id < 0) return;
    ansicht = 0; modus = ART_K; loesch_frage = 0;
    sel_n = 0;                                  /* Auswahl wird bewusst nicht gemerkt */
    t_an(b_pfad, 0, "C:\\", SE_PFAD); b_n = 0; b_erster = 0; b_abgeschnitten = 0;
    if (phase == PH_AUS) meldung[0] = 0;
    wm_set_paint_callback(win_id, paint);
    wm_set_event_callback(win_id, event);
}
