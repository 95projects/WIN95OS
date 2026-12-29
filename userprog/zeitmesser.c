/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
/*
 * zeitmesser.c - Stoppuhr, Timer, Wecker und Weltuhr (ab v0.3.4). Rechenteil: userlib/zeitmesser_kern.h.
 *
 * Alles laeuft nur, solange das Programm laeuft: beim Schliessen mit laufender Uhr/Timer/Wecker fragt es
 * "Minimieren" oder "Beenden". Beim Ablauf holt es sein Fenster nach vorne und klingelt (hoechstens 5 Minuten).
 * Gespeichert werden nur Wecker und Weltuhr-Orte (ZEITMESSER.CFG im Profilordner); Timer und Stoppuhr nicht.
 * Stoppuhr und Timer zaehlen Systemticks (stehen also im Standby), der Wecker liest die Systemuhr.
 */
#include "w95lib.h"
#include "widgets.h"
#include "framebuffer_user.h"
#include "leiste.h"
#include "dateidialog.h"
#include "zeitmesser_kern.h"
#include "../userlib/braucht.h"

#define BW 480
#define BH 380
#define TIMER_MAX 6
#define WECKER_MAX 8
#define ORTE_MAX 7
#define RUNDEN_MAX 99
#define NAME_MAX 20
#define KLINGEL_TICKS (300 * 100)

enum { R_STOPP, R_TIMER, R_WECKER, R_WELT };
static int win, reiter = R_STOPP, ende;
static const char* meldung = "";

static int sw_laeuft; static uint64_t sw_start, sw_summe;
static uint64_t runde[RUNDEN_MAX]; static int runden, runde_oben;

struct timer { char name[NAME_MAX + 1]; uint64_t dauer, rest, bis; int laeuft, fertig; };
static struct timer tm[TIMER_MAX]; static int timer_n, timer_sel;

struct wecker { char name[NAME_MAX + 1]; int minute, tage, an; int64_t zuletzt; };   /* tage: Bit0 = Montag; 0 = einmal */
static struct wecker wk[WECKER_MAX]; static int wecker_n, wecker_sel, neue_tage;

static int orte[ORTE_MAX], orte_n, ort_wahl = 1, ort_sel;

static struct wg_textfeld f_name, f_zeit; static int feld;   /* 0 Name, 1 Zeit/Dauer */

static int klingelt, frage_offen, ton;
static uint64_t klingel_seit;
static char klingel_text[64];
static char cfg_pfad[320];

static int len(const char* s) { int n = 0; while (s[n]) n++; return n; }
static char* an_text(char* p, const char* s) { while (*s) *p++ = *s++; *p = 0; return p; }
static char* an_zahl(char* p, long v, int stellen) {
    char t[24]; int n = 0;
    do { t[n++] = (char)('0' + v % 10); v /= 10; } while (v);
    while (n < stellen) t[n++] = '0';
    while (n) *p++ = t[--n];
    *p = 0; return p;
}
/* 1:02:03.45 (mit_hundertstel) bzw. 02:03 */
static void zeit_text(char* out, uint64_t ticks, int hundertstel) {
    long s = (long)(ticks / 100);
    char* p = out;
    if (s >= 3600) { p = an_zahl(p, s / 3600, 1); p = an_text(p, ":"); }
    p = an_zahl(p, s / 60 % 60, 2); p = an_text(p, ":"); p = an_zahl(p, s % 60, 2);
    if (hundertstel) { p = an_text(p, "."); an_zahl(p, (long)(ticks % 100), 2); }
}

