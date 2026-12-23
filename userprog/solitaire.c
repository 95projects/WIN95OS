/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
/*
 * solitaire.c — Win95OS Solitaire / Klondike (Phase 7, Schritt 9,
 * letzter Schritt der Phase)
 *
 * Siehe PHASE7_PLAN-1.md Abschnitt 6. Wie Minesweeper ein
 * eigenstaendiges ELF-Userspace-Programm (siehe minesweeper.c fuer
 * die Architekturbegruendung).
 *
 * Zwei weitere kleine Kernel-/w95lib-Erweiterungen waren dafuer noetig
 * (Ruecksprache mit dem Nutzer):
 *   - EVT_MOVE — laufende Mausbewegung, jetzt an Userspace-Fenster
 *     weitergeleitet (vorher: komplett verworfen). Kein Opt-in noetig,
 *     anders als EVT_RKLICK — es gibt kein konkurrierendes
 *     Standardverhalten, das dabei unterdrueckt werden muesste.
 *   - mouse_left_held() — noetig um bei EVT_MOVE zu unterscheiden, ob
 *     gerade gezogen wird oder der Zeiger nur voruebergeht.
 *
 * Karten werden zur Laufzeit gezeichnet, nicht als Bitmaps eingebettet
 * (Plan: 52 Karten a 71x96 Pixel waeren ~1,4 MB im Binary). Die vier
 * Farbsymbole sind KEINE hart codierten Bitmaps, sondern selbst zur
 * Laufzeit aus einem gefuellten Kreis + einem gefuellten Dreieck
 * zusammengesetzt (isqrt() fuer den Kreis, da es keine Fliesskomma-
 * Unterstuetzung gibt — -mno-sse im ganzen Projekt). Bewusst grob,
 * nicht pixelgenau — passt zum Minimalismus, der schon bei den
 * Paint-Werkzeugsymbolen (Kurzbeschriftung statt Icon) etabliert ist.
 *
 * Bewusste Vereinfachungen (ehrlich dokumentiert):
 *   - Kein echtes Datei-Menue, feste Fenstergroesse — siehe
 *     minesweeper.c, dieselben fehlenden Syscalls betreffen hier
 *     genauso.
 *   - Kartenmitte zeigt IMMER nur ein einzelnes grosses Symbol, keine
 *     korrekte Pixel-Anordnung je nach Rang (2 bis 10 haetten im
 *     Original unterschiedliche Symbolmuster) — waere ein State-Table
 *     fuer sich, hier bewusst nicht gebaut.
 *   - Punktevergabe ist eine grobe Annaeherung ans Original
 *     (Windows-Solitaire hat eine recht ausgefeilte Punktetabelle je
 *     Zugtyp, inkl. Vegas-Modus) — hier: feste Werte pro Zugtyp.
 *   - Keine Gewinn-Animation (huepfende Karten) — im Plan selbst
 *     schon als "nettes Extra, nicht noetig" markiert.
 */

#include "w95lib.h"
#include "spielton.h"

/* ─── Layout ─── */
#define CARD_W 71
#define CARD_H 96
#define MARGIN 14
#define GAP 12
#define BTN_Y 6
#define BTN_H 24
#define ROW1_Y (BTN_Y + BTN_H + 14)
#define TABLEAU_Y (ROW1_Y + CARD_H + 24)
#define STAPEL_OFFSET_ZU 6
#define STAPEL_OFFSET_AUF 22
#define STATUS_Y (KLIENT_HOEHE - 24)

#define STOCK_X MARGIN
#define WASTE_X (MARGIN + CARD_W + GAP)
#define FOUND_X0 (WASTE_X + CARD_W + GAP * 3)

#define KLIENT_BREITE (MARGIN * 2 + 7 * CARD_W + 6 * GAP)
#define KLIENT_HOEHE (TABLEAU_Y + 320)

#define TEXT_ZEICHEN_BREITE 8

static int win_id = -1;

/* ─── Karten ─── */
/* farbe: 0=Pik, 1=Herz, 2=Karo, 3=Kreuz. rang: 1=Ass ... 13=Koenig. */
struct karte { int8_t rang; int8_t farbe; };

