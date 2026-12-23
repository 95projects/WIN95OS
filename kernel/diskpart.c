/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
/*
 * diskpart.c — gemeinsamer Kern des Partitionswerkzeugs (siehe diskpart.h / DISKPART_STATUS.md).
 * Nutzt gpt.c (lesen, Partition hinzufuegen/entfernen, leere Tabelle schreiben) und mkfs_fat32.c (formatieren:
 * FAT32 oder exFAT ueber mkfs_formatieren()).
 * Keine libc: alles, was hier gebraucht wird, steht in diesem File.
 */
#include "diskpart.h"
#include "diskpart_backend.h"
#include "gpt.h"
#include "mkfs_fat32.h"

#define DP_ALIGN 2048u            /* 1 MB */
#define DP_MAXP  16
#define DP_ZEILE 200

/* ───────────── kleine Helfer ───────────── */
static int  dp_len(const char* s) { int n = 0; while (s[n]) n++; return n; }
static void dp_cpy(char* d, const char* s, int max) { int i = 0; while (s[i] && i < max - 1) { d[i] = s[i]; i++; } d[i] = 0; }
static void dp_app(char* d, const char* s, int max) { int n = dp_len(d), i = 0; while (s[i] && n < max - 1) d[n++] = s[i++]; d[n] = 0; }
static char dp_lc(char c) { return (c >= 'A' && c <= 'Z') ? (char)(c + 32) : c; }
static char dp_uc(char c) { return (c >= 'a' && c <= 'z') ? (char)(c - 32) : c; }
static int  dp_gleich_i(const char* a, const char* b) { while (*a && dp_lc(*a) == dp_lc(*b)) { a++; b++; } return *a == 0 && *b == 0; }
static void dp_u64(char* d, uint64_t v, int max) {
    char t[24]; int l = 0;
    if (!v) t[l++] = '0';
    while (v) { t[l++] = (char)('0' + v % 10); v /= 10; }
    char o[24]; int p = 0; while (l) o[p++] = t[--l]; o[p] = 0;
    dp_app(d, o, max);
}
static void dp_pad(char* d, int breite, int max) { int n = dp_len(d); while (n < breite && n < max - 1) d[n++] = ' '; d[n] = 0; }
/* Sektoren (512 Byte) als "123 MB" bzw. "12.5 GB" */
static void dp_groesse(char* d, uint64_t sektoren, int max) {
    uint64_t mb = sektoren / 2048;
    if (mb < 10240) { dp_u64(d, mb, max); dp_app(d, " MB", max); }
    else { uint64_t z = (mb * 10) / 1024; dp_u64(d, z / 10, max); dp_app(d, ".", max); dp_u64(d, z % 10, max); dp_app(d, " GB", max); }
}
static void say(const char* s) { dpb_puts(s); dpb_puts("\n"); }

/* ───────────── Zustand ───────────── */
enum { P_KEINE = 0, P_CLEAN, P_TABELLE, P_LOESCHEN, P_FORMAT };
static int  sel_disk = -1, sel_part = -1;          /* sel_part: Index in der (nach Start sortierten) GPT-Liste */
static int  pending, pend_disk;
static uint64_t pend_start, pend_end;
static char pend_label[16];
static int pend_fs;   /* MKFS_FS_FAT32 / MKFS_FS_EXFAT */
static struct dp_platte platten[16];
static int  n_platten;
static struct gpt_platte gpt;
static char prompt_buf[48];

static void platten_neu(void) { n_platten = dpb_platten(platten, 16); }

static const char* typ_text(enum gpt_partitionstyp t) {
    switch (t) {
        case GPT_TYP_ESP: return "ESP";
        case GPT_TYP_MS_BASIC_DATA: return "Daten";
        case GPT_TYP_MS_RESERVIERT: return "Reserviert";
        case GPT_TYP_WINDOWS_WIEDERHERSTELLUNG: return "Wiederherst.";
        case GPT_TYP_LINUX: return "Linux";
        case GPT_TYP_LINUX_SWAP: return "Linux-Swap";
        default: return "Unbekannt";
    }
}

void dp_start(void) {
    sel_disk = sel_part = -1; pending = P_KEINE;
    say("Win95OS DiskPart - Partitionen verwalten. 'help' zeigt die Befehle, 'exit' beendet.");
    say("Achtung: Aenderungen wirken sofort auf den Datentraeger.");
    platten_neu();
    if (n_platten == 1) { sel_disk = 0; say("Eine Platte gefunden und gewaehlt (Platte 0)."); }
}

