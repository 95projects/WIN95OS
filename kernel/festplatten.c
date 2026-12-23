/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
/*
 * festplatten.c — Festplattenverwaltung (Systemsteuerung), grafisches Gegenstueck zu diskpart.
 *
 * Benutzt dieselben Bausteine wie diskpart (gpt.c, mkfs_fat32.c/exfat.c, diskpart_kernel.c/dpb_*),
 * Formatieren als FAT32 oder exFAT (Nov 2026; Vorauswahl wie Windows: bis 32 GB FAT32, darueber exFAT),
 * mit denselben Regeln: 1-MB-Ausrichtung, nur 512-Byte-Sektoren, die Systemplatte ist vor
 * "Partitionstabelle loeschen" / "Neue Tabelle" geschuetzt, eingehaengte Partitionen lassen sich
 * weder formatieren noch loeschen. Alles Zerstoererische laeuft erst nach einer Bestaetigung
 * ("Ja, ausfuehren") im Fenster selbst - nie ueber warnung_pruefen(), die abschaltbar waere.
 * Zusaetzlich (strenger als diskpart): Die Boot-Partition (ESP) der Systemplatte rueckt dieses
 * Fenster nicht an; wer sie wirklich braucht, nimmt diskpart.
 *
 * Technische Angaben (LBA, Sektorgroesse ...) stehen hinter "Details >>".
 */
#include "programme.h"
#include "wm.h"
#include "framebuffer.h"
#include "font.h"
#include "widgets.h"
#include "string.h"
#include "gpt.h"
#include "mkfs_fat32.h"
#include "diskpart_backend.h"
#include "vfs.h"
#include "geraetekrypto.h"
#include "sprache.h"
#include "sdhci.h"
#include "ata.h"
#include "blockdev.h"

#define FP_ALIGN   2048u          /* 1 MB in Sektoren, wie DP_ALIGN in diskpart.c */
#define FP_MAXE    40
#define FP_ZEILE_B 92
#define FP_W       760          /* Nov 2026: 640 war zu schmal, die Plattenzeile lief unter die Knoepfe */
#define FP_H       470

enum { A_KEINE = 0, A_TABELLE, A_CLEAN, A_FORMAT, A_LOESCHEN };

struct fp_eintrag { int frei; int idx; uint64_t start, ende; char fs[8]; };   /* fs: erkanntes Dateisystem ("" = keins) */   /* frei=1: freier Bereich, sonst gpt.partitionen[idx] */

static int fp_win = -1;
WM_ID_REG(fp_win)
static struct dp_platte fp_platten[16];
static int fp_np, fp_sel_d;
static struct gpt_platte fp_gpt;
static int fp_gpt_ok;
static struct fp_eintrag fp_e[FP_MAXE];
static int fp_ne;
static char fp_zeilen[FP_MAXE][FP_ZEILE_B];
static const char* fp_zeiger[FP_MAXE];
static struct wg_liste fp_liste;
static char fp_msg[110];
static int fp_details;
static int fp_als_esp;

/* wartende Bestaetigung */
static int fp_aktion;
static uint64_t fp_a_start, fp_a_ende;
static char fp_a_label[16];
static int fp_a_fs;            /* MKFS_FS_FAT32 / MKFS_FS_EXFAT */

/* ───────────── Textbausteine ───────────── */
static void app(char* d, const char* s, int max) { int n = (int)strlen(d), i = 0; while (s[i] && n < max - 1) { d[n++] = s[i++]; } d[n] = 0; }
/* feste Textstuecke einzeln uebersetzen (zusammengesetzte Zeilen findet tr() sonst nicht) */
static void app_t(char* d, const char* s, int max) { app(d, tr(s), max); }
static void app_u(char* d, uint64_t v, int max) {
    char t[24]; int l = 0; if (!v) t[l++] = '0';
    while (v) { t[l++] = (char)('0' + v % 10); v /= 10; }
    char o[24]; int p = 0; while (l) o[p++] = t[--l]; o[p] = 0; app(d, o, max);
}
static void pad(char* d, int breite, int max) { int n = (int)strlen(d); while (n < breite && n < max - 1) d[n++] = ' '; d[n] = 0; }
static void app_groesse(char* d, uint64_t sektoren, int max) {
    uint64_t mb = sektoren / 2048;
    if (mb < 10240) { app_u(d, mb, max); app_t(d, " MB", max); }
    else { uint64_t z = (mb * 10) / 1024; app_u(d, z / 10, max); app_t(d, ".", max); app_u(d, z % 10, max); app_t(d, " GB", max); }
}
static const char* typ_text(enum gpt_partitionstyp t) {
    switch (t) {
        case GPT_TYP_ESP: return "ESP";
        case GPT_TYP_MS_BASIC_DATA: return "Daten";
        case GPT_TYP_MS_RESERVIERT: return "Reserviert";
        case GPT_TYP_WINDOWS_WIEDERHERSTELLUNG: return "Wiederherst.";
        default: return "Unbekannt";
    }
}
static void meldung(const char* a, const char* b) { fp_msg[0] = 0; app(fp_msg, tr(a), sizeof fp_msg); if (b) app(fp_msg, tr(b), sizeof fp_msg); }

/* ───────────── Zustand ───────────── */
static char lw_von(const struct dp_platte* d, uint64_t start) {
    char l[32]; int n = vfs_laufwerke_auflisten(l, (int)sizeof l);
    for (int i = 0; i < n; i++)
        if (vfs_laufwerk_ata_drive(l[i]) == d->drive && vfs_laufwerk_partition_lba(l[i]) == (int64_t)start) return l[i];
    return 0;
}

static const struct fp_eintrag* fp_auswahl(void) {
    int s = fp_liste.ausgewaehlt;
    return (s >= 0 && s < fp_ne) ? &fp_e[s] : 0;
}

