/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
/*
 * regedit.c — Registrierungs-Editor fuer Win95OS (siehe REGISTRY_STATUS.md, kernel/registry.h).
 *
 * Links der Schluesselbaum (HKEY_LOCAL_MACHINE, HKEY_CURRENT_USER), rechts die Werte des gewaehlten Schluessels.
 * Bedienung: Pfeile (Baum: Rechts/Links klappt auf/zu), Tab wechselt zwischen Baum und Liste, Enter bearbeitet,
 * Entf loescht, F2 benennt um, F3 sucht weiter, Strg+F sucht, F5 liest neu, Doppelklick im Baum klappt auf/zu.
 * .REG-Dateien: Export schreibt den gewaehlten Zweig, Import liest Textdateien im Windows-Format (ASCII/UTF-8).
 * Unterhalb von ...\Win95OS\Einstellungen stehen die Einstellungsdateien des Systems als Schluessel (blau):
 * Aenderungen dort gehen direkt in die jeweilige Datei und wirken meist beim naechsten Start des Programms.
 */
#include "w95lib.h"
#include "widgets.h"
#include "framebuffer_user.h"
#include "dateidialog.h"

#define W_KLIENT 760
#define H_KLIENT 440
#define Z_H 16                      /* Zeilenhoehe */
#define Y_TOOL 0
#define Y_ADR 30
#define Y_PANE 52
#define Y_STATUS (H_KLIENT - 20)
#define BAUM_B 236
#define LIST_X (BAUM_B + 4)
#define KOPF_H 18

#define MAX_KNOTEN 2000
#define MAX_WERTE 512
#define PFAD_MAX 512
#define FELD_MAX 1100

#define COL_BAUM_BG COLOR_WHITE
#define COL_SEL     0x00000080
#define COL_VIRT    0x00000090

/* ── Datenhaltung ─────────────────────────────────────────────────── */
struct knoten { char name[REG_MAX_NAME + 1]; int16_t tiefe; uint8_t offen, kinder, virt; };
/* Grosse Felder kommen per sys_alloc(): Code und feste Daten muessen unter 0x600000 enden (siehe Makefile). */
static struct knoten* kn;
static int kn_n = 0;
static int kn_sel = 0, kn_oben = 0;

struct wert { char name[REG_MAX_NAME + 1]; uint32_t typ, len; char vorschau[96]; };
static struct wert* wl;
static int wl_n = 0, wl_sel = -1, wl_oben = 0;

static int win;
static int fokus = 0;              /* 0 Baum, 1 Liste */
static int dirty = 1;
static char meldung[120] = "";
static int meldung_fehler = 0;

static uint8_t datenpuf[REG_MAX_DATEN + 16];

static void* hole(uint32_t bytes) { return sys_alloc((bytes + 4095u) / 4096u); }
static char* ex_text;                 /* Zwischenpuffer des Exports (REG_MAX_DATEN + 1) */

/* ── Hilfsfunktionen ──────────────────────────────────────────────── */
static int slen(const char* s) { int n = 0; while (s[n]) n++; return n; }
static void skopie(char* d, const char* s, int max) { int i = 0; while (s[i] && i < max - 1) { d[i] = s[i]; i++; } d[i] = 0; }
static char gross(char c) { return (c >= 'a' && c <= 'z') ? (char)(c - 32) : c; }
static int ci_enthaelt(const char* heu, const char* nadel) {
    int n = slen(nadel);
    if (!n) return 1;
    for (int i = 0; heu[i]; i++) {
        int j = 0; while (j < n && heu[i + j] && gross(heu[i + j]) == gross(nadel[j])) j++;
        if (j == n) return 1;
    }
    return 0;
}
static int ci_gleich(const char* a, const char* b) { for (;; a++, b++) { if (gross(*a) != gross(*b)) return 0; if (!*a) return 1; } }
static void sanhang(char* d, const char* s, int max) { int n = slen(d); skopie(d + n, s, max - n); }
static int zahl_text(char* out, uint32_t v) {
    char t[12]; int n = 0, p = 0;
    if (!v) t[n++] = '0';
    while (v) { t[n++] = (char)('0' + v % 10); v /= 10; }
    while (n) out[p++] = t[--n];
    out[p] = 0; return p;
}
static const char HX[] = "0123456789ABCDEF";

static void meld(const char* m, int fehler) { skopie(meldung, m, sizeof meldung); meldung_fehler = fehler; }
static const char* fehlertext(int r) {
    switch (r) {
        case REG_E_NICHT_GEFUNDEN: return "Nicht gefunden.";
        case REG_E_ZUGRIFF:        return "Kein Zugriff (nur Administratoren duerfen HKLM aendern).";
        case REG_E_UNGUELTIG:      return "Ungueltiger Name, Pfad oder Wert.";
        case REG_E_VOLL:           return "Grenze erreicht (zu viele Schluessel/Werte oder zu gross).";
        case REG_E_VORHANDEN:      return "Existiert bereits.";
        case REG_E_GESCHUETZT:     return "Geschuetzt - so nicht aenderbar.";
        case REG_E_KLEIN:          return "Puffer zu klein.";
        case REG_E_SPEICHERN:      return "Geaendert, aber die Datei liess sich nicht schreiben!";
        case REG_E_NICHT_LEER:     return "Der Schluessel hat Unterschluessel.";
        default:                   return "Fehler.";
    }
}
static const char* typname(uint32_t t) {
    switch (t) {
        case REG_NONE: return "REG_NONE"; case REG_SZ: return "REG_SZ"; case REG_EXPAND_SZ: return "REG_EXPAND_SZ";
        case REG_BINARY: return "REG_BINARY"; case REG_DWORD: return "REG_DWORD"; case REG_MULTI_SZ: return "REG_MULTI_SZ";
        case REG_QWORD: return "REG_QWORD"; default: return "REG_?";
    }
}

/* ── Pfade ────────────────────────────────────────────────────────── */
static int pfad_von(int i, char* out, int max) {
    /* Pfad des Knotens i: Vorfahren sind die jeweils letzten Knoten mit kleinerer Tiefe davor */
    int idx[40], n = 0, t = kn[i].tiefe;
    idx[n++] = i;
    for (int j = i - 1; j >= 0 && t > 0; j--) if (kn[j].tiefe < t) { t = kn[j].tiefe; if (n < 40) idx[n++] = j; }
    out[0] = 0; int p = 0;
    for (int k = n - 1; k >= 0; k--) {
        int l = slen(kn[idx[k]].name);
        if (p + l + 2 >= max) return -1;
        if (k != n - 1) out[p++] = '\\';
        for (int q = 0; q < l; q++) out[p++] = kn[idx[k]].name[q];
        out[p] = 0;
    }
    return p;
}

/* ── Baum ─────────────────────────────────────────────────────────── */
static void kn_setze(struct knoten* k, const char* name, int tiefe) {
    skopie(k->name, name, sizeof k->name); k->tiefe = (int16_t)tiefe; k->offen = 0; k->kinder = 0; k->virt = 0;
}
static void kn_pruefe(int i) {                   /* Kinderzahl und Spiegelung bestimmen */
    char p[PFAD_MAX]; uint32_t nk = 0, nw = 0;
    if (pfad_von(i, p, sizeof p) < 0) return;
    kn[i].kinder = 0; kn[i].virt = 0;
    if (reg_key_info(p, &nk, &nw) == REG_OK) { kn[i].kinder = nk > 0; }
    kn[i].virt = (uint8_t)reg_key_virtuell(p);
}
static void baum_start(void) {
    kn_n = 2;
    kn_setze(&kn[0], "HKEY_LOCAL_MACHINE", 0);
    kn_setze(&kn[1], "HKEY_CURRENT_USER", 0);
    kn_pruefe(0); kn_pruefe(1);
    kn[0].kinder = kn[1].kinder = 1;
    kn_sel = 0; kn_oben = 0;
}
static void kn_sortieren(int von, int n) {
    for (int i = 1; i < n; i++) {
        struct knoten t = kn[von + i]; int j = i - 1;
        while (j >= 0) {
            const char *a = kn[von + j].name, *b = t.name; int c = 0;
            for (int q = 0; ; q++) { char x = gross(a[q]), y = gross(b[q]); if (x != y) { c = x > y ? 1 : -1; break; } if (!x) break; }
            if (c <= 0) break;
            kn[von + j + 1] = kn[von + j]; j--;
        }
        kn[von + j + 1] = t;
    }
}
static int aufklappen(int i) {
    if (kn[i].offen) return 0;
    char p[PFAD_MAX];
    if (pfad_von(i, p, sizeof p) < 0) return -1;
    struct knoten* kopf = &kn[i];
    int tiefe = kopf->tiefe + 1, n = 0;
    static struct knoten neu_k[1];          /* nur als Platzhalter fuer die Groessenpruefung */
    (void)neu_k;
    /* Kinder hinter i einfuegen: erst Platz schaffen (Obergrenze pruefen), dann einzeln fuellen */
    uint32_t anz = 0, w = 0;
    if (reg_key_info(p, &anz, &w) != REG_OK) { kopf->kinder = 0; return -1; }
    if (anz == 0) { kopf->kinder = 0; return 0; }
    if (kn_n + (int)anz > MAX_KNOTEN) { meld("Zu viele Knoten - bitte erst andere Zweige schliessen.", 1); return -1; }
    for (int j = kn_n - 1; j > i; j--) kn[j + (int)anz] = kn[j];
    for (uint32_t q = 0; q < anz; q++) {
        char nm[REG_MAX_NAME + 1];
        if (reg_key_enum(p, q, nm, sizeof nm) != REG_OK) break;
        kn_setze(&kn[i + 1 + n], nm, tiefe); n++;
    }
    if (n < (int)anz) {                      /* weniger geliefert als gemeldet: Luecke schliessen */
        for (int j = i + 1 + (int)anz; j < kn_n + (int)anz; j++) kn[j - ((int)anz - n)] = kn[j];
    }
    kn_n += n;
    kn_sortieren(i + 1, n);
    for (int q = 0; q < n; q++) kn_pruefe(i + 1 + q);
    kn[i].offen = 1;
    return 0;
}
static void zuklappen(int i) {
    if (!kn[i].offen) return;
    int j = i + 1; while (j < kn_n && kn[j].tiefe > kn[i].tiefe) j++;
    int weg = j - (i + 1);
    for (int q = j; q < kn_n; q++) kn[q - weg] = kn[q];
    kn_n -= weg;
    kn[i].offen = 0;
    if (kn_sel > i) kn_sel = i;
}