const char* dp_prompt(void) {
    prompt_buf[0] = 0;
    dp_app(prompt_buf, pending ? "JA zum Bestaetigen> " : "DISKPART", sizeof(prompt_buf));
    if (!pending) {
        if (sel_disk >= 0) { dp_app(prompt_buf, " P", sizeof(prompt_buf)); dp_u64(prompt_buf, (uint64_t)sel_disk, sizeof(prompt_buf)); }
        if (sel_part >= 0) { dp_app(prompt_buf, ".T", sizeof(prompt_buf)); dp_u64(prompt_buf, (uint64_t)sel_part + 1, sizeof(prompt_buf)); }
        dp_app(prompt_buf, "> ", sizeof(prompt_buf));
    }
    return prompt_buf;
}

/* ───────────── Auswahl-Pruefungen ───────────── */
static int disk_waehlen_noetig(void) {
    if (sel_disk < 0 || sel_disk >= n_platten) { say("Zuerst eine Platte waehlen: 'list disk', dann 'select disk <nr>'."); return 0; }
    return 1;
}
static int sektor_ok(const struct dp_platte* d) {
    if (d->sektorgroesse != 512) {
        char m[DP_ZEILE]; m[0] = 0;
        dp_app(m, "Diese Platte hat ", DP_ZEILE); dp_u64(m, d->sektorgroesse, DP_ZEILE);
        dp_app(m, " Byte pro Sektor - es werden nur 512 Byte unterstuetzt.", DP_ZEILE);
        say(m); return 0;
    }
    return 1;
}
static int gpt_laden(void) {
    gpt.gueltig = 0;
    gpt_lesen(platten[sel_disk].drive, &gpt);
    return gpt.gueltig;
}
static int partition_waehlen_noetig(void) {
    if (!disk_waehlen_noetig()) return 0;
    if (!gpt_laden()) { say("Diese Platte hat keine gueltige GPT-Partitionstabelle."); return 0; }
    if (sel_part < 0 || sel_part >= gpt.anzahl_partitionen) { say("Zuerst eine Partition waehlen: 'list partition', dann 'select partition <nr>'."); return 0; }
    return 1;
}

/* ───────────── Befehle ───────────── */
static void cmd_help(void) {
    say("  list disk                Platten anzeigen");
    say("  select disk <nr>         Platte waehlen");
    say("  list partition           Partitionen (und freien Platz) der Platte");
    say("  select partition <nr>    Partition waehlen");
    say("  detail disk              Einzelheiten zur gewaehlten Platte");
    say("  detail partition         Einzelheiten zur gewaehlten Partition");
    say("  create table             leere GPT anlegen (nur bei Platte ohne GPT)");
    say("  create partition [primary|efi] [size=<MB>] [type=esp|data] [name=<text>]");
    say("                           Partition im freien Platz anlegen (ohne size: alles)");
    say("  format [fs=fat32|exfat] [label=<name>] [quick]");
    say("                           gewaehlte Partition formatieren (ohne fs: bis 32 GB FAT32, darueber exFAT)");
    say("  delete partition         gewaehlte Partition loeschen");
    say("  clean                    GESAMTE Partitionstabelle der Platte loeschen");
    say("  assign letter=<X>        Partition als Laufwerk X: einhaengen (Kernel-Shell)");
    say("  remove letter=<X>        Laufwerk X: aushaengen (Kernel-Shell)");
    say("  list volume | rescan | help | exit");
    say("Zerstoerende Befehle fragen nach: dann JA (Grossbuchstaben) eingeben.");
}

static void cmd_list_disk(void) {
    platten_neu();
    if (n_platten == 0) { say("Keine Platten gefunden."); return; }
    say(" Nr  Name          Groesse     Sektor  GPT  Hinweis");
    for (int i = 0; i < n_platten; i++) {
        struct dp_platte* d = &platten[i];
        char z[DP_ZEILE]; z[0] = 0;
        dp_app(z, i == sel_disk ? "*" : " ", DP_ZEILE); dp_u64(z, (uint64_t)i, DP_ZEILE); dp_pad(z, 5, DP_ZEILE);
        dp_app(z, d->name, DP_ZEILE); dp_pad(z, 18, DP_ZEILE);
        char g[24]; g[0] = 0; dp_groesse(g, d->sektoren * (d->sektorgroesse / 512 ? d->sektorgroesse / 512 : 1), 24);
        dp_app(z, g, DP_ZEILE); dp_pad(z, 30, DP_ZEILE);
        char s[12]; s[0] = 0; dp_u64(s, d->nativ ? d->nativ : d->sektorgroesse, 12); dp_app(z, s, DP_ZEILE); dp_pad(z, 38, DP_ZEILE);
        struct gpt_platte tmp; tmp.gueltig = 0;
        if (d->sektorgroesse == 512) gpt_lesen(d->drive, &tmp);
        dp_app(z, tmp.gueltig ? "ja " : "nein", DP_ZEILE); dp_pad(z, 43, DP_ZEILE);
        if (d->ist_system) dp_app(z, "System (laeuft von hier)", DP_ZEILE);
        else if (d->sektorgroesse != 512) dp_app(z, "nicht unterstuetzt", DP_ZEILE);
        say(z);
    }
}