/* Liste neu aufbauen; wunsch_start = Partition/Bereich, der danach wieder gewaehlt sein soll (0 = keiner). */
static void fp_aktualisieren(uint64_t wunsch_start) {
    fp_np = dpb_platten(fp_platten, 16);
    if (fp_sel_d >= fp_np) fp_sel_d = fp_np - 1;
    if (fp_sel_d < 0) fp_sel_d = 0;
    fp_gpt_ok = 0; fp_ne = 0;
    if (fp_np > 0 && fp_platten[fp_sel_d].sektorgroesse == 512) {
        fp_gpt.gueltig = 0;
        gpt_lesen(fp_platten[fp_sel_d].drive, &fp_gpt);
        fp_gpt_ok = fp_gpt.gueltig;
    }
    if (fp_gpt_ok) {
        /* Partitionen nach Startsektor, dazu freie Bereiche ab 1 MB, zusammengefuehrt */
        int ord[GPT_MAX_PARTITIONEN]; int np = fp_gpt.anzahl_partitionen;
        for (int i = 0; i < np; i++) ord[i] = i;
        for (int i = 0; i < np; i++) for (int j = i + 1; j < np; j++)
            if (fp_gpt.partitionen[ord[j]].start_lba < fp_gpt.partitionen[ord[i]].start_lba) { int t = ord[i]; ord[i] = ord[j]; ord[j] = t; }
        int pi = 0, fi = 0;
        while (fp_ne < FP_MAXE && (pi < np || fi < fp_gpt.anzahl_freie_bereiche)) {
            while (fi < fp_gpt.anzahl_freie_bereiche &&
                   fp_gpt.freie_bereiche[fi].end_lba + 1 - fp_gpt.freie_bereiche[fi].start_lba < FP_ALIGN) fi++;   /* Ausrichtungsluecken ausblenden */
            int nimm_p;
            if (pi >= np) { if (fi >= fp_gpt.anzahl_freie_bereiche) break; nimm_p = 0; }
            else if (fi >= fp_gpt.anzahl_freie_bereiche) nimm_p = 1;
            else nimm_p = fp_gpt.partitionen[ord[pi]].start_lba < fp_gpt.freie_bereiche[fi].start_lba;
            struct fp_eintrag* e = &fp_e[fp_ne++];
            e->fs[0] = 0;
            if (nimm_p) {
                e->frei = 0; e->idx = ord[pi]; e->start = fp_gpt.partitionen[ord[pi]].start_lba; e->ende = fp_gpt.partitionen[ord[pi]].end_lba; pi++;
                mkfs_dateisystem_erkennen(fp_platten[fp_sel_d].drive, e->start, e->fs, (int)sizeof e->fs);
            }
            else { e->frei = 1; e->idx = fi; e->start = fp_gpt.freie_bereiche[fi].start_lba; e->ende = fp_gpt.freie_bereiche[fi].end_lba; fi++; }
        }
    }
    for (int i = 0; i < fp_ne; i++) {
        char* z = fp_zeilen[i]; z[0] = 0;
        struct fp_eintrag* e = &fp_e[i];
        if (e->frei) {
            app_t(z, "--", FP_ZEILE_B); pad(z, 4, FP_ZEILE_B);
            app_t(z, "Freier Platz", FP_ZEILE_B); pad(z, 18, FP_ZEILE_B);
            app_groesse(z, e->ende - e->start + 1, FP_ZEILE_B);
        } else {
            const struct gpt_partition* p = &fp_gpt.partitionen[e->idx];
            app_u(z, (uint64_t)e->idx + 1, FP_ZEILE_B); pad(z, 4, FP_ZEILE_B);
            app_t(z, typ_text(p->typ), FP_ZEILE_B); pad(z, 18, FP_ZEILE_B);
            app_groesse(z, e->ende - e->start + 1, FP_ZEILE_B); pad(z, 30, FP_ZEILE_B);
            app(z, p->name, FP_ZEILE_B); pad(z, 54, FP_ZEILE_B);
            char lw = lw_von(&fp_platten[fp_sel_d], e->start);
            if (lw) { char c[4] = { lw, ':', 0, 0 }; app(z, c, FP_ZEILE_B); }
            if (fp_platten[fp_sel_d].sektorgroesse == 512 && e->start <= 0xFFFFFFFFull) {
                struct gk_status gs = gk_k_status(fp_platten[fp_sel_d].drive, (uint32_t)e->start, e->ende - e->start + 1);
                if (gs.code != GK_ST_NORMAL) { pad(z, 58, FP_ZEILE_B); app(z, tr(gs.code == GK_ST_OFFEN ? "[verschl., offen]" : (gs.code == GK_ST_GESPERRT ? "[verschl., gesperrt]" : "[verschluesselt]")), FP_ZEILE_B); }
            }
        }
        fp_zeiger[i] = z;
    }
    int alt = fp_liste.erster;
    wg_liste_init(&fp_liste, fp_zeiger, fp_ne);
    fp_liste.erster = alt;
    fp_liste.ausgewaehlt = -1;
    if (wunsch_start)
        for (int i = 0; i < fp_ne; i++) if (fp_e[i].start == wunsch_start) { fp_liste.ausgewaehlt = i; break; }
    fp_aktion = A_KEINE;
}

/* ───────────── Vorpruefungen ───────────── */
static int sys_boot(const struct dp_platte* d, const struct fp_eintrag* e) {
    return d->ist_system && !e->frei && fp_gpt.partitionen[e->idx].typ == GPT_TYP_ESP;
}
static int partition_frei_von_nutzung(const struct dp_platte* d, const struct fp_eintrag* e, char* grund, int max) {
    grund[0] = 0;
    if (e->frei) { app_t(grund, "Das ist freier Platz, keine Partition.", max); return 0; }
    if (d->sektorgroesse != 512) { app_t(grund, "Nur Platten mit 512 Byte pro Sektor werden unterstuetzt.", max); return 0; }
    if (sys_boot(d, e)) { app_t(grund, "Das ist die Boot-Partition (ESP) der Systemplatte - sie bleibt hier unangetastet.", max); return 0; }
    char g2[80];
    if (dpb_partition_belegt(d, e->start, g2, 80)) { app_t(grund, "Nicht moeglich: ", max); app(grund, g2, max); return 0; }
    return 1;
}

/* ───────────── Aktionen ───────────── */
static void tun_ausfuehren(void) {
    int art = fp_aktion; fp_aktion = A_KEINE;
    if (fp_np == 0) return;
    struct dp_platte* d = &fp_platten[fp_sel_d];
    const char* fehler = 0;
    if (art == A_TABELLE || art == A_CLEAN) {
        if (d->ist_system) { meldung("Die Systemplatte bleibt unangetastet.", 0); return; }
        if (gpt_schreiben(d->drive, d->sektoren, 0, 0) != 0) { meldung("Fehler: Die leere Partitionstabelle konnte nicht geschrieben werden.", 0); return; }
        dpb_rescan(); fp_aktualisieren(0);
        meldung(art == A_CLEAN ? "Partitionstabelle geloescht (leere GPT angelegt)." : "Leere GPT angelegt.", 0);
    } else if (art == A_LOESCHEN) {
        if (gpt_partition_entfernen(d->drive, fp_a_start, &fehler) != 0) { meldung("Fehler: ", fehler ? fehler : "unbekannt"); return; }
        dpb_rescan(); fp_aktualisieren(0);
        meldung("Partition geloescht.", 0);
    } else if (art == A_FORMAT) {
        if (fp_a_start <= 0xFFFFFFFFull) gk_k_vergessen(d->drive, (uint32_t)fp_a_start, fp_a_ende - fp_a_start + 1);
        if (mkfs_formatieren(d->drive, fp_a_start, fp_a_ende - fp_a_start + 1, fp_a_label, fp_a_fs) != 0) {
            meldung(fp_a_fs == MKFS_FS_EXFAT ? "Fehler beim Formatieren (exFAT: Schreibfehler oder Partition kleiner als 1 MB)."
                                             : "Fehler beim Formatieren (Partition zu klein fuer FAT32? Mindestens ca. 33 MB, oder Schreibfehler).", 0); return;
        }
        dpb_rescan(); fp_aktualisieren(fp_a_start);
        meldung(fp_a_fs == MKFS_FS_EXFAT ? "Formatierung abgeschlossen (exFAT). Mit \"Laufwerk zuweisen\" einhaengen."
                                         : "Formatierung abgeschlossen (FAT32). Mit \"Laufwerk zuweisen\" einhaengen.", 0);
    }
}

