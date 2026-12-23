/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
/*
 * ameisenkern.h — Spielkern fuer "Ameisenreich" (Ameisenkolonie in Echtzeit, inspiriert von
 * "Empires of the Undergrowth"; header-only, ohne OS-Abhaengigkeit, am PC getestet: tools/ameisen_test.c).
 *
 * Regeln in Kurzform:
 *   - Jede Seite hat EIN Nest mit Koenigin. Wird das Nest zerstoert, ist die Kolonie verloren.
 *   - Nahrung: Arbeiterinnen sammeln selbststaendig an Nahrungsquellen (Krumen, Fruechte, Beutetiere) und
 *     tragen sie zum Nest. Nahrung bezahlt Nachwuchs (Arbeiterin, Soldatin, Major).
 *   - Bevoelkerungsgrenze 12, je Kammer +8 (bis 4 Kammern, Kammern kosten Nahrung und brauchen Zeit).
 *   - Wildtiere (Kaefer, Spinnen) gehoeren niemandem und greifen beide Seiten an; erlegte Tiere hinterlassen
 *     Nahrung (die beste Quelle im Spiel).
 *   - Gegner-KI baut Arbeiterinnen, Soldaten und Majore, vergroessert das Nest und schickt Angriffswellen.
 *   - Wegfindung: Flussfelder (Breitensuche vom Ziel aus), je Ziel einmal berechnet und geteilt.
 * Alles ganzzahlig. Position in Teilpixeln: 256 = eine Kachel. 20 Schritte/s, deterministisch.
 */
#ifndef AMEISENKERN_H
#define AMEISENKERN_H
#include <stdint.h>

#define AK_W        46
#define AK_H        25
#define AK_N        (AK_W * AK_H)
#define AK_TS       256
#define AK_MAXE     220
#define AK_MAXF     14
#define AK_FELDER   32
#define AK_HZ       20
#define AK_ZNEST    1000               /* Ziel-Nummer: Nest der Seite (ziel - AK_ZNEST) */
#define AK_Q        4                  /* Platz in der Brutschlange */
#define AK_POP_BASIS  12
#define AK_POP_KAMMER 8
#define AK_KAMMER_MAX 4

enum { T_GRAS, T_STEIN, T_PFUETZE };
enum { U_ARB, U_SOLD, U_MAJOR, U_KAEFER, U_SPINNE, U_N };
enum { B_IDLE, B_GEHE, B_AGEHE, B_ANGRIFF, B_SAMMELN, B_HALT };
enum { W_SUCHEN, W_HIN, W_NEHMEN, W_ZURUECK };
enum { AKE_BRUT_OK = 0, AKE_NAHRUNG, AKE_POP, AKE_SCHLANGE, AKE_KAMMER_MAX, AKE_KAMMER_BAUT, AKE_TOT };

typedef struct {
    int16_t hp, speed, reich, schaden, takt, sicht, kost, zeit, lohn, radius;
} ak_stat_t;

/*                     hp  spd reich dmg takt sicht kost zeit lohn rad */
static const ak_stat_t AK_ST[U_N] = {
    /* Arbeiterin */ {  40, 16, 200,  2, 20,    0,  10,  80,  0,  60},
    /* Soldatin   */ {  70, 18, 210,  6, 12, 1536,  25, 140,  0,  70},
    /* Major      */ { 240, 14, 240, 13, 16, 1536,  70, 280,  0, 100},
    /* Kaefer     */ { 260,  9, 230,  8, 20,  640,   0,   0, 45, 110},
    /* Spinne     */ { 420, 20, 260, 14, 16,  900,   0,   0, 90, 100},
};
static const char* const AK_NAME[U_N] = { "Arbeiterin", "Soldatin", "Major", "Kaefer", "Spinne" };

typedef struct {
    uint8_t  lebt, team, typ, bef, ws, dir;
    int16_t  hp, cool, wait, tragen, knoten, ziel;
    int16_t  gx, gy, hx, hy;
    int32_t  x, y;
    uint32_t uid, ziel_uid;
} ak_e_t;

typedef struct { int16_t x, y, menge, start; uint8_t aktiv; } ak_kn_t;

typedef struct {
    int16_t x, y;                       /* Nestmitte (Kachel) */
    int     hp, maxhp;
    int     nahrung, frac, bonus;       /* bonus: Nahrung/Schritt in 1/256 (nur KI-Schwierigkeit) */
    int     kammern, kammer_t;
    uint8_t q[AK_Q]; int q_n, q_t;
    int     cool;
    int     gesammelt, kills;
    /* KI */
    int     ki_welle, ki_naechste, ki_intervall, ki_arb, ki_major_ab;
} ak_nest_t;

typedef struct { int16_t gx, gy; uint32_t stamp; uint16_t d[AK_N]; } ak_feld_t;

typedef struct {
    uint8_t   ter[AK_N];
    ak_kn_t   kn[AK_MAXF];
    ak_e_t    e[AK_MAXE];
    ak_nest_t nest[2];
    uint32_t  rng, uid_next, feld_zeit;
    int       tick, szen, ende, ki_an[2];     /* ende: 0 laeuft, 1 gewonnen (Team 0), 2 verloren */
    int       tiere_soll, tiere_t, kn_t;
    ak_feld_t felder[AK_FELDER];
    int16_t   q[AK_N];
} ak_welt_t;

