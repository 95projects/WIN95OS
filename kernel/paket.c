/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
/*
 * paket.c — Installieren, Auflisten und Entfernen von Programmpaketen (.PKG). Siehe paket.h / paketfmt.h.
 */
#include "paket.h"
#include "paketfmt.h"
#include "wm.h"
#include "widgets.h"
#include "framebuffer.h"
#include "heap.h"
#include "elf.h"
#include "programme.h"
#include "desktop.h"
#include "string.h"
#include "profil.h"
#include "konten.h"

extern void programm_software_aktualisieren(void);

/* ───────── Hilfen ───────── */
static int pk_zahl(char* b, int pos, uint32_t n, int max) {
    char t[12]; int k = 0;
    if (n == 0) t[k++] = '0';
    while (n && k < 11) { t[k++] = (char)('0' + n % 10); n /= 10; }
    while (k && pos < max - 1) b[pos++] = t[--k];
    b[pos] = 0;
    return pos;
}
static int pk_text(char* b, int pos, const char* s, int max) {
    while (*s && pos < max - 1) b[pos++] = *s++;
    b[pos] = 0;
    return pos;
}
/* Pfad zusammensetzen: a\b\c */
static void pk_pfad(char* out, int max, const char* a, const char* b, const char* c) {
    int p = pk_text(out, 0, a, max);
    if (b && b[0]) { p = pk_text(out, p, "\\", max); p = pk_text(out, p, b, max); }
    if (c && c[0]) { p = pk_text(out, p, "\\", max); p = pk_text(out, p, c, max); }
}
static int pk_gleich(const char* a, const char* b) { return pkg_gleich(a, b); }

static void ordner_sicher(const char* pfad) { if (!vfs_exists(pfad)) vfs_mkdir(pfad); }

/* Datei komplett lesen (max. max Bytes). Rueckgabe Laenge oder -1. */
static int datei_lesen(const char* pfad, uint8_t* buf, int max) {
    int fd = vfs_open(pfad);
    if (fd < 0) return -1;
    int n = 0;
    while (n < max) {
        int r = vfs_read(fd, buf + n, (size_t)(max - n));
        if (r <= 0) break;
        n += r;
    }
    vfs_close(fd);
    return n;
}

/* ───────── Bereiche: alle Benutzer / nur aktueller Benutzer ───────── */
static int pk_benutzer(char* out, int max) {
    const char* u = konten_aktueller_benutzer();
    out[0] = 0;
    if (!u || !u[0]) return 0;
    pkg_kopie(out, max, u, max - 1);
    return 1;
}
int paket_benutzer_verfuegbar(void) { char u[40]; return pk_benutzer(u, sizeof u); }

/* Programmordner-Wurzel eines Bereichs (ohne Laufwerk). user nur fuer PAKET_BEREICH_BENUTZER. */
static void basis_prog(int b, const char* user, char* out, int max) {
    if (b == PAKET_BEREICH_ALLE) { pk_text(out, 0, PAKET_ORDNER, max); return; }
    int p = pk_text(out, 0, "\\BENUTZER\\", max); p = pk_text(out, p, user, max); pk_text(out, p, "\\" PAKET_ORDNER_B, max);
}
static void basis_daten(int b, const char* user, char* out, int max) {
    if (b == PAKET_BEREICH_ALLE) { pk_text(out, 0, PAKET_DATEN, max); return; }
    int p = pk_text(out, 0, "\\BENUTZER\\", max); p = pk_text(out, p, user, max); pk_text(out, p, "\\" PAKET_DATEN_B, max);
}
/* Wurzelordner anlegen (bei Benutzerbereich samt Profilordner) */
static void basis_sicher(const char* basis, int b, const char* user) {
    if (b == PAKET_BEREICH_BENUTZER) profil_ordner_sicherstellen(user);
    ordner_sicher(basis);
}

/* ───────── Verzeichnisliste = Ordner mit PROGRAMM.INF ───────── */
static char    ordner_namen[PAKET_MAX][32];
static uint8_t inf_puffer[4096];
static pkg_manifest man_scratch;

static int ordner_auflisten(int b, const char* user) {
    int n = 0;
    char basis[VFS_MAX_PATH]; basis_prog(b, user, basis, sizeof basis);
    int dh = vfs_opendir(basis);
    if (dh < 0) return 0;
    struct vfs_dirent e;
    while (n < PAKET_MAX && vfs_readdir(dh, &e) == 0) {
        if (!(e.attributes & VFS_ATTR_DIRECTORY)) continue;
        if (e.name[0] == '.') continue;
        if (pkg_slen(e.name) > 31) continue;
        pkg_kopie(ordner_namen[n], 32, e.name, 31);
        n++;
    }
    vfs_closedir(dh);
    return n;
}

static int inf_lesen(int b, const char* user, const char* ordner, pkg_manifest* m) {
    char pf[VFS_MAX_PATH], basis[VFS_MAX_PATH];
    basis_prog(b, user, basis, sizeof basis);
    pk_pfad(pf, sizeof pf, basis, ordner, "PROGRAMM.INF");
    int n = datei_lesen(pf, inf_puffer, (int)sizeof inf_puffer);
    if (n <= 0) return -1;
    if (pkg_manifest_lesen((const char*)inf_puffer, (uint32_t)n, m) != PKG_OK) return -1;
    return 0;
}

