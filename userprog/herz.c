/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
/*
 * herz.c — Herz (HERZ.ELF): du gegen drei Computer-Spieler (Westen, Norden, Osten). Karten wie Solitaire (userlib/karten.h).
 *
 * Regeln (wie das bekannte Herz-Spiel): Jede Runde 13 Karten. Vorher drei Karten weitergeben - reihum nach links, nach
 * rechts, gegenueber, dann einmal gar nicht. Die Kreuz-2 spielt den ersten Stich an. Farbe bedienen, wenn moeglich.
 * Strafpunkte: jedes Herz 1, die Pik-Dame 13. Im ersten Stich duerfen keine Strafpunkte abgeworfen werden (ausser es geht
 * nicht anders). Herz darf erst ausgespielt werden, wenn schon ein Herz gefallen ist (oder man nur noch Herz hat).
 * Wer alle 26 Strafpunkte einer Runde holt ("Mond schiessen"), bekommt 0 und alle anderen 26.
 * Das Spiel endet, wenn jemand 100 Punkte oder mehr hat; es gewinnt, wer die wenigsten hat.
 * Die Computer-Spieler folgen einfachen Faustregeln (keine Kartenzaehlung, kein Vorausrechnen).
 * Tasten (jede auch als Knopf): Pfeile links/rechts Karte waehlen, Leertaste Karte markieren (Weitergeben) bzw.
 * ausspielen, Enter weitergeben/ausspielen, F2 neues Spiel, F1 Regeln.
 */
#include "w95lib.h"
#include "leiste.h"
#include "karten.h"
#include "spielton.h"

static int LH = LK_H(1);   /* Leistenhoehe: wird beim Start aus der echten Umbruchzahl gesetzt */
#define KLIENT_B 760
#define KLIENT_H (LH + 560)
#define STATUS_Y (KLIENT_H - 22)
#define HAND_Y (STATUS_Y - KT_H - 30)
#define HAND_ABST 40
#define MITTE_X (KLIENT_B / 2)
#define MITTE_Y (LH + 230)

enum { PH_WEITERGEBEN, PH_SPIEL, PH_STICH_ZEIGEN, PH_RUNDENENDE, PH_SPIELENDE };
static const char* NAME[4] = { "Du", "Westen", "Norden", "Osten" };

static int win;
static int hand[4][13], hn[4];
static int punkte[4], runde_punkte[4];
static int stich[4], stich_von[4], stich_n, ausspieler;
static int am_zug;
static int herz_gebrochen, erster_stich;
static int phase, rundennr;
static int markiert[13];              /* beim Weitergeben */
static int cursor;
static char meld[140];
static const char* mond_text;          /* eigene Zeile in der Tischmitte - ganze Saetze, damit die Uebersetzung greift */
static const char* const MOND[4] = {
    "Du hast den Mond geschossen: alle anderen bekommen 26 Punkte.", "Westen hat den Mond geschossen: alle anderen bekommen 26 Punkte.",
    "Norden hat den Mond geschossen: alle anderen bekommen 26 Punkte.", "Osten hat den Mond geschossen: alle anderen bekommen 26 Punkte." };
static const char* const ENDE[4] = {
    "Spielende - du hast gewonnen! F2 = neues Spiel.", "Spielende - gewonnen hat Westen. F2 = neues Spiel.",
    "Spielende - gewonnen hat Norden. F2 = neues Spiel.", "Spielende - gewonnen hat Osten. F2 = neues Spiel." };
static int dirty = 1;
static uint64_t warte_bis;            /* Zeitpunkt fuer den naechsten Computer-Schritt */