static void cmd_select_disk(const char* a) {
    platten_neu();
    int v = 0, ok = (a && *a);
    for (const char* p = a; ok && *p; p++) { if (*p < '0' || *p > '9') ok = 0; else v = v * 10 + (*p - '0'); if (v > 1000) ok = 0; }
    if (!ok || v >= n_platten) { say("Ungueltige Plattennummer ('list disk' zeigt die Liste)."); return; }
    sel_disk = v; sel_part = -1;
    char m[DP_ZEILE]; m[0] = 0; dp_app(m, "Platte ", DP_ZEILE); dp_u64(m, (uint64_t)v, DP_ZEILE); dp_app(m, " (", DP_ZEILE); dp_app(m, platten[v].name, DP_ZEILE); dp_app(m, ") ist jetzt gewaehlt.", DP_ZEILE);
    say(m);
}

static void cmd_list_partition(void) {
    if (!disk_waehlen_noetig()) return;
    if (!sektor_ok(&platten[sel_disk])) return;
    if (!gpt_laden()) { say("Diese Platte hat keine gueltige GPT (leer oder anderes Format). 'create table' legt eine an."); return; }
    say(" Nr  Typ           Start      Groesse    FS     Name");
    int pi = 0, fi = 0;
    while (pi < gpt.anzahl_partitionen || fi < gpt.anzahl_freie_bereiche) {
        int frei_zuerst = (pi >= gpt.anzahl_partitionen) ||
                          (fi < gpt.anzahl_freie_bereiche && gpt.freie_bereiche[fi].start_lba < gpt.partitionen[pi].start_lba);
        char z[DP_ZEILE]; z[0] = 0;
        if (frei_zuerst) {
            struct gpt_freier_bereich* f = &gpt.freie_bereiche[fi++];
            uint64_t sek = f->end_lba - f->start_lba + 1;
            if (sek < DP_ALIGN) continue;                                  /* Kleinkram (Ausrichtungsluecken) ausblenden */
            dp_app(z, "     (frei)", DP_ZEILE); dp_pad(z, 18, DP_ZEILE);
            char s[24]; s[0] = 0; dp_u64(s, f->start_lba / 2048, 24); dp_app(s, " MB", 24); dp_app(z, s, DP_ZEILE); dp_pad(z, 29, DP_ZEILE);
            s[0] = 0; dp_groesse(s, sek, 24); dp_app(z, s, DP_ZEILE);
        } else {
            struct gpt_partition* p = &gpt.partitionen[pi];
            dp_app(z, pi == sel_part ? "*" : " ", DP_ZEILE); dp_u64(z, (uint64_t)pi + 1, DP_ZEILE); dp_pad(z, 5, DP_ZEILE);
            dp_app(z, typ_text(p->typ), DP_ZEILE); dp_pad(z, 18, DP_ZEILE);
            char s[24]; s[0] = 0; dp_u64(s, p->start_lba / 2048, 24); dp_app(s, " MB", 24); dp_app(z, s, DP_ZEILE); dp_pad(z, 29, DP_ZEILE);
            s[0] = 0; dp_groesse(s, p->end_lba - p->start_lba + 1, 24); dp_app(z, s, DP_ZEILE); dp_pad(z, 40, DP_ZEILE);
            { char fs[8]; mkfs_dateisystem_erkennen(platten[sel_disk].drive, p->start_lba, fs, (int)sizeof fs); dp_app(z, fs[0] ? fs : "-", DP_ZEILE); }
            dp_pad(z, 47, DP_ZEILE);
            dp_app(z, p->name, DP_ZEILE);
            pi++;
        }
        say(z);
    }
    if (gpt.anzahl_partitionen == 0) say("(keine Partitionen)");
}

static void cmd_select_partition(const char* a) {
    if (!disk_waehlen_noetig()) return;
    if (!gpt_laden()) { say("Diese Platte hat keine gueltige GPT-Partitionstabelle."); return; }
    int v = 0, ok = (a && *a);
    for (const char* p = a; ok && *p; p++) { if (*p < '0' || *p > '9') ok = 0; else v = v * 10 + (*p - '0'); if (v > 1000) ok = 0; }
    if (!ok || v < 1 || v > gpt.anzahl_partitionen) { say("Ungueltige Partitionsnummer ('list partition' zeigt die Liste)."); return; }
    sel_part = v - 1;
    char m[DP_ZEILE]; m[0] = 0; dp_app(m, "Partition ", DP_ZEILE); dp_u64(m, (uint64_t)v, DP_ZEILE); dp_app(m, " ist jetzt gewaehlt.", DP_ZEILE);
    say(m);
}

