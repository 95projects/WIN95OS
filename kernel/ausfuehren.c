/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
/* Win95OS - Ausfuehren: Eingabe deuten und starten (siehe ausfuehren.h) */
#include "ausfuehren.h"
#include "vfs.h"
#include "string.h"
#include "elf.h"
#include "explorer.h"
#include "programme.h"
#include "paket.h"
#include "konten.h"
#include "profil.h"
#include "wm.h"

extern const char* w_cmd_roh;
extern int wm_eingebaut_starten(const char* name);
extern void programm_ausfuehren_open(void);

/* ── kleine Helfer ── */
static char az_klein(char c) { return (c >= 'A' && c <= 'Z') ? (char)(c + 32) : c; }
static int az_gleich(const char* a, const char* b) {
    for (; *a && *b; a++, b++) if (az_klein(*a) != az_klein(*b)) return 0;
    return *a == *b;
}
static int az_beginnt(const char* s, const char* v) {
    for (; *v; s++, v++) if (az_klein(*s) != az_klein(*v)) return 0;
    return 1;
}
static int az_endet(const char* s, const char* e) {
    int ls = (int)strlen(s), le = (int)strlen(e);
    return ls >= le && az_gleich(s + ls - le, e);
}
static void az_kopie(char* d, const char* s, int max) {
    int i = 0; for (; s[i] && i < max - 1; i++) d[i] = s[i]; d[i] = 0;
}
static void az_an(char* d, const char* s, int max) {
    int l = (int)strlen(d); for (int i = 0; s[i] && l < max - 1; i++) d[l++] = s[i]; d[l] = 0;
}
static int hat_endung(const char* n) {
    const char* letzter = n;
    for (const char* p = n; *p; p++) if (*p == '\\' || *p == '/') letzter = p + 1;
    for (const char* p = letzter; *p; p++) if (*p == '.') return 1;
    return 0;
}
static int ist_ordner(const char* p) {
    int d = vfs_opendir(p);
    if (d < 0) return 0;
    vfs_closedir(d);
    return 1;
}
static int existiert(const char* p) { return vfs_exists(p) || ist_ordner(p); }
static const char* dateiname(const char* p) {
    const char* l = p;
    for (const char* q = p; *q; q++) if (*q == '\\' || *q == '/') l = q + 1;
    return l;
}
/* Programm? .ELF/.EXE oder (ohne Endung) eine ELF-Datei, z.B. ein Linux-Programm */
static int ist_programm(const char* p) {
    if (az_endet(p, ".ELF") || az_endet(p, ".EXE")) return 1;
    if (hat_endung(p)) return 0;
    int fd = vfs_open(p);
    if (fd < 0) return 0;
    uint8_t m[4] = { 0 };
    int n = vfs_read(fd, m, 4);
    vfs_close(fd);
    return n == 4 && m[0] == 0x7F && m[1] == 'E' && m[2] == 'L' && m[3] == 'F';
}

/* ── starten/oeffnen ── */
static int oeffnen(const char* pfad, const char* args, int* art) {
    if (ist_ordner(pfad)) { explorer_open_bei(pfad); *art = 2; return 0; }
    if (ist_programm(pfad)) {
        int r;
        *art = 1;
        if (az_endet(pfad, ".EXE")) {
            w_cmd_roh = (args && args[0]) ? args : 0;
            r = programm_run_elf(pfad);
            w_cmd_roh = 0;
        } else if (args && args[0]) {
            r = elf_load_and_run_arg(pfad, pfad, args);
        } else {
            r = programm_run_elf(pfad);
        }
        return r;
    }
    explorer_datei_oeffnen(pfad, dateiname(pfad));   /* Dokument: dieselbe Zuordnung wie ein Doppelklick */
    *art = 2;
    return 0;
}

/* pfad (ohne Endung) mit .ELF / .EXE probieren; 1 = gefunden, Ergebnis in out */
static int mit_endungen(const char* basis, char* out, int max) {
    static const char* const end[] = { "", ".ELF", ".EXE" };
    for (int i = 0; i < 3; i++) {
        if (i && hat_endung(basis)) break;
        az_kopie(out, basis, max); az_an(out, end[i], max);
        if (existiert(out)) return 1;
    }
    return 0;
}
/* ordner + name (+ Endungen) */
static int in_ordner(const char* ordner, const char* name, char* out, int max) {
    char b[VFS_MAX_PATH];
    az_kopie(b, ordner, sizeof b);
    int l = (int)strlen(b);
    if (l && b[l - 1] != '\\') az_an(b, "\\", sizeof b);
    az_an(b, name, sizeof b);
    return mit_endungen(b, out, max);
}

