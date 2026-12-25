/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
/*
 * tabelle.c — Tabellenkalkulation fuer Win95OS.
 *
 * 26 Spalten (A-Z) x 200 Zeilen. Zelle anklicken oder mit den Pfeilen waehlen,
 * tippen, Enter uebernimmt (und geht eine Zeile nach unten), Tab = nach rechts,
 * Esc = abbrechen, Entf = Zelle leeren, F2 oder Doppelklick-Ersatz: 'F' nach Auswahl
 * ist Tipp-Beginn -> mit Rueckschritt bearbeiten.
 * Formeln beginnen mit '=' (siehe userlib/ausdruck.h): =A1*2, =summe(B1:B10), =wenn(A1>5;1;0).
 * Datei: Speichern/Oeffnen als CSV (Trennzeichen ';'), Formeln bleiben erhalten.
 */
#include "spiel.h"
#include "widgets.h"
#include "framebuffer_user.h"
#include "ausdruck.h"

#define SPALTEN 26
#define ZEILEN 200
#define ZELL_LEN 64
#define ZB 76             /* Zellbreite */
#define ZH 18             /* Zellhoehe */
#define KOPF_B 36         /* Zeilennummern */
#define KOPF_H 18         /* Spaltenbuchstaben */
#define LEISTE_H 56       /* Knoepfe + Formelzeile */
#define SICHT_S 8
#define SICHT_Z 18
#define KLIENT_B (KOPF_B + SICHT_S * ZB + 4)
#define KLIENT_H (LEISTE_H + KOPF_H + SICHT_Z * ZH + 22)

static int win;
static char zelle[ZEILEN][SPALTEN][ZELL_LEN];
static double wert[ZEILEN][SPALTEN];
static uint8_t zustand[ZEILEN][SPALTEN];   /* 0 ungerechnet, 1 in Arbeit, 2 fertig, 3 Fehler(code in fcode) */
static uint8_t fcode[ZEILEN][SPALTEN];
static uint8_t istext[ZEILEN][SPALTEN];

static int sel_s = 0, sel_z = 0;           /* aktive Zelle (Cursor) */
static int ank_s = 0, ank_z = 0;           /* anderes Ende des markierten Bereichs (== aktive Zelle: nur eine Zelle) */
static int mods_jetzt = 0;                 /* Modifier der letzten Taste */
static int off_s = 0, off_z = 0;           /* erste sichtbare Spalte/Zeile */
static int editiert = 0;                   /* 1 = Eingabe laeuft */
static char eingabe[ZELL_LEN + 1]; static int elen = 0;
static int modus = 0;                      /* 0 Zellen, 1 Pfad-Eingabe Oeffnen, 2 Pfad-Eingabe Speichern */
static char pfad[80] = "C:\\TABELLE.CSV"; static int plen = 14;
static char meldung[64] = "";
static int dirty = 1;
static int veraendert = 0;

static int zelle_markiert(int s, int z) {
    int s0 = ank_s < sel_s ? ank_s : sel_s, s1 = ank_s < sel_s ? sel_s : ank_s;
    int z0 = ank_z < sel_z ? ank_z : sel_z, z1 = ank_z < sel_z ? sel_z : ank_z;
    return s >= s0 && s <= s1 && z >= z0 && z <= z1;
}

/* ── Auswertung ────────────────────────────────────────────────────── */
static void neu_rechnen(void) {
    for (int z = 0; z < ZEILEN; z++) for (int s = 0; s < SPALTEN; s++) zustand[z][s] = 0;
}

static double zelle_wert(void* u, int s, int z, int* f);
static int rech_tiefe = 0;   /* Verschachtelungstiefe der Zellbezuege (Stack schuetzen) */

static void zelle_berechnen(int s, int z) {
    if (zustand[z][s] >= 2) return;
    const char* t = zelle[z][s];
    istext[z][s] = 0; fcode[z][s] = 0; wert[z][s] = 0;
    if (!t[0]) { zustand[z][s] = 2; return; }
    zustand[z][s] = 1;
    double v = 0; int e = 0;
    if (t[0] == '=') {
        e = ad_auswerten(t + 1, 0, &v, zelle_wert, 0);
    } else {
        const char* ende; double d = w_strtod_ex(t, &ende, 1);
        while (*ende == ' ') ende++;
        if (ende != t && *ende == 0) v = d; else istext[z][s] = 1;
    }
    wert[z][s] = v; fcode[z][s] = (uint8_t)e;
    zustand[z][s] = e ? 3 : 2;
}