/* ─── Speichern / Laden (Zeilen: "W minute tage an name" und "O nummer") ─── */
static void speichern(void) {
    static char puf[1024]; char* p = puf;
    if (!cfg_pfad[0]) { meldung = "Kein Profilordner: Einstellungen werden nicht gespeichert."; return; }
    for (int i = 0; i < wecker_n; i++) {
        p = an_text(p, "W "); p = an_zahl(p, wk[i].minute, 1); p = an_text(p, " "); p = an_zahl(p, wk[i].tage, 1);
        p = an_text(p, wk[i].an ? " 1 " : " 0 "); p = an_text(p, wk[i].name); p = an_text(p, "\n");
    }
    for (int i = 0; i < orte_n; i++) { p = an_text(p, "O "); p = an_zahl(p, orte[i], 1); p = an_text(p, "\n"); }
    file_delete(cfg_pfad);
    if (file_create(cfg_pfad) != 0) { meldung = "Speichern fehlgeschlagen."; return; }
    int fd = file_open(cfg_pfad);
    if (fd < 0) { meldung = "Speichern fehlgeschlagen."; return; }
    if (p > puf && file_write(fd, puf, (size_t)(p - puf)) != (int)(p - puf)) meldung = "Speichern fehlgeschlagen.";
    file_close(fd);
}
static int zahl_lesen(const char** s) { int v = 0; while (**s >= '0' && **s <= '9') { v = v * 10 + (**s - '0'); (*s)++; if (v > 100000) v = 100000; } if (**s == ' ') (*s)++; return v; }
static void laden(void) {
    orte_n = 4; orte[0] = 2; orte[1] = 1; orte[2] = 16; orte[3] = 10;   /* Berlin, London, New York, Tokio */
    int n = mobil_profil(cfg_pfad, 260);
    if (n != 0) { cfg_pfad[0] = 0; return; }
    an_text(cfg_pfad + len(cfg_pfad), "ZEITMESSER.CFG");
    int fd = file_open(cfg_pfad);
    if (fd < 0) return;
    static char puf[1025];
    int l = file_read(fd, puf, 1024); file_close(fd);
    if (l < 0) return;
    puf[l] = 0; orte_n = 0;
    for (const char* s = puf; *s; ) {
        char art = *s++;
        if (*s == ' ') s++;
        if (art == 'W' && wecker_n < WECKER_MAX) {
            struct wecker* w = &wk[wecker_n];
            w->minute = zahl_lesen(&s); w->tage = zahl_lesen(&s) & 127; w->an = zahl_lesen(&s) != 0;
            int i = 0; while (*s && *s != '\n' && i < NAME_MAX) w->name[i++] = *s++;
            w->name[i] = 0; w->zuletzt = -1;
            if (w->minute < 24 * 60) wecker_n++;
        } else if (art == 'O') {
            int o = zahl_lesen(&s);
            if (o < ZM_ORTE && orte_n < ORTE_MAX) orte[orte_n++] = o;
        }
        while (*s && *s != '\n') s++;
        if (*s) s++;
    }
}

/* ─── Klingeln ─── */
static void ton_aus(void) { if (ton > 0) ton_kanal_schliessen(ton, 1); ton = 0; }
static void ton_an(void) {
    static int16_t pcm[16000];   /* 1 s: vier kurze Toene (1 kHz), dann Pause */
    for (int i = 0; i < 16000; i++) {
        int ms = i / 16;
        pcm[i] = (ms < 500 && ms % 130 < 80) ? (int16_t)((i / 8) & 1 ? 9000 : -9000) : 0;
    }
    ton_aus();
    ton = ton_puffer_abspielen(pcm, (int)sizeof pcm, 16000, 1, 80, TON_SCHLEIFE);
    if (ton <= 0) meldung = "Kein Ton moeglich (keine Tonausgabe oder alle Kanaele belegt).";
}
static void klingeln(const char* art, const char* name) {
    char* p = an_text(klingel_text, art);
    if (name[0]) { p = an_text(p, ": "); an_text(p, name); }
    klingelt++;
    klingel_seit = sys_get_ticks();
    ton_an();
    win_zustand(win, 1);
}
static void ruhe(void) { klingelt = 0; ton_aus(); }