static int ist_rot(struct karte k) { return k.farbe == 1 || k.farbe == 2; }

#define SPALTEN_MAX_KARTEN 24
struct spalte {
    struct karte karten[SPALTEN_MAX_KARTEN];
    int anzahl;
    int aufgedeckt_ab;   /* Karten davor sind verdeckt */
};

static struct spalte tableau[7];
static int8_t foundation_hoehe[4];   /* 0 = leer, sonst hoechster abgelegter Rang */
static struct karte stock[24];
static int stock_anzahl;
static struct karte waste[24];
static int waste_anzahl;

static int ziehung_modus = 0;   /* 0 = zu eins, 1 = zu dritt */
static int punkte = 0;
static uint64_t start_ticks;
static uint64_t anzeige_sekunden;
static int gewonnen = 0;

/* ─── Zufallszahlen — dieselbe LCG wie in Minesweeper/Plan ─── */
static uint32_t rnd_state;
static void rnd_init(uint32_t seed) { rnd_state = seed | 1; }
static uint32_t rnd_next(void) {
    rnd_state = rnd_state * 1103515245 + 12345;
    return (rnd_state >> 16) & 0x7FFF;
}

/* ─── Ziehen (Drag) ─── */
enum ort { ORT_NICHTS = 0, ORT_STOCK, ORT_WASTE, ORT_FOUNDATION, ORT_TABLEAU };

static int ziehend = 0;
static enum ort zieh_quelle_typ;
static int zieh_quelle_idx;
static int zieh_quelle_pos;    /* bei Tableau: Startindex der gezogenen Gruppe */
static int zieh_anzahl;
static int32_t zieh_x, zieh_y;
static int32_t zieh_offset_x, zieh_offset_y;

/* Fuer Doppelklick — dasselbe Muster wie ueberall sonst im Projekt. */
#define DOPPELKLICK_TICKS 40
static enum ort letzter_klick_typ = ORT_NICHTS;
static int letzter_klick_idx = -1, letzter_klick_pos = -1;
static uint64_t letzter_klick_tick = 0;

/* ─── Ganzzahl-Quadratwurzel (Newton-Verfahren) —
 * keine Fliesskommaunterstuetzung im Projekt (-mno-sse), daher kein
 * sqrt() aus libm verfuegbar. Nur fuer die kleinen Kartensymbole
 * gebraucht (gefuellter Kreis). */
static int isqrt(int n) {
    if (n <= 0) return 0;
    int x = n, y = (x + 1) / 2;
    while (y < x) { x = y; y = (x + n / x) / 2; }
    return x;
}

/* ─── Symbole — zur Laufzeit gezeichnet, siehe Kommentar am
 * Dateianfang. Absichtlich grob, nicht pixelgenau. ─── */

static void kreis_gefuellt(int cx, int cy, int r, uint32_t farbe) {
    for (int dy = -r; dy <= r; dy++) {
        int dx = isqrt(r * r - dy * dy);
        gfx_fill_rect(win_id, cx - dx, cy + dy, dx * 2 + 1, 1, farbe);
    }
}

/* richtung: 1 = Spitze oben (Basis unten wachsend), -1 = Spitze unten */
static void dreieck_gefuellt(int spitze_x, int spitze_y, int basis_breite,
                             int hoehe, int richtung, uint32_t farbe) {
    for (int i = 0; i <= hoehe; i++) {
        int w = basis_breite * i / hoehe;
        int y = (richtung == 1) ? (spitze_y + i) : (spitze_y - i);
        gfx_fill_rect(win_id, spitze_x - w / 2, y, w, 1, farbe);
    }
}

static void karo_zeichnen(int cx, int cy, int gr, uint32_t farbe) {
    for (int r = -gr; r <= gr; r++) {
        int hw = gr - (r < 0 ? -r : r);
        if (hw < 0) hw = 0;
        gfx_fill_rect(win_id, cx - hw, cy + r, hw * 2 + 1, 1, farbe);
    }
}

