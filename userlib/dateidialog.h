/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
#ifndef DATEIDIALOG_H
#define DATEIDIALOG_H

/*
 * dateidialog.h — gemeinsamer Oeffnen-/Speichern-Dialog fuer Win95OS-Programme.
 *
 * Header-only. Der Dialog laeuft im Fenster des Programms: er faellt in seine
 * eigene Ereignisschleife, zeichnet die ganze Zeichenflaeche (bw x bh) und gibt
 * danach zurueck. Das Programm muss anschliessend selbst neu zeichnen.
 *
 *   int datei_dialog(win, bw, bh, speichern, titel, ext, pfad)
 *     speichern : 0 = Oeffnen (Datei muss existieren), 1 = Speichern
 *     ext       : Dateiendung als Filter ("BMP", mehrere mit ';': "BMP;PNG"), oder 0/"" fuer alle Dateien.
 *                 Beim Speichern wird sie angehaengt, falls kein Punkt im Namen ist.
 *     pfad      : Ein/Aus, mind. 260 Byte. Ein: Startordner (meist eigene_ordner()) oder
 *                 voller Pfad einer Datei (dann Ordner + Name vorbelegt).
 *                 Aus: voller Pfad der gewaehlten Datei.
 *   Rueckgabe: 1 = gewaehlt, 0 = abgebrochen, -1 = Fenster wurde geschlossen
 *              (Programm soll sich beenden).
 *
 * Bedienung: Pfeile hoch/runter, Bild hoch/runter, Pos1/Ende waehlen; Enter oeffnet
 * Ordner bzw. bestaetigt; Tippen aendert den Dateinamen; Esc bricht ab; Doppelklick.
 * Ordner "..": eine Ebene hoch. Beim Speichern ueber eine vorhandene Datei: zweites
 * Enter bestaetigt das Ueberschreiben.
 */

#include "w95lib.h"
#include "widgets.h"
#include "framebuffer_user.h"

#define DD_MAX   400
#define DD_NAME  80

struct dd_eintrag { char name[DD_NAME]; uint32_t groesse; uint8_t ordner; };

static struct dd_eintrag dd_liste[DD_MAX];
static int dd_anzahl;

static int dd_laenge(const char* s) { int n = 0; while (s[n]) n++; return n; }
static void dd_kopie(char* d, const char* s, int max) { int i = 0; while (s[i] && i < max - 1) { d[i] = s[i]; i++; } d[i] = 0; }
static char dd_gross(char c) { return (c >= 'a' && c <= 'z') ? (char)(c - 32) : c; }

/* Filter: eine Endung ("BMP") oder mehrere durch ';' getrennt ("BMP;PNG;JPG"); leer = alle */
static int dd_endet_mit(const char* name, const char* exts) {
    int n = dd_laenge(name);
    if (!exts || !exts[0]) return 1;
    const char* p = exts;
    while (*p) {
        int e = 0; while (p[e] && p[e] != ';') e++;
        if (e > 0 && n >= e + 1 && name[n - e - 1] == '.') {
            int ok = 1;
            for (int i = 0; i < e; i++) if (dd_gross(name[n - e + i]) != dd_gross(p[i])) { ok = 0; break; }
            if (ok) return 1;
        }
        p += e; if (*p == ';') p++;
    }
    return 0;
}
/* erste Endung der Liste (fuer das Anhaengen beim Speichern) */
static int dd_erste_ext(const char* exts, char* out) {
    int e = 0; while (exts[e] && exts[e] != ';' && e < 15) { out[e] = exts[e]; e++; }
    out[e] = 0; return e;
}

static int dd_hat_punkt(const char* s) { for (int i = 0; s[i]; i++) if (s[i] == '.') return 1; return 0; }

static void dd_verbinden(char* out, const char* ordner, const char* name) {
    int n = dd_laenge(ordner);
    dd_kopie(out, ordner, 260);
    if (n > 0 && out[n - 1] != '\\' && n < 258) { out[n++] = '\\'; out[n] = 0; }
    int i = 0; while (name[i] && n < 259) out[n++] = name[i++];
    out[n] = 0;
}

