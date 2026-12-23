/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
/*
 * freecell.c — FreeCell (FREECELL.ELF). Karten wie Solitaire (userlib/karten.h).
 *
 * Regeln: 52 Karten offen in 8 Spalten. Oben links 4 freie Zellen (je eine Karte), oben rechts 4 Ablagestapel (je Farbe
 * vom Ass bis zum Koenig). In den Spalten wird abwechselnd rot/schwarz absteigend angelegt; in eine leere Spalte darf jede
 * Karte. Mehrere Karten auf einmal gehen, soweit freie Zellen und leere Spalten zum Umsetzen reichen:
 * (freie Zellen + 1) x 2^(leere Spalten) - eine leere Zielspalte zaehlt dabei nicht mit.
 * Bedienung: Spalte oder freie Zelle anklicken (waehlt die unterste Karte), dann das Ziel anklicken. Doppelklick legt eine
 * Karte in eine freie Zelle. Karten, die sicher auf die Ablage koennen, wandern von selbst dorthin.
 * Spielnummer 1..32000: dieselbe Verteilung wie im bekannten Verfahren (Zufallsfolge 214013/2531011).
 * Tasten (jede auch als Knopf): F2 neues Spiel, F3 dasselbe Spiel von vorn, Strg+Z rueckgaengig, Esc Auswahl aufheben, F1 Regeln.
 */
#include "w95lib.h"
#include "leiste.h"
#include "karten.h"
#include "spielton.h"

static int LH = LK_H(1);   /* Leistenhoehe: wird beim Start aus der echten Umbruchzahl gesetzt */
#define RAND 12
#define ABST 12
#define KLIENT_B (8 * KT_B + 9 * ABST)
#define OBEN_Y (LH + 10)
#define SPALTE_Y (OBEN_Y + KT_H + 22)
#define KLIENT_H (SPALTE_Y + KT_H + 18 * 18 + 34)
#define STATUS_Y (KLIENT_H - 22)
#define MAX_SP 52
#define MAX_UNDO 300

struct zustand {
    int8_t sp[8][MAX_SP]; int8_t n[8];
    int8_t zelle[4];                 /* -1 = frei */
    int8_t ablage[4];                /* hoechster Rang je Farbe, 0 = leer */
    int16_t zuege;
};
static struct zustand Z;
static struct zustand undo[MAX_UNDO]; static int undo_n;
static int win;
static uint32_t spielnr;
static int sel_art, sel_idx;         /* 0 nichts, 1 Spalte, 2 Zelle */
static char meld[120];
static int gewonnen, dirty = 1;

static void kopie(char* d, const char* s, int max) { int i = 0; while (s[i] && i < max - 1) { d[i] = s[i]; i++; } d[i] = 0; }
static void an(char* d, const char* s, int max) { int n = 0; while (d[n]) n++; int i = 0; while (s[i] && n < max - 1) d[n++] = s[i++]; d[n] = 0; }
static void zahl_an(char* d, uint32_t v, int max) { char t[12]; int k = 0; do { t[k++] = (char)('0' + v % 10); v /= 10; } while (v); char u[12]; int j = 0; while (k) u[j++] = t[--k]; u[j] = 0; an(d, u, max); }