/* ───────── Grundbausteine ───────── */
static uint32_t ak_rnd(ak_welt_t* W) { W->rng ^= W->rng << 13; W->rng ^= W->rng >> 17; W->rng ^= W->rng << 5; return W->rng; }
static int ak_zuf(ak_welt_t* W, int n) { return n <= 1 ? 0 : (int)(ak_rnd(W) % (uint32_t)n); }
static int ak_abs(int a) { return a < 0 ? -a : a; }
static int ak_isqrt(int64_t v) {
    if (v <= 0) return 0;
    uint64_t x = (uint64_t)v, r = 0, bit = 1ull << 62;
    while (bit > x) bit >>= 2;
    while (bit) { if (x >= r + bit) { x -= r + bit; r = (r >> 1) + bit; } else r >>= 1; bit >>= 2; }
    return (int)r;
}
static int ak_dist(int ax, int ay, int bx, int by) { int64_t dx = ax - bx, dy = ay - by; return ak_isqrt(dx * dx + dy * dy); }
static int ak_frei(const ak_welt_t* W, int tx, int ty) {
    return (unsigned)tx < AK_W && (unsigned)ty < AK_H && W->ter[ty * AK_W + tx] == T_GRAS;
}
static int ak_dir8(int dx, int dy) {
    int ax = ak_abs(dx), ay = ak_abs(dy);
    if (ay * 5 < ax * 2) return dx >= 0 ? 0 : 4;
    if (ax * 5 < ay * 2) return dy >= 0 ? 2 : 6;
    if (dx >= 0) return dy >= 0 ? 1 : 7;
    return dy >= 0 ? 3 : 5;
}
static int ak_cap(const ak_welt_t* W, int t) { return AK_POP_BASIS + AK_POP_KAMMER * W->nest[t].kammern; }
static int ak_pop(const ak_welt_t* W, int t) {
    int n = W->nest[t].q_n;
    for (int i = 0; i < AK_MAXE; i++) if (W->e[i].lebt && W->e[i].team == t) n++;
    return n;
}
static int ak_kammer_kosten(const ak_welt_t* W, int t) { return 60 + 30 * W->nest[t].kammern; }

/* ───────── Wegfindung ───────── */
static const int8_t AK_DX[8] = { 1, 0, -1, 0, 1, -1, -1, 1 };
static const int8_t AK_DY[8] = { 0, 1, 0, -1, 1, 1, -1, -1 };

static int ak_nachbar_ok(const ak_welt_t* W, int x, int y, int k) {
    int nx = x + AK_DX[k], ny = y + AK_DY[k];
    if (!ak_frei(W, nx, ny)) return 0;
    if (k >= 4 && (!ak_frei(W, x + AK_DX[k], y) || !ak_frei(W, x, y + AK_DY[k]))) return 0;   /* nicht um Ecken schneiden */
    return 1;
}

static const uint16_t* ak_feld(ak_welt_t* W, int gx, int gy) {
    int lru = 0; uint32_t alt = 0xFFFFFFFFu;
    for (int i = 0; i < AK_FELDER; i++) {
        ak_feld_t* f = &W->felder[i];
        if (f->gx == gx && f->gy == gy) { f->stamp = ++W->feld_zeit; return f->d; }
        if (f->stamp < alt) { alt = f->stamp; lru = i; }
    }
    ak_feld_t* f = &W->felder[lru];
    f->gx = (int16_t)gx; f->gy = (int16_t)gy; f->stamp = ++W->feld_zeit;
    for (int i = 0; i < AK_N; i++) f->d[i] = 0xFFFF;
    if (!ak_frei(W, gx, gy)) return f->d;
    int kopf = 0, ende = 0;
    W->q[ende++] = (int16_t)(gy * AK_W + gx);
    f->d[gy * AK_W + gx] = 0;
    while (kopf < ende) {
        int c = W->q[kopf++], cx = c % AK_W, cy = c / AK_W;
        for (int k = 0; k < 8; k++) {
            if (!ak_nachbar_ok(W, cx, cy, k)) continue;
            int n = (cy + AK_DY[k]) * AK_W + cx + AK_DX[k];
            if (f->d[n] != 0xFFFF) continue;
            f->d[n] = (uint16_t)(f->d[c] + 1);
            W->q[ende++] = (int16_t)n;
        }
    }
    return f->d;
}