/* ─── Takt ─── */
static void takt(void) {
    uint64_t jetzt = sys_get_ticks();
    for (int i = 0; i < timer_n; i++) {
        struct timer* t = &tm[i];
        if (!t->laeuft || jetzt < t->bis) continue;
        t->laeuft = 0; t->rest = 0; t->fertig = 1;
        klingeln("Timer abgelaufen", t->name);
    }
    int j, mo, tg, h, mi, s; datum_zeit(&j, &mo, &tg, &h, &mi, &s);
    int64_t tage = zm_tage(j, mo, tg), stempel = tage * 1440 + h * 60 + mi;
    int wt = (zm_wochentag(tage) + 6) % 7;   /* 0 = Montag */
    for (int i = 0; i < wecker_n; i++) {
        struct wecker* w = &wk[i];
        if (!w->an || w->minute != h * 60 + mi || w->zuletzt == stempel) continue;
        if (w->tage && !(w->tage & (1 << wt))) continue;
        w->zuletzt = stempel;
        if (!w->tage) { w->an = 0; speichern(); }
        klingeln("Wecker", w->name);
    }
    if (ton > 0 && jetzt - klingel_seit > KLINGEL_TICKS) ton_aus();   /* die Anzeige bleibt stehen */
}
static int etwas_laeuft(void) {
    if (sw_laeuft) return 1;
    for (int i = 0; i < timer_n; i++) if (tm[i].laeuft) return 1;
    for (int i = 0; i < wecker_n; i++) if (wk[i].an) return 1;
    return 0;
}

/* ─── Befehle ─── */
static uint64_t sw_zeit(void) { return sw_summe + (sw_laeuft ? sys_get_ticks() - sw_start : 0); }
static void felder_leeren(void) { wg_textfeld_init(&f_name, ""); wg_textfeld_init(&f_zeit, ""); feld = 1; f_zeit.aktiv = 1; }
static void reiter_setzen(int r) { reiter = r; meldung = ""; felder_leeren(); }

static void runden_speichern(void) {
    static char pfad[320]; static char puf[4096];
    char* p = puf;
    for (int i = 0; i < runden; i++) {
        char t[24], d[24];
        zeit_text(t, runde[i], 1); zeit_text(d, runde[i] - (i ? runde[i - 1] : 0), 1);
        p = an_zahl(p, i + 1, 2); p = an_text(p, "  "); p = an_text(p, d); p = an_text(p, "  "); p = an_text(p, t); p = an_text(p, "\r\n");
    }
    if (!pfad[0]) an_text(pfad, "C:\\RUNDEN.TXT");
    int r = datei_dialog(win, BW, BH, 1, "Rundenzeiten speichern", "TXT", pfad);
    if (r < 0) { ende = 1; return; }
    if (r != 1) return;
    file_delete(pfad);
    int fd = file_create(pfad) == 0 ? file_open(pfad) : -1;
    meldung = "Speichern fehlgeschlagen.";
    if (fd < 0) return;
    if (file_write(fd, puf, (size_t)(p - puf)) == (int)(p - puf)) meldung = "Rundenzeiten gespeichert.";
    file_close(fd);
}

static void sw_start_stopp(void) {
    if (sw_laeuft) { sw_summe = sw_zeit(); sw_laeuft = 0; }
    else { sw_start = sys_get_ticks(); sw_laeuft = 1; }
}
static void sw_runde(void) {
    if (!sw_laeuft) return;
    if (runden >= RUNDEN_MAX) { meldung = "Mehr als 99 Runden werden nicht gemerkt."; return; }
    runde[runden++] = sw_zeit();
    runde_oben = runden > 9 ? runden - 9 : 0;
}
static void sw_null(void) { sw_laeuft = 0; sw_summe = 0; runden = 0; runde_oben = 0; meldung = ""; }