static void kopie(char* d, const char* s, int max) { int i = 0; while (s[i] && i < max - 1) { d[i] = s[i]; i++; } d[i] = 0; }
static void an(char* d, const char* s, int max) { int n = 0; while (d[n]) n++; int i = 0; while (s[i] && n < max - 1) d[n++] = s[i++]; d[n] = 0; }
static void zahl_an(char* d, int v, int max) { char t[12]; int k = 0; if (v < 0) { an(d, "-", max); v = -v; } do { t[k++] = (char)('0' + v % 10); v /= 10; } while (v); char u[12]; int j = 0; while (k) u[j++] = t[--k]; u[j] = 0; an(d, u, max); }

#define PIK_DAME (KT_PIK * 13 + 11)
#define KREUZ_2  (KT_KREUZ * 13 + 1)
static int wert(int k) { int r = kt_rang(k); return r == 1 ? 14 : r; }       /* Ass ist hoch */
static int strafe(int k) { return k == PIK_DAME ? 13 : kt_farbe(k) == KT_HERZ ? 1 : 0; }

static void sortieren(int p) {          /* nach Farbe (Kreuz, Karo, Pik, Herz) und Wert */
    static const int ord[4] = { 2, 3, 1, 0 };     /* Pik, Herz, Karo, Kreuz -> Rang der Farbe */
    for (int i = 1; i < hn[p]; i++) for (int j = i; j > 0; j--) {
        int a = hand[p][j - 1], b = hand[p][j];
        int ka = ord[kt_farbe(a)] * 20 + wert(a), kb = ord[kt_farbe(b)] * 20 + wert(b);
        if (ka > kb) { hand[p][j - 1] = b; hand[p][j] = a; } else break;
    }
}
static void entfernen(int p, int i) { for (int k = i; k < hn[p] - 1; k++) hand[p][k] = hand[p][k + 1]; hn[p]--; }
static int hat_farbe(int p, int f) { for (int i = 0; i < hn[p]; i++) if (kt_farbe(hand[p][i]) == f) return 1; return 0; }
static int nur_herz(int p) { for (int i = 0; i < hn[p]; i++) if (kt_farbe(hand[p][i]) != KT_HERZ) return 0; return 1; }
static int richtung(void) { return rundennr % 4; }   /* 0 links, 1 rechts, 2 gegenueber, 3 keine */

static int hat_karte_kreuz2(int p) { for (int i = 0; i < hn[p]; i++) if (hand[p][i] == KREUZ_2) return 1; return 0; }
/* Ist Karte i von Spieler p jetzt erlaubt? grund bekommt den Text, warum nicht */
static int erlaubt(int p, int i, const char** grund) {
    int k = hand[p][i];
    if (stich_n == 0) {
        if (erster_stich && hat_karte_kreuz2(p) && k != KREUZ_2) { *grund = "Der erste Stich beginnt mit der Kreuz-2."; return 0; }
        if (kt_farbe(k) == KT_HERZ && !herz_gebrochen && !nur_herz(p)) { *grund = "Herz darf erst ausgespielt werden, wenn schon ein Herz gefallen ist."; return 0; }
        return 1;
    }
    int f = kt_farbe(stich[0]);
    if (hat_farbe(p, f) && kt_farbe(k) != f) { *grund = "Du musst die ausgespielte Farbe bedienen."; return 0; }
    if (erster_stich && strafe(k) && !hat_farbe(p, f)) {
        for (int j = 0; j < hn[p]; j++) if (!strafe(hand[p][j])) { *grund = "Im ersten Stich duerfen keine Strafpunkte abgeworfen werden."; return 0; }
    }
    return 1;
}