/* Einen Schritt Richtung Zielkachel. 0 = unterwegs, 1 = am Ziel (Kachelmitte), 2 = nicht erreichbar */
static int ak_gehe(ak_welt_t* W, ak_e_t* e, int gx, int gy) {
    int s = AK_ST[e->typ].speed;
    int tx = e->x >> 8, ty = e->y >> 8, px, py;
    if (tx < 0) tx = 0;
    if (ty < 0) ty = 0;
    if (tx >= AK_W) tx = AK_W - 1;
    if (ty >= AK_H) ty = AK_H - 1;
    if (tx == gx && ty == gy) { px = gx * AK_TS + 128; py = gy * AK_TS + 128; }
    else {
        const uint16_t* f = ak_feld(W, gx, gy);
        int cur = f[ty * AK_W + tx];
        if (cur == 0xFFFF) return 2;
        int best = -1, bd = cur;
        for (int k = 0; k < 8; k++) {
            if (!ak_nachbar_ok(W, tx, ty, k)) continue;
            int d = f[(ty + AK_DY[k]) * AK_W + tx + AK_DX[k]];
            if (d < bd) { bd = d; best = k; }
        }
        if (best < 0) return 2;
        px = (tx + AK_DX[best]) * AK_TS + 128; py = (ty + AK_DY[best]) * AK_TS + 128;
    }
    int dx = px - e->x, dy = py - e->y, d = ak_isqrt((int64_t)dx * dx + (int64_t)dy * dy);
    if (d > 0) e->dir = (uint8_t)ak_dir8(dx, dy);
    if (d <= s) { e->x = px; e->y = py; return (tx == gx && ty == gy) ? 1 : 0; }
    e->x += dx * s / d; e->y += dy * s / d;
    return 0;
}

/* k-te begehbare Kachel in Ringen um (tx,ty) — fuer Truppen-Aufstellung und Spawnpunkte */
static int ak_spirale(const ak_welt_t* W, int tx, int ty, int k, int* ox, int* oy) {
    int cnt = 0, lx = tx, ly = ty, gef = 0;
    for (int r = 0; r <= 9; r++) {
        for (int dy = -r; dy <= r; dy++) for (int dx = -r; dx <= r; dx++) {
            if (ak_abs(dx) != r && ak_abs(dy) != r) continue;
            if (!ak_frei(W, tx + dx, ty + dy)) continue;
            lx = tx + dx; ly = ty + dy; gef = 1;
            if (cnt++ == k) { *ox = lx; *oy = ly; return 1; }
        }
    }
    *ox = lx; *oy = ly;
    return gef;
}

/* ───────── Ziele ───────── */
static int ak_ziel_pos(const ak_welt_t* W, int ziel, uint32_t uid, int* x, int* y, int* rad) {
    if (ziel >= AK_ZNEST) {
        int t = ziel - AK_ZNEST;
        if (t < 0 || t > 1 || W->nest[t].hp <= 0) return 0;
        *x = W->nest[t].x * AK_TS + 128; *y = W->nest[t].y * AK_TS + 128; *rad = 384;
        return 1;
    }
    if (ziel < 0 || ziel >= AK_MAXE) return 0;
    const ak_e_t* z = &W->e[ziel];
    if (!z->lebt || z->uid != uid) return 0;
    *x = z->x; *y = z->y; *rad = AK_ST[z->typ].radius;
    return 1;
}
static int ak_feind(int a, int b) { return a != b; }

/* Naechster Feind: Einheiten (Ameisen im Radius ra, Tiere im Radius rt); sonst gegnerisches Nest (nur Ameisen) */
static int ak_naechster_feind(const ak_welt_t* W, const ak_e_t* e, int ra, int rt, int nest_zulassen, int* ziel, uint32_t* uid) {
    int best = -1, bd = 0x7FFFFFFF;
    for (int i = 0; i < AK_MAXE; i++) {
        const ak_e_t* z = &W->e[i];
        if (!z->lebt || !ak_feind(e->team, z->team)) continue;
        int r = z->team == 2 ? rt : ra;
        if (r <= 0) continue;
        int d = ak_dist(e->x, e->y, z->x, z->y);
        if (d <= r && d < bd) { bd = d; best = i; }
    }
    if (best >= 0) { *ziel = best; *uid = W->e[best].uid; return 1; }
    if (nest_zulassen && e->team < 2) {
        int t = 1 - e->team;
        if (W->nest[t].hp > 0) {
            int d = ak_dist(e->x, e->y, W->nest[t].x * AK_TS + 128, W->nest[t].y * AK_TS + 128);
            if (d <= ra) { *ziel = AK_ZNEST + t; *uid = 0; return 1; }
        }
    }
    return 0;
}

static void ak_knoten_neu(ak_welt_t* W, int tx, int ty, int menge) {
    int frei = -1;
    for (int i = 0; i < AK_MAXF; i++) {
        if (W->kn[i].aktiv && W->kn[i].x == tx && W->kn[i].y == ty) { W->kn[i].menge = (int16_t)(W->kn[i].menge + menge); return; }
        if (!W->kn[i].aktiv && frei < 0) frei = i;
    }
    if (frei < 0) {                            /* voll: kleinste Quelle ersetzen */
        int m = 0x7FFF;
        for (int i = 0; i < AK_MAXF; i++) if (W->kn[i].menge < m) { m = W->kn[i].menge; frei = i; }
    }
    ak_kn_t* k = &W->kn[frei];
    k->x = (int16_t)tx; k->y = (int16_t)ty; k->menge = (int16_t)menge; k->start = (int16_t)menge; k->aktiv = 1;
}

static void ak_toeten(ak_welt_t* W, int i, int von) {
    ak_e_t* z = &W->e[i];
    if (!z->lebt) return;
    z->lebt = 0;
    if (von >= 0 && von < 2) W->nest[von].kills++;
    if (AK_ST[z->typ].lohn > 0) {
        int tx = z->x >> 8, ty = z->y >> 8;
        if (!ak_frei(W, tx, ty)) { int a, b; ak_spirale(W, tx, ty, 0, &a, &b); tx = a; ty = b; }
        ak_knoten_neu(W, tx, ty, AK_ST[z->typ].lohn);
    }
}