static void herz_zeichnen(int cx, int cy, int gr, uint32_t farbe) {
    int r = gr * 2 / 5;
    kreis_gefuellt(cx - r, cy - r / 2, r, farbe);
    kreis_gefuellt(cx + r, cy - r / 2, r, farbe);
    dreieck_gefuellt(cx, cy + gr, gr * 2, gr + r, -1, farbe);
}

static void pik_zeichnen(int cx, int cy, int gr, uint32_t farbe) {
    int r = gr * 2 / 5;
    kreis_gefuellt(cx - r, cy + r / 2, r, farbe);
    kreis_gefuellt(cx + r, cy + r / 2, r, farbe);
    dreieck_gefuellt(cx, cy - gr, gr * 2, gr + r, 1, farbe);
    gfx_fill_rect(win_id, cx - 1, cy + gr - r, 3, r + 2, farbe);
}

static void kreuz_zeichnen(int cx, int cy, int gr, uint32_t farbe) {
    int r = gr * 2 / 5;
    kreis_gefuellt(cx, cy - r, r, farbe);
    kreis_gefuellt(cx - r, cy + r / 2, r, farbe);
    kreis_gefuellt(cx + r, cy + r / 2, r, farbe);
    gfx_fill_rect(win_id, cx - 1, cy + r / 2, 3, gr - r, farbe);
}

static void symbol_zeichnen(int farbe_idx, int cx, int cy, int gr, uint32_t farbe) {
    switch (farbe_idx) {
        case 0: pik_zeichnen(cx, cy, gr, farbe); break;
        case 1: herz_zeichnen(cx, cy, gr, farbe); break;
        case 2: karo_zeichnen(cx, cy, gr, farbe); break;
        case 3: kreuz_zeichnen(cx, cy, gr, farbe); break;
    }
}

/* ─── Deck / Spielaufbau ─── */

static void deck_mischen_und_austeilen(void) {
    struct karte deck[52];
    int n = 0;
    for (int f = 0; f < 4; f++) {
        for (int r = 1; r <= 13; r++) {
            deck[n].farbe = (int8_t)f;
            deck[n].rang = (int8_t)r;
            n++;
        }
    }
    /* Fisher-Yates */
    for (int i = 51; i > 0; i--) {
        int j = (int)(rnd_next() % (uint32_t)(i + 1));
        struct karte tmp = deck[i]; deck[i] = deck[j]; deck[j] = tmp;
    }

    int pos = 0;
    for (int c = 0; c < 7; c++) {
        tableau[c].anzahl = c + 1;
        tableau[c].aufgedeckt_ab = c;   /* nur die letzte Karte aufgedeckt */
        for (int i = 0; i <= c; i++) {
            tableau[c].karten[i] = deck[pos++];
        }
    }
    stock_anzahl = 0;
    while (pos < 52) stock[stock_anzahl++] = deck[pos++];
    waste_anzahl = 0;

    for (int f = 0; f < 4; f++) foundation_hoehe[f] = 0;
}

static void neu(void) {
    rnd_init((uint32_t)sys_get_ticks());
    deck_mischen_und_austeilen();
    punkte = 0;
    gewonnen = 0;
    ziehend = 0;
    letzter_klick_typ = ORT_NICHTS;
    start_ticks = sys_get_ticks();
    anzeige_sekunden = 0;
}

/* ─── Positionen / Trefferpruefung ─── */

static int tableau_karten_y(int spalte, int pos) {
    struct spalte* s = &tableau[spalte];
    int y = TABLEAU_Y;
    for (int i = 0; i < pos; i++) {
        y += (i < s->aufgedeckt_ab) ? STAPEL_OFFSET_ZU : STAPEL_OFFSET_AUF;
    }
    return y;
}

static int tableau_klick_position(int spalte, int my) {
    struct spalte* s = &tableau[spalte];
    if (s->anzahl == 0) return -1;
    for (int p = s->anzahl - 1; p >= 0; p--) {
        if (my >= tableau_karten_y(spalte, p)) return p;
    }
    return -1;
}

