/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
#include "schutz.h"
#include "programme.h"
#include "string.h"
#include "konten.h"
#include "profil.h"

static char klein(char c) { return (c >= 'A' && c <= 'Z') ? (char)(c + 32) : c; }

static int gleich_ci(const char* a, int alen, const char* b) {
    int i = 0;
    for (; i < alen && b[i]; i++) if (klein(a[i]) != klein(b[i])) return 0;
    return i == alen && b[i] == 0;
}

int schutz_stufe_pfad(const char* pfad) {
    if (!pfad) return -1;
    int stufe = -1;
    const char* s = pfad;
    while (*s) {
        const char* e = s;
        while (*e && *e != '\\' && *e != '/') e++;
        int n = (int)(e - s);
        if (n > 0) {
            int letzte = (*e == 0);
            int st = -1;
            if (gleich_ci(s, n, "KERNEL.BIN") || gleich_ci(s, n, "KERNEL.SUM")) st = 2;
            else if (gleich_ci(s, n, "BOOTX64.EFI") || gleich_ci(s, n, "BOOTX64.SUM") ||
                     gleich_ci(s, n, "BOOTMGR.EFI") || gleich_ci(s, n, "BOOTMGR.SUM")) st = 3;
            else if (gleich_ci(s, n, "WIN95OS") || (letzte && gleich_ci(s, n, "SYSTEM.DAT"))) st = 1;
            if (st > stufe) stufe = st;
        }
        s = *e ? e + 1 : e;
    }
    return stufe;
}

static void kopieren(char* d, int max, const char* s) {
    int i = 0;
    while (s && s[i] && i < max - 1) { d[i] = s[i]; i++; }
    d[i] = 0;
}

static void anhaengen(char* d, int max, const char* s) {
    int n = (int)strlen(d), i = 0;
    while (s[i] && n < max - 1) d[n++] = s[i++];
    d[n] = 0;
}

/* Pfad auf Dialogbreite kuerzen (links "..." statt Abschneiden hinten). */
static void pfad_kurz_n(char* d, int max, const char* pfad, int zeichen) {
    int len = (int)strlen(pfad);
    if (zeichen < 8) zeichen = 8;
    if (len <= zeichen) { kopieren(d, max, pfad); return; }
    kopieren(d, max, "...");
    anhaengen(d, max, pfad + len - (zeichen - 3));
}
static void pfad_kurz(char* d, int max, const char* pfad) { pfad_kurz_n(d, max, pfad, 34); }
/* Pfad + Zusatz in einer Zeile: der Pfad wird so gekuerzt, dass die Zeile ins Fenster passt (42 Zeichen) */
static void pfad_mit_zusatz(char* d, int max, const char* pfad, const char* zusatz) {
    pfad_kurz_n(d, max, pfad ? pfad : "", 42 - (int)strlen(zusatz));
    anhaengen(d, max, zusatz);
}

/* ── Kontoart: Rechte ──
 * Administrator: wie bisher. Benutzer: Systempfade (Stufe 2-4) nur nach Rechteanfrage.
 * Gast: alles ausserhalb des eigenen Profilordners nur nach Rechteanfrage. Die Rechteanfrage
 * (programme.c) verlangt Administrator-Name + Kennwort; sie blockiert nie ohne Ausweg. */
static int im_eigenen_profil(const char* pfad) {
    char p[96];
    profil_ordner_pfad(konten_aktueller_benutzer(), p, sizeof p);
    for (int i = 0; p[i]; i++) {
        if (!pfad[i] || klein(pfad[i]) != klein(p[i])) return 0;
    }
    return 1;
}

static int recht_noetig(const char* pfad, int stufe) {
    enum kontoart a = konten_aktuelle_art();
    if (a == KONTOART_ADMINISTRATOR) return 0;
    if (stufe >= 1) return 1;
    if (a == KONTOART_GAST && pfad && !im_eigenen_profil(pfad)) return 1;
    return 0;
}

int schutz_betroffen(const char* pfad) {
    int st = schutz_stufe_pfad(pfad);
    return st >= 0 || recht_noetig(pfad, st);
}

/* Die Rueckfragen sind asynchron -> Zustand der laufenden Pruefung. */
static struct {
    enum schutz_aktion aktion;
    char pfad[260];
    int existiert;
    void (*callback)(int);
} sc;

static void warnen(void);

static void recht_antwort(int ok) {
    if (!ok) { if (sc.callback) sc.callback(0); return; }
    warnen();
}

void schutz_pruefen(enum schutz_aktion aktion, const char* pfad, int existiert,
                    void (*callback)(int bestaetigt)) {
    sc.aktion = aktion;
    kopieren(sc.pfad, sizeof sc.pfad, pfad ? pfad : "");
    sc.existiert = existiert;
    sc.callback = callback;
    if (recht_noetig(sc.pfad, schutz_stufe_pfad(sc.pfad))) {
        rechteanfrage_pruefen(recht_antwort);
        return;
    }
    warnen();
}