static void dd_eine_ebene_hoch(char* ordner) {
    int n = dd_laenge(ordner);
    while (n > 0 && ordner[n - 1] == '\\') n--;
    while (n > 0 && ordner[n - 1] != '\\') n--;
    if (n <= 0) { ordner[0] = 'C'; ordner[1] = ':'; ordner[2] = '\\'; ordner[3] = 0; return; }
    ordner[n] = 0;
    if (n > 3) ordner[n - 1] = 0;        /* abschliessenden '\' weg, ausser bei "C:\" */
}

static int dd_ist_wurzel(const char* ordner) {
    int n = dd_laenge(ordner);
    return n <= 3;
}

static void dd_lesen(const char* ordner, const char* ext) {
    dd_anzahl = 0;
    if (!dd_ist_wurzel(ordner)) {
        dd_kopie(dd_liste[0].name, "..", DD_NAME); dd_liste[0].ordner = 1; dd_liste[0].groesse = 0;
        dd_anzahl = 1;
    }
    int h = dir_open(ordner);
    if (h < 0) return;
    static struct dir_eintrag e;
    /* zwei Durchgaenge: erst Ordner, dann Dateien */
    for (int durchgang = 0; durchgang < 2; durchgang++) {
        if (durchgang == 1) { dir_close(h); h = dir_open(ordner); if (h < 0) return; }
        while (dd_anzahl < DD_MAX && dir_read(h, &e) == 0) {
            if (e.name[0] == 0) continue;
            if (e.name[0] == '.' && (e.name[1] == 0 || (e.name[1] == '.' && e.name[2] == 0))) continue;
            int ordner_ = (e.attribute & 0x10) != 0;
            if (ordner_ != (durchgang == 0)) continue;
            if (!ordner_ && ext && ext[0] && !dd_endet_mit(e.name, ext)) continue;
            if (dd_laenge(e.name) >= DD_NAME) continue;
            /* einsortieren (Einfuegesortierung nach Name, ohne Gross/Klein) */
            int pos = dd_anzahl;
            while (pos > 0 && dd_liste[pos - 1].ordner == (uint8_t)ordner_ && dd_liste[pos - 1].name[0] != '.') {
                const char* a = dd_liste[pos - 1].name; const char* b = e.name; int k = 0;
                while (a[k] && dd_gross(a[k]) == dd_gross(b[k])) k++;
                if (dd_gross(a[k]) <= dd_gross(b[k])) break;
                pos--;
            }
            for (int i = dd_anzahl; i > pos; i--) dd_liste[i] = dd_liste[i - 1];
            dd_kopie(dd_liste[pos].name, e.name, DD_NAME);
            dd_liste[pos].groesse = e.groesse; dd_liste[pos].ordner = (uint8_t)ordner_;
            dd_anzahl++;
        }
    }
    dir_close(h);
}