/* ── Werteliste ───────────────────────────────────────────────────── */
static void vorschau_bauen(struct wert* w, const uint8_t* d, int hat_daten) {
    char* o = w->vorschau; o[0] = 0;
    if (!hat_daten) { o[0] = '('; zahl_text(o + 1, w->len); sanhang(o, " Bytes)", 96); return; }
    uint32_t n = w->len;
    if (w->typ == REG_SZ || w->typ == REG_EXPAND_SZ) {
        uint32_t q = 0; while (q < n && d[q] && q < 94) { o[q] = (d[q] >= 32 || d[q] == 0) ? (char)d[q] : '?'; q++; } o[q] = 0;
    } else if (w->typ == REG_MULTI_SZ) {
        uint32_t q = 0, p = 0; while (q < n && p < 92) { if (d[q] == 0) { if (q + 1 < n && d[q + 1] == 0) break; o[p++] = ' '; } else o[p++] = (char)d[q]; q++; } o[p] = 0;
    } else if (w->typ == REG_DWORD && n == 4) {
        uint32_t v = (uint32_t)d[0] | ((uint32_t)d[1] << 8) | ((uint32_t)d[2] << 16) | ((uint32_t)d[3] << 24);
        o[0] = '0'; o[1] = 'x'; for (int k = 0; k < 8; k++) o[2 + k] = HX[(v >> (28 - 4 * k)) & 15];
        o[10] = ' '; o[11] = '('; int p = 12 + zahl_text(o + 12, v); o[p] = ')'; o[p + 1] = 0;
    } else {
        uint32_t p = 0; for (uint32_t q = 0; q < n && p < 90; q++) { o[p++] = HX[d[q] >> 4]; o[p++] = HX[d[q] & 15]; o[p++] = ' '; } o[p] = 0;
        if (n > 30 && p >= 3) { o[p - 1] = '.'; }
    }
}
static void werte_laden(void) {
    wl_n = 0;
    if (kn_sel < 0 || kn_sel >= kn_n) return;
    char p[PFAD_MAX];
    if (pfad_von(kn_sel, p, sizeof p) < 0) return;
    uint8_t tmp[160];
    for (uint32_t i = 0; wl_n < MAX_WERTE; i++) {
        struct wert* w = &wl[wl_n]; uint32_t typ = 0, len = 0;
        int r = reg_wert_enum(p, i, w->name, sizeof w->name, &typ, tmp, sizeof tmp, &len);
        if (r != REG_OK && r != REG_E_KLEIN) break;
        w->typ = typ; w->len = len;
        vorschau_bauen(w, tmp, r == REG_OK);
        wl_n++;
    }
    if (wl_sel >= wl_n) wl_sel = wl_n - 1;
    if (wl_oben > wl_n) wl_oben = 0;
}
static void auswahl_neu(int i) {
    if (i < 0) i = 0;
    if (i >= kn_n) i = kn_n - 1;
    kn_sel = i; wl_sel = -1; wl_oben = 0;
    werte_laden();
}
static void sichtbar_baum(void) {
    int zeilen = (Y_STATUS - Y_PANE) / Z_H;
    if (kn_sel < kn_oben) kn_oben = kn_sel;
    if (kn_sel >= kn_oben + zeilen) kn_oben = kn_sel - zeilen + 1;
    if (kn_oben < 0) kn_oben = 0;
}
static void sichtbar_liste(void) {
    int zeilen = (Y_STATUS - Y_PANE - KOPF_H) / Z_H;
    if (wl_sel < wl_oben) wl_oben = wl_sel;
    if (wl_sel >= wl_oben + zeilen) wl_oben = wl_sel - zeilen + 1;
    if (wl_oben < 0) wl_oben = 0;
}

/* nach einer Aenderung am Schluessel i: dessen Kinder neu einlesen */
static void erneuern(int i) {
    int war_offen = kn[i].offen;
    zuklappen(i);
    kn_pruefe(i);
    if (war_offen || kn[i].kinder) aufklappen(i);
    if (kn_sel >= kn_n) kn_sel = kn_n - 1;
}
static int eltern_von(int i) {
    for (int j = i - 1; j >= 0; j--) if (kn[j].tiefe < kn[i].tiefe) return j;
    return -1;
}

/* ── Dialoge ──────────────────────────────────────────────────────── */
enum { M_NORMAL = 0, M_TEXT, M_TYP, M_WERT, M_JANEIN, M_INFO };
static int modus = M_NORMAL;
static int ziel = 0;               /* was der Dialog bewirkt */
enum { Z_KEY_NEU = 1, Z_KEY_NAME, Z_WERT_NAME, Z_SUCHE, Z_KEY_DEL, Z_WERT_DEL, Z_IMPORT_OK };
static char dlg_titel[48], dlg_text[160], dlg_text2[160];
static char feld[FELD_MAX]; static int flen = 0;            /* Text-/Datenfeld */
static char feld2[REG_MAX_NAME + 2]; static int flen2 = 0;  /* Namensfeld im Wert-Dialog */
static int feld_frisch = 0;                                 /* erster Tastendruck ersetzt die Vorgabe */
static int feld_aktiv = 0;                                  /* im Wert-Dialog: 0 Name, 1 Daten */
static uint32_t dlg_typ = REG_SZ;
static int dlg_neu = 1;
static char dlg_alt[REG_MAX_NAME + 2];                      /* ursprünglicher Wertname */
static char such_text[96] = "";
static char treffer_pfad[PFAD_MAX] = ""; static int treffer_wert = -1;

static void dlg_text_start(int z, const char* titel, const char* frage, const char* vorgabe) {
    ziel = z; modus = M_TEXT; skopie(dlg_titel, titel, sizeof dlg_titel); skopie(dlg_text, frage, sizeof dlg_text);
    skopie(feld, vorgabe, sizeof feld); flen = slen(feld); feld_frisch = flen > 0;
}
static void dlg_janein(int z, const char* titel, const char* frage) {
    dlg_text2[0] = 0;
    ziel = z; modus = M_JANEIN; skopie(dlg_titel, titel, sizeof dlg_titel); skopie(dlg_text, frage, sizeof dlg_text);
}