/* f: 0 ok, -1 leer, >0 Fehlercode */
static double zelle_wert(void* u, int s, int z, int* f) {
    if (s < 0 || s >= SPALTEN || z < 0 || z >= ZEILEN) { *f = AD_NAME; return 0; }
    if (zustand[z][s] == 1 || rech_tiefe > 100) { *f = AD_ZIRKEL; return 0; }
    rech_tiefe++;
    zelle_berechnen(s, z);
    rech_tiefe--;
    if (zustand[z][s] == 3) { *f = fcode[z][s] ? fcode[z][s] : AD_SYNTAX; return 0; }
    if (!zelle[z][s][0]) { *f = -1; return 0; }
    if (istext[z][s]) { *f = -1; return 0; }          /* Text zaehlt wie leer */
    *f = 0;
    return wert[z][s];
}

/* ── Anzeige ───────────────────────────────────────────────────────── */
static void spalten_name(char* b, int s) { b[0] = (char)('A' + s); b[1] = 0; }

static void zell_text(char* out, int s, int z, int* rechts, uint32_t* farbe) {
    out[0] = 0; *rechts = 0; *farbe = COLOR_BLACK;
    if (!zelle[z][s][0]) return;
    zelle_berechnen(s, z);
    if (zustand[z][s] == 3) {
        const char* m = fcode[z][s] == AD_DIV0 ? "#DIV/0" : fcode[z][s] == AD_ZIRKEL ? "#ZIRKEL" : fcode[z][s] == AD_NAME ? "#NAME" : "#FEHLER";
        int i = 0; while (m[i]) { out[i] = m[i]; i++; } out[i] = 0; *farbe = COLOR_RED; *rechts = 1; return;
    }
    if (istext[z][s]) { int i = 0; while (zelle[z][s][i] && i < 9) { out[i] = zelle[z][s][i]; i++; } out[i] = 0; return; }
    w_dtoa(out, wert[z][s], 4, 1);
    if (w_fabs(wert[z][s]) >= 1e9) w_dtoa(out, wert[z][s], 2, 1);
    int l = 0; while (out[l]) l++;
    if (l > 9) { w_dtoa(out, wert[z][s], 1, 1); }
    *rechts = 1;
}

static void knopf(int x, int y, int w, const char* t) { wg_fenster_setzen(win); wg_knopf(x, y, (uint32_t)w, 22, t, 0, 1); }