static int zahl_lesen(const char* v, uint64_t* out) {
    uint64_t x = 0; if (!*v) return 0;
    for (; *v; v++) { if (*v < '0' || *v > '9') return 0; x = x * 10 + (uint64_t)(*v - '0'); if (x > 100000000ull) return 0; }
    *out = x; return 1;
}

/* Rueckruf "Neue Partition": Text = Groesse in MB, leer = ganzer Bereich */
static uint64_t fp_neu_bereich_start, fp_neu_bereich_ende;
static void neu_fertig(const char* text) {
    if (fp_win < 0 || fp_np == 0) return;
    struct dp_platte* d = &fp_platten[fp_sel_d];
    uint64_t mb = 0; int hat = 0;
    while (*text == ' ') text++;
    if (*text) { if (!zahl_lesen(text, &mb) || mb < 1) { meldung("Bitte eine Zahl in MB eingeben (oder leer lassen = ganzer Bereich).", 0); wm_mark_dirty(); return; } hat = 1; }
    uint64_t s = ((fp_neu_bereich_start + FP_ALIGN - 1) / FP_ALIGN) * FP_ALIGN, e = fp_neu_bereich_ende, pe;
    if (s > e) { meldung("Dieser Bereich ist zu klein.", 0); wm_mark_dirty(); return; }
    if (hat) {
        pe = s + mb * 2048 - 1;
        if (pe > e) { meldung("Die gewuenschte Groesse passt nicht in den gewaehlten freien Bereich.", 0); wm_mark_dirty(); return; }
    } else {
        uint64_t ee = ((e + 1) / FP_ALIGN) * FP_ALIGN; if (ee > s) ee -= 1; else ee = e;
        pe = ee;
    }
    const char* fehler = 0;
    if (gpt_partition_hinzufuegen(d->drive, fp_als_esp ? GPT_TYP_ESP : GPT_TYP_MS_BASIC_DATA, s, pe, fp_als_esp ? "EFI-Systempartition" : "Win95OS Daten", &fehler) != 0) {
        meldung("Fehler: ", fehler ? fehler : "unbekannt"); wm_mark_dirty(); return;
    }
    dpb_rescan(); fp_aktualisieren(s);
    meldung("Partition angelegt. Noch nicht formatiert - als Naechstes \"Formatieren\".", 0);
    wm_mark_dirty();
}

/* Rueckruf "Formatieren": Text = Bezeichnung -> danach Bestaetigung im Fenster */
static void format_label_fertig(const char* text) {
    if (fp_win < 0) return;
    int n = 0; for (; text[n] && n < 11; n++) fp_a_label[n] = (text[n] >= 'a' && text[n] <= 'z') ? (char)(text[n] - 32) : text[n];
    fp_a_label[n] = 0;
    if (!n) { meldung("Die Bezeichnung darf nicht leer sein.", 0); wm_mark_dirty(); return; }
    /* Vorauswahl wie Windows: bis 32 GB FAT32, darueber exFAT; im Bestaetigungsfeld umschaltbar */
    fp_a_fs = (fp_a_ende - fp_a_start + 1) > 32ull * 1024 * 2048 ? MKFS_FS_EXFAT : MKFS_FS_FAT32;
    fp_aktion = A_FORMAT;
    wm_mark_dirty();
}

static uint64_t fp_zu_start;
static void buchstabe_fertig(const char* text) {
    if (fp_win < 0 || fp_np == 0) return;
    char b = text[0]; if (!b) return;
    char m[100]; m[0] = 0;
    dpb_assign(&fp_platten[fp_sel_d], fp_zu_start, b, m, 100);
    meldung(m, 0);
    fp_aktualisieren(fp_zu_start);
    wm_mark_dirty();
}

static char frei_buchstabe(void) {
    for (char c = 'D'; c <= 'Z'; c++) if (!vfs_laufwerk_gemountet(c)) return c;
    return 'D';
}

/* Welche Knoepfe sind gerade nutzbar? Gibt auch den Grund aus, falls nicht (fuer die Statuszeile). */
enum { K_TABELLE, K_NEU, K_FORMAT, K_LOESCHEN, K_ZUWEISEN, K_ENTFERNEN, K_CLEAN, K_AKTUELL, K_ANZ };
static const char* k_text[K_ANZ] = { "Neue Tabelle", "Neue Partition", "Formatieren", "Loeschen", "Laufwerk zuweisen", "Laufwerk entfernen", "Tabelle loeschen", "Aktualisieren" };

static int k_aktiv(int k, char* grund, int max) {
    grund[0] = 0;
    if (k == K_AKTUELL) return 1;
    if (fp_np == 0) { app_t(grund, "Keine Platte gefunden.", max); return 0; }
    const struct dp_platte* d = &fp_platten[fp_sel_d];
    const struct fp_eintrag* e = fp_auswahl();
    if (d->sektorgroesse != 512 && k != K_AKTUELL) { app_t(grund, "Nur Platten mit 512 Byte pro Sektor werden unterstuetzt.", max); return 0; }
    switch (k) {
        case K_TABELLE:
            if (fp_gpt_ok) { app_t(grund, "Die Platte hat schon eine GPT (\"Tabelle loeschen\" fuer einen Neuanfang).", max); return 0; }
            if (d->ist_system) { app_t(grund, "Das System laeuft von dieser Platte.", max); return 0; }
            return 1;
        case K_NEU:
            if (!fp_gpt_ok) { app_t(grund, "Diese Platte hat keine GPT - zuerst \"Neue Tabelle\".", max); return 0; }
            if (!e || !e->frei) { app_t(grund, "Zuerst einen \"Freien Platz\" in der Liste anklicken.", max); return 0; }
            return 1;
        case K_FORMAT:
        case K_LOESCHEN:
            if (!fp_gpt_ok) { app_t(grund, "Diese Platte hat keine GPT.", max); return 0; }
            if (!e) { app_t(grund, "Zuerst eine Partition in der Liste anklicken.", max); return 0; }
            return partition_frei_von_nutzung(d, e, grund, max);
        case K_ZUWEISEN:
            if (!e || e->frei) { app_t(grund, "Zuerst eine Partition in der Liste anklicken.", max); return 0; }
            if (lw_von(d, e->start)) { app_t(grund, "Diese Partition hat schon einen Laufwerksbuchstaben.", max); return 0; }
            return 1;
        case K_ENTFERNEN:
            if (!e || e->frei) { app_t(grund, "Zuerst eine Partition in der Liste anklicken.", max); return 0; }
            { char lw = lw_von(d, e->start);
              if (!lw) { app_t(grund, "Diese Partition hat keinen Laufwerksbuchstaben.", max); return 0; }
              if (lw == 'C') { app_t(grund, "C: ist das Systemlaufwerk und bleibt eingehaengt.", max); return 0; } }
            return 1;
        case K_CLEAN:
            if (d->ist_system) { app_t(grund, "Das System laeuft von dieser Platte - sie bleibt unangetastet.", max); return 0; }
            if (!fp_gpt_ok) { app_t(grund, "Diese Platte hat keine GPT, es gibt nichts zu loeschen.", max); return 0; }
            for (int i = 0; i < fp_gpt.anzahl_partitionen; i++) {
                char g2[80];
                if (dpb_partition_belegt(d, fp_gpt.partitionen[i].start_lba, g2, 80)) { app_t(grund, "Nicht moeglich: ", max); app(grund, g2, max); return 0; }
            }
            return 1;
    }
    return 0;
}

