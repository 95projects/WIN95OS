/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
/*
 * gpedit.c — Gruppenrichtlinien-Editor fuer Win95OS (Durchsetzung: kernel/richtlinien.c, Ablage: Registrierung).
 *
 * Jede Richtlinie ist ein DWORD (1 = gilt) in
 *   HKLM\SOFTWARE\Policies\Win95OS\System   Spalte "Computer"  (alle Konten)
 *   HKCU\Software\Policies\Win95OS\System   Spalte "Benutzer"  (nur das angemeldete Konto)
 * Bereich "Browser" liegt in ...\Policies\Win95OS\Browser (gleiche Schluessel unter HKLM und HKCU).
 * Listen (REG_MULTI_SZ): System\GesperrteProgramme, System\ErlaubteProgramme, Browser\ErlaubteWebseiten, Browser\GesperrteWebseiten.
 * "Bildschirmzeit" ist ein Zahlenwert (Minuten pro Tag, 0 = unbegrenzt). Aendern darf nur ein Administrator.
 * Bedienung (alles auch als Knopf): Hoch/Runter waehlt, Links/Rechts waehlt die Spalte, Leertaste schaltet um (bei der
 * Bildschirmzeit: Zahl eingeben), Tab wechselt zur Liste (dort Links/Rechts: andere Liste), Einfg fuegt hinzu, Entf entfernt, F5 liest neu.
 * Aenderungen gelten sofort - beim naechsten Oeffnen des Programms bzw. Startmenuepunkts.
 * gpedit.elf selbst wird nie gesperrt.
 */
#include "w95lib.h"

#define W_KLIENT 640
#define H_KLIENT 480
#define Z_H 20
#define Y_TOOL 4
#define Y_KOPF 34
#define Y_ZEILEN 56
#define Y_LTAB 284
#define Y_LISTE_T 312
#define Y_LISTE 330
#define LISTE_Z 16
#define LISTE_ZEILEN 6
#define COL_C 400
#define COL_B 500
#define COL_K 580
#define MAX_PROG 40
#define NAME_MAX 64

/* Pfade: [Bereich][Spalte]; Bereich 0 = System, 1 = Browser; Spalte 0 = HKLM (Computer), 1 = HKCU (Benutzer) */
static const char* const PFAD[2][2] = {
    { "HKLM\\SOFTWARE\\Policies\\Win95OS\\System",  "HKCU\\Software\\Policies\\Win95OS\\System" },
    { "HKLM\\SOFTWARE\\Policies\\Win95OS\\Browser", "HKCU\\Software\\Policies\\Win95OS\\Browser" },
};

static const struct { const char* name; const char* text; int bereich; int zahl; } RL[] = {
    { "KeinCmd",              "Eingabeaufforderung (CMD) sperren", 0, 0 },
    { "KeinTaskManager",      "Task-Manager sperren", 0, 0 },
    { "KeinAusfuehren",       "Startmenue: Ausfuehren sperren", 0, 0 },
    { "KeineSystemsteuerung", "Systemsteuerung sperren", 0, 0 },
    { "KeineSuche",           "Dateisuche sperren", 0, 0 },
    { "KeinRegistryEditor",   "Registrierungs-Editor sperren", 0, 0 },
    { "KeinBrowser",          "Browser sperren", 0, 0 },
    { "NurErlaubteProgramme", "Nur erlaubte Programme starten (Standardkonten)", 0, 0 },
    { "EinfacherDesktop",     "Vereinfachtes Startmenue (Standardkonten)", 0, 0 },
    { "Bildschirmzeit",       "Bildschirmzeit pro Tag (Minuten)", 0, 1 },
    { "NurErlaubteWebseiten", "Browser: nur erlaubte Webseiten", 1, 0 },
    { "KeineDownloads",       "Browser: keine Dateien speichern", 1, 0 },
    { "NutzungBisUhr",        "Nutzung gesperrt ab Uhrzeit (Std., 12-23)", 0, 2 },
    { "KeineSpiele",          "Spiele sperren", 0, 0 },
    { "KeineBenutzerverwaltung",  "Benutzerverwaltung sperren", 0, 0 },
    { "KeineNetzwerkeinstellungen", "Netzwerkeinstellungen sperren", 0, 0 },
    { "KeineAnzeigeeinstellungen",  "Anzeigeeinstellungen sperren", 0, 0 },
    { "KeineSoftwareinstallation",  "Software-Verwaltung und Update sperren", 0, 0 },
    { "KeineSystemwerkzeuge",   "Systemwerkzeuge sperren (Geraete, ScanDisk ...)", 0, 0 },
    { "KeineBildschirmfotos",   "Bildschirmfotos sperren", 0, 0 },
};
#define N_RL 20
#define RL_ZEILEN 11