static void zeichnen(void) {
    gfx_fill_rect(win, 0, 0, KLIENT_B, KLIENT_H, COLOR_WHITE);
    /* Leiste */
    gfx_fill_rect(win, 0, 0, KLIENT_B, LEISTE_H, COLOR_GREY);
    knopf(4, 3, 54, "Neu");
    knopf(62, 3, 74, "Oeffnen");
    knopf(140, 3, 90, "Speichern");
    gfx_draw_text(win, 240, 7, veraendert ? "(geaendert)" : "", COLOR_DARK_GREY);
    gfx_draw_text(win, 340, 7, meldung, COLOR_NAVY);
    /* Formelzeile */
    char nm[8]; spalten_name(nm, sel_s);
    char ref[12]; int p = 0; ref[p++] = nm[0];
    { char z[8]; sp_zahl(z, sel_z + 1); for (int i = 0; z[i]; i++) ref[p++] = z[i]; ref[p] = 0; }
    gfx_fill_rect(win, 4, 30, 56, 22, COLOR_WHITE); gfx_draw_bevel(win, 4, 30, 56, 22, 0);
    gfx_draw_text(win, 10, 33, ref, COLOR_BLACK);
    zeiger_bereich(64, 30, KLIENT_B - 70, 22, ZG_TEXT);                                       /* Formelzeile */
    zeiger_bereich(KOPF_B, LEISTE_H + KOPF_H, SICHT_S * ZB, SICHT_Z * ZH, ZG_FADENKREUZ);     /* Zellen */
    gfx_fill_rect(win, 64, 30, KLIENT_B - 70, 22, COLOR_WHITE); gfx_draw_bevel(win, 64, 30, KLIENT_B - 70, 22, 0);
    char zeile[ZELL_LEN + 100]; int n = 0;
    if (modus) {
        const char* l = modus == 1 ? "Oeffnen: " : "Speichern: ";
        while (*l) zeile[n++] = *l++;
        for (int i = 0; i < plen; i++) zeile[n++] = pfad[i];
        zeile[n++] = '_';
    } else if (editiert) {
        for (int i = 0; i < elen; i++) zeile[n++] = eingabe[i];
        zeile[n++] = '_';
    } else {
        for (int i = 0; zelle[sel_z][sel_s][i] && n < ZELL_LEN; i++) zeile[n++] = zelle[sel_z][sel_s][i];
    }
    zeile[n] = 0;
    gfx_draw_text(win, 70, 33, zeile, COLOR_BLACK);
    /* Kopf */
    int y0 = LEISTE_H;
    gfx_fill_rect(win, 0, y0, KLIENT_B, KOPF_H, COLOR_GREY);
    gfx_fill_rect(win, 0, y0, KOPF_B, KLIENT_H - y0, COLOR_GREY);
    for (int i = 0; i < SICHT_S; i++) {
        int s = off_s + i; if (s >= SPALTEN) break;
        char b[2]; spalten_name(b, s);
        gfx_draw_bevel(win, KOPF_B + i * ZB, y0, ZB, KOPF_H, 1);
        gfx_draw_text(win, KOPF_B + i * ZB + ZB / 2 - 4, y0 + 1, b, s == sel_s ? COLOR_NAVY : COLOR_BLACK);
    }
    for (int j = 0; j < SICHT_Z; j++) {
        int z = off_z + j; if (z >= ZEILEN) break;
        char b[8]; sp_zahl(b, z + 1);
        int y = y0 + KOPF_H + j * ZH;
        gfx_draw_bevel(win, 0, y, KOPF_B, ZH, 1);
        gfx_draw_text(win, 4, y + 1, b, z == sel_z ? COLOR_NAVY : COLOR_BLACK);
    }
    /* Zellen */
    for (int j = 0; j < SICHT_Z; j++) {
        int z = off_z + j; if (z >= ZEILEN) break;
        for (int i = 0; i < SICHT_S; i++) {
            int s = off_s + i; if (s >= SPALTEN) break;
            int x = KOPF_B + i * ZB, y = y0 + KOPF_H + j * ZH;
            gfx_draw_rect(win, x, y, ZB + 1, ZH + 1, rgb(210, 210, 210));
            char t[24]; int rechts; uint32_t f;
            zell_text(t, s, z, &rechts, &f);
            if (zelle_markiert(s, z) && !(s == sel_s && z == sel_z)) { gfx_fill_rect(win, x + 1, y + 1, ZB - 1, ZH - 1, COLOR_NAVY); f = COLOR_WHITE; }
            if (t[0]) {
                int l = 0; while (t[l]) l++;
                gfx_draw_text(win, rechts ? x + ZB - 4 - l * 8 : x + 3, y + 1, t, f);
            }
        }
    }
    /* Auswahlrahmen */
    if (sel_s >= off_s && sel_s < off_s + SICHT_S && sel_z >= off_z && sel_z < off_z + SICHT_Z) {
        int x = KOPF_B + (sel_s - off_s) * ZB, y = y0 + KOPF_H + (sel_z - off_z) * ZH;
        gfx_draw_rect(win, x, y, ZB + 1, ZH + 1, COLOR_NAVY);
        gfx_draw_rect(win, x + 1, y + 1, ZB - 1, ZH - 1, COLOR_NAVY);
    }
    /* Fuss: Wert der Auswahl */
    int yf = y0 + KOPF_H + SICHT_Z * ZH + 2;
    gfx_fill_rect(win, 0, yf, KLIENT_B, 18, COLOR_GREY);
    zelle_berechnen(sel_s, sel_z);
    if (zelle[sel_z][sel_s][0] && zustand[sel_z][sel_s] == 2 && !istext[sel_z][sel_s]) {
        char b[40] = "Wert: "; w_dtoa(b + 6, wert[sel_z][sel_s], 8, 1);
        gfx_draw_text(win, 6, yf + 1, b, COLOR_BLACK);
    } else if (zustand[sel_z][sel_s] == 3) gfx_draw_text(win, 6, yf + 1, "Fehler in der Formel", COLOR_RED);
    gfx_draw_text(win, 300, yf + 1, "Enter: uebernehmen  Esc: abbrechen", COLOR_DARK_GREY);
}

