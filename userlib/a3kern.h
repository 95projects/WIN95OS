/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2027 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
/*
 * a3kern.h — Spielkern fuer "Ameisen 3D": unterirdisches Nest graben, Kammern anlegen, Nachwuchs
 * ziehen, das Nest verteidigen. Regeln, Karten und
 * Figuren sind eigene. Ohne Systemaufrufe (am PC pruefbar: tools/a3_test.c).
 *
 *   - Arbeiterinnen graben markierte Erde ab und holen Nahrung in die Vorratskammern / zur Koenigin.
 *   - Brutkammern erhoehen die Zahl der Ameisen, Vorratskammern den Platz fuer Nahrung.
 *   - Soldatinnen und Majore verteidigen; Kaefer und Spinnen leben in Hoehlen, Ueberfaelle kommen
 *     von der Oberflaeche. Faellt die Koenigin, ist die Kolonie verloren.
 * Positionen in Kacheln (1.0 = eine Kachel), A3_HZ Schritte je Sekunde.
 */
#ifndef A3KERN_H
#define A3KERN_H
#include <stdint.h>

#define A3_B       32
#define A3_H       32
#define A3_N       (A3_B * A3_H)
#define A3_OBEN    6                   /* Zeilen 0..5 sind die Oberflaeche */
#define A3_MAXE    150
#define A3_HZ      20
#define A3_FELDER  24
#define A3_SCHLANGE 6
#define A3_GRABZEIT 50                 /* Arbeitsschritte je Erdfeld */

enum { A3_FELS, A3_ERDE, A3_GANG, A3_GRAS, A3_STEIN };
enum { A3_KEINE, A3_THRON, A3_BRUT, A3_LAGER, A3_FEINDBAU };
enum { A3_ARB, A3_SOLD, A3_MAJOR, A3_KAEFER, A3_SPINNE, A3_GROSSE, A3_ARTEN };
enum { A3_WIR, A3_ROT, A3_WILD };
enum { A3Z_RUHE, A3Z_GEHEN, A3Z_GRABEN, A3Z_HOLEN, A3Z_BRINGEN, A3Z_JAGEN };
enum { A3_OK, A3F_NAHRUNG, A3F_PLATZ, A3F_SCHLANGE, A3F_STUFE, A3F_ORT, A3F_AUS };

typedef struct { int hp, schaden, takt, kost, brutzeit; float tempo, sicht; int beute; } a3_art_t;
static const a3_art_t A3_ART[A3_ARTEN] = {
    /* Arbeiterin */ {  36,  2, 20, 10,  80, 0.110f, 0.0f,   6 },
    /* Soldatin   */ {  80,  8, 14, 25, 140, 0.120f, 5.0f,  12 },
    /* Major      */ { 240, 20, 18, 70, 260, 0.085f, 5.0f,  30 },
    /* Kaefer     */ { 180,  9, 22,  0,   0, 0.050f, 3.5f,  45 },
    /* Spinne     */ { 260, 14, 16,  0,   0, 0.120f, 4.5f,  70 },
    /* Grosse     */ {1500, 30, 20,  0,   0, 0.065f, 4.5f, 250 },
};
static const char* const A3_NAME[A3_ARTEN] = { "Arbeiterin", "Soldatin", "Major", "Kaefer", "Spinne", "Grosse Spinne" };

typedef struct {
    uint8_t lebt, seite, art, z, gewaehlt, befehl;   /* befehl: 1 = Spieler hat ein Ziel gegeben */
    int16_t hp, ruhezeit;
    int16_t ziel, heim;                              /* Kachel-Nummern */
    int16_t last;                                    /* getragene Nahrung */
    int16_t arbeit;                                  /* Kachel, die gegraben bzw. abgeholt wird */
    float x, y, rx, ry;                              /* Ort, Blickrichtung */
    uint32_t uid, feind;                             /* feind: uid der gejagten Ameise */
} a3_e;

typedef struct { int16_t ziel; uint32_t stand, zeit; uint16_t d[A3_N]; } a3_feld_t;