static int ort_bestimmen(int mx, int my, enum ort* typ, int* idx, int* pos) {
    *typ = ORT_NICHTS; *idx = -1; *pos = -1;

    if (my >= ROW1_Y && my < ROW1_Y + CARD_H) {
        if (mx >= STOCK_X && mx < STOCK_X + CARD_W) { *typ = ORT_STOCK; return 1; }
        if (mx >= WASTE_X && mx < WASTE_X + CARD_W) { *typ = ORT_WASTE; return 1; }
        for (int f = 0; f < 4; f++) {
            int fx = FOUND_X0 + f * (CARD_W + GAP);
            if (mx >= fx && mx < fx + CARD_W) { *typ = ORT_FOUNDATION; *idx = f; return 1; }
        }
        return 0;
    }

    if (my >= TABLEAU_Y) {
        for (int c = 0; c < 7; c++) {
            int cx = MARGIN + c * (CARD_W + GAP);
            if (mx >= cx && mx < cx + CARD_W) {
                *typ = ORT_TABLEAU; *idx = c;
                *pos = tableau_klick_position(c, my);
                return 1;
            }
        }
    }
    return 0;
}

/* ─── Spielregeln ─── */

static int tableau_gueltige_folge_ab(int spalte, int pos) {
    struct spalte* s = &tableau[spalte];
    if (pos < 0 || pos < s->aufgedeckt_ab) return 0;
    for (int i = pos; i < s->anzahl - 1; i++) {
        struct karte a = s->karten[i], b = s->karten[i + 1];
        if (ist_rot(a) == ist_rot(b)) return 0;
        if (a.rang != b.rang + 1) return 0;
    }
    return 1;
}

static int karte_passt_auf_tableau(struct karte k, int ziel) {
    struct spalte* s = &tableau[ziel];
    if (s->anzahl == 0) return k.rang == 13;
    struct karte oben = s->karten[s->anzahl - 1];
    return (ist_rot(k) != ist_rot(oben)) && (k.rang == oben.rang - 1);
}

static int karte_passt_auf_foundation(struct karte k, int f) {
    if (k.farbe != f) return 0;
    return k.rang == foundation_hoehe[f] + 1;
}

static void tableau_aufdecken_pruefen(int spalte) {
    struct spalte* s = &tableau[spalte];
    if (s->anzahl > 0 && s->aufgedeckt_ab > s->anzahl - 1) {
        s->aufgedeckt_ab = s->anzahl - 1;
    }
}

/* 1 = gerade gewonnen (dann spielt die Siegesmelodie statt des Ablegeklangs) */
static int sieg_pruefen(void) {
    if (!gewonnen && foundation_hoehe[0] == 13 && foundation_hoehe[1] == 13 &&
        foundation_hoehe[2] == 13 && foundation_hoehe[3] == 13) {
        gewonnen = 1;
        st_spielen(ST_GEWONNEN);
        return 1;
    }
    return 0;
}

static void stock_ziehen(void) {
    if (stock_anzahl == 0) {
        if (waste_anzahl == 0) return;
        for (int i = waste_anzahl - 1; i >= 0; i--) {
            stock[stock_anzahl++] = waste[i];
        }
        waste_anzahl = 0;
        st_spielen(ST_MISCHEN);
        return;
    }
    st_spielen(ST_KLICK);
    int n = (ziehung_modus == 0) ? 1 : 3;
    for (int i = 0; i < n && stock_anzahl > 0; i++) {
        stock_anzahl--;
        waste[waste_anzahl++] = stock[stock_anzahl];
    }
}

/* Eine Karte (Waste oder oberste Tableau-Karte) automatisch auf eine
 * passende Foundation legen — Doppelklick, Plan Abschnitt 6. */
static void auto_ablegen(enum ort typ, int idx, int pos) {
    struct karte k;

    if (typ == ORT_WASTE) {
        if (waste_anzahl == 0) return;
        k = waste[waste_anzahl - 1];
    } else if (typ == ORT_TABLEAU) {
        struct spalte* s = &tableau[idx];
        if (pos != s->anzahl - 1) return;   /* nur die oberste Karte */
        k = s->karten[pos];
    } else {
        return;
    }

    for (int f = 0; f < 4; f++) {
        if (!karte_passt_auf_foundation(k, f)) continue;

        if (typ == ORT_WASTE) {
            waste_anzahl--;
        } else {
            tableau[idx].anzahl--;
            tableau_aufdecken_pruefen(idx);
        }
        foundation_hoehe[f]++;
        punkte += 10;
        if (!sieg_pruefen()) st_spielen(ST_PUNKT);
        return;
    }
}