/* Daten <-> Text */
static int hexw(char c) { if (c >= '0' && c <= '9') return c - '0'; if (c >= 'a' && c <= 'f') return c - 'a' + 10; if (c >= 'A' && c <= 'F') return c - 'A' + 10; return -1; }
static int text_zu_zahl(const char* s, uint64_t* out) {
    uint64_t v = 0; int n = 0; while (*s == ' ') s++;
    if (s[0] == '0' && (s[1] == 'x' || s[1] == 'X')) {
        s += 2; for (; hexw(*s) >= 0; s++, n++) { if (n >= 16) return -1; v = (v << 4) | (uint64_t)hexw(*s); }
    } else for (; *s >= '0' && *s <= '9'; s++, n++) { if (n >= 20) return -1; v = v * 10 + (uint64_t)(*s - '0'); }
    while (*s == ' ') s++;
    if (*s || !n) return -1;
    *out = v; return 0;
}
static int daten_aus_text(uint32_t typ, const char* t, uint8_t* d, uint32_t* len) {
    int n = slen(t);
    if (typ == REG_SZ || typ == REG_EXPAND_SZ) { for (int i = 0; i <= n; i++) d[i] = (uint8_t)t[i]; *len = (uint32_t)n + 1; return 0; }
    if (typ == REG_DWORD || typ == REG_QWORD) {
        uint64_t v; if (text_zu_zahl(t, &v)) return -1;
        if (typ == REG_DWORD) { if (v > 0xFFFFFFFFull) return -1; for (int i = 0; i < 4; i++) d[i] = (uint8_t)(v >> (8 * i)); *len = 4; }
        else { for (int i = 0; i < 8; i++) d[i] = (uint8_t)(v >> (8 * i)); *len = 8; }
        return 0;
    }
    if (typ == REG_MULTI_SZ) {                 /* Zeilen durch '|' getrennt */
        uint32_t p = 0;
        for (int i = 0; i <= n; i++) {
            if (t[i] == '|' || t[i] == 0) { if (p == 0 || d[p - 1] != 0 || t[i] == '|') d[p++] = 0; }
            else d[p++] = (uint8_t)t[i];
        }
        if (p == 0 || d[p - 1] != 0) d[p++] = 0;
        d[p++] = 0;                             /* abschliessende Leerzeichenfolge */
        *len = p; return 0;
    }
    uint32_t p = 0; int hi = -1;               /* BINARY / NONE: Hex-Bytes */
    for (int i = 0; i < n; i++) {
        if (t[i] == ' ' || t[i] == ',') { if (hi >= 0) return -1; continue; }
        int h = hexw(t[i]); if (h < 0) return -1;
        if (hi < 0) hi = h; else { d[p++] = (uint8_t)((hi << 4) | h); hi = -1; }
    }
    if (hi >= 0) return -1;
    *len = p; return 0;
}
static void text_aus_daten(uint32_t typ, const uint8_t* d, uint32_t len, char* out, int max) {
    int p = 0; out[0] = 0;
    if (typ == REG_SZ || typ == REG_EXPAND_SZ) { while ((uint32_t)p < len && d[p] && p < max - 1) { out[p] = (char)d[p]; p++; } out[p] = 0; return; }
    if (typ == REG_DWORD || typ == REG_QWORD) {
        uint64_t v = 0; for (uint32_t i = 0; i < len && i < 8; i++) v |= (uint64_t)d[i] << (8 * i);
        char t[24]; int n = 0; if (!v) t[n++] = '0'; while (v) { t[n++] = (char)('0' + (int)(v % 10)); v /= 10; }
        while (n && p < max - 1) out[p++] = t[--n];
        out[p] = 0; return;
    }
    if (typ == REG_MULTI_SZ) {
        uint32_t q = 0; while (q < len && p < max - 2) {
            if (d[q] == 0) { if (q + 1 >= len || d[q + 1] == 0) break; out[p++] = '|'; } else out[p++] = (char)d[q];
            q++;
        }
        out[p] = 0; return;
    }
    for (uint32_t q = 0; q < len && p < max - 3; q++) { out[p++] = HX[d[q] >> 4]; out[p++] = HX[d[q] & 15]; out[p++] = ' '; }
    if (p) p--;
    out[p] = 0;
}

static void wert_dialog_start(int neu, uint32_t typ, const char* name) {
    modus = M_WERT; dlg_neu = neu; dlg_typ = typ; feld_aktiv = neu ? 0 : 1;
    skopie(feld2, name, sizeof feld2); flen2 = slen(feld2);
    skopie(dlg_alt, name, sizeof dlg_alt);
    feld[0] = 0; flen = 0;
}

/* Namen eines Wertes im Dialog: "" = (Standard) */
static void wert_bearbeiten_oeffnen(void) {
    if (wl_sel < 0 || wl_sel >= wl_n) return;
    char p[PFAD_MAX]; if (pfad_von(kn_sel, p, sizeof p) < 0) return;
    uint32_t typ = 0, len = 0;
    int r = reg_wert_lesen(p, wl[wl_sel].name, &typ, datenpuf, REG_MAX_DATEN, &len);
    if (r != REG_OK) { meld(fehlertext(r), 1); return; }
    wert_dialog_start(0, typ, wl[wl_sel].name);
    text_aus_daten(typ, datenpuf, len, feld, sizeof feld);
    flen = slen(feld);
    if (typ != REG_BINARY && typ != REG_NONE && typ != REG_SZ && typ != REG_EXPAND_SZ && typ != REG_DWORD && typ != REG_QWORD && typ != REG_MULTI_SZ) { modus = M_NORMAL; meld("Dieser Typ ist nicht bearbeitbar.", 1); return; }
    if ((typ == REG_BINARY || typ == REG_NONE) && len * 3 >= FELD_MAX) { modus = M_NORMAL; meld("Binaerwert zu gross zum Bearbeiten (max. 360 Bytes).", 1); return; }
    if ((typ == REG_SZ || typ == REG_EXPAND_SZ || typ == REG_MULTI_SZ) && (int)len >= FELD_MAX - 2) { modus = M_NORMAL; meld("Wert zu lang zum Bearbeiten.", 1); return; }
}

static void wert_uebernehmen(void) {
    char p[PFAD_MAX]; if (pfad_von(kn_sel, p, sizeof p) < 0) { modus = M_NORMAL; return; }
    uint32_t len = 0;
    feld[flen] = 0; feld2[flen2] = 0;
    if (daten_aus_text(dlg_typ, feld, datenpuf, &len)) { meld("Ungueltige Eingabe fuer diesen Typ.", 1); return; }
    int r;
    if (dlg_neu) {
        uint32_t t0, l0;
        if (reg_wert_lesen(p, feld2, &t0, datenpuf + 0, 0, &l0) != REG_E_NICHT_GEFUNDEN) {   /* gibt es schon */
            /* Datenpuffer wurde nicht veraendert (daten_len = 0), aber wir haben den Inhalt oben schon aufgebaut */
            meld("Ein Wert mit diesem Namen existiert bereits.", 1); return;
        }
        r = reg_wert_setzen(p, feld2, dlg_typ, datenpuf, len);
    } else {
        if (!ci_gleich(feld2, dlg_alt)) {
            r = reg_wert_umbenennen(p, dlg_alt, feld2);
            if (r != REG_OK) { meld(fehlertext(r), 1); return; }
        }
        r = reg_wert_setzen(p, feld2, dlg_typ, datenpuf, len);
    }
    modus = M_NORMAL;
    if (r != REG_OK) meld(fehlertext(r), 1); else meld("Wert gespeichert.", 0);
    int merk = wl_sel; werte_laden();
    for (int i = 0; i < wl_n; i++) if (ci_gleich(wl[i].name, feld2)) { wl_sel = i; merk = i; }
    wl_sel = merk; if (wl_sel >= 0) sichtbar_liste();
}

/* ── Navigation zu einem Pfad (fuer die Suche) ─────────────────────── */
static int navigiere(const char* pfad) {
    char teil[REG_MAX_NAME + 1]; int p = 0, ebene = 0, cur = -1;
    while (1) {
        int n = 0;
        while (pfad[p] && pfad[p] != '\\' && n < REG_MAX_NAME) teil[n++] = pfad[p++];
        teil[n] = 0;
        if (pfad[p] == '\\') p++;
        int fund = -1;
        if (ebene == 0) { for (int i = 0; i < kn_n; i++) if (kn[i].tiefe == 0 && ci_gleich(kn[i].name, teil)) { fund = i; break; } }
        else {
            if (cur < 0) return -1;
            if (!kn[cur].offen && aufklappen(cur) != 0) return -1;
            for (int i = cur + 1; i < kn_n && kn[i].tiefe > kn[cur].tiefe; i++) if (kn[i].tiefe == kn[cur].tiefe + 1 && ci_gleich(kn[i].name, teil)) { fund = i; break; }
        }
        if (fund < 0) return -1;
        cur = fund; ebene++;
        if (!pfad[p]) break;
    }
    auswahl_neu(cur); sichtbar_baum();
    return 0;
}

/* ── Suche ────────────────────────────────────────────────────────── */
static int such_passiert;           /* 0 = noch bis zum letzten Treffer laufen */
static int such_gefunden;
static char such_pfad[PFAD_MAX]; static int such_wert;
static int such_zaehler;