/* ── Bearbeiten ────────────────────────────────────────────────────── */
static void sichtbar_machen(void) {
    if (sel_s < off_s) off_s = sel_s;
    if (sel_s >= off_s + SICHT_S) off_s = sel_s - SICHT_S + 1;
    if (sel_z < off_z) off_z = sel_z;
    if (sel_z >= off_z + SICHT_Z) off_z = sel_z - SICHT_Z + 1;
}

static void zelle_setzen(int s, int z, const char* t, int l) {
    if (l > ZELL_LEN - 1) l = ZELL_LEN - 1;
    for (int i = 0; i < l; i++) zelle[z][s][i] = t[i];
    zelle[z][s][l] = 0;
    neu_rechnen(); veraendert = 1;
}

static char tsv[ZEILEN * SPALTEN > 0 ? 65537 : 1];
/* Bereich (Formeln/Texte roh, Spalten mit Tab, Zeilen mit \n) in die systemweite Ablage */
static int bereich_kopieren(void) {
    int s0 = ank_s < sel_s ? ank_s : sel_s, s1 = ank_s < sel_s ? sel_s : ank_s;
    int z0 = ank_z < sel_z ? ank_z : sel_z, z1 = ank_z < sel_z ? sel_z : ank_z;
    int n = 0;
    for (int z = z0; z <= z1; z++) {
        for (int s = s0; s <= s1; s++) {
            for (int i = 0; zelle[z][s][i] && n < 65000; i++) { char c = zelle[z][s][i]; tsv[n++] = (c == '\t' || c == '\n') ? ' ' : c; }
            if (s < s1 && n < 65000) tsv[n++] = '\t';
        }
        if (z < z1 && n < 65000) tsv[n++] = '\n';
    }
    tsv[n] = 0; zwischenablage_text_setzen(tsv); return 1;
}
static void bereich_leeren(void) {
    int s0 = ank_s < sel_s ? ank_s : sel_s, s1 = ank_s < sel_s ? sel_s : ank_s;
    int z0 = ank_z < sel_z ? ank_z : sel_z, z1 = ank_z < sel_z ? sel_z : ank_z;
    for (int z = z0; z <= z1; z++) for (int s = s0; s <= s1; s++) zelle[z][s][0] = 0;
    neu_rechnen(); veraendert = 1;
}
/* Einfuegen ab der linken oberen Ecke des Bereichs; Formeln werden unveraendert uebernommen (Bezuege werden NICHT verschoben).
 * Text ohne Tabulatoren: ein Eintrag je Zeile. */
static int bereich_einfuegen(void) {
    int n = zwischenablage_text_lesen(tsv, 65536);
    if (n <= 0) return 0;
    tsv[n] = 0;
    int s0 = ank_s < sel_s ? ank_s : sel_s, z0 = ank_z < sel_z ? ank_z : sel_z;
    int s = s0, z = z0, l = 0, maxs = s0, maxz = z0;
    char feld[ZELL_LEN];
    for (int i = 0; i <= n; i++) {
        char c = i < n ? tsv[i] : '\n';
        if (c == '\r') continue;
        if (c == '\t' || c == '\n') {
            if (i == n && l == 0 && z > z0) break;           /* abschliessender Zeilenumbruch */
            if (z < ZEILEN && s < SPALTEN) {
                for (int k = 0; k < l; k++) zelle[z][s][k] = feld[k];
                zelle[z][s][l] = 0;
                if (s > maxs) maxs = s; if (z > maxz) maxz = z;
            }
            l = 0;
            if (c == '\t') s++; else { s = s0; z++; }
            continue;
        }
        if (l < ZELL_LEN - 1) feld[l++] = c;
    }
    ank_s = s0; ank_z = z0; sel_s = maxs; sel_z = maxz;
    neu_rechnen(); veraendert = 1; return 1;
}