/* Beide Bereiche der Reihe nach durchgehen: Alle Benutzer, dann (falls angemeldet) der aktuelle Benutzer. */
#define FUER_BEREICHE(b, user) \
    char user[40]; int user##_da = pk_benutzer(user, sizeof user); \
    for (int b = 0; b < (user##_da ? 2 : 1); b++)

int paket_programme(paket_prog* out, int max) {
    static char namen[PAKET_MAX][32];
    int n = 0;
    FUER_BEREICHE(b, user) {
        int nn = ordner_auflisten(b, user);
        for (int i = 0; i < nn; i++) pkg_kopie(namen[i], 32, ordner_namen[i], 31);
        char basis[VFS_MAX_PATH]; basis_prog(b, user, basis, sizeof basis);
        for (int i = 0; i < nn; i++) {
            if (inf_lesen(b, user, namen[i], &man_scratch) != 0) continue;
            for (int k = 0; k < man_scratch.nprog && n < max; k++) {
                paket_prog* p = &out[n++];
                pkg_kopie(p->titel, sizeof p->titel, man_scratch.prog_titel[k], 55);
                pk_pfad(p->pfad, sizeof p->pfad, basis, namen[i], man_scratch.prog_datei[k]);
                pkg_kopie(p->paket, sizeof p->paket, namen[i], 31);
                pkg_kopie(p->version, sizeof p->version, man_scratch.version, 15);
                pkg_kopie(p->rechte, sizeof p->rechte, man_scratch.rechte, 47);
                p->haupt = (k == 0);
                p->bereich = (uint32_t)b;
            }
        }
    }
    return n;
}

/* Pfad eines Paketprogramms zerlegen: Bereich, Benutzer (nur Benutzerbereich) und Paketname. 1 = ja. */
static int pfad_zerlegen(const char* elfpfad, int* b, char* user, int umax, char* name, int nmax) {
    const char* p = elfpfad;
    if ((p[0] == 'C' || p[0] == 'c') && p[1] == ':') p += 2;
    const char* pre = PAKET_ORDNER "\\";
    int i = 0;
    while (pre[i] && pkg_gross(p[i]) == pkg_gross(pre[i])) i++;
    if (!pre[i]) { *b = PAKET_BEREICH_ALLE; user[0] = 0; p += i; }
    else {
        const char* pb = "\\BENUTZER\\";
        i = 0;
        while (pb[i] && pkg_gross(p[i]) == pkg_gross(pb[i])) i++;
        if (pb[i]) return 0;
        p += i;
        int q = 0;
        while (p[q] && p[q] != '\\' && q < umax - 1) { user[q] = p[q]; q++; }
        user[q] = 0;
        if (q == 0 || p[q] != '\\') return 0;
        p += q + 1;
        const char* pi = PAKET_ORDNER_B "\\";
        i = 0;
        while (pi[i] && pkg_gross(p[i]) == pkg_gross(pi[i])) i++;
        if (pi[i]) return 0;
        p += i;
        *b = PAKET_BEREICH_BENUTZER;
    }
    int n = 0;
    while (p[n] && p[n] != '\\' && n < nmax - 1) { name[n] = p[n]; n++; }
    name[n] = 0;
    if (n == 0 || p[n] != '\\') return 0;                 /* nicht direkt unter dem Paketordner: kein Paketprogramm */
    return 1;
}

int paket_programmpfad_ist(const char* pfad) {   /* 1 = liegt in einem Paketordner (beide Bereiche) */
    int b; char user[40], name[32];
    return pfad_zerlegen(pfad, &b, user, sizeof user, name, sizeof name);
}

int paket_rechte_fuer_pfad(const char* elfpfad, uint32_t* maske, char* ordner, int omax, char* daten, int dmax) {
    int b; char user[40], name[32];
    if (!pfad_zerlegen(elfpfad, &b, user, sizeof user, name, sizeof name)) return 0;
    *maske = 0;
    if (inf_lesen(b, user, name, &man_scratch) == 0) *maske = pkg_rechte_maske(man_scratch.rechte);
    char basis[VFS_MAX_PATH];
    basis_prog(b, user, basis, sizeof basis); pk_pfad(ordner, omax, basis, name, 0);
    basis_daten(b, user, basis, sizeof basis); pk_pfad(daten, dmax, basis, name, 0);
    return 1;
}

int paket_laufzeit_fuer_pfad(const char* elfpfad, char* wurzel, int wmax) {
    uint32_t m; char ordner[120], daten[100];
    int b; char user[40], name[32];
    if (!pfad_zerlegen(elfpfad, &b, user, sizeof user, name, sizeof name)) return 0;
    if (!paket_rechte_fuer_pfad(elfpfad, &m, ordner, sizeof ordner, daten, sizeof daten)) return 0;
    if (inf_lesen(b, user, name, &man_scratch) != 0 || man_scratch.laufzeit != 1) return man_scratch.laufzeit == 2 ? 2 : 0;
    if (man_scratch.gemeinsam) { pk_text(wurzel, 0, "\\LINUX", wmax); return 1; }   /* gemeinsame Linux-Wurzel (wie "linux /bin/sh") */
    pk_pfad(wurzel, wmax, daten, "ROOT", 0);
    return 1;
}

int paket_symbol_fuer_pfad(const char* elfpfad, char* out, int max) {
    int b; char user[40], name[32];
    if (!pfad_zerlegen(elfpfad, &b, user, sizeof user, name, sizeof name)) return 0;
    if (inf_lesen(b, user, name, &man_scratch) != 0) return 0;
    char basis[VFS_MAX_PATH]; basis_prog(b, user, basis, sizeof basis);
    if (man_scratch.symbol[0]) { pk_pfad(out, max, basis, name, man_scratch.symbol); return 1; }
    return man_scratch.laufzeit == 2 ? 2 : 0;
}

int paket_endung_start(const char* dateiname, char* startpfad, int max) {
    static char namen[PAKET_MAX][32];
    FUER_BEREICHE(b, user) {
        int nn = ordner_auflisten(b, user);
        for (int i = 0; i < nn; i++) pkg_kopie(namen[i], 32, ordner_namen[i], 31);
        char basis[VFS_MAX_PATH]; basis_prog(b, user, basis, sizeof basis);
        for (int i = 0; i < nn; i++) {
            if (inf_lesen(b, user, namen[i], &man_scratch) != 0) continue;
            for (int k = 0; k < man_scratch.nend; k++) {
                if (pkg_endet_auf(dateiname, man_scratch.end_ext[k]) && pkg_slen(dateiname) > pkg_slen(man_scratch.end_ext[k])) {
                    char pf[VFS_MAX_PATH];
                    pk_pfad(pf, sizeof pf, basis, namen[i], man_scratch.end_datei[k]);
                    pk_text(startpfad, 0, pf, max);
                    return 1;
                }
            }
        }
    }
    return 0;
}

int paket_name_start(const char* name, char* pfad, int max) {
    static paket_prog liste[PAKET_MAX];
    int n = paket_programme(liste, PAKET_MAX);
    char roh[64]; pkg_kopie(roh, sizeof roh, name, 63);
    int l = pkg_slen(roh);
    int benutzer_marke = pkg_endet_auf(roh, PAKET_MARKE_B);
    if (benutzer_marke) { l -= pkg_slen(PAKET_MARKE_B); roh[l] = 0; }
    else if (pkg_endet_auf(roh, PAKET_MARKE)) { l -= pkg_slen(PAKET_MARKE); roh[l] = 0; }
    if (pkg_endet_auf(roh, ".ELF")) { l -= 4; roh[l] = 0; }
    for (int pass = 0; pass < 2; pass++)   /* erst der Treffer im Bereich der Marke (ohne Marke: Alle Benutzer), dann der andere */
        for (int i = 0; i < n; i++) {
            if ((int)liste[i].bereich != (pass == 0 ? benutzer_marke : !benutzer_marke)) continue;
            if (pk_gleich(liste[i].titel, roh)) { pk_text(pfad, 0, liste[i].pfad, max); return 1; }
        }
    return 0;
}

void paket_endungen_text(char* out, int max) {
    static char namen[PAKET_MAX][32];
    int p = 0; out[0] = 0;
    FUER_BEREICHE(b, user) {
        int nn = ordner_auflisten(b, user);
        for (int i = 0; i < nn; i++) pkg_kopie(namen[i], 32, ordner_namen[i], 31);
        for (int i = 0; i < nn; i++) {
            if (inf_lesen(b, user, namen[i], &man_scratch) != 0) continue;
            for (int k = 0; k < man_scratch.nend; k++) {
                char e[8]; pkg_kopie(e, 8, man_scratch.end_ext[k], 7);
                for (int q = 0; e[q]; q++) e[q] = pkg_gross(e[q]);
                if (p) p = pk_text(out, p, " ", max);
                p = pk_text(out, p, e, max);
            }
        }
    }
}

/* ───────── Installationsfenster ───────── */
#define INST_W 420
#define INST_H 490
enum { ST_VORSCHAU = 0, ST_FERTIG = 1, ST_FEHLER = 2 };

static int inst_win = -1, inst_stufe = ST_VORSCHAU;
static uint8_t* inst_buf = 0; static uint32_t inst_len = 0;
static pkg_info inst_info;
static char inst_pfad_pkg[VFS_MAX_PATH];
static char inst_fehler[96];
static char inst_alt_version[16]; static int inst_update = 0;
static int inst_platz_knapp = 0;
static int inst_vergleich = 0;      /* Version neu gegen alt: >0 neuer, 0 gleich/unbekannt, <0 aelter */
static int inst_desktop = 0;        /* Haekchen: Verknuepfung auf dem Desktop anlegen */
static int inst_details = 0;        /* "Details >>" offen (SHA-256 usw.) */
static int inst_details_y = 0;
static int inst_desk_y = 0;         /* Zeile des Haekchens (aus inst_paint, fuer den Klick) */
static int inst_bereich = PAKET_BEREICH_ALLE;   /* wohin installiert wird */
static int inst_bereich_y = 0;      /* Zeile der Auswahlpunkte (aus inst_paint) */
static char inst_user[40];          /* angemeldeter Benutzer beim Oeffnen ("" = keiner) */
#define INST_TXT_ALLE "Fuer alle Benutzer"
#define INST_TXT_BEN  "Nur fuer den aktuellen Benutzer"
#define INST_DESK_TEXT "Verknuepfung auf dem Desktop anlegen"

/* "1.2.10" gegen "1.2.9": Zahlenteile der Reihe nach vergleichen. Rueckgabe >0, 0, <0; 0 auch bei nicht-numerischen Versionen. */
static int version_vergleich(const char* a, const char* b) {
    for (int teil = 0; teil < 6; teil++) {
        uint32_t x = 0, y = 0; int ax = 0, ay = 0;
        while (*a >= '0' && *a <= '9') { x = x * 10 + (uint32_t)(*a - '0'); a++; ax = 1; }
        while (*b >= '0' && *b <= '9') { y = y * 10 + (uint32_t)(*b - '0'); b++; ay = 1; }
        if (!ax && !ay) return 0;
        if (x != y) return x > y ? 1 : -1;
        if (*a == '.') a++; else if (!ax) return 0;
        if (*b == '.') b++;
    }
    return 0;
}

/* Beginnt pfad (VFS, Gross/klein egal) mit praefix? */
static int pfad_beginnt(const char* pfad, const char* praefix) {
    while (*praefix) {
        char a = *pfad, b = *praefix;
        if (a >= 'a' && a <= 'z') a = (char)(a - 32);
        if (b >= 'a' && b <= 'z') b = (char)(b - 32);
        if (a != b) return 0;
        pfad++; praefix++;
    }
    return 1;
}

int desktop_hat_pfad(const char* pfad) {
    for (int i = 0; i < desktop_icon_anzahl(); i++)
        if (desktop_icon_ist_elf(i) && desktop_icon_programm_pfad(i) && pk_gleich(desktop_icon_programm_pfad(i), pfad)) return 1;
    return 0;
}

/* Beim Entfernen: Desktop-Verknuepfungen auf Programme dieses Pakets mit entfernen */
static void desktop_aufraeumen(const char* paketname, int b, const char* user) {
    char basis[VFS_MAX_PATH]; basis_prog(b, user, basis, sizeof basis);
    char pre[VFS_MAX_PATH]; pk_pfad(pre, sizeof pre, basis, paketname, "");
    { int n = pkg_slen(pre); if (n < (int)sizeof pre - 1) { pre[n] = '\\'; pre[n + 1] = 0; } }
    for (int i = desktop_icon_anzahl() - 1; i >= 0; i--)
        if (desktop_icon_ist_elf(i) && desktop_icon_programm_pfad(i) && pfad_beginnt(desktop_icon_programm_pfad(i), pre))
            desktop_verknuepfung_entfernen(i);
}

static void inst_freigeben(void) {
    if (inst_buf) { kfree(inst_buf); inst_buf = 0; }
    inst_len = 0;
}

static void inst_schliessen(void) {
    if (inst_win >= 0) { wm_destroy_window(inst_win); inst_win = -1; }
    inst_freigeben();
}

static void kuerzen(char* out, int max, const char* s, int zeichen) {
    int n = 0;
    while (s[n] && n < zeichen && n < max - 1) { out[n] = s[n]; n++; }
    if (s[n]) { if (n >= 3) { out[n - 1] = '.'; out[n - 2] = '.'; out[n - 3] = '.'; } }
    out[n] = 0;
}

/* Schon installiert? Genug Platz? (fuer den gewaehlten Bereich) */
static void inst_bereich_pruefen(void) {
    char ziel[VFS_MAX_PATH], basis[VFS_MAX_PATH];
    basis_prog(inst_bereich, inst_user, basis, sizeof basis);
    pk_pfad(ziel, sizeof ziel, basis, inst_info.m.name, 0);
    inst_update = 0; inst_alt_version[0] = 0; inst_vergleich = 0; inst_platz_knapp = 0;
    if (vfs_exists(ziel)) {
        inst_update = 1;
        if (inf_lesen(inst_bereich, inst_user, inst_info.m.name, &man_scratch) == 0) { pkg_kopie(inst_alt_version, sizeof inst_alt_version, man_scratch.version, 15); inst_vergleich = version_vergleich(inst_info.m.version, inst_alt_version); }
    }
    uint64_t frei = 0;
    const char* pruef = vfs_exists(ziel) ? ziel : (inst_bereich == PAKET_BEREICH_ALLE ? "\\" : basis);
    if (vfs_platz_fuer_pfad(pruef, &frei) == 0) {
        uint64_t roh = 0; for (int q = 0; q < inst_info.nfiles; q++) roh += inst_info.datei_len[q];
        uint64_t brauch = roh + (uint64_t)(inst_info.nfiles + 2) * 8192u + 65536u;
        if (frei < brauch) inst_platz_knapp = 1;
    }
}

static void inst_paint(int id, uint32_t x, uint32_t y, uint32_t w, uint32_t h) {
    (void)id;
    fb_fill_rect(x, y, w, h, WG_HINTERGRUND);
    const pkg_manifest* m = &inst_info.m;
    char z[128], k[64];
    int bw = 46;                                    /* Zeichen je Zeile */
    int btn_y = (int)h - 12 - WG_KNOPF_H;

    if (inst_stufe == ST_FEHLER) {
        wg_text(x + 8, y + 8, "Das Paket laesst sich nicht installieren.", 0);
        kuerzen(z, sizeof z, inst_fehler, bw); wg_text(x + 8, y + 32, z, 0);
        wg_knopf(x + (w - 100) / 2, y + btn_y, 100, WG_KNOPF_H, "Schliessen", 0, 1);
        return;
    }

    wg_text(x + 8, y + 6, inst_stufe == ST_FERTIG ? "Programm installiert" : "Programm installieren", 0);
    /* Rahmenhoehe nach der Zeilenzahl (mit Beschreibung, Endungen und Laufzeit passten 134 Pixel nicht: "Laufzeit" lag auf dem Rahmen) */
    int zeilen = 5 + (m->beschreibung[0] ? 1 : 0) + (m->nend > 0 ? 1 : 0) + (m->laufzeit ? 1 : 0);
    int gr_h = 18 + zeilen * 16 + 6; if (gr_h < 134) gr_h = 134;
    wg_gruppe(x + 8, y + 24, w - 16, (uint32_t)gr_h, "Paket");
    int ty = (int)y + 42;
    int p = pk_text(z, 0, "Name:       ", sizeof z); kuerzen(k, sizeof k, m->name, 30); p = pk_text(z, p, k, sizeof z);
    wg_text(x + 20, ty, z, 0); ty += 16;
    p = pk_text(z, 0, "Version:    ", sizeof z); p = pk_text(z, p, m->version[0] ? m->version : "-", sizeof z);
    wg_text(x + 20, ty, z, 0); ty += 16;
    p = pk_text(z, 0, "Hersteller: ", sizeof z); kuerzen(k, sizeof k, m->hersteller[0] ? m->hersteller : "-", 30); p = pk_text(z, p, k, sizeof z);
    wg_text(x + 20, ty, z, 0); ty += 16;
    if (m->beschreibung[0]) { kuerzen(z, sizeof z, m->beschreibung, bw - 3); wg_text(x + 20, ty, z, 1); ty += 16; }
    p = pk_zahl(z, 0, (uint32_t)inst_info.nfiles, sizeof z); p = pk_text(z, p, " Dateien, ", sizeof z);
    { uint32_t roh = 0; for (int q = 0; q < inst_info.nfiles; q++) roh += inst_info.datei_len[q]; p = pk_zahl(z, p, (roh + 1023) / 1024, sizeof z); }
    p = pk_text(z, p, " KB, Programme: ", sizeof z);
    p = pk_zahl(z, p, (uint32_t)m->nprog, sizeof z);
    wg_text(x + 20, ty, z, 0); ty += 16;
    if (m->nend > 0) {
        p = pk_text(z, 0, "Endungen:   ", sizeof z);
        for (int i = 0; i < m->nend; i++) { char e[8]; pkg_kopie(e, 8, m->end_ext[i], 7); for (int q = 0; e[q]; q++) e[q] = pkg_gross(e[q]); p = pk_text(z, p, e, sizeof z); p = pk_text(z, p, " ", sizeof z); }
        kuerzen(k, sizeof k, z, bw); wg_text(x + 20, ty, k, 0); ty += 16;
    }
    p = pk_text(z, 0, "Rechte:     ", sizeof z); p = pk_text(z, p, m->rechte[0] ? m->rechte : "keine", sizeof z);
    kuerzen(k, sizeof k, z, bw); wg_text(x + 20, ty, k, 0); ty += 16;
    if (m->laufzeit) { p = pk_text(z, 0, "Laufzeit:   ", sizeof z); p = pk_text(z, p, m->laufzeit == 1 ? "Linux (x86-64, statisch gelinkt)" : "Windows (x64, Windows-Schicht)", sizeof z); wg_text(x + 20, ty, z, 0); ty += 16; }

    ty = (int)y + 24 + gr_h + 8;
    {
        char basis[VFS_MAX_PATH]; basis_prog(inst_bereich, inst_user, basis, sizeof basis);
        p = pk_text(z, 0, "Ziel:  ", sizeof z); p = pk_text(z, p, basis, sizeof z); p = pk_text(z, p, "\\", sizeof z); p = pk_text(z, p, m->name, sizeof z);
        kuerzen(k, sizeof k, z, bw); wg_text(x + 8, ty, k, 0); ty += 16;
        if (m->daten) {
            basis_daten(inst_bereich, inst_user, basis, sizeof basis);
            p = pk_text(z, 0, "Daten: ", sizeof z); p = pk_text(z, p, basis, sizeof z); p = pk_text(z, p, "\\", sizeof z); p = pk_text(z, p, m->name, sizeof z);
            kuerzen(k, sizeof k, z, bw); wg_text(x + 8, ty, k, 0); ty += 16;
        }
    }
    if (inst_stufe == ST_VORSCHAU) {
        inst_bereich_y = ty - (int)y;
        wg_punkt(x + 8, ty, INST_TXT_ALLE, inst_bereich == PAKET_BEREICH_ALLE, 1); ty += 18;
        wg_punkt(x + 8, ty, INST_TXT_BEN, inst_bereich == PAKET_BEREICH_BENUTZER, inst_user[0] != 0); ty += 20;
    }
    if (inst_stufe == ST_VORSCHAU) {
        if (inst_update) {
            p = pk_text(z, 0, "Bereits installiert (Version ", sizeof z); p = pk_text(z, p, inst_alt_version[0] ? inst_alt_version : "?", sizeof z); p = pk_text(z, p, ").", sizeof z);
            wg_text(x + 8, ty, z, 0); ty += 16;
            wg_text(x + 8, ty, inst_vergleich > 0 ? "Neuere Version: Programmdateien werden ersetzt, Daten bleiben."
                             : inst_vergleich < 0 ? "Aeltere Version: ersetzt die installierte, Daten bleiben."
                             : "Programmdateien werden ersetzt, Daten bleiben.", 0); ty += 16;
        }
        inst_desk_y = ty - (int)y;
        wg_haekchen(x + 8, ty, INST_DESK_TEXT, inst_desktop, 1); ty += 18;
        wg_text(x + 8, ty, "Das System erzwingt Rechte nur bei Dateien (ausser", 1); ty += 16;
        wg_text(x + 8, ty, "den eigenen Ordnern), Netzwerk, Mikrofon, Kamera.", 1); ty += 18;
        inst_details_y = ty - (int)y;
        wg_knopf(x + 8, ty, 96, WG_KNOPF_H, inst_details ? "Details <<" : "Details >>", 0, 1); ty += WG_KNOPF_H + 4;
        if (inst_details) {
            char hx[65], h1[48], h2[40];
            pkg_hex(inst_info.sha256, 32, hx);
            if (inst_info.version >= 2) {
                p = pk_text(h1, 0, "SHA-256: ", sizeof h1); pkg_kopie(h1 + p, 33, hx, 32);
                wg_text(x + 8, ty, h1, 1); ty += 16;
                wg_text(x + 8, ty, "         ", 1); pkg_kopie(h2, sizeof h2, hx + 32, 32); wg_text(x + 8 + 9 * 8, ty, h2, 1); ty += 16;
                wg_text(x + 8, ty, "Steht im Paket selbst: schuetzt vor Lesefehlern,", 1); ty += 16;
                wg_text(x + 8, ty, "nicht vor Absicht. Vergleichbar mit der Herstellerangabe.", 1); ty += 16;
            } else {
                wg_text(x + 8, ty, "Altes Paketformat (nur CRC32, keine SHA-256).", 1); ty += 16;
            }
            { int nk = 0; for (int q = 0; q < inst_info.nfiles; q++) if (inst_info.datei_komp[q]) nk++;
              p = pk_zahl(z, 0, (uint32_t)nk, sizeof z); p = pk_text(z, p, " von ", sizeof z); p = pk_zahl(z, p, (uint32_t)inst_info.nfiles, sizeof z); p = pk_text(z, p, " Dateien gepackt (LZSS).", sizeof z);
              wg_text(x + 8, ty, z, 1); ty += 16; }
        }
        wg_knopf(x + 16, y + btn_y, 120, WG_KNOPF_H, inst_platz_knapp ? "Zu wenig Platz" : (inst_update ? (inst_vergleich > 0 ? "Aktualisieren" : inst_vergleich < 0 ? "Ersetzen" : "Neu installieren") : "Installieren"), 0, !inst_platz_knapp);
        wg_knopf(x + 148, y + btn_y, 100, WG_KNOPF_H, "Abbrechen", 0, 1);
    } else {
        wg_text(x + 8, ty, "Fertig. Das Programm steht jetzt in der Programmliste.", 0);
        wg_knopf(x + 16, y + btn_y, 100, WG_KNOPF_H, "Starten", 0, 1);
        wg_knopf(x + 128, y + btn_y, 100, WG_KNOPF_H, "Schliessen", 0, 1);
    }
}

/* Dateien des Pakets in den Zielordner schreiben. Rueckgabe 0 oder -1 (inst_fehler gesetzt). */
static int inst_schreiben(void) {
    const pkg_manifest* m = &inst_info.m;
    char ziel[VFS_MAX_PATH], pf[VFS_MAX_PATH], rel[PKG_MAX_PFAD + 1], basis[VFS_MAX_PATH];
    basis_prog(inst_bereich, inst_user, basis, sizeof basis);
    basis_sicher(basis, inst_bereich, inst_user);
    pk_pfad(ziel, sizeof ziel, basis, m->name, 0);
    if (vfs_exists(ziel)) {
        if (vfs_loeschen_baum(ziel) != 0) { pk_text(inst_fehler, 0, "Alte Version laesst sich nicht entfernen.", sizeof inst_fehler); return -1; }
    }
    if (vfs_mkdir(ziel) != 0) { pk_text(inst_fehler, 0, "Zielordner laesst sich nicht anlegen (Schreibschutz?).", sizeof inst_fehler); return -1; }
    for (int i = 0; i < inst_info.nfiles; i++) {
        pkg_kopie(rel, sizeof rel, (const char*)inst_buf + inst_info.datei_pfad_off[i], inst_info.datei_pfad_len[i]);
        /* Unterordner anlegen */
        for (int q = 0; rel[q]; q++) {
            if (rel[q] == '\\') {
                char teil[PKG_MAX_PFAD + 1]; pkg_kopie(teil, sizeof teil, rel, q);
                pk_pfad(pf, sizeof pf, ziel, teil, 0);
                ordner_sicher(pf);
            }
        }
        pk_pfad(pf, sizeof pf, ziel, rel, 0);
        if (vfs_create(pf) != 0) { pk_text(inst_fehler, 0, "Datei laesst sich nicht anlegen: ", sizeof inst_fehler); pk_text(inst_fehler, pkg_slen(inst_fehler), rel, sizeof inst_fehler); return -1; }
        int fd = vfs_open(pf);
        if (fd < 0) { pk_text(inst_fehler, 0, "Datei laesst sich nicht oeffnen: ", sizeof inst_fehler); pk_text(inst_fehler, pkg_slen(inst_fehler), rel, sizeof inst_fehler); return -1; }
        uint32_t off = 0, len = inst_info.datei_len[i];
        const uint8_t* quelle = inst_buf + inst_info.datei_off[i];
        uint8_t* entpackt = 0;
        if (inst_info.datei_komp[i]) {
            entpackt = (uint8_t*)kmalloc(len ? len : 1);
            if (!entpackt) { vfs_close(fd); pk_text(inst_fehler, 0, "Nicht genug Speicher zum Entpacken: ", sizeof inst_fehler); pk_text(inst_fehler, pkg_slen(inst_fehler), rel, sizeof inst_fehler); return -1; }
            if (pkg_lz_entpacken(quelle, inst_info.datei_komp[i], entpackt, len) != 0) {
                kfree(entpackt); vfs_close(fd);
                pk_text(inst_fehler, 0, "Entpacken fehlgeschlagen: ", sizeof inst_fehler); pk_text(inst_fehler, pkg_slen(inst_fehler), rel, sizeof inst_fehler); return -1;
            }
            quelle = entpackt;
        }
        while (off < len) {
            uint32_t c = len - off; if (c > 16384) c = 16384;
            int r = vfs_write(fd, quelle + off, c);
            if (r <= 0 || (uint32_t)r != c) { if (entpackt) kfree(entpackt); vfs_close(fd); pk_text(inst_fehler, 0, "Schreiben fehlgeschlagen (Platz? Schreibschutz?).", sizeof inst_fehler); return -1; }
            off += c;
        }
        if (entpackt) kfree(entpackt);
        vfs_close(fd);
    }
    /* PROGRAMM.INF = Beschreibung (zuletzt, so zaehlt nur ein vollstaendig installiertes Paket) */
    pk_pfad(pf, sizeof pf, ziel, "PROGRAMM.INF", 0);
    vfs_create(pf);
    int fd = vfs_open(pf);
    if (fd < 0 || vfs_write(fd, inst_buf + inst_info.manifest_off, inst_info.manifest_len) != (int)inst_info.manifest_len) {
        if (fd >= 0) vfs_close(fd);
        pk_text(inst_fehler, 0, "Beschreibung laesst sich nicht speichern.", sizeof inst_fehler); return -1;
    }
    vfs_close(fd);
    if (m->daten) {
        char db[VFS_MAX_PATH]; basis_daten(inst_bereich, inst_user, db, sizeof db);
        basis_sicher(db, inst_bereich, inst_user);
        pk_pfad(pf, sizeof pf, db, m->name, 0);
        ordner_sicher(pf);
        if (m->laufzeit == 1 && !m->gemeinsam) { pk_pfad(pf, sizeof pf, db, m->name, "ROOT"); ordner_sicher(pf); }   /* Wurzelverzeichnis des Linux-Programms */
    }
    return 0;
}

static void inst_event(int id, int type, int p1, int p2) {
    if (type == WM_EVENT_CLOSE) { inst_schliessen(); return; }
    if (type == WM_EVENT_KEY && p1 == 27) { inst_schliessen(); return; }
    if (type != WM_EVENT_CLICK) return;
    int32_t ox, oy; wm_client_offset(id, &ox, &oy);
    int32_t rx = p1 - ox, ry = p2 - oy;
    int32_t cx, cy; uint32_t cw, ch; wm_get_client_rect(id, &cx, &cy, &cw, &ch);
    int by = (int)ch - 12 - WG_KNOPF_H;
    if (inst_stufe == ST_FEHLER) {
        if (wg_knopf_getroffen((int32_t)(cw - 100) / 2, by, 100, WG_KNOPF_H, rx, ry)) inst_schliessen();
        return;
    }
    if (inst_stufe == ST_VORSCHAU) {
        if (wg_haekchen_getroffen(8, inst_desk_y, INST_DESK_TEXT, rx, ry)) { inst_desktop = !inst_desktop; wm_mark_dirty(); return; }
        if (wg_punkt_getroffen(8, inst_bereich_y, INST_TXT_ALLE, rx, ry) && inst_bereich != PAKET_BEREICH_ALLE) { inst_bereich = PAKET_BEREICH_ALLE; inst_bereich_pruefen(); wm_mark_dirty(); return; }
        if (inst_user[0] && wg_punkt_getroffen(8, inst_bereich_y + 18, INST_TXT_BEN, rx, ry) && inst_bereich != PAKET_BEREICH_BENUTZER) { inst_bereich = PAKET_BEREICH_BENUTZER; inst_bereich_pruefen(); wm_mark_dirty(); return; }
        if (wg_knopf_getroffen(8, inst_details_y, 96, WG_KNOPF_H, rx, ry)) { inst_details = !inst_details; wm_mark_dirty(); return; }
        if (wg_knopf_getroffen(16, by, 120, WG_KNOPF_H, rx, ry) && !inst_platz_knapp) {
            wm_warten_beginn(); int inst_r = inst_schreiben(); wm_warten_ende();
            if (inst_r == 0) {
                inst_stufe = ST_FERTIG; programm_software_aktualisieren();
                if (inst_desktop) {
                    char pf[VFS_MAX_PATH], basis[VFS_MAX_PATH]; basis_prog(inst_bereich, inst_user, basis, sizeof basis);
                    pk_pfad(pf, sizeof pf, basis, inst_info.m.name, inst_info.m.prog_datei[0]);
                    if (!desktop_hat_pfad(pf)) desktop_verknuepfung_hinzufuegen_elf(pf, inst_info.m.prog_titel[0][0] ? inst_info.m.prog_titel[0] : inst_info.m.name);
                }
            }
            else {
                char ziel[VFS_MAX_PATH], basis[VFS_MAX_PATH]; basis_prog(inst_bereich, inst_user, basis, sizeof basis); pk_pfad(ziel, sizeof ziel, basis, inst_info.m.name, 0);
                vfs_loeschen_baum(ziel);                 /* halb installiert gilt nicht */
                inst_stufe = ST_FEHLER;
            }
            wm_mark_dirty();
        } else if (wg_knopf_getroffen(148, by, 100, WG_KNOPF_H, rx, ry)) inst_schliessen();
        return;
    }
    /* ST_FERTIG */
    if (wg_knopf_getroffen(16, by, 100, WG_KNOPF_H, rx, ry)) {
        char pf[VFS_MAX_PATH], basis[VFS_MAX_PATH]; basis_prog(inst_bereich, inst_user, basis, sizeof basis);
        pk_pfad(pf, sizeof pf, basis, inst_info.m.name, inst_info.m.prog_datei[0]);
        int r = programm_run_elf(pf);
        if (r < 0) programm_hinweis_open("Installation", "Das Programm liess sich nicht starten.", elf_fehlertext(r), "");
        inst_schliessen();
    } else if (wg_knopf_getroffen(128, by, 100, WG_KNOPF_H, rx, ry)) inst_schliessen();
}

void paket_dialog_oeffnen(const char* pfad) {
    if (inst_win >= 0) { wm_focus_window(inst_win); return; }
    inst_freigeben();
    inst_stufe = ST_FEHLER; inst_update = 0; inst_platz_knapp = 0; inst_alt_version[0] = 0; inst_vergleich = 0; inst_desktop = 0; inst_details = 0; inst_bereich = PAKET_BEREICH_ALLE; pk_benutzer(inst_user, sizeof inst_user);
    pkg_kopie(inst_pfad_pkg, sizeof inst_pfad_pkg, pfad, VFS_MAX_PATH - 1);
    struct vfs_dirent st;
    if (vfs_stat(pfad, &st) != 0) { pk_text(inst_fehler, 0, "Paketdatei nicht gefunden.", sizeof inst_fehler); goto fenster; }
    if (st.size > 32u * 1024u * 1024u) { pk_text(inst_fehler, 0, "Paket ist groesser als 32 MB - zu gross.", sizeof inst_fehler); goto fenster; }
    inst_buf = (uint8_t*)kmalloc(st.size ? st.size : 1);
    if (!inst_buf) { pk_text(inst_fehler, 0, "Nicht genug Speicher, um das Paket zu lesen.", sizeof inst_fehler); goto fenster; }
    {
        int n = datei_lesen(pfad, inst_buf, (int)st.size);
        if (n != (int)st.size) { pk_text(inst_fehler, 0, "Paketdatei laesst sich nicht vollstaendig lesen.", sizeof inst_fehler); inst_freigeben(); goto fenster; }
        inst_len = (uint32_t)n;
    }
    {
        int r = pkg_lesen(inst_buf, inst_len, &inst_info);
        if (r != PKG_OK) { pk_text(inst_fehler, 0, pkg_fehlertext(r), sizeof inst_fehler); inst_freigeben(); goto fenster; }
    }
    inst_bereich_pruefen();
    inst_stufe = ST_VORSCHAU;
fenster:
    inst_win = wm_create_window("Programm installieren", 130, 50, INST_W, INST_H, 0);
    if (inst_win >= 0) {
        wm_set_paint_callback(inst_win, inst_paint);
        wm_set_event_callback(inst_win, inst_event);
    } else inst_freigeben();
}

/* ───────── Entfernen ───────── */
#define ENT_W 400
#define ENT_H 190
static int ent_win = -1, ent_daten = 0, ent_bereich = 0;
static char ent_name[32], ent_user[40];

static void ent_paint(int id, uint32_t x, uint32_t y, uint32_t w, uint32_t h) {
    (void)id;
    fb_fill_rect(x, y, w, h, WG_HINTERGRUND);
    char z[128], k[64];
    int p = pk_text(z, 0, "\"", sizeof z); p = pk_text(z, p, ent_name, sizeof z); p = pk_text(z, p, "\" entfernen?", sizeof z);
    wg_text(x + 8, y + 8, z, 0);
    { char basis[VFS_MAX_PATH]; basis_prog(ent_bereich, ent_user, basis, sizeof basis);
    p = pk_text(z, 0, "Programmdateien: ", sizeof z); p = pk_text(z, p, basis, sizeof z); p = pk_text(z, p, "\\", sizeof z); p = pk_text(z, p, ent_name, sizeof z);
    kuerzen(k, sizeof k, z, 48); wg_text(x + 8, y + 32, k, 0);
    basis_daten(ent_bereich, ent_user, basis, sizeof basis); }
    p = pk_text(z, 0, "Eigene Daten:    ", sizeof z); { char basis[VFS_MAX_PATH]; basis_daten(ent_bereich, ent_user, basis, sizeof basis); p = pk_text(z, p, basis, sizeof z); } p = pk_text(z, p, "\\", sizeof z); p = pk_text(z, p, ent_name, sizeof z);
    kuerzen(k, sizeof k, z, 48); wg_text(x + 8, y + 48, k, 0);
    wg_haekchen(x + 8, y + 78, "Auch die Daten dieses Programms loeschen", ent_daten, 1);
    wg_text(x + 8, y + 104, ent_daten ? "Die Daten gehen dabei verloren." : "Die Daten bleiben erhalten.", 1);
    wg_knopf(x + 16, y + h - 12 - WG_KNOPF_H, 110, WG_KNOPF_H, "Entfernen", 0, 1);
    wg_knopf(x + 138, y + h - 12 - WG_KNOPF_H, 100, WG_KNOPF_H, "Abbrechen", 0, 1);
}

static void ent_event(int id, int type, int p1, int p2) {
    if (type == WM_EVENT_CLOSE || (type == WM_EVENT_KEY && p1 == 27)) { wm_destroy_window(id); ent_win = -1; return; }
    if (type != WM_EVENT_CLICK) return;
    int32_t ox, oy; wm_client_offset(id, &ox, &oy);
    int32_t rx = p1 - ox, ry = p2 - oy;
    int32_t cx, cy; uint32_t cw, ch; wm_get_client_rect(id, &cx, &cy, &cw, &ch);
    int by = (int)ch - 12 - WG_KNOPF_H;
    if (wg_haekchen_getroffen(8, 78, "Auch die Daten dieses Programms loeschen", rx, ry)) { ent_daten = !ent_daten; wm_mark_dirty(); return; }
    if (wg_knopf_getroffen(16, by, 110, WG_KNOPF_H, rx, ry)) {
        char pf[VFS_MAX_PATH], basis[VFS_MAX_PATH];
        basis_prog(ent_bereich, ent_user, basis, sizeof basis);
        pk_pfad(pf, sizeof pf, basis, ent_name, 0);
        int r = vfs_loeschen_baum(pf);
        int r2 = 0;
        if (ent_daten) { basis_daten(ent_bereich, ent_user, basis, sizeof basis); pk_pfad(pf, sizeof pf, basis, ent_name, 0); if (vfs_exists(pf)) r2 = vfs_loeschen_baum(pf); }
        wm_destroy_window(id); ent_win = -1;
        desktop_aufraeumen(ent_name, ent_bereich, ent_user);
        programm_software_aktualisieren();
        if (r != 0 || r2 != 0) programm_hinweis_open("Programm entfernen", "Nicht alles liess sich loeschen.", "Reste liegen noch im Ordner.", "");
        return;
    }
    if (wg_knopf_getroffen(138, by, 100, WG_KNOPF_H, rx, ry)) { wm_destroy_window(id); ent_win = -1; }
}

void paket_entfernen_dialog(const char* paketname) { paket_entfernen_dialog_b(paketname, PAKET_BEREICH_ALLE); }

void paket_entfernen_dialog_b(const char* paketname, int bereich) {
    if (ent_win >= 0) { wm_focus_window(ent_win); return; }
    pkg_kopie(ent_name, sizeof ent_name, paketname, 31);
    ent_bereich = bereich;
    if (!pk_benutzer(ent_user, sizeof ent_user)) ent_bereich = PAKET_BEREICH_ALLE;
    ent_daten = 0;
    ent_win = wm_create_window("Programm entfernen", 170, 90, ENT_W, ENT_H, 0);
    if (ent_win >= 0) { wm_set_paint_callback(ent_win, ent_paint); wm_set_event_callback(ent_win, ent_event); }
}

int paket_selbsttest(void) {
    const uint8_t t[3] = { '1', '2', '3' };
    return pkg_crc32(t, 3) == 0x884863D2u ? 0 : 1;
}