/* ─── Runde ─── */
static void runde_beginnen(void) {
    int d[52]; for (int i = 0; i < 52; i++) d[i] = i;
    for (int i = 51; i > 0; i--) { int j = (int)(kt_rnd() % (uint32_t)(i + 1)); int t = d[i]; d[i] = d[j]; d[j] = t; }
    for (int p = 0; p < 4; p++) { hn[p] = 13; for (int i = 0; i < 13; i++) hand[p][i] = d[p * 13 + i]; sortieren(p); runde_punkte[p] = 0; }
    for (int i = 0; i < 13; i++) markiert[i] = 0;
    stich_n = 0; herz_gebrochen = 0; erster_stich = 1; cursor = 0;
    if (richtung() == 3) { phase = PH_SPIEL; kopie(meld, "In dieser Runde wird nicht weitergegeben.", sizeof meld); }
    else {
        phase = PH_WEITERGEBEN;
        static const char* r[3] = { "Drei Karten markieren und weitergeben: nach links (an Westen)",      /* ganze Saetze: uebersetzbar */
                                    "Drei Karten markieren und weitergeben: nach rechts (an Osten)",
                                    "Drei Karten markieren und weitergeben: gegenueber (an Norden)" };
        kopie(meld, r[richtung()], sizeof meld);
    }
    if (phase == PH_SPIEL) { for (int p = 0; p < 4; p++) if (hat_karte_kreuz2(p)) { am_zug = p; ausspieler = p; } warte_bis = sys_get_ticks() + 60; }
}
static void neues_spiel(void) {
    kt_rnd_start((uint32_t)sys_get_ticks() * 2654435761u);
    for (int p = 0; p < 4; p++) punkte[p] = 0;
    rundennr = 0;
    runde_beginnen();
}

/* ─── Computer ─── */
static void computer_weitergeben(int p, int* wahl) {   /* die drei gefaehrlichsten Karten */
    int pik_klein = 0; for (int i = 0; i < hn[p]; i++) if (kt_farbe(hand[p][i]) == KT_PIK && wert(hand[p][i]) < 12) pik_klein++;
    int g[13];
    for (int i = 0; i < hn[p]; i++) {
        int k = hand[p][i], w = wert(k);
        g[i] = w;
        if (k == PIK_DAME) g[i] = pik_klein >= 3 ? 5 : 100;
        else if (kt_farbe(k) == KT_PIK && w > 12) g[i] = pik_klein >= 3 ? w : 60 + w;
        else if (kt_farbe(k) == KT_HERZ) g[i] = w + 8;
    }
    for (int n = 0; n < 3; n++) {
        int best = -1;
        for (int i = 0; i < hn[p]; i++) { int schon = 0; for (int m = 0; m < n; m++) if (wahl[m] == i) schon = 1; if (!schon && (best < 0 || g[i] > g[best])) best = i; }
        wahl[n] = best;
    }
}
static int stich_gewinner_wert(void) {   /* hoechster Wert der ausgespielten Farbe im Stich */
    int f = kt_farbe(stich[0]), w = 0;
    for (int i = 0; i < stich_n; i++) if (kt_farbe(stich[i]) == f && wert(stich[i]) > w) w = wert(stich[i]);
    return w;
}
static int stich_strafe(void) { int s = 0; for (int i = 0; i < stich_n; i++) s += strafe(stich[i]); return s; }
static int computer_waehlen(int p) {
    const char* g;
    int ok[13], n = 0;
    for (int i = 0; i < hn[p]; i++) if (erlaubt(p, i, &g)) ok[n++] = i;
    if (n == 1) return ok[0];
    if (stich_n == 0) {                      /* ausspielen: niedrigste Karte, Pik meiden wenn man die Dame/hohe Pik hat */
        int best = -1, bw = 99;
        for (int j = 0; j < n; j++) {
            int k = hand[p][ok[j]], w = wert(k) + (kt_farbe(k) == KT_HERZ ? 6 : 0) + (k == PIK_DAME ? 30 : 0);
            if (kt_farbe(k) == KT_PIK && w < 12) { for (int i = 0; i < hn[p]; i++) if (hand[p][i] == PIK_DAME) w += 10; }
            if (w < bw) { bw = w; best = ok[j]; }
        }
        return best;
    }
    int f = kt_farbe(stich[0]);
    if (hat_farbe(p, f)) {
        int hoch = stich_gewinner_wert();
        int letzter = stich_n == 3;
        /* Pik-Dame abwerfen, wenn ein hoeheres Pik den Stich holt */
        if (f == KT_PIK && hoch > 12) for (int j = 0; j < n; j++) if (hand[p][ok[j]] == PIK_DAME) return ok[j];
        int unter = -1, ueber = -1;
        for (int j = 0; j < n; j++) {
            int w = wert(hand[p][ok[j]]);
            if (w < hoch && (unter < 0 || w > wert(hand[p][unter]))) unter = ok[j];          /* hoechste, die nicht sticht */
            if (w > hoch && (ueber < 0 || w > wert(hand[p][ueber]))) ueber = ok[j];          /* hoechste ueberhaupt */
        }
        if (letzter && stich_strafe() == 0 && ueber >= 0 && !(f == KT_PIK && hand[p][ueber] == PIK_DAME)) return ueber;   /* gefahrlos hoch loswerden */
        if (unter >= 0) return unter;
        int tief = ok[0]; for (int j = 1; j < n; j++) if (wert(hand[p][ok[j]]) < wert(hand[p][tief])) tief = ok[j];
        return letzter && ueber >= 0 ? ueber : tief;
    }
    /* nicht bedienen koennen: Pik-Dame, hohe Pik, hohe Herz, sonst hoechste Karte */
    int best = ok[0], bw = -1;
    for (int j = 0; j < n; j++) {
        int k = hand[p][ok[j]], w = wert(k);
        if (k == PIK_DAME) w = 100; else if (kt_farbe(k) == KT_PIK && w > 12) w = 60 + w; else if (kt_farbe(k) == KT_HERZ) w = 30 + w;
        if (w > bw) { bw = w; best = ok[j]; }
    }
    return best;
}

