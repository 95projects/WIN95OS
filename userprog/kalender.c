/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
/*
 * kalender.c — Win95OS Kalender (Userspace)
 *
 * Monatsansicht (Woche beginnt Montag) mit Kalenderwochen (ISO 8601), bundesweiten Feiertagen,
 * heutigem Tag und Terminen. Termine stehen in einer Textdatei (eine Zeile je Termin:
 * "JJJJ-MM-TT Text", JJJJ = 0000 bedeutet "jedes Jahr", z.B. Geburtstage) und werden bei jeder
 * Aenderung gespeichert. Standarddatei C:\KALENDER.KAL; Doppelklick auf eine .KAL-Datei im Explorer
 * oeffnet diese Datei.
 *
 * Tasten (jeweils auch als Knopf):
 *   Pfeile links/rechts   Tag zurueck/vor        Pfeile hoch/runter   Woche zurueck/vor
 *   Strg+links/rechts     Monat zurueck/vor      Strg+hoch/runter     Jahr zurueck/vor
 *   , oder <   Monat zurueck     . oder >   Monat vor     h oder Pos1   heute
 *   n oder Enter   neuer Termin (Text eingeben, Enter = speichern, Esc = abbrechen, Strg+J = jaehrlich)
 *   Tab   naechster Termin des Tages     Entf   Termin loeschen (zweimal druecken)
 *   v / f   vorheriger / folgender Tag mit Termin      g   gehe zu Datum (TT.MM.JJJJ)
 * Maus: Tag anklicken (Doppelklick = neuer Termin), Termin in der Liste anklicken.
 * Feiertage: nur die bundesweit einheitlichen (keine Landesfeiertage).
 */
#include "w95lib.h"
#include "leiste.h"
#include "kalenderkern.h"

#define KLIENT_B 448
#define RAND_X 8
#define KW_B 40
#define ZELLE_B 56
#define ZELLE_H 38
#define TITEL_H 30
#define KOPF_H 20
#define GITTER_H (6 * ZELLE_H)
#define PANEL_H 172
#define STAT_H 24
#define LISTE_ZEILEN 6
#define STANDARD_DATEI "C:\\KALENDER.KAL"

static int win, LH;
static int dirty = 1;
static kal_termin_t term[KAL_MAX_TERMINE];
static int tn;
static int sj = 2026, sm = 1, sd = 1;           /* markierter Tag (bestimmt auch den angezeigten Monat) */
static int hj = 2026, hm = 1, hd = 1, hh, hmin; /* heute */
static int sel_t;                               /* markierter Termin in der Tagesliste */
static int modus;                               /* 0 normal, 1 neuer Termin, 2 gehe zu Datum */
static char eing[KAL_TEXT_LEN + 1];
static int eing_n, jaehrlich;
static char meldung[100];
static char pfad[260] = STANDARD_DATEI;
static int nur_lesen;                           /* Datei war unvollstaendig lesbar: nicht ueberschreiben */
static int loesch_warn = -1, meldung_ok;
static uint64_t letzter_klick; static int letzte_zelle = -1;

static const char* MONAT[12] = { "Januar", "Februar", "Maerz", "April", "Mai", "Juni", "Juli", "August",
                                 "September", "Oktober", "November", "Dezember" };
static const char* WTAG[7] = { "Montag", "Dienstag", "Mittwoch", "Donnerstag", "Freitag", "Samstag", "Sonntag" };
static const char* WKURZ[7] = { "Mo", "Di", "Mi", "Do", "Fr", "Sa", "So" };

static int slen(const char* s) { int n = 0; while (s[n]) n++; return n; }
static void scopy(char* d, const char* s, int max) { int i = 0; while (s[i] && i < max - 1) { d[i] = s[i]; i++; } d[i] = 0; }
static void sapp(char* d, const char* s, int max) { int n = slen(d), i = 0; while (s[i] && n < max - 1) d[n++] = s[i++]; d[n] = 0; }
static void zahl(char* b, int v) { char t[16]; int l = 0, p = 0; if (v < 0) { b[p++] = '-'; v = -v; } if (!v) t[l++] = '0'; while (v) { t[l++] = (char)('0' + v % 10); v /= 10; } while (l) b[p++] = t[--l]; b[p] = 0; }
static void sappz(char* d, int v, int max) { char t[16]; zahl(t, v); sapp(d, t, max); }
static void melde(const char* t) { scopy(meldung, t, 100); meldung_ok = 0; dirty = 1; }
static void melde_ok(const char* t) { melde(t); meldung_ok = 1; }
static const char* dateiname(const char* p) { const char* n = p; for (; *p; p++) if (*p == '\\' || *p == '/') n = p + 1; return n; }