static void meld(const char* m) { int i = 0; while (m[i] && i < 63) { meldung[i] = m[i]; i++; } meldung[i] = 0; }

static void alles_leeren(void) {
    for (int z = 0; z < ZEILEN; z++) for (int s = 0; s < SPALTEN; s++) zelle[z][s][0] = 0;
    neu_rechnen(); sel_s = sel_z = ank_s = ank_z = off_s = off_z = 0; veraendert = 0;
}

/* ── CSV ───────────────────────────────────────────────────────────── */
static char dateipuffer[131072];   /* max. 128 KB CSV */

static int csv_speichern(void) {
    int fd = file_open(pfad);
    if (fd < 0) {
        if (file_create(pfad) != 0) return -1;
        fd = file_open(pfad);
        if (fd < 0) return -1;
    }
    int letzte_z = -1, letzte_s = -1;
    for (int z = 0; z < ZEILEN; z++) for (int s = 0; s < SPALTEN; s++)
        if (zelle[z][s][0]) {
            if (z > letzte_z) letzte_z = z;
            if (s > letzte_s) letzte_s = s;
        }
    int n = 0;
    for (int z = 0; z <= letzte_z; z++) {
        for (int s = 0; s <= letzte_s; s++) {
            const char* t = zelle[z][s];
            int quote = 0; for (int i = 0; t[i]; i++) if (t[i] == ';' || t[i] == '"') quote = 1;
            if (quote) dateipuffer[n++] = '"';
            for (int i = 0; t[i] && n < (int)sizeof(dateipuffer) - 8; i++) { if (t[i] == '"') dateipuffer[n++] = '"'; dateipuffer[n++] = t[i]; }
            if (quote) dateipuffer[n++] = '"';
            if (s < letzte_s) dateipuffer[n++] = ';';
        }
        dateipuffer[n++] = '\n';
        if (n > (int)sizeof(dateipuffer) - 400) break;
    }
    int ok = (file_write(fd, dateipuffer, (size_t)n) == n);
    file_close(fd);
    return ok ? 0 : -2;
}

static int csv_oeffnen(void) {
    int fd = file_open(pfad);
    if (fd < 0) return -1;
    int n = file_read(fd, dateipuffer, sizeof(dateipuffer) - 1);
    file_close(fd);
    if (n < 0) return -2;
    dateipuffer[n] = 0;
    alles_leeren();
    int z = 0, s = 0, l = 0, inq = 0; char feld[ZELL_LEN];
    for (int i = 0; i <= n; i++) {
        char c = i < n ? dateipuffer[i] : '\n';
        if (inq) {
            if (c == '"') { if (dateipuffer[i + 1] == '"') { if (l < ZELL_LEN - 1) feld[l++] = '"'; i++; } else inq = 0; }
            else if (l < ZELL_LEN - 1) feld[l++] = c;
            continue;
        }
        if (c == '"' && l == 0) { inq = 1; continue; }
        if (c == ';' || c == '\n' || c == '\r') {
            if (c == '\r' && dateipuffer[i + 1] == '\n') continue;
            if (z < ZEILEN && s < SPALTEN) {
                for (int k = 0; k < l; k++) zelle[z][s][k] = feld[k];
                zelle[z][s][l] = 0;
            }
            l = 0;
            if (c == ';') s++; else { s = 0; z++; }
            continue;
        }
        if (l < ZELL_LEN - 1) feld[l++] = c;
    }
    neu_rechnen(); veraendert = 0;
    return 0;
}

static void commit(void) {
    zelle_setzen(sel_s, sel_z, eingabe, elen);
    editiert = 0; elen = 0;
}