static void timer_neu(void) {
    long s = zm_dauer(f_zeit.text);
    if (!s) { meldung = "Dauer: 5 = Minuten, 2:30, oder 1:00:00"; return; }
    if (timer_n >= TIMER_MAX) { meldung = "Hoechstens 6 Timer."; return; }
    struct timer* t = &tm[timer_n];
    an_text(t->name, ""); { int i = 0; while (f_name.text[i] && i < NAME_MAX) { t->name[i] = f_name.text[i]; i++; } t->name[i] = 0; }
    t->dauer = t->rest = (uint64_t)s * 100; t->bis = sys_get_ticks() + t->rest; t->laeuft = 1; t->fertig = 0;
    timer_sel = timer_n++;
    meldung = ""; felder_leeren();
}
static void timer_start_pause(void) {
    if (timer_sel >= timer_n) return;
    struct timer* t = &tm[timer_sel];
    uint64_t jetzt = sys_get_ticks();
    if (t->laeuft) { t->rest = t->bis > jetzt ? t->bis - jetzt : 0; t->laeuft = 0; }
    else { if (!t->rest) t->rest = t->dauer; t->bis = jetzt + t->rest; t->laeuft = 1; t->fertig = 0; }
}
static void timer_zurueck(void) {
    if (timer_sel >= timer_n) return;
    struct timer* t = &tm[timer_sel];
    t->laeuft = 0; t->fertig = 0; t->rest = t->dauer;
}
static void wecker_neu(void) {
    int m = zm_uhrzeit(f_zeit.text);
    if (m < 0) { meldung = "Uhrzeit als HH:MM, z. B. 07:30"; return; }
    if (wecker_n >= WECKER_MAX) { meldung = "Hoechstens 8 Wecker."; return; }
    struct wecker* w = &wk[wecker_n];
    { int i = 0; while (f_name.text[i] && i < NAME_MAX) { w->name[i] = f_name.text[i]; i++; } w->name[i] = 0; }
    w->minute = m; w->tage = neue_tage; w->an = 1; w->zuletzt = -1;
    wecker_sel = wecker_n++;
    meldung = ""; felder_leeren(); speichern();
}
static void wecker_an_aus(void) { if (wecker_sel < wecker_n) { wk[wecker_sel].an ^= 1; wk[wecker_sel].zuletzt = -1; speichern(); } }
static void ort_neu(void) {
    for (int i = 0; i < orte_n; i++) if (orte[i] == ort_wahl) { meldung = "Der Ort steht schon in der Liste."; return; }
    if (orte_n >= ORTE_MAX) { meldung = "Hoechstens 7 Orte."; return; }
    ort_sel = orte_n; orte[orte_n++] = ort_wahl; meldung = ""; speichern();
}
static void entfernen(void) {
    if (reiter == R_TIMER && timer_sel < timer_n) {
        for (int i = timer_sel; i < timer_n - 1; i++) tm[i] = tm[i + 1];
        if (--timer_n && timer_sel >= timer_n) timer_sel = timer_n - 1;
    } else if (reiter == R_WECKER && wecker_sel < wecker_n) {
        for (int i = wecker_sel; i < wecker_n - 1; i++) wk[i] = wk[i + 1];
        if (--wecker_n && wecker_sel >= wecker_n) wecker_sel = wecker_n - 1;
        speichern();
    } else if (reiter == R_WELT && ort_sel < orte_n) {
        for (int i = ort_sel; i < orte_n - 1; i++) orte[i] = orte[i + 1];
        if (--orte_n && ort_sel >= orte_n) ort_sel = orte_n - 1;
        speichern();
    }
}

/* ─── Werkzeugleiste (Reiter + Befehle je Reiter) ─── */
static int an0(void) { return reiter == R_STOPP; }
static int an1(void) { return reiter == R_TIMER; }
static int an2(void) { return reiter == R_WECKER; }
static int an3(void) { return reiter == R_WELT; }
static int hat_runden(void) { return runden > 0; }
static int laeuft(void) { return sw_laeuft; }
static const lk_t L_STOPP[] = { {"Stoppuhr",'1',MOD_STRG,an0,0}, {"Timer",'2',MOD_STRG,an1,0}, {"Wecker",'3',MOD_STRG,an2,0}, {"Weltuhr",'4',MOD_STRG,an3,0},
    LK_TRENNER, {"Start/Stopp",' ',0,0,0}, {"Runde",'r',0,0,laeuft}, {"Null",'z',0,0,0}, {"Speichern",'s',MOD_STRG,0,hat_runden} };
static const lk_t L_TIMER[] = { {"Stoppuhr",'1',MOD_STRG,an0,0}, {"Timer",'2',MOD_STRG,an1,0}, {"Wecker",'3',MOD_STRG,an2,0}, {"Weltuhr",'4',MOD_STRG,an3,0},
    LK_TRENNER, {"Neu",'\n',0,0,0}, {"Start/Pause",'s',MOD_STRG,0,0}, {"Zuruecksetzen",'r',MOD_STRG,0,0}, {"Entfernen",'d',MOD_STRG,0,0} };