/* Listen (Reiter): Name des Werts, Bereich, Titel, Dialogtitel, Eingabefrage, 1 = Programme */
static const struct { const char* name; int bereich; const char* titel; const char* dtitel; const char* frage; int prog; } LS[] = {
    { "GesperrteProgramme", 0, "Gesperrte Programme", "Programm sperren", "Programmname (z.B. PAINT.ELF):", 1 },
    { "ErlaubteProgramme",  0, "Erlaubte Programme",  "Programm erlauben", "Programmname (z.B. PAINT.ELF oder Editor):", 1 },
    { "ErlaubteWebseiten",  1, "Erlaubte Webseiten",  "Webseite erlauben", "Adresse (z.B. example.com):", 0 },
    { "GesperrteWebseiten", 1, "Gesperrte Webseiten", "Webseite sperren", "Adresse (z.B. example.com):", 0 },
};
#define N_LS 4
#define LTAB_W 156

static int win;
static int dirty = 1;
static int rl_oben = 0;                   /* erste sichtbare Richtlinie (Regelliste scrollt) */
static int sel = 0, spalte = 0;           /* Richtlinie, Spalte (0 Computer, 1 Benutzer, 2 Konto) */
static int fokus = 0;                     /* 0 Richtlinien, 1 Programmliste */
static uint32_t an[N_RL][3];
static int liste_art = 0;                 /* gewaehlter Reiter */
static char prog[MAX_PROG][NAME_MAX]; static uint8_t prog_sp[MAX_PROG]; static int prog_n = 0, prog_sel = -1, prog_oben = 0;
static char meldung[120] = ""; static int meldung_fehler = 0;

/* Hinzufuegen-Dialog */
static int dlg = 0; static char dlg_feld[NAME_MAX]; static int dlg_len = 0; static int dlg_sp = 0; static int dlg_zahl = 0;   /* dlg_zahl: Zahleneingabe (Bildschirmzeit) */

static int slen(const char* s) { int n = 0; while (s[n]) n++; return n; }
static void skopie(char* d, const char* s, int max) { int i = 0; while (s[i] && i < max - 1) { d[i] = s[i]; i++; } d[i] = 0; }
static char gross(char c) { return (c >= 'a' && c <= 'z') ? (char)(c - 32) : c; }
static int ci_gleich(const char* a, const char* b) { for (;; a++, b++) { if (gross(*a) != gross(*b)) return 0; if (!*a) return 1; } }
static void meld(const char* m, int fehler) { skopie(meldung, m, sizeof meldung); meldung_fehler = fehler; }
static char kontowahl[40] = "";          /* gewaehltes Konto fuer die dritte Spalte (leer = keins) */
static char konto_puf[2][200];
/* sp: 0 Computer (HKLM), 1 Benutzer (HKCU), 2 Konto: HKLM\SOFTWARE\Policies\Win95OS\Konten\<Name>\System|Browser */
static const char* pfad_von(int sp, int bereich) {
    if (sp == 2) {
        char* d = konto_puf[bereich ? 1 : 0]; int n = 0;
        const char* b = "HKLM\\SOFTWARE\\Policies\\Win95OS\\Konten\\";
        while (*b) d[n++] = *b++;
        for (int i = 0; kontowahl[i] && n < 150; i++) d[n++] = kontowahl[i];
        d[n++] = '\\';
        b = bereich ? "Browser" : "System";
        while (*b) d[n++] = *b++;
        d[n] = 0; return d;
    }
    return PFAD[bereich][sp ? 1 : 0];
}
static int sp_gueltig(int sp) { return sp != 2 || kontowahl[0]; }

static const char* fehler_text(int r) {
    if (r == REG_E_ZUGRIFF) return "Kein Zugriff: nur Administratoren duerfen Richtlinien aendern.";
    if (r == REG_E_VOLL) return "Die Registrierung ist voll.";
    return "Die Richtlinie liess sich nicht speichern.";
}

static int schluessel_sichern(int sp, int bereich) {
    uint32_t k, w;
    if (reg_key_info(pfad_von(sp, bereich), &k, &w) == REG_OK) return REG_OK;
    int r = reg_key_erstellen(pfad_von(sp, bereich));
    return (r == REG_OK || r == REG_E_VORHANDEN) ? REG_OK : r;
}

/* Liste des gewaehlten Reiters aus beiden Zweigen laden */
static void liste_laden(void) {
    prog_n = 0;
    for (int sp = 0; sp < 3; sp++) {
        if (!sp_gueltig(sp)) continue;
        static uint8_t puf[2048]; uint32_t typ = 0, len = 0;
        if (reg_wert_lesen(pfad_von(sp, LS[liste_art].bereich), LS[liste_art].name, &typ, puf, sizeof puf - 2, &len) != REG_OK) continue;
        if (typ != REG_MULTI_SZ && typ != REG_SZ) continue;
        puf[len] = 0; puf[len + 1] = 0;
        for (const char* z = (const char*)puf; *z && prog_n < MAX_PROG; ) {
            skopie(prog[prog_n], z, NAME_MAX); prog_sp[prog_n] = (uint8_t)sp; prog_n++;
            z += slen(z) + 1;
        }
    }
    if (prog_sel >= prog_n) prog_sel = prog_n - 1;
    if (prog_oben > 0 && prog_oben >= prog_n) prog_oben = 0;
}

