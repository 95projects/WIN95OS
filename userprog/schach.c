/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
/* schach.c — Schach fuer Win95OS (Mensch = Weiss gegen Computer = Schwarz).
 *
 * Voller Regelsatz: Rochade, en passant, Matt/Patt-Erkennung, Schach-Verbot.
 * Bewusst vereinfacht (ehrlich dokumentiert):
 *   - Bauernumwandlung immer zur Dame (keine Unterverwandlung)
 *   - keine 50-Zuege-/Stellungswiederholungs-Remis, kein Material-Remis
 *   - Computer: Alpha-Beta-Suche mit Schlagzug-Nachsuche, 3 Stufen
 *     (Tiefe 2/3/4), nur Material + einfache Positionswerte, ganzzahlig.
 * Bedienung: Figur anklicken, Zielfeld anklicken. N=neu, U=Zug zurueck, L=Stufe.
 * Buchstaben: K Koenig, D Dame, T Turm, L Laeufer, S Springer, B Bauer.
 */
#include "spiel.h"
#include "widgets.h"
#include "framebuffer_user.h"
#include "spielton.h"

#define ZELLE 52
#define RAND 16
#define PX0 (RAND + 8 * ZELLE + 12)       /* Seitenleiste */
#define KLIENT_B (PX0 + 172)
#define KLIENT_H (8 * ZELLE + RAND)

enum { LEER = 0, BAUER = 1, SPRINGER = 2, LAEUFER = 3, TURM = 4, DAME = 5, KOENIG = 6 };
enum { R_WK = 1, R_WQ = 2, R_BK = 4, R_BQ = 8 };
enum { F_EP = 1, F_ROCH = 2, F_DOPPEL = 4 };

struct zug { uint8_t von, nach, flag, promo; int16_t wert; };
struct undo { int8_t gef, bew, ep; uint8_t rechte; };

static int win;
static int8_t brett[64];                  /* + weiss, - schwarz; Index = zeile*8+spalte, Zeile 0 = Reihe 8 */
static int seite;                          /* +1 Weiss am Zug, -1 Schwarz */
static uint8_t rechte;
static int ep;                             /* en-passant-Zielfeld oder -1 */
static int ksq[2];                         /* Koenigsfelder: [0]=weiss [1]=schwarz */

static struct zug hist_z[600];
static struct undo hist_u[600];
static int hist_n;
static int auswahl = -1;
static struct zug ziele[40]; static int ziele_n;
static int stufe = 2;                      /* 1..3 -> Tiefe 2..4 */
static int ende;                           /* 0 laeuft, 1 Matt (Weiss gewinnt), 2 Matt (Schwarz gewinnt), 3 Patt */
static int denkt;
static int letzter_von = -1, letzter_nach = -1;

static const uint8_t MASKE_ALLE = 15;
static uint8_t maske(int sq) {
    switch (sq) {
        case 0: return MASKE_ALLE & ~R_BQ;
        case 4: return MASKE_ALLE & ~(R_BK | R_BQ);
        case 7: return MASKE_ALLE & ~R_BK;
        case 56: return MASKE_ALLE & ~R_WQ;
        case 60: return MASKE_ALLE & ~(R_WK | R_WQ);
        case 63: return MASKE_ALLE & ~R_WK;
        default: return MASKE_ALLE;
    }
}

static const int WERT[7] = { 0, 100, 320, 330, 500, 900, 20000 };

static void grundstellung(void) {
    static const int8_t hinten[8] = { TURM, SPRINGER, LAEUFER, DAME, KOENIG, LAEUFER, SPRINGER, TURM };
    for (int i = 0; i < 64; i++) brett[i] = 0;
    for (int c = 0; c < 8; c++) {
        brett[c] = -hinten[c]; brett[8 + c] = -BAUER;
        brett[48 + c] = BAUER; brett[56 + c] = hinten[c];
    }
    seite = 1; rechte = 15; ep = -1; ksq[0] = 60; ksq[1] = 4;
    hist_n = 0; auswahl = -1; ziele_n = 0; ende = 0; letzter_von = letzter_nach = -1;
}