static const lk_t L_WECKER[] = { {"Stoppuhr",'1',MOD_STRG,an0,0}, {"Timer",'2',MOD_STRG,an1,0}, {"Wecker",'3',MOD_STRG,an2,0}, {"Weltuhr",'4',MOD_STRG,an3,0},
    LK_TRENNER, {"Neu",'\n',0,0,0}, {"An/Aus",'s',MOD_STRG,0,0}, {"Entfernen",'d',MOD_STRG,0,0} };
static const lk_t L_WELT[] = { {"Stoppuhr",'1',MOD_STRG,an0,0}, {"Timer",'2',MOD_STRG,an1,0}, {"Wecker",'3',MOD_STRG,an2,0}, {"Weltuhr",'4',MOD_STRG,an3,0},
    LK_TRENNER, {"Ort <",KEY_LINKS,0,0,0}, {"Ort >",KEY_RECHTS,0,0,0}, {"Hinzufuegen",'\n',0,0,0}, {"Entfernen",'d',MOD_STRG,0,0} };
static const lk_t* leiste(int* n) {
    switch (reiter) {
    case R_STOPP:  *n = LK_N(L_STOPP);  return L_STOPP;
    case R_TIMER:  *n = LK_N(L_TIMER);  return L_TIMER;
    case R_WECKER: *n = LK_N(L_WECKER); return L_WECKER;
    default:       *n = LK_N(L_WELT);   return L_WELT;
    }
}

/* ─── Zeichnen ─── */
#define Y0 64                  /* Inhalt unter der (zweizeiligen) Leiste */
#define LY (Y0 + 84)           /* Listen in Timer und Wecker */
#define ZH 18
static const char* const tagname[7] = { "Mo", "Di", "Mi", "Do", "Fr", "Sa", "So" };

static void gross(int x, int y, const char* s, int f) {   /* Ziffern in Segmentschrift, f = Segmentdicke */
    static const uint8_t seg[10] = { 0x3F, 0x06, 0x5B, 0x4F, 0x66, 0x6D, 0x7D, 0x07, 0x7F, 0x6F };
    for (; *s; s++) {
        if (*s == ':' || *s == '.') {
            gfx_fill_rect(win, x, y + 7 * f, f, f, COLOR_NAVY);
            if (*s == ':') gfx_fill_rect(win, x, y + 3 * f, f, f, COLOR_NAVY);
            x += 3 * f; continue;
        }
        int m = seg[(*s - '0') % 10], l = 4 * f;
        if (m & 0x01) gfx_fill_rect(win, x + f, y, l, f, COLOR_NAVY);
        if (m & 0x02) gfx_fill_rect(win, x + f + l, y + f, f, l, COLOR_NAVY);
        if (m & 0x04) gfx_fill_rect(win, x + f + l, y + 2 * f + l, f, l, COLOR_NAVY);
        if (m & 0x08) gfx_fill_rect(win, x + f, y + 2 * f + 2 * l, l, f, COLOR_NAVY);
        if (m & 0x10) gfx_fill_rect(win, x, y + 2 * f + l, f, l, COLOR_NAVY);
        if (m & 0x20) gfx_fill_rect(win, x, y + f, f, l, COLOR_NAVY);
        if (m & 0x40) gfx_fill_rect(win, x + f, y + f + l, l, f, COLOR_NAVY);
        x += l + 4 * f;
    }
}
static void liste_feld(int y, int zeilen) {
    gfx_fill_rect(win, 8, y, BW - 16, zeilen * ZH + 4, COLOR_WHITE);
    gfx_draw_bevel(win, 8, y, BW - 16, zeilen * ZH + 4, 0);
}
static void zeile(int y, int i, int sel, const char* text) {
    if (i == sel) gfx_fill_rect(win, 10, y + 2 + i * ZH, BW - 20, ZH, COLOR_NAVY);
    gfx_draw_text(win, 14, y + 3 + i * ZH, text, i == sel ? COLOR_WHITE : COLOR_BLACK);
}
static void eingabe(const char* zeit_titel) {
    wg_text(8, Y0 + 4, zeit_titel, 0);
    wg_textfeld_zeichnen(&f_zeit, 120, Y0, 96);
    wg_text(232, Y0 + 4, "Name:", 0);
    wg_textfeld_zeichnen(&f_name, 288, Y0, BW - 296);
}