static void k_ausloesen(int k) {
    char grund[110];
    if (!k_aktiv(k, grund, sizeof grund)) { meldung(grund, 0); wm_mark_dirty(); return; }
    if (k == K_AKTUELL) { fp_aktualisieren(fp_auswahl() ? fp_auswahl()->start : 0); meldung("Aktualisiert.", 0); return; }
    const struct dp_platte* d = &fp_platten[fp_sel_d];
    const struct fp_eintrag* e = fp_auswahl();
    meldung("", 0);
    switch (k) {
        case K_TABELLE: fp_aktion = A_TABELLE; break;
        case K_CLEAN:   fp_aktion = A_CLEAN; break;
        case K_LOESCHEN: fp_aktion = A_LOESCHEN; fp_a_start = e->start; fp_a_ende = e->ende; break;
        case K_FORMAT:
            fp_a_start = e->start; fp_a_ende = e->ende;
            programm_eingabe_open("Formatieren", "Bezeichnung des Datentraegers (max. 11 Zeichen):", "NEUES VOL", format_label_fertig, 0);
            break;
        case K_NEU: {
            fp_neu_bereich_start = e->start; fp_neu_bereich_ende = e->ende;
            programm_eingabe_open("Neue Partition", "Groesse in MB (leer = ganzer freier Platz):", "", neu_fertig, 1);
            break; }
        case K_ZUWEISEN: {
            fp_zu_start = e->start;
            char v[2] = { frei_buchstabe(), 0 };
            programm_eingabe_open("Laufwerk zuweisen", "Laufwerksbuchstabe (z.B. D):", v, buchstabe_fertig, 0);
            break; }
        case K_ENTFERNEN: {
            char m[100]; m[0] = 0;
            char lw = lw_von(d, e->start);
            dpb_remove(lw, m, 100);
            meldung(m, 0);
            fp_aktualisieren(e->start);
            break; }
    }
}

/* ───────────── Fenster ───────────── */
#define KN_B 146
#define KN_Y1 302
#define KN_Y2 332
#define LISTE_Y 46
#define LISTE_H 144

static void bestaetigung_text(const char** z1, const char** z2, const char** z3, char* puf1, char* puf2) {
    const struct dp_platte* d = &fp_platten[fp_sel_d];
    puf1[0] = 0; puf2[0] = 0;
    *z3 = "Die Daten sind danach nicht mehr erreichbar.";
    switch (fp_aktion) {
        case A_TABELLE:
            *z1 = "Eine leere GPT ueberschreibt Anfang und Ende der Platte"; *z2 = "(auch eine vorhandene MBR-Tabelle).";
            break;
        case A_CLEAN:
            app_t(puf1, "Die GESAMTE Partitionstabelle von Platte ", 100); app_u(puf1, (uint64_t)fp_sel_d, 100); app_t(puf1, " wird geloescht.", 100);
            *z1 = puf1; *z2 = "Alle Partitionen auf ihr sind danach weg.";
            break;
        case A_LOESCHEN:
            app_t(puf1, "Die Partition (", 100); app_groesse(puf1, fp_a_ende - fp_a_start + 1, 100); app_t(puf1, ") wird aus der Tabelle entfernt.", 100);
            *z1 = puf1; *z2 = "Die Daten bleiben zunaechst auf dem Datentraeger liegen.";
            *z3 = "Sie sind aber nicht mehr erreichbar.";
            break;
        case A_FORMAT:
            app_t(puf1, "ALLE Daten der Partition (", 100); app_groesse(puf1, fp_a_ende - fp_a_start + 1, 100); app_t(puf1, ") gehen verloren.", 100);
            app_t(puf2, "Neue Bezeichnung: ", 100); app(puf2, fp_a_label, 100); app_t(puf2, ". Nicht rueckgaengig zu machen.", 100);
            *z1 = puf1; *z2 = puf2;
            if (fp_a_fs == MKFS_FS_EXFAT) *z3 = "exFAT: Dateien auch ueber 4 GB.";
            else if (fp_a_ende - fp_a_start + 1 > 0xFFFFFFFFull) *z3 = "FAT32: Dateien bis 4 GB; nutzt hoechstens 2 TB, der Rest bleibt frei.";
            else *z3 = "FAT32: Dateien bis 4 GB.";
            break;
        default: *z1 = ""; *z2 = ""; break;
    }
    (void)d;
}