/* ─── Austeilen nach Spielnummer ─── */
static void austeilen(uint32_t nr) {
    int karten[52];
    for (int i = 0; i < 52; i++) karten[i] = 51 - i;        /* Index = Rang*4 + Farbe (Kreuz, Karo, Herz, Pik) */
    uint32_t s = nr;
    for (int i = 0; i < 52; i++) {
        s = (s * 214013u + 2531011u) & 0x7FFFFFFFu;
        int r = (int)(s >> 16);
        int j = 51 - r % (52 - i);
        int t = karten[i]; karten[i] = karten[j]; karten[j] = t;
    }
    static const int farbe_von[4] = { KT_KREUZ, KT_KARO, KT_HERZ, KT_PIK };
    for (int i = 0; i < 8; i++) Z.n[i] = 0;
    for (int i = 0; i < 52; i++) {
        int c = karten[i], k = farbe_von[c % 4] * 13 + c / 4;
        Z.sp[i % 8][Z.n[i % 8]++] = (int8_t)k;
    }
    for (int i = 0; i < 4; i++) { Z.zelle[i] = -1; Z.ablage[i] = 0; }
    Z.zuege = 0; undo_n = 0; sel_art = 0; gewonnen = 0;
}
static void neues_spiel(int gleiches) {
    if (!gleiches) { kt_rnd_start((uint32_t)sys_get_ticks() * 2654435761u); spielnr = (kt_rnd() * 32768u + kt_rnd()) % 32000u + 1; }
    austeilen(spielnr);
    meld[0] = 0;
}

/* ─── Regeln ─── */
static int passt_auf(int oben, int unten) {   /* "unten" auf "oben" legen */
    return kt_rot(oben) != kt_rot(unten) && kt_rang(oben) == kt_rang(unten) + 1;
}
static int freie_zellen(void) { int f = 0; for (int i = 0; i < 4; i++) if (Z.zelle[i] < 0) f++; return f; }
static int leere_spalten(int ausser) { int f = 0; for (int i = 0; i < 8; i++) if (!Z.n[i] && i != ausser) f++; return f; }
static int folge_laenge(int s) {             /* Laenge der geordneten Folge am Ende der Spalte */
    int n = Z.n[s]; if (!n) return 0;
    int l = 1;
    while (l < n && passt_auf(Z.sp[s][n - l - 1], Z.sp[s][n - l])) l++;
    return l;
}
static void sichern(void) {
    if (undo_n == MAX_UNDO) { for (int i = 1; i < MAX_UNDO; i++) undo[i - 1] = undo[i]; undo_n--; }
    undo[undo_n++] = Z;
}
static int kann_ablegen(int k) { return Z.ablage[kt_farbe(k)] == kt_rang(k) - 1; }
static void ablegen(int k) { Z.ablage[kt_farbe(k)] = (int8_t)kt_rang(k); }

/* Sicher automatisch ablegen: Asse und Zweien immer; sonst, wenn beide Ablagen der anderen Farbe schon mindestens Rang-1
 * haben (dann braucht keine Karte mehr diese Karte zum Anlegen). */
static int sicher(int k) {
    int r = kt_rang(k);
    if (!kann_ablegen(k)) return 0;
    if (r <= 2) return 1;
    int a, b;
    if (kt_rot(k)) { a = Z.ablage[KT_PIK]; b = Z.ablage[KT_KREUZ]; } else { a = Z.ablage[KT_HERZ]; b = Z.ablage[KT_KARO]; }
    return a >= r - 1 && b >= r - 1;
}
static void automatisch(int klang) {   /* klang: was nach dem Zug zu hoeren ist (Ablegen, Punkt); Sieg geht vor */
    int weiter = 1;
    while (weiter) {
        weiter = 0;
        for (int i = 0; i < 4; i++) if (Z.zelle[i] >= 0 && sicher(Z.zelle[i])) { ablegen(Z.zelle[i]); Z.zelle[i] = -1; weiter = 1; }
        for (int s = 0; s < 8; s++) if (Z.n[s] && sicher(Z.sp[s][Z.n[s] - 1])) { ablegen(Z.sp[s][Z.n[s] - 1]); Z.n[s]--; weiter = 1; }
    }
    int fertig = 1; for (int i = 0; i < 4; i++) if (Z.ablage[i] != 13) fertig = 0;
    if (fertig && !gewonnen) { gewonnen = 1; kopie(meld, "Gewonnen! F2 startet ein neues Spiel.", sizeof meld); klang = ST_GEWONNEN; }
    st_spielen(klang);
}