/* ── ueberall suchen: alle Laufwerke rekursiv ── */
#define SUCH_TIEFE   10
#define SUCH_BUDGET  60000   /* hoechstens so viele Eintraege lesen, dann aufhoeren */
static int such_gelesen;
static const char* such_name;
static char such_prog[VFS_MAX_PATH];   /* bester Treffer: Programm */
static char such_dok[VFS_MAX_PATH];    /* sonst: Dokument/Ordner gleichen Namens */

static int passt_programm(const char* n) {
    if (az_gleich(n, such_name)) return az_endet(n, ".ELF") || az_endet(n, ".EXE") || !hat_endung(n);
    if (hat_endung(such_name)) return 0;
    int ls = (int)strlen(such_name);
    return az_beginnt(n, such_name) && (az_gleich(n + ls, ".ELF") || az_gleich(n + ls, ".EXE"));
}
static void durchsuchen(const char* ordner, int tiefe) {
    if (tiefe > SUCH_TIEFE || such_prog[0] || such_gelesen > SUCH_BUDGET) return;
    int dh = vfs_opendir(ordner);
    if (dh < 0) return;
    struct vfs_dirent e;
    char unter[VFS_MAX_PATH];
    while (!such_prog[0] && such_gelesen <= SUCH_BUDGET && vfs_readdir(dh, &e) == 0) {
        such_gelesen++;
        if (e.name[0] == '.' && (e.name[1] == 0 || (e.name[1] == '.' && e.name[2] == 0))) continue;
        az_kopie(unter, ordner, sizeof unter);
        int l = (int)strlen(unter);
        if (l && unter[l - 1] != '\\') az_an(unter, "\\", sizeof unter);
        az_an(unter, e.name, sizeof unter);
        int ordner_eintrag = (e.attributes & VFS_ATTR_DIRECTORY) != 0;
        if (!ordner_eintrag && passt_programm(e.name)) {
            if (!hat_endung(e.name) && !ist_programm(unter)) { if (!such_dok[0]) az_kopie(such_dok, unter, sizeof such_dok); }
            else { az_kopie(such_prog, unter, sizeof such_prog); break; }
        } else if (!such_dok[0] && az_gleich(e.name, such_name)) {
            az_kopie(such_dok, unter, sizeof such_dok);
        }
        if (ordner_eintrag && !az_gleich(e.name, "PAPIERKORB")) durchsuchen(unter, tiefe + 1);
    }
    vfs_closedir(dh);
}
static int ueberall(const char* name, char* out, int max) {
    such_name = name; such_prog[0] = 0; such_dok[0] = 0; such_gelesen = 0;
    durchsuchen("C:\\", 0);
    for (char b = 'A'; b <= 'Z' && !such_prog[0]; b++) {
        if (b == 'C' || !vfs_laufwerk_gemountet(b)) continue;
        char w[4] = { b, ':', '\\', 0 };
        durchsuchen(w, 0);
    }
    if (such_prog[0]) { az_kopie(out, such_prog, max); return 1; }
    if (such_dok[0]) { az_kopie(out, such_dok, max); return 1; }
    return 0;
}

/* Eingabe in Name und Argumente teilen; "C:\Mit Leerzeichen\x.exe" -a in Anfuehrungszeichen */
static void teilen(const char* e, char* name, int nmax, char* args, int amax) {
    while (*e == ' ') e++;
    int n = 0;
    if (*e == '"') {
        e++;
        while (*e && *e != '"' && n < nmax - 1) name[n++] = *e++;
        if (*e == '"') e++;
    } else {
        while (*e && *e != ' ' && n < nmax - 1) name[n++] = *e++;
    }
    name[n] = 0;
    while (*e == ' ') e++;
    az_kopie(args, e, amax);
    int l = (int)strlen(args);
    while (l > 0 && args[l - 1] == ' ') args[--l] = 0;
}