static void cmd_detail_disk(void) {
    if (!disk_waehlen_noetig()) return;
    struct dp_platte* d = &platten[sel_disk];
    char z[DP_ZEILE];
    z[0] = 0; dp_app(z, "Platte ", DP_ZEILE); dp_u64(z, (uint64_t)sel_disk, DP_ZEILE); dp_app(z, ": ", DP_ZEILE); dp_app(z, d->name, DP_ZEILE); say(z);
    z[0] = 0; dp_app(z, "  Groesse: ", DP_ZEILE); dp_groesse(z, d->sektoren * (d->sektorgroesse / 512 ? d->sektorgroesse / 512 : 1), DP_ZEILE);
    dp_app(z, "  (", DP_ZEILE); dp_u64(z, d->sektoren, DP_ZEILE); dp_app(z, " Sektoren zu ", DP_ZEILE); dp_u64(z, d->sektorgroesse, DP_ZEILE); dp_app(z, " Byte)", DP_ZEILE); say(z);
    if (d->nativ && d->nativ != d->sektorgroesse) {
        z[0] = 0; dp_app(z, "  Echte Sektorgroesse: ", DP_ZEILE); dp_u64(z, d->nativ, DP_ZEILE);
        dp_app(z, " Byte (alle Sektorangaben hier in 512-Byte-Einheiten; Partitionen beginnen und enden auf ganzen Sektoren)", DP_ZEILE); say(z);
    }
    if (d->ist_system) say("  Das System laeuft von dieser Platte.");
    if (!sektor_ok(d)) return;
    if (gpt_laden()) {
        z[0] = 0; dp_app(z, "  GPT: ja, ", DP_ZEILE); dp_u64(z, (uint64_t)gpt.anzahl_partitionen, DP_ZEILE); dp_app(z, " Partition(en), nutzbar ab Sektor ", DP_ZEILE);
        dp_u64(z, gpt.erster_nutzbarer_lba, DP_ZEILE); say(z);
        uint64_t frei = 0; for (int i = 0; i < gpt.anzahl_freie_bereiche; i++) frei += gpt.freie_bereiche[i].end_lba - gpt.freie_bereiche[i].start_lba + 1;
        z[0] = 0; dp_app(z, "  Freier Platz: ", DP_ZEILE); dp_groesse(z, frei, DP_ZEILE); say(z);
    } else say("  GPT: nein (leer oder anderes Format, z.B. MBR)");
}

static void cmd_detail_partition(void) {
    if (!partition_waehlen_noetig()) return;
    struct dp_platte* d = &platten[sel_disk];
    struct gpt_partition* p = &gpt.partitionen[sel_part];
    uint64_t sek = p->end_lba - p->start_lba + 1;
    char z[DP_ZEILE];
    z[0] = 0; dp_app(z, "Partition ", DP_ZEILE); dp_u64(z, (uint64_t)sel_part + 1, DP_ZEILE); dp_app(z, " auf Platte ", DP_ZEILE); dp_u64(z, (uint64_t)sel_disk, DP_ZEILE);
    dp_app(z, " (", DP_ZEILE); dp_app(z, d->name, DP_ZEILE); dp_app(z, ")", DP_ZEILE); say(z);
    z[0] = 0; dp_app(z, "  Typ:       ", DP_ZEILE); dp_app(z, typ_text(p->typ), DP_ZEILE);
    if (p->typ == GPT_TYP_ESP) dp_app(z, " (EFI-Systempartition)", DP_ZEILE);
    else if (p->typ == GPT_TYP_MS_BASIC_DATA) dp_app(z, " (Basisdaten, z.B. FAT32/exFAT/NTFS)", DP_ZEILE);
    say(z);
    {   char fs[8]; z[0] = 0; dp_app(z, "  Dateisystem: ", DP_ZEILE);
        if (mkfs_dateisystem_erkennen(d->drive, p->start_lba, fs, (int)sizeof fs) != 0) dp_app(z, "(Lesefehler)", DP_ZEILE);
        else dp_app(z, fs[0] ? fs : "keins / unbekannt", DP_ZEILE);
        say(z); }
    z[0] = 0; dp_app(z, "  Name:      ", DP_ZEILE); dp_app(z, p->name[0] ? p->name : "(ohne)", DP_ZEILE); say(z);
    z[0] = 0; dp_app(z, "  Groesse:   ", DP_ZEILE); dp_groesse(z, sek, DP_ZEILE); dp_app(z, "  (", DP_ZEILE); dp_u64(z, sek, DP_ZEILE); dp_app(z, " Sektoren)", DP_ZEILE); say(z);
    z[0] = 0; dp_app(z, "  Start:     Sektor ", DP_ZEILE); dp_u64(z, p->start_lba, DP_ZEILE); dp_app(z, "  (", DP_ZEILE); dp_u64(z, p->start_lba / 2048, DP_ZEILE); dp_app(z, " MB)", DP_ZEILE); say(z);
    z[0] = 0; dp_app(z, "  Ende:      Sektor ", DP_ZEILE); dp_u64(z, p->end_lba, DP_ZEILE); say(z);
    char grund[80]; grund[0] = 0;
    if (dpb_partition_belegt(d, p->start_lba, grund, 80)) { z[0] = 0; dp_app(z, "  Status:    in Benutzung - ", DP_ZEILE); dp_app(z, grund, DP_ZEILE); say(z); }
    else say("  Status:    frei (nicht eingehaengt, aenderbar)");
    if (d->ist_system) say("  Hinweis:   Die Platte ist die Systemplatte.");
}