typedef struct {
    uint8_t art[A3_N], kammer[A3_N], gesehen[A3_N], marke[A3_N], arbeit[A3_N];
    int16_t nahrung_ort[A3_N];          /* liegende Nahrung bzw. Ader in der Erde */
    a3_e e[A3_MAXE];
    int nahrung, gesammelt, kills;
    int q[A3_SCHLANGE], q_n, q_t;
    int thron, koenigin_hp;             /* Kachel links oben des Throns (2x2) */
    int rot_bau, rot_hp, rot_t;         /* Feindbau (0 = keiner) */
    int mission, ende, tick;            /* ende: 0 laeuft, 1 gewonnen, 2 verloren */
    int welle, welle_t;
    uint32_t rng, uid, stand, feldzeit;
    a3_feld_t felder[A3_FELDER];
    char meldung[96]; int meldung_t;
} a3_welt;

static inline float a3_wurzel(float x) { return x <= 0 ? 0.0f : __builtin_sqrtf(x); }
static uint32_t a3_rnd(a3_welt* W) { W->rng ^= W->rng << 13; W->rng ^= W->rng >> 17; W->rng ^= W->rng << 5; return W->rng; }
static int a3_zuf(a3_welt* W, int n) { return n <= 1 ? 0 : (int)(a3_rnd(W) % (uint32_t)n); }
static void a3_melden(a3_welt* W, const char* s) {
    int i = 0; while (s[i] && i < (int)sizeof W->meldung - 1) { W->meldung[i] = s[i]; i++; }
    W->meldung[i] = 0; W->meldung_t = 8 * A3_HZ;
}
static inline int a3_drin(int x, int y) { return x >= 0 && y >= 0 && x < A3_B && y < A3_H; }
static inline int a3_frei_art(int a) { return a == A3_GANG || a == A3_GRAS; }
static inline int a3_frei(const a3_welt* W, int k) { return a3_frei_art(W->art[k]); }
static inline int a3_kachel(const a3_e* e) { return (int)e->y * A3_B + (int)e->x; }

/* ───────── Wege: Breitensuche vom Ziel aus, je Ziel gemerkt ───────── */
static const uint16_t* a3_weg(a3_welt* W, int ziel) {
    int alt = 0;
    for (int i = 0; i < A3_FELDER; i++) {
        a3_feld_t* f = &W->felder[i];
        if (f->ziel == ziel && f->stand == W->stand) { f->zeit = ++W->feldzeit; return f->d; }
        if (f->zeit < W->felder[alt].zeit) alt = i;
    }
    a3_feld_t* f = &W->felder[alt];
    f->ziel = (int16_t)ziel; f->stand = W->stand; f->zeit = ++W->feldzeit;
    for (int i = 0; i < A3_N; i++) f->d[i] = 0xFFFF;
    static int16_t reihe[A3_N];
    int kopf = 0, ende = 0;
    f->d[ziel] = 0; reihe[ende++] = (int16_t)ziel;      /* das Ziel darf auch Erde sein (graben) */
    while (kopf < ende) {
        int c = reihe[kopf++], cx = c % A3_B, cy = c / A3_B;
        for (int k = 0; k < 4; k++) {
            int nx = cx + (k == 0) - (k == 1), ny = cy + (k == 2) - (k == 3), n = ny * A3_B + nx;
            if (!a3_drin(nx, ny) || f->d[n] != 0xFFFF || !a3_frei(W, n)) continue;
            f->d[n] = (uint16_t)(f->d[c] + 1); reihe[ende++] = (int16_t)n;
        }
    }
    return f->d;
}

/* einen Schritt zur Zielkachel; 1 = dort, 0 = unterwegs, -1 = kein Weg */
static int a3_gehen(a3_welt* W, a3_e* e, int ziel) {
    int hier = a3_kachel(e);
    float tempo = A3_ART[e->art].tempo;
    float px, py;
    if (hier == ziel) { px = ziel % A3_B + 0.5f; py = ziel / A3_B + 0.5f; }
    else {
        const uint16_t* d = a3_weg(W, ziel);
        int cx = hier % A3_B, cy = hier / A3_B, best = -1, bd = d[hier];
        for (int k = 0; k < 4; k++) {
            int nx = cx + (k == 0) - (k == 1), ny = cy + (k == 2) - (k == 3), n = ny * A3_B + nx;
            if (!a3_drin(nx, ny) || d[n] >= bd || (!a3_frei(W, n) && n != ziel)) continue;
            best = n; bd = d[n];
        }
        if (best < 0) return -1;
        px = best % A3_B + 0.5f; py = best / A3_B + 0.5f;
        px += ((int)(e->uid % 5) - 2) * 0.07f; py += ((int)(e->uid / 5 % 5) - 2) * 0.07f;   /* nicht alle auf einem Punkt */
    }
    float dx = px - e->x, dy = py - e->y, l = a3_wurzel(dx * dx + dy * dy);
    if (l <= tempo) { e->x = px; e->y = py; return hier == ziel; }
    e->rx = dx / l; e->ry = dy / l;
    e->x += e->rx * tempo; e->y += e->ry * tempo;
    return 0;
}