static int such_wert_passt(const char* pfad, uint32_t i, int* gefunden) {
    char nm[REG_MAX_NAME + 1]; uint32_t typ = 0, len = 0;
    int r = reg_wert_enum(pfad, i, nm, sizeof nm, &typ, datenpuf, 2048, &len);
    if (r != REG_OK && r != REG_E_KLEIN) { *gefunden = 0; return 0; }
    *gefunden = 1;
    if (ci_enthaelt(nm[0] ? nm : "(Standard)", such_text)) return 1;
    if (r == REG_OK && (typ == REG_SZ || typ == REG_EXPAND_SZ || typ == REG_MULTI_SZ)) {
        char t[300]; text_aus_daten(typ, datenpuf, len, t, sizeof t);
        if (ci_enthaelt(t, such_text)) return 1;
    }
    return 0;
}
static int such_rekursiv(const char* pfad, int tiefe) {
    if (tiefe > 20 || such_zaehler > 60000) return 0;
    such_zaehler++;
    int ist_letzter = ci_gleich(pfad, treffer_pfad);
    if (!such_passiert) {
        if (ist_letzter || treffer_pfad[0] == 0) {
            such_passiert = 1;
            if (treffer_pfad[0]) {                       /* Werte NACH dem letzten Treffer dieses Schluessels */
                int g = 1; for (uint32_t i = (uint32_t)(treffer_wert + 1); g; i++) if (such_wert_passt(pfad, i, &g) && g) { skopie(such_pfad, pfad, sizeof such_pfad); such_wert = (int)i; return 1; }
            }
        }
    }
    if (such_passiert && !(ist_letzter && treffer_pfad[0])) {
        if (tiefe > 0) {
            const char* l = pfad; for (const char* q = pfad; *q; q++) if (*q == '\\') l = q + 1;
            if (ci_enthaelt(l, such_text)) { skopie(such_pfad, pfad, sizeof such_pfad); such_wert = -1; return 1; }
        }
        int g = 1; for (uint32_t i = 0; g; i++) if (such_wert_passt(pfad, i, &g) && g) { skopie(such_pfad, pfad, sizeof such_pfad); such_wert = (int)i; return 1; }
    }
    char nm[REG_MAX_NAME + 1];
    for (uint32_t i = 0; reg_key_enum(pfad, i, nm, sizeof nm) == REG_OK; i++) {
        char sub[PFAD_MAX]; int l = slen(pfad);
        if (l + 1 + slen(nm) + 1 >= PFAD_MAX) continue;
        skopie(sub, pfad, sizeof sub); sub[l] = '\\'; skopie(sub + l + 1, nm, PFAD_MAX - l - 1);
        if (such_rekursiv(sub, tiefe + 1)) return 1;
    }
    return 0;
}
static void suche_weiter(int von_vorn) {
    if (!such_text[0]) return;
    if (von_vorn) { treffer_pfad[0] = 0; treffer_wert = -1; }
    such_passiert = 0; such_zaehler = 0; such_gefunden = 0;
    if (!treffer_pfad[0]) such_passiert = 1;
    int hit = 0;
    const char* wurzeln[2] = { "HKEY_LOCAL_MACHINE", "HKEY_CURRENT_USER" };
    for (int w = 0; w < 2 && !hit; w++) hit = such_rekursiv(wurzeln[w], 0);
    if (!hit && treffer_pfad[0]) {                       /* am Ende angekommen: nicht stillschweigend von vorn */
        meld("Ende erreicht - F3 beginnt erneut von vorn.", 0);
        treffer_pfad[0] = 0; treffer_wert = -1;
        return;
    }
    if (!hit) { meld("Nichts gefunden.", 0); return; }
    skopie(treffer_pfad, such_pfad, sizeof treffer_pfad); treffer_wert = such_wert;
    if (navigiere(such_pfad) != 0) { meld("Treffer, aber der Zweig laesst sich nicht oeffnen.", 1); return; }
    if (such_wert >= 0) { wl_sel = such_wert < wl_n ? such_wert : -1; if (wl_sel >= 0) sichtbar_liste(); fokus = 1; }
    else fokus = 0;
    meld(such_wert >= 0 ? "Wert gefunden." : "Schluessel gefunden.", 0);
}

/* ── .REG Export ──────────────────────────────────────────────────── */
static char start_reg[260];         /* beim Start uebergebene .REG-Datei */
static void import_ausfuehren(const char* pfad);
static int ex_fd = -1; static char ex_puf[2048]; static int ex_n = 0; static int ex_fehler = 0;
static void ex_flush(void) { if (ex_n && ex_fd >= 0) { if (file_write(ex_fd, ex_puf, (size_t)ex_n) != ex_n) ex_fehler = 1; } ex_n = 0; }
static void ex_c(char c) { if (ex_n >= (int)sizeof ex_puf) ex_flush(); ex_puf[ex_n++] = c; }
static void ex_s(const char* s) { while (*s) ex_c(*s++); }
static void ex_quote(const char* s) {
    ex_c('"');
    for (; *s; s++) { if (*s == '\\' || *s == '"') ex_c('\\'); ex_c(*s); }
    ex_c('"');
}
static void ex_hex(const uint8_t* d, uint32_t n, int spalte0) {
    int sp = spalte0;
    for (uint32_t i = 0; i < n; i++) {
        ex_c(HX[d[i] >> 4]); ex_c(HX[d[i] & 15]); sp += 2;
        if (i + 1 < n) { ex_c(','); sp++; if (sp > 76) { ex_s("\\\r\n  "); sp = 2; } }
    }
}
static int ex_zaehler;
static void ex_key(const char* pfad, int tiefe) {
    if (tiefe > 24) return;
    ex_zaehler++;
    ex_s("\r\n["); ex_s(pfad); ex_s("]\r\n");
    char nm[REG_MAX_NAME + 1]; uint32_t typ, len;
    for (uint32_t i = 0; ; i++) {
        int r = reg_wert_enum(pfad, i, nm, sizeof nm, &typ, datenpuf, REG_MAX_DATEN, &len);
        if (r != REG_OK) break;
        int sp;
        if (!nm[0]) { ex_s("@="); sp = 2; } else { ex_quote(nm); ex_c('='); sp = slen(nm) + 3; }
        if (typ == REG_SZ) {
            uint32_t q = 0; while (q < len && datenpuf[q]) q++;
            char* t = ex_text; if (q > REG_MAX_DATEN) q = REG_MAX_DATEN;
            for (uint32_t k = 0; k < q; k++) t[k] = (char)datenpuf[k];
            t[q] = 0; ex_quote(t);
        } else if (typ == REG_DWORD && len == 4) {
            ex_s("dword:"); uint32_t v = (uint32_t)datenpuf[0] | ((uint32_t)datenpuf[1] << 8) | ((uint32_t)datenpuf[2] << 16) | ((uint32_t)datenpuf[3] << 24);
            for (int k = 7; k >= 0; k--) ex_c(HX[(v >> (4 * k)) & 15]);
        } else {
            ex_s("hex"); if (typ != REG_BINARY) { ex_c('('); if (typ >= 10) ex_c(HX[typ >> 4 & 15]); ex_c(HX[typ & 15]); ex_c(')'); }
            ex_c(':'); ex_hex(datenpuf, len, sp + 8);
        }
        ex_s("\r\n");
    }
    for (uint32_t i = 0; reg_key_enum(pfad, i, nm, sizeof nm) == REG_OK; i++) {
        char sub[PFAD_MAX]; int l = slen(pfad);
        if (l + 1 + slen(nm) + 1 >= PFAD_MAX) continue;
        skopie(sub, pfad, sizeof sub); sub[l] = '\\'; skopie(sub + l + 1, nm, PFAD_MAX - l - 1);
        ex_key(sub, tiefe + 1);
    }
}
static int exportieren(const char* datei) {
    char p[PFAD_MAX]; if (pfad_von(kn_sel, p, sizeof p) < 0) return -1;
    if (!ex_text) ex_text = hole(REG_MAX_DATEN + 1);
    if (!ex_text) return -1;
    file_delete(datei);
    if (file_create(datei) != 0) return -1;
    ex_fd = file_open(datei); if (ex_fd < 0) return -1;
    ex_n = 0; ex_fehler = 0; ex_zaehler = 0;
    ex_s("Windows Registry Editor Version 5.00\r\n");
    ex_key(p, 0);
    ex_flush(); file_close(ex_fd); ex_fd = -1;
    return ex_fehler ? -1 : ex_zaehler;
}

/* ── .REG Import ──────────────────────────────────────────────────── */
#define IMP_MAX (1024 * 1024)
static char* imp;                 /* beim ersten Import geholt, sys_alloc kennt kein Freigeben */
#define ZEILE_MAX (REG_MAX_DATEN * 3 + 1024)
static char* zeile;
static int imp_ok, imp_fehler;