static void zeichnen(void) {
    int n; const lk_t* l = leiste(&n);
    wg_fenster_setzen(win);
    gfx_fill_rect(win, 0, 0, BW, BH, COLOR_GREY);
    leiste_zeichnen(win, l, n, BW);
    char t[96];
    if (frage_offen) {
        wg_text(16, Y0 + 20, "Es laeuft noch etwas (Stoppuhr, Timer oder Wecker).", 0);
        wg_text(16, Y0 + 48, "Minimieren: alles laeuft weiter.", 0);
        wg_text(16, Y0 + 68, "Beenden: Stoppuhr und Timer gehen verloren,", 0);
        wg_text(16, Y0 + 84, "Wecker klingeln erst wieder, wenn das Programm laeuft.", 0);
        wg_knopf(16, Y0 + 120, 120, 24, "Minimieren", 0, 1);
        wg_knopf(146, Y0 + 120, 100, 24, "Beenden", 0, 1);
        wg_knopf(256, Y0 + 120, 100, 24, "Abbrechen", 0, 1);
        return;
    }
    if (reiter == R_STOPP) {
        zeit_text(t, sw_zeit(), 1);
        gross((BW - (len(t) > 8 ? 370 : 270)) / 2, Y0 + 4, t, 6);
        liste_feld(Y0 + 70, 9);
        for (int i = 0; i < 9 && runde_oben + i < runden; i++) {
            int k = runde_oben + i; char a[24], b[24], *p = t;
            zeit_text(a, runde[k] - (k ? runde[k - 1] : 0), 1); zeit_text(b, runde[k], 1);
            p = an_text(p, "Runde "); p = an_zahl(p, k + 1, 2); p = an_text(p, "    "); p = an_text(p, a);
            p = an_text(p, "    gesamt "); an_text(p, b);
            zeile(Y0 + 70, i, -1, t);
        }
    } else if (reiter == R_TIMER) {
        eingabe("Dauer (M:SS):");
        wg_text(8, Y0 + 30, "5 = 5 Minuten, 2:30, 1:00:00. Enter startet.", 1);
        wg_text(8, Y0 + 52, "Timer werden nicht gespeichert.", 1);
        liste_feld(LY, TIMER_MAX);
        for (int i = 0; i < timer_n; i++) {
            struct timer* x = &tm[i]; char z[24];
            uint64_t jetzt = sys_get_ticks();
            uint64_t r = x->laeuft ? (x->bis > jetzt ? x->bis - jetzt : 0) : x->rest;
            zeit_text(z, r + 99, 0);
            char* p = an_text(t, z);
            p = an_text(p, x->laeuft ? "  laeuft     " : x->fertig ? "  abgelaufen " : "  angehalten ");
            an_text(p, x->name);
            zeile(LY, i, timer_sel, t);
        }
    } else if (reiter == R_WECKER) {
        eingabe("Uhrzeit:");
        for (int i = 0; i < 7; i++) wg_haekchen(8 + i * 52, Y0 + 28, tagname[i], (neue_tage >> i) & 1, 1);
        wg_text(8, Y0 + 50, neue_tage ? "Klingelt an den angehakten Tagen." : "Ohne Haken: klingelt einmal.", 1);
        wg_text(8, Y0 + 66, "Nur bei laufendem Programm, weckt nicht aus dem Standby.", 1);
        liste_feld(LY, WECKER_MAX);
        for (int i = 0; i < wecker_n; i++) {
            struct wecker* w = &wk[i];
            char* p = an_zahl(t, w->minute / 60, 2); p = an_text(p, ":"); p = an_zahl(p, w->minute % 60, 2);
            p = an_text(p, w->an ? "  an  " : "  aus ");
            if (!w->tage) p = an_text(p, "einmal");
            else if (w->tage == 127) p = an_text(p, "taeglich");
            else for (int d = 0; d < 7; d++) if (w->tage & (1 << d)) p = an_text(p, tagname[d]);
            p = an_text(p, "  "); an_text(p, w->name);
            zeile(LY, i, wecker_sel, t);
        }
    } else {
        uint32_t unix_s; int versatz; zeit_utc(&unix_s, &versatz);
        int64_t hier = (int64_t)unix_s + versatz * 60;
        char* p = an_text(t, "Neuer Ort:  "); an_text(p, zm_orte[ort_wahl].name);
        gfx_draw_text(win, 8, Y0 + 4, t, COLOR_BLACK);
        liste_feld(Y0 + 28, ORTE_MAX);
        for (int i = 0; i < orte_n; i++) {
            const struct zm_ort* o = &zm_orte[orte[i]];
            int v = zm_versatz(o, unix_s), a = v < 0 ? -v : v;
            int64_t dort = (int64_t)unix_s + v * 60;
            long s = (long)(dort % 86400);
            p = an_text(t, o->name);
            while (p < t + 14) p = an_text(p, " ");
            p = an_zahl(p, s / 3600, 2); p = an_text(p, ":"); p = an_zahl(p, s / 60 % 60, 2); p = an_text(p, ":"); p = an_zahl(p, s % 60, 2);
            p = an_text(p, dort / 86400 > hier / 86400 ? "  morgen " : dort / 86400 < hier / 86400 ? "  gestern" : "  heute  ");
            p = an_text(p, v < 0 ? "  UTC-" : "  UTC+"); p = an_zahl(p, a / 60, 1);
            if (a % 60) { p = an_text(p, ":"); an_zahl(p, a % 60, 2); }
            zeile(Y0 + 28, i, ort_sel, t);
        }
        wg_text(8, Y0 + 28 + ORTE_MAX * ZH + 12, "Sommerzeit nach den Regeln von 2026.", 1);
    }
    if (klingelt) {
        int y = BH - 66;
        gfx_fill_rect(win, 8, y, BW - 16, 36, COLOR_YELLOW);
        gfx_draw_bevel(win, 8, y, BW - 16, 36, 1);
        gfx_draw_text(win, 16, y + 10, klingel_text, COLOR_BLACK);
        wg_knopf(BW - 104, y + 6, 88, 24, "Ton aus", 0, 1);
    }
    if (meldung[0]) wg_text(8, BH - 22, meldung, 0);
}