static void fp_paint(int id, uint32_t x, uint32_t y, uint32_t w, uint32_t h) {
    (void)id;
    fb_fill_rect(x, y, w, h, WG_HINTERGRUND);
    int32_t X = (int32_t)x, Y = (int32_t)y;

    /* Plattenwahl */
    wg_text(X + 8, Y + 10, "Platte:", 0);
    wg_knopf(X + 64, Y + 4, 26, WG_KNOPF_H, "<", 0, fp_np > 1);
    wg_knopf(X + 94, Y + 4, 26, WG_KNOPF_H, ">", 0, fp_np > 1);
    char kopf[110]; kopf[0] = 0;
    if (fp_np == 0) app_t(kopf, "keine Platte gefunden", sizeof kopf);
    else {
        const struct dp_platte* d = &fp_platten[fp_sel_d];
        app_t(kopf, "Platte ", sizeof kopf); app_u(kopf, (uint64_t)fp_sel_d, sizeof kopf);
        app_t(kopf, ": ", sizeof kopf); app(kopf, d->name, sizeof kopf);
        app_t(kopf, ", ", sizeof kopf); app_groesse(kopf, d->sektoren * (d->sektorgroesse / 512 ? d->sektorgroesse / 512 : 1), sizeof kopf);
        if (d->ist_system) app_t(kopf, "  [Systemplatte]", sizeof kopf);
    }
    wg_text(X + 130, Y + 10, kopf, 0);
    wg_knopf(X + (int32_t)w - 108, Y + 4, 100, WG_KNOPF_H, fp_details ? "<< Details" : "Details >>", 0, 1);
    wg_knopf(X + (int32_t)w - 258, Y + 4, 140, WG_KNOPF_H, "Verschluesselung...", 0, fp_np > 0);
    wg_knopf(X + (int32_t)w - 336, Y + 4, 70, WG_KNOPF_H, "Tresor...", 0, 1);
    wg_knopf(X + (int32_t)w - 440, Y + 4, 98, WG_KNOPF_H, "Optimieren", 0, fp_np > 0);

    /* Liste */
    wg_text(X + 10, Y + 30, "Nr  Typ           Groesse     Name                    Lw", 1);
    if (fp_np > 0 && !fp_gpt_ok) {
        fb_fill_rect(X + 8, Y + LISTE_Y, w - 16, LISTE_H, 0x00FFFFFF);
        fb_draw_rect(X + 8, Y + LISTE_Y, w - 16, LISTE_H, 0x00404040);
        if (fp_platten[fp_sel_d].sektorgroesse != 512) {
            wg_text(X + 16, Y + LISTE_Y + 8, "Diese Platte hat nicht 512 Byte pro Sektor - nicht unterstuetzt.", 0);
        } else {
            wg_text(X + 16, Y + LISTE_Y + 8, "Auf dieser Platte gibt es keine gueltige GPT-Partitionstabelle.", 0);
            wg_text(X + 16, Y + LISTE_Y + 28, "\"Neue Tabelle\" legt eine leere an (nicht auf der Systemplatte).", 1);
        }
    } else {
        wg_liste_zeichnen(&fp_liste, X + 8, Y + LISTE_Y, w - 16, LISTE_H);
    }

    /* Auswahl-Info */
    {
        char z[110]; z[0] = 0;
        const struct fp_eintrag* e = fp_auswahl();
        if (e && !e->frei) {
            const struct gpt_partition* p = &fp_gpt.partitionen[e->idx];
            app_t(z, "Partition ", sizeof z); app_u(z, (uint64_t)e->idx + 1, sizeof z); app_t(z, ", ", sizeof z); app_t(z, typ_text(p->typ), sizeof z);
            app_t(z, ", ", sizeof z); app_groesse(z, e->ende - e->start + 1, sizeof z);
            char lw = lw_von(&fp_platten[fp_sel_d], e->start);
            app(z, e->fs[0] ? ", " : ", nicht formatiert", sizeof z); app(z, e->fs, sizeof z);
            if (lw) { app_t(z, ", Laufwerk ", sizeof z); char c[3] = { lw, ':', 0 }; app(z, c, sizeof z); } else app_t(z, ", kein Laufwerksbuchstabe", sizeof z);
        } else if (e) {
            app_t(z, "Freier Platz, ", sizeof z); app_groesse(z, e->ende - e->start + 1, sizeof z);
        } else app_t(z, "Nichts gewaehlt.", sizeof z);
        wg_text(X + 10, Y + LISTE_Y + LISTE_H + 6, z, 0);
    }

    if (fp_aktion != A_KEINE) {
        /* Bestaetigung ersetzt die Knoepfe */
        char b1[100], b2[100]; const char *z1, *z2, *z3;
        bestaetigung_text(&z1, &z2, &z3, b1, b2);
        wg_gruppe(X + 8, Y + 218, w - 16, 130, "Bitte bestaetigen");
        wg_text(X + 20, Y + 238, z1, 0);
        wg_text(X + 20, Y + 256, z2, 0);
        wg_text(X + 20, Y + 274, z3, 1);
        if (fp_aktion == A_FORMAT) {
            wg_text(X + 300, Y + 312, "Dateisystem:", 0);
            wg_punkt(X + 400, Y + 312, "FAT32", fp_a_fs == MKFS_FS_FAT32, 1);
            wg_punkt(X + 480, Y + 312, "exFAT", fp_a_fs == MKFS_FS_EXFAT, 1);
        }
        wg_knopf(X + 20, Y + 308, 150, WG_KNOPF_H, "Ja, ausfuehren", 0, 1);
        wg_knopf(X + 180, Y + 308, 110, WG_KNOPF_H, "Abbrechen", 0, 1);
    } else {
        wg_haekchen(X + 10, Y + 276, "Neue Partition als EFI-Systempartition (ESP) anlegen", fp_als_esp, 1);
        for (int k = 0; k < K_ANZ; k++) {
            char g[110];
            int akt = k_aktiv(k, g, sizeof g);
            int cx = X + 8 + (k % 4) * (KN_B + 4);
            int cy = Y + ((k / 4) ? KN_Y2 : KN_Y1);
            wg_knopf(cx, cy, KN_B, WG_KNOPF_H, k_text[k], 0, akt);
        }
    }

    wg_text(X + 10, Y + 366, fp_msg, 0);

    if (fp_details) {
        wg_gruppe(X + 8, Y + 384, w - 16, 84, "Details");
        char z[110];
        if (fp_np > 0) {
            const struct dp_platte* d = &fp_platten[fp_sel_d];
            z[0] = 0; app_t(z, "Laufwerk-Nr. ", sizeof z); app_u(z, (uint64_t)(d->drive < 0 ? 0 : d->drive), sizeof z);
            app_t(z, ", Sektorgroesse ", sizeof z); app_u(z, d->nativ ? d->nativ : d->sektorgroesse, sizeof z); app_t(z, " Byte, Sektoren (zu 512 Byte) ", sizeof z); app_u(z, d->sektoren, sizeof z);
            wg_text(X + 18, Y + 402, z, 0);
            z[0] = 0;
            if (fp_gpt_ok) { app_t(z, "Nutzbar: LBA ", sizeof z); app_u(z, fp_gpt.erster_nutzbarer_lba, sizeof z); app_t(z, " bis ", sizeof z); app_u(z, fp_gpt.letzter_nutzbarer_lba, sizeof z); }
            else app_t(z, "Keine gueltige GPT.", sizeof z);
            wg_text(X + 18, Y + 418, z, 0);
            const struct fp_eintrag* e = fp_auswahl();
            if (e) { z[0] = 0; app(z, e->frei ? "Freier Bereich: LBA " : "Partition: LBA ", sizeof z); app_u(z, e->start, sizeof z); app_t(z, " bis ", sizeof z); app_u(z, e->ende, sizeof z); wg_text(X + 18, Y + 434, z, 0); }
            if (d->drive >= SD_DRIVE_BASIS && sdhci_mmc_details(d->drive, z, sizeof z)) wg_text(X + 18, Y + 450, z, 0);
        }
    }
}