static int datei_dialog(int win, int bw, int bh, int speichern, const char* titel, const char* ext, char* pfad) {
    char ordner[260], name[96];
    ordner[0] = 0; name[0] = 0;
    {   /* Startwert: Ordner oder Ordner\Datei */
        char tmp[260]; dd_kopie(tmp, pfad, 260);
        int n = dd_laenge(tmp), p = n;
        while (p > 0 && tmp[p - 1] != '\\') p--;
        struct dir_eintrag st;
        if (n > 0 && file_stat(tmp, &st) == 0 && (st.attribute & 0x10)) { dd_kopie(ordner, tmp, 260); }
        else if (p > 0) { dd_kopie(name, tmp + p, 96); tmp[p - 1 > 2 ? p - 1 : p] = 0; dd_kopie(ordner, tmp, 260); }
        else if (n > 0) dd_kopie(name, tmp, 96);
        if (!ordner[0]) dd_kopie(ordner, "C:\\", 260);
        { int m = dd_laenge(ordner); while (m > 3 && ordner[m - 1] == '\\') ordner[--m] = 0; }
    }
    dd_lesen(ordner, ext);
    int sel = -1, oben = 0, ueberschr = 0;
    uint64_t letzter_klick = 0; int letzter_idx = -2;
    int zieh = 0;   /* Schiebergriff der Bildlaufleiste + 1 */
    wg_fenster_setzen(win);
    const int LX = 8, LY = 52, ZH = 16;
    int LB = bw - 16;
    int zeilen = (bh - LY - 74) / ZH; if (zeilen < 3) zeilen = 3;
    int LH = zeilen * ZH + 4;
    int FY = LY + LH + 8;           /* Dateiname-Feld */
    int BY = FY + 28;               /* Schaltflaechen */
    int ergebnis = 0, fertig = 0;
    int neu = 1;
    int markiert = name[0] != 0;    /* vorgeschlagener Name ist markiert: Tippen ersetzt ihn (wie in Windows) */
    struct event ev;
    char meldung[64]; meldung[0] = 0;

    while (!fertig) {
        if (neu) {
            gfx_fill_rect(win, 0, 0, bw, bh, COLOR_GREY);
            gfx_fill_rect(win, 0, 0, bw, 22, COLOR_NAVY);
            gfx_draw_text(win, 8, 3, titel, COLOR_WHITE);
            gfx_draw_text(win, 8, 28, "Ordner:", COLOR_BLACK);
            gfx_fill_rect(win, 72, 26, bw - 80, 20, COLOR_WHITE);
            zeiger_bereich(72, 26, bw - 80, 20, ZG_TEXT);
            gfx_draw_bevel(win, 72, 26, bw - 80, 20, 0);
            { char kurz[64]; int n = dd_laenge(ordner); int maxz = (bw - 84) / 8; if (maxz > 62) maxz = 62;
              if (n > maxz) { kurz[0] = '.'; kurz[1] = '.'; dd_kopie(kurz + 2, ordner + n - (maxz - 2), 62); } else dd_kopie(kurz, ordner, 64);
              gfx_draw_text(win, 76, 28, kurz, COLOR_BLACK); }
            gfx_fill_rect(win, LX, LY, LB, LH, COLOR_WHITE);
            gfx_draw_bevel(win, LX, LY, LB, LH, 0);
            for (int i = 0; i < zeilen; i++) {
                int idx = oben + i;
                if (idx >= dd_anzahl) break;
                int y = LY + 2 + i * ZH;
                uint32_t fg = COLOR_BLACK;
                if (idx == sel) { gfx_fill_rect(win, LX + 2, y, LB - 4, ZH, COLOR_NAVY); fg = COLOR_WHITE; }
                char zl[96];
                zl[0] = dd_liste[idx].ordner ? '[' : ' ';
                dd_kopie(zl + 1, dd_liste[idx].name, 60);
                if (dd_liste[idx].ordner) { int m = dd_laenge(zl); zl[m] = ']'; zl[m + 1] = 0; }
                gfx_draw_text(win, LX + 6, y, zl, fg);
                if (!dd_liste[idx].ordner) {
                    char gs[16]; uint32_t g = dd_liste[idx].groesse; int p = 0; char t[12]; int l = 0;
                    const char* einh = " B";
                    if (g >= 10u * 1024 * 1024) { g >>= 20; einh = " MB"; } else if (g >= 10u * 1024) { g >>= 10; einh = " KB"; }
                    if (g == 0) t[l++] = '0';
                    while (g) { t[l++] = (char)('0' + g % 10); g /= 10; }
                    while (l) gs[p++] = t[--l];
                    for (int k = 0; einh[k]; k++) gs[p++] = einh[k];
                    gs[p] = 0;
                    gfx_draw_text(win, LX + LB - 8 - (dd_anzahl > zeilen ? WG_ROLLBALKEN_B : 0) - p * 8, y, gs, fg);
                }
            }
            /* Bildlaufleiste (Mausrad, Klick = seitenweise) */
            wg_fenster_setzen(win);
            if (dd_anzahl > zeilen)
                wg_rollbalken_zeichnen(LX + LB - WG_ROLLBALKEN_B - 2, LY + 2, LH - 4, dd_anzahl, zeilen, oben);
            gfx_draw_text(win, 8, FY + 3, "Name:", COLOR_BLACK);
            gfx_fill_rect(win, 72, FY, bw - 80, 20, COLOR_WHITE);
            zeiger_bereich(72, FY, bw - 80, 20, ZG_TEXT);
            gfx_draw_bevel(win, 72, FY, bw - 80, 20, 0);
            { char z[100]; int n = dd_laenge(name); int maxz = (bw - 90) / 8; if (maxz > 90) maxz = 90;
              const char* sn = name; if (n > maxz) sn = name + (n - maxz);
              dd_kopie(z, sn, 96); int m = dd_laenge(z); z[m] = '_'; z[m + 1] = 0;
              if (markiert && z[0]) { gfx_fill_rect(win, 75, FY + 2, dd_laenge(z) * 8 + 2, 16, COLOR_NAVY); gfx_draw_text(win, 76, FY + 2, z, COLOR_WHITE); }
              else gfx_draw_text(win, 76, FY + 2, z, COLOR_BLACK); }
            wg_knopf(bw - 188, BY, 84, 24, speichern ? "Speichern" : "Oeffnen", 0, 1);
            wg_knopf(bw - 96, BY, 88, 24, "Abbrechen", 0, 1);
            if (meldung[0]) gfx_draw_text(win, 8, BY + 4, meldung, COLOR_RED);
            else gfx_draw_text(win, 8, BY + 4, ext && ext[0] ? ext : "*", COLOR_DARK_GREY);
            neu = 0;
        }
        if (!evt_wait(&ev)) continue;
        do {
            if (ev.type == EVT_CLOSE) { ergebnis = -1; fertig = 1; break; }
            if (ev.type == EVT_REDRAW) { neu = 1; continue; }
            int aktiv = 0;      /* Enter / Doppelklick / Schaltflaeche */
            if (ev.type == EVT_KEY) {
                int c = ev.param1;
                meldung[0] = 0;
                if (c == 27) { ergebnis = 0; fertig = 1; break; }
                else if (c == KEY_HOCH) { if (sel > 0) sel--; else if (sel < 0 && dd_anzahl) sel = 0; neu = 1; }
                else if (c == KEY_RUNTER) { if (sel < dd_anzahl - 1) sel++; neu = 1; }
                else if (c == 0x0B) { sel -= zeilen; if (sel < 0) sel = dd_anzahl ? 0 : -1; neu = 1; }
                else if (c == 0x0C) { sel += zeilen; if (sel > dd_anzahl - 1) sel = dd_anzahl - 1; neu = 1; }
                else if (c == KEY_POS1) { sel = dd_anzahl ? 0 : -1; neu = 1; }
                else if (c == KEY_ENDE) { sel = dd_anzahl - 1; neu = 1; }
                else if (c == '\n' || c == '\r') aktiv = 1;
                else if (c == '\b') { int n = dd_laenge(name); if (markiert) { name[0] = 0; markiert = 0; } else if (n) name[n - 1] = 0; ueberschr = 0; neu = 1; }
                else if (c >= 32 && c < 127 && c != '\\' && c != '/' && c != ':' && c != '*' && c != '?' && c != '"' && c != '<' && c != '>' && c != '|') {
                    if (markiert) { name[0] = 0; markiert = 0; }
                    int n = dd_laenge(name); if (n < 90) { name[n] = (char)c; name[n + 1] = 0; } ueberschr = 0; neu = 1;
                }
                if (neu && sel >= 0 && (c == KEY_HOCH || c == KEY_RUNTER || c == 0x0B || c == 0x0C || c == KEY_POS1 || c == KEY_ENDE)) {
                    if (sel < oben) oben = sel;
                    if (sel >= oben + zeilen) oben = sel - zeilen + 1;
                    if (!dd_liste[sel].ordner) { dd_kopie(name, dd_liste[sel].name, 96); markiert = 1; }
                    ueberschr = 0;
                }
            } else if (ev.type == EVT_SCROLL) {
                /* Mausrad: 3 Zeilen je Raste, ohne die Auswahl zu aendern */
                int mx_ = dd_anzahl - zeilen; if (mx_ < 0) mx_ = 0;
                oben += ev.param1 * 3;
                if (oben > mx_) oben = mx_;
                if (oben < 0) oben = 0;
                neu = 1;
            } else if (ev.type == EVT_MOVE && zieh) {
                if (!mouse_left_held()) zieh = 0;
                else { oben = wg_rollbalken_ziehen(LY + 2, LH - 4, dd_anzahl, zeilen, zieh - 1, ev.param2); neu = 1; }
            } else if (ev.type == EVT_CLICK) {
                int x = ev.param1, y = ev.param2;
                meldung[0] = 0;
                int pos = oben, versatz = -1;
                if (dd_anzahl > zeilen && wg_rollbalken_klick(LX + LB - WG_ROLLBALKEN_B - 2, LY + 2, LH - 4, dd_anzahl, zeilen, 1, &pos, &versatz, x, y)) {
                    oben = pos; zieh = versatz >= 0 ? versatz + 1 : 0;
                    neu = 1;
                } else if (x >= LX && x < LX + LB && y >= LY + 2 && y < LY + 2 + zeilen * ZH) {
                    int idx = oben + (y - LY - 2) / ZH;
                    if (idx < dd_anzahl) {
                        uint64_t jetzt = sys_get_ticks();
                        if (idx == letzter_idx && jetzt - letzter_klick < 45) aktiv = 1;
                        sel = idx; letzter_idx = idx; letzter_klick = jetzt;
                        if (!dd_liste[idx].ordner) { dd_kopie(name, dd_liste[idx].name, 96); markiert = 1; }
                        ueberschr = 0; neu = 1;
                    }
                } else if (y >= BY && y < BY + 24 && x >= bw - 188 && x < bw - 104) aktiv = 1;
                else if (y >= BY && y < BY + 24 && x >= bw - 96 && x < bw - 8) { ergebnis = 0; fertig = 1; break; }
            }
            if (aktiv) {
                /* Ordner gewaehlt (und Namensfeld unveraendert gegenueber der Auswahl)? */
                if (sel >= 0 && dd_liste[sel].ordner) {
                    if (dd_liste[sel].name[0] == '.' && dd_liste[sel].name[1] == '.') dd_eine_ebene_hoch(ordner);
                    else { char t[260]; dd_verbinden(t, ordner, dd_liste[sel].name); dd_kopie(ordner, t, 260); }
                    dd_lesen(ordner, ext); sel = -1; oben = 0; letzter_idx = -2; neu = 1;
                } else if (name[0]) {
                    char voll[260], nn[100]; dd_kopie(nn, name, 96);
                    if (speichern && ext && ext[0] && !dd_hat_punkt(nn)) { char e1[16]; dd_erste_ext(ext, e1); int m = dd_laenge(nn); nn[m++] = '.'; for (int i = 0; e1[i] && m < 98; i++) nn[m++] = e1[i]; nn[m] = 0; }
                    dd_verbinden(voll, ordner, nn);
                    struct dir_eintrag st;
                    int da = (file_stat(voll, &st) == 0);
                    if (da && (st.attribute & 0x10)) {
                        dd_kopie(ordner, voll, 260); dd_lesen(ordner, ext); sel = -1; oben = 0; name[0] = 0; neu = 1;
                    } else if (!speichern && !da) { dd_kopie(meldung, "Datei nicht gefunden.", 64); neu = 1; }
                    else if (speichern && da && !ueberschr) { dd_kopie(meldung, "Existiert - Enter = ueberschreiben", 64); ueberschr = 1; neu = 1; }
                    else { dd_kopie(pfad, voll, 260); ergebnis = 1; fertig = 1; break; }
                }
            }
        } while (evt_poll(&ev));
    }
    return ergebnis;
}

#endif /* DATEIDIALOG_H */