/* ─── Eingaben ─── */
static void schliessen_wunsch(void) {
    if (etwas_laeuft()) { frage_offen = 1; meldung = ""; }
    else ende = 1;
}
static void minimieren(void) { frage_offen = 0; win_zustand(win, 0); }

static void taste(int c, int mod) {
    if (frage_offen) {
        if (c == 27) frage_offen = 0; else if (c == '\n' || c == '\r') minimieren();
        return;
    }
    if (mod & MOD_STRG) {
        if (c >= '1' && c <= '4') reiter_setzen(c - '1');
        else if ((c | 32) == 's') { if (reiter == R_STOPP) { if (runden) runden_speichern(); } else if (reiter == R_TIMER) timer_start_pause(); else if (reiter == R_WECKER) wecker_an_aus(); }
        else if ((c | 32) == 'r') { if (reiter == R_TIMER) timer_zurueck(); }
        else if ((c | 32) == 'd') entfernen();
        return;
    }
    if (klingelt && (c == 27 || c == '\n' || c == '\r')) { ruhe(); return; }
    if (reiter == R_STOPP) {
        if (c == ' ') sw_start_stopp(); else if ((c | 32) == 'r') sw_runde(); else if ((c | 32) == 'z') sw_null();
    } else if (reiter == R_WELT) {
        if (c == KEY_LINKS) ort_wahl = (ort_wahl + ZM_ORTE - 1) % ZM_ORTE;
        else if (c == KEY_RECHTS) ort_wahl = (ort_wahl + 1) % ZM_ORTE;
        else if (c == KEY_HOCH && ort_sel > 0) ort_sel--;
        else if (c == KEY_RUNTER && ort_sel < orte_n - 1) ort_sel++;
        else if (c == '\n' || c == '\r') ort_neu();
    } else {
        int* sel = reiter == R_TIMER ? &timer_sel : &wecker_sel;
        int anzahl = reiter == R_TIMER ? timer_n : wecker_n;
        if (c == '\n' || c == '\r') { if (reiter == R_TIMER) timer_neu(); else wecker_neu(); }
        else if (c == '\t') { feld ^= 1; f_name.aktiv = !feld; f_zeit.aktiv = feld; }
        else if (c == KEY_HOCH) { if (*sel > 0) (*sel)--; }
        else if (c == KEY_RUNTER) { if (*sel < anzahl - 1) (*sel)++; }
        else if (wg_textfeld_taste(feld ? &f_zeit : &f_name, (char)c)) meldung = "";
    }
}