static void cmd_create_table(void) {
    if (!disk_waehlen_noetig()) return;
    struct dp_platte* d = &platten[sel_disk];
    if (!sektor_ok(d)) return;
    if (gpt_laden()) { say("Die Platte hat schon eine GPT. Zum Neuanfang: 'clean' (loescht ALLE Partitionen)."); return; }
    if (d->ist_system) { say("Das System laeuft von dieser Platte - hier wird keine neue Tabelle angelegt."); return; }
    pending = P_TABELLE; pend_disk = sel_disk;
    say("Die Platte hat keine GPT. Eine leere GPT ueberschreibt den Anfang und das Ende der Platte");
    say("(auch eine vorhandene MBR-Tabelle) - vorhandene Daten sind danach nicht mehr erreichbar.");
}

static uint64_t aufrunden(uint64_t v) { return ((v + DP_ALIGN - 1) / DP_ALIGN) * DP_ALIGN; }

static int zahl_param(const char* v, uint64_t* out) {
    uint64_t x = 0; if (!*v) return 0;
    for (; *v; v++) { if (*v < '0' || *v > '9') return 0; x = x * 10 + (uint64_t)(*v - '0'); if (x > 100000000ull) return 0; }
    *out = x; return 1;
}

static void cmd_create_partition(char** kv, int nkv) {
    if (!disk_waehlen_noetig()) return;
    struct dp_platte* d = &platten[sel_disk];
    if (!sektor_ok(d)) return;
    uint64_t size_mb = 0; int hat_size = 0;
    enum gpt_partitionstyp typ = GPT_TYP_MS_BASIC_DATA;
    const char* const name_standard = "Win95OS Daten";
    const char* name = name_standard;
    for (int i = 0; i < nkv; i++) {
        char* k = kv[i]; char* e = k; while (*e && *e != '=') e++;
        if (*e != '=' && dp_gleich_i(k, "primary")) continue;
        if (*e != '=' && (dp_gleich_i(k, "efi") || dp_gleich_i(k, "esp"))) { typ = GPT_TYP_ESP; continue; }     /* Windows-Schreibweise "create partition primary" */
        if (*e != '=') { say("Unbekannter Zusatz (erlaubt: size=, type=, name=)."); return; }
        char key[12]; int kl = (int)(e - k); if (kl > 10) kl = 10; for (int j = 0; j < kl; j++) key[j] = dp_lc(k[j]); key[kl] = 0;
        const char* val = e + 1;
        if (dp_gleich_i(key, "size")) { if (!zahl_param(val, &size_mb) || size_mb < 1) { say("size= erwartet eine Zahl in MB."); return; } hat_size = 1; }
        else if (dp_gleich_i(key, "type")) {
            if (dp_gleich_i(val, "esp") || dp_gleich_i(val, "efi")) typ = GPT_TYP_ESP;
            else if (dp_gleich_i(val, "data")) typ = GPT_TYP_MS_BASIC_DATA;
            else { say("type= kennt esp oder data."); return; }
        } else if (dp_gleich_i(key, "name")) name = val;
        else { say("Unbekannter Zusatz (erlaubt: size=, type=, name=)."); return; }
    }
    if (typ == GPT_TYP_ESP && name == name_standard) name = "EFI-Systempartition";   /* ohne name= */
    if (!gpt_laden()) { say("Diese Platte hat keine GPT. Zuerst 'create table'."); return; }
    uint64_t ps = 0, pe = 0; int gefunden = 0;
    for (int i = 0; i < gpt.anzahl_freie_bereiche; i++) {
        uint64_t s = aufrunden(gpt.freie_bereiche[i].start_lba), e = gpt.freie_bereiche[i].end_lba;
        if (s > e) continue;
        if (hat_size) {
            uint64_t ende = s + size_mb * 2048 - 1;
            if (ende <= e) { ps = s; pe = ende; gefunden = 1; break; }
        } else {
            uint64_t ee = ((e + 1) / DP_ALIGN) * DP_ALIGN; if (ee > s) ee -= 1; else ee = e;     /* auf MB-Grenze enden */
            if (ee > s && (!gefunden || ee - s > pe - ps)) { ps = s; pe = ee; gefunden = 1; }
        }
    }
    if (!gefunden || pe < ps) { say(hat_size ? "Kein freier Bereich ist gross genug fuer diese Groesse." : "Kein freier Platz auf der Platte."); return; }
    const char* fehler = 0;
    if (gpt_partition_hinzufuegen(d->drive, typ, ps, pe, name, &fehler) != 0) {
        char m[DP_ZEILE]; m[0] = 0; dp_app(m, "Fehler: ", DP_ZEILE); dp_app(m, fehler ? fehler : "unbekannt", DP_ZEILE); say(m); return;
    }
    dpb_rescan();
    gpt_laden();
    sel_part = -1;
    for (int i = 0; i < gpt.anzahl_partitionen; i++) if (gpt.partitionen[i].start_lba == ps) sel_part = i;
    char m[DP_ZEILE]; m[0] = 0; dp_app(m, "Partition angelegt: ", DP_ZEILE); dp_groesse(m, pe - ps + 1, DP_ZEILE);
    dp_app(m, ", gewaehlt als Partition ", DP_ZEILE); dp_u64(m, (uint64_t)sel_part + 1, DP_ZEILE); dp_app(m, ". Noch nicht formatiert.", DP_ZEILE); say(m);
}