/* ───────────── Datei ───────────── */
static char dpuf[KAL_MAX_TERMINE * (KAL_TEXT_LEN + 16) + 64];

/* Rueckgabe: 0 ok, 1 Datei fehlt, -1 Fehler. *ignoriert = Anzahl nicht lesbarer Zeilen */
static int laden(const char* p, int* ignoriert) {
    int fd = file_open(p);
    *ignoriert = 0; tn = 0; nur_lesen = 0;
    if (fd < 0) return 1;
    int n = file_read(fd, dpuf, sizeof(dpuf) - 1);
    file_close(fd);
    if (n < 0) return -1;
    dpuf[n] = 0;
    int zs = 0;
    for (int i = 0; i <= n; i++) {
        if (i == n || dpuf[i] == '\n') {
            int len = i - zs;
            while (len > 0 && dpuf[zs + len - 1] == '\r') len--;
            if (len > 0) {
                if (tn >= KAL_MAX_TERMINE) { nur_lesen = 1; (*ignoriert)++; }
                else if (kal_zeile_lesen(dpuf + zs, len, &term[tn]) == 0) tn++;
                else (*ignoriert)++;
            }
            zs = i + 1;
        }
    }
    if (n >= (int)sizeof(dpuf) - 1) nur_lesen = 1;
    return 0;
}

static int speichern(void) {
    if (nur_lesen) { melde("Datei war zu gross/unvollstaendig - wird nicht ueberschrieben."); return -1; }
    int p = 0;
    for (int i = 0; i < tn; i++) p += kal_zeile_schreiben(&term[i], dpuf + p);
    file_delete(pfad);
    if (file_create(pfad) != 0) { melde("Speichern fehlgeschlagen (Datei nicht anlegbar)!"); return -1; }
    int fd = file_open(pfad);
    if (fd < 0) { melde("Speichern fehlgeschlagen!"); return -1; }
    int w = p ? file_write(fd, dpuf, (size_t)p) : 0;
    file_close(fd);
    if (w != p) { melde("Speichern fehlgeschlagen (nicht alles geschrieben)!"); return -1; }
    return 0;
}

/* ───────────── Zustand ───────────── */
static int tagesliste(int j, int m, int d, int* idx, int max) {
    int n = 0;
    for (int i = 0; i < tn && n < max; i++) if (kal_trifft(&term[i], j, m, d)) idx[n++] = i;
    return n;
}
static int hat_termin(int j, int m, int d) {
    for (int i = 0; i < tn; i++) if (kal_trifft(&term[i], j, m, d)) return 1;
    return 0;
}
static int im_bereich(int j) { return j >= KAL_JAHR_MIN && j <= KAL_JAHR_MAX; }

static void auswahl_setzen(int j, int m, int d) {
    if (!im_bereich(j)) return;
    sj = j; sm = m; sd = d; sel_t = 0; loesch_warn = -1; dirty = 1;
}
static void tage_weiter(int n) {
    int j = sj, m = sm, d = sd;
    kal_addiere(&j, &m, &d, n);
    auswahl_setzen(j, m, d);
}
static void monate_weiter(int n) {          /* Tageszahl bleibt erhalten, wird ggf. gekuerzt */
    int m = sm - 1 + n, j = sj;
    while (m < 0) { m += 12; j--; }
    while (m > 11) { m -= 12; j++; }
    int d = sd, mt = kal_monatstage(j, m + 1);
    if (d > mt) d = mt;
    auswahl_setzen(j, m + 1, d);
}
static void heute(void) { auswahl_setzen(hj, hm, hd); }