static int betrag(int x) { return x < 0 ? -x : x; }

/* Wird Feld sq von Seite 'von' (+1/-1) angegriffen? */
static int angegriffen(int sq, int von) {
    int r = sq >> 3, c = sq & 7;
    /* Bauern: ein weisser Bauer steht unter dem angegriffenen Feld (Zeile r+1) */
    int pr = r + (von > 0 ? 1 : -1);
    if (pr >= 0 && pr < 8) {
        if (c > 0 && brett[pr * 8 + c - 1] == von * BAUER) return 1;
        if (c < 7 && brett[pr * 8 + c + 1] == von * BAUER) return 1;
    }
    static const int8_t SPR[8][2] = { {-2,-1},{-2,1},{-1,-2},{-1,2},{1,-2},{1,2},{2,-1},{2,1} };
    for (int i = 0; i < 8; i++) {
        int rr = r + SPR[i][0], cc = c + SPR[i][1];
        if (rr >= 0 && rr < 8 && cc >= 0 && cc < 8 && brett[rr * 8 + cc] == von * SPRINGER) return 1;
    }
    for (int dr = -1; dr <= 1; dr++)
        for (int dc = -1; dc <= 1; dc++) {
            if (!dr && !dc) continue;
            int rr = r + dr, cc = c + dc;
            if (rr >= 0 && rr < 8 && cc >= 0 && cc < 8 && brett[rr * 8 + cc] == von * KOENIG) return 1;
            /* Gleiter */
            int diag = dr && dc;
            for (rr = r + dr, cc = c + dc; rr >= 0 && rr < 8 && cc >= 0 && cc < 8; rr += dr, cc += dc) {
                int p = brett[rr * 8 + cc];
                if (!p) continue;
                if (p * von > 0) {
                    int t = betrag(p);
                    if (t == DAME || (diag && t == LAEUFER) || (!diag && t == TURM)) return 1;
                }
                break;
            }
        }
    return 0;
}

static int im_schach(int s) { return angegriffen(ksq[s > 0 ? 0 : 1], -s); }

static void ausfuehren(const struct zug* m, struct undo* u) {
    int p = brett[m->von];
    u->gef = brett[m->nach]; u->rechte = rechte; u->ep = (int8_t)ep; u->bew = (int8_t)p;
    brett[m->nach] = (int8_t)p; brett[m->von] = 0;
    if (m->flag & F_EP) {
        int cap = m->nach + (p > 0 ? 8 : -8);
        u->gef = brett[cap]; brett[cap] = 0;
    }
    if (m->flag & F_ROCH) {
        if (m->nach == 62) { brett[61] = brett[63]; brett[63] = 0; }
        else if (m->nach == 58) { brett[59] = brett[56]; brett[56] = 0; }
        else if (m->nach == 6) { brett[5] = brett[7]; brett[7] = 0; }
        else if (m->nach == 2) { brett[3] = brett[0]; brett[0] = 0; }
    }
    if (m->promo) brett[m->nach] = (int8_t)(p > 0 ? m->promo : -m->promo);
    if (betrag(p) == KOENIG) ksq[p > 0 ? 0 : 1] = m->nach;
    ep = (m->flag & F_DOPPEL) ? (m->von + m->nach) / 2 : -1;
    rechte &= maske(m->von) & maske(m->nach);
    seite = -seite;
}

static void zuruecknehmen(const struct zug* m, const struct undo* u) {
    seite = -seite; rechte = u->rechte; ep = u->ep;
    int p = u->bew;
    brett[m->von] = (int8_t)p;
    if (m->flag & F_EP) {
        brett[m->nach] = 0;
        brett[m->nach + (p > 0 ? 8 : -8)] = u->gef;
    } else brett[m->nach] = u->gef;
    if (m->flag & F_ROCH) {
        if (m->nach == 62) { brett[63] = brett[61]; brett[61] = 0; }
        else if (m->nach == 58) { brett[56] = brett[59]; brett[59] = 0; }
        else if (m->nach == 6) { brett[7] = brett[5]; brett[5] = 0; }
        else if (m->nach == 2) { brett[0] = brett[3]; brett[3] = 0; }
    }
    if (betrag(p) == KOENIG) ksq[p > 0 ? 0 : 1] = m->von;
}