static void neu_laden(void) {
    for (int i = 0; i < N_RL; i++) for (int sp = 0; sp < 3; sp++) an[i][sp] = sp_gueltig(sp) ? (uint32_t)reg_dword_lesen(pfad_von(sp, RL[i].bereich), RL[i].name, 0) : 0;
    liste_laden();
}

static int liste_speichern(int sp) {
    static uint8_t puf[2048]; uint32_t p = 0;
    int b = LS[liste_art].bereich; const char* nm = LS[liste_art].name;
    for (int i = 0; i < prog_n; i++) {
        if (prog_sp[i] != sp) continue;
        int n = slen(prog[i]);
        if (p + (uint32_t)n + 3 >= sizeof puf) break;
        for (int j = 0; j < n; j++) puf[p++] = (uint8_t)prog[i][j];
        puf[p++] = 0;
    }
    if (p == 0) { int r = reg_wert_loeschen(pfad_von(sp, b), nm); return (r == REG_OK || r == REG_E_NICHT_GEFUNDEN) ? REG_OK : r; }
    puf[p++] = 0;
    int r = schluessel_sichern(sp, b); if (r != REG_OK) return r;
    return reg_wert_setzen(pfad_von(sp, b), nm, REG_MULTI_SZ, puf, p);
}

/* Richtlinie ausschalten: Computer/Benutzer behalten den Wert mit 0 (bleibt im Registrierungs-Editor sichtbar), beim Konto wird er entfernt */
static int wert_aus(int sp, int bereich, const char* name) {
    if (sp == 2) { int r = reg_wert_loeschen(pfad_von(sp, bereich), name); return r == REG_E_NICHT_GEFUNDEN ? REG_OK : r; }
    int r = schluessel_sichern(sp, bereich); if (r != REG_OK) return r;
    uint32_t v = 0; return reg_wert_setzen(pfad_von(sp, bereich), name, REG_DWORD, &v, 4);
}

static void liste_wechseln(int art) {
    if (art < 0 || art >= N_LS || art == liste_art) return;
    liste_art = art; prog_sel = -1; prog_oben = 0; liste_laden();
}

static void dlg_zahl_start(void) {
    dlg = 1; dlg_zahl = 1; dlg_sp = spalte;
    uint32_t v = an[sel][spalte]; char t[12]; int n = 0;
    if (v == 0) t[n++] = '0'; else { char r[12]; int k = 0; while (v) { r[k++] = (char)('0' + v % 10); v /= 10; } while (k) t[n++] = r[--k]; }
    t[n] = 0; skopie(dlg_feld, t, NAME_MAX); dlg_len = n;
}

static void umschalten(void) {
    if (!sp_gueltig(spalte)) { meld("Erst mit \"Konto...\" ein Konto waehlen.", 1); return; }
    if (RL[sel].zahl) { dlg_zahl_start(); return; }
    int neu = !an[sel][spalte];
    int r;
    if (neu) {
        r = schluessel_sichern(spalte, RL[sel].bereich);
        if (r == REG_OK) { uint32_t v = 1; r = reg_wert_setzen(pfad_von(spalte, RL[sel].bereich), RL[sel].name, REG_DWORD, &v, 4); }
    } else {
        r = wert_aus(spalte, RL[sel].bereich, RL[sel].name);
    }
    if (r != REG_OK) { meld(fehler_text(r), 1); return; }
    an[sel][spalte] = (uint32_t)neu;
    meld(neu ? "Richtlinie gesetzt - gilt ab dem naechsten Aufruf." : "Richtlinie aufgehoben.", 0);
}

static void zahl_ok(void) {
    uint32_t v = 0, hoechst = RL[sel].zahl == 2 ? 23 : 1440;
    for (int i = 0; i < dlg_len; i++) { v = v * 10 + (uint32_t)(dlg_feld[i] - '0'); if (v > hoechst) v = hoechst; }
    if (RL[sel].zahl == 2 && v != 0 && v < 12) v = 12;     /* Sperre erst ab dem Mittag: sonst waere der ganze Tag gesperrt */
    int r;
    if (v == 0) r = wert_aus(dlg_sp, RL[sel].bereich, RL[sel].name);
    else { r = schluessel_sichern(dlg_sp, RL[sel].bereich); if (r == REG_OK) r = reg_wert_setzen(pfad_von(dlg_sp, RL[sel].bereich), RL[sel].name, REG_DWORD, &v, 4); }
    if (r != REG_OK) meld(fehler_text(r), 1);
    else { an[sel][dlg_sp] = v; meld(v ? "Wert gesetzt." : "Wert aufgehoben.", 0); }
    dlg = 0; dlg_zahl = 0;
}