/* ─── Spielablauf ─── */
static void karte_spielen(int p, int i) {
    int k = hand[p][i];
    stich[stich_n] = k; stich_von[stich_n] = p; stich_n++;
    if (kt_farbe(k) == KT_HERZ) herz_gebrochen = 1;
    entfernen(p, i);
    if (p == 0 && cursor >= hn[0]) cursor = hn[0] ? hn[0] - 1 : 0;
    st_spielen(ST_ABLEGEN);
    if (stich_n == 4) { phase = PH_STICH_ZEIGEN; warte_bis = sys_get_ticks() + 120; }
    else { am_zug = (p + 1) % 4; warte_bis = sys_get_ticks() + 45; }
    dirty = 1;
}
static void stich_abschliessen(void) {
    int f = kt_farbe(stich[0]), gw = 0, g = stich_von[0];
    for (int i = 0; i < 4; i++) if (kt_farbe(stich[i]) == f && wert(stich[i]) > gw) { gw = wert(stich[i]); g = stich_von[i]; }
    int strafe_jetzt = stich_strafe();
    runde_punkte[g] += strafe_jetzt;
    int klang = g == 0 ? (strafe_jetzt ? ST_FEHLER : ST_REIHE) : -1;   /* nur eigene Stiche: sauber = gut, mit Strafpunkten = schlecht */
    stich_n = 0; erster_stich = 0; am_zug = g; ausspieler = g;
    meld[0] = 0;
    if (hn[0] == 0) {                      /* Runde vorbei */
        int mond = -1; for (int p = 0; p < 4; p++) if (runde_punkte[p] == 26) mond = p;
        if (mond >= 0) for (int p = 0; p < 4; p++) punkte[p] += p == mond ? 0 : 26;
        else for (int p = 0; p < 4; p++) punkte[p] += runde_punkte[p];
        int ende = 0; for (int p = 0; p < 4; p++) if (punkte[p] >= 100) ende = 1;
        mond_text = mond >= 0 ? MOND[mond] : 0;
        if (mond == 0) klang = ST_GEWONNEN;
        if (ende) {
            int best = 0; for (int p = 1; p < 4; p++) if (punkte[p] < punkte[best]) best = p;
            phase = PH_SPIELENDE;
            an(meld, ENDE[best], sizeof meld);
            klang = best == 0 ? ST_GEWONNEN : ST_VERLOREN;
        } else { phase = PH_RUNDENENDE; an(meld, "Runde vorbei. Enter = naechste Runde.", sizeof meld); }
        st_spielen(klang);
        return;
    }
    st_spielen(klang);
    phase = PH_SPIEL;
    warte_bis = sys_get_ticks() + 30;
}
static void weitergeben(void) {
    int wahl[4][3];
    int n = 0; for (int i = 0; i < 13; i++) if (markiert[i]) wahl[0][n++] = i;
    for (int p = 1; p < 4; p++) computer_weitergeben(p, wahl[p]);
    static const int ziel_d[3] = { 1, 3, 2 };
    int karten[4][3];
    for (int p = 0; p < 4; p++) for (int j = 0; j < 3; j++) karten[p][j] = hand[p][wahl[p][j]];
    for (int p = 0; p < 4; p++) {      /* entfernen (hoechster Index zuerst) */
        int idx[3] = { wahl[p][0], wahl[p][1], wahl[p][2] };
        for (int a = 0; a < 3; a++) for (int b = a + 1; b < 3; b++) if (idx[b] > idx[a]) { int t = idx[a]; idx[a] = idx[b]; idx[b] = t; }
        for (int j = 0; j < 3; j++) entfernen(p, idx[j]);
    }
    int bekommen[3];
    for (int p = 0; p < 4; p++) {
        int z = (p + ziel_d[richtung()]) % 4;
        for (int j = 0; j < 3; j++) { hand[z][hn[z]++] = karten[p][j]; if (z == 0) bekommen[j] = karten[p][j]; }
    }
    for (int p = 0; p < 4; p++) sortieren(p);
    for (int i = 0; i < 13; i++) markiert[i] = 0;
    for (int i = 0; i < 13; i++) for (int j = 0; j < 3; j++) if (hand[0][i] == bekommen[j]) markiert[i] = 1;   /* neue Karten kurz zeigen */
    phase = PH_SPIEL;
    for (int p = 0; p < 4; p++) if (hat_karte_kreuz2(p)) { am_zug = p; ausspieler = p; }
    kopie(meld, "Die hervorgehobenen Karten hast du bekommen.", sizeof meld);
    st_spielen(ST_MISCHEN);
    warte_bis = sys_get_ticks() + 100;
}
static void computer_schritt(void) {
    if (sys_get_ticks() < warte_bis) return;
    if (phase == PH_STICH_ZEIGEN) { stich_abschliessen(); dirty = 1; return; }
    if (phase == PH_SPIEL && am_zug != 0) { karte_spielen(am_zug, computer_waehlen(am_zug)); return; }
}