static void fp_event(int id, int type, int p1, int p2) {
    if (type == WM_EVENT_CLOSE) { wm_destroy_window(id); fp_win = -1; return; }
    if (type != WM_EVENT_CLICK) return;
    int32_t ox, oy; wm_client_offset(id, &ox, &oy);
    int32_t rx = p1 - ox, ry = p2 - oy;
    int32_t cx, cy; uint32_t cw, ch; wm_get_client_rect(id, &cx, &cy, &cw, &ch);
    (void)cx; (void)cy;

    if (fp_aktion != A_KEINE) {
        if (wg_knopf_getroffen(20, 308, 150, WG_KNOPF_H, rx, ry)) { tun_ausfuehren(); wm_mark_dirty(); }
        else if (wg_knopf_getroffen(180, 308, 110, WG_KNOPF_H, rx, ry)) { fp_aktion = A_KEINE; meldung("Abgebrochen - nichts veraendert.", 0); wm_mark_dirty(); }
        else if (fp_aktion == A_FORMAT && wg_punkt_getroffen(400, 312, "FAT32", rx, ry)) { fp_a_fs = MKFS_FS_FAT32; wm_mark_dirty(); }
        else if (fp_aktion == A_FORMAT && wg_punkt_getroffen(480, 312, "exFAT", rx, ry)) { fp_a_fs = MKFS_FS_EXFAT; wm_mark_dirty(); }
        return;
    }
    if (fp_np > 1 && wg_knopf_getroffen(64, 4, 26, WG_KNOPF_H, rx, ry)) { fp_sel_d = (fp_sel_d + fp_np - 1) % fp_np; fp_liste.erster = 0; fp_aktualisieren(0); meldung("", 0); wm_mark_dirty(); return; }
    if (fp_np > 1 && wg_knopf_getroffen(94, 4, 26, WG_KNOPF_H, rx, ry)) { fp_sel_d = (fp_sel_d + 1) % fp_np; fp_liste.erster = 0; fp_aktualisieren(0); meldung("", 0); wm_mark_dirty(); return; }
    if (wg_knopf_getroffen((int32_t)cw - 108, 4, 100, WG_KNOPF_H, rx, ry)) { fp_details = !fp_details; wm_mark_dirty(); return; }
    if (wg_knopf_getroffen((int32_t)cw - 336, 4, 70, WG_KNOPF_H, rx, ry)) { gk_ui_tresor(); meldung("", 0); wm_mark_dirty(); return; }
    if (fp_np > 0 && wg_knopf_getroffen((int32_t)cw - 440, 4, 98, WG_KNOPF_H, rx, ry)) {
        /* TRIM (SSD): freie Bereiche des gewaehlten Laufwerks dem Laufwerk melden - nur auf diesen Klick */
        const struct fp_eintrag* e = fp_auswahl();
        char lw = (e && !e->frei) ? lw_von(&fp_platten[fp_sel_d], e->start) : 0;
        if (!lw) meldung("Zuerst eine Partition mit Laufwerksbuchstaben anklicken.", 0);
        else {
            uint64_t sek = 0; int r = vfs_trim(lw, &sek);
            if (r == 0) { fp_msg[0] = 0; app(fp_msg, tr("Optimiert: freie Bereiche gemeldet: "), sizeof fp_msg); app_groesse(fp_msg, sek, sizeof fp_msg); }
            else if (r == -2) meldung("Dieses Laufwerk meldet kein TRIM (nur SATA- und NVMe-SSDs; nicht USB, Karten, Netz, NTFS/ext).", 0);
            else if (r == -3) meldung("Das Laufwerk ist verschluesselt - TRIM wird dort nicht gesendet (freie Bereiche blieben sonst erkennbar).", 0);
            else if (r == -4) meldung("Schreiben ist auf diesem Laufwerk gesperrt.", 0);
            else meldung("Fehler: TRIM wurde vom Laufwerk nicht angenommen.", 0);
        }
        wm_mark_dirty(); return;
    }
    if (fp_np > 0 && wg_knopf_getroffen((int32_t)cw - 258, 4, 140, WG_KNOPF_H, rx, ry)) {
        const struct dp_platte* d = &fp_platten[fp_sel_d];
        const struct fp_eintrag* e = fp_auswahl();
        if (!e || e->frei) meldung("Zuerst eine Partition in der Liste anklicken.", 0);
        else if (d->sektorgroesse != 512) meldung("Nur Platten mit 512 Byte pro Sektor werden unterstuetzt.", 0);
        else if (sys_boot(d, e)) meldung("Die Boot-Partition (ESP) der Systemplatte bleibt unverschluesselt (die Firmware muss sie lesen koennen).", 0);
        else if (e->start > 0xFFFFFFFFull) meldung("Partition liegt zu weit hinten (Grenze 2 TB).", 0);
        else { gk_ui_open(d, e->start, e->ende); meldung("", 0); }
        wm_mark_dirty(); return;
    }
    if (wg_haekchen_getroffen(10, 276, "Neue Partition als EFI-Systempartition (ESP) anlegen", rx, ry)) { fp_als_esp = !fp_als_esp; wm_mark_dirty(); return; }
    for (int k = 0; k < K_ANZ; k++) {
        int bx = 8 + (k % 4) * (KN_B + 4), by = (k / 4) ? KN_Y2 : KN_Y1;
        if (wg_knopf_getroffen(bx, by, KN_B, WG_KNOPF_H, rx, ry)) { k_ausloesen(k); wm_mark_dirty(); return; }
    }
    if (fp_gpt_ok) {
        int i = wg_liste_klick(&fp_liste, 8, LISTE_Y, cw - 16, LISTE_H, rx, ry);
        if (i >= 0) { fp_liste.ausgewaehlt = i; meldung("", 0); wm_mark_dirty(); }
    }
}

void programm_festplatten_open(void) {
    if (fp_win >= 0) { wm_focus_window(fp_win); return; }
    fp_sel_d = 0; fp_details = 0; fp_aktion = A_KEINE; fp_msg[0] = 0; fp_als_esp = 0;
    wg_liste_init(&fp_liste, fp_zeiger, 0);
    fp_aktualisieren(0);
    for (int i = 0; i < fp_np; i++) if (!fp_platten[i].ist_system) { fp_sel_d = i; break; }   /* lieber gleich eine NICHT-Systemplatte zeigen */
    fp_aktualisieren(0);
    fp_win = wm_create_window("Festplattenverwaltung", 60, 20, FP_W, FP_H, 0);
    if (fp_win >= 0) {
        wm_set_paint_callback(fp_win, fp_paint);
        wm_set_event_callback(fp_win, fp_event);
    }
}

/* ═══════════════════════════════════════════
 * Formatieren eines Laufwerks (Kontextmenue im Arbeitsplatz), Dez 2026
 * Dieselben Bausteine wie oben und wie diskpart (mkfs_formatieren); Rueckfrage immer im Fenster.
 * ═══════════════════════════════════════════ */