static void cmd_format(char** kv, int nkv) {
    if (!partition_waehlen_noetig()) return;
    struct dp_platte* d = &platten[sel_disk];
    if (!sektor_ok(d)) return;
    struct gpt_partition* p = &gpt.partitionen[sel_part];
    char label[16]; dp_cpy(label, "NEUES VOL", 16);
    int fs = (p->end_lba - p->start_lba + 1) > 32ull * 1024 * 2048 ? MKFS_FS_EXFAT : MKFS_FS_FAT32;   /* wie Windows */
    for (int i = 0; i < nkv; i++) {
        char* k = kv[i]; char* e = k; while (*e && *e != '=') e++;
        if (*e != '=') {
            if (dp_gleich_i(k, "quick")) continue;   /* schnell formatieren ist hier ohnehin die Art */
            say("Unbekannter Zusatz (erlaubt: fs=fat32|exfat, label=<name>, quick)."); return;
        }
        char key[12]; int kl = (int)(e - k); if (kl > 10) kl = 10; for (int j = 0; j < kl; j++) key[j] = dp_lc(k[j]); key[kl] = 0;
        const char* val = e + 1;
        if (dp_gleich_i(key, "label")) {
            int n = 0; for (; val[n] && n < 11; n++) label[n] = dp_uc(val[n]); label[n] = 0;
            if (n == 0) { say("label= darf nicht leer sein."); return; }
        } else if (dp_gleich_i(key, "fs")) {
            if (dp_gleich_i(val, "fat32")) fs = MKFS_FS_FAT32;
            else if (dp_gleich_i(val, "exfat")) fs = MKFS_FS_EXFAT;
            else { say("Unterstuetzt: fs=fat32 oder fs=exfat (NTFS kann Win95OS nicht anlegen)."); return; }
        }
        else if (dp_gleich_i(key, "quick")) { }
        else { say("Unbekannter Zusatz (erlaubt: fs=fat32|exfat, label=<name>, quick)."); return; }
    }
    char grund[80]; grund[0] = 0;
    if (dpb_partition_belegt(d, p->start_lba, grund, 80)) { char m[DP_ZEILE]; m[0] = 0; dp_app(m, "Nicht moeglich: ", DP_ZEILE); dp_app(m, grund, DP_ZEILE); say(m); return; }
    pending = P_FORMAT; pend_disk = sel_disk; pend_start = p->start_lba; pend_end = p->end_lba; dp_cpy(pend_label, label, 16); pend_fs = fs;
    char m[DP_ZEILE]; m[0] = 0; dp_app(m, "ALLE Daten der Partition ", DP_ZEILE); dp_u64(m, (uint64_t)sel_part + 1, DP_ZEILE); dp_app(m, " (", DP_ZEILE);
    dp_groesse(m, p->end_lba - p->start_lba + 1, DP_ZEILE); dp_app(m, ") gehen verloren. Neue Bezeichnung: ", DP_ZEILE); dp_app(m, label, DP_ZEILE);
    dp_app(m, fs == MKFS_FS_EXFAT ? ", Dateisystem exFAT." : ", Dateisystem FAT32.", DP_ZEILE); say(m);
    if (fs == MKFS_FS_FAT32 && p->end_lba - p->start_lba + 1 > 0xFFFFFFFFull) say("FAT32 nutzt davon hoechstens 2 TB, der Rest bleibt frei.");
}