static void ak_schaden(ak_welt_t* W, int ziel, int dmg, int angreifer) {
    if (ziel >= AK_ZNEST) {
        int t = ziel - AK_ZNEST;
        ak_nest_t* n = &W->nest[t];
        if (n->hp <= 0) return;
        n->hp -= dmg;
        if (n->hp <= 0) { n->hp = 0; if (!W->ende) W->ende = (t == 1) ? 1 : 2; }
        return;
    }
    ak_e_t* z = &W->e[ziel];
    if (!z->lebt) return;
    z->hp = (int16_t)(z->hp - dmg);
    int von = (angreifer >= 0 && angreifer < AK_MAXE) ? W->e[angreifer].team : -1;
    if (z->hp <= 0) { ak_toeten(W, ziel, von); return; }
    if (angreifer >= 0 && z->typ >= U_KAEFER && z->bef != B_ANGRIFF) { z->bef = B_ANGRIFF; z->ziel = (int16_t)angreifer; z->ziel_uid = W->e[angreifer].uid; }
}

static int ak_spawn(ak_welt_t* W, int team, int typ, int tx, int ty) {
    for (int i = 0; i < AK_MAXE; i++) {
        ak_e_t* e = &W->e[i];
        if (e->lebt) continue;
        uint32_t uid = ++W->uid_next;
        e->lebt = 1; e->team = (uint8_t)team; e->typ = (uint8_t)typ; e->bef = B_IDLE; e->ws = W_SUCHEN; e->dir = 0;
        e->hp = AK_ST[typ].hp; e->cool = 0; e->wait = 0; e->tragen = 0; e->knoten = -1; e->ziel = -1;
        e->gx = (int16_t)tx; e->gy = (int16_t)ty; e->hx = (int16_t)tx; e->hy = (int16_t)ty;
        e->x = tx * AK_TS + 128; e->y = ty * AK_TS + 128; e->uid = uid; e->ziel_uid = 0;
        return i;
    }
    return -1;
}

/* ───────── Befehle (fuer Oberflaeche und KI) ───────── */
static void ak_befehl_gehe(ak_welt_t* W, int i, int tx, int ty, int angriff) {
    ak_e_t* e = &W->e[i]; if (!e->lebt) return;
    e->bef = angriff ? B_AGEHE : B_GEHE; e->gx = (int16_t)tx; e->gy = (int16_t)ty; e->ziel = -1;
}
static void ak_befehl_angriff(ak_welt_t* W, int i, int ziel) {
    ak_e_t* e = &W->e[i]; if (!e->lebt) return;
    int x, y, r; uint32_t uid = ziel >= AK_ZNEST ? 0 : W->e[ziel].uid;
    if (!ak_ziel_pos(W, ziel, uid, &x, &y, &r)) return;
    e->bef = B_ANGRIFF; e->ziel = (int16_t)ziel; e->ziel_uid = uid;
}
static void ak_befehl_sammeln(ak_welt_t* W, int i, int kn) {
    ak_e_t* e = &W->e[i]; if (!e->lebt || e->typ != U_ARB) return;
    e->bef = B_SAMMELN; e->knoten = (int16_t)kn; e->ws = W_SUCHEN;
}
static void ak_befehl_frei(ak_welt_t* W, int i) {      /* Arbeiterin: wieder selbststaendig sammeln; sonst Wache halten */
    ak_e_t* e = &W->e[i]; if (!e->lebt) return;
    e->bef = B_IDLE; e->ws = W_SUCHEN; e->ziel = -1; e->knoten = -1;
}

static int ak_brueten(ak_welt_t* W, int t, int typ) {
    ak_nest_t* n = &W->nest[t];
    if (n->hp <= 0 || typ < 0 || typ > U_MAJOR) return AKE_TOT;
    if (n->q_n >= AK_Q) return AKE_SCHLANGE;
    if (ak_pop(W, t) >= ak_cap(W, t)) return AKE_POP;
    if (n->nahrung < AK_ST[typ].kost) return AKE_NAHRUNG;
    n->nahrung -= AK_ST[typ].kost;
    n->q[n->q_n++] = (uint8_t)typ;
    if (n->q_n == 1) n->q_t = AK_ST[typ].zeit;
    return AKE_BRUT_OK;
}
static int ak_kammer(ak_welt_t* W, int t) {
    ak_nest_t* n = &W->nest[t];
    if (n->hp <= 0) return AKE_TOT;
    if (n->kammer_t > 0) return AKE_KAMMER_BAUT;
    if (n->kammern >= AK_KAMMER_MAX) return AKE_KAMMER_MAX;
    int k = ak_kammer_kosten(W, t);
    if (n->nahrung < k) return AKE_NAHRUNG;
    n->nahrung -= k; n->kammer_t = 400;
    return AKE_BRUT_OK;
}