static void add(struct zug* l, int* n, int von, int nach, int flag, int promo, int score) {
    l[*n].von = (uint8_t)von; l[*n].nach = (uint8_t)nach; l[*n].flag = (uint8_t)flag;
    l[*n].promo = (uint8_t)promo; l[*n].wert = (int16_t)score; (*n)++;
}

/* Pseudo-legale Zuege der Seite 'seite'. nur_schlag: nur Schlagzuege/Umwandlungen. */
static int erzeuge(struct zug* l, int nur_schlag) {
    int n = 0;
    static const int8_t SPR[8][2] = { {-2,-1},{-2,1},{-1,-2},{-1,2},{1,-2},{1,2},{2,-1},{2,1} };
    for (int sq = 0; sq < 64; sq++) {
        int p = brett[sq];
        if (!p || (p > 0) != (seite > 0)) continue;
        int t = betrag(p), r = sq >> 3, c = sq & 7;
        if (t == BAUER) {
            int dr = seite > 0 ? -1 : 1, start = seite > 0 ? 6 : 1, letzte = seite > 0 ? 0 : 7;
            int rr = r + dr;
            if (rr < 0 || rr > 7) continue;
            for (int dc = -1; dc <= 1; dc += 2) {
                int cc = c + dc;
                if (cc < 0 || cc > 7) continue;
                int to = rr * 8 + cc, z = brett[to];
                if (z && (z > 0) != (seite > 0))
                    add(l, &n, sq, to, 0, rr == letzte ? DAME : 0, WERT[betrag(z)] * 10 - 1 + (rr == letzte ? 900 : 0));
                else if (to == ep && !z) add(l, &n, sq, to, F_EP, 0, 1000 - 1);
            }
            int to = rr * 8 + c;
            if (!brett[to]) {
                if (rr == letzte) add(l, &n, sq, to, 0, DAME, 900);
                else if (!nur_schlag) {
                    add(l, &n, sq, to, 0, 0, 0);
                    if (r == start && !brett[(rr + dr) * 8 + c]) add(l, &n, sq, (rr + dr) * 8 + c, F_DOPPEL, 0, 0);
                }
            }
        } else if (t == SPRINGER) {
            for (int i = 0; i < 8; i++) {
                int rr = r + SPR[i][0], cc = c + SPR[i][1];
                if (rr < 0 || rr > 7 || cc < 0 || cc > 7) continue;
                int to = rr * 8 + cc, z = brett[to];
                if (z && (z > 0) == (seite > 0)) continue;
                if (z) add(l, &n, sq, to, 0, 0, WERT[betrag(z)] * 10 - t);
                else if (!nur_schlag) add(l, &n, sq, to, 0, 0, 0);
            }
        } else {
            int d0 = 0, d1 = 8;
            if (t == LAEUFER) d0 = 4; else if (t == TURM) d1 = 4;
            static const int8_t RICHT[8][2] = { {-1,0},{1,0},{0,-1},{0,1},{-1,-1},{-1,1},{1,-1},{1,1} };
            for (int d = d0; d < d1; d++) {
                int rr = r, cc = c;
                for (;;) {
                    rr += RICHT[d][0]; cc += RICHT[d][1];
                    if (rr < 0 || rr > 7 || cc < 0 || cc > 7) break;
                    int to = rr * 8 + cc, z = brett[to];
                    if (z) {
                        if ((z > 0) != (seite > 0)) add(l, &n, sq, to, 0, 0, WERT[betrag(z)] * 10 - t);
                        break;
                    }
                    if (!nur_schlag) add(l, &n, sq, to, 0, 0, 0);
                    if (t == KOENIG) break;
                }
            }
            if (t == KOENIG && !nur_schlag) {
                if (seite > 0 && sq == 60) {
                    if ((rechte & R_WK) && !brett[61] && !brett[62] && brett[63] == TURM &&
                        !angegriffen(60, -1) && !angegriffen(61, -1) && !angegriffen(62, -1))
                        add(l, &n, 60, 62, F_ROCH, 0, 0);
                    if ((rechte & R_WQ) && !brett[59] && !brett[58] && !brett[57] && brett[56] == TURM &&
                        !angegriffen(60, -1) && !angegriffen(59, -1) && !angegriffen(58, -1))
                        add(l, &n, 60, 58, F_ROCH, 0, 0);
                } else if (seite < 0 && sq == 4) {
                    if ((rechte & R_BK) && !brett[5] && !brett[6] && brett[7] == -TURM &&
                        !angegriffen(4, 1) && !angegriffen(5, 1) && !angegriffen(6, 1))
                        add(l, &n, 4, 6, F_ROCH, 0, 0);
                    if ((rechte & R_BQ) && !brett[3] && !brett[2] && !brett[1] && brett[0] == -TURM &&
                        !angegriffen(4, 1) && !angegriffen(3, 1) && !angegriffen(2, 1))
                        add(l, &n, 4, 2, F_ROCH, 0, 0);
                }
            }
        }
    }
    return n;
}