/* ─── Du ─── */
static void du_spielst(int i) {
    if (phase != PH_SPIEL || am_zug != 0 || i < 0 || i >= hn[0]) return;
    const char* g;
    if (!erlaubt(0, i, &g)) { kopie(meld, g, sizeof meld); st_spielen(ST_FEHLER); dirty = 1; return; }
    for (int k = 0; k < 13; k++) markiert[k] = 0;
    meld[0] = 0;
    karte_spielen(0, i);
}
static void taste(int c, int mod) {
    (void)mod; dirty = 1;
    if (st_taste(c)) return;
    if (c == KEY_F1 + 1) { neues_spiel(); st_spielen(ST_MISCHEN); return; }
    if (c == KEY_F1) { kopie(meld, "Strafpunkte: Herz je 1, Pik-Dame 13. Wenig Punkte sind gut. Spielende bei 100.", sizeof meld); return; }
    if (c == KEY_LINKS) { if (cursor > 0) cursor--; return; }
    if (c == KEY_RECHTS) { if (cursor < hn[0] - 1) cursor++; return; }
    if (phase == PH_WEITERGEBEN) {
        int n = 0; for (int i = 0; i < 13; i++) n += markiert[i];
        if (c == ' ') { if (markiert[cursor]) { markiert[cursor] = 0; st_spielen(ST_KLICK); } else if (n < 3) { markiert[cursor] = 1; st_spielen(ST_KLICK); } else { kopie(meld, "Es sind schon drei Karten markiert.", sizeof meld); st_spielen(ST_FEHLER); } return; }
        if (c == '\n' || c == '\r') { if (n == 3) weitergeben(); else { kopie(meld, "Erst genau drei Karten markieren.", sizeof meld); st_spielen(ST_FEHLER); } return; }
        return;
    }
    if (phase == PH_RUNDENENDE && (c == '\n' || c == '\r' || c == ' ')) { rundennr++; runde_beginnen(); return; }
    if (phase == PH_SPIEL && (c == '\n' || c == '\r' || c == ' ')) du_spielst(cursor);
}
static int k_auswahl(void) { return (phase == PH_WEITERGEBEN || (phase == PH_SPIEL && am_zug == 0)) && hn[0] > 0; }
static int k_enter(void) {
    if (phase == PH_WEITERGEBEN) { int n = 0; for (int i = 0; i < 13; i++) n += markiert[i]; return n == 3; }
    return phase == PH_RUNDENENDE || (phase == PH_SPIEL && am_zug == 0);
}
static int k_markieren(void) { return phase == PH_WEITERGEBEN; }
static const lk_t KNOEPFE[] = {
    { "Neues Spiel (F2)", KEY_F1 + 1, 0, 0, 0 },
    LK_TRENNER,
    { "<- Karte", KEY_LINKS, 0, 0, k_auswahl },
    { "Karte ->", KEY_RECHTS, 0, 0, k_auswahl },
    { "Markieren (Leertaste)", ' ', 0, 0, k_markieren },
    { "Weitergeben / Spielen (Enter)", '\n', 0, 0, k_enter },
    LK_TRENNER,
    { "Regeln (F1)", KEY_F1, 0, 0, 0 },
    ST_LEISTE,
};
#define NK LK_N(KNOEPFE)