/* ───────── Einheiten ───────── */
static void ak_angriff(ak_welt_t* W, int i) {
    ak_e_t* e = &W->e[i];
    const ak_stat_t* s = &AK_ST[e->typ];
    int x, y, r;
    if (!ak_ziel_pos(W, e->ziel, e->ziel_uid, &x, &y, &r)) return;
    int d = ak_dist(e->x, e->y, x, y);
    if (d <= s->reich + r) {
        e->dir = (uint8_t)ak_dir8(x - e->x, y - e->y);
        if (e->cool <= 0) { e->cool = s->takt; ak_schaden(W, e->ziel, s->schaden, i); }
    } else {
        int gx = x >> 8, gy = y >> 8;
        if (!ak_frei(W, gx, gy)) { int a, b; ak_spirale(W, gx, gy, 0, &a, &b); gx = a; gy = b; }
        if (ak_gehe(W, e, gx, gy) == 2) e->ziel = -1;
    }
}
static int ak_ziel_gueltig(const ak_welt_t* W, const ak_e_t* e) {
    int x, y, r;
    return e->ziel >= 0 && ak_ziel_pos(W, e->ziel, e->ziel_uid, &x, &y, &r);
}

static void ak_arbeiterin(ak_welt_t* W, int i) {
    ak_e_t* e = &W->e[i];
    ak_nest_t* n = &W->nest[e->team];
    if (e->bef == B_ANGRIFF) {
        if (!ak_ziel_gueltig(W, e)) { e->bef = B_IDLE; e->ws = W_SUCHEN; } else ak_angriff(W, i);
        return;
    }
    if (e->bef == B_GEHE) { if (ak_gehe(W, e, e->gx, e->gy)) e->bef = B_HALT; return; }
    if (e->bef == B_HALT) return;
    if (e->bef == B_AGEHE) e->bef = B_GEHE;
    switch (e->ws) {
    case W_SUCHEN: {
        int k = e->knoten;
        if (k < 0 || !W->kn[k].aktiv || W->kn[k].menge <= 0) {
            k = -1; int bd = 0x7FFFFFFF;
            for (int j = 0; j < AK_MAXF; j++) {
                if (!W->kn[j].aktiv || W->kn[j].menge <= 0) continue;
                int d = ak_dist(e->x, e->y, W->kn[j].x * AK_TS + 128, W->kn[j].y * AK_TS + 128);
                if (d < bd) { bd = d; k = j; }
            }
            if (e->bef == B_SAMMELN) e->bef = B_IDLE;
        }
        e->knoten = (int16_t)k;
        if (k < 0) {                                      /* nichts zu holen: am Nest warten */
            if (ak_gehe(W, e, n->x, n->y)) { }
            return;
        }
        e->ws = W_HIN;
        break; }
    case W_HIN: {
        int k = e->knoten;
        if (k < 0 || !W->kn[k].aktiv || W->kn[k].menge <= 0) { e->ws = W_SUCHEN; return; }
        int r = ak_gehe(W, e, W->kn[k].x, W->kn[k].y);
        if (r == 2) { e->knoten = -1; e->ws = W_SUCHEN; }
        else if (r == 1) { e->ws = W_NEHMEN; e->wait = 20; }
        break; }
    case W_NEHMEN: {
        if (--e->wait > 0) return;
        int k = e->knoten;
        if (k >= 0 && W->kn[k].aktiv && W->kn[k].menge > 0) {
            int m = W->kn[k].menge < 8 ? W->kn[k].menge : 8;
            W->kn[k].menge = (int16_t)(W->kn[k].menge - m);
            if (W->kn[k].menge <= 0) W->kn[k].aktiv = 0;
            e->tragen = (int16_t)m;
        }
        e->ws = e->tragen > 0 ? W_ZURUECK : W_SUCHEN;
        break; }
    case W_ZURUECK: {
        int r = ak_gehe(W, e, n->x, n->y);
        if (r || ak_dist(e->x, e->y, n->x * AK_TS + 128, n->y * AK_TS + 128) < 300) {
            n->nahrung += e->tragen; n->gesammelt += e->tragen; e->tragen = 0; e->ws = W_SUCHEN;
        }
        break; }
    }
}

static void ak_kaempfer(ak_welt_t* W, int i) {
    ak_e_t* e = &W->e[i];
    const ak_stat_t* s = &AK_ST[e->typ];
    int takt5 = ((W->tick + i) % 5) == 0;
    switch (e->bef) {
    case B_IDLE: case B_HALT: case B_SAMMELN:
        if (takt5) {
            int z; uint32_t u;
            if (ak_naechster_feind(W, e, s->sicht, 768, 0, &z, &u)) { e->bef = B_ANGRIFF; e->ziel = (int16_t)z; e->ziel_uid = u; }
        }
        break;
    case B_GEHE:
        if (ak_gehe(W, e, e->gx, e->gy)) e->bef = B_IDLE;
        break;
    case B_AGEHE:
        if (e->ziel >= 0 && !ak_ziel_gueltig(W, e)) e->ziel = -1;
        if (e->ziel < 0 && takt5) {
            int z; uint32_t u;
            if (ak_naechster_feind(W, e, s->sicht, 1024, 1, &z, &u)) { e->ziel = (int16_t)z; e->ziel_uid = u; }
        }
        if (e->ziel >= 0) ak_angriff(W, i);
        else if (ak_gehe(W, e, e->gx, e->gy)) e->bef = B_IDLE;
        break;
    case B_ANGRIFF:
        if (!ak_ziel_gueltig(W, e)) { e->bef = B_IDLE; e->ziel = -1; } else ak_angriff(W, i);
        break;
    }
}