#define FD_W 420
#define FD_H 270
extern volatile uint32_t vfs_aenderungen;

enum { FD_WAHL = 0, FD_FRAGE, FD_FERTIG };
static int fd_win = -1;
WM_ID_REG(fd_win)
static char fd_lw;
static int fd_drive, fd_schritt, fd_fs, fd_sperre;   /* fd_sperre: 1 = dieses Laufwerk wird nie formatiert */
static uint64_t fd_lba, fd_sektoren;
static char fd_fs_alt[8], fd_text1[110], fd_text2[110];
static struct wg_textfeld fd_name;
static uint8_t fd_sektor[4096];

/* Groesse der Partition hinter fd_drive/fd_lba in 512-Byte-Sektoren, 0 = nicht feststellbar. *esp = EFI-Partition */
static uint64_t fd_groesse(int* esp, int* mbr_eintrag) {
    struct dp_platte pl[16]; int n = dpb_platten(pl, 16);
    *esp = 0; *mbr_eintrag = -1;
    for (int i = 0; i < n; i++) {
        if (pl[i].drive != fd_drive) continue;
        if (pl[i].sektorgroesse != 512) return 0;
        if (fd_lba == 0) return pl[i].sektoren;           /* Datentraeger ohne Partitionstabelle */
        fp_gpt.gueltig = 0; gpt_lesen(fd_drive, &fp_gpt);
        if (fp_gpt.gueltig) {
            for (int k = 0; k < fp_gpt.anzahl_partitionen; k++)
                if (fp_gpt.partitionen[k].start_lba == fd_lba) {
                    *esp = fp_gpt.partitionen[k].typ == GPT_TYP_ESP;
                    return fp_gpt.partitionen[k].end_lba - fd_lba + 1;
                }
            return 0;
        }
        if (ata_read_sectors(fd_drive, 0, 1, fd_sektor) != 0 || fd_sektor[510] != 0x55 || fd_sektor[511] != 0xAA) return 0;
        uint32_t f = blockdev_nativ_sektor(fd_drive) / 512u;
        for (int k = 0; k < 4; k++) {
            const uint8_t* e = fd_sektor + 446 + k * 16;
            uint64_t start = (uint64_t)((uint32_t)e[8] | (uint32_t)e[9] << 8 | (uint32_t)e[10] << 16 | (uint32_t)e[11] << 24) * f;
            uint64_t anz = (uint64_t)((uint32_t)e[12] | (uint32_t)e[13] << 8 | (uint32_t)e[14] << 16 | (uint32_t)e[15] << 24) * f;
            if (e[4] && start == fd_lba) { *mbr_eintrag = k; return anz; }
        }
        return 0;
    }
    return 0;
}

static void fd_melde(const char* a, const char* b) {
    fd_text1[0] = 0; fd_text2[0] = 0; app(fd_text1, tr(a), sizeof fd_text1); if (b) app(fd_text2, tr(b), sizeof fd_text2);
}

static void fd_ausfuehren(void) {
    fd_schritt = FD_FERTIG;
    int esp, mbr; uint64_t sektoren = fd_groesse(&esp, &mbr);
    /* zwischen Rueckfrage und Klick kann der Datentraeger gewechselt worden sein */
    if (sektoren != fd_sektoren || vfs_laufwerk_ata_drive(fd_lw) != fd_drive || vfs_laufwerk_partition_lba(fd_lw) != (int64_t)fd_lba) {
        fd_melde("Der Datentraeger hat sich geaendert.", "Es wurde nichts veraendert."); return;
    }
    if (vfs_laufwerk_offene(fd_lw)) { fd_melde("Auf diesem Laufwerk sind noch Dateien geoeffnet.", "Es wurde nichts veraendert."); return; }

    /* alle Buchstaben dieser Partition aushaengen */
    char l[32]; int n = vfs_laufwerke_auflisten(l, (int)sizeof l);
    for (int i = 0; i < n; i++)
        if (vfs_laufwerk_ata_drive(l[i]) == fd_drive && vfs_laufwerk_partition_lba(l[i]) == (int64_t)fd_lba) vfs_laufwerk_aushaengen(l[i]);
    if (fd_lba <= 0xFFFFFFFFull) gk_k_vergessen(fd_drive, (uint32_t)fd_lba, fd_sektoren);

    char bez[12]; int b = 0;
    for (; fd_name.text[b] && b < 11; b++) bez[b] = (fd_name.text[b] >= 'a' && fd_name.text[b] <= 'z') ? (char)(fd_name.text[b] - 32) : fd_name.text[b];
    bez[b] = 0;
    int r = mkfs_formatieren(fd_drive, fd_lba, fd_sektoren, bez, fd_fs);
    if (r == 0 && mbr >= 0 && ata_read_sectors(fd_drive, 0, 1, fd_sektor) == 0) {   /* MBR-Typ passend zum neuen Dateisystem */
        fd_sektor[446 + mbr * 16 + 4] = fd_fs == MKFS_FS_EXFAT ? 0x07 : 0x0C;
        ata_write_sectors(fd_drive, 0, 1, fd_sektor);
    }
    int m = vfs_laufwerk_mounten(fd_lw, fd_drive, fd_lba);
    vfs_aenderungen++;
    fd_fs_alt[0] = 0; { const char* neu = vfs_laufwerk_dateisystem(fd_lw); if (neu) app(fd_fs_alt, neu, sizeof fd_fs_alt); }
    if (r != 0) fd_melde(fd_fs == MKFS_FS_EXFAT ? "Fehler beim Formatieren (exFAT)." : "Fehler beim Formatieren (FAT32 braucht ca. 33 MB).",
                         m == 0 ? 0 : "Das Laufwerk ist nicht mehr eingehaengt.");
    else fd_melde("Formatierung abgeschlossen.", m == 0 ? 0 : "Das Laufwerk konnte nicht neu eingehaengt werden.");
}