/* ───────── Einheiten ───────── */
static a3_e* a3_neu(a3_welt* W, int seite, int art, int k) {
    for (int i = 0; i < A3_MAXE; i++) {
        a3_e* e = &W->e[i];
        if (e->lebt) continue;
        uint8_t* p = (uint8_t*)e; for (unsigned j = 0; j < sizeof *e; j++) p[j] = 0;
        e->lebt = 1; e->seite = (uint8_t)seite; e->art = (uint8_t)art;
        e->hp = (int16_t)A3_ART[art].hp; e->x = k % A3_B + 0.5f; e->y = k / A3_B + 0.5f;
        e->ry = 1; e->uid = ++W->uid; e->heim = e->ziel = (int16_t)k; e->arbeit = -1;
        return e;
    }
    return 0;
}
static a3_e* a3_suche(a3_welt* W, uint32_t uid) {
    if (uid) for (int i = 0; i < A3_MAXE; i++) if (W->e[i].lebt && W->e[i].uid == uid) return &W->e[i];
    return 0;
}
static int a3_zahl(const a3_welt* W, int seite, int art) {
    int n = 0; for (int i = 0; i < A3_MAXE; i++) if (W->e[i].lebt && W->e[i].seite == seite && (art < 0 || W->e[i].art == art)) n++;
    return n;
}
static int a3_kammern(const a3_welt* W, int typ) {
    int n = 0; for (int i = 0; i < A3_N; i++) if (W->kammer[i] == typ) n++;
    return n / 4;
}
static int a3_platz(const a3_welt* W) { return 10 + 6 * a3_kammern(W, A3_BRUT); }
static int a3_lagerraum(const a3_welt* W) { return 150 + 150 * a3_kammern(W, A3_LAGER); }

/* ───────── Befehle des Spielers ───────── */
static int a3_brut(a3_welt* W, int art) {
    if (W->ende) return A3F_AUS;
    if (W->q_n >= A3_SCHLANGE) return A3F_SCHLANGE;
    if (art == A3_MAJOR && a3_kammern(W, A3_BRUT) < 2) return A3F_STUFE;
    if (a3_zahl(W, A3_WIR, -1) + W->q_n >= a3_platz(W)) return A3F_PLATZ;
    if (W->nahrung < A3_ART[art].kost) return A3F_NAHRUNG;
    W->nahrung -= A3_ART[art].kost;
    if (!W->q_n) W->q_t = 0;
    W->q[W->q_n++] = art;
    return A3_OK;
}
static int a3_kammer_kost(int typ) { return typ == A3_BRUT ? 50 : 40; }
/* Kammer (2x2, links oben = k) anlegen */
static int a3_kammer_bauen(a3_welt* W, int k, int typ) {
    int x = k % A3_B, y = k / A3_B;
    if (W->ende) return A3F_AUS;
    if (!a3_drin(x, y) || !a3_drin(x + 1, y + 1)) return A3F_ORT;
    int f[4] = { k, k + 1, k + A3_B, k + A3_B + 1 };
    for (int i = 0; i < 4; i++) if (W->art[f[i]] != A3_GANG || W->kammer[f[i]] || !W->gesehen[f[i]]) return A3F_ORT;
    if (W->nahrung < a3_kammer_kost(typ)) return A3F_NAHRUNG;
    W->nahrung -= a3_kammer_kost(typ);
    for (int i = 0; i < 4; i++) W->kammer[f[i]] = (uint8_t)typ;
    return A3_OK;
}
/* Erde zum Graben markieren oder die Marke wegnehmen */
static void a3_markieren(a3_welt* W, int k, int an) {
    if (W->art[k] == A3_ERDE || (!W->gesehen[k] && W->art[k] != A3_FELS)) W->marke[k] = (uint8_t)an;
    else if (!an) W->marke[k] = 0;
}
/* gewaehlte Ameisen nach k schicken; liefert ihre Zahl */
static int a3_schicken(a3_welt* W, int k) {
    int n = 0;
    if (!a3_frei(W, k)) return 0;
    for (int i = 0; i < A3_MAXE; i++) {
        a3_e* e = &W->e[i];
        if (!e->lebt || e->seite != A3_WIR || !e->gewaehlt) continue;
        e->ziel = e->heim = (int16_t)k; e->befehl = 1; e->z = A3Z_GEHEN; e->feind = 0; e->arbeit = -1; n++;
    }
    return n;
}