static void alle_aufheben(void) {
    int fehler = 0;
    for (int i = 0; i < N_RL; i++) for (int sp = 0; sp < 3; sp++) {
        if (!an[i][sp] || !sp_gueltig(sp)) continue;
        int r = wert_aus(sp, RL[i].bereich, RL[i].name);
        if (r == REG_OK) an[i][sp] = 0; else fehler = r;
    }
    if (fehler) meld(fehler_text(fehler), 1); else meld("Alle Richtlinien aufgehoben (die Listen bleiben).", 0);
}

static void dlg_start(void) { dlg = 1; dlg_zahl = 0; dlg_feld[0] = 0; dlg_len = 0; dlg_sp = 0; }
/* Vorhandene Konten (aus dem System) fuer die Auswahl im Konto-Dialog */
#define KL_MAX 16
static char kl[KL_MAX][40]; static uint8_t kl_art[KL_MAX]; static int kl_n = 0;
static void konten_holen(void) {
    kl_n = 0;
    for (int i = 0; i < KL_MAX; i++) { char n[40]; int a = konto_name(i, n, sizeof n); if (a < 0) break; skopie(kl[kl_n], n, sizeof kl[0]); kl_art[kl_n] = (uint8_t)a; kl_n++; }
}
static int dlg_h(void) { return dlg_zahl == 2 ? 262 : 130; }
static int dlg_y(void) { return dlg_zahl == 2 ? 100 : 150; }
static void dlg_konto_start(void) { dlg = 1; dlg_zahl = 2; skopie(dlg_feld, kontowahl, NAME_MAX); dlg_len = slen(dlg_feld); dlg_sp = 0; konten_holen(); }
static void konto_ok(void) {
    while (dlg_len > 0 && dlg_feld[dlg_len - 1] == ' ') dlg_feld[--dlg_len] = 0;
    skopie(kontowahl, dlg_feld, sizeof kontowahl);
    int bekannt = 0;
    for (int i = 0; i < kl_n; i++) if (ci_gleich(kl[i], kontowahl)) { skopie(kontowahl, kl[i], sizeof kontowahl); bekannt = 1; }
    if (spalte == 2 && !kontowahl[0]) spalte = 0;
    dlg = 0; dlg_zahl = 0; prog_sel = -1; prog_oben = 0; neu_laden();
    if (!kontowahl[0]) meld("Kein Konto gewaehlt.", 0);
    else if (!bekannt && kl_n > 0) meld("Dieses Konto gibt es nicht - die Regeln greifen erst, wenn es angelegt wird.", 1);
    else meld("Konto gewaehlt - die dritte Spalte gilt nur fuer dieses Konto.", 0);
}
static void dlg_ok(void) {
    if (dlg_zahl == 2) { konto_ok(); return; }
    if (dlg_zahl) { zahl_ok(); return; }
    if (dlg_len == 0) { dlg = 0; return; }
    char n[NAME_MAX]; skopie(n, dlg_feld, NAME_MAX);
    if (LS[liste_art].prog) {
        if (liste_art == 0 && ci_gleich(n, "GPEDIT.ELF")) { meld("Der Richtlinien-Editor selbst wird nie gesperrt.", 1); dlg = 0; return; }
    } else {
        for (int i = 0; n[i]; i++) if (n[i] >= 'A' && n[i] <= 'Z') n[i] = (char)(n[i] + 32);
    }
    for (int i = 0; i < prog_n; i++) if (prog_sp[i] == dlg_sp && ci_gleich(prog[i], n)) { meld("Steht schon in der Liste.", 1); dlg = 0; return; }
    if (prog_n >= MAX_PROG) { meld("Die Liste ist voll.", 1); dlg = 0; return; }
    skopie(prog[prog_n], n, NAME_MAX); prog_sp[prog_n] = (uint8_t)dlg_sp; prog_n++;
    int r = liste_speichern(dlg_sp);
    if (r != REG_OK) { prog_n--; meld(fehler_text(r), 1); }
    else { prog_sel = prog_n - 1; meld("Eintrag hinzugefuegt.", 0); }
    dlg = 0;
}
static void prog_entfernen(void) {
    if (prog_sel < 0 || prog_sel >= prog_n) { meld("Erst einen Eintrag in der Liste waehlen.", 1); return; }
    int sp = prog_sp[prog_sel];
    for (int i = prog_sel; i + 1 < prog_n; i++) { skopie(prog[i], prog[i + 1], NAME_MAX); prog_sp[i] = prog_sp[i + 1]; }
    prog_n--;
    int r = liste_speichern(sp);
    if (r != REG_OK) { liste_laden(); meld(fehler_text(r), 1); return; }
    if (prog_sel >= prog_n) prog_sel = prog_n - 1;
    meld("Eintrag entfernt.", 0);
}

/* Daten (Konto-, Programm-, Webnamen) nie uebersetzen lassen: angehaengtes Leerzeichen */
static void dtext(int x, int y, const char* t, uint32_t f) {
    char b[NAME_MAX + 2]; int n = 0; while (t[n] && n < NAME_MAX) { b[n] = t[n]; n++; } b[n++] = ' '; b[n] = 0;
    gfx_draw_text(win, x, y, b, f);
}