static int imp_wert_parse(const char* z, char* name, uint32_t* typ, uint8_t* d, uint32_t* len, int* loeschen) {
    int p = 0, n = 0; *loeschen = 0;
    if (z[0] == '@') { name[0] = 0; p = 1; }
    else if (z[0] == '"') {
        p = 1;
        while (z[p] && z[p] != '"') { if (z[p] == '\\' && z[p + 1]) p++; if (n < REG_MAX_NAME) name[n++] = z[p]; p++; }
        if (z[p] != '"') return -1;
        name[n] = 0; p++;
    } else return -1;
    while (z[p] == ' ') p++;
    if (z[p] != '=') return -1;
    p++; while (z[p] == ' ') p++;
    if (z[p] == '-' ) { *loeschen = 1; return 0; }
    if (z[p] == '"') {
        p++; uint32_t q = 0;
        while (z[p] && z[p] != '"') { if (z[p] == '\\' && z[p + 1]) p++; if (q >= REG_MAX_DATEN - 2) return -1; d[q++] = (uint8_t)z[p]; p++; }
        if (z[p] != '"') return -1;
        d[q++] = 0; *typ = REG_SZ; *len = q; return 0;
    }
    if (z[p] == 'd' && z[p + 1] == 'w' && z[p + 2] == 'o' && z[p + 3] == 'r' && z[p + 4] == 'd' && z[p + 5] == ':') {
        p += 6; uint32_t v = 0; int k = 0;
        for (; hexw(z[p]) >= 0; p++, k++) { if (k >= 8) return -1; v = (v << 4) | (uint32_t)hexw(z[p]); }
        if (!k) return -1;
        for (int i = 0; i < 4; i++) d[i] = (uint8_t)(v >> (8 * i));
        *typ = REG_DWORD; *len = 4; return 0;
    }
    if (z[p] == 'h' && z[p + 1] == 'e' && z[p + 2] == 'x') {
        p += 3; uint32_t t = REG_BINARY;
        if (z[p] == '(') {
            p++; t = 0; int k = 0; for (; hexw(z[p]) >= 0; p++, k++) t = (t << 4) | (uint32_t)hexw(z[p]);
            if (!k || z[p] != ')') return -1;
            p++;
        }
        if (z[p] != ':') return -1;
        p++;
        uint32_t q = 0; int hi = -1;
        for (; z[p]; p++) {
            if (z[p] == ',' || z[p] == ' ' || z[p] == '\t') { if (hi >= 0) return -1; continue; }
            int h = hexw(z[p]); if (h < 0) return -1;
            if (hi < 0) hi = h; else { if (q >= REG_MAX_DATEN) return -1; d[q++] = (uint8_t)((hi << 4) | h); hi = -1; }
        }
        if (hi >= 0) return -1;
        *typ = t; *len = q; return 0;
    }
    return -1;
}
static int importieren(const char* datei, char* fehlerzeile) {
    struct dir_eintrag st;
    if (file_stat(datei, &st) != 0) return -1;
    if (st.groesse > IMP_MAX) return -2;
    if (!imp) imp = hole(IMP_MAX + 4);
    if (!zeile) zeile = hole(ZEILE_MAX);
    if (!imp || !zeile) return -4;
    int fd = file_open(datei); if (fd < 0) return -1;
    int g = file_read(fd, imp, (size_t)st.groesse); file_close(fd);
    if (g < 0) return -1;
    imp[g] = 0;
    if (g >= 2 && (uint8_t)imp[0] == 0xFF && (uint8_t)imp[1] == 0xFE) return -3;      /* UTF-16 */
    int pos = 0; if (g >= 3 && (uint8_t)imp[0] == 0xEF && (uint8_t)imp[1] == 0xBB && (uint8_t)imp[2] == 0xBF) pos = 3;
    char key[PFAD_MAX]; key[0] = 0; int key_ok = 0;
    imp_ok = 0; imp_fehler = 0; fehlerzeile[0] = 0;
    int nr = 0;
    reg_stapel(1);
    while (pos < g) {
        int zl = 0;
        for (;;) {                                           /* eine logische Zeile; '\\' am Zeilenende = Fortsetzung */
            int s = pos; while (pos < g && imp[pos] != '\n') pos++;
            int e = pos; if (pos < g) pos++;
            while (e > s && (imp[e - 1] == '\r' || imp[e - 1] == ' ' || imp[e - 1] == '\t')) e--;
            nr++;
            if (zl > 0) while (s < e && (imp[s] == ' ' || imp[s] == '\t')) s++;
            int fort = e > s && imp[e - 1] == '\\'; if (fort) e--;
            for (int k = s; k < e && zl < (int)ZEILE_MAX - 1; k++) zeile[zl++] = imp[k];
            if (!fort || pos >= g) break;
        }
        zeile[zl] = 0;
        char* z = zeile; while (*z == ' ' || *z == '\t') z++;
        if (!*z || *z == ';' || *z == '#') continue;
        if (z[0] == 'W' && z[1] == 'i' && z[2] == 'n') continue;            /* "Windows Registry Editor ..." */
        if (z[0] == 'R' && z[1] == 'E' && z[2] == 'G') continue;            /* "REGEDIT4" */
        if (z[0] == '[') {
            int l = slen(z); if (l < 3 || z[l - 1] != ']') { imp_fehler++; if (!fehlerzeile[0]) zahl_text(fehlerzeile, (uint32_t)nr); continue; }
            z[l - 1] = 0; z++;
            int loesch = 0; if (*z == '-') { loesch = 1; z++; }
            skopie(key, z, sizeof key);
            if (loesch) {
                int r = reg_key_loeschen(key, 1);
                if (r == REG_OK || r == REG_E_NICHT_GEFUNDEN) imp_ok++; else { imp_fehler++; if (!fehlerzeile[0]) zahl_text(fehlerzeile, (uint32_t)nr); }
                key_ok = 0; continue;
            }
            int r = reg_key_erstellen(key);
            key_ok = (r == REG_OK || r == REG_E_VORHANDEN);
            if (r == REG_E_GESCHUETZT) { uint32_t a, b; key_ok = reg_key_info(key, &a, &b) == REG_OK; }     /* z.B. Basisschluessel */
            if (key_ok) imp_ok++; else { imp_fehler++; if (!fehlerzeile[0]) zahl_text(fehlerzeile, (uint32_t)nr); }
            continue;
        }
        char name[REG_MAX_NAME + 1]; uint32_t typ = 0, len = 0; int loesch = 0;
        if (imp_wert_parse(z, name, &typ, datenpuf, &len, &loesch) != 0 || !key[0] || !key_ok) {
            imp_fehler++; if (!fehlerzeile[0]) zahl_text(fehlerzeile, (uint32_t)nr); continue;
        }
        int r = loesch ? reg_wert_loeschen(key, name) : reg_wert_setzen(key, name, typ, datenpuf, len);
        if (r == REG_OK || (loesch && r == REG_E_NICHT_GEFUNDEN)) imp_ok++; else { imp_fehler++; if (!fehlerzeile[0]) zahl_text(fehlerzeile, (uint32_t)nr); }
    }
    reg_stapel(0);
    return 0;
}

/* ── Zeichnen ─────────────────────────────────────────────────────── */
static void knopf(int x, int y, int w, const char* t, int an) { wg_fenster_setzen(win); wg_knopf(x, y, (uint32_t)w, 22, t, 0, an); }
static const struct { const char* t; int w; } TOOL[] = {
    { "Neuer Schl.", 96 }, { "Neuer Wert", 88 }, { "Bearbeiten", 88 }, { "Umbenennen", 88 }, { "Loeschen", 72 },
    { "Export", 56 }, { "Import", 56 }, { "Suchen", 56 },
};
#define N_TOOL 8
static int tool_x(int i) { int x = 4; for (int k = 0; k < i; k++) x += TOOL[k].w + 3; return x; }

/* roh = 1: Daten der Registrierung (Namen, Werte). Die Systemuebersetzung (tr) soll sie nicht anfassen - sonst stuende
 * "Input" statt "Eingabe" im Baum. Ein angehaengtes Leerzeichen genuegt, damit kein Tabelleneintrag mehr passt. */
static void text_ausgeben(int x, int y, int maxb, const char* t, uint32_t farbe, int roh) {
    char b[200]; int n = maxb / 8; if (n > 197) n = 197;
    int l = slen(t); if (l > n) { l = n; }
    for (int i = 0; i < l; i++) b[i] = t[i];
    if (roh) b[l++] = ' ';
    b[l] = 0;
    gfx_draw_text(win, x, y, b, farbe);
}
static void text_beschnitten(int x, int y, int maxb, const char* t, uint32_t farbe) { text_ausgeben(x, y, maxb, t, farbe, 0); }
static void text_roh(int x, int y, int maxb, const char* t, uint32_t farbe) { text_ausgeben(x, y, maxb, t, farbe, 1); }

static void feld_zeichnen(int x, int y, int w, const char* t, int len, int aktiv) {
    zeiger_bereich(x, y, w, 20, ZG_TEXT);
    gfx_fill_rect(win, x, y, w, 20, COLOR_WHITE);
    gfx_draw_bevel(win, x, y, w, 20, 0);
    int maxz = (w - 8) / 8; int von = len > maxz - 1 ? len - (maxz - 1) : 0;
    char b[140]; int n = 0; for (int i = von; i < len && n < 138; i++) b[n++] = t[i]; b[n] = 0;
    text_roh(x + 4, y + 2, w - 6, b, COLOR_BLACK);   /* Eingaben sind Daten des Nutzers: nicht uebersetzen */
    if (aktiv) gfx_fill_rect(win, x + 4 + n * 8, y + 3, 2, 14, COLOR_BLACK);
}

static void dialog_rahmen(int x, int y, int w, int h, const char* titel) {
    gfx_fill_rect(win, x, y, w, h, COLOR_GREY);
    gfx_draw_bevel(win, x, y, w, h, 1);
    gfx_fill_rect(win, x + 3, y + 3, w - 6, 18, COLOR_NAVY);
    gfx_draw_text(win, x + 8, y + 4, titel, COLOR_WHITE);
}