/* ───────── Kampf ───────── */
static void a3_tot(a3_welt* W, a3_e* o) {
    int k = a3_kachel(o);
    o->lebt = 0;
    if (o->seite != A3_WIR) {
        W->kills++;
        W->nahrung_ort[k] = (int16_t)(W->nahrung_ort[k] + A3_ART[o->art].beute);
    } else if (o->last) W->nahrung_ort[k] = (int16_t)(W->nahrung_ort[k] + o->last);
}
static a3_e* a3_naechster_feind(a3_welt* W, const a3_e* e, float weit) {
    a3_e* b = 0; float bd = weit * weit;
    for (int i = 0; i < A3_MAXE; i++) {
        a3_e* o = &W->e[i];
        if (!o->lebt || o->seite == e->seite) continue;
        float dx = o->x - e->x, dy = o->y - e->y, d = dx * dx + dy * dy;
        if (d >= bd) continue;
        if (d > 2.0f && a3_weg(W, a3_kachel(o))[a3_kachel(e)] > (uint16_t)(weit * 1.6f)) continue;   /* hinter Erde */
        b = o; bd = d;
    }
    return b;
}
/* 1 = Ziel in Reichweite (und gegebenenfalls zugeschlagen) */
static int a3_schlag(a3_welt* W, a3_e* e, a3_e* o) {
    float dx = o->x - e->x, dy = o->y - e->y, d = a3_wurzel(dx * dx + dy * dy);
    float reich = 0.75f + (e->art == A3_GROSSE || o->art == A3_GROSSE ? 0.6f : 0.0f);
    if (d > reich) return 0;
    if (d > 0.01f) { e->rx = dx / d; e->ry = dy / d; }
    if (e->ruhezeit <= 0) {
        e->ruhezeit = (int16_t)A3_ART[e->art].takt;
        o->hp = (int16_t)(o->hp - A3_ART[e->art].schaden);
        if (!o->feind || o->z == A3Z_RUHE) o->feind = e->uid;
        if (o->hp <= 0) a3_tot(W, o);
    }
    return 1;
}
/* Entfernung zur Mitte eines 2x2-Baus */
static float a3_bau_abstand(const a3_e* e, int bau) {
    float dx = bau % A3_B + 1.0f - e->x, dy = bau / A3_B + 1.0f - e->y;
    return a3_wurzel(dx * dx + dy * dy);
}