/* ── Zeichnen ── */
static void knopf(int x, int y, int w, const char* t, int aktiv) {
    gfx_fill_rect(win, x, y, w, 22, COLOR_GREY);
    gfx_draw_bevel(win, x, y, w, 22, 1);
    gfx_draw_text(win, x + (w - slen(t) * 8) / 2, y + 3, t, aktiv ? COLOR_BLACK : COLOR_DARK_GREY);
}
static const struct { const char* t; int x, w; } TOOL[] = {
    { "Umschalten", 4, 96 }, { "Alle aufheben", 103, 112 }, { "Neu laden", 218, 88 },
};
#define N_TOOL 3
static void haken(int x, int y, int ein, int fokus_marke) {
    gfx_fill_rect(win, x, y, 14, 14, COLOR_WHITE);
    gfx_draw_bevel(win, x, y, 14, 14, 0);
    if (ein) { gfx_draw_line(win, x + 3, y + 7, x + 6, y + 10, COLOR_BLACK); gfx_draw_line(win, x + 6, y + 10, x + 11, y + 3, COLOR_BLACK);
               gfx_draw_line(win, x + 3, y + 8, x + 6, y + 11, COLOR_BLACK); gfx_draw_line(win, x + 6, y + 11, x + 11, y + 4, COLOR_BLACK); }
    if (fokus_marke) gfx_draw_rect(win, x - 2, y - 2, 18, 18, COLOR_NAVY);
}
static void zahl_feld(int x, int y, uint32_t v, int fokus_marke, int art) {
    char t[16]; int n = 0;
    if (v == 0) { skopie(t, "aus", sizeof t); }
    else { char r[12]; int k = 0; uint32_t w = v; while (w) { r[k++] = (char)('0' + w % 10); w /= 10; } while (k) t[n++] = r[--k];
           t[n++] = ' ';
           if (art == 2) { t[n++] = 'U'; t[n++] = 'h'; t[n++] = 'r'; } else { t[n++] = 'M'; t[n++] = 'i'; t[n++] = 'n'; }
           t[n] = 0; }
    zeiger_bereich(x, y - 1, 64, 16, ZG_TEXT);
    gfx_fill_rect(win, x, y - 1, 64, 16, COLOR_WHITE); gfx_draw_bevel(win, x, y - 1, 64, 16, 0);
    gfx_draw_text(win, x + 4, y, t, COLOR_BLACK);
    if (fokus_marke) gfx_draw_rect(win, x - 2, y - 3, 68, 20, COLOR_NAVY);
}

static void dialog_zeichnen(void) {
    int x = 130, y = dlg_y(), w = 380, h = dlg_h();
    gfx_fill_rect(win, x, y, w, h, COLOR_GREY); gfx_draw_bevel(win, x, y, w, h, 1);
    gfx_fill_rect(win, x + 2, y + 2, w - 4, 18, COLOR_NAVY);
    gfx_draw_text(win, x + 8, y + 3, dlg_zahl == 2 ? "Konto waehlen" : dlg_zahl ? (RL[sel].zahl == 2 ? "Nutzungszeit" : "Bildschirmzeit") : LS[liste_art].dtitel, COLOR_WHITE);
    gfx_draw_text(win, x + 12, y + 28, dlg_zahl == 2 ? "Kontoname (die Regeln gelten nur dafuer):" : dlg_zahl ? (RL[sel].zahl == 2 ? "Sperre ab Uhrzeit, Stunde 12-23 (0 = aus):" : "Minuten pro Tag (0 = unbegrenzt):") : LS[liste_art].frage, COLOR_BLACK);
    gfx_fill_rect(win, x + 12, y + 46, w - 24, 20, COLOR_WHITE); gfx_draw_bevel(win, x + 12, y + 46, w - 24, 20, 0);
    dtext(x + 16, y + 49, dlg_feld, COLOR_BLACK);
    gfx_fill_rect(win, x + 16 + dlg_len * 8, y + 49, 2, 14, COLOR_BLACK);
    if (dlg_zahl == 2) {
        gfx_draw_text(win, x + 12, y + 74, "Vorhandene Konten:", COLOR_DARK_GREY);
        if (kl_n == 0) gfx_draw_text(win, x + 12, y + 94, "(keine gefunden - Name eintippen)", COLOR_DARK_GREY);
        for (int i = 0; i < kl_n; i++) {
            int cx = x + 12 + (i / 8) * 180, cy = y + 94 + (i % 8) * 16;
            int gew = ci_gleich(kl[i], dlg_feld);
            if (gew) gfx_fill_rect(win, cx - 2, cy - 1, 172, 16, COLOR_NAVY);
            dtext(cx, cy, kl[i], gew ? COLOR_WHITE : COLOR_BLACK);
        }
    }
    if (dlg_zahl != 2) {
        gfx_draw_text(win, x + 12, y + 74, "Gilt fuer:", COLOR_BLACK);
        gfx_draw_rect(win, x + 100, y + 74, 14, 14, COLOR_BLACK); if (dlg_sp == 0) gfx_fill_rect(win, x + 103, y + 77, 8, 8, COLOR_BLACK);
        gfx_draw_text(win, x + 120, y + 74, "Computer", COLOR_BLACK);
        gfx_draw_rect(win, x + 210, y + 74, 14, 14, COLOR_BLACK); if (dlg_sp == 1) gfx_fill_rect(win, x + 213, y + 77, 8, 8, COLOR_BLACK);
        gfx_draw_text(win, x + 230, y + 74, "Benutzer", COLOR_BLACK);
        gfx_draw_rect(win, x + 300, y + 74, 14, 14, sp_gueltig(2) ? COLOR_BLACK : COLOR_DARK_GREY); if (dlg_sp == 2) gfx_fill_rect(win, x + 303, y + 77, 8, 8, COLOR_BLACK);
        gfx_draw_text(win, x + 320, y + 74, "Konto", sp_gueltig(2) ? COLOR_BLACK : COLOR_DARK_GREY);
    }
    knopf(x + w - 12 - 96 - 8 - 80, y + h - 32, 80, "OK", 1);
    knopf(x + w - 12 - 96, y + h - 32, 96, "Abbrechen", 1);
}