static void zeichnen(void) {
    gfx_fill_rect(win, 0, 0, W_KLIENT, H_KLIENT, COLOR_GREY);
    /* Werkzeugleiste */
    int hat_key = kn_sel >= 0 && kn_sel < kn_n;
    int wurzel = hat_key && kn[kn_sel].tiefe == 0;
    for (int i = 0; i < N_TOOL; i++) {
        int an = 1;
        if (i == 0 && (!hat_key)) an = 0;
        if (i == 1 && wurzel) an = 0;
        if (i == 2 && wl_sel < 0) an = 0;
        if (i == 3 && (fokus == 1 ? wl_sel < 0 : wurzel)) an = 0;
        if (i == 4 && (fokus == 1 ? wl_sel < 0 : wurzel)) an = 0;
        knopf(tool_x(i), 3 + Y_TOOL, TOOL[i].w, TOOL[i].t, an);
    }
    /* Adressleiste */
    char pf[PFAD_MAX]; pf[0] = 0; if (hat_key) pfad_von(kn_sel, pf, sizeof pf);
    gfx_fill_rect(win, 4, Y_ADR, W_KLIENT - 8, 18, COLOR_WHITE);
    gfx_draw_bevel(win, 4, Y_ADR, W_KLIENT - 8, 18, 0);
    {   /* lange Pfade: das Ende zeigen */
        int maxz = (W_KLIENT - 20) / 8; int l = slen(pf); const char* t = pf; if (l > maxz) t = pf + (l - maxz);
        text_roh(8, Y_ADR + 1, W_KLIENT - 16, t, COLOR_BLACK);
    }
    /* Baum */
    int bh = Y_STATUS - Y_PANE;
    gfx_fill_rect(win, 2, Y_PANE, BAUM_B - 2, bh, COL_BAUM_BG);
    gfx_draw_bevel(win, 2, Y_PANE, BAUM_B - 2, bh, 0);
    int zeilen = bh / Z_H;
    for (int r = 0; r < zeilen; r++) {
        int i = kn_oben + r; if (i >= kn_n) break;
        int y = Y_PANE + 2 + r * Z_H, x = 6 + kn[i].tiefe * 14;
        if (kn[i].kinder) {
            gfx_draw_rect(win, x, y + 3, 9, 9, COLOR_DARK_GREY);
            gfx_draw_line(win, x + 2, y + 7, x + 6, y + 7, COLOR_BLACK);
            if (!kn[i].offen) gfx_draw_line(win, x + 4, y + 5, x + 4, y + 9, COLOR_BLACK);
        }
        gfx_fill_rect(win, x + 13, y + 3, 12, 9, kn[i].virt ? 0x0060A0E0 : 0x00F0D060);   /* kleine Mappe */
        gfx_draw_rect(win, x + 13, y + 3, 12, 9, COLOR_DARK_GREY);
        int tx = x + 29, tb = BAUM_B - 6 - tx;
        if (i == kn_sel) {
            int w = slen(kn[i].name) * 8 + 4; if (w > tb) w = tb;
            gfx_fill_rect(win, tx - 2, y, w, Z_H - 1, fokus == 0 ? COL_SEL : COLOR_DARK_GREY);
            text_roh(tx, y, tb, kn[i].name, COLOR_WHITE);
        } else text_roh(tx, y, tb, kn[i].name, kn[i].virt ? COL_VIRT : COLOR_BLACK);
    }
    /* Liste */
    int lb = W_KLIENT - LIST_X - 2;
    gfx_fill_rect(win, LIST_X, Y_PANE, lb, bh, COLOR_WHITE);
    gfx_draw_bevel(win, LIST_X, Y_PANE, lb, bh, 0);
    gfx_fill_rect(win, LIST_X + 2, Y_PANE + 2, lb - 4, KOPF_H - 2, COLOR_GREY);
    gfx_draw_bevel(win, LIST_X + 2, Y_PANE + 2, 200, KOPF_H - 2, 1);
    gfx_draw_text(win, LIST_X + 8, Y_PANE + 3, "Name", COLOR_BLACK);
    gfx_draw_bevel(win, LIST_X + 202, Y_PANE + 2, 110, KOPF_H - 2, 1);
    gfx_draw_text(win, LIST_X + 208, Y_PANE + 3, "Typ", COLOR_BLACK);
    gfx_draw_bevel(win, LIST_X + 312, Y_PANE + 2, lb - 316, KOPF_H - 2, 1);
    gfx_draw_text(win, LIST_X + 318, Y_PANE + 3, "Daten", COLOR_BLACK);
    int lz = (bh - KOPF_H - 4) / Z_H;
    for (int r = 0; r < lz; r++) {
        int i = wl_oben + r; if (i >= wl_n) break;
        int y = Y_PANE + KOPF_H + 2 + r * Z_H;
        uint32_t f = COLOR_BLACK;
        if (i == wl_sel) { gfx_fill_rect(win, LIST_X + 4, y, lb - 8, Z_H - 1, fokus == 1 ? COL_SEL : COLOR_DARK_GREY); f = COLOR_WHITE; }
        gfx_fill_rect(win, LIST_X + 6, y + 3, 8, 8, (wl[i].typ == REG_SZ || wl[i].typ == REG_EXPAND_SZ || wl[i].typ == REG_MULTI_SZ) ? 0x00C04040 : 0x00404080);
        if (wl[i].name[0]) text_roh(LIST_X + 18, y, 180, wl[i].name, f); else text_beschnitten(LIST_X + 18, y, 180, "(Standard)", f);
        text_beschnitten(LIST_X + 208, y, 104, typname(wl[i].typ), f);
        text_roh(LIST_X + 318, y, lb - 324, wl[i].vorschau, f);
    }
    if (wl_n == 0) gfx_draw_text(win, LIST_X + 12, Y_PANE + KOPF_H + 6, "(keine Werte)", COLOR_DARK_GREY);
    /* Statusleiste */
    gfx_fill_rect(win, 0, Y_STATUS, W_KLIENT, 20, COLOR_GREY);
    gfx_draw_bevel(win, 2, Y_STATUS + 1, W_KLIENT - 4, 18, 0);
    if (meldung[0]) text_beschnitten(8, Y_STATUS + 2, W_KLIENT - 16, meldung, meldung_fehler ? COLOR_RED : COLOR_NAVY);
    else if (hat_key && kn[kn_sel].virt) text_beschnitten(8, Y_STATUS + 2, W_KLIENT - 16, "Gespiegelte Einstellungsdatei - Aenderungen gehen direkt in die Datei.", COL_VIRT);
    else if (hat_key && wurzel) text_beschnitten(8, Y_STATUS + 2, W_KLIENT - 16, "Arbeitsplatz", COLOR_DARK_GREY);

    /* Dialoge */
    if (modus == M_TEXT) {
        dialog_rahmen(120, 150, 400, 130, dlg_titel);
        text_beschnitten(134, 180, 372, dlg_text, COLOR_BLACK);
        feld_zeichnen(134, 204, 372, feld, flen, 1);
        knopf(330, 240, 80, "OK", 1); knopf(420, 240, 86, "Abbrechen", 1);
    } else if (modus == M_TYP) {
        dialog_rahmen(200, 120, 240, 210, "Typ des neuen Werts");
        static const char* tn[6] = { "Zeichenfolge (REG_SZ)", "DWORD (32 Bit)", "Binaer (REG_BINARY)", "Mehrteilig (REG_MULTI_SZ)", "Erweitert (REG_EXPAND_SZ)", "QWORD (64 Bit)" };
        for (int i = 0; i < 6; i++) knopf(216, 150 + i * 26, 208, tn[i], 1);
    } else if (modus == M_WERT) {
        dialog_rahmen(60, 110, 520, 220, dlg_neu ? "Neuer Wert" : "Wert bearbeiten");
        char tt[48]; tt[0] = 0; sanhang(tt, "Typ: ", 48); sanhang(tt, typname(dlg_typ), 48);
        gfx_draw_text(win, 76, 138, tt, COLOR_BLACK);
        gfx_draw_text(win, 76, 160, "Name (leer = Standard):", COLOR_BLACK);
        feld_zeichnen(76, 178, 488, feld2, flen2, feld_aktiv == 0);
        const char* h = dlg_typ == REG_BINARY || dlg_typ == REG_NONE ? "Daten (Hex-Bytes, z.B. 0A FF 3C):" : dlg_typ == REG_DWORD || dlg_typ == REG_QWORD ? "Daten (Zahl: dezimal oder 0x..):" : dlg_typ == REG_MULTI_SZ ? "Daten (Zeilen mit | trennen):" : "Daten:";
        gfx_draw_text(win, 76, 206, h, COLOR_BLACK);
        feld_zeichnen(76, 224, 488, feld, flen, feld_aktiv == 1);
        if (meldung[0]) text_beschnitten(76, 252, 488, meldung, meldung_fehler ? COLOR_RED : COLOR_NAVY);
        knopf(390, 290, 80, "OK", 1); knopf(480, 290, 86, "Abbrechen", 1);
    } else if (modus == M_JANEIN) {
        dialog_rahmen(120, 160, 400, 110, dlg_titel);
        text_roh(134, 190, 372, dlg_text, COLOR_BLACK);
        if (dlg_text2[0]) text_beschnitten(134, 206, 372, dlg_text2, COLOR_BLACK);
        knopf(330, 228, 80, "Ja", 1); knopf(420, 228, 86, "Nein", 1);
    } else if (modus == M_INFO) {
        dialog_rahmen(120, 160, 400, 110, dlg_titel);
        text_beschnitten(134, 188, 372, dlg_text, COLOR_BLACK);
        knopf(290, 228, 80, "OK", 1);
    }
}