static void ak_tier(ak_welt_t* W, int i) {
    ak_e_t* e = &W->e[i];
    const ak_stat_t* s = &AK_ST[e->typ];
    if (e->bef == B_ANGRIFF) {
        if (!ak_ziel_gueltig(W, e) || ak_dist(e->x, e->y, e->hx * AK_TS + 128, e->hy * AK_TS + 128) > 9 * AK_TS) {
            e->ziel = -1; e->bef = B_GEHE; e->gx = e->hx; e->gy = e->hy;
        } else ak_angriff(W, i);
        return;
    }
    if (((W->tick + i) % 5) == 0) {
        int z; uint32_t u;
        if (ak_naechster_feind(W, e, s->sicht, 0, 0, &z, &u) && W->e[z].team < 2) { e->bef = B_ANGRIFF; e->ziel = (int16_t)z; e->ziel_uid = u; return; }
    }
    if (e->bef == B_GEHE) {
        if (ak_gehe(W, e, e->gx, e->gy)) { e->bef = B_IDLE; e->wait = (int16_t)(40 + ak_zuf(W, 80)); }
    } else {
        if (e->wait > 0) { e->wait--; return; }
        int ox = e->hx + ak_zuf(W, 9) - 4, oy = e->hy + ak_zuf(W, 9) - 4;
        if (ak_frei(W, ox, oy)) { e->bef = B_GEHE; e->gx = (int16_t)ox; e->gy = (int16_t)oy; }
        else e->wait = 10;
    }
}

/* ───────── Nest ───────── */
static void ak_nest_schritt(ak_welt_t* W, int t) {
    ak_nest_t* n = &W->nest[t];
    if (n->hp <= 0) return;
    if (n->q_n > 0 && --n->q_t <= 0) {
        int typ = n->q[0];
        int ox, oy;
        ak_spirale(W, n->x, n->y, 1 + ak_zuf(W, 6), &ox, &oy);
        int id = ak_spawn(W, t, typ, ox, oy);
        if (id >= 0 && typ != U_ARB) { W->e[id].gx = (int16_t)ox; W->e[id].gy = (int16_t)oy; }
        for (int k = 1; k < n->q_n; k++) n->q[k - 1] = n->q[k];
        n->q_n--;
        if (n->q_n > 0) n->q_t = AK_ST[n->q[0]].zeit;
    }
    if (n->kammer_t > 0 && --n->kammer_t == 0) n->kammern++;
    if (n->cool > 0) n->cool--;
    else {                                       /* die Koenigin verteidigt das Nest */
        int best = -1, bd = 0x7FFFFFFF;
        for (int i = 0; i < AK_MAXE; i++) {
            const ak_e_t* z = &W->e[i];
            if (!z->lebt || z->team == t) continue;
            int d = ak_dist(z->x, z->y, n->x * AK_TS + 128, n->y * AK_TS + 128);
            if (d <= 640 && d < bd) { bd = d; best = i; }
        }
        if (best >= 0) { n->cool = 16; ak_schaden(W, best, 5, -1); }
    }
    if ((W->tick % 40) == 0 && n->hp < n->maxhp) n->hp++;
    if (n->bonus) { n->frac += n->bonus; while (n->frac >= 256) { n->frac -= 256; n->nahrung++; } }
}

/* ───────── Gegner-KI (laeuft alle 10 Schritte; auch fuer Team 0 nutzbar -> Tests) ───────── */
static void ak_ki(ak_welt_t* W, int t) {
    ak_nest_t* n = &W->nest[t];
    if (n->hp <= 0 || W->ende) return;
    int arb = 0, sold = 0, major = 0;
    for (int i = 0; i < AK_MAXE; i++) {
        const ak_e_t* e = &W->e[i];
        if (!e->lebt || e->team != t) continue;
        if (e->typ == U_ARB) arb++; else if (e->typ == U_SOLD) sold++; else major++;
    }
    for (int k = 0; k < n->q_n; k++) { if (n->q[k] == U_ARB) arb++; else if (n->q[k] == U_SOLD) sold++; else major++; }
    int gegner = 1 - t;
    if (ak_pop(W, t) >= ak_cap(W, t) - 1 && n->nahrung >= ak_kammer_kosten(W, t) && n->kammern < AK_KAMMER_MAX) ak_kammer(W, t);
    if (arb < n->ki_arb) ak_brueten(W, t, U_ARB);
    else if (W->tick >= n->ki_major_ab && n->nahrung >= 70 && ak_zuf(W, 3) == 0) ak_brueten(W, t, U_MAJOR);
    else ak_brueten(W, t, U_SOLD);

    /* Verteidigung: Feinde nahe am Nest -> alle Kaempfer dorthin */
    int fx = -1, fy = -1;
    for (int i = 0; i < AK_MAXE; i++) {
        const ak_e_t* z = &W->e[i];
        if (!z->lebt || z->team == t) continue;
        if (ak_dist(z->x, z->y, n->x * AK_TS + 128, n->y * AK_TS + 128) < 7 * AK_TS) { fx = z->x >> 8; fy = z->y >> 8; break; }
    }
    if (fx >= 0) {
        for (int i = 0; i < AK_MAXE; i++) {
            ak_e_t* e = &W->e[i];
            if (e->lebt && e->team == t && e->typ != U_ARB && e->bef == B_IDLE) ak_befehl_gehe(W, i, fx, fy, 1);
        }
    }
    /* Angriffswelle */
    if (W->tick >= n->ki_naechste && sold + major >= n->ki_welle && W->nest[gegner].hp > 0) {
        int k = 0, ox, oy;
        for (int i = 0; i < AK_MAXE; i++) {
            ak_e_t* e = &W->e[i];
            if (!e->lebt || e->team != t || e->typ == U_ARB) continue;
            ak_spirale(W, W->nest[gegner].x, W->nest[gegner].y, k++ % 30 + 1, &ox, &oy);
            ak_befehl_gehe(W, i, ox, oy, 1);
        }
        n->ki_naechste = W->tick + n->ki_intervall;
        if (n->ki_welle < 24) n->ki_welle += 2;
    }
}