static void cmd_delete_partition(void) {
    if (!partition_waehlen_noetig()) return;
    struct dp_platte* d = &platten[sel_disk];
    if (!sektor_ok(d)) return;
    struct gpt_partition* p = &gpt.partitionen[sel_part];
    char grund[80]; grund[0] = 0;
    if (dpb_partition_belegt(d, p->start_lba, grund, 80)) { char m[DP_ZEILE]; m[0] = 0; dp_app(m, "Nicht moeglich: ", DP_ZEILE); dp_app(m, grund, DP_ZEILE); say(m); return; }
    pending = P_LOESCHEN; pend_disk = sel_disk; pend_start = p->start_lba; pend_end = p->end_lba;
    char m[DP_ZEILE]; m[0] = 0; dp_app(m, "Partition ", DP_ZEILE); dp_u64(m, (uint64_t)sel_part + 1, DP_ZEILE); dp_app(m, " (", DP_ZEILE);
    dp_app(m, typ_text(p->typ), DP_ZEILE); dp_app(m, ", ", DP_ZEILE); dp_groesse(m, p->end_lba - p->start_lba + 1, DP_ZEILE); dp_app(m, ") wird aus der Tabelle entfernt.", DP_ZEILE); say(m);
    say("Die Daten selbst bleiben zunaechst auf dem Datentraeger, sind aber nicht mehr erreichbar.");
}

static void cmd_clean(void) {
    if (!disk_waehlen_noetig()) return;
    struct dp_platte* d = &platten[sel_disk];
    if (!sektor_ok(d)) return;
    if (d->ist_system) { say("Nicht moeglich: Das System laeuft von dieser Platte."); return; }
    if (gpt_laden()) {
        for (int i = 0; i < gpt.anzahl_partitionen; i++) {
            char grund[80]; grund[0] = 0;
            if (dpb_partition_belegt(d, gpt.partitionen[i].start_lba, grund, 80)) { char m[DP_ZEILE]; m[0] = 0; dp_app(m, "Nicht moeglich: ", DP_ZEILE); dp_app(m, grund, DP_ZEILE); say(m); return; }
        }
    }
    pending = P_CLEAN; pend_disk = sel_disk;
    char m[DP_ZEILE]; m[0] = 0; dp_app(m, "Die GESAMTE Partitionstabelle von Platte ", DP_ZEILE); dp_u64(m, (uint64_t)sel_disk, DP_ZEILE);
    dp_app(m, " (", DP_ZEILE); dp_app(m, d->name, DP_ZEILE); dp_app(m, ") wird geloescht.", DP_ZEILE); say(m);
    say("Alle Partitionen sind danach weg; die Daten sind nicht mehr erreichbar.");
}

static void ausfuehren(void) {
    int art = pending; pending = P_KEINE;
    if (pend_disk < 0 || pend_disk >= n_platten) { say("Plattenliste hat sich geaendert - bitte neu waehlen."); return; }
    struct dp_platte* d = &platten[pend_disk];
    const char* fehler = 0;
    if (art == P_CLEAN || art == P_TABELLE) {
        if (gpt_schreiben(d->drive, d->sektoren, 0, 0) != 0) { say("Fehler: Die leere Partitionstabelle konnte nicht geschrieben werden."); return; }
        dpb_rescan(); sel_part = -1;
        say(art == P_CLEAN ? "Partitionstabelle geloescht (leere GPT angelegt)." : "Leere GPT angelegt.");
    } else if (art == P_LOESCHEN) {
        if (gpt_partition_entfernen(d->drive, pend_start, &fehler) != 0) { char m[DP_ZEILE]; m[0] = 0; dp_app(m, "Fehler: ", DP_ZEILE); dp_app(m, fehler ? fehler : "unbekannt", DP_ZEILE); say(m); return; }
        dpb_rescan(); sel_part = -1;
        say("Partition geloescht.");
    } else if (art == P_FORMAT) {
        say("Formatiere ...");
        if (mkfs_formatieren(d->drive, pend_start, pend_end - pend_start + 1, pend_label, pend_fs) != 0) {
            say(pend_fs == MKFS_FS_EXFAT ? "Fehler beim Formatieren (exFAT: Schreibfehler oder Partition kleiner als 1 MB)."
                                         : "Fehler beim Formatieren (Partition zu klein fuer FAT32? Mindestens ca. 33 MB noetig, oder Schreibfehler).");
            return;
        }
        dpb_rescan();
        say(pend_fs == MKFS_FS_EXFAT ? "Formatierung abgeschlossen (exFAT)." : "Formatierung abgeschlossen (FAT32).");
    }
}