static void bewegen(int ds, int dz) {
    sel_s += ds; sel_z += dz;
    int erw = (mods_jetzt & MOD_SHIFT) != 0;
    if (sel_s < 0) sel_s = 0;
    if (sel_s >= SPALTEN) sel_s = SPALTEN - 1;
    if (sel_z < 0) sel_z = 0;
    if (sel_z >= ZEILEN) sel_z = ZEILEN - 1;
    if (!erw) { ank_s = sel_s; ank_z = sel_z; }
    sichtbar_machen();
}

static void taste(int c) {
    meldung[0] = 0;
    if (modus) {
        if (c == 27) modus = 0;
        else if (c == '\n' || c == '\r') {
            pfad[plen] = 0;
            int r = modus == 1 ? csv_oeffnen() : csv_speichern();
            if (r == 0) { meld(modus == 1 ? "Geoeffnet." : "Gespeichert."); if (modus == 2) veraendert = 0; }
            else meld(r == -1 ? (modus == 1 ? "Datei nicht gefunden!" : "Datei nicht anlegbar!") : "Dateifehler!");
            modus = 0;
        }
        else if (c == '\b') { if (plen > 0) plen--; }
        else if (c >= 32 && c < 127 && plen < 78) pfad[plen++] = (char)c;
        dirty = 1; return;
    }
    if (editiert && (mods_jetzt & MOD_STRG) && (c == 'v' || c == 'V' || c == 'c' || c == 'C' || c == 'x' || c == 'X' || c == 'a' || c == 'A')) {
        int k = c | 32;
        if (k == 'v') { char t[ZELL_LEN]; int n = zwischenablage_text_lesen(t, ZELL_LEN - 1); for (int i = 0; i < n && t[i] != '\n' && t[i] != '\r' && elen < ZELL_LEN - 1; i++) if (t[i] >= 32) eingabe[elen++] = t[i]; }
        else if (k == 'c' || k == 'x') { eingabe[elen] = 0; zwischenablage_text_setzen(eingabe); if (k == 'x') elen = 0; }
        dirty = 1; return;
    }
    if (editiert) {
        if (c == '\n' || c == '\r') { commit(); bewegen(0, 1); }
        else if (c == '\t') { commit(); bewegen(1, 0); }
        else if (c == 27) { editiert = 0; elen = 0; }
        else if (c == '\b') { if (elen > 0) elen--; }
        else if (c >= 32 && c < 127 && elen < ZELL_LEN - 1) eingabe[elen++] = (char)c;
        dirty = 1; return;
    }
    if (mods_jetzt & MOD_STRG) {
        int k = c >= 'A' && c <= 'Z' ? c + 32 : c;
        if (k == 'a') { ank_s = ank_z = 0; sel_s = SPALTEN - 1; sel_z = ZEILEN - 1; dirty = 1; return; }
        if (k == 'c') { bereich_kopieren(); meld("Kopiert."); dirty = 1; return; }
        if (k == 'x') { bereich_kopieren(); bereich_leeren(); meld("Ausgeschnitten."); dirty = 1; return; }
        if (k == 'v') { meld(bereich_einfuegen() ? "Eingefuegt." : "Die Zwischenablage ist leer."); dirty = 1; return; }
    }
    if (c == KEY_LINKS) bewegen(-1, 0);
    else if (c == KEY_RECHTS) bewegen(1, 0);
    else if (c == KEY_HOCH) bewegen(0, -1);
    else if (c == KEY_RUNTER) bewegen(0, 1);
    else if (c == 0x0B) bewegen(0, -SICHT_Z);          /* Bild auf */
    else if (c == 0x0C) bewegen(0, SICHT_Z);           /* Bild ab */
    else if (c == '\t') bewegen(1, 0);
    else if (c == '\n' || c == '\r') { /* Bearbeiten der vorhandenen Zelle */
        editiert = 1; elen = 0;
        for (int i = 0; zelle[sel_z][sel_s][i]; i++) eingabe[elen++] = zelle[sel_z][sel_s][i];
    }
    else if (c == 127 || c == 0x7F || c == '\b') { bereich_leeren(); }
    else if (c >= 32 && c < 127) { ank_s = sel_s; ank_z = sel_z; editiert = 1; elen = 0; eingabe[elen++] = (char)c; }
    dirty = 1;
}