/* ───────── Welt ───────── */
static void ak_blob(ak_welt_t* W, int cx, int cy, int r, int typ) {
    for (int dy = -r; dy <= r; dy++) for (int dx = -r; dx <= r; dx++) {
        int x = cx + dx, y = cy + dy;
        if ((unsigned)x >= AK_W || (unsigned)y >= AK_H) continue;
        if (dx * dx + dy * dy > r * r + ak_zuf(W, 2)) continue;
        W->ter[y * AK_W + x] = (uint8_t)typ;
    }
}
static int ak_weit_vom_nest(const ak_welt_t* W, int x, int y, int tiles) {
    return ak_abs(x - W->nest[0].x) + ak_abs(y - W->nest[0].y) >= tiles && ak_abs(x - W->nest[1].x) + ak_abs(y - W->nest[1].y) >= tiles;
}
static void ak_tier_spawn(ak_welt_t* W) {
    for (int v = 0; v < 40; v++) {
        int x = 2 + ak_zuf(W, AK_W - 4), y = 2 + ak_zuf(W, AK_H - 4);
        if (!ak_frei(W, x, y) || !ak_weit_vom_nest(W, x, y, 14)) continue;
        int spinne = W->szen > 0 && ak_zuf(W, 100) < (W->szen == 1 ? 25 : 40);
        int id = ak_spawn(W, 2, spinne ? U_SPINNE : U_KAEFER, x, y);
        if (id >= 0) W->e[id].wait = (int16_t)ak_zuf(W, 60);
        return;
    }
}
static void ak_kn_spawn(ak_welt_t* W, int tx, int ty) {
    ak_knoten_neu(W, tx, ty, 120 + ak_zuf(W, 140));
}