/* ─── Zuege ─── */
static int quelle_karte(void) {
    if (sel_art == 1 && Z.n[sel_idx]) return Z.sp[sel_idx][Z.n[sel_idx] - 1];
    if (sel_art == 2) return Z.zelle[sel_idx];
    return -1;
}
static void quelle_entfernen(void) { if (sel_art == 1) Z.n[sel_idx]--; else if (sel_art == 2) Z.zelle[sel_idx] = -1; }

static void zu_spalte(int ziel) {
    if (sel_art == 1 && sel_idx == ziel) { sel_art = 0; return; }
    if (sel_art == 2) {
        int k = Z.zelle[sel_idx];
        if (Z.n[ziel] && !passt_auf(Z.sp[ziel][Z.n[ziel] - 1], k)) { kopie(meld, "Passt nicht: abwechselnd rot/schwarz und eins niedriger.", sizeof meld); st_spielen(ST_FEHLER); sel_art = 0; return; }
        sichern(); Z.zelle[sel_idx] = -1; Z.sp[ziel][Z.n[ziel]++] = (int8_t)k; Z.zuege++; sel_art = 0; automatisch(ST_ABLEGEN); return;
    }
    int q = sel_idx, lang = folge_laenge(q), leer = Z.n[ziel] == 0;
    int maxn = (freie_zellen() + 1) << leere_spalten(leer ? ziel : -1);
    int anzahl = 0;
    if (leer) anzahl = lang < maxn ? lang : maxn;
    else {
        int oben = Z.sp[ziel][Z.n[ziel] - 1];
        for (int l = 1; l <= lang; l++) if (passt_auf(oben, Z.sp[q][Z.n[q] - l])) { anzahl = l; break; }
        if (!anzahl) { kopie(meld, "Passt nicht: abwechselnd rot/schwarz und eins niedriger.", sizeof meld); st_spielen(ST_FEHLER); sel_art = 0; return; }
        if (anzahl > maxn) {
            /* so gebaut, dass Vorsatz + Zahl + Nachsatz uebersetzbar bleiben */
            kopie(meld, "Zu viele Karten auf einmal - mit den freien Zellen und leeren Spalten gehen hoechstens ", sizeof meld);
            zahl_an(meld, (uint32_t)maxn, sizeof meld); an(meld, " Karten.", sizeof meld); st_spielen(ST_FEHLER);
            sel_art = 0; return;
        }
    }
    sichern();
    for (int i = 0; i < anzahl; i++) Z.sp[ziel][Z.n[ziel] + i] = Z.sp[q][Z.n[q] - anzahl + i];
    Z.n[ziel] = (int8_t)(Z.n[ziel] + anzahl); Z.n[q] = (int8_t)(Z.n[q] - anzahl);
    Z.zuege++; sel_art = 0; automatisch(ST_ABLEGEN);
}
static void zu_zelle(int z) {
    int k = quelle_karte(); if (k < 0) return;
    if (sel_art == 2 && sel_idx == z) { sel_art = 0; return; }
    if (Z.zelle[z] >= 0) { kopie(meld, "Diese Zelle ist belegt.", sizeof meld); st_spielen(ST_FEHLER); sel_art = 0; return; }
    sichern(); quelle_entfernen(); Z.zelle[z] = (int8_t)k; Z.zuege++; sel_art = 0; automatisch(ST_ABLEGEN);
}
static void zu_ablage(void) {
    int k = quelle_karte(); if (k < 0) return;
    if (!kann_ablegen(k)) { kopie(meld, "Auf die Ablage kommt je Farbe nur die naechsthoehere Karte (zuerst das Ass).", sizeof meld); st_spielen(ST_FEHLER); sel_art = 0; return; }
    sichern(); quelle_entfernen(); ablegen(k); Z.zuege++; sel_art = 0; automatisch(ST_PUNKT);
}
static void in_freie_zelle(int s) {      /* Doppelklick */
    for (int i = 0; i < 4; i++) if (Z.zelle[i] < 0) { sel_art = 1; sel_idx = s; zu_zelle(i); return; }
    kopie(meld, "Keine freie Zelle.", sizeof meld); st_spielen(ST_FEHLER); sel_art = 0;
}