/* ─── Zeichnen ─── */
static int hand_x0(void) { return (KLIENT_B - (KT_B + (hn[0] - 1) * HAND_ABST)) / 2; }
static void stich_pos(int p, int* x, int* y) {
    switch (p) {
        case 0: *x = MITTE_X - KT_B / 2; *y = MITTE_Y + 20; break;
        case 1: *x = MITTE_X - KT_B - 50; *y = MITTE_Y - KT_H / 2; break;
        case 2: *x = MITTE_X - KT_B / 2; *y = MITTE_Y - KT_H - 20; break;
        default: *x = MITTE_X + 50; *y = MITTE_Y - KT_H / 2; break;
    }
}
static void name_mit_punkten(int p, int x, int y) {
    char t[60]; t[0] = 0; an(t, NAME[p], sizeof t); an(t, ": ", sizeof t); zahl_an(t, punkte[p], sizeof t);
    if (phase != PH_WEITERGEBEN) { an(t, " (+", sizeof t); zahl_an(t, runde_punkte[p], sizeof t); an(t, ")", sizeof t); }
    uint32_t f = (phase == PH_SPIEL && am_zug == p) ? COLOR_YELLOW : COLOR_WHITE;
    gfx_draw_text(win, x, y, t, f);
}
static void zeichnen(void) {
    kt_fenster = win;
    gfx_fill_rect(win, 0, 0, KLIENT_B, KLIENT_H, rgb(0, 128, 0));
    leiste_zeichnen(win, KNOEPFE, NK, KLIENT_B);
    /* Gegner: Rueckseiten (Anzahl Karten) */
    for (int i = 0; i < hn[1]; i++) kt_rueckseite(14, LH + 60 + i * 18, 56, 40);
    for (int i = 0; i < hn[3]; i++) kt_rueckseite(KLIENT_B - 70, LH + 60 + i * 18, 56, 40);
    for (int i = 0; i < hn[2]; i++) kt_rueckseite(MITTE_X - (40 + 12 * 18) / 2 + i * 18, LH + 30, 40, 56);
    name_mit_punkten(1, 14, LH + 38);
    name_mit_punkten(3, KLIENT_B - 200, LH + 38);
    name_mit_punkten(2, MITTE_X + 140, LH + 12);
    /* Stich */
    for (int i = 0; i < stich_n; i++) { int x, y; stich_pos(stich_von[i], &x, &y); kt_karte(x, y, stich[i], 0); }
    /* deine Hand */
    int x0 = hand_x0();
    for (int i = 0; i < hn[0]; i++) {
        const char* g;
        int y = HAND_Y - (markiert[i] ? 18 : 0);
        int grau = phase == PH_SPIEL && am_zug == 0 && !erlaubt(0, i, &g);
        kt_karte(x0 + i * HAND_ABST, y, hand[0][i], grau ? 2 : 0);
        if (i == cursor && k_auswahl()) gfx_draw_rect(win, x0 + i * HAND_ABST - 2, y - 2, (i == hn[0] - 1 ? KT_B : HAND_ABST) + 3, KT_H + 4, COLOR_YELLOW);
    }
    name_mit_punkten(0, 14, HAND_Y + KT_H + 6);
    gfx_fill_rect(win, 0, STATUS_Y - 2, KLIENT_B, 24, COLOR_GREY);
    const char* st = meld;
    if (!meld[0]) st = phase == PH_SPIEL ? (am_zug == 0 ? "Du bist dran: eine Karte anklicken (oder Pfeile + Enter)." : "Die anderen spielen ...") : "";
    gfx_draw_text(win, 8, STATUS_Y + 2, st, COLOR_BLACK);
    if (mond_text && (phase == PH_RUNDENENDE || phase == PH_SPIELENDE)) gfx_draw_text(win, MITTE_X - 250, MITTE_Y, mond_text, COLOR_YELLOW);
    gfx_flush();
}