/* ───────── Arbeiterinnen ───────── */
static int a3_abladestelle(a3_welt* W, const a3_e* e) {
    int hier = a3_kachel(e), best = W->thron; uint16_t bd = a3_weg(W, W->thron)[hier];
    for (int k = 0; k < A3_N; k += 1) {
        if (W->kammer[k] != A3_LAGER) continue;
        if (k >= 1 && W->kammer[k - 1] == A3_LAGER) continue;          /* je Kammer eine Kachel genuegt */
        int d = k % A3_B - hier % A3_B, q = k / A3_B - hier / A3_B;
        if ((d < 0 ? -d : d) + (q < 0 ? -q : q) >= bd) continue;
        uint16_t w = a3_weg(W, k)[hier];
        if (w < bd) { bd = w; best = k; }
    }
    return best;
}
/* freie Nachbarkachel einer Erdkachel, von der aus gegraben wird; -1 = noch keine */
static int a3_grabplatz(const a3_welt* W, int k, int von) {
    int x = k % A3_B, y = k / A3_B, best = -1, bd = 1000;
    for (int i = 0; i < 4; i++) {
        int nx = x + (i == 0) - (i == 1), ny = y + (i == 2) - (i == 3), n = ny * A3_B + nx;
        if (!a3_drin(nx, ny) || !a3_frei(W, n)) continue;
        int dx = nx - von % A3_B, dy = ny - von / A3_B, d = (dx < 0 ? -dx : dx) + (dy < 0 ? -dy : dy);
        if (d < bd) { bd = d; best = n; }
    }
    return best;
}
static int a3_arbeit_graben(a3_welt* W, a3_e* e) {
    int hier = a3_kachel(e), best = -1, bd = 0xFFFF;
    for (int k = 0; k < A3_N; k++) {
        if (!W->marke[k]) continue;
        int p = a3_grabplatz(W, k, hier);
        if (p < 0) continue;
        int belegt = 0;
        for (int i = 0; i < A3_MAXE; i++) if (W->e[i].lebt && &W->e[i] != e && W->e[i].z == A3Z_GRABEN && W->e[i].arbeit == k) belegt++;
        if (belegt >= 2) continue;
        int w = a3_weg(W, p)[hier];
        if (w == 0xFFFF) continue;
        w += belegt * 4;
        if (w < bd) { bd = w; best = k; }
    }
    if (best < 0) return 0;
    e->z = A3Z_GRABEN; e->arbeit = (int16_t)best;
    return 1;
}
static int a3_arbeit_holen(a3_welt* W, a3_e* e) {
    if (W->nahrung >= a3_lagerraum(W)) return 0;
    int hier = a3_kachel(e), best = -1, bd = 0xFFFF;
    for (int k = 0; k < A3_N; k++) {
        if (W->nahrung_ort[k] <= 0 || !a3_frei(W, k) || !W->gesehen[k]) continue;
        int w = a3_weg(W, k)[hier];
        if (w < bd) { bd = w; best = k; }
    }
    if (best < 0) return 0;
    e->z = A3Z_HOLEN; e->arbeit = (int16_t)best;
    return 1;
}
static void a3_fertig_gegraben(a3_welt* W, int k) {
    W->art[k] = A3_GANG; W->marke[k] = 0; W->arbeit[k] = 0; W->stand++;
}
static void a3_arbeiterin(a3_welt* W, a3_e* e) {
    a3_e* o = a3_suche(W, e->feind);
    if (o && a3_schlag(W, e, o)) return;                    /* wehrt sich, verfolgt nicht */
    switch (e->z) {
    case A3Z_GEHEN:
        if (a3_gehen(W, e, e->ziel)) { e->z = A3Z_RUHE; e->befehl = 0; }
        return;
    case A3Z_GRABEN: {
        int k = e->arbeit;
        if (k < 0 || !W->marke[k]) { e->z = A3Z_RUHE; return; }
        int p = a3_grabplatz(W, k, a3_kachel(e));
        if (p < 0) { e->z = A3Z_RUHE; return; }
        int r = a3_gehen(W, e, p);
        if (r < 0) { e->z = A3Z_RUHE; return; }
        if (r == 0) return;
        float dx = k % A3_B + 0.5f - e->x, dy = k / A3_B + 0.5f - e->y, l = a3_wurzel(dx * dx + dy * dy);
        if (l > 0.01f) { e->rx = dx / l; e->ry = dy / l; }
        if (W->art[k] != A3_ERDE) { W->marke[k] = 0; e->z = A3Z_RUHE; return; }
        if (++W->arbeit[k] >= A3_GRABZEIT) { a3_fertig_gegraben(W, k); e->z = A3Z_RUHE; }
        return;
    }
    case A3Z_HOLEN: {
        int k = e->arbeit;
        if (k < 0 || W->nahrung_ort[k] <= 0) { e->z = A3Z_RUHE; return; }
        int r = a3_gehen(W, e, k);
        if (r < 0) { e->z = A3Z_RUHE; return; }
        if (r) {
            int n = W->nahrung_ort[k] < 8 ? W->nahrung_ort[k] : 8;
            W->nahrung_ort[k] = (int16_t)(W->nahrung_ort[k] - n); e->last = (int16_t)n;
            e->z = A3Z_BRINGEN; e->ziel = (int16_t)a3_abladestelle(W, e);
        }
        return;
    }
    case A3Z_BRINGEN: {
        int r = a3_gehen(W, e, e->ziel);
        if (r < 0) { e->ziel = (int16_t)W->thron; return; }
        if (r) {
            int n = e->last, raum = a3_lagerraum(W) - W->nahrung;
            if (n > raum) n = raum > 0 ? raum : 0;
            W->nahrung += n; W->gesammelt += n; e->last = 0; e->z = A3Z_RUHE;
        }
        return;
    }
    default:
        if (e->ruhezeit > 0) return;
        if (e->last) { e->z = A3Z_BRINGEN; e->ziel = (int16_t)a3_abladestelle(W, e); return; }
        /* zwei von drei graben lieber, die dritte holt lieber Nahrung */
        if (e->uid % 3) { if (!a3_arbeit_graben(W, e) && !a3_arbeit_holen(W, e)) e->ruhezeit = 15; }
        else            { if (!a3_arbeit_holen(W, e) && !a3_arbeit_graben(W, e)) e->ruhezeit = 15; }
    }
}