/* Legale Zuege des Spielers am Zug (fuer UI/Matt-Pruefung) */
static int legale(struct zug* out) {
    struct zug l[110]; int n = erzeuge(l, 0), k = 0;
    for (int i = 0; i < n; i++) {
        struct undo u; int s = seite;
        ausfuehren(&l[i], &u);
        int ok = !im_schach(s);
        zuruecknehmen(&l[i], &u);
        if (ok) out[k++] = l[i];
    }
    return k;
}

/* ── Bewertung (aus Sicht von Weiss), dann negamax ─────────────────── */
static int bewerten(void) {
    int s = 0;
    for (int sq = 0; sq < 64; sq++) {
        int p = brett[sq];
        if (!p) continue;
        int t = betrag(p), r = sq >> 3, c = sq & 7;
        int mitte = (3 - (c < 4 ? 3 - c : c - 4)) + (3 - (r < 4 ? 3 - r : r - 4));   /* 0..6 */
        int w = WERT[t];
        if (t == BAUER) { int fort = p > 0 ? 6 - r : r - 1; w += fort * 6 + (c >= 2 && c <= 5 ? 4 : 0); }
        else if (t == SPRINGER) w += mitte * 6;
        else if (t == LAEUFER) w += mitte * 3;
        else if (t == DAME) w += mitte;
        else if (t == KOENIG) { int heim = p > 0 ? r - 7 : -r; w += (heim * 8) + ((c <= 1 || c >= 6) ? 10 : 0); if (heim < 0) w += heim * 6; }
        s += p > 0 ? w : -w;
    }
    return s;
}

#define MAXTIEFE 10
static struct zug zl[MAXTIEFE + 6][110];
static long knoten;

static int quiesz(int alpha, int beta, int ply) {
    int stand = bewerten() * seite;
    if (stand >= beta) return beta;
    if (stand > alpha) alpha = stand;
    if (ply >= MAXTIEFE + 4) return stand;
    struct zug* l = zl[ply]; int n = erzeuge(l, 1);
    for (int i = 0; i < n; i++) {
        int b = i;
        for (int j = i + 1; j < n; j++) if (l[j].wert > l[b].wert) b = j;
        struct zug t = l[i]; l[i] = l[b]; l[b] = t;
        struct undo u; int s = seite;
        ausfuehren(&l[i], &u);
        int ok = !im_schach(s);
        int w = 0;
        if (ok) { knoten++; w = -quiesz(-beta, -alpha, ply + 1); }
        zuruecknehmen(&l[i], &u);
        if (!ok) continue;
        if (w >= beta) return beta;
        if (w > alpha) alpha = w;
    }
    return alpha;
}