/* ── Aktionen ─────────────────────────────────────────────────────── */
static void pfad_kind(char* out, int max, int i, const char* kind) {
    pfad_von(i, out, max);
    int l = slen(out);
    if (l + 1 + slen(kind) + 1 < max) { out[l] = '\\'; skopie(out + l + 1, kind, max - l - 1); }
}
static void a_key_neu(void) { if (kn_sel < 0) return; dlg_text_start(Z_KEY_NEU, "Neuer Schluessel", "Name des neuen Schluessels:", "Neuer Schluessel #1"); }
static void a_wert_neu(void) {
    if (kn_sel < 0 || kn[kn_sel].tiefe == 0) { meld("Auf den Wurzeln gibt es keine Werte.", 1); return; }
    if (kn[kn_sel].virt) { wert_dialog_start(1, REG_SZ, ""); return; }          /* gespiegelt: nur Zeichenfolge/Zahl */
    modus = M_TYP;
}
static void a_umbenennen(void) {
    if (fokus == 1 && wl_sel >= 0) { dlg_text_start(Z_WERT_NAME, "Wert umbenennen", "Neuer Name:", wl[wl_sel].name); return; }
    if (kn_sel >= 0 && kn[kn_sel].tiefe > 0) dlg_text_start(Z_KEY_NAME, "Schluessel umbenennen", "Neuer Name:", kn[kn_sel].name);
}
static void a_loeschen(void) {
    if (fokus == 1 && wl_sel >= 0) { dlg_janein(Z_WERT_DEL, "Wert loeschen", "Diesen Wert wirklich loeschen?"); return; }
    if (kn_sel >= 0 && kn[kn_sel].tiefe > 0) dlg_janein(Z_KEY_DEL, "Schluessel loeschen", "Schluessel und alles darunter loeschen?");
}
static void dlg_text_ok(void) {
    char p[PFAD_MAX]; feld[flen] = 0;
    int r;
    switch (ziel) {
    case Z_KEY_NEU:
        if (!feld[0]) { modus = M_NORMAL; return; }
        pfad_kind(p, sizeof p, kn_sel, feld);
        r = reg_key_erstellen(p); modus = M_NORMAL;
        if (r != REG_OK) { meld(fehlertext(r), 1); return; }
        { int s = kn_sel; erneuern(s); kn[s].kinder = 1; if (!kn[s].offen) aufklappen(s); navigiere(p); meld("Schluessel angelegt.", 0); }
        break;
    case Z_KEY_NAME:
        if (!feld[0]) { modus = M_NORMAL; return; }
        pfad_von(kn_sel, p, sizeof p);
        r = reg_key_umbenennen(p, feld); modus = M_NORMAL;
        if (r != REG_OK) { meld(fehlertext(r), 1); return; }
        { int e = eltern_von(kn_sel); char np[PFAD_MAX]; pfad_von(e, np, sizeof np); int l = slen(np); np[l] = '\\'; skopie(np + l + 1, feld, PFAD_MAX - l - 1); erneuern(e); navigiere(np); meld("Umbenannt.", 0); }
        break;
    case Z_WERT_NAME:
        pfad_von(kn_sel, p, sizeof p);
        r = reg_wert_umbenennen(p, wl[wl_sel].name, feld); modus = M_NORMAL;
        if (r != REG_OK) { meld(fehlertext(r), 1); return; }
        werte_laden(); for (int i = 0; i < wl_n; i++) if (ci_gleich(wl[i].name, feld)) wl_sel = i;
        meld("Umbenannt.", 0);
        break;
    case Z_SUCHE:
        modus = M_NORMAL; skopie(such_text, feld, sizeof such_text);
        if (such_text[0]) suche_weiter(1);
        break;
    }
}
static void dlg_janein_ok(void) {
    char p[PFAD_MAX]; int r;
    modus = M_NORMAL;
    if (ziel == Z_KEY_DEL) {
        pfad_von(kn_sel, p, sizeof p);
        r = reg_key_loeschen(p, 1);
        if (r != REG_OK) { meld(fehlertext(r), 1); return; }
        int e = eltern_von(kn_sel); erneuern(e); auswahl_neu(e); sichtbar_baum(); meld("Schluessel geloescht.", 0);
    } else if (ziel == Z_IMPORT_OK) {
        import_ausfuehren(start_reg);
    } else if (ziel == Z_WERT_DEL) {
        pfad_von(kn_sel, p, sizeof p);
        r = reg_wert_loeschen(p, wl[wl_sel].name);
        if (r != REG_OK) { meld(fehlertext(r), 1); return; }
        werte_laden(); meld("Wert geloescht.", 0);
    }
}
static void import_ausfuehren(const char* pfad) {
    char fz[12]; int e = importieren(pfad, fz);
    if (e == -1) { meld("Datei nicht lesbar.", 1); return; }
    if (e == -2) { meld("Datei zu gross (max. 1 MB).", 1); return; }
    if (e == -4) { meld("Nicht genug Speicher fuer den Import.", 1); return; }
    if (e == -3) { meld("UTF-16-Datei: bitte als ANSI/UTF-8 speichern.", 1); return; }
    char m[160]; m[0] = 0; char z[12];
    zahl_text(z, (uint32_t)imp_ok); sanhang(m, z, 160); sanhang(m, " Eintraege uebernommen", 160);
    if (imp_fehler) { sanhang(m, ", ", 160); zahl_text(z, (uint32_t)imp_fehler); sanhang(m, z, 160); sanhang(m, " Fehler (erste: Zeile ", 160); sanhang(m, fz, 160); sanhang(m, ")", 160); }
    sanhang(m, ".", 160);
    meld(m, imp_fehler != 0);
    int s = kn_sel; char p[PFAD_MAX]; pfad_von(s, p, sizeof p);
    baum_start();
    if (p[0]) navigiere(p); else auswahl_neu(0);
}
static void a_export(void) {
    if (kn_sel < 0) return;
    char pfad[260]; skopie(pfad, "C:\\", sizeof pfad);
    int r = datei_dialog(win, W_KLIENT, H_KLIENT, 1, "Registrierungsdatei exportieren", "REG", pfad);
    dirty = 1;
    if (r < 0) { sys_exit(); }
    if (r == 0) return;
    int n = exportieren(pfad);
    if (n < 0) meld("Export fehlgeschlagen (Datei nicht beschreibbar?).", 1);
    else { char m[120]; m[0] = 0; sanhang(m, "Exportiert: ", 120); char z[12]; zahl_text(z, (uint32_t)n); sanhang(m, z, 120); sanhang(m, " Schluessel.", 120); meld(m, 0); }
}
static void a_import(void) {
    char pfad[260]; skopie(pfad, "C:\\", sizeof pfad);
    int r = datei_dialog(win, W_KLIENT, H_KLIENT, 0, "Registrierungsdatei importieren", "REG", pfad);
    dirty = 1;
    if (r < 0) { sys_exit(); }
    if (r == 0) return;
    import_ausfuehren(pfad);
}
static void a_suche(void) { dlg_text_start(Z_SUCHE, "Suchen", "Suchen nach (Name oder Zeichenfolge):", such_text); }
static void a_bearbeiten(void) { wert_bearbeiten_oeffnen(); }
static void a_neu_laden(void) {
    char p[PFAD_MAX]; p[0] = 0; if (kn_sel >= 0 && kn_sel < kn_n) pfad_von(kn_sel, p, sizeof p);
    baum_start();
    if (p[0] && navigiere(p) == 0) {} else auswahl_neu(0);
    meld("Aktualisiert.", 0);
}

static void tool_klick(int i) {
    switch (i) {
        case 0: a_key_neu(); break; case 1: a_wert_neu(); break; case 2: a_bearbeiten(); break; case 3: a_umbenennen(); break;
        case 4: a_loeschen(); break; case 5: a_export(); break; case 6: a_import(); break; case 7: a_suche(); break;
    }
}

/* ── Eingabe ──────────────────────────────────────────────────────── */
static void feld_taste(char* f, int* l, int max, int c) {
    if (c == '\b') { if (*l > 0) (*l)--; }
    else if (c >= 32 && c < 256 && c != 127 && *l < max - 1) f[(*l)++] = (char)c;
    f[*l] = 0;
}