/* ─── Ziehen starten/beenden ─── */

static void ziehen_beginnen(enum ort typ, int idx, int pos, int mx, int my) {
    int qx = 0, qy = 0;

    if (typ == ORT_WASTE) {
        if (waste_anzahl == 0) return;
        zieh_anzahl = 1;
        qx = WASTE_X; qy = ROW1_Y;
    } else if (typ == ORT_FOUNDATION) {
        if (foundation_hoehe[idx] == 0) return;
        zieh_anzahl = 1;
        qx = FOUND_X0 + idx * (CARD_W + GAP); qy = ROW1_Y;
    } else if (typ == ORT_TABLEAU) {
        if (!tableau_gueltige_folge_ab(idx, pos)) return;
        zieh_anzahl = tableau[idx].anzahl - pos;
        qx = MARGIN + idx * (CARD_W + GAP);
        qy = tableau_karten_y(idx, pos);
    } else {
        return;
    }

    ziehend = 1;
    zieh_quelle_typ = typ;
    zieh_quelle_idx = idx;
    zieh_quelle_pos = pos;
    zieh_offset_x = mx - qx;
    zieh_offset_y = my - qy;
    zieh_x = qx;
    zieh_y = qy;
}

static struct karte ziehen_erste_karte(void) {
    if (zieh_quelle_typ == ORT_WASTE) return waste[waste_anzahl - 1];
    if (zieh_quelle_typ == ORT_FOUNDATION) {
        struct karte k; k.farbe = (int8_t)zieh_quelle_idx;
        k.rang = foundation_hoehe[zieh_quelle_idx]; return k;
    }
    return tableau[zieh_quelle_idx].karten[zieh_quelle_pos];
}

static void ziehen_abbrechen(void) {
    ziehend = 0;
}

static void ziehen_ablegen(int mx, int my) {
    enum ort ziel_typ; int ziel_idx, ziel_pos;
    if (!ort_bestimmen(mx, my, &ziel_typ, &ziel_idx, &ziel_pos)) {
        ziehen_abbrechen();
        return;
    }

    struct karte erste = ziehen_erste_karte();
    int erfolgreich = 0;

    if (ziel_typ == ORT_FOUNDATION && zieh_anzahl == 1 &&
        karte_passt_auf_foundation(erste, ziel_idx)) {
        foundation_hoehe[ziel_idx]++;
        erfolgreich = 1;
        punkte += 10;
    } else if (ziel_typ == ORT_TABLEAU && ziel_idx != zieh_quelle_idx &&
              karte_passt_auf_tableau(erste, ziel_idx)) {
        struct spalte* zs = &tableau[ziel_idx];
        if (zieh_quelle_typ == ORT_TABLEAU) {
            struct spalte* qs = &tableau[zieh_quelle_idx];
            for (int i = 0; i < zieh_anzahl; i++) {
                zs->karten[zs->anzahl++] = qs->karten[zieh_quelle_pos + i];
            }
        } else if (zieh_quelle_typ == ORT_WASTE) {
            zs->karten[zs->anzahl++] = erste;
        } else {
            zs->karten[zs->anzahl++] = erste;
        }
        erfolgreich = 1;
        punkte += (zieh_quelle_typ == ORT_WASTE) ? 5 : 3;
    }

    if (erfolgreich) {
        if (zieh_quelle_typ == ORT_WASTE) {
            waste_anzahl--;
        } else if (zieh_quelle_typ == ORT_FOUNDATION) {
            foundation_hoehe[zieh_quelle_idx]--;
        } else {
            tableau[zieh_quelle_idx].anzahl -= zieh_anzahl;
            tableau_aufdecken_pruefen(zieh_quelle_idx);
        }
        if (!sieg_pruefen()) st_spielen(ziel_typ == ORT_FOUNDATION ? ST_PUNKT : ST_ABLEGEN);
    }

    ziehend = 0;
}