static void zeit_holen(void) {
    int j, m, d, h, mi;
    datum_zeit(&j, &m, &d, &h, &mi, 0);
    if (j < KAL_JAHR_MIN || j > KAL_JAHR_MAX || m < 1 || m > 12 || d < 1 || d > 31) { j = 2026; m = 1; d = 1; h = mi = 0; }
    if (j != hj || m != hm || d != hd || h != hh || mi != hmin) dirty = 1;
    hj = j; hm = m; hd = d; hh = h; hmin = mi;
}

/* Naechster/vorheriger Tag mit Termin, hoechstens 10 Jahre weit */
static void termin_suchen(int richtung) {
    int j = sj, m = sm, d = sd;
    for (int i = 0; i < 3660; i++) {
        kal_addiere(&j, &m, &d, richtung);
        if (!im_bereich(j)) break;
        if (hat_termin(j, m, d)) { auswahl_setzen(j, m, d); return; }
    }
    melde(richtung > 0 ? "Kein folgender Termin in den naechsten 10 Jahren." : "Kein frueherer Termin in den letzten 10 Jahren.");
}

static void eingabe_starten(int art) {
    modus = art; eing[0] = 0; eing_n = 0; jaehrlich = 0; loesch_warn = -1; meldung[0] = 0; dirty = 1;
}

static void eingabe_ok(void) {
    if (modus == 1) {
        if (eing_n == 0) { melde("Bitte einen Text eingeben (oder Esc)."); return; }
        if (tn >= KAL_MAX_TERMINE) { melde("Zu viele Termine (Grenze erreicht)."); return; }
        if (nur_lesen) { melde("Datei ist schreibgeschuetzt (zu gross) - nichts gespeichert."); return; }
        kal_termin_t* t = &term[tn];
        t->jahr = (int16_t)(jaehrlich ? 0 : sj); t->monat = (uint8_t)sm; t->tag = (uint8_t)sd;
        scopy(t->text, eing, KAL_TEXT_LEN + 1);
        tn++;
        if (speichern() != 0) { tn--; modus = 0; return; }
        int idx[64], n = tagesliste(sj, sm, sd, idx, 64);
        sel_t = n ? n - 1 : 0;
        modus = 0; melde_ok("Termin gespeichert.");
    } else if (modus == 2) {
        int j, m, d;
        if (kal_datum_lesen(eing, hj, &j, &m, &d) != 0) { melde("Ungueltiges Datum (Beispiel: 24.12.2026)."); return; }
        auswahl_setzen(j, m, d);
        modus = 0; meldung[0] = 0;
    }
    dirty = 1;
}

static void termin_loeschen(void) {
    int idx[64], n = tagesliste(sj, sm, sd, idx, 64);
    if (!n) { melde("An diesem Tag gibt es keinen Termin."); return; }
    if (sel_t >= n) sel_t = n - 1;
    int i = idx[sel_t];
    if (loesch_warn != i) {
        loesch_warn = i;
        char s[100]; s[0] = 0;
        sapp(s, "Loeschen? Entf nochmal: ", 100); sapp(s, term[i].text, 100);
        melde(s);
        return;
    }
    kal_termin_t gesichert = term[i];
    for (int k = i; k < tn - 1; k++) term[k] = term[k + 1];
    tn--;
    loesch_warn = -1;
    if (speichern() != 0) {                                  /* nicht gespeichert -> Termin zurueck */
        for (int k = tn; k > i; k--) term[k] = term[k - 1];
        term[i] = gesichert; tn++;
        return;
    }
    if (sel_t > 0) sel_t--;
    melde_ok("Termin geloescht.");
}

/* ───────────── Zeichnen ───────────── */
static int a_normal(void) { return modus == 0; }
static int a_eingabe(void) { return modus != 0; }
static int a_jaehrlich(void) { return modus == 1; }
static int a_loeschen(void) { int idx[64]; return modus == 0 && tagesliste(sj, sm, sd, idx, 64) > 0; }
static int an_jaehrlich(void) { return jaehrlich; }