/* ───────── Kaempfer und Wild ───────── */
static void a3_kaempfer(a3_welt* W, a3_e* e) {
    a3_e* o = a3_suche(W, e->feind);
    int marsch = e->befehl && e->z == A3Z_GEHEN;
    if (!o || (e->seite == A3_WILD && a3_bau_abstand(e, e->heim) > 9.0f)) {
        e->feind = 0; o = 0;
        if ((W->tick + e->uid) % 5 == 0) {
            o = a3_naechster_feind(W, e, A3_ART[e->art].sicht);
            if (o && (e->seite != A3_WILD || a3_bau_abstand(o, e->heim) <= 9.0f)) e->feind = o->uid; else o = 0;
        }
    }
    if (o) {
        if (a3_schlag(W, e, o)) return;
        if (a3_gehen(W, e, a3_kachel(o)) < 0) e->feind = 0;
        return;
    }
    /* Baue angreifen */
    if (e->seite == A3_ROT && a3_bau_abstand(e, W->thron) < 1.7f) {
        if (e->ruhezeit <= 0) { e->ruhezeit = (int16_t)A3_ART[e->art].takt; W->koenigin_hp -= A3_ART[e->art].schaden; }
        return;
    }
    if (e->seite == A3_WIR && W->rot_bau && W->rot_hp > 0 && a3_bau_abstand(e, W->rot_bau) < 1.7f) {
        if (e->ruhezeit <= 0) { e->ruhezeit = (int16_t)A3_ART[e->art].takt; W->rot_hp -= A3_ART[e->art].schaden; }
        return;
    }
    if (marsch) { if (a3_gehen(W, e, e->ziel)) { e->z = A3Z_RUHE; e->befehl = 0; } return; }
    if (e->seite == A3_ROT) { if (a3_gehen(W, e, W->thron) < 0) e->ruhezeit = 20; return; }
    if (e->seite == A3_WILD) {
        if (a3_kachel(e) != e->heim) a3_gehen(W, e, e->heim);
        else if (a3_zuf(W, 100) == 0) { float w = (float)a3_zuf(W, 4); e->rx = w < 2 ? (w < 1 ? 1 : -1) : 0; e->ry = w >= 2 ? (w < 3 ? 1 : -1) : 0; }
        return;
    }
    if (a3_kachel(e) != e->heim) a3_gehen(W, e, e->heim);     /* zurueck auf den Posten */
}

/* ───────── Sicht ───────── */
static void a3_aufdecken(a3_welt* W, int x, int y, int r) {
    for (int j = -r; j <= r; j++) for (int i = -r; i <= r; i++)
        if (i * i + j * j <= r * r + 1 && a3_drin(x + i, y + j)) W->gesehen[(y + j) * A3_B + x + i] = 1;
}

/* ───────── Ueberfaelle ───────── */
static void a3_welle(a3_welt* W) {
    W->welle++;
    int n = W->mission == 1 ? 1 + W->welle : 2 + W->welle;
    if (n > 9) n = 9;
    int links = a3_zuf(W, 2);
    for (int i = 0; i < n; i++) {
        int k = (1 + i % 3) * A3_B + (links ? 1 + i / 3 : A3_B - 2 - i / 3);
        W->art[k] = A3_GRAS;
        a3_neu(W, A3_ROT, W->welle > 3 && i % 4 == 0 ? A3_MAJOR : A3_SOLD, k);
    }
    W->stand++;
    a3_melden(W, links ? "Rote Ameisen kommen von links ueber die Oberflaeche!" : "Rote Ameisen kommen von rechts ueber die Oberflaeche!");
}