static int suche(int tiefe, int alpha, int beta, int ply) {
    if (tiefe <= 0) return quiesz(alpha, beta, ply);
    struct zug* l = zl[ply]; int n = erzeuge(l, 0), legal = 0;
    for (int i = 0; i < n; i++) {
        int b = i;
        for (int j = i + 1; j < n; j++) if (l[j].wert > l[b].wert) b = j;
        struct zug t = l[i]; l[i] = l[b]; l[b] = t;
        struct undo u; int s = seite;
        ausfuehren(&l[i], &u);
        if (im_schach(s)) { zuruecknehmen(&l[i], &u); continue; }
        legal++; knoten++;
        int w = -suche(tiefe - 1, -beta, -alpha, ply + 1);
        zuruecknehmen(&l[i], &u);
        if (w >= beta) return beta;
        if (w > alpha) alpha = w;
    }
    if (!legal) return im_schach(seite) ? -30000 + ply : 0;
    return alpha;
}

static int bester_zug(struct zug* best) {
    struct zug l[110]; int n = erzeuge(l, 0), bw = -100000, gefunden = 0;
    int tiefe = stufe + 1;
    knoten = 0;
    for (int i = 0; i < n; i++) {
        int b = i;
        for (int j = i + 1; j < n; j++) if (l[j].wert > l[b].wert) b = j;
        struct zug t = l[i]; l[i] = l[b]; l[b] = t;
        struct undo u; int s = seite;
        ausfuehren(&l[i], &u);
        if (im_schach(s)) { zuruecknehmen(&l[i], &u); continue; }
        int w = -suche(tiefe - 1, -100000, 100000, 1);
        w += (int)(sp_zufall() % 5);       /* minimale Abwechslung bei gleichwertigen Zuegen */
        zuruecknehmen(&l[i], &u);
        if (w > bw) { bw = w; *best = l[i]; gefunden = 1; }
    }
    return gefunden;
}

/* ── Spielablauf ───────────────────────────────────────────────────── */
static void ende_pruefen(void) {
    struct zug l[110];
    if (legale(l) == 0) ende = im_schach(seite) ? (seite > 0 ? 2 : 1) : 3;
    else ende = 0;
}

static void ziehen(const struct zug* m) {
    int schlag = brett[m->nach] != 0 || (m->flag & F_EP);
    ausfuehren(m, &hist_u[hist_n]);
    hist_z[hist_n++] = *m;
    letzter_von = m->von; letzter_nach = m->nach;
    ende_pruefen();
    st_spielen(ende == 1 ? ST_GEWONNEN : ende == 2 ? ST_VERLOREN : ende == 3 ? ST_ABLEGEN
               : im_schach(seite) ? ST_REIHE : schlag ? ST_PUNKT : ST_ABLEGEN);
}

static void zug_zurueck(void) {
    int n = (hist_n >= 2) ? 2 : hist_n;
    if (n == 0 || denkt) return;
    for (int i = 0; i < n; i++) { hist_n--; zuruecknehmen(&hist_z[hist_n], &hist_u[hist_n]); }
    if (hist_n > 0) { letzter_von = hist_z[hist_n - 1].von; letzter_nach = hist_z[hist_n - 1].nach; }
    else letzter_von = letzter_nach = -1;
    auswahl = -1; ziele_n = 0; ende_pruefen();
}

/* ── Zeichnen ──────────────────────────────────────────────────────── */
static const char* GLYPHE[7] = { 0,
    "11110" "10001" "10001" "11110" "10001" "10001" "11110",     /* B */
    "01111" "10000" "10000" "01110" "00001" "00001" "11110",     /* S */
    "10000" "10000" "10000" "10000" "10000" "10000" "11111",     /* L */
    "11111" "00100" "00100" "00100" "00100" "00100" "00100",     /* T */
    "11110" "10001" "10001" "10001" "10001" "10001" "11110",     /* D */
    "10001" "10010" "10100" "11000" "10100" "10010" "10001",     /* K */
};