static const lk_t K[] = {
    { "< Monat", ',', 0, 0, a_normal }, { "Monat >", '.', 0, 0, a_normal },
    { "< Jahr", KEY_HOCH, MOD_STRG, 0, a_normal }, { "Jahr >", KEY_RUNTER, MOD_STRG, 0, a_normal },
    { "Heute", 'h', 0, 0, a_normal },
    LK_TRENNER,
    { "Neuer Termin", 'n', 0, 0, a_normal }, { "Loeschen", KEY_ENTF, 0, 0, a_loeschen },
    { "Vorh. Termin", 'v', 0, 0, a_normal }, { "Folg. Termin", 'f', 0, 0, a_normal },
    { "Gehe zu", 'g', 0, 0, a_normal },
    LK_TRENNER,
    { "Jaehrlich", 'j', MOD_STRG, an_jaehrlich, a_jaehrlich },
    { "OK", '\n', 0, 0, a_eingabe }, { "Abbrechen", 27, 0, 0, a_eingabe },
};

static void text_mitte(int x, int y, int b, const char* s, uint32_t f) {
    gfx_draw_text(win, x + (b - slen(s) * 8) / 2, y, s, f);
}

static void zeichnen(void) {
    int y0 = LH;
    gfx_fill_rect(win, 0, y0, KLIENT_B, TITEL_H + KOPF_H + GITTER_H + PANEL_H + STAT_H, COLOR_GREY);
    leiste_zeichnen(win, K, LK_N(K), KLIENT_B);

    /* Titel: Monat Jahr */
    char t[64]; t[0] = 0;
    sapp(t, MONAT[sm - 1], 64); sapp(t, " ", 64); sappz(t, sj, 64);
    text_mitte(0, y0 + 8, KLIENT_B, t, COLOR_NAVY);
    text_mitte(1, y0 + 8, KLIENT_B, t, COLOR_NAVY);          /* leicht fett */

    /* Wochentage */
    int gy = y0 + TITEL_H;
    gfx_fill_rect(win, RAND_X, gy, KW_B + 7 * ZELLE_B, KOPF_H, COLOR_NAVY);
    gfx_draw_text(win, RAND_X + 8, gy + 2, "KW", COLOR_WHITE);
    for (int c = 0; c < 7; c++) text_mitte(RAND_X + KW_B + c * ZELLE_B, gy + 2, ZELLE_B, WKURZ[c], c == 6 ? rgb(255, 160, 160) : COLOR_WHITE);

    /* Gitter */
    int rj = sj, rm = sm, rd = 1;
    kal_addiere(&rj, &rm, &rd, -kal_wochentag(sj, sm, 1));    /* Montag der ersten Zeile */
    int zy0 = gy + KOPF_H;
    for (int r = 0; r < 6; r++) {
        int ky;
        int kw = kal_kw(rj, rm, rd, &ky);
        int zy = zy0 + r * ZELLE_H;
        gfx_fill_rect(win, RAND_X, zy, KW_B, ZELLE_H, rgb(224, 224, 224));
        gfx_draw_rect(win, RAND_X, zy, KW_B, ZELLE_H, COLOR_DARK_GREY);
        char s[8]; zahl(s, kw); text_mitte(RAND_X, zy + 11, KW_B, s, COLOR_DARK_GREY);
        for (int c = 0; c < 7; c++) {
            int zx = RAND_X + KW_B + c * ZELLE_B;
            int j = rj, m = rm, d = rd;
            kal_addiere(&j, &m, &d, c);
            int sel = (j == sj && m == sm && d == sd);
            int fremd = (m != sm);
            const char* fe = kal_feiertag(j, m, d);
            uint32_t bg = sel ? COLOR_NAVY : fremd ? rgb(232, 232, 232) : COLOR_WHITE;
            uint32_t fg = sel ? COLOR_WHITE : (c == 6 || (fe && c != 6)) ? (fremd ? rgb(220, 150, 150) : rgb(200, 0, 0)) : fremd ? COLOR_DARK_GREY : COLOR_BLACK;
            if (fe && !sel && !fremd) bg = rgb(255, 240, 240);
            gfx_fill_rect(win, zx, zy, ZELLE_B, ZELLE_H, bg);
            gfx_draw_rect(win, zx, zy, ZELLE_B, ZELLE_H, COLOR_DARK_GREY);
            zahl(s, d); gfx_draw_text(win, zx + 6, zy + 4, s, fg);
            if (hat_termin(j, m, d)) gfx_fill_rect(win, zx + ZELLE_B - 14, zy + ZELLE_H - 12, 8, 8, sel ? COLOR_YELLOW : rgb(0, 0, 200));
            if (j == hj && m == hm && d == hd) { gfx_draw_rect(win, zx + 1, zy + 1, ZELLE_B - 2, ZELLE_H - 2, COLOR_RED); gfx_draw_rect(win, zx + 2, zy + 2, ZELLE_B - 4, ZELLE_H - 4, COLOR_RED); }
        }
        kal_addiere(&rj, &rm, &rd, 7);
    }

    /* Tagesbereich */
    int py = zy0 + GITTER_H + 6;
    int wt = kal_wochentag(sj, sm, sd);
    t[0] = 0;
    sapp(t, WTAG[wt], 64); sapp(t, ", ", 64); sappz(t, sd, 64); sapp(t, ". ", 64); sapp(t, MONAT[sm - 1], 64); sapp(t, " ", 64); sappz(t, sj, 64);
    gfx_draw_text(win, RAND_X, py, t, COLOR_BLACK); gfx_draw_text(win, RAND_X + 1, py, t, COLOR_BLACK);
    { int kj; int kw = kal_kw(sj, sm, sd, &kj); char s[40]; s[0] = 0; sapp(s, "KW ", 40); sappz(s, kw, 40);
      if (kj != sj) { sapp(s, "/", 40); sappz(s, kj, 40); }
      gfx_draw_text(win, KLIENT_B - RAND_X - slen(s) * 8, py, s, COLOR_DARK_GREY); }
    const char* fe = kal_feiertag(sj, sm, sd);
    if (fe) gfx_draw_text(win, RAND_X, py + 18, fe, rgb(200, 0, 0));
    else if (sj == hj && sm == hm && sd == hd) gfx_draw_text(win, RAND_X, py + 18, "Heute", rgb(200, 0, 0));

    int ly = py + 40;
    int idx[64], n = tagesliste(sj, sm, sd, idx, 64);
    if (sel_t >= n) sel_t = n ? n - 1 : 0;
    gfx_fill_rect(win, RAND_X, ly, KLIENT_B - 2 * RAND_X, LISTE_ZEILEN * 16 + 4, COLOR_WHITE);
    gfx_draw_bevel(win, RAND_X, ly, KLIENT_B - 2 * RAND_X, LISTE_ZEILEN * 16 + 4, 0);
    if (n == 0) gfx_draw_text(win, RAND_X + 6, ly + 4, "(keine Termine)", COLOR_DARK_GREY);
    int erste = sel_t >= LISTE_ZEILEN ? sel_t - LISTE_ZEILEN + 1 : 0;
    for (int i = 0; i < LISTE_ZEILEN && erste + i < n; i++) {
        int k = idx[erste + i];
        int markiert = (erste + i == sel_t);
        int zy = ly + 2 + i * 16;
        if (markiert) gfx_fill_rect(win, RAND_X + 2, zy, KLIENT_B - 2 * RAND_X - 4, 16, COLOR_NAVY);
        char s[KAL_TEXT_LEN + 8]; s[0] = 0;
        if (term[k].jahr == 0) sapp(s, "[jaehrl.] ", (int)sizeof(s));
        sapp(s, term[k].text, (int)sizeof(s));
        gfx_draw_text(win, RAND_X + 6, zy, s, markiert ? COLOR_WHITE : COLOR_BLACK);
    }
    if (n > LISTE_ZEILEN) {
        char s[24]; s[0] = 0; sappz(s, sel_t + 1, 24); sapp(s, "/", 24); sappz(s, n, 24);
        gfx_draw_text(win, KLIENT_B - RAND_X - 8 - slen(s) * 8, ly + LISTE_ZEILEN * 16 - 12, s, COLOR_DARK_GREY);
    }

    /* Eingabezeile */
    int ey = ly + LISTE_ZEILEN * 16 + 8;
    if (modus) {
        const char* pr = modus == 1 ? (jaehrlich ? "Neuer Termin (jedes Jahr): " : "Neuer Termin: ") : "Gehe zu (TT.MM.JJJJ): ";
        gfx_draw_text(win, RAND_X, ey + 2, pr, COLOR_BLACK);
        int fx = RAND_X + slen(pr) * 8 + 4;
        zeiger_bereich(fx, ey, KLIENT_B - RAND_X - fx, 20, ZG_TEXT);
        gfx_fill_rect(win, fx, ey, KLIENT_B - RAND_X - fx, 20, COLOR_WHITE);
        gfx_draw_bevel(win, fx, ey, KLIENT_B - RAND_X - fx, 20, 0);
        char s[KAL_TEXT_LEN + 2]; scopy(s, eing, KAL_TEXT_LEN + 1); sapp(s, "_", KAL_TEXT_LEN + 2);
        int max = (KLIENT_B - RAND_X - fx - 8) / 8;
        int off = slen(s) > max ? slen(s) - max : 0;
        gfx_draw_text(win, fx + 4, ey + 2, s + off, COLOR_BLACK);
    }

    /* Statuszeile */
    int sy = ey + 24;
    gfx_fill_rect(win, 0, sy, KLIENT_B, STAT_H, COLOR_GREY);
    gfx_draw_bevel(win, 0, sy, KLIENT_B, STAT_H, 0);
    if (meldung[0]) gfx_draw_text(win, 8, sy + 4, meldung, meldung_ok ? rgb(0, 110, 0) : rgb(160, 0, 0));
    else {
        char s[120]; s[0] = 0;
        sapp(s, WKURZ[kal_wochentag(hj, hm, hd)], 120); sapp(s, " ", 120);
        sappz(s, hd, 120); sapp(s, ".", 120); sappz(s, hm, 120); sapp(s, ".", 120); sappz(s, hj, 120);
        sapp(s, "  ", 120); if (hh < 10) sapp(s, "0", 120); sappz(s, hh, 120); sapp(s, ":", 120); if (hmin < 10) sapp(s, "0", 120); sappz(s, hmin, 120);
        sapp(s, "  |  ", 120); sappz(s, tn, 120); sapp(s, tn == 1 ? " Termin" : " Termine", 120);
        sapp(s, "  |  ", 120); sapp(s, dateiname(pfad), 120);
        gfx_draw_text(win, 8, sy + 4, s, COLOR_BLACK);
    }
    gfx_flush();
}

