/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
/*
 * netzlw_ui.c - Systemsteuerung > Netzlaufwerke: Freigaben von Windows, Samba und NAS (\\Server\Freigabe, SMB) oder von einem
 * anderen Win95OS (IP[:Port]) als Laufwerk einbinden und wieder trennen. Kern: netzlw.c, Protokoll: smb.c.
 *
 * Das Kennwort wird nirgends gespeichert; nach dem Verbinden steht es auch nicht mehr im Feld. Verbindungen gelten bis zum
 * Trennen oder Herunterfahren (kein automatisches Wiederverbinden nach dem Start).
 */
#include "programme.h"
#include "netzlw.h"
#include "richtlinien.h"
#include "vfs.h"
#include "wm.h"
#include "framebuffer.h"
#include "widgets.h"
#include "string.h"
#include "sprache.h"
#include "tls.h"

#define NL_W 480
#define NL_H 372
#define NL_MAX 8

static int nl_win = -1;
WM_ID_REG(nl_win)
static struct wg_textfeld nl_lw, nl_adr, nl_ben, nl_kw;
static struct wg_liste nl_liste;
static char nl_zeilen[NL_MAX][120];
static const char* nl_zeiger[NL_MAX];
static int nl_anzahl;
static char nl_status[200];
static int nl_init;
/* Verschluesselte Freigabe: Fingerabdruck wartet auf Bestaetigung (0 = nein, sonst NETZLW_FP_NEU/_ANDERS) */
static int nl_fp_offen;
static uint8_t nl_fp[32];
static char nl_fp_ziel[96];

static void txt(char* d, const char* s, int max) { int i = 0; while (s[i] && i < max - 1) { d[i] = s[i]; i++; } d[i] = 0; }

/* Erster freier Buchstabe von Z abwaerts */
static char freier_buchstabe(void) {
    char alle[26]; int n = vfs_laufwerke_auflisten(alle, (int)sizeof alle);
    for (char c = 'Z'; c >= 'D'; c--) {
        int belegt = 0;
        for (int i = 0; i < n; i++) if (alle[i] == c) belegt = 1;
        if (!belegt) return c;
    }
    return 'Z';
}

static void liste_neu(void) {
    char l[NL_MAX]; nl_anzahl = netzlw_liste(l, NL_MAX);
    for (int i = 0; i < nl_anzahl; i++) {
        char* z = nl_zeilen[i]; z[0] = l[i]; z[1] = ':'; z[2] = ' '; z[3] = ' ';
        netzlw_beschreibung(l[i], z + 4, (int)sizeof nl_zeilen[i] - 4);
        nl_zeiger[i] = z;
    }
    int sel = nl_liste.ausgewaehlt;
    wg_liste_init(&nl_liste, nl_zeiger, nl_anzahl);
    nl_liste.ausgewaehlt = (sel >= 0 && sel < nl_anzahl) ? sel : -1;
}

static void nl_laden(void) {
    if (nl_init) return;
    nl_init = 1;
    char b[2] = { freier_buchstabe(), 0 };
    wg_textfeld_init(&nl_lw, b);
    wg_textfeld_init(&nl_adr, "");
    wg_textfeld_init(&nl_ben, "");
    wg_textfeld_init(&nl_kw, ""); nl_kw.maskiert = 1;
    nl_adr.aktiv = 1;
    nl_liste.ausgewaehlt = -1;
}

static void aktiv_setzen(struct wg_textfeld* f) {
    nl_lw.aktiv = nl_adr.aktiv = nl_ben.aktiv = nl_kw.aktiv = 0;
    if (f) f->aktiv = 1;
}