static void glyphe(int x, int y, int t, int skal, uint32_t f) {
    const char* g = GLYPHE[t];
    for (int r = 0; r < 7; r++) {
        int c = 0;
        while (c < 5) {
            if (g[r * 5 + c] == '1') {
                int c2 = c;
                while (c2 < 5 && g[r * 5 + c2] == '1') c2++;
                gfx_fill_rect(win, x + c * skal, y + r * skal, (c2 - c) * skal, skal, f);
                c = c2;
            } else c++;
        }
    }
}

static int feld_x(int sq) { return RAND + (sq & 7) * ZELLE; }
static int feld_y(int sq) { return (sq >> 3) * ZELLE; }

static void taste(int x, int y, int w, const char* t) { wg_fenster_setzen(win); wg_knopf(x, y, (uint32_t)w, 24, t, 0, 1); }

static void zeichnen(void) {
    gfx_fill_rect(win, 0, 0, KLIENT_B, KLIENT_H, COLOR_GREY);
    zeiger_bereich(RAND, RAND, 8 * ZELLE, 8 * ZELLE, ZG_HAND);
    int schach_sq = -1;
    if (!ende && im_schach(seite)) schach_sq = ksq[seite > 0 ? 0 : 1];
    for (int sq = 0; sq < 64; sq++) {
        int x = feld_x(sq), y = feld_y(sq);
        int hell = (((sq >> 3) + (sq & 7)) & 1) == 0;
        uint32_t f = hell ? rgb(240, 217, 181) : rgb(181, 136, 99);
        if (sq == letzter_von || sq == letzter_nach) f = hell ? rgb(205, 210, 106) : rgb(170, 162, 58);
        if (sq == auswahl) f = rgb(246, 246, 105);
        if (sq == schach_sq) f = rgb(230, 90, 90);
        gfx_fill_rect(win, x, y, ZELLE, ZELLE, f);
        int p = brett[sq];
        if (p) {
            int t = betrag(p); uint32_t fl = p > 0 ? rgb(252, 252, 252) : rgb(40, 40, 40);
            gfx_fill_rect(win, x + 5, y + 5, ZELLE - 10, ZELLE - 10, p > 0 ? rgb(30, 30, 30) : rgb(235, 235, 235));
            gfx_fill_rect(win, x + 7, y + 7, ZELLE - 14, ZELLE - 14, fl);
            glyphe(x + (ZELLE - 20) / 2, y + (ZELLE - 28) / 2, t, 4, p > 0 ? rgb(20, 20, 20) : rgb(250, 250, 250));
        }
    }
    for (int i = 0; i < ziele_n; i++) {
        int x = feld_x(ziele[i].nach), y = feld_y(ziele[i].nach);
        if (brett[ziele[i].nach] || (ziele[i].flag & F_EP)) gfx_draw_rect(win, x + 1, y + 1, ZELLE - 2, ZELLE - 2, COLOR_RED);
        else gfx_fill_rect(win, x + ZELLE / 2 - 5, y + ZELLE / 2 - 5, 10, 10, rgb(60, 160, 60));
    }
    for (int i = 0; i < 8; i++) {
        char b[2] = { (char)('a' + i), 0 };
        gfx_draw_text(win, RAND + i * ZELLE + ZELLE / 2 - 4, 8 * ZELLE, b, COLOR_BLACK);
        b[0] = (char)('8' - i);
        gfx_draw_text(win, 4, i * ZELLE + ZELLE / 2 - 8, b, COLOR_BLACK);
    }
    gfx_draw_text(win, PX0, 10, "SCHACH", COLOR_NAVY);
    gfx_draw_text(win, PX0, 34, "Du: Weiss", COLOR_BLACK);
    gfx_draw_text(win, PX0, 52, "PC: Schwarz", COLOR_BLACK);
    const char* st = "Du bist am Zug";
    uint32_t sf = COLOR_BLACK;
    if (denkt) st = "Ich denke...";
    else if (ende == 1) { st = "MATT - gewonnen!"; sf = rgb(0, 128, 0); }
    else if (ende == 2) { st = "MATT - verloren"; sf = COLOR_RED; }
    else if (ende == 3) { st = "PATT - Remis"; }
    else if (schach_sq >= 0) { st = seite > 0 ? "Schach! Dein Zug" : "Schach"; sf = COLOR_RED; }
    gfx_draw_text(win, PX0, 90, st, sf);
    char lv[24] = "Stufe: ";
    sp_zahl(lv + 7, stufe);
    gfx_draw_text(win, PX0, 118, lv, COLOR_BLACK);
    taste(PX0, 160, 140, "Neu        (N)");
    taste(PX0, 192, 140, "Zurueck    (U)");
    taste(PX0, 224, 140, "Stufe      (L)");
    taste(PX0, 256, 140, st_aktiv() ? "Ton an    (F9)" : "Ton aus   (F9)");
    gfx_draw_text(win, PX0, 302, "Rochade, e.p., Matt", COLOR_DARK_GREY);
    gfx_draw_text(win, PX0, 318, "Umwandl. -> Dame", COLOR_DARK_GREY);
}