/* ───────────── Zeilenverarbeitung ───────────── */
int dp_zeile(const char* eingabe) {
    char z[DP_ZEILE]; dp_cpy(z, eingabe, DP_ZEILE);
    int n = dp_len(z); while (n > 0 && (z[n - 1] == ' ' || z[n - 1] == '\r')) z[--n] = 0;
    char* s = z; while (*s == ' ') s++;

    if (pending) {
        if (s[0] == 'J' && s[1] == 'A' && s[2] == 0) { ausfuehren(); }
        else { pending = P_KEINE; say("Abgebrochen - nichts veraendert."); }
        return 1;
    }
    if (!*s) return 1;

    char* w[8]; int nw = 0;
    while (*s && nw < 8) { w[nw++] = s; while (*s && *s != ' ') s++; if (*s) { *s++ = 0; while (*s == ' ') s++; } }
    #define IS(i, t) (nw > (i) && dp_gleich_i(w[i], t))

    if (IS(0, "exit") || IS(0, "quit")) { say("DiskPart beendet."); return 0; }
    else if (IS(0, "help") || IS(0, "?")) cmd_help();
    else if (IS(0, "list") && IS(1, "disk")) cmd_list_disk();
    else if (IS(0, "list") && (IS(1, "partition") || IS(1, "part"))) cmd_list_partition();
    else if (IS(0, "list") && (IS(1, "volume") || IS(1, "vol"))) dpb_list_volume();
    else if (IS(0, "select") && IS(1, "disk")) cmd_select_disk(nw > 2 ? w[2] : "");
    else if (IS(0, "select") && (IS(1, "partition") || IS(1, "part"))) cmd_select_partition(nw > 2 ? w[2] : "");
    else if (IS(0, "detail") && IS(1, "disk")) cmd_detail_disk();
    else if (IS(0, "detail") && (IS(1, "partition") || IS(1, "part"))) cmd_detail_partition();
    else if (IS(0, "create") && IS(1, "table")) cmd_create_table();
    else if (IS(0, "create") && (IS(1, "partition") || IS(1, "part"))) cmd_create_partition(&w[2], nw - 2);
    else if (IS(0, "format")) cmd_format(&w[1], nw - 1);
    else if (IS(0, "delete") && (IS(1, "partition") || IS(1, "part"))) cmd_delete_partition();
    else if (IS(0, "clean")) cmd_clean();
    else if (IS(0, "rescan")) { dpb_rescan(); platten_neu(); say("Fertig."); }
    else if (IS(0, "assign") || IS(0, "remove")) {
        int ass = IS(0, "assign");
        char letter = 0;
        if (nw > 1) { const char* k = w[1]; if (dp_lc(k[0]) == 'l' && dp_lc(k[1]) == 'e' && dp_lc(k[2]) == 't' && dp_lc(k[3]) == 't' && dp_lc(k[4]) == 'e' && dp_lc(k[5]) == 'r' && k[6] == '=' && k[7] && !k[8]) letter = dp_uc(k[7]); }
        if (letter < 'A' || letter > 'Z') { say(ass ? "assign letter=<A-Z>" : "remove letter=<A-Z>"); return 1; }
        char meld[100]; meld[0] = 0; int r;
        if (ass) {
            if (!partition_waehlen_noetig()) return 1;
            r = dpb_assign(&platten[sel_disk], gpt.partitionen[sel_part].start_lba, letter, meld, 100);
        } else r = dpb_remove(letter, meld, 100);
        if (r < 0) say("Das gibt es in dieser Umgebung nicht (nur in der Kernel-Shell; in der Bootmanager-Shell: 'vols').");
        else if (r == 0) { char m[DP_ZEILE]; m[0] = 0; dp_app(m, "Fehler: ", DP_ZEILE); dp_app(m, meld, DP_ZEILE); say(m); }
        else say(meld[0] ? meld : "Erledigt.");
    }
    else say("Unbekannter Befehl. 'help' zeigt die Liste.");
    /* Warnstufe 5 (Partitionstabelle: table/delete/clean) bzw. 6 (Formatieren = Sektorzugriff):
     * ist sie abgeschaltet, entfaellt die JA-Rueckfrage - das hat der Nutzer in der
     * Systemsteuerung selbst so eingestellt (Abschalten verlangt dort eine Tippbestaetigung). */
    if (pending) {
        int st = (pending == P_FORMAT) ? 6 : 5;
        if (!dpb_bestaetigung(st)) {
            say(st == 6 ? "Warnstufe 6 ist abgeschaltet - ohne Rueckfrage ausgefuehrt."
                        : "Warnstufe 5 ist abgeschaltet - ohne Rueckfrage ausgefuehrt.");
            ausfuehren();
        }
    }
    #undef IS
    return 1;
}