/* Wie warnung_pruefen(), aber Benutzer/Gast brauchen fuer Stufe 2-4 zuerst die Rechteanfrage. */
static struct { int stufe; char t[48], a[80], b[80], c[80]; void (*cb)(int); } sw;

static void stufe_recht_antwort(int ok) {
    if (!ok) { if (sw.cb) sw.cb(0); return; }
    warnung_pruefen(sw.stufe, sw.t, sw.a, sw.b, sw.c, sw.cb);
}

void schutz_stufe_pruefen(int stufe, const char* titel, const char* z1, const char* z2,
                          const char* z3, void (*callback)(int bestaetigt)) {
    if (stufe >= 1 && konten_aktuelle_art() != KONTOART_ADMINISTRATOR) {
        sw.stufe = stufe; sw.cb = callback;
        kopieren(sw.t, sizeof sw.t, titel ? titel : "");
        kopieren(sw.a, sizeof sw.a, z1 ? z1 : "");
        kopieren(sw.b, sizeof sw.b, z2 ? z2 : "");
        kopieren(sw.c, sizeof sw.c, z3 ? z3 : "");
        rechteanfrage_pruefen(stufe_recht_antwort);
        return;
    }
    warnung_pruefen(stufe, titel, z1, z2, z3, callback);
}

static void warnen(void) {
    enum schutz_aktion aktion = sc.aktion;
    const char* pfad = sc.pfad;
    int existiert = sc.existiert;
    void (*callback)(int) = sc.callback;
    int stufe = schutz_stufe_pfad(pfad);
    if (stufe < 0) {
        if (aktion == SCHUTZ_LOESCHEN || (aktion == SCHUTZ_UEBERSCHREIBEN && existiert)) stufe = 0;
        else { if (callback) callback(1); return; }
    }

    char kp[48], z1[80] = "", z2[80] = "", z3[80] = "";
    const char* titel;
    pfad_kurz(kp, sizeof kp, pfad ? pfad : "");

    switch (stufe) {
    case 0:
        if (aktion == SCHUTZ_LOESCHEN) {
            titel = "Datei loeschen";
            kopieren(z1, sizeof z1, kp);
            kopieren(z2, sizeof z2, "wird endgueltig geloescht.");
            kopieren(z3, sizeof z3, "Das kann nicht rueckgaengig gemacht werden.");
        } else {
            titel = "Datei ueberschreiben";
            { const char* v = tr("Die Datei "); kopieren(z1, sizeof z1, v); pfad_kurz_n(kp, sizeof kp, pfad ? pfad : "", 42 - (int)strlen(v)); anhaengen(z1, sizeof z1, kp); }
            kopieren(z2, sizeof z2, "ist bereits vorhanden.");
            kopieren(z3, sizeof z3, "Moechten Sie sie ersetzen?");
        }
        break;
    case 1:
        titel = "Systemdatei aendern";
        pfad_mit_zusatz(z1, sizeof z1, pfad, tr(" gehoert zum System."));
        kopieren(z2, sizeof z2, "Aenderungen koennen dazu fuehren, dass");
        kopieren(z3, sizeof z3, "Win95OS nicht mehr richtig startet.");
        break;
    case 2:
        titel = "Kernelbereich aendern";
        pfad_mit_zusatz(z1, sizeof z1, pfad, tr(" ist der Systemkern."));
        kopieren(z2, sizeof z2, "Ein Fehler hier macht Win95OS unbrauchbar.");
        kopieren(z3, sizeof z3, "Es gibt keine Wiederherstellung.");
        break;
    default:
        titel = "Startprogramm aendern";
        kopieren(z1, sizeof z1, kp);
        kopieren(z2, sizeof z2, "Dieses Programm startet Win95OS. Wird es");
        kopieren(z3, sizeof z3, "beschaedigt, startet der Computer nicht mehr.");
        break;
    }
    warnung_pruefen(stufe, titel, z1, z2, z3, callback);
}

void schutz_test(int stufe, void (*callback)(int bestaetigt)) {
    static const char* const titel[6] = {
        "Test: Stufe 1 (Benutzer)", "Test: Stufe 2 (System)", "Test: Stufe 3 (Kernel)",
        "Test: Stufe 4 (Bootloader)", "Test: Stufe 5 (Partitionstabelle)",
        "Test: Stufe 6 (Sektorzugriff)" };
    if (stufe < 1 || stufe > 6) { if (callback) callback(1); return; }
    warnung_pruefen(stufe - 1, titel[stufe - 1],
                    "Dies ist nur ein Test der Warnung.",
                    "Es wird nichts veraendert.", 0, callback);
}