/* ───────────── Eingabe ───────────── */
static void taste(int c, int mod) {
    int k = (c >= 'A' && c <= 'Z') ? c + 32 : c;
    if (modus) {                                           /* Texteingabe: fast alles geht in den Text */
        meldung[0] = 0; dirty = 1;
        if (c == 27) { modus = 0; return; }
        if (c == '\n' || c == '\r') { eingabe_ok(); return; }
        if ((mod & MOD_STRG) && k == 'j') { if (modus == 1) jaehrlich = !jaehrlich; return; }
        if (c == '\b') { if (eing_n > 0) eing[--eing_n] = 0; return; }
        if ((mod & MOD_STRG) || c < 32 || c == 127 || c > 255) return;
        int max = modus == 1 ? KAL_TEXT_LEN : 12;
        if (eing_n < max) { eing[eing_n++] = (char)c; eing[eing_n] = 0; }
        return;
    }
    if (c != KEY_ENTF) loesch_warn = -1;
    meldung[0] = 0; dirty = 1;
    if (mod & MOD_STRG) {
        switch (c) {
            case KEY_LINKS:  monate_weiter(-1); return;
            case KEY_RECHTS: monate_weiter(1); return;
            case KEY_HOCH:   monate_weiter(-12); return;
            case KEY_RUNTER: monate_weiter(12); return;
        }
    }
    switch (c) {
        case KEY_LINKS:  tage_weiter(-1); return;
        case KEY_RECHTS: tage_weiter(1); return;
        case KEY_HOCH:   tage_weiter(-7); return;
        case KEY_RUNTER: tage_weiter(7); return;
        case KEY_POS1:   heute(); return;
        case KEY_ENTF:   termin_loeschen(); return;
        case '\t': { int idx[64], n = tagesliste(sj, sm, sd, idx, 64); if (n) sel_t = (sel_t + 1) % n; return; }
        case '\n': case '\r': eingabe_starten(1); return;
        case ',': case '<': monate_weiter(-1); return;
        case '.': case '>': monate_weiter(1); return;
    }
    switch (k) {
        case 'h': heute(); return;
        case 'n': eingabe_starten(1); return;
        case 'g': eingabe_starten(2); return;
        case 'v': termin_suchen(-1); return;
        case 'f': termin_suchen(1); return;
    }
}