static void zeichnen(void) {
    gfx_fill_rect(win, 0, 0, W_KLIENT, H_KLIENT, COLOR_GREY);
    for (int i = 0; i < N_TOOL; i++) knopf(TOOL[i].x, Y_TOOL, TOOL[i].w, TOOL[i].t, 1);
    knopf(310, Y_TOOL, 128, "Hinzufuegen...", 1);
    knopf(441, Y_TOOL, 96, "Entfernen", prog_sel >= 0);
    knopf(541, Y_TOOL, 96, "Konto...", 1);

    gfx_draw_text(win, 8, Y_KOPF, "Richtlinie", COLOR_BLACK);
    gfx_draw_text(win, COL_C - 12, Y_KOPF, "Computer", COLOR_BLACK);
    gfx_draw_text(win, COL_B - 12, Y_KOPF, "Benutzer", COLOR_BLACK);
    gfx_draw_text(win, COL_K - 12, Y_KOPF, "Konto", COLOR_BLACK);
    gfx_draw_text(win, 140, Y_KOPF, "Konto:", COLOR_DARK_GREY);
    if (kontowahl[0]) dtext(140 + 9 * 8, Y_KOPF, kontowahl, COLOR_BLACK);
    else gfx_draw_text(win, 140 + 9 * 8, Y_KOPF, "(keins)", COLOR_DARK_GREY);
    gfx_fill_rect(win, 4, Y_KOPF + 18, W_KLIENT - 8, 1, COLOR_DARK_GREY);
    for (int i = rl_oben; i < N_RL && i < rl_oben + RL_ZEILEN; i++) {
        int y = Y_ZEILEN + (i - rl_oben) * Z_H;
        if (i == sel && fokus == 0) gfx_fill_rect(win, 4, y - 2, W_KLIENT - 8, Z_H, 0x00D8D8F0);
        gfx_draw_text(win, 8, y, RL[i].text, COLOR_BLACK);
        if (RL[i].zahl) {
            zahl_feld(COL_C - 6, y, an[i][0], i == sel && fokus == 0 && spalte == 0, RL[i].zahl);
            zahl_feld(COL_B - 6, y, an[i][1], i == sel && fokus == 0 && spalte == 1, RL[i].zahl);
            zahl_feld(COL_K - 6, y, an[i][2], i == sel && fokus == 0 && spalte == 2, RL[i].zahl);
        } else {
            haken(COL_C + 6, y, an[i][0] != 0, i == sel && fokus == 0 && spalte == 0);
            haken(COL_B + 6, y, an[i][1] != 0, i == sel && fokus == 0 && spalte == 1);
            haken(COL_K + 6, y, an[i][2] != 0, i == sel && fokus == 0 && spalte == 2);
        }
    }

    {   /* Laufleiste der Regelliste (Klick oben/unten blaettert, Mausrad und Pfeiltasten scrollen) */
        int lh = RL_ZEILEN * Z_H, lx = W_KLIENT - 12, ly = Y_ZEILEN - 2;
        gfx_fill_rect(win, lx, ly, 10, lh, COLOR_DARK_GREY);
        int dh = lh * RL_ZEILEN / N_RL, dy = (lh - dh) * rl_oben / (N_RL - RL_ZEILEN);
        gfx_fill_rect(win, lx, ly + dy, 10, dh, COLOR_GREY); gfx_draw_bevel(win, lx, ly + dy, 10, dh, 1);
    }
    for (int i = 0; i < N_LS; i++) {
        int x = 4 + i * (LTAB_W + 2);
        gfx_fill_rect(win, x, Y_LTAB, LTAB_W, 24, COLOR_GREY);
        gfx_draw_bevel(win, x, Y_LTAB, LTAB_W, 24, i == liste_art ? 0 : 1);
        gfx_draw_text(win, x + (LTAB_W - slen(LS[i].titel) * 8) / 2, Y_LTAB + 4, LS[i].titel, i == liste_art ? COLOR_BLACK : COLOR_DARK_GREY);
    }
    gfx_draw_text(win, 8, Y_LISTE_T, LS[liste_art].prog ? "Programm" : "Adresse", COLOR_DARK_GREY);
    gfx_draw_text(win, 300, Y_LISTE_T, "Gilt fuer", COLOR_DARK_GREY);
    gfx_fill_rect(win, 4, Y_LISTE, W_KLIENT - 8, LISTE_Z * LISTE_ZEILEN + 4, COLOR_WHITE);
    gfx_draw_bevel(win, 4, Y_LISTE, W_KLIENT - 8, LISTE_Z * LISTE_ZEILEN + 4, 0);
    for (int r = 0; r < LISTE_ZEILEN; r++) {
        int i = prog_oben + r; if (i >= prog_n) break;
        int y = Y_LISTE + 2 + r * LISTE_Z;
        uint32_t f = COLOR_BLACK;
        if (i == prog_sel) { gfx_fill_rect(win, 6, y, W_KLIENT - 12, LISTE_Z, fokus == 1 ? COLOR_NAVY : COLOR_DARK_GREY); f = COLOR_WHITE; }
        dtext(10, y, prog[i], f);
        if (prog_sp[i] == 2) dtext(300, y, kontowahl, f);
        else gfx_draw_text(win, 300, y, prog_sp[i] ? "Benutzer" : "Computer", f);
    }
    if (prog_n == 0) gfx_draw_text(win, 10, Y_LISTE + 4, "(leer - mit \"Hinzufuegen...\" einen Eintrag anlegen)", COLOR_DARK_GREY);

    gfx_fill_rect(win, 0, H_KLIENT - 40, W_KLIENT, 40, COLOR_GREY);
    gfx_draw_text(win, 8, H_KLIENT - 36, "Hoch/Runter waehlt, Links/Rechts Spalte, Leertaste schaltet, Tab Liste, Einfg/Entf, F5", COLOR_DARK_GREY);
    gfx_draw_text(win, 8, H_KLIENT - 18, meldung, meldung_fehler ? COLOR_RED : COLOR_BLACK);
    if (dlg) dialog_zeichnen();
    gfx_flush();
}