static void fd_paint(int id, uint32_t x, uint32_t y, uint32_t w, uint32_t h) {
    (void)id; (void)w; (void)h;
    fb_fill_rect(x, y, w, h, WG_HINTERGRUND);
    char z[110]; z[0] = 0;
    app_t(z, "Laufwerk ", sizeof z); { char c[4] = { fd_lw, ':', 0, 0 }; app(z, c, sizeof z); }
    if (fd_sektoren) { app(z, "   ", sizeof z); app_groesse(z, fd_sektoren, sizeof z); }
    if (fd_fs_alt[0]) { app(z, "   ", sizeof z); app(z, fd_fs_alt, sizeof z); }
    wg_text(x + 12, y + 10, z, 0);
    if (fd_schritt == FD_FERTIG || fd_sperre) {
        wg_text(x + 12, y + 60, fd_text1, 0);
        wg_text(x + 12, y + 80, fd_text2, 0);
        wg_knopf(x + 300, y + 200, 100, WG_KNOPF_H, "Schliessen", 0, 1);
        return;
    }
    if (fd_schritt == FD_FRAGE) {
        z[0] = 0; app_t(z, "Alle Daten auf diesem Laufwerk gehen verloren.", sizeof z);
        wg_text(x + 12, y + 60, z, 0);
        wg_text(x + 12, y + 84, "Jetzt formatieren?", 0);
        wg_knopf(x + 180, y + 200, 110, WG_KNOPF_H, "Ja, ausfuehren", 0, 1);
        wg_knopf(x + 300, y + 200, 100, WG_KNOPF_H, "Nein", 0, 1);
        return;
    }
    wg_text(x + 12, y + 42, "Dateisystem:", 0);
    wg_punkt(x + 130, y + 42, "FAT32", fd_fs == MKFS_FS_FAT32, 1);
    wg_punkt(x + 230, y + 42, "exFAT", fd_fs == MKFS_FS_EXFAT, 1);
    wg_text(x + 12, y + 80, "Bezeichnung:", 0);
    wg_textfeld_zeichnen(&fd_name, (int32_t)x + 130, (int32_t)y + 76, 160);
    wg_text(x + 12, y + 116, "Art: Schnellformatierung", 0);
    wg_text(x + 12, y + 146, "Alle Daten auf diesem Laufwerk gehen verloren.", 0);
    if (fd_text1[0]) wg_text(x + 12, y + 168, fd_text1, 0);
    wg_knopf(x + 180, y + 200, 110, WG_KNOPF_H, "Starten", 0, 1);
    wg_knopf(x + 300, y + 200, 100, WG_KNOPF_H, "Abbrechen", 0, 1);
}

static void fd_zu(void) { int i = fd_win; fd_win = -1; wm_destroy_window(i); wm_redraw_all(); }

static void fd_event(int id, int type, int p1, int p2) {
    if (type == WM_EVENT_CLOSE) { fd_zu(); return; }
    if (type == WM_EVENT_KEY) {
        if (fd_schritt == FD_WAHL && !fd_sperre && wg_textfeld_taste(&fd_name, (char)p1)) {
            if (fd_name.laenge > 11) { fd_name.laenge = 11; fd_name.text[11] = 0; if (fd_name.cursor > 11) fd_name.cursor = 11; }
            wm_mark_dirty();
        }
        return;
    }
    if (type != WM_EVENT_CLICK) return;
    int32_t ox, oy; wm_client_offset(id, &ox, &oy);
    int32_t rx = p1 - ox, ry = p2 - oy;
    if (fd_schritt == FD_FERTIG || fd_sperre) { if (wg_knopf_getroffen(300, 200, 100, WG_KNOPF_H, rx, ry)) fd_zu(); return; }
    if (fd_schritt == FD_FRAGE) {
        if (wg_knopf_getroffen(180, 200, 110, WG_KNOPF_H, rx, ry)) fd_ausfuehren();
        else if (wg_knopf_getroffen(300, 200, 100, WG_KNOPF_H, rx, ry)) { fd_schritt = FD_WAHL; fd_text1[0] = 0; }
    } else {
        if (wg_punkt_getroffen(130, 42, "FAT32", rx, ry)) fd_fs = MKFS_FS_FAT32;
        else if (wg_punkt_getroffen(230, 42, "exFAT", rx, ry)) fd_fs = MKFS_FS_EXFAT;
        else if (wg_knopf_getroffen(180, 200, 110, WG_KNOPF_H, rx, ry)) fd_schritt = FD_FRAGE;
        else if (wg_knopf_getroffen(300, 200, 100, WG_KNOPF_H, rx, ry)) { fd_zu(); return; }
    }
    wm_mark_dirty();
}

void programm_formatieren_open(char lw) {
    if (lw >= 'a' && lw <= 'z') lw = (char)(lw - 32);
    if (fd_win >= 0) { wm_focus_window(fd_win); return; }
    fd_lw = lw; fd_schritt = FD_WAHL; fd_sperre = 0; fd_text1[0] = 0; fd_text2[0] = 0; fd_sektoren = 0; fd_fs_alt[0] = 0;
    fd_drive = vfs_laufwerk_ata_drive(lw);
    int64_t lba = vfs_laufwerk_partition_lba(lw);
    int esp = 0, mbr = -1;
    if (fd_drive >= 0 && lba >= 0) { fd_lba = (uint64_t)lba; fd_sektoren = fd_groesse(&esp, &mbr); }
    const char* alt = vfs_laufwerk_dateisystem(lw);
    if (alt) app(fd_fs_alt, alt, sizeof fd_fs_alt);
    int sys = vfs_laufwerk_ata_drive('C');
    if (lw == 'C' || (fd_drive == sys && lba == vfs_laufwerk_partition_lba('C'))) { fd_sperre = 1; fd_melde("Das Systemlaufwerk kann nicht formatiert werden,", "waehrend Win95OS davon laeuft."); }
    else if (fd_drive < 0 || lba < 0) { fd_sperre = 1; fd_melde("Netzlaufwerke werden nicht formatiert.", 0); }
    else if (esp && fd_drive == sys) { fd_sperre = 1; fd_melde("Das ist die Boot-Partition (ESP) der Systemplatte.", "Sie wird nur ueber diskpart veraendert."); }
    else if (!fd_sektoren) { fd_sperre = 1; fd_melde("Die Groesse der Partition ist nicht feststellbar.", "(Nur Laufwerke mit 512 Byte pro Sektor.)"); }
    else if (fd_fs_alt[0] == 'e' && fd_fs_alt[1] == 'x' && !vfs_laufwerk_beschreibbar(lw)) { fd_sperre = 1; fd_melde("Das Laufwerk ist schreibgeschuetzt.", 0); }
    /* Vorauswahl wie Windows: bis 32 GB FAT32, darueber exFAT */
    fd_fs = fd_sektoren > 32ull * 1024 * 2048 ? MKFS_FS_EXFAT : MKFS_FS_FAT32;
    char bez[24]; bez[0] = 0; uint32_t sn = 0;
    if (vfs_laufwerk_bezeichnung(lw, bez, (int)sizeof bez, &sn) != 0) bez[0] = 0;
    wg_textfeld_init(&fd_name, bez);
    fd_name.aktiv = 1;
    char t[40]; t[0] = 0; app_t(t, "Formatieren", sizeof t); { char c[4] = { ' ', lw, ':', 0 }; app(t, c, sizeof t); }
    fd_win = wm_create_window(t, 180, 110, FD_W, FD_H, 0);
    if (fd_win >= 0) {
        wm_set_paint_callback(fd_win, fd_paint);
        wm_set_event_callback(fd_win, fd_event);
        wm_redraw_all();
    }
}