static void taste(int c, int mod) {
    if (modus == M_TEXT && (mod & MOD_STRG) && ((c | 32) == 'v' || (c | 32) == 'c' || (c | 32) == 'x')) {   /* Zwischenablage fuer das Eingabefeld */
        int k = c | 32;
        if (k == 'v') {
            char t[160]; int n = zwischenablage_text_lesen(t, 150);
            if (n > 0) { if (feld_frisch) { flen = 0; feld[0] = 0; } feld_frisch = 0;
                for (int i = 0; i < n && t[i] != '\n' && t[i] != '\r'; i++) if ((unsigned char)t[i] >= 32 && !(t[i] == '\\' && ziel != Z_SUCHE)) feld_taste(feld, &flen, 150, (unsigned char)t[i]); }
        } else { feld[flen] = 0; zwischenablage_text_setzen(feld); if (k == 'x') { flen = 0; feld[0] = 0; } }
        dirty = 1; return;
    }
    if (modus == M_TEXT) {
        if (c == 27) modus = M_NORMAL; else if (c == '\n' || c == '\r') dlg_text_ok(); else if (c == '\\' && ziel != Z_SUCHE) { } else { if (feld_frisch && c != '\b') { flen = 0; feld[0] = 0; } feld_frisch = 0; feld_taste(feld, &flen, 150, c); }
        dirty = 1; return;
    }
    if (modus == M_TYP) {
        static const uint32_t ty[6] = { REG_SZ, REG_DWORD, REG_BINARY, REG_MULTI_SZ, REG_EXPAND_SZ, REG_QWORD };
        if (c == 27) modus = M_NORMAL;
        else if (c >= '1' && c <= '6') { wert_dialog_start(1, ty[c - '1'], ""); meldung[0] = 0; }
        dirty = 1; return;
    }
    if (modus == M_WERT) {
        if (c == 27) modus = M_NORMAL;
        else if (c == '\t') feld_aktiv = !feld_aktiv;
        else if (c == '\n' || c == '\r') { if (feld_aktiv == 0 && dlg_neu) feld_aktiv = 1; else wert_uebernehmen(); }
        else if (feld_aktiv == 0) { if (c != '\\') feld_taste(feld2, &flen2, REG_MAX_NAME + 1, c); flen2 = slen(feld2); }
        else feld_taste(feld, &flen, FELD_MAX, c);
        dirty = 1; return;
    }
    if (modus == M_JANEIN) {
        if (c == '\n' || c == '\r' || c == 'j' || c == 'J') dlg_janein_ok();
        else if (c == 27 || c == 'n' || c == 'N') modus = M_NORMAL;
        dirty = 1; return;
    }
    if (modus == M_INFO) { if (c == '\n' || c == 27 || c == '\r') modus = M_NORMAL; dirty = 1; return; }

    meldung[0] = 0;
    dirty = 1;
    if (c == '\t') { fokus = !fokus; if (fokus == 1 && wl_sel < 0 && wl_n > 0) wl_sel = 0; return; }
    if (c == KEY_F1 + 1) { a_umbenennen(); return; }
    if (c == KEY_F1 + 2) { if (such_text[0]) suche_weiter(0); else a_suche(); return; }
    if (c == KEY_F1 + 4) { a_neu_laden(); return; }
    if (c == 6 || ((mod & MOD_STRG) && (c == 'f' || c == 'F'))) { a_suche(); return; }
    if (fokus == 0) {
        int n = kn_sel;
        if (c == KEY_RUNTER) { if (n + 1 < kn_n) auswahl_neu(n + 1); }
        else if (c == KEY_HOCH) { if (n > 0) auswahl_neu(n - 1); }
        else if (c == KEY_POS1) auswahl_neu(0);
        else if (c == KEY_ENDE) auswahl_neu(kn_n - 1);
        else if (c == 0x0B) auswahl_neu(n - ((Y_STATUS - Y_PANE) / Z_H - 1));
        else if (c == 0x0C) auswahl_neu(n + ((Y_STATUS - Y_PANE) / Z_H - 1));
        else if (c == KEY_RECHTS) { if (kn[n].kinder && !kn[n].offen) aufklappen(n); else if (kn[n].offen && n + 1 < kn_n) auswahl_neu(n + 1); }
        else if (c == KEY_LINKS) { if (kn[n].offen) zuklappen(n); else { int e = eltern_von(n); if (e >= 0) auswahl_neu(e); } }
        else if (c == '\n' || c == '\r') { if (kn[n].offen) zuklappen(n); else if (kn[n].kinder) aufklappen(n); }
        else if (c == KEY_ENTF) a_loeschen();
        sichtbar_baum();
    } else {
        if (c == KEY_RUNTER) { if (wl_sel + 1 < wl_n) wl_sel++; }
        else if (c == KEY_HOCH) { if (wl_sel > 0) wl_sel--; }
        else if (c == KEY_POS1) { if (wl_n) wl_sel = 0; }
        else if (c == KEY_ENDE) { wl_sel = wl_n - 1; }
        else if (c == '\n' || c == '\r') a_bearbeiten();
        else if (c == KEY_ENTF) a_loeschen();
        sichtbar_liste();
    }
}

static uint64_t letzter_klick = 0; static int letzter_ziel = -9;

static void klick(int x, int y) {
    if (modus != M_NORMAL) {
        if (modus == M_TEXT) {
            if (y >= 240 && y < 262) { if (x >= 330 && x < 410) dlg_text_ok(); else if (x >= 420 && x < 506) modus = M_NORMAL; }
        } else if (modus == M_TYP) {
            static const uint32_t ty[6] = { REG_SZ, REG_DWORD, REG_BINARY, REG_MULTI_SZ, REG_EXPAND_SZ, REG_QWORD };
            for (int i = 0; i < 6; i++) if (y >= 150 + i * 26 && y < 150 + i * 26 + 22 && x >= 216 && x < 424) { wert_dialog_start(1, ty[i], ""); meldung[0] = 0; }
            if (y < 120 || y > 330 || x < 200 || x > 440) modus = M_NORMAL;
        } else if (modus == M_WERT) {
            if (y >= 290 && y < 312) { if (x >= 390 && x < 470) wert_uebernehmen(); else if (x >= 480 && x < 566) modus = M_NORMAL; }
            else if (y >= 178 && y < 198 && x >= 76 && x < 564) feld_aktiv = 0;
            else if (y >= 224 && y < 244 && x >= 76 && x < 564) feld_aktiv = 1;
        } else if (modus == M_JANEIN) {
            if (y >= 228 && y < 250) { if (x >= 330 && x < 410) dlg_janein_ok(); else if (x >= 420 && x < 506) modus = M_NORMAL; }
        } else if (modus == M_INFO) { if (y >= 228 && y < 250 && x >= 290 && x < 370) modus = M_NORMAL; }
        return;
    }
    meldung[0] = 0;
    if (y < Y_TOOL + 28) {
        for (int i = 0; i < N_TOOL; i++) if (x >= tool_x(i) && x < tool_x(i) + TOOL[i].w && y >= 3 && y < 25) tool_klick(i);
        return;
    }
    uint64_t jetzt = sys_get_ticks();
    if (y >= Y_PANE && y < Y_STATUS && x < BAUM_B) {
        fokus = 0;
        int i = kn_oben + (y - Y_PANE - 2) / Z_H;
        if (i >= 0 && i < kn_n) {
            int xk = 6 + kn[i].tiefe * 14;
            if (kn[i].kinder && x >= xk - 2 && x < xk + 12) { if (kn[i].offen) zuklappen(i); else aufklappen(i); if (kn_sel >= kn_n) kn_sel = kn_n - 1; }
            else {
                int doppel = (i == letzter_ziel && jetzt - letzter_klick < 45);
                if (i != kn_sel) auswahl_neu(i);
                if (doppel) { if (kn[i].offen) zuklappen(i); else if (kn[i].kinder) aufklappen(i); }
            }
            letzter_ziel = i; letzter_klick = jetzt;
        }
    } else if (y >= Y_PANE && y < Y_STATUS && x >= LIST_X) {
        fokus = 1;
        int i = wl_oben + (y - Y_PANE - KOPF_H - 2) / Z_H;
        if (y >= Y_PANE + KOPF_H && i >= 0 && i < wl_n) {
            int doppel = (1000 + i == letzter_ziel && jetzt - letzter_klick < 45);
            wl_sel = i;
            if (doppel) a_bearbeiten();
            letzter_ziel = 1000 + i; letzter_klick = jetzt;
        }
    }
}

static void scroll(int rasten) {
    if (modus != M_NORMAL) return;
    if (fokus == 0) {
        int zeilen = (Y_STATUS - Y_PANE) / Z_H;
        kn_oben += rasten * 3; if (kn_oben > kn_n - zeilen) kn_oben = kn_n - zeilen; if (kn_oben < 0) kn_oben = 0;
    } else {
        int zeilen = (Y_STATUS - Y_PANE - KOPF_H) / Z_H;
        wl_oben += rasten * 3; if (wl_oben > wl_n - zeilen) wl_oben = wl_n - zeilen; if (wl_oben < 0) wl_oben = 0;
    }
}

void _start(void) {
    win = win_create("Registrierungs-Editor", 30, 10, W_KLIENT + 6, H_KLIENT + 24);
    if (win < 0) sys_exit();
    kn = hole(MAX_KNOTEN * sizeof *kn); wl = hole(MAX_WERTE * sizeof *wl);
    if (!kn || !wl) sys_exit();
    {   static const struct menue_eintrag M[] = { { "Suchen", 'f', 1, MENUE_AKTIV } };
        win_menue(win, M, 1); }
    baum_start();
    aufklappen(0);
    /* HKCU gleich aufklappen, damit "Software" sichtbar ist */
    for (int i = 0; i < kn_n; i++) if (kn[i].tiefe == 0 && ci_gleich(kn[i].name, "HKEY_CURRENT_USER")) { aufklappen(i); break; }
    auswahl_neu(0);
    {   /* Aufruf mit einer .REG-Datei (Doppelklick im Explorer): erst nachfragen, nicht blind uebernehmen */
        char a[260]; int n = start_arg(a, sizeof a);
        if (n > 4 && a[n - 4] == '.' && gross(a[n - 3]) == 'R' && gross(a[n - 2]) == 'E' && gross(a[n - 1]) == 'G') {
            skopie(start_reg, a, sizeof start_reg);
            const char* nm = a; for (const char* q = a; *q; q++) if (*q == '\\') nm = q + 1;
            dlg_janein(Z_IMPORT_OK, "Registrierungsdatei", nm);
            skopie(dlg_text2, "in die Registrierung uebernehmen?", sizeof dlg_text2);
        }
    }
    struct event e;
    int laeuft = 1;
    while (laeuft) {
        evt_wait(&e);
        do {
            if (e.type == EVT_CLOSE) laeuft = 0;
            else if (e.type == EVT_REDRAW) dirty = 1;
            else if (e.type == EVT_KEY) taste(e.param1, e.param2);
            else if (e.type == EVT_CLICK) { klick(e.param1, e.param2); dirty = 1; }
            else if (e.type == EVT_SCROLL) { scroll(e.param1); dirty = 1; }
        } while (evt_poll(&e));
        if (dirty) { zeichnen(); dirty = 0; }
    }
    win_destroy(win);
    sys_exit();
}