/* ── Eingaben ── */
static void aktion_knopf(int i) {
    if (i == 0) { if (fokus == 0) umschalten(); else meld("Zum Umschalten erst eine Richtlinie oben waehlen.", 1); }
    else if (i == 1) alle_aufheben();
    else if (i == 2) { neu_laden(); meld("Neu geladen.", 0); }
}

static void klick(int x, int y) {
    if (dlg) {
        int dx = 130, dy = dlg_y(), w = 380, h = dlg_h();
        if (dlg_zahl == 2 && y >= dy + 92 && y < dy + 92 + 8 * 16) {
            int sp = (x - (dx + 10)) / 180, zl = (y - (dy + 93)) / 16;
            if (x >= dx + 10 && sp >= 0 && sp < 2 && zl >= 0 && zl < 8) { int i = sp * 8 + zl; if (i < kl_n) { skopie(dlg_feld, kl[i], NAME_MAX); dlg_len = slen(dlg_feld); } }
            return;
        }
        if (dlg_zahl != 2 && y >= dy + 74 && y < dy + 90) { if (x >= dx + 100 && x < dx + 200) dlg_sp = 0; else if (x >= dx + 210 && x < dx + 290) dlg_sp = 1; else if (x >= dx + 300 && x < dx + 370 && sp_gueltig(2)) dlg_sp = 2; }
        if (y >= dy + h - 32 && y < dy + h - 10) {
            if (x >= dx + w - 12 - 96 - 8 - 80 && x < dx + w - 12 - 96 - 8) dlg_ok();
            else if (x >= dx + w - 12 - 96 && x < dx + w - 12) { dlg = 0; dlg_zahl = 0; }
        }
        return;
    }
    meldung[0] = 0;
    if (y >= Y_TOOL && y < Y_TOOL + 22) {
        for (int i = 0; i < N_TOOL; i++) if (x >= TOOL[i].x && x < TOOL[i].x + TOOL[i].w) { aktion_knopf(i); return; }
        if (x >= 310 && x < 438) { dlg_start(); return; }
        if (x >= 441 && x < 537) { prog_entfernen(); return; }
        if (x >= 541 && x < 637) { dlg_konto_start(); return; }
        return;
    }
    if (y >= Y_ZEILEN - 2 && y < Y_ZEILEN - 2 + RL_ZEILEN * Z_H && x >= W_KLIENT - 14) {
        int mitte = Y_ZEILEN - 2 + RL_ZEILEN * Z_H / 2;
        rl_oben += (y < mitte) ? -RL_ZEILEN / 2 : RL_ZEILEN / 2;
        if (rl_oben < 0) rl_oben = 0;
        if (rl_oben > N_RL - RL_ZEILEN) rl_oben = N_RL - RL_ZEILEN;
        return;
    }
    if (y >= Y_ZEILEN - 2 && y < Y_ZEILEN - 2 + RL_ZEILEN * Z_H) {
        int i = rl_oben + (y - (Y_ZEILEN - 2)) / Z_H; fokus = 0; sel = i;
        if (x >= COL_C - 8 && x < COL_C + 60) { spalte = 0; umschalten(); }
        else if (x >= COL_B - 8 && x < COL_B + 60) { spalte = 1; umschalten(); }
        else if (x >= COL_K - 8) { spalte = 2; umschalten(); }
        return;
    }
    if (y >= Y_LTAB && y < Y_LTAB + 24) {
        int i = (x - 4) / (LTAB_W + 2); if (x >= 4 && i >= 0 && i < N_LS) { fokus = 1; liste_wechseln(i); }
        return;
    }
    if (y >= Y_LISTE && y < Y_LISTE + LISTE_Z * LISTE_ZEILEN + 4) {
        int i = prog_oben + (y - Y_LISTE - 2) / LISTE_Z; fokus = 1;
        if (i >= 0 && i < prog_n) prog_sel = i;
    }
}