static void klick(int mx, int my) {
    if (my < LH) { int c, m; if (leiste_klick(K, LK_N(K), KLIENT_B, mx, my, &c, &m)) taste(c, m); return; }
    int gy = LH + TITEL_H + KOPF_H;
    if (modus) return;
    if (my >= gy && my < gy + GITTER_H && mx >= RAND_X + KW_B && mx < RAND_X + KW_B + 7 * ZELLE_B) {
        int r = (my - gy) / ZELLE_H, c = (mx - RAND_X - KW_B) / ZELLE_B;
        int rj = sj, rm = sm, rd = 1;
        kal_addiere(&rj, &rm, &rd, -kal_wochentag(sj, sm, 1) + r * 7 + c);
        uint64_t jetzt = sys_get_ticks();
        int zelle = rj * 10000 + rm * 100 + rd;
        int doppel = (zelle == letzte_zelle && jetzt - letzter_klick < 40);
        letzter_klick = jetzt; letzte_zelle = zelle;
        meldung[0] = 0;
        auswahl_setzen(rj, rm, rd);
        if (doppel) { eingabe_starten(1); letzte_zelle = -1; }
        return;
    }
    int ly = gy + GITTER_H + 6 + 40;
    if (my >= ly && my < ly + LISTE_ZEILEN * 16 + 4 && mx >= RAND_X && mx < KLIENT_B - RAND_X) {
        int idx[64], n = tagesliste(sj, sm, sd, idx, 64);
        int erste = sel_t >= LISTE_ZEILEN ? sel_t - LISTE_ZEILEN + 1 : 0;
        int i = erste + (my - ly - 2) / 16;
        if (i >= 0 && i < n) { sel_t = i; loesch_warn = -1; meldung[0] = 0; dirty = 1; }
    }
}