static void verbinden(void) {
    char fehler[160];
    if (nl_lw.laenge != 1) { txt(nl_status, tr("Ein Laufwerksbuchstabe wird gebraucht."), sizeof nl_status); return; }
    if (nl_adr.laenge == 0) { txt(nl_status, tr("Bitte eine Adresse eingeben."), sizeof nl_status); return; }
    txt(nl_status, tr("Verbinde..."), sizeof nl_status);
    wm_mark_dirty();
    if (!nl_fp_offen && memcmp(nl_adr.text, "https://", 8) == 0) {
        /* Erst den Fingerabdruck holen; ist er nicht schon bestaetigt, entscheidet der Nutzer (Anzeige unten) */
        int z = netzlw_https_pruefen(nl_adr.text, nl_fp, fehler, (int)sizeof fehler);
        if (z < 0) { txt(nl_status, tr(fehler), sizeof nl_status); return; }
        if (z != NETZLW_FP_BEKANNT) {
            nl_fp_offen = z;
            txt(nl_fp_ziel, nl_adr.text, sizeof nl_fp_ziel);
            txt(nl_status, tr(z == NETZLW_FP_ANDERS ? "Fingerabdruck anders als beim letzten Mal." : "Fingerabdruck pruefen."), sizeof nl_status);
            return;
        }
    }
    if (netzlw_verbinden(nl_lw.text[0], nl_adr.text, nl_ben.text, nl_kw.text, fehler, (int)sizeof fehler) == 0) {
        char z[200]; z[0] = 0; txt(z, tr("Verbunden: "), sizeof z);
        int n = (int)strlen(z); z[n++] = nl_lw.text[0] >= 'a' && nl_lw.text[0] <= 'z' ? (char)(nl_lw.text[0] - 32) : nl_lw.text[0]; z[n++] = ':'; z[n] = 0;
        txt(nl_status, z, sizeof nl_status);
        wg_textfeld_init(&nl_kw, ""); nl_kw.maskiert = 1;
        char b[2] = { freier_buchstabe(), 0 };
        int akt = nl_lw.aktiv; wg_textfeld_init(&nl_lw, b); nl_lw.aktiv = akt;
        liste_neu();
    } else {
        txt(nl_status, tr(fehler), sizeof nl_status);
    }
}

static void fp_bestaetigt(int ja) {
    int war = nl_fp_offen; nl_fp_offen = 0;
    if (!war) return;
    if (!ja) { txt(nl_status, tr("Abgebrochen, nicht verbunden."), sizeof nl_status); return; }
    if (netzlw_https_bestaetigen(nl_fp_ziel, nl_fp) != 0) { txt(nl_status, tr("Bestaetigung liess sich nicht speichern."), sizeof nl_status); return; }
    verbinden();
}

static void trennen(void) {
    if (nl_liste.ausgewaehlt < 0 || nl_liste.ausgewaehlt >= nl_anzahl) return;
    char b = nl_zeilen[nl_liste.ausgewaehlt][0], fehler[160];
    if (netzlw_trennen(b, fehler, (int)sizeof fehler) == 0) {
        char z[200]; z[0] = 0; txt(z, tr("Getrennt: "), sizeof z);
        int n = (int)strlen(z); z[n++] = b; z[n++] = ':'; z[n] = 0;
        txt(nl_status, z, sizeof nl_status);
        nl_liste.ausgewaehlt = -1;
    } else txt(nl_status, tr(fehler), sizeof nl_status);
    liste_neu();
}

static void nl_paint(int id, uint32_t x, uint32_t y, uint32_t w, uint32_t h) {
    (void)id;
    fb_fill_rect(x, y, w, h, WG_HINTERGRUND);
    int32_t X = (int32_t)x, Y = (int32_t)y;
    liste_neu();
    wg_gruppe(X, Y, NL_W - 24, 182, "Neues Netzlaufwerk");
    wg_text(X + 10, Y + 26, "Laufwerk:", 0);
    wg_textfeld_zeichnen(&nl_lw, X + 110, Y + 22, 40);
    wg_text(X + 10, Y + 52, "Adresse:", 0);
    wg_textfeld_zeichnen(&nl_adr, X + 110, Y + 48, 330);
    wg_text(X + 10, Y + 78, "Benutzer:", 0);
    wg_textfeld_zeichnen(&nl_ben, X + 110, Y + 74, 200);
    wg_text(X + 10, Y + 104, "Kennwort:", 0);
    wg_textfeld_zeichnen(&nl_kw, X + 110, Y + 100, 200);
    wg_text(X + 10, Y + 128, "\\\\Server\\Freigabe (SMB), IP[:Port], https://IP[:Port]", 1);
    wg_text(X + 10, Y + 142, "Ohne Benutzer: Gastzugang. Kennwort wird nicht gespeichert.", 1);
    wg_knopf(X + 10, Y + 154, 140, WG_KNOPF_H, "Verbinden", 0, 1);

    wg_text(X, Y + 192, nl_status, 0);

    if (nl_fp_offen) {
        /* Bestaetigung: Fingerabdruck der Gegenseite, in zwei Zeilen */
        wg_gruppe(X, Y + 214, NL_W - 24, 140, "Fingerabdruck der Freigabe (SHA-256)");
        char t[100]; tls_fingerabdruck_text(nl_fp, 32, t);
        char a1[50], a2[50]; txt(a1, t, 48); txt(a2, t + 48, sizeof a2);
        wg_text(X + 10, Y + 234, a1, 0);
        wg_text(X + 10, Y + 250, a2, 0);
        wg_text(X + 10, Y + 272, nl_fp_offen == NETZLW_FP_ANDERS ? "Achtung: anders als der beim letzten Mal bestaetigte." : "Mit Dateifreigabe > Details >> am anderen Rechner", nl_fp_offen != NETZLW_FP_ANDERS);
        wg_text(X + 10, Y + 288, nl_fp_offen == NETZLW_FP_ANDERS ? "Vergleich: Dateifreigabe > Details >> dort." : "vergleichen. Stimmt er, ist es dieser Rechner.", 1);
        wg_knopf(X + 10, Y + 316, 170, WG_KNOPF_H, "Stimmt - verbinden", 0, 1);
        wg_knopf(X + 190, Y + 316, 110, WG_KNOPF_H, "Abbrechen", 0, 1);
        return;
    }

    wg_gruppe(X, Y + 214, NL_W - 24, 140, "Verbundene Laufwerke");
    wg_liste_zeichnen(&nl_liste, X + 10, Y + 232, NL_W - 44, 84);
    wg_knopf(X + 10, Y + 322, 140, WG_KNOPF_H, "Trennen", 0, nl_liste.ausgewaehlt >= 0);
}