static void klick(int x, int y) {
    dirty = 1;
    if (y < LH) { int c, m; if (leiste_klick(KNOEPFE, NK, KLIENT_B, x, y, &c, &m)) taste(c, m); return; }
    if (phase == PH_RUNDENENDE) { taste('\n', 0); return; }
    if (y < HAND_Y - 20 || y > HAND_Y + KT_H) return;
    int x0 = hand_x0();
    for (int i = hn[0] - 1; i >= 0; i--) {      /* oberste (rechte) Karte zuerst */
        int kx = x0 + i * HAND_ABST, ky = HAND_Y - (markiert[i] ? 18 : 0);
        if (x >= kx && x < kx + KT_B && y >= ky && y < ky + KT_H) {
            cursor = i;
            if (phase == PH_WEITERGEBEN) taste(' ', 0); else if (phase == PH_SPIEL) du_spielst(i);
            return;
        }
    }
}

void _start(void) {
    LH = leiste_hoehe(KNOEPFE, NK, KLIENT_B);
    win = win_create("Herz", 40, 10, KLIENT_B + 6, KLIENT_H + 24);
    if (win < 0) sys_exit();
    neues_spiel();
    struct event e;
    int laeuft = 1;
    while (laeuft) {
        if (dirty) { zeichnen(); dirty = 0; }
        if (phase == PH_STICH_ZEIGEN || (phase == PH_SPIEL && am_zug != 0)) {
            while (evt_poll(&e)) {
                if (e.type == EVT_CLOSE) laeuft = 0;
                else if (e.type == EVT_KEY) taste(e.param1, e.param2);
                else if (e.type == EVT_CLICK && e.param2 < LH) klick(e.param1, e.param2);
                else if (e.type == EVT_REDRAW) dirty = 1;
            }
            computer_schritt();
            sys_sleep(20);
            continue;
        }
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