/* ─── Zeichnen ─── */

static void rang_text(char* buf, int rang) {
    if (rang == 1) { buf[0] = 'A'; buf[1] = 0; }
    else if (rang == 10) { buf[0] = '1'; buf[1] = '0'; buf[2] = 0; }
    else if (rang == 11) { buf[0] = 'B'; buf[1] = 0; }   /* Bube */
    else if (rang == 12) { buf[0] = 'D'; buf[1] = 0; }   /* Dame */
    else if (rang == 13) { buf[0] = 'K'; buf[1] = 0; }   /* Koenig */
    else { buf[0] = (char)('0' + rang); buf[1] = 0; }
}

static void karte_zeichnen(int x, int y, struct karte k, int aufgedeckt) {
    gfx_fill_rect(win_id, x, y, CARD_W, CARD_H, COLOR_WHITE);
    gfx_draw_rect(win_id, x, y, CARD_W, CARD_H, COLOR_BLACK);

    if (!aufgedeckt) {
        gfx_fill_rect(win_id, x + 3, y + 3, CARD_W - 6, CARD_H - 6, rgb(0, 0, 150));
        for (int i = 1; i < 6; i++) {
            gfx_draw_line(win_id, x + 3, y + 3 + i * 15,
                         x + CARD_W - 3, y + 3 + i * 15, rgb(30, 30, 190));
        }
        return;
    }

    uint32_t farbe = ist_rot(k) ? rgb(200, 0, 0) : COLOR_BLACK;
    char t[3];
    rang_text(t, k.rang);

    gfx_draw_text(win_id, x + 4, y + 3, t, farbe);
    symbol_zeichnen(k.farbe, x + 10, y + 26, 6, farbe);

    symbol_zeichnen(k.farbe, x + CARD_W / 2, y + CARD_H / 2, 14, farbe);

    int tb = (int)w95_strlen(t) * TEXT_ZEICHEN_BREITE;
    gfx_draw_text(win_id, x + CARD_W - 4 - tb, y + CARD_H - 19, t, farbe);
    symbol_zeichnen(k.farbe, x + CARD_W - 10, y + CARD_H - 26, 6, farbe);
}

static void leerplatz_zeichnen(int x, int y, const char* hinweis) {
    gfx_draw_rect(win_id, x, y, CARD_W, CARD_H, COLOR_DARK_GREY);
    if (hinweis) {
        gfx_draw_text(win_id, x + 6, y + CARD_H / 2 - 8, hinweis, COLOR_DARK_GREY);
    }
}

static const char* KNOPF_NEU = "Neu";
static const char* KNOPF_Z1 = "Ziehung 1";
static const char* KNOPF_Z3 = "Ziehung 3";
#define BTN_NEU_X 10
#define BTN_NEU_W 50
#define BTN_Z1_X 68
#define BTN_Z1_W 80
#define BTN_Z3_X 156
#define BTN_Z3_W 80
#define BTN_TON_X 244
#define BTN_TON_W 80

static void knopf_zeichnen(int x, int w, const char* text, int aktiv) {
    gfx_fill_rect(win_id, x, BTN_Y, w, BTN_H, aktiv ? rgb(200, 200, 255) : COLOR_GREY);
    gfx_draw_bevel(win_id, x, BTN_Y, w, BTN_H, 1);
    int tb = (int)w95_strlen(text) * TEXT_ZEICHEN_BREITE;
    int tx = x + (w - tb) / 2;
    if (tx < x + 2) tx = x + 2;
    gfx_draw_text(win_id, tx, BTN_Y + (BTN_H - 16) / 2, text, COLOR_BLACK);
}

static void knopfreihe_zeichnen(void) {
    knopf_zeichnen(BTN_NEU_X, BTN_NEU_W, KNOPF_NEU, 0);
    knopf_zeichnen(BTN_Z1_X, BTN_Z1_W, KNOPF_Z1, ziehung_modus == 0);
    knopf_zeichnen(BTN_Z3_X, BTN_Z3_W, KNOPF_Z3, ziehung_modus == 1);
    knopf_zeichnen(BTN_TON_X, BTN_TON_W, ST_KNOPF_TEXT, st_aktiv());
}

