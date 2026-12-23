/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
/* Win95OS - TEMP-Ordner, siehe tempordner.h */
#include "tempordner.h"
#include "vfs.h"
#include "string.h"

/* Vergleich ohne Gross/Klein; '/' gilt wie '\\' (Programmpfade kommen auch als "/Programme/X.ELF") */
static char t_klein(char c) { if (c == '/') return '\\'; return (c >= 'A' && c <= 'Z') ? (char)(c + 32) : c; }
static int t_beginnt(const char* s, const char* v, int* n) {
    int i = 0;
    for (; v[i]; i++) if (t_klein(s[i]) != t_klein(v[i])) return 0;
    *n = i;
    return 1;
}
static void t_an(char* d, const char* s, int max) {
    int l = (int)strlen(d);
    for (int i = 0; s[i] && l < max - 1; i++) d[l++] = s[i];
    d[l] = 0;
}
static void t_anlegen(const char* p) { if (!vfs_exists(p)) vfs_mkdir(p); }

void temp_ordner_benutzer(const char* benutzer, char* out, int max) {
    out[0] = 0;
    t_an(out, "C:\\BENUTZER\\", max);
    t_an(out, benutzer, max);
    t_an(out, "\\" TEMP_BENUTZER, max);
}

void temp_ordner_fuer(const char* programmpfad, char* out, int max) {
    int n = 0;
    const char* p = programmpfad ? programmpfad : "";
    /* "C:\BENUTZER\<Name>\..." oder "\BENUTZER\<Name>\..." -> TEMP(B) dieses Benutzers */
    if (t_beginnt(p, "C:\\BENUTZER\\", &n) || t_beginnt(p, "\\BENUTZER\\", &n)) {
        char name[64]; int k = 0;
        while (p[n] && p[n] != '\\' && p[n] != '/' && k < 63) name[k++] = p[n++];
        name[k] = 0;
        if (k && (p[n] == '\\' || p[n] == '/')) {
            char basis[96]; basis[0] = 0;
            t_an(basis, "C:\\BENUTZER\\", sizeof basis); t_an(basis, name, sizeof basis);
            if (vfs_exists(basis)) {
                temp_ordner_benutzer(name, out, max);
                t_anlegen(out);
                return;
            }
        }
    }
    out[0] = 0;
    t_an(out, TEMP_ALLGEMEIN, max);
    t_anlegen(out);
}

void temp_ordner_sicherstellen(void) { t_anlegen(TEMP_ALLGEMEIN); }

static void zaehlen_rek(const char* ordner, uint32_t* dateien, uint64_t* bytes, int tiefe) {
    if (tiefe > 16) return;
    int dh = vfs_opendir(ordner);
    if (dh < 0) return;
    struct vfs_dirent e;
    char unter[VFS_MAX_PATH];
    while (vfs_readdir(dh, &e) == 0) {
        if (e.name[0] == '.' && (!e.name[1] || (e.name[1] == '.' && !e.name[2]))) continue;
        if (e.attributes & VFS_ATTR_DIRECTORY) {
            unter[0] = 0; t_an(unter, ordner, sizeof unter); t_an(unter, "\\", sizeof unter); t_an(unter, e.name, sizeof unter);
            zaehlen_rek(unter, dateien, bytes, tiefe + 1);
        } else {
            (*dateien)++;
            *bytes += e.groesse;
        }
    }
    vfs_closedir(dh);
}

int temp_zaehlen(const char* ordner, uint32_t* dateien, uint64_t* bytes) {
    *dateien = 0; *bytes = 0;
    int dh = vfs_opendir(ordner);
    if (dh < 0) return -1;
    vfs_closedir(dh);
    zaehlen_rek(ordner, dateien, bytes, 0);
    return 0;
}

/* Eintraege erst sammeln, dann loeschen (nicht waehrend vfs_readdir); bis nichts mehr geht */
int temp_leeren(const char* ordner, uint32_t* geloescht) {
    static char namen[64][VFS_MAX_NAME];
    int fehler = 0;
    *geloescht = 0;
    for (int runde = 0; runde < 1000; runde++) {
        int dh = vfs_opendir(ordner);
        if (dh < 0) return fehler;
        int n = 0, uebersprungen = 0;
        struct vfs_dirent e;
        while (n < 64 && vfs_readdir(dh, &e) == 0) {
            if (e.name[0] == '.' && (!e.name[1] || (e.name[1] == '.' && !e.name[2]))) continue;
            if (uebersprungen < fehler) { uebersprungen++; continue; }   /* schon gescheiterte nicht nochmal */
            memcpy(namen[n], e.name, VFS_MAX_NAME);
            namen[n][VFS_MAX_NAME - 1] = 0;
            n++;
        }
        vfs_closedir(dh);
        if (n == 0) break;
        for (int i = 0; i < n; i++) {
            char p[VFS_MAX_PATH]; p[0] = 0;
            t_an(p, ordner, sizeof p); t_an(p, "\\", sizeof p); t_an(p, namen[i], sizeof p);
            if (vfs_loeschen_baum(p) == 0) (*geloescht)++;
            else fehler++;
        }
    }
    return fehler;
}