/* ─── Tasten ─── */
static int k_undo(void) { return undo_n > 0; }
static int k_sel(void) { return sel_art != 0; }
static void taste(int c, int mod) {
    dirty = 1;
    if ((mod & MOD_STRG) && (c == 'z' || c == 'Z')) { if (undo_n) { Z = undo[--undo_n]; gewonnen = 0; sel_art = 0; meld[0] = 0; } return; }
    if (st_taste(c)) return;
    if (c == KEY_F1 + 1) { neues_spiel(0); st_spielen(ST_MISCHEN); return; }
    if (c == KEY_F1 + 2) { neues_spiel(1); st_spielen(ST_MISCHEN); kopie(meld, "Dasselbe Spiel von vorn.", sizeof meld); return; }
    if (c == 27) { sel_art = 0; meld[0] = 0; return; }
    if (c == KEY_F1) { kopie(meld, "Ziel: alle Karten nach Farben auf die Ablage (oben rechts), vom Ass bis zum Koenig.", sizeof meld); return; }
}
static const lk_t KNOEPFE[] = {
    { "Neues Spiel (F2)", KEY_F1 + 1, 0, 0, 0 },
    { "Von vorn (F3)", KEY_F1 + 2, 0, 0, 0 },
    LK_TRENNER,
    { "Rueckgaengig (Strg+Z)", 'z', MOD_STRG, 0, k_undo },
    { "Auswahl aufheben (Esc)", 27, 0, 0, k_sel },
    LK_TRENNER,
    { "Regeln (F1)", KEY_F1, 0, 0, 0 },
    ST_LEISTE,
};
#define NK LK_N(KNOEPFE)

/* ─── Geometrie ─── */
static int zelle_x(int i) { return RAND + i * (KT_B + 4); }
static int ablage_x(int i) { return KLIENT_B - RAND - (4 - i) * (KT_B + 4) + 4; }
static int spalte_x(int s) { return ABST + s * (KT_B + ABST); }
static int abstand(int s) {
    int n = Z.n[s]; if (n <= 1) return 22;
    int platz = STATUS_Y - 8 - SPALTE_Y - KT_H;
    int a = platz / (n - 1); return a > 22 ? 22 : a < 6 ? 6 : a;
}

static void zeichnen(void) {
    kt_fenster = win;
    gfx_fill_rect(win, 0, 0, KLIENT_B, KLIENT_H, rgb(0, 128, 0));
    leiste_zeichnen(win, KNOEPFE, NK, KLIENT_B);
    for (int i = 0; i < 4; i++) {
        if (Z.zelle[i] >= 0) kt_karte(zelle_x(i), OBEN_Y, Z.zelle[i], sel_art == 2 && sel_idx == i);
        else kt_leer(zelle_x(i), OBEN_Y, "Zelle", rgb(0, 80, 0));
    }
    static const int reihenfolge[4] = { KT_PIK, KT_HERZ, KT_KARO, KT_KREUZ };
    for (int i = 0; i < 4; i++) {
        int f = reihenfolge[i];
        if (Z.ablage[f]) kt_karte(ablage_x(i), OBEN_Y, f * 13 + Z.ablage[f] - 1, 0);
        else { kt_leer(ablage_x(i), OBEN_Y, 0, rgb(0, 80, 0)); kt_symbol(f, ablage_x(i) + KT_B / 2, OBEN_Y + KT_H / 2, 14, rgb(0, 96, 0)); }
    }
    for (int s = 0; s < 8; s++) {
        int x = spalte_x(s), a = abstand(s);
        if (!Z.n[s]) { kt_leer(x, SPALTE_Y, 0, rgb(0, 80, 0)); continue; }
        int markiert_ab = sel_art == 1 && sel_idx == s ? Z.n[s] - 1 : 999;
        for (int i = 0; i < Z.n[s]; i++) kt_karte(x, SPALTE_Y + i * a, Z.sp[s][i], i >= markiert_ab);
    }
    gfx_fill_rect(win, 0, STATUS_Y - 2, KLIENT_B, 24, COLOR_GREY);
    if (meld[0]) gfx_draw_text(win, 8, STATUS_Y + 2, meld, COLOR_BLACK);
    else {                                 /* drei Teile einzeln gezeichnet: so greift die Uebersetzung je Teil */
        char t[40]; t[0] = 0; an(t, "Spiel Nr. ", sizeof t); zahl_an(t, spielnr, sizeof t); gfx_draw_text(win, 8, STATUS_Y + 2, t, COLOR_BLACK);
        t[0] = 0; an(t, "Zuege: ", sizeof t); zahl_an(t, (uint32_t)Z.zuege, sizeof t); gfx_draw_text(win, 200, STATUS_Y + 2, t, COLOR_BLACK);
        t[0] = 0; an(t, "Freie Zellen: ", sizeof t); zahl_an(t, (uint32_t)freie_zellen(), sizeof t); gfx_draw_text(win, 340, STATUS_Y + 2, t, COLOR_BLACK);
    }
    gfx_flush();
}