static int in(int x, int y, int rx, int ry, int rw, int rh) { return x >= rx && x < rx + rw && y >= ry && y < ry + rh; }
static void klick(int x, int y) {
    int n, c, m; const lk_t* l = leiste(&n);
    if (frage_offen) {
        if (in(x, y, 16, Y0 + 120, 120, 24)) minimieren();
        else if (in(x, y, 146, Y0 + 120, 100, 24)) ende = 1;
        else if (in(x, y, 256, Y0 + 120, 100, 24)) frage_offen = 0;
        return;
    }
    if (klingelt && in(x, y, BW - 104, BH - 60, 88, 24)) { ruhe(); return; }
    if (leiste_klick(l, n, BW, x, y, &c, &m)) {
        if (c == '\n' && klingelt) { if (reiter == R_TIMER) timer_neu(); else if (reiter == R_WECKER) wecker_neu(); else ort_neu(); }
        else taste(c, m);
        return;
    }
    if (reiter == R_TIMER || reiter == R_WECKER) {
        if (wg_textfeld_getroffen(120, Y0, 96, x, y)) { feld = 1; f_zeit.aktiv = 1; f_name.aktiv = 0; return; }
        if (wg_textfeld_getroffen(288, Y0, BW - 296, x, y)) { feld = 0; f_name.aktiv = 1; f_zeit.aktiv = 0; return; }
        if (reiter == R_WECKER)
            for (int i = 0; i < 7; i++) if (wg_haekchen_getroffen(8 + i * 52, Y0 + 28, tagname[i], x, y)) { neue_tage ^= 1 << i; return; }
        int i = (y - LY - 2) / ZH;
        if (y >= LY + 2 && i < (reiter == R_TIMER ? timer_n : wecker_n)) { if (reiter == R_TIMER) timer_sel = i; else wecker_sel = i; }
    } else if (reiter == R_WELT) {
        int i = (y - (Y0 + 30)) / ZH;
        if (y >= Y0 + 30 && i < orte_n) ort_sel = i;
    }
}

void _start(void) {
    /* SYS_ZEIT_UTC und SYS_WIN_ZUSTAND gibt es seit v0.3.4 */
    uint32_t probe_s; int probe_v;
    if (zeit_utc(&probe_s, &probe_v) < 0) braucht_version("Zeitmesser", "v0.3.4");
    win = win_create("Zeitmesser", 140, 80, BW + 4, BH + 22);
    if (win < 0) sys_exit();
    felder_leeren();
    laden();
    int neu = 1; long stand = -1;
    struct event ev;
    while (!ende) {
        while (!ende && evt_poll(&ev)) {
            if (ev.type == EVT_CLOSE) schliessen_wunsch();
            else if (ev.type == EVT_KEY) taste(ev.param1, ev.param2);
            else if (ev.type == EVT_CLICK) klick(ev.param1, ev.param2);
            else if (ev.type == EVT_SCROLL && reiter == R_STOPP && runden > 9) {
                runde_oben += ev.param1;
                if (runde_oben > runden - 9) runde_oben = runden - 9;
                if (runde_oben < 0) runde_oben = 0;
            } else if (ev.type != EVT_REDRAW) continue;
            neu = 1;
        }
        if (ende) break;
        int vorher = klingelt;
        takt();
        /* neu zeichnen nur, wenn sich die Anzeige aendert */
        long s = 0;
        if (reiter == R_STOPP) s = (long)sw_zeit();
        else if (reiter == R_TIMER) { for (int i = 0; i < timer_n; i++) if (tm[i].laeuft) s = (long)(sys_get_ticks() / 20); }
        else if (reiter == R_WELT) { int d[6]; datum_zeit(&d[0], &d[1], &d[2], &d[3], &d[4], &d[5]); s = d[5]; }
        if (neu || s != stand || vorher != klingelt) { zeichnen(); stand = s; neu = 0; }
        sys_sleep(sw_laeuft ? 50 : 100);
    }
    ton_aus();
    win_destroy(win);
    sys_exit();
}