void _start(void) {
    LH = leiste_hoehe(K, LK_N(K), KLIENT_B);
    win = win_create("Kalender", 120, 8, KLIENT_B + 6, LH + TITEL_H + KOPF_H + GITTER_H + 6 + 40 + LISTE_ZEILEN * 16 + 8 + 24 + STAT_H + 24);
    if (win < 0) sys_exit();
    zeit_holen();
    heute();
    {   char a[264]; int fremd = 0;
        if (start_arg(a, 264) > 0) { scopy(pfad, a, 260); fremd = 1; }
        int ign = 0, r = laden(pfad, &ign);
        if (r < 0) melde("Datei konnte nicht gelesen werden.");
        else if (r == 1 && fremd) melde("Datei nicht gefunden - sie wird beim ersten Termin angelegt.");
        else if (nur_lesen) melde("Datei zu gross: nur Ansicht, es wird nichts gespeichert.");
        else if (ign) { char s[100]; s[0] = 0; sappz(s, ign, 100); sapp(s, " Zeile(n) nicht lesbar - beim Speichern gehen sie verloren.", 100); melde(s); }
    }
    struct event e;
    for (;;) {
        evt_wait(&e);
        int ende = 0;
        do {
            if (e.type == EVT_CLOSE) ende = 1;
            else if (e.type == EVT_REDRAW) { zeit_holen(); dirty = 1; }
            else if (e.type == EVT_KEY) taste(e.param1, e.param2);
            else if (e.type == EVT_CLICK) klick(e.param1, e.param2);
            else if (e.type == EVT_SCROLL && !modus) { tage_weiter(e.param1 > 0 ? 7 : -7); }
        } while (!ende && evt_poll(&e));
        if (ende) break;
        if (dirty) { zeichnen(); dirty = 0; }
    }
    win_destroy(win);
    sys_exit();
}