/* ───────── ein Schritt ───────── */
static void a3_schritt(a3_welt* W) {
    if (W->ende) return;
    W->tick++;
    if (W->meldung_t > 0) W->meldung_t--;
    if (W->q_n) {
        int art = W->q[0];
        if (++W->q_t >= A3_ART[art].brutzeit) {
            a3_e* e = a3_neu(W, A3_WIR, art, W->thron + 2 * A3_B);
            if (e) { for (int i = 1; i < W->q_n; i++) W->q[i - 1] = W->q[i]; W->q_n--; W->q_t = 0; }
        }
    }
    for (int i = 0; i < A3_MAXE; i++) {
        a3_e* e = &W->e[i];
        if (!e->lebt) continue;
        if (e->ruhezeit > 0) e->ruhezeit--;
        if (e->art == A3_ARB) a3_arbeiterin(W, e); else a3_kaempfer(W, e);
    }
    if ((W->tick & 3) == 0)
        for (int i = 0; i < A3_MAXE; i++) if (W->e[i].lebt && W->e[i].seite == A3_WIR)
            a3_aufdecken(W, (int)W->e[i].x, (int)W->e[i].y, W->e[i].art == A3_ARB ? 2 : 3);
    /* Oberflaeche: ab und zu faellt etwas Essbares herunter */
    if (W->tick % (12 * A3_HZ) == 0) {
        int k = a3_zuf(W, A3_OBEN - 1) * A3_B + 1 + a3_zuf(W, A3_B - 2);
        if (W->art[k] == A3_GRAS && W->nahrung_ort[k] < 40) W->nahrung_ort[k] = (int16_t)(W->nahrung_ort[k] + 40);
    }
    if (--W->welle_t <= 0) {
        a3_welle(W);
        W->welle_t = (W->mission == 1 ? 110 : 90) * A3_HZ;
    }
    if (W->rot_bau && W->rot_hp > 0 && --W->rot_t <= 0) {
        W->rot_t = 25 * A3_HZ;
        if (a3_zahl(W, A3_ROT, -1) < 10) a3_neu(W, A3_ROT, a3_zuf(W, 5) ? A3_SOLD : A3_MAJOR, W->rot_bau + 2 * A3_B);
    }
    if (W->koenigin_hp <= 0) { W->koenigin_hp = 0; W->ende = 2; }
    else if (W->mission == 1 && W->gesammelt >= 400 && a3_kammern(W, A3_BRUT) >= 1) W->ende = 1;
    else if (W->mission == 2 && a3_zahl(W, A3_WILD, A3_GROSSE) == 0) W->ende = 1;
    else if (W->mission == 3 && W->rot_hp <= 0) W->ende = 1;
}

/* ───────── Karten ───────── */
static void a3_hoehle(a3_welt* W, int cx, int cy, int rx, int ry) {
    for (int y = cy - ry; y <= cy + ry; y++) for (int x = cx - rx; x <= cx + rx; x++) {
        if (x < 1 || y < A3_OBEN + 1 || x >= A3_B - 1 || y >= A3_H - 1) continue;
        int dx = x - cx, dy = y - cy;
        if (dx * dx * ry * ry + dy * dy * rx * rx <= rx * rx * ry * ry + rx) W->art[y * A3_B + x] = A3_GANG;
    }
}
/* Fels aus dem Weg raeumen: vom Thron soll jedes wichtige Ziel grabbar sein */
static void a3_durchstich(a3_welt* W, int a, int b) {
    int x = a % A3_B, y = a / A3_B, bx = b % A3_B, by = b / A3_B;
    while (x != bx || y != by) {
        if (x != bx) x += x < bx ? 1 : -1; else y += y < by ? 1 : -1;
        if (W->art[y * A3_B + x] == A3_FELS) W->art[y * A3_B + x] = A3_ERDE;
    }
}
static const char* const A3_MISSION[4] = { "", "Der erste Gang", "Die Spinnenhoehle", "Die roten Nachbarn" };
static const char* const A3_AUFTRAG[4] = { "",
    "Sammle 400 Nahrung und lege eine Brutkammer an.",
    "Finde die grosse Spinne tief unten und besiege sie.",
    "Zerstoere den Bau der roten Ameisen." };