static void taste(int c) {
    if (dlg) {
        if (c == 27) { dlg = 0; dlg_zahl = 0; }
        else if (c == '\n' || c == '\r') dlg_ok();
        else if (c == '\t') { if (dlg_zahl != 2) { dlg_sp = (dlg_sp + 1) % 3; if (!sp_gueltig(dlg_sp)) dlg_sp = 0; } }
        else if (c == '\b') { if (dlg_len > 0) dlg_feld[--dlg_len] = 0; }
        else if (dlg_zahl == 1) { if (c >= '0' && c <= '9' && dlg_len < 5) { dlg_feld[dlg_len++] = (char)c; dlg_feld[dlg_len] = 0; } }
        else if (c >= 32 && c < 127 && c != '\\' && dlg_len < NAME_MAX - 1) { dlg_feld[dlg_len++] = (char)c; dlg_feld[dlg_len] = 0; }
        return;
    }
    meldung[0] = 0;
    if (c == '\t') { fokus = !fokus; if (fokus == 1 && prog_sel < 0 && prog_n > 0) prog_sel = 0; return; }
    if (c == KEY_F1 + 4) { neu_laden(); meld("Neu geladen.", 0); return; }
    if (c == KEY_EINFG) { dlg_start(); return; }
    if (c == KEY_ENTF) { if (fokus == 1) prog_entfernen(); else umschalten(); return; }
    if (fokus == 0) {
        if (c == KEY_HOCH && sel > 0) sel--;
        else if (c == KEY_RUNTER && sel < N_RL - 1) sel++;
        else if (c == KEY_LINKS && spalte > 0) spalte--;
        else if (c == KEY_RECHTS && spalte < 2) spalte++;
        else if (c == ' ' || c == '\n' || c == '\r') umschalten();
        if (sel < rl_oben) rl_oben = sel;
        if (sel >= rl_oben + RL_ZEILEN) rl_oben = sel - RL_ZEILEN + 1;
    } else {
        if (c == KEY_HOCH && prog_sel > 0) prog_sel--;
        else if (c == KEY_RUNTER && prog_sel < prog_n - 1) prog_sel++;
        else if (c == KEY_LINKS) liste_wechseln(liste_art - 1);
        else if (c == KEY_RECHTS) liste_wechseln(liste_art + 1);
        if (prog_sel < prog_oben) prog_oben = prog_sel;
        if (prog_sel >= prog_oben + LISTE_ZEILEN) prog_oben = prog_sel - LISTE_ZEILEN + 1;
    }
}

void _start(void) {
    win = win_create("Gruppenrichtlinien-Editor", 60, 20, W_KLIENT + 6, H_KLIENT + 24);
    if (win < 0) sys_exit();
    neu_laden();
    struct event e; int laeuft = 1;
    while (laeuft) {
        evt_wait(&e);
        do {
            if (e.type == EVT_CLOSE) laeuft = 0;
            else if (e.type == EVT_REDRAW) dirty = 1;
            else if (e.type == EVT_KEY) { taste(e.param1); dirty = 1; }
            else if (e.type == EVT_CLICK) { klick(e.param1, e.param2); dirty = 1; }
            else if (e.type == EVT_SCROLL && !dlg) {
                rl_oben += e.param1 > 0 ? 3 : -3;
                if (rl_oben < 0) rl_oben = 0;
                if (rl_oben > N_RL - RL_ZEILEN) rl_oben = N_RL - RL_ZEILEN;
                dirty = 1;
            }
        } while (evt_poll(&e));
        if (dirty) { zeichnen(); dirty = 0; }
    }
    win_destroy(win);
    sys_exit();
}