static void zahl_text(char* buf, uint32_t wert, int stellen) {
    for (int i = stellen - 1; i >= 0; i--) {
        buf[i] = (char)('0' + (wert % 10));
        wert /= 10;
    }
    buf[stellen] = 0;
}

static void status_zeichnen(void) {
    char text[48];
    int pos = 0;
    const char* p1 = "Punkte: ";
    int i = 0; while (p1[i]) text[pos++] = p1[i++];

    char pz[8];
    uint32_t pw = (punkte < 0) ? 0 : (uint32_t)punkte;
    if (pw > 9999) pw = 9999;
    zahl_text(pz, pw, 4);
    i = 0; while (pz[i]) text[pos++] = pz[i++];

    const char* p2 = "   Zeit: ";
    i = 0; while (p2[i]) text[pos++] = p2[i++];

    uint32_t min = (uint32_t)(anzeige_sekunden / 60);
    uint32_t sek = (uint32_t)(anzeige_sekunden % 60);
    if (min > 99) min = 99;
    char mz[4], sz[4];
    zahl_text(mz, min, 2);
    zahl_text(sz, sek, 2);
    i = 0; while (mz[i]) text[pos++] = mz[i++];
    text[pos++] = ':';
    i = 0; while (sz[i]) text[pos++] = sz[i++];

    text[pos] = 0;
    gfx_draw_text(win_id, MARGIN, STATUS_Y, text, COLOR_BLACK);

    if (gewonnen) {
        gfx_draw_text(win_id, KLIENT_BREITE - 140, STATUS_Y, "GEWONNEN!", rgb(0, 128, 0));
    }
}

static void spielfeld_zeichnen(void) {
    /* Stock */
    if (stock_anzahl > 0) {
        karte_zeichnen(STOCK_X, ROW1_Y, stock[0], 0);
    } else {
        leerplatz_zeichnen(STOCK_X, ROW1_Y, "");
    }

    /* Waste — nur die oberste Karte ist sichtbar/spielbar, wird aber
     * ggf. gerade gezogen. */
    if (waste_anzahl > 0 &&
        !(ziehend && zieh_quelle_typ == ORT_WASTE)) {
        karte_zeichnen(WASTE_X, ROW1_Y, waste[waste_anzahl - 1], 1);
    } else if (waste_anzahl == 0) {
        leerplatz_zeichnen(WASTE_X, ROW1_Y, 0);
    }

    /* Foundations */
    for (int f = 0; f < 4; f++) {
        int fx = FOUND_X0 + f * (CARD_W + GAP);
        if (foundation_hoehe[f] > 0 &&
            !(ziehend && zieh_quelle_typ == ORT_FOUNDATION && zieh_quelle_idx == f)) {
            struct karte k; k.farbe = (int8_t)f; k.rang = foundation_hoehe[f];
            karte_zeichnen(fx, ROW1_Y, k, 1);
        } else {
            leerplatz_zeichnen(fx, ROW1_Y, 0);
        }
    }

    /* Tableau */
    for (int c = 0; c < 7; c++) {
        int cx = MARGIN + c * (CARD_W + GAP);
        struct spalte* s = &tableau[c];

        if (s->anzahl == 0) {
            leerplatz_zeichnen(cx, TABLEAU_Y, "K");
            continue;
        }

        int bis = s->anzahl;
        if (ziehend && zieh_quelle_typ == ORT_TABLEAU && zieh_quelle_idx == c) {
            bis = zieh_quelle_pos;   /* gezogene Karten hier nicht zeichnen */
        }
        for (int p = 0; p < bis; p++) {
            int cy = tableau_karten_y(c, p);
            karte_zeichnen(cx, cy, s->karten[p], p >= s->aufgedeckt_ab);
        }
    }

    /* Gezogene Karte(n) obenauf, an der aktuellen Zeigerposition */
    if (ziehend) {
        struct karte erste = ziehen_erste_karte();
        if (zieh_quelle_typ == ORT_TABLEAU) {
            struct spalte* s = &tableau[zieh_quelle_idx];
            for (int i = 0; i < zieh_anzahl; i++) {
                int off = 0;
                for (int j = 0; j < i; j++) off += STAPEL_OFFSET_AUF;
                karte_zeichnen(zieh_x, zieh_y + off, s->karten[zieh_quelle_pos + i], 1);
            }
        } else {
            karte_zeichnen(zieh_x, zieh_y, erste, 1);
        }
    }
}