static void a3_neues_spiel(a3_welt* W, int mission, uint32_t saat) {
    uint8_t* p = (uint8_t*)W; for (unsigned i = 0; i < sizeof *W; i++) p[i] = 0;
    W->mission = mission; W->rng = saat * 2654435761u + 12345u; if (!W->rng) W->rng = 1;
    W->stand = 1;
    for (int i = 0; i < A3_FELDER; i++) W->felder[i].ziel = -1;
    for (int y = 0; y < A3_H; y++) for (int x = 0; x < A3_B; x++) {
        int k = y * A3_B + x;
        if (y < A3_OBEN) W->art[k] = (x == 0 || x == A3_B - 1 || y == 0) ? A3_STEIN : A3_GRAS;
        else W->art[k] = (x == 0 || x == A3_B - 1 || y == A3_H - 1) ? A3_FELS : A3_ERDE;
    }
    for (int i = 0; i < 22; i++) {                                   /* Felsbrocken */
        int x = 2 + a3_zuf(W, A3_B - 4), y = A3_OBEN + 3 + a3_zuf(W, A3_H - A3_OBEN - 5);
        for (int j = 0; j < 4 + a3_zuf(W, 4); j++) {
            if (x > 0 && x < A3_B - 1 && y > A3_OBEN && y < A3_H - 1) W->art[y * A3_B + x] = A3_FELS;
            if (a3_zuf(W, 2)) x += a3_zuf(W, 3) - 1; else y += a3_zuf(W, 3) - 1;
        }
    }
    /* das Nest am Anfang: eine Halle und ein Gang nach oben */
    for (int y = 10; y <= 13; y++) for (int x = 13; x <= 18; x++) W->art[y * A3_B + x] = A3_GANG;
    for (int y = A3_OBEN; y < 10; y++) W->art[y * A3_B + 16] = A3_GANG;
    W->thron = 11 * A3_B + 14; W->koenigin_hp = 600;
    for (int i = 0; i < 4; i++) W->kammer[W->thron + (i & 1) + (i >> 1) * A3_B] = A3_THRON;
    for (int i = 0; i < 7; i++) {                                    /* Adern in der Erde */
        int k = (A3_OBEN + 2 + a3_zuf(W, A3_H - A3_OBEN - 4)) * A3_B + 2 + a3_zuf(W, A3_B - 4);
        if (W->art[k] == A3_ERDE) W->nahrung_ort[k] = 30;
    }
    { static const int8_t A[4][2] = { { 11, 12 }, { 20, 12 }, { 15, 15 }, { 19, 9 } };
      for (int i = 0; i < 4; i++) W->nahrung_ort[A[i][1] * A3_B + A[i][0]] = 40; }
    for (int i = 0; i < 6; i++) {
        int k = (1 + a3_zuf(W, A3_OBEN - 2)) * A3_B + 2 + a3_zuf(W, A3_B - 4);
        W->nahrung_ort[k] = 40;
    }
    /* Hoehlen mit Wild */
    static const int8_t H[5][2] = { { 6, 17 }, { 25, 15 }, { 8, 27 }, { 24, 26 }, { 16, 22 } };
    for (int i = 0; i < 5; i++) {
        int cx = H[i][0] + a3_zuf(W, 3) - 1, cy = H[i][1] + a3_zuf(W, 3) - 1, m = cy * A3_B + cx;
        if (mission == 2 && i == 3) { cx = 22; cy = 26; m = cy * A3_B + cx; a3_hoehle(W, cx, cy, 4, 3); a3_neu(W, A3_WILD, A3_GROSSE, m); }
        else if (mission == 3 && i == 3) {
            cx = 25; cy = 26; m = cy * A3_B + cx; a3_hoehle(W, cx, cy, 4, 3);
            W->rot_bau = (cy - 1) * A3_B + cx; W->rot_hp = 700; W->rot_t = 60 * A3_HZ;
            for (int j = 0; j < 4; j++) W->kammer[W->rot_bau + (j & 1) + (j >> 1) * A3_B] = A3_FEINDBAU;
            for (int j = 0; j < 4; j++) a3_neu(W, A3_ROT, A3_SOLD, m + 2 * A3_B - 2 + j);
        } else {
            a3_hoehle(W, cx, cy, 2 + a3_zuf(W, 2), 2);
            a3_neu(W, A3_WILD, mission == 1 || i < 2 || i == 4 ? A3_KAEFER : A3_SPINNE, m);
            if (mission > 1 && i >= 2) a3_neu(W, A3_WILD, A3_KAEFER, m + 1);
        }
        W->nahrung_ort[m - 1] = (int16_t)(60 + 10 * i);
        a3_durchstich(W, W->thron, m);
    }
    for (int i = 0; i < 5; i++) a3_neu(W, A3_WIR, A3_ARB, 13 * A3_B + 13 + i);
    for (int i = 0; i < 2; i++) { a3_e* e = a3_neu(W, A3_WIR, A3_SOLD, 12 * A3_B + 17 + i % 2); (void)e; }
    W->nahrung = 60;
    W->welle_t = (mission == 1 ? 180 : 130) * A3_HZ;
    for (int y = 0; y < A3_OBEN; y++) for (int x = 0; x < A3_B; x++) W->gesehen[y * A3_B + x] = 1;
    a3_aufdecken(W, 15, 11, 6);
    a3_aufdecken(W, 16, 7, 2);
    a3_melden(W, A3_AUFTRAG[mission]);
}

#endif