static int ziehen = 0;
static void ziehen_bis(int x, int y) {
    int y0 = LEISTE_H + KOPF_H;
    if (x < KOPF_B) x = KOPF_B;
    if (y < y0) y = y0;
    int s = off_s + (x - KOPF_B) / ZB, z = off_z + (y - y0) / ZH;
    if ((x - KOPF_B) / ZB >= SICHT_S) s = off_s + SICHT_S - 1;
    if ((y - y0) / ZH >= SICHT_Z) z = off_z + SICHT_Z - 1;
    if (s >= SPALTEN) s = SPALTEN - 1; if (z >= ZEILEN) z = ZEILEN - 1;
    if (s != sel_s || z != sel_z) { sel_s = s; sel_z = z; dirty = 1; }
}

static void klick(int x, int y) {
    meldung[0] = 0;
    if (y < 28) {
        if (y >= 3 && y < 25) {
            if (x >= 4 && x < 58) { alles_leeren(); meld("Neue Tabelle."); }
            else if (x >= 62 && x < 136) { modus = 1; }
            else if (x >= 140 && x < 230) { modus = 2; }
        }
        return;
    }
    if (editiert) { commit(); }
    int y0 = LEISTE_H + KOPF_H;
    if (y >= y0 && x >= KOPF_B) {
        int s = off_s + (x - KOPF_B) / ZB, z = off_z + (y - y0) / ZH;
        if (s < SPALTEN && z < ZEILEN && (y - y0) / ZH < SICHT_Z && (x - KOPF_B) / ZB < SICHT_S) {
            sel_s = s; sel_z = z;
            if (!(modifiers() & MOD_SHIFT)) { ank_s = s; ank_z = z; }
            ziehen = 1;
        }
    }
}

void _start(void) {
    win = win_create("Tabellenkalkulation", 40, 20, KLIENT_B + 6, KLIENT_H + 24);
    if (win < 0) sys_exit();
    {   static const struct menue_eintrag M[] = { { "Alles markieren", 'a', 1, MENUE_AKTIV }, { "Kopieren", 'c', 1, MENUE_AKTIV }, { "Ausschneiden", 'x', 1, MENUE_AKTIV }, { "Einfuegen", 'v', 1, MENUE_AKTIV } };
        win_menue(win, M, 4); }
    alles_leeren();
    /* kleines Beispiel */
    zelle_setzen(0, 0, "Posten", 6); zelle_setzen(1, 0, "Betrag", 6);
    zelle_setzen(0, 1, "Miete", 5); zelle_setzen(1, 1, "450", 3);
    zelle_setzen(0, 2, "Strom", 5); zelle_setzen(1, 2, "35.5", 4);
    zelle_setzen(0, 3, "Summe", 5); zelle_setzen(1, 3, "=summe(B2:B3)", 13);
    veraendert = 0;
    struct event e;
    int laeuft = 1;
    while (laeuft) {
        evt_wait(&e);
        do {
            if (e.type == EVT_CLOSE) laeuft = 0;
            else if (e.type == EVT_REDRAW) dirty = 1;
            else if (e.type == EVT_KEY) { mods_jetzt = e.param2; taste(e.param1); mods_jetzt = 0; }
            else if (e.type == EVT_MOVE) { if (ziehen && mouse_left_held()) ziehen_bis(e.param1, e.param2); else ziehen = 0; }
            else if (e.type == EVT_CLICK) { klick(e.param1, e.param2); dirty = 1; }
            else if (e.type == EVT_SCROLL) {   /* Mausrad: 3 Zeilen je Raste, mit Shift 1 Spalte */
                if (e.param2 & MOD_SHIFT) {
                    off_s += e.param1; if (off_s > SPALTEN - SICHT_S) off_s = SPALTEN - SICHT_S; if (off_s < 0) off_s = 0;
                } else {
                    off_z += e.param1 * 3; if (off_z > ZEILEN - SICHT_Z) off_z = ZEILEN - SICHT_Z; if (off_z < 0) off_z = 0;
                }
                dirty = 1;
            }
        } while (evt_poll(&e));
        if (dirty) { zeichnen(); dirty = 0; }
    }
    win_destroy(win);
    sys_exit();
}