static void neu_zeichnen(void) {
    gfx_fill_rect(win_id, 0, 0, KLIENT_BREITE, KLIENT_HOEHE, rgb(0, 100, 0));
    zeiger_bereich(0, 0, KLIENT_BREITE, STATUS_Y, ZG_HAND);   /* Karten */
    knopfreihe_zeichnen();
    spielfeld_zeichnen();
    status_zeichnen();
}

/* ─── Ereignisse ─── */

static int knopf_getroffen(int mx, int my, int x, int w) {
    return mx >= x && mx < x + w && my >= BTN_Y && my < BTN_Y + BTN_H;
}

static void klick_verarbeiten(int mx, int my) {
    if (my < BTN_Y + BTN_H + 4) {
        if (knopf_getroffen(mx, my, BTN_NEU_X, BTN_NEU_W)) { neu(); st_spielen(ST_MISCHEN); return; }
        if (knopf_getroffen(mx, my, BTN_TON_X, BTN_TON_W)) { st_umschalten(); return; }
        if (knopf_getroffen(mx, my, BTN_Z1_X, BTN_Z1_W)) { ziehung_modus = 0; return; }
        if (knopf_getroffen(mx, my, BTN_Z3_X, BTN_Z3_W)) { ziehung_modus = 1; return; }
        return;
    }

    if (gewonnen) return;

    enum ort typ; int idx, pos;
    if (!ort_bestimmen(mx, my, &typ, &idx, &pos)) return;

    if (typ == ORT_STOCK) {
        stock_ziehen();
        return;
    }

    uint64_t jetzt = sys_get_ticks();
    int doppelklick = (typ == letzter_klick_typ && idx == letzter_klick_idx &&
                       pos == letzter_klick_pos &&
                       (jetzt - letzter_klick_tick) < DOPPELKLICK_TICKS);
    letzter_klick_typ = typ; letzter_klick_idx = idx; letzter_klick_pos = pos;
    letzter_klick_tick = jetzt;

    if (doppelklick && (typ == ORT_WASTE || typ == ORT_TABLEAU)) {
        auto_ablegen(typ, idx, pos);
        return;
    }

    ziehen_beginnen(typ, idx, pos, mx, my);
}

void _start(void) {
    win_id = win_create("Solitaire", 100, 40, KLIENT_BREITE + 6, KLIENT_HOEHE + 24);
    if (win_id < 0) {
        sys_exit();
        return;
    }

    neu();
    neu_zeichnen();

    struct event evt;
    int laeuft = 1;

    while (laeuft) {
        evt_wait(&evt);

        switch (evt.type) {
            case EVT_CLOSE:
                laeuft = 0;
                break;

            case EVT_CLICK:
                klick_verarbeiten(evt.param1, evt.param2);
                if (!gewonnen) anzeige_sekunden = (sys_get_ticks() - start_ticks) / 100;
                neu_zeichnen();
                break;

            case EVT_MOVE:
                if (ziehend) {
                    zieh_x = evt.param1 - zieh_offset_x;
                    zieh_y = evt.param2 - zieh_offset_y;
                    if (!mouse_left_held()) {
                        ziehen_ablegen(evt.param1, evt.param2);
                    }
                    neu_zeichnen();
                }
                break;

            case EVT_KEY:
                if (st_taste(evt.param1)) neu_zeichnen();
                break;

            case EVT_REDRAW:
                if (!gewonnen) anzeige_sekunden = (sys_get_ticks() - start_ticks) / 100;
                neu_zeichnen();
                break;

            default:
                break;
        }
    }

    win_destroy(win_id);
    sys_exit();
}