static void ak_neues_spiel(ak_welt_t* W, int szen, uint32_t seed) {
    uint32_t s0 = seed ? seed : 12345u;
    for (int versuch = 0; versuch < 30; versuch++) {
        W->rng = s0 * 2654435761u + (uint32_t)versuch * 977u + 7u; if (!W->rng) W->rng = 1;
        W->szen = szen; W->ende = 0; W->tick = 0; W->uid_next = 0; W->feld_zeit = 0;
        for (int i = 0; i < AK_N; i++) W->ter[i] = T_GRAS;
        for (int i = 0; i < AK_MAXE; i++) W->e[i].lebt = 0;
        for (int i = 0; i < AK_MAXF; i++) W->kn[i].aktiv = 0;
        for (int i = 0; i < AK_FELDER; i++) { W->felder[i].gx = -1; W->felder[i].gy = -1; W->felder[i].stamp = 0; }
        W->nest[0].x = 6;  W->nest[0].y = 18;
        W->nest[1].x = 39; W->nest[1].y = 6;
        int steine = szen == 0 ? 7 : szen == 1 ? 12 : 17;
        for (int i = 0; i < steine; i++) ak_blob(W, 3 + ak_zuf(W, AK_W - 6), 2 + ak_zuf(W, AK_H - 4), 1 + ak_zuf(W, 2), T_STEIN);
        for (int i = 0; i < 3; i++) ak_blob(W, 4 + ak_zuf(W, AK_W - 8), 3 + ak_zuf(W, AK_H - 6), 1 + ak_zuf(W, 2), T_PFUETZE);
        for (int t = 0; t < 2; t++) ak_blob(W, W->nest[t].x, W->nest[t].y, 4, T_GRAS);            /* Nestumgebung frei */
        for (int i = 0; i < 2; i++) {                                                            /* faire Startquellen */
            int ox, oy;
            ak_spirale(W, W->nest[0].x + 4 + i * 2, W->nest[0].y - 5 + i * 5, 0, &ox, &oy); ak_kn_spawn(W, ox, oy);
            ak_spirale(W, W->nest[1].x - 4 - i * 2, W->nest[1].y + 5 - i * 5, 0, &ox, &oy); ak_kn_spawn(W, ox, oy);
        }
        for (int i = 0; i < 4; i++) {
            for (int v = 0; v < 30; v++) {
                int x = 2 + ak_zuf(W, AK_W - 4), y = 2 + ak_zuf(W, AK_H - 4);
                if (ak_frei(W, x, y) && ak_weit_vom_nest(W, x, y, 8)) { ak_kn_spawn(W, x, y); break; }
            }
        }
        /* alles erreichbar? */
        const uint16_t* f = ak_feld(W, W->nest[0].x, W->nest[0].y);
        int ok = f[W->nest[1].y * AK_W + W->nest[1].x] != 0xFFFF;
        for (int i = 0; i < AK_MAXF; i++) if (W->kn[i].aktiv && f[W->kn[i].y * AK_W + W->kn[i].x] == 0xFFFF) ok = 0;
        if (ok) break;
    }
    for (int i = 0; i < AK_FELDER; i++) { W->felder[i].gx = -1; W->felder[i].gy = -1; }
    for (int t = 0; t < 2; t++) {
        ak_nest_t* n = &W->nest[t];
        n->maxhp = n->hp = 1500; n->nahrung = 70; n->frac = 0; n->bonus = 0; n->kammern = 0; n->kammer_t = 0;
        n->q_n = 0; n->q_t = 0; n->cool = 0; n->gesammelt = 0; n->kills = 0;
        W->ki_an[t] = (t == 1);
        int ox, oy;
        for (int k = 0; k < 4; k++) { ak_spirale(W, n->x, n->y, 1 + k, &ox, &oy); ak_spawn(W, t, U_ARB, ox, oy); }
        for (int k = 0; k < 2; k++) { ak_spirale(W, n->x, n->y, 6 + k, &ox, &oy); ak_spawn(W, t, U_SOLD, ox, oy); }
    }
    ak_nest_t* g = &W->nest[1];
    static const int ARB[3] = { 5, 7, 9 }, WELLE[3] = { 4, 6, 8 }, IV[3] = { 3000, 2200, 1600 }, FIRST[3] = { 3600, 2800, 2200 };
    static const int BONUS[3] = { 0, 5, 14 }, MAJOR[3] = { 6000, 3600, 2400 };
    g->ki_arb = ARB[szen]; g->ki_welle = WELLE[szen]; g->ki_intervall = IV[szen]; g->ki_naechste = FIRST[szen];
    g->bonus = BONUS[szen]; g->ki_major_ab = MAJOR[szen];
    W->nest[0].ki_arb = 6; W->nest[0].ki_welle = 6; W->nest[0].ki_intervall = 2400; W->nest[0].ki_naechste = 2000; W->nest[0].ki_major_ab = 3000;
    W->tiere_soll = szen == 0 ? 4 : szen == 1 ? 6 : 8;
    for (int i = 0; i < W->tiere_soll; i++) ak_tier_spawn(W);
    W->tiere_t = 1800; W->kn_t = 1200;
}

static void ak_schritt(ak_welt_t* W) {
    if (W->ende) return;
    W->tick++;
    for (int i = 0; i < AK_MAXE; i++) {
        ak_e_t* e = &W->e[i];
        if (!e->lebt) continue;
        if (e->cool > 0) e->cool--;
        if (e->typ >= U_KAEFER) ak_tier(W, i);
        else if (e->typ == U_ARB) ak_arbeiterin(W, i);
        else ak_kaempfer(W, i);
    }
    ak_nest_schritt(W, 0);
    ak_nest_schritt(W, 1);
    for (int t = 0; t < 2; t++) if (W->ki_an[t] && (W->tick % 10) == (t * 5)) ak_ki(W, t);
    if (--W->tiere_t <= 0) {
        W->tiere_t = 1800;
        int n = 0;
        for (int i = 0; i < AK_MAXE; i++) if (W->e[i].lebt && W->e[i].team == 2) n++;
        if (n < W->tiere_soll) ak_tier_spawn(W);
    }
    if (--W->kn_t <= 0) {
        W->kn_t = 1200;
        int n = 0;
        for (int i = 0; i < AK_MAXF; i++) if (W->kn[i].aktiv) n++;
        if (n < 6) for (int v = 0; v < 30; v++) {
            int x = 2 + ak_zuf(W, AK_W - 4), y = 2 + ak_zuf(W, AK_H - 4);
            if (ak_frei(W, x, y)) { ak_kn_spawn(W, x, y); break; }
        }
    }
}

/* Eigene Einheit unter (px,py) in Teilpixeln, im Umkreis r; -1 = keine */
static int ak_einheit_bei(const ak_welt_t* W, int px, int py, int team, int r) {
    int best = -1, bd = r;
    for (int i = 0; i < AK_MAXE; i++) {
        const ak_e_t* e = &W->e[i];
        if (!e->lebt || (team >= 0 && e->team != team)) continue;
        int d = ak_dist(e->x, e->y, px, py);
        if (d <= bd) { bd = d; best = i; }
    }
    return best;
}
/* Nahrungsquelle auf Kachel (oder daneben); -1 = keine */
static int ak_knoten_bei(const ak_welt_t* W, int px, int py, int r) {
    int best = -1, bd = r;
    for (int i = 0; i < AK_MAXF; i++) {
        if (!W->kn[i].aktiv) continue;
        int d = ak_dist(W->kn[i].x * AK_TS + 128, W->kn[i].y * AK_TS + 128, px, py);
        if (d <= bd) { bd = d; best = i; }
    }
    return best;
}

#endif