static void neues_spiel(void) { grundstellung(); }

static void computer_zug(void) {
    denkt = 1; zeichnen();
    struct zug m;
    if (bester_zug(&m)) ziehen(&m);
    denkt = 0;
}

static void klick(int x, int y) {
    if (x >= PX0 && x < PX0 + 140) {
        if (y >= 160 && y < 184) { neues_spiel(); return; }
        if (y >= 192 && y < 216) { zug_zurueck(); return; }
        if (y >= 224 && y < 248) { stufe = stufe % 3 + 1; return; }
        if (y >= 256 && y < 280) { st_umschalten(); return; }
    }
    if (ende || denkt || seite < 0) return;
    int c = (x - RAND) / ZELLE, r = y / ZELLE;
    if (x < RAND || c < 0 || c > 7 || r < 0 || r > 7) { auswahl = -1; ziele_n = 0; return; }
    int sq = r * 8 + c;
    for (int i = 0; i < ziele_n; i++)
        if (ziele[i].nach == sq) {
            struct zug m = ziele[i];
            auswahl = -1; ziele_n = 0;
            ziehen(&m);
            if (!ende) { zeichnen(); computer_zug(); }
            return;
        }
    if (brett[sq] > 0) {
        struct zug alle[110]; int n = legale(alle);
        auswahl = sq; ziele_n = 0;
        for (int i = 0; i < n && ziele_n < 40; i++) if (alle[i].von == sq) ziele[ziele_n++] = alle[i];
    } else { auswahl = -1; ziele_n = 0; }
}

void _start(void) {
    win = win_create("Schach", 100, 30, KLIENT_B + 6, KLIENT_H + 24);
    if (win < 0) sys_exit();
    {   static const struct menue_eintrag M[] = { { "Neu", 'n', 0, MENUE_AKTIV }, { "Zug zurueck", 'u', 0, MENUE_AKTIV }, { "Spielstaerke", 'l', 0, MENUE_AKTIV } };
        win_menue(win, M, 3); }
    sp_seed();
    neues_spiel();
    int dirty = 1, laeuft = 1;
    struct event e;
    while (laeuft) {
        evt_wait(&e);
        if (e.type == EVT_CLOSE) laeuft = 0;
        else if (e.type == EVT_REDRAW) dirty = 1;
        else if (e.type == EVT_CLICK) { klick(e.param1, e.param2); dirty = 1; }
        else if (e.type == EVT_KEY) {
            int c = e.param1; if (c >= 'A' && c <= 'Z') c += 32;
            if (st_taste(c)) { }
            else if (c == 'n') neues_spiel();
            else if (c == 'u') zug_zurueck();
            else if (c == 'l') stufe = stufe % 3 + 1;
            dirty = 1;
        }
        if (dirty) { zeichnen(); dirty = 0; }
    }
    win_destroy(win);
    sys_exit();
}