static struct wg_textfeld* felder[4];

static void nl_event(int id, int type, int p1, int p2) {
    if (type == WM_EVENT_CLOSE) { wm_destroy_window(id); nl_win = -1; return; }
    felder[0] = &nl_lw; felder[1] = &nl_adr; felder[2] = &nl_ben; felder[3] = &nl_kw;
    if (type == WM_EVENT_KEY) {
        int a = -1; for (int i = 0; i < 4; i++) if (felder[i]->aktiv) a = i;
        char c = (char)p1;
        if (c == '\t') { aktiv_setzen(felder[(a + 1) & 3]); wm_mark_dirty(); return; }
        if (a < 0) return;
        if (a == 0 && c >= 32 && c < 127 && nl_lw.laenge >= 1 && c != '\b') { nl_lw.text[0] = c; nl_lw.cursor = 1; nl_lw.text[1] = 0; wm_mark_dirty(); return; }   /* Buchstabe ersetzen */
        if (a == 0 && c >= 'a' && c <= 'z') c = (char)(c - 32);
        int r = wg_textfeld_taste(felder[a], c);
        if (r == 2) { verbinden(); wm_mark_dirty(); return; }
        if (r) wm_mark_dirty();
        return;
    }
    if (type != WM_EVENT_CLICK) return;
    int32_t ox, oy; wm_client_offset(id, &ox, &oy);
    int32_t rx = p1 - ox, ry = p2 - oy;
    if (nl_fp_offen) {
        if (wg_knopf_getroffen(10, 316, 170, WG_KNOPF_H, rx, ry)) fp_bestaetigt(1);
        else if (wg_knopf_getroffen(190, 316, 110, WG_KNOPF_H, rx, ry)) fp_bestaetigt(0);
        wm_mark_dirty();
        return;
    }
    if (wg_textfeld_getroffen(110, 22, 40, rx, ry)) aktiv_setzen(&nl_lw);
    else if (wg_textfeld_getroffen(110, 48, 330, rx, ry)) aktiv_setzen(&nl_adr);
    else if (wg_textfeld_getroffen(110, 74, 200, rx, ry)) aktiv_setzen(&nl_ben);
    else if (wg_textfeld_getroffen(110, 100, 200, rx, ry)) aktiv_setzen(&nl_kw);
    else if (wg_knopf_getroffen(10, 154, 140, WG_KNOPF_H, rx, ry)) verbinden();
    else if (wg_knopf_getroffen(10, 322, 140, WG_KNOPF_H, rx, ry)) trennen();
    else wg_liste_klick(&nl_liste, 10, 232, NL_W - 44, 84, rx, ry);
    wm_mark_dirty();
}

void programm_netzlaufwerke_open(void) {
    if (!richtlinie_erlaubt(RL_KEIN_NETZWERK)) return;
    nl_laden();
    if (nl_win >= 0) { wm_focus_window(nl_win); return; }
    nl_win = wm_create_window("Netzlaufwerke", 110, 40, NL_W, NL_H + 24, 0);
    if (nl_win >= 0) { wm_set_paint_callback(nl_win, nl_paint); wm_set_event_callback(nl_win, nl_event); }
    wm_mark_dirty();
}