int ausfuehren_befehl(const char* eingabe, const char* akt_ordner, int* art, char* gefunden, int gmax) {
    static char name[VFS_MAX_PATH], args[300], pfad[VFS_MAX_PATH];
    int art_dummy; if (!art) art = &art_dummy;
    *art = 0;
    if (gefunden && gmax) gefunden[0] = 0;
    if (!eingabe) return AUSF_LEER;
    teilen(eingabe, name, sizeof name, args, sizeof args);
    if (!name[0]) return AUSF_LEER;

    /* 1. Internetadresse */
    if (az_beginnt(name, "http://") || az_beginnt(name, "https://") || az_beginnt(name, "www.")) {
        if (az_beginnt(name, "www.")) { az_kopie(pfad, "https://", sizeof pfad); az_an(pfad, name, sizeof pfad); }
        else az_kopie(pfad, name, sizeof pfad);
        programm_browser_open_pfad(pfad);
        *art = 2;
        return 0;
    }

    /* 2. Pfad */
    int ist_pfad = 0;
    for (const char* p = name; *p; p++) if (*p == '\\' || *p == '/' || *p == ':') ist_pfad = 1;
    if (ist_pfad) {
        for (char* p = name; *p; p++) if (*p == '/') *p = '\\';
        int absolut = (name[0] && name[1] == ':') || name[0] == '\\';
        int ok = absolut ? mit_endungen(name, pfad, sizeof pfad)
                         : (akt_ordner && akt_ordner[0] ? in_ordner(akt_ordner, name, pfad, sizeof pfad) : in_ordner("C:\\", name, pfad, sizeof pfad));
        if (!ok) return AUSF_NICHT_GEFUNDEN;
        if (gefunden) az_kopie(gefunden, pfad, gmax);
        return oeffnen(pfad, args, art);
    }

    /* 3. eingebaute Programme */
    if (az_gleich(name, "control") || az_gleich(name, "Systemsteuerung") || az_gleich(name, "control.exe")) {
        programm_systemsteuerung_open(); *art = 2; return 0;
    }
    if (wm_eingebaut_starten(name)) { *art = 2; return 0; }

    /* 4. bekannte Orte */
    int ok = 0;
    if (akt_ordner && akt_ordner[0]) ok = in_ordner(akt_ordner, name, pfad, sizeof pfad);
    if (!ok) ok = in_ordner("C:\\", name, pfad, sizeof pfad);
    if (!ok && paket_name_start(name, pfad, sizeof pfad)) ok = 1;
    if (!ok) ok = in_ordner("C:\\Programme", name, pfad, sizeof pfad);
    if (!ok) {
        const char* wer = konten_aktueller_benutzer();
        if (wer && wer[0]) {
            char pf[VFS_MAX_PATH];
            profil_ordner_pfad(wer, pf, sizeof pf);
            int l = (int)strlen(pf);
            if (l && pf[l - 1] != '\\') az_an(pf, "\\", sizeof pf);
            az_an(pf, "Programme(Be)", sizeof pf);
            ok = in_ordner(pf, name, pfad, sizeof pfad);
        }
    }
    /* 5. ueberall */
    if (!ok) ok = ueberall(name, pfad, sizeof pfad);
    if (!ok) return AUSF_NICHT_GEFUNDEN;
    if (gefunden) az_kopie(gefunden, pfad, gmax);
    return oeffnen(pfad, args, art);
}

/* ── Datei aus einem eigenen Programm mit der Doppelklick-Zuordnung oeffnen (SYS_DATEI_OEFFNEN) ──
   Der Systemaufruf merkt sich den Pfad nur; geoeffnet wird in der Hauptschleife, wie bei Win+R. */
#define AUSF_DATEI_PLAETZE 4
static char ausf_datei[AUSF_DATEI_PLAETZE][VFS_MAX_PATH];
static volatile unsigned ausf_datei_kopf, ausf_datei_schwanz;
int ausfuehren_datei_anfordern(const char* pfad) {
    if (!existiert(pfad)) return -1;
    unsigned n = (ausf_datei_kopf + 1) % AUSF_DATEI_PLAETZE;
    if (n == ausf_datei_schwanz) return -3;   /* voll */
    az_kopie(ausf_datei[ausf_datei_kopf], pfad, VFS_MAX_PATH);
    ausf_datei_kopf = n;
    return 0;
}

/* ── Win+R ── */
static volatile int angefordert;
void ausfuehren_anfordern(void) { angefordert = 1; }
void ausfuehren_tick(void) {
    while (ausf_datei_schwanz != ausf_datei_kopf) {
        const char* p = ausf_datei[ausf_datei_schwanz];
        if (existiert(p)) { if (ist_ordner(p)) explorer_open_bei(p); else explorer_datei_oeffnen(p, dateiname(p)); }
        ausf_datei_schwanz = (ausf_datei_schwanz + 1) % AUSF_DATEI_PLAETZE;
    }
    if (!angefordert) return;
    angefordert = 0;
    if (wm_modal_aktiv() >= 0) return;
    programm_ausfuehren_open();
}