/* ─── Maus ─── */
static int letzt_s = -1; static uint64_t letzt_t;
static void klick(int x, int y) {
    dirty = 1;
    if (y < LH) { int c, m; if (leiste_klick(KNOEPFE, NK, KLIENT_B, x, y, &c, &m)) taste(c, m); return; }
    if (gewonnen) return;
    meld[0] = 0;
    if (y >= OBEN_Y && y < OBEN_Y + KT_H) {
        for (int i = 0; i < 4; i++) if (x >= zelle_x(i) && x < zelle_x(i) + KT_B) {
            if (sel_art) zu_zelle(i);
            else if (Z.zelle[i] >= 0) { sel_art = 2; sel_idx = i; st_spielen(ST_KLICK); }
            return;
        }
        if (x >= ablage_x(0) && sel_art) { zu_ablage(); return; }
        return;
    }
    if (y >= SPALTE_Y && y < STATUS_Y - 4) {
        for (int s = 0; s < 8; s++) if (x >= spalte_x(s) && x < spalte_x(s) + KT_B) {
            uint64_t t = sys_get_ticks();
            if (s == letzt_s && t - letzt_t < 40 && Z.n[s]) { letzt_s = -1; in_freie_zelle(s); return; }
            letzt_s = s; letzt_t = t;
            if (sel_art) zu_spalte(s);
            else if (Z.n[s]) { sel_art = 1; sel_idx = s; st_spielen(ST_KLICK); }
            return;
        }
    }
    sel_art = 0;
}

void _start(void) {
    LH = leiste_hoehe(KNOEPFE, NK, KLIENT_B);
    win = win_create("FreeCell", 30, 10, KLIENT_B + 6, KLIENT_H + 24);
    if (win < 0) sys_exit();
    neues_spiel(0);
    { char a[32]; int n = start_arg(a, sizeof a); if (n > 0) { uint32_t v = 0; for (int i = 0; a[i] >= '0' && a[i] <= '9'; i++) v = v * 10 + (uint32_t)(a[i] - '0'); if (v >= 1 && v <= 32000) { spielnr = v; austeilen(v); } } }
    struct event e;
    int laeuft = 1;
    while (laeuft) {
        if (dirty) { zeichnen(); dirty = 0; }
        evt_wait(&e);
        do {
            if (e.type == EVT_CLOSE) laeuft = 0;
            else if (e.type == EVT_REDRAW) dirty = 1;
            else if (e.type == EVT_KEY) taste(e.param1, e.param2);
            else if (e.type == EVT_CLICK) klick(e.param1, e.param2);
        } while (laeuft && evt_poll(&e));
    }
    win_destroy(win);
    sys_exit();
}
