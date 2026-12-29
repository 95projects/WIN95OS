/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
/*
 * rtskern.h — Spielkern fuer "Kommandant" (Echtzeitstrategie mit fliessender Wirtschaft; header-only,
 * ohne OS-Abhaengigkeit, am PC getestet: tools/rts_test.c).
 *
 * Regeln in Kurzform:
 *   - Jede Seite hat einen Kommandanten (ACU). Stirbt er, ist das Spiel verloren.
 *   - Zwei Rohstoffe: Masse (Extraktoren auf Massepunkten) und Energie (Kraftwerke). Bauen/Produzieren
 *     verbraucht beides STETIG waehrend des Baus; fehlt etwas, bauen ALLE Bauenden entsprechend langsamer.
 *   - Ingenieure/ACU bauen Gebaeude, helfen bei Gebaeuden und Fabriken (assist). Fabriken bauen Einheiten.
 *   - Einheiten: Ingenieur, Bot, Panzer, Artillerie (Land), Kampfhubschrauber (Luft), Mech (Experimentell).
 *   - Wegfindung: Flussfelder (Breitensuche vom Ziel aus), je Ziel einmal berechnet und geteilt.
 * Alles ganzzahlig. Position in Teilpixeln: 256 = eine Kachel. Schrittzeit fest 20 Schritte/s -> deterministisch.
 */
#ifndef RTSKERN_H
#define RTSKERN_H
#include <stdint.h>

#define RK_W      96
#define RK_H      96
#define RK_N      (RK_W * RK_H)
#define RK_TS     256
#define RK_MAXE   420
#define RK_MAXSPOT 40
#define RK_FELDER 12
#define RK_HZ     20
#define RK_WARTE  5
#define RK_LIMIT  70              /* Einheiten je Seite */
#define RK_NFX    96
#define RK_CAP_M  (5000 * 256)
#define RK_CAP_E  (12000 * 256)

enum { T_GRAS, T_FELS, T_WASSER };
enum { K_ACU, K_ING, K_BOT, K_PANZER, K_ART, K_GUNSHIP, K_MECH,      /* beweglich */
       K_MEX, K_KRAFT, K_LANDF, K_LUFTF, K_TOR, K_TURM, K_N };         /* Gebaeude  */
enum { C_IDLE, C_MOVE, C_ATTMOVE, C_ATTACK, C_BAU };
#define RK_IST_BAU(k) ((k) >= K_MEX)

typedef struct {
    int16_t hp, speed, reich, schaden, takt, radius, kost_m, kost_e, zeit, bp;
    int8_t fp, sicht;
    uint8_t luft;
} rk_stat_t;

/*            hp   spd reich  dmg takt rad   m    e   zeit bp  fp sicht luft */
static const rk_stat_t RK_ST[K_N] = {
    /* ACU     */ {1800, 23, 1280, 20, 10, 110,   0,    0,    0, 12, 0, 9, 0},
    /* Ing     */ {  90, 20,    0,  0,  0,  70,  15,   25,   60,  6, 0, 8, 0},
    /* Bot     */ { 110, 38, 1024,  7, 10,  60,  20,   30,   50,  0, 0, 8, 0},
    /* Panzer  */ { 330, 26, 1280, 12, 10,  90,  45,   70,  160,  0, 0, 8, 0},
    /* Art     */ { 150, 15, 3584, 40, 40,  90,  70,  120,  220,  0, 0,10, 0},
    /* Gunship */ { 230, 58, 1024,  9,  6,  90,  80,  140,  240,  0, 0, 9, 1},
    /* Mech    */ {6500, 14, 1792, 60, 12, 200, 650, 2200, 3600,  0, 0, 9, 0},
    /* Mex     */ { 250,  0,    0,  0,  0,   0,  30,   40,  100,  0, 1, 4, 0},
    /* Kraft   */ { 300,  0,    0,  0,  0,   0,  25,   30,  100,  0, 2, 4, 0},
    /* Landf   */ { 700,  0,    0,  0,  0,   0,  80,  120,  300, 10, 3, 5, 0},
    /* Luftf   */ { 700,  0,    0,  0,  0,   0, 100,  180,  360, 10, 3, 5, 0},
    /* Tor     */ {1800,  0,    0,  0,  0,   0, 900, 2500, 4000, 15, 4, 6, 0},
    /* Turm    */ { 600,  0, 1792, 18, 12,   0,  45,   60,  160,  0, 1, 8, 0},
};
static const char* const RK_NAME[K_N] = {
    "Kommandant", "Ingenieur", "Bot", "Panzer", "Artillerie", "Kampfheli", "Mech",
    "Massenextraktor", "Kraftwerk", "Landfabrik", "Luftfabrik", "Experimentaltor", "Geschuetzturm" };
static const char* const RK_KURZ[K_N] = {
    "ACU", "Ing", "Bot", "Panzer", "Art", "Heli", "Mech", "Extr", "Kraft", "LFab", "AFab", "Tor", "Turm" };

#define RK_BRAUCH(k) ((int32_t)RK_ST[k].zeit * 20 * 256)       /* Bauarbeit gesamt */

typedef struct {
    uint8_t used, team, kind, cmd;
    uint8_t arr, dir, qn, baut;
    uint8_t agg, pad8;
    int16_t hp, tgt, at, cd;
    int32_t x, y, zx, zy;
    int32_t prog, uprog;
    int32_t rx, ry;
    uint8_t q[RK_WARTE];
} rk_ent_t;

typedef struct { int32_t x1, y1, x2, y2; int16_t life; uint8_t team, art; } rk_fx_t;
typedef struct { int welle; uint32_t next; int prod; int rate; int fak; } rk_ki_t;

typedef struct {
    uint8_t ter[RK_H][RK_W];
    uint8_t occ[RK_H][RK_W];
    uint8_t reg[RK_H][RK_W];
    int nspot;
    int16_t sx[RK_MAXSPOT], sy[RK_MAXSPOT], sent[RK_MAXSPOT];
    rk_ent_t e[RK_MAXE];
    int32_t stock_m[2], stock_e[2];
    int32_t sek_im[2], sek_ie[2], sek_um[2], sek_ue[2];     /* Anzeige: je Sekunde (Masse/Energie, ganze Einheiten) */
    int32_t acc_im[2], acc_ie[2], acc_um[2], acc_ue[2];
    int pop[2];
    uint32_t t, rnd;
    int ende;                          /* 0 laeuft, 1 Spieler gewinnt, 2 Spieler verliert */
    int startx[2], starty[2];
    rk_fx_t fx[RK_NFX];
    int fxn;
    uint16_t feld[RK_FELDER][RK_N];
    int16_t ftx[RK_FELDER], fty[RK_FELDER];
    uint32_t fgen_slot[RK_FELDER], fgen;
    int fnext, bfs_frei;
    uint16_t q[RK_N];
    uint8_t ki_an[2];
    rk_ki_t ki[2];
    int rate[2];                       /* Einkommen in Prozent */
    int szen;
    /* Forschung (Kommandant 3D): bei forschen == 0 ohne jede Wirkung, alles bleibt 0 */
    uint8_t forschen;
    uint8_t stufe[2][5];
    int fpunkte[2], fp_zeit[2], verluste[2], verl_gezaehlt[2];
    int schild[2];
} rk_welt_t;

/* Forschung: je zwei Stufen. Punkte kommen mit der Zeit und je zwei zerstoerten Gegnern. */
enum { RF_WAFFEN, RF_PANZERUNG, RF_ANTRIEB, RF_WIRTSCHAFT, RF_SCHILD, RF_N };
static const char* const RF_NAME[RF_N] = { "Waffen", "Panzerung", "Antrieb", "Wirtschaft", "Schild" };
static const int RF_KOSTEN[2] = { 10, 22 };
#define RF_SCHILD_JE 600

/* ───────── Hilfen ───────── */
static void rk_zero(void* p, uint32_t n) { uint8_t* b = (uint8_t*)p; while (n--) *b++ = 0; }
static inline uint32_t rk_rand(rk_welt_t* w) { uint32_t x = w->rnd; x ^= x << 13; x ^= x >> 17; x ^= x << 5; w->rnd = x; return x; }
static inline int32_t rk_isqrt(uint32_t v) {
    uint32_t r = 0, b = 1u << 30;
    while (b > v) b >>= 2;
    while (b) { if (v >= r + b) { v -= r + b; r = (r >> 1) + b; } else r >>= 1; b >>= 2; }
    return (int32_t)r;
}
static inline int32_t rk_dist(int32_t dx, int32_t dy) { return rk_isqrt((uint32_t)(dx * dx + dy * dy)); }
static inline int rk_abs(int v) { return v < 0 ? -v : v; }
static inline int rk_blk(const rk_welt_t* w, int x, int y) {
    if ((unsigned)x >= RK_W || (unsigned)y >= RK_H) return 1;
    return w->ter[y][x] != T_GRAS || w->occ[y][x];
}
static inline int rk_fertig(const rk_ent_t* e) { return !RK_IST_BAU(e->kind) || e->prog >= RK_BRAUCH(e->kind); }
static inline int rk_beweglich(int k) { return k < K_MEX; }

static int rk_spot_bei(const rk_welt_t* w, int x, int y) {
    for (int i = 0; i < w->nspot; i++) if (w->sx[i] == x && w->sy[i] == y) return i;
    return -1;
}
static int rk_spot_nah(const rk_welt_t* w, int tx, int ty, int maxd, int nur_frei) {
    int best = -1, bd = maxd * maxd + 1;
    for (int i = 0; i < w->nspot; i++) {
        if (nur_frei && w->sent[i] >= 0) continue;
        int dx = w->sx[i] - tx, dy = w->sy[i] - ty, d = dx * dx + dy * dy;
        if (d < bd) { bd = d; best = i; }
    }
    return best;
}

static void rk_fx(rk_welt_t* w, int32_t x1, int32_t y1, int32_t x2, int32_t y2, int team, int art, int life) {
    rk_fx_t* f = &w->fx[w->fxn++ % RK_NFX];
    f->x1 = x1; f->y1 = y1; f->x2 = x2; f->y2 = y2; f->team = (uint8_t)team; f->art = (uint8_t)art; f->life = (int16_t)life;
}

/* ───────── Karte ───────── */
static void rk_region_berechnen(rk_welt_t* w) {
    for (int y = 0; y < RK_H; y++) for (int x = 0; x < RK_W; x++) w->reg[y][x] = 0;
    int id = 0;
    for (int y = 0; y < RK_H; y++) for (int x = 0; x < RK_W; x++) {
        if (w->ter[y][x] != T_GRAS || w->reg[y][x]) continue;
        if (id < 250) id++;
        int qh = 0, qt = 0;
        w->q[qt++] = (uint16_t)(y * RK_W + x); w->reg[y][x] = (uint8_t)id;
        while (qh < qt) {
            int c = w->q[qh++], cx = c % RK_W, cy = c / RK_W;
            static const int dx4[4] = { 1, -1, 0, 0 }, dy4[4] = { 0, 0, 1, -1 };
            for (int k = 0; k < 4; k++) {
                int nx = cx + dx4[k], ny = cy + dy4[k];
                if ((unsigned)nx >= RK_W || (unsigned)ny >= RK_H) continue;
                if (w->ter[ny][nx] != T_GRAS || w->reg[ny][nx]) continue;
                w->reg[ny][nx] = (uint8_t)id; w->q[qt++] = (uint16_t)(ny * RK_W + nx);
            }
        }
    }
}

static void rk_karte_schneise(rk_welt_t* w, int x0, int y0, int x1, int y1) {
    int n = rk_abs(x1 - x0) > rk_abs(y1 - y0) ? rk_abs(x1 - x0) : rk_abs(y1 - y0);
    if (n == 0) n = 1;
    for (int i = 0; i <= n; i++) {
        int x = x0 + (x1 - x0) * i / n, y = y0 + (y1 - y0) * i / n;
        for (int dy = -1; dy <= 1; dy++) for (int dx = -1; dx <= 1; dx++) {
            int xx = x + dx, yy = y + dy;
            if (xx >= 2 && xx < RK_W - 2 && yy >= 2 && yy < RK_H - 2) {
                w->ter[yy][xx] = T_GRAS;
                w->ter[RK_H - 1 - yy][RK_W - 1 - xx] = T_GRAS;      /* gleichzeitig die gespiegelte Zelle -> exakt punktsymmetrisch */
            }
        }
    }
}

static void rk_karte(rk_welt_t* w) {
    uint8_t* t = &w->ter[0][0];
    for (int i = 0; i < RK_N / 2; i++) {
        int r = (int)(rk_rand(w) % 100);
        t[i] = (uint8_t)(r < 32 ? T_FELS : T_GRAS);
        t[RK_N - 1 - i] = t[i];
    }
    static uint8_t tmp[RK_N];
    for (int runde = 0; runde < 3; runde++) {
        for (int y = 0; y < RK_H; y++) for (int x = 0; x < RK_W; x++) {
            int fels = 0, wasser = 0;
            for (int dy = -1; dy <= 1; dy++) for (int dx = -1; dx <= 1; dx++) {
                if (!dx && !dy) continue;
                int xx = x + dx, yy = y + dy;
                if ((unsigned)xx >= RK_W || (unsigned)yy >= RK_H) { fels++; continue; }
                if (w->ter[yy][xx] == T_FELS) fels++; else if (w->ter[yy][xx] == T_WASSER) wasser++;
            }
            uint8_t v = w->ter[y][x];
            if (fels >= 5) v = T_FELS; else if (wasser >= 5) v = T_WASSER; else if (fels <= 2 && wasser <= 2) v = T_GRAS;
            tmp[y * RK_W + x] = v;
        }
        for (int i = 0; i < RK_N; i++) t[i] = tmp[i];
    }
    /* Seen: runde Flecken, punktgespiegelt */
    for (int l = 0; l < 7; l++) {
        int cx = 8 + (int)(rk_rand(w) % (RK_W - 16)), cy = 8 + (int)(rk_rand(w) % (RK_H / 2)), r = 2 + (int)(rk_rand(w) % 4);
        for (int dy = -r; dy <= r; dy++) for (int dx = -r; dx <= r; dx++) {
            if (dx * dx + dy * dy > r * r + 1) continue;
            int x = cx + dx, y = cy + dy;
            if ((unsigned)x >= RK_W || (unsigned)y >= RK_H) continue;
            w->ter[y][x] = T_WASSER; w->ter[RK_H - 1 - y][RK_W - 1 - x] = T_WASSER;
        }
    }
    for (int y = 0; y < RK_H; y++) for (int x = 0; x < RK_W; x++)
        if (x < 2 || y < 2 || x >= RK_W - 2 || y >= RK_H - 2) w->ter[y][x] = T_FELS;
    w->startx[0] = 16; w->starty[0] = RK_H - 17;
    w->startx[1] = RK_W - 1 - 16; w->starty[1] = RK_H - 1 - (RK_H - 17);
    for (int s = 0; s < 2; s++)
        for (int dy = -9; dy <= 9; dy++) for (int dx = -9; dx <= 9; dx++)
            if (dx * dx + dy * dy <= 81) w->ter[w->starty[s] + dy][w->startx[s] + dx] = T_GRAS;
    int wx = 24 + (int)(rk_rand(w) % 48), wy = 24 + (int)(rk_rand(w) % 48);
    int mx = RK_W - 1 - wx, my = RK_H - 1 - wy;
    rk_karte_schneise(w, w->startx[0], w->starty[0], wx, wy);
    rk_karte_schneise(w, wx, wy, 47, 47);
    rk_karte_schneise(w, 48, 48, mx, my);
    rk_karte_schneise(w, mx, my, w->startx[1], w->starty[1]);
    rk_karte_schneise(w, 47, 47, 48, 48);
    rk_region_berechnen(w);
    /* Massepunkte */
    w->nspot = 0;
    int reg0 = w->reg[w->starty[0]][w->startx[0]];
    for (int pass = 0; pass < 2; pass++) {
        int want = pass == 0 ? 7 : 6, got = 0;
        for (int tries = 0; tries < 1500 && got < want; tries++) {
            int x, y;
            if (pass == 0) { x = w->startx[0] + (int)(rk_rand(w) % 25) - 12; y = w->starty[0] + (int)(rk_rand(w) % 25) - 12; }
            else { x = 8 + (int)(rk_rand(w) % (RK_W - 16)); y = 8 + (int)(rk_rand(w) % (RK_H - 16)); }
            if ((unsigned)x >= RK_W || (unsigned)y >= RK_H) continue;
            if (w->ter[y][x] != T_GRAS || w->reg[y][x] != reg0) continue;
            int d0 = rk_dist((x - w->startx[0]) * 256, (y - w->starty[0]) * 256) / 256;
            int d1 = rk_dist((x - w->startx[1]) * 256, (y - w->starty[1]) * 256) / 256;
            if (pass == 0 && (d0 < 4 || d0 > 13)) continue;
            if (pass == 1 && (d0 < 18 || d1 < 18)) continue;
            int ok = 1, mxx = RK_W - 1 - x, myy = RK_H - 1 - y;
            if (mxx == x && myy == y) ok = 0;
            for (int i = 0; i < w->nspot && ok; i++) {
                if (rk_abs(w->sx[i] - x) < 4 && rk_abs(w->sy[i] - y) < 4) ok = 0;
                if (rk_abs(w->sx[i] - mxx) < 4 && rk_abs(w->sy[i] - myy) < 4) ok = 0;
            }
            if (rk_abs(x - mxx) < 4 && rk_abs(y - myy) < 4) ok = 0;
            if (!ok || w->nspot + 2 > RK_MAXSPOT) continue;
            w->sx[w->nspot] = (int16_t)x; w->sy[w->nspot] = (int16_t)y; w->sent[w->nspot++] = -1;
            w->sx[w->nspot] = (int16_t)mxx; w->sy[w->nspot] = (int16_t)myy; w->sent[w->nspot++] = -1;
            got++;
        }
    }
}

/* ───────── Entitaeten ───────── */
static int rk_neu(rk_welt_t* w, int team, int kind, int32_t x, int32_t y) {
    for (int i = 0; i < RK_MAXE; i++) if (!w->e[i].used) {
        rk_ent_t* e = &w->e[i];
        rk_zero(e, sizeof *e);
        e->used = 1; e->team = (uint8_t)team; e->kind = (uint8_t)kind;
        e->x = x; e->y = y; e->zx = x; e->zy = y; e->rx = x; e->ry = y;
        e->hp = RK_ST[kind].hp; e->tgt = -1; e->at = -1;
        return i;
    }
    return -1;
}
static int rk_acu(const rk_welt_t* w, int team) {
    for (int i = 0; i < RK_MAXE; i++) if (w->e[i].used && w->e[i].team == team && w->e[i].kind == K_ACU) return i;
    return -1;
}
static int rk_zaehle(const rk_welt_t* w, int team, int kind, int auch_unfertig) {
    int n = 0;
    for (int i = 0; i < RK_MAXE; i++) {
        const rk_ent_t* e = &w->e[i];
        if (e->used && e->team == team && e->kind == kind && (auch_unfertig || rk_fertig(e))) n++;
    }
    return n;
}

static void rk_schaden(rk_welt_t* w, int i, int dmg);

static inline int rk_tempo(const rk_welt_t* w, const rk_ent_t* u) { return RK_ST[u->kind].speed * (100 + 15 * w->stufe[u->team][RF_ANTRIEB]) / 100; }

static int rk_forsche(rk_welt_t* w, int t, int was) {
    if (!w->forschen || (unsigned)was >= RF_N || w->stufe[t][was] >= 2) return 0;
    int k = RF_KOSTEN[w->stufe[t][was]];
    if (w->fpunkte[t] < k) return 0;
    w->fpunkte[t] -= k; w->stufe[t][was]++;
    if (was == RF_SCHILD) w->schild[t] = RF_SCHILD_JE * w->stufe[t][was];
    return 1;
}
static void rk_forsch_schritt(rk_welt_t* w) {
    for (int t = 0; t < 2; t++) {
        int takt = 6 * RK_HZ * 100 / (w->rate[t] > 0 ? w->rate[t] : 100);
        if (++w->fp_zeit[t] >= takt) { w->fp_zeit[t] = 0; w->fpunkte[t]++; }
        while (w->verluste[1 - t] - w->verl_gezaehlt[t] >= 2) { w->verl_gezaehlt[t] += 2; w->fpunkte[t]++; }
        int voll = RF_SCHILD_JE * w->stufe[t][RF_SCHILD];
        if (w->schild[t] < voll && w->t % 2 == 0) w->schild[t]++;           /* 10 Punkte je Sekunde */
    }
    if (w->t % (RK_HZ * 5) == 0 && w->ki_an[1]) {
        static const int folge[RF_N] = { RF_WAFFEN, RF_WIRTSCHAFT, RF_PANZERUNG, RF_ANTRIEB, RF_SCHILD };
        for (int st = 0; st < 2; st++) for (int i = 0; i < RF_N; i++)
            if (w->stufe[1][folge[i]] == st) { rk_forsche(w, 1, folge[i]); return; }     /* der Reihe nach, sparen statt springen */
    }
}

static void rk_tot(rk_welt_t* w, int i) {
    rk_ent_t* e = &w->e[i];
    if (!e->used) return;
    rk_fx(w, e->x, e->y, e->x, e->y, e->team, 1, 8);
    w->verluste[e->team]++;
    if (e->kind == K_ACU && !w->ende) w->ende = e->team == 0 ? 2 : 1;
    if (RK_IST_BAU(e->kind)) {
        int fp = RK_ST[e->kind].fp, tx = (e->x - fp * 128) / 256, ty = (e->y - fp * 128) / 256;
        for (int yy = 0; yy < fp; yy++) for (int xx = 0; xx < fp; xx++) w->occ[ty + yy][tx + xx] = 0;
        for (int s = 0; s < w->nspot; s++) if (w->sent[s] == i) w->sent[s] = -1;
        w->fgen++;
    }
    e->used = 0;
}
static void rk_schaden(rk_welt_t* w, int i, int dmg) {
    rk_ent_t* e = &w->e[i];
    if (!e->used) return;
    if (w->stufe[e->team][RF_PANZERUNG]) { dmg = dmg * (100 - 15 * w->stufe[e->team][RF_PANZERUNG]) / 100; if (dmg < 1) dmg = 1; }
    if (e->kind == K_ACU && w->schild[e->team] > 0) {
        int a = dmg < w->schild[e->team] ? dmg : w->schild[e->team];
        w->schild[e->team] -= a; dmg -= a;
    }
    e->hp = (int16_t)(e->hp - dmg);
    if (e->hp <= 0) rk_tot(w, i);
}

/* Gebaeude platzieren: (tx,ty) = obere linke Kachel. rand = freier Rand um das Gebaeude (KI: 1). */
static int rk_platz_ok(const rk_welt_t* w, int kind, int tx, int ty, int rand) {
    int fp = RK_ST[kind].fp;
    if (kind == K_MEX) { int s = rk_spot_bei(w, tx, ty); return s >= 0 && w->sent[s] < 0 && !w->occ[ty][tx]; }
    for (int yy = ty; yy < ty + fp; yy++) for (int xx = tx; xx < tx + fp; xx++) {
        if ((unsigned)xx >= RK_W || (unsigned)yy >= RK_H) return 0;
        if (w->ter[yy][xx] != T_GRAS || w->occ[yy][xx] || rk_spot_bei(w, xx, yy) >= 0) return 0;
    }
    for (int yy = ty - rand; yy < ty + fp + rand; yy++) for (int xx = tx - rand; xx < tx + fp + rand; xx++)
        if ((unsigned)xx < RK_W && (unsigned)yy < RK_H && w->occ[yy][xx]) return 0;
    return 1;
}

/* Bodeneinheiten, die in der Grundflaeche eines neuen Gebaeudes stehen, auf die naechste freie Kachel schieben */
static void rk_verdraenge(rk_welt_t* w, int tx, int ty, int fp) {
    for (int i = 0; i < RK_MAXE; i++) {
        rk_ent_t* e = &w->e[i];
        if (!e->used || !rk_beweglich(e->kind) || RK_ST[e->kind].luft) continue;
        int cx = e->x >> 8, cy = e->y >> 8;
        if (cx < tx || cx >= tx + fp || cy < ty || cy >= ty + fp) continue;
        for (int r = 1; r <= fp + 4; r++) {
            int ok = 0;
            for (int dy = -r; dy <= r && !ok; dy++) for (int dx = -r; dx <= r && !ok; dx++) {
                if (rk_abs(dx) != r && rk_abs(dy) != r) continue;
                int nx = cx + dx, ny = cy + dy;
                if (nx >= tx && nx < tx + fp && ny >= ty && ny < ty + fp) continue;
                if (rk_blk(w, nx, ny)) continue;
                e->x = nx * 256 + 128; e->y = ny * 256 + 128; ok = 1;
            }
            if (ok) break;
        }
    }
}

static int rk_bau_setzen(rk_welt_t* w, int team, int kind, int tx, int ty) {
    int fp = RK_ST[kind].fp;
    int i = rk_neu(w, team, kind, tx * 256 + fp * 128, ty * 256 + fp * 128);
    if (i < 0) return -1;
    rk_ent_t* e = &w->e[i];
    e->hp = (int16_t)(RK_ST[kind].hp / 10);
    for (int yy = 0; yy < fp; yy++) for (int xx = 0; xx < fp; xx++) w->occ[ty + yy][tx + xx] = 1;
    rk_verdraenge(w, tx, ty, fp);
    if (kind == K_MEX) { int s = rk_spot_bei(w, tx, ty); if (s >= 0) w->sent[s] = (int16_t)i; }
    w->fgen++;
    return i;
}

/* ───────── Wegfindung (Flussfelder) ───────── */
static uint16_t* rk_feld(rk_welt_t* w, int tx, int ty) {
    if (tx < 0) tx = 0; if (ty < 0) ty = 0; if (tx >= RK_W) tx = RK_W - 1; if (ty >= RK_H) ty = RK_H - 1;
    for (int s = 0; s < RK_FELDER; s++)
        if (w->fgen_slot[s] == w->fgen && w->ftx[s] == tx && w->fty[s] == ty) return w->feld[s];
    if (w->bfs_frei <= 0) return 0;          /* Rechenbudget dieses Schritts aufgebraucht: Einheit wartet kurz */
    w->bfs_frei--;
    int s = w->fnext; w->fnext = (s + 1) % RK_FELDER;
    uint16_t* d = w->feld[s];
    for (int i = 0; i < RK_N; i++) d[i] = 0xFFFF;
    int qh = 0, qt = 0;
    d[ty * RK_W + tx] = 0; w->q[qt++] = (uint16_t)(ty * RK_W + tx);
    while (qh < qt) {
        int c = w->q[qh++], cx = c % RK_W, cy = c / RK_W, dc = d[c];
        for (int dy = -1; dy <= 1; dy++) for (int dx = -1; dx <= 1; dx++) {
            if (!dx && !dy) continue;
            int nx = cx + dx, ny = cy + dy;
            if (rk_blk(w, nx, ny) || d[ny * RK_W + nx] != 0xFFFF) continue;
            if (dx && dy && (rk_blk(w, cx + dx, cy) || rk_blk(w, cx, cy + dy))) continue;
            d[ny * RK_W + nx] = (uint16_t)(dc + 1); w->q[qt++] = (uint16_t)(ny * RK_W + nx);
        }
    }
    w->fgen_slot[s] = w->fgen; w->ftx[s] = (int16_t)tx; w->fty[s] = (int16_t)ty;
    return d;
}

static void rk_richtung(rk_ent_t* u, int32_t dx, int32_t dy) {
    if (!dx && !dy) return;
    int ax = rk_abs(dx), ay = rk_abs(dy), r;
    if (ay * 5 < ax * 2) r = dx > 0 ? 0 : 4;
    else if (ax * 5 < ay * 2) r = dy > 0 ? 2 : 6;
    else if (dx > 0) r = dy > 0 ? 1 : 7;
    else r = dy > 0 ? 3 : 5;
    u->dir = (uint8_t)r;                  /* 0=O 1=SO 2=S 3=SW 4=W 5=NW 6=N 7=NO */
}

static void rk_schritt_zu(rk_ent_t* u, int32_t px, int32_t py, int speed) {
    int32_t dx = px - u->x, dy = py - u->y, d = rk_dist(dx, dy);
    if (d <= speed) { u->x = px; u->y = py; }
    else { u->x += (int32_t)((int64_t)dx * speed / d); u->y += (int32_t)((int64_t)dy * speed / d); }
    rk_richtung(u, dx, dy);
}

/* Bodeneinheit ein Schritt Richtung Zielkachel. 1 = angekommen, 0 = unterwegs, -1 = kein Weg */
static int rk_gehe(rk_welt_t* w, rk_ent_t* u, int tx, int ty, int arr) {
    uint16_t* d = rk_feld(w, tx, ty);
    if (!d) return 0;
    int cx = u->x >> 8, cy = u->y >> 8;
    if ((unsigned)cx >= RK_W || (unsigned)cy >= RK_H) return -1;
    int dc = d[cy * RK_W + cx];
    if (dc == 0xFFFF) return -1;
    if (dc <= arr) return 1;
    int bx = -1, by = -1, bd = dc;
    for (int dy = -1; dy <= 1; dy++) for (int dx = -1; dx <= 1; dx++) {
        if (!dx && !dy) continue;
        int nx = cx + dx, ny = cy + dy;
        if ((unsigned)nx >= RK_W || (unsigned)ny >= RK_H) continue;
        int nd = d[ny * RK_W + nx];
        if (nd >= bd) continue;
        if (dx && dy && (rk_blk(w, cx + dx, cy) || rk_blk(w, cx, cy + dy))) continue;
        bd = nd; bx = nx; by = ny;
    }
    if (bx < 0) return -1;
    rk_schritt_zu(u, bx * 256 + 128, by * 256 + 128, rk_tempo(w, u));
    return 0;
}

static int rk_fliege(const rk_welt_t* w, rk_ent_t* u, int32_t zx, int32_t zy) {
    int32_t d = rk_dist(zx - u->x, zy - u->y);
    if (d < 96) return 1;
    rk_schritt_zu(u, zx, zy, rk_tempo(w, u));
    return 0;
}

/* Zielkachel zum Anlaufen eines Gebaeudes: freie Kachel am Rand, die der Einheit am naechsten liegt */
static void rk_anlauf(const rk_welt_t* w, const rk_ent_t* a, const rk_ent_t* t, int* ox, int* oy) {
    int fp = RK_ST[t->kind].fp, tx = (t->x - fp * 128) / 256, ty = (t->y - fp * 128) / 256;
    int cx = a->x >> 8, cy = a->y >> 8, bd = 1 << 30;
    *ox = t->x >> 8; *oy = t->y >> 8;
    for (int y = ty - 1; y <= ty + fp; y++) for (int x = tx - 1; x <= tx + fp; x++) {
        if (x >= tx && x < tx + fp && y >= ty && y < ty + fp) continue;
        if (rk_blk(w, x, y)) continue;
        int d = (x - cx) * (x - cx) + (y - cy) * (y - cy);
        if (d < bd) { bd = d; *ox = x; *oy = y; }
    }
}

/* ───────── Befehle ───────── */
static void rk_befehl_stopp(rk_welt_t* w, const int* ids, int n) {
    for (int i = 0; i < n; i++) {
        rk_ent_t* e = &w->e[ids[i]];
        if (!e->used || !rk_beweglich(e->kind)) continue;
        e->cmd = C_IDLE; e->tgt = -1; e->agg = 0; e->zx = e->x; e->zy = e->y;
    }
}
static void rk_befehl_bewegen(rk_welt_t* w, const int* ids, int n, int32_t zx, int32_t zy, int att) {
    if (zx < 256) zx = 256; if (zy < 256) zy = 256;
    if (zx > RK_W * 256 - 256) zx = RK_W * 256 - 256;
    if (zy > RK_H * 256 - 256) zy = RK_H * 256 - 256;
    int k = 0;
    for (int i = 0; i < n; i++) {
        rk_ent_t* e = &w->e[ids[i]];
        if (!e->used || !rk_beweglich(e->kind) || RK_ST[e->kind].speed == 0) continue;
        e->cmd = (uint8_t)(att && RK_ST[e->kind].schaden ? C_ATTMOVE : C_MOVE);
        e->agg = 0; e->tgt = -1;
        int a = 1 + rk_isqrt((uint32_t)k); if (a > 7) a = 7;
        e->arr = (uint8_t)a;
        if (RK_ST[e->kind].luft) { e->zx = zx + ((k % 6) - 2) * 384; e->zy = zy + ((k / 6) - 1) * 384; }
        else { e->zx = zx; e->zy = zy; }
        k++;
    }
}
static void rk_befehl_angriff(rk_welt_t* w, const int* ids, int n, int ziel) {
    for (int i = 0; i < n; i++) {
        rk_ent_t* e = &w->e[ids[i]];
        if (!e->used || !rk_beweglich(e->kind) || !RK_ST[e->kind].schaden) continue;
        e->cmd = C_ATTACK; e->tgt = (int16_t)ziel; e->agg = 0; e->arr = 0;
    }
}
static void rk_befehl_assist(rk_welt_t* w, const int* ids, int n, int ziel) {
    for (int i = 0; i < n; i++) {
        rk_ent_t* e = &w->e[ids[i]];
        if (!e->used || !rk_beweglich(e->kind) || RK_ST[e->kind].bp <= 0) continue;
        e->cmd = C_BAU; e->tgt = (int16_t)ziel; e->agg = 0;
    }
}
/* liefert Index+1 der Baustelle, 0 = nicht moeglich */
static int rk_befehl_bauen(rk_welt_t* w, const int* ids, int n, int kind, int tx, int ty, int rand) {
    int first = -1;
    for (int i = 0; i < n; i++) {
        const rk_ent_t* e = &w->e[ids[i]];
        if (e->used && rk_beweglich(e->kind) && RK_ST[e->kind].bp > 0) { first = ids[i]; break; }
    }
    if (first < 0 || !rk_platz_ok(w, kind, tx, ty, rand)) return 0;
    int site = rk_bau_setzen(w, w->e[first].team, kind, tx, ty);
    if (site < 0) return 0;
    rk_befehl_assist(w, ids, n, site);
    return site + 1;
}

static const uint8_t RK_MENU_BAU[6] = { K_MEX, K_KRAFT, K_LANDF, K_LUFTF, K_TURM, K_TOR };
static const uint8_t RK_MENU_LAND[4] = { K_ING, K_BOT, K_PANZER, K_ART };
static int rk_menue_n(int kind) {
    switch (kind) { case K_ACU: case K_ING: return 6; case K_LANDF: return 4; case K_LUFTF: return 1; case K_TOR: return 1; }
    return 0;
}
static int rk_menue(int kind, int i) {
    if (i < 0 || i >= rk_menue_n(kind)) return -1;
    switch (kind) {
        case K_ACU: case K_ING: return RK_MENU_BAU[i];
        case K_LANDF: return RK_MENU_LAND[i];
        case K_LUFTF: return K_GUNSHIP;
        case K_TOR: return K_MECH;
    }
    return -1;
}
static int rk_fabrik_auftrag(rk_welt_t* w, int fi, int kind) {
    rk_ent_t* f = &w->e[fi];
    if (!f->used || !rk_fertig(f) || f->qn >= RK_WARTE) return 0;
    int ok = 0;
    for (int i = 0; i < rk_menue_n(f->kind); i++) if (rk_menue(f->kind, i) == kind) ok = 1;
    if (!ok || rk_menue(f->kind, 0) < K_ING || RK_IST_BAU(kind)) return 0;
    f->q[f->qn++] = (uint8_t)kind;
    return 1;
}
static void rk_fabrik_abbruch(rk_welt_t* w, int fi) {
    rk_ent_t* f = &w->e[fi];
    if (!f->used || f->qn == 0) return;
    if (f->qn == 1 && f->uprog > 0) {
        int k = f->q[0], t = f->team;
        int64_t pm = (int64_t)RK_ST[k].kost_m * 256 * f->uprog / RK_BRAUCH(k);
        int64_t pe = (int64_t)RK_ST[k].kost_e * 256 * f->uprog / RK_BRAUCH(k);
        w->stock_m[t] += (int32_t)pm; w->stock_e[t] += (int32_t)pe;
        f->uprog = 0;
    }
    f->qn--;
}
static void rk_rally(rk_welt_t* w, int fi, int32_t x, int32_t y) { w->e[fi].rx = x; w->e[fi].ry = y; }

/* ───────── Kampf ───────── */
static int32_t rk_abstand(const rk_ent_t* a, const rk_ent_t* t) {
    int32_t d = rk_dist(t->x - a->x, t->y - a->y);
    if (RK_IST_BAU(t->kind)) d -= RK_ST[t->kind].fp * 128;
    return d;
}
static int rk_ziel_suche(const rk_welt_t* w, const rk_ent_t* a, int32_t radius) {
    int best = -1; int32_t bs = 0x7FFFFFFF;
    for (int j = 0; j < RK_MAXE; j++) {
        const rk_ent_t* t = &w->e[j];
        if (!t->used || t->team == a->team) continue;
        int32_t dx = t->x - a->x, dy = t->y - a->y;
        if (dx > radius + 1024 || -dx > radius + 1024 || dy > radius + 1024 || -dy > radius + 1024) continue;
        int32_t d = rk_abstand(a, t);
        if (d > radius) continue;
        int32_t s = d + (RK_IST_BAU(t->kind) ? 768 : 0);
        if (s < bs) { bs = s; best = j; }
    }
    return best;
}
static void rk_feuer(rk_welt_t* w, rk_ent_t* a, int ti) {
    const rk_stat_t* s = &RK_ST[a->kind];
    rk_ent_t* t = &w->e[ti];
    a->cd = s->takt;
    rk_fx(w, a->x, a->y, t->x, t->y, a->team, 0, 2);
    int32_t tx = t->x, ty = t->y; int team = a->team;
    if (a->kind == K_ART) {
        for (int j = 0; j < RK_MAXE; j++) {
            rk_ent_t* o = &w->e[j];
            if (j == ti || !o->used || o->team == team) continue;
            if (rk_dist(o->x - tx, o->y - ty) < 384) rk_schaden(w, j, s->schaden * (100 + 20 * w->stufe[team][RF_WAFFEN]) / 200);
        }
    }
    rk_schaden(w, ti, s->schaden * (100 + 20 * w->stufe[team][RF_WAFFEN]) / 100);
}

/* Ziel fuer Bauhelfer: Rueckgabe 0 = nichts zu tun. *ziel = Entitaet, die den Fortschritt bekommt, *kb = was gebaut wird */
static int rk_arbeit(const rk_welt_t* w, int bi, int* ziel, int* kb) {
    const rk_ent_t* b = &w->e[bi];
    if (!rk_beweglich(b->kind)) {
        if (b->qn > 0 && rk_fertig(b)) { *ziel = bi; *kb = b->q[0]; return 1; }
        return 0;
    }
    if (b->tgt < 0) return 0;
    const rk_ent_t* t = &w->e[b->tgt];
    if (!t->used || t->team != b->team || !RK_IST_BAU(t->kind)) return 0;
    if (!rk_fertig(t)) { *ziel = b->tgt; *kb = t->kind; return 1; }
    if (t->qn > 0) { *ziel = b->tgt; *kb = t->q[0]; return 1; }
    return 0;
}

static int rk_spawn(rk_welt_t* w, int fi) {
    rk_ent_t* f = &w->e[fi];
    if (w->pop[f->team] >= RK_LIMIT) return 0;
    int kind = f->q[0], fp = RK_ST[f->kind].fp;
    int tx = (f->x - fp * 128) / 256, ty = (f->y - fp * 128) / 256;
    int px = -1, py = -1, off = (int)(rk_rand(w) % 8);
    int ring = 2 * (fp + 2) * 2;
    for (int k = 0; k < ring * 2 && px < 0; k++) {
        int idx = (k + off) % (fp + 2) , side = ((k + off) / (fp + 2)) % 4, x, y;
        switch (side) {
            case 0: x = tx - 1 + idx; y = ty - 1; break;
            case 1: x = tx + fp; y = ty - 1 + idx; break;
            case 2: x = tx + fp - idx; y = ty + fp; break;
            default: x = tx - 1; y = ty + fp - idx; break;
        }
        if (!rk_blk(w, x, y)) { px = x; py = y; }
    }
    if (px < 0) return 0;
    int ni = rk_neu(w, f->team, kind, px * 256 + 128, py * 256 + 128);
    if (ni < 0) return 0;
    for (int k = 0; k < f->qn - 1; k++) f->q[k] = f->q[k + 1];
    f->qn--; f->uprog = 0;
    if (rk_dist(f->rx - f->x, f->ry - f->y) > 3 * 256) { int id = ni; rk_befehl_bewegen(w, &id, 1, f->rx, f->ry, 0); }
    return 1;
}

/* ───────── Wirtschaft ───────── */
static void rk_wirtschaft(rk_welt_t* w) {
    int32_t im[2] = { 0, 0 }, ie[2] = { 0, 0 };
    for (int i = 0; i < RK_MAXE; i++) {
        const rk_ent_t* e = &w->e[i];
        if (!e->used || !rk_fertig(e)) continue;
        if (e->kind == K_MEX) im[e->team] += 26;
        else if (e->kind == K_KRAFT) ie[e->team] += 320;
        else if (e->kind == K_ACU) { im[e->team] += 13; ie[e->team] += 128; }
    }
    for (int t = 0; t < 2; t++) {
        int satz = w->rate[t] + 15 * w->stufe[t][RF_WIRTSCHAFT];
        im[t] = im[t] * satz / 100; ie[t] = ie[t] * satz / 100;
        w->stock_m[t] += im[t]; w->stock_e[t] += ie[t];
        w->acc_im[t] += im[t]; w->acc_ie[t] += ie[t];
    }
    int64_t dm[2] = { 0, 0 }, de[2] = { 0, 0 };
    for (int i = 0; i < RK_MAXE; i++) {
        rk_ent_t* b = &w->e[i];
        if (!b->used || !b->baut) continue;
        int zi, kb;
        if (!rk_arbeit(w, i, &zi, &kb)) { b->baut = 0; continue; }
        int bp = RK_ST[b->kind].bp, z = RK_ST[kb].zeit * 20;
        dm[b->team] += (int64_t)RK_ST[kb].kost_m * 256 * bp / z;
        de[b->team] += (int64_t)RK_ST[kb].kost_e * 256 * bp / z;
    }
    int s256[2];
    for (int t = 0; t < 2; t++) {
        int s = 256;
        if (dm[t] > 0 && w->stock_m[t] < dm[t]) s = (int)((int64_t)w->stock_m[t] * 256 / dm[t]);
        if (de[t] > 0 && w->stock_e[t] < de[t]) { int s2 = (int)((int64_t)w->stock_e[t] * 256 / de[t]); if (s2 < s) s = s2; }
        if (s < 0) s = 0;
        s256[t] = s;
    }
    for (int i = 0; i < RK_MAXE; i++) {
        rk_ent_t* b = &w->e[i];
        if (!b->used || !b->baut) continue;
        int zi, kb;
        if (!rk_arbeit(w, i, &zi, &kb)) continue;
        int t = b->team, s = s256[t], bp = RK_ST[b->kind].bp, z = RK_ST[kb].zeit * 20;
        int32_t pm = (int32_t)((int64_t)RK_ST[kb].kost_m * 256 * bp / z * s >> 8);
        int32_t pe = (int32_t)((int64_t)RK_ST[kb].kost_e * 256 * bp / z * s >> 8);
        w->stock_m[t] -= pm; w->stock_e[t] -= pe;
        w->acc_um[t] += pm; w->acc_ue[t] += pe;
        rk_ent_t* ze = &w->e[zi];
        int32_t add = bp * s, need = RK_BRAUCH(kb);
        if (RK_IST_BAU(ze->kind) && !rk_fertig(ze)) {
            int32_t alt = ze->prog;
            ze->prog += add; if (ze->prog > need) ze->prog = need;
            /* Leben waechst mit dem Baufortschritt: von 10 % auf 100 %; Differenz der absoluten Werte -> keine Rundungsverluste */
            int32_t h0 = RK_ST[ze->kind].hp / 10, hm = RK_ST[ze->kind].hp - h0;
            int32_t dh = (int32_t)((int64_t)hm * ze->prog / need) - (int32_t)((int64_t)hm * alt / need);
            ze->hp = (int16_t)(ze->hp + dh); if (ze->hp > RK_ST[ze->kind].hp) ze->hp = RK_ST[ze->kind].hp;
        } else {
            ze->uprog += add;
            if (ze->uprog >= need) { ze->uprog = need; rk_spawn(w, zi); }
        }
    }
    for (int t = 0; t < 2; t++) {
        if (w->stock_m[t] > RK_CAP_M) w->stock_m[t] = RK_CAP_M; if (w->stock_m[t] < 0) w->stock_m[t] = 0;
        if (w->stock_e[t] > RK_CAP_E) w->stock_e[t] = RK_CAP_E; if (w->stock_e[t] < 0) w->stock_e[t] = 0;
    }
    if (w->t % RK_HZ == 0) {
        for (int t = 0; t < 2; t++) {
            w->sek_im[t] = w->acc_im[t] / 256; w->sek_ie[t] = w->acc_ie[t] / 256;
            w->sek_um[t] = w->acc_um[t] / 256; w->sek_ue[t] = w->acc_ue[t] / 256;
            w->acc_im[t] = w->acc_ie[t] = w->acc_um[t] = w->acc_ue[t] = 0;
        }
    }
}

/* ───────── Einheiten ───────── */
static void rk_einheit(rk_welt_t* w, int i) {
    rk_ent_t* a = &w->e[i];
    const rk_stat_t* s = &RK_ST[a->kind];
    if (a->cd > 0) a->cd--;
    if (a->kind == K_ACU && w->t % RK_HZ == 0 && a->hp < s->hp) a->hp++;
    int bewegt = 0;

    /* Bauen / Assistieren */
    if (a->cmd == C_BAU) {
        int zi, kb;
        if (!rk_arbeit(w, i, &zi, &kb)) { a->cmd = C_IDLE; a->tgt = -1; }
        else {
            const rk_ent_t* t = &w->e[zi];
            int32_t d = rk_dist(t->x - a->x, t->y - a->y);
            if (d <= RK_ST[t->kind].fp * 128 + 2 * 256 + 128) a->baut = 1;
            else if (s->luft) rk_fliege(w, a, t->x, t->y);
            else { int ax, ay; rk_anlauf(w, a, t, &ax, &ay);
                if (rk_gehe(w, a, ax, ay, 0) < 0) { a->cmd = C_IDLE; a->tgt = -1; } }
            bewegt = 1;
        }
        if (a->cmd == C_BAU) return;
    }
    if (s->schaden == 0) {
        if (a->cmd == C_MOVE || a->cmd == C_ATTMOVE) {
            int r = s->luft ? rk_fliege(w, a, a->zx, a->zy) : rk_gehe(w, a, a->zx >> 8, a->zy >> 8, a->arr);
            if (r != 0) a->cmd = C_IDLE;
        }
        (void)bewegt;
        return;
    }
    /* Ziel bestimmen */
    int t = -1;
    int32_t radius = s->reich;
    if (a->cmd == C_ATTMOVE || (a->cmd == C_IDLE && a->agg)) radius = (int32_t)s->sicht * 256;
    if (radius < s->reich) radius = s->reich;
    if (a->cmd == C_ATTACK) {
        const rk_ent_t* o = a->tgt >= 0 ? &w->e[a->tgt] : 0;
        if (o && o->used && o->team != a->team) t = a->tgt; else { a->cmd = C_IDLE; a->tgt = -1; }
    } else {
        if (a->at >= 0) {
            const rk_ent_t* o = &w->e[a->at];
            if (o->used && o->team != a->team && rk_abstand(a, o) <= radius + 128) t = a->at;
        }
        if (t < 0 && ((w->t + (uint32_t)i) & 3) == 0) t = rk_ziel_suche(w, a, radius);
        a->at = (int16_t)t;
    }
    int in_reich = 0;
    if (t >= 0) in_reich = rk_abstand(a, &w->e[t]) <= s->reich;
    if (t >= 0 && in_reich && a->cd == 0) { rk_feuer(w, a, t); if (!w->e[i].used) return; }

    /* Bewegung */
    if (a->cmd == C_MOVE) {
        int r = s->luft ? rk_fliege(w, a, a->zx, a->zy) : rk_gehe(w, a, a->zx >> 8, a->zy >> 8, a->arr);
        if (r != 0) a->cmd = C_IDLE;
    } else if (t >= 0 && !in_reich && (a->cmd == C_ATTACK || a->cmd == C_ATTMOVE || (a->cmd == C_IDLE && a->agg))) {
        const rk_ent_t* o = &w->e[t];
        int ax = o->x >> 8, ay = o->y >> 8;
        if (!s->luft && RK_IST_BAU(o->kind)) rk_anlauf(w, a, o, &ax, &ay);
        int r = s->luft ? rk_fliege(w, a, o->x, o->y) : rk_gehe(w, a, ax, ay, 0);
        if (r < 0 && a->cmd == C_ATTACK) { a->cmd = C_IDLE; a->tgt = -1; }
    } else if (t < 0 && a->cmd == C_ATTMOVE) {
        int r = s->luft ? rk_fliege(w, a, a->zx, a->zy) : rk_gehe(w, a, a->zx >> 8, a->zy >> 8, a->arr);
        if (r != 0) { a->cmd = C_IDLE; a->agg = 1; }
    }
}

static void rk_trennen(rk_welt_t* w) {
    for (int i = 0; i < RK_MAXE; i++) {
        rk_ent_t* a = &w->e[i];
        if (!a->used || !rk_beweglich(a->kind) || RK_ST[a->kind].luft) continue;
        for (int j = i + 1; j < RK_MAXE; j++) {
            rk_ent_t* b = &w->e[j];
            if (!b->used || !rk_beweglich(b->kind) || RK_ST[b->kind].luft) continue;
            int32_t dx = b->x - a->x, dy = b->y - a->y, r = RK_ST[a->kind].radius + RK_ST[b->kind].radius;
            if (dx >= r || -dx >= r || dy >= r || -dy >= r) continue;
            int32_t d = rk_dist(dx, dy);
            if (d >= r) continue;
            int32_t push = (r - d) / 2; if (push > 6) push = 6; if (push < 1) push = 1;
            int32_t ux, uy;
            if (d == 0) { ux = (i & 1) ? 256 : -256; uy = (j & 1) ? 256 : -256; d = 362; }
            else { ux = dx; uy = dy; }
            int32_t mx = (int32_t)((int64_t)ux * push / d), my = (int32_t)((int64_t)uy * push / d);
            if (!rk_blk(w, (a->x - mx) >> 8, (a->y - my) >> 8)) { a->x -= mx; a->y -= my; }
            if (!rk_blk(w, (b->x + mx) >> 8, (b->y + my) >> 8)) { b->x += mx; b->y += my; }
        }
    }
}

/* ───────── KI ───────── */
static int rk_ki_platz(rk_welt_t* w, int tm, int kind, int bx, int by, int* ox, int* oy) {
    int en = 1 - tm, rmin = kind == K_TURM ? 6 : 3;
    int sgx = w->startx[en] > bx ? 1 : -1, sgy = w->starty[en] > by ? 1 : -1;
    int reg = w->reg[by][bx];
    for (int v = 0; v < 400; v++) {
        int dx = (int)(rk_rand(w) % 27) - 13, dy = (int)(rk_rand(w) % 27) - 13;
        if (rk_abs(dx) < rmin && rk_abs(dy) < rmin) continue;
        if (kind == K_TURM) { dx = sgx * rk_abs(dx); dy = sgy * rk_abs(dy); }
        int tx = bx + dx, ty = by + dy;
        if ((unsigned)tx >= RK_W - 4 || (unsigned)ty >= RK_H - 4 || tx < 4 || ty < 4) continue;
        if (w->reg[ty][tx] != reg) continue;
        if (!rk_platz_ok(w, kind, tx, ty, 1)) continue;
        *ox = tx; *oy = ty; return 1;
    }
    return 0;
}

static int rk_ki_wunsch(rk_welt_t* w, int tm, const int* c, int frei_spot, int ts) {
    int mexc = c[K_MEX], krc = c[K_KRAFT], lf = c[K_LANDF], lu = c[K_LUFTF], tr = c[K_TURM], tor = c[K_TOR];
    int kr_soll = 1 + lf + lu + 3 * tor + mexc / 6;
    if (lf == 0) return K_LANDF;
    if (mexc < 3 && frei_spot) return K_MEX;
    if (krc < 2) return K_KRAFT;
    if (mexc < 6 && frei_spot) return K_MEX;
    if (krc < kr_soll) return K_KRAFT;
    if (lf < 2) return K_LANDF;
    if (tr < 2 + w->ki[tm].welle / 2 && tr < 8) return K_TURM;
    if (lu < 1 && mexc >= 6) return K_LUFTF;
    if (frei_spot) return K_MEX;
    if (lf < 3 && mexc >= 8) return K_LANDF;
    if (tor < 1 && mexc >= 8 && ts > 420) return K_TOR;
    if (lu < 2 && mexc >= 10) return K_LUFTF;
    return -1;
}

static void rk_ki_sek(rk_welt_t* w, int tm) {
    rk_ki_t* ki = &w->ki[tm];
    int en = 1 - tm, ts = (int)(w->t / RK_HZ);
    int bx = w->startx[tm], by = w->starty[tm];       /* Basiszentrum bleibt am Startpunkt */
    int c[K_N];
    for (int k = 0; k < K_N; k++) c[k] = rk_zaehle(w, tm, k, 1);
    /* freier Massepunkt in der Naehe */
    int spot = -1;
    {
        int best = 1 << 30, maxd = 26 + ts / 15;
        for (int s = 0; s < w->nspot; s++) {
            if (w->sent[s] >= 0 || w->reg[w->sy[s]][w->sx[s]] != w->reg[by][bx]) continue;
            int dx = w->sx[s] - bx, dy = w->sy[s] - by, d = dx * dx + dy * dy;
            int ex = w->sx[s] - w->startx[en], ey = w->sy[s] - w->starty[en];
            if (d > maxd * maxd || d >= best) continue;
            if (ex * ex + ey * ey < d) continue;          /* nur Punkte, die naeher an der eigenen Basis liegen */
            if (ex * ex + ey * ey < 14 * 14) continue;
            best = d; spot = s;
        }
    }
    /* Bauhelfer verteilen */
    int letzte = -1;
    for (int i = 0; i < RK_MAXE; i++) {
        rk_ent_t* b = &w->e[i];
        if (!b->used || b->team != tm || !rk_beweglich(b->kind) || RK_ST[b->kind].bp <= 0 || b->cmd != C_IDLE) continue;
        int wk = rk_ki_wunsch(w, tm, c, spot >= 0, ts), done = 0;
        if (wk >= 0) {
            int tx, ty, ok = 0;
            if (wk == K_MEX) {
                tx = w->sx[spot]; ty = w->sy[spot];
                int dd = (tx - bx) * (tx - bx) + (ty - by) * (ty - by);
                ok = rk_platz_ok(w, K_MEX, tx, ty, 0) && (b->kind != K_ACU || dd <= 14 * 14);   /* Kommandant bleibt nah an der Basis */
            }
            else ok = rk_ki_platz(w, tm, wk, bx, by, &tx, &ty);
            if (ok && rk_befehl_bauen(w, &i, 1, wk, tx, ty, wk == K_MEX ? 0 : 1)) {
                c[wk]++; done = 1; letzte = b->tgt;
                if (wk == K_MEX) spot = -1;
            }
        }
        if (!done) {
            int ziel = -1, bd = 1 << 30;
            for (int j = 0; j < RK_MAXE; j++) {
                const rk_ent_t* f = &w->e[j];
                if (!f->used || f->team != tm || !RK_IST_BAU(f->kind)) continue;
                int aktiv = !rk_fertig(f) || f->qn > 0;
                if (!aktiv) continue;
                int d = rk_dist(f->x - b->x, f->y - b->y);
                if (d < bd) { bd = d; ziel = j; }
            }
            if (ziel < 0 && letzte >= 0) ziel = letzte;
            if (ziel >= 0 && b->kind != K_ACU) rk_befehl_assist(w, &i, 1, ziel);
        }
    }
    /* Produktion */
    for (int i = 0; i < RK_MAXE; i++) {
        rk_ent_t* f = &w->e[i];
        if (!f->used || f->team != tm || !RK_IST_BAU(f->kind) || !rk_fertig(f) || f->qn >= 2) continue;
        if (f->kind == K_LANDF) {
            if (f->rx == f->x && f->ry == f->y) {
                int dx = w->startx[en] > bx ? 1 : -1, dy = w->starty[en] > by ? 1 : -1;
                int rx = (f->x >> 8) + dx * 7, ry = (f->y >> 8) + dy * 7;
                if (rk_blk(w, rx, ry)) { rx = f->x >> 8; ry = f->y >> 8; }
                rk_rally(w, i, rx * 256 + 128, ry * 256 + 128);
            }
            static const uint8_t folge[8] = { K_PANZER, K_PANZER, K_BOT, K_ART, K_PANZER, K_PANZER, K_BOT, K_ART };
            int ing = rk_zaehle(w, tm, K_ING, 1);
            int k = (ing < 3 + (c[K_MEX] > 6) + (c[K_TOR] > 0) * 2) ? K_ING : folge[ki->prod++ & 7];
            if (w->pop[tm] < RK_LIMIT) rk_fabrik_auftrag(w, i, k);
        } else if (f->kind == K_LUFTF) {
            if (f->rx == f->x && f->ry == f->y) {
                int dx = w->startx[en] > bx ? 1 : -1, dy = w->starty[en] > by ? 1 : -1;
                rk_rally(w, i, ((f->x >> 8) + dx * 6) * 256 + 128, ((f->y >> 8) + dy * 6) * 256 + 128);
            }
            if (w->pop[tm] < RK_LIMIT) rk_fabrik_auftrag(w, i, K_GUNSHIP);
        } else if (f->kind == K_TOR) {
            if (w->pop[tm] < RK_LIMIT) rk_fabrik_auftrag(w, i, K_MECH);
        }
    }
    /* Armee: Verteidigung und Wellen */
    int army = 0; int ids[RK_MAXE], n = 0;
    for (int i = 0; i < RK_MAXE; i++) {
        const rk_ent_t* u = &w->e[i];
        if (!u->used || u->team != tm || !rk_beweglich(u->kind) || u->kind == K_ACU || u->kind == K_ING || !RK_ST[u->kind].schaden) continue;
        if (u->cmd == C_IDLE) { ids[n++] = i; if (!u->agg) army++; }
    }
    int feind = -1, fd = 16 * 256;
    for (int j = 0; j < RK_MAXE; j++) {
        const rk_ent_t* e = &w->e[j];
        if (!e->used || e->team == tm) continue;
        int d = rk_dist(e->x - (bx * 256 + 128), e->y - (by * 256 + 128));
        if (d < fd) { fd = d; feind = j; }
    }
    if (feind >= 0 && n > 0) {
        rk_befehl_bewegen(w, ids, n, w->e[feind].x, w->e[feind].y, 1);
    } else if (n > 0) {
        int ea = rk_acu(w, en);
        int32_t zx = ea >= 0 ? w->e[ea].x : w->startx[en] * 256 + 128, zy = ea >= 0 ? w->e[ea].y : w->starty[en] * 256 + 128;
        int thresh = (6 + ki->welle * 3) * ki->fak / 100; if (thresh > 45) thresh = 45;
        if ((uint32_t)ts * RK_HZ >= ki->next && army >= thresh) {
            rk_befehl_bewegen(w, ids, n, zx, zy, 1);
            ki->welle++;
        } else if (ki->welle > 0) {
            /* schon im Feindgebiet stehende Einheiten ohne sichtbares Ziel: naechstes Feindgebaeude suchen */
            int hunt[RK_MAXE], hn = 0;
            for (int q = 0; q < n; q++) {
                const rk_ent_t* u = &w->e[ids[q]];
                if (!u->agg) continue;
                if (rk_ziel_suche(w, u, RK_ST[u->kind].sicht * 256) >= 0) continue;
                hunt[hn++] = ids[q];
            }
            if (hn > 0) {
                const rk_ent_t* u0 = &w->e[hunt[0]];
                int bj = -1; int32_t bdd = 0x7FFFFFFF;
                for (int j = 0; j < RK_MAXE; j++) {
                    const rk_ent_t* e = &w->e[j];
                    if (!e->used || e->team == tm) continue;
                    int32_t d = rk_dist(e->x - u0->x, e->y - u0->y);
                    if (d < bdd) { bdd = d; bj = j; }
                }
                if (bj >= 0) rk_befehl_bewegen(w, hunt, hn, w->e[bj].x, w->e[bj].y, 1);
            }
        }
    }
}

/* ───────── Schritt / Spielstart ───────── */
static void rk_schritt(rk_welt_t* w) {
    if (w->ende) return;
    w->t++;
    w->bfs_frei = 8;
    w->pop[0] = w->pop[1] = 0;
    for (int i = 0; i < RK_MAXE; i++) {
        rk_ent_t* e = &w->e[i];
        if (!e->used) continue;
        e->baut = 0;
        if (rk_beweglich(e->kind) && e->kind != K_ACU) w->pop[e->team]++;
    }
    for (int i = 0; i < RK_MAXE; i++) {
        rk_ent_t* e = &w->e[i];
        if (!e->used) continue;
        if (rk_beweglich(e->kind)) rk_einheit(w, i);
        else {
            if (e->cd > 0) e->cd--;
            if (rk_fertig(e)) {
                if (e->qn > 0 && w->pop[e->team] < RK_LIMIT) e->baut = 1;
                if (e->kind == K_TURM && RK_ST[K_TURM].schaden) {
                    int t = -1;
                    if (e->at >= 0) { const rk_ent_t* o = &w->e[e->at]; if (o->used && o->team != e->team && rk_abstand(e, o) <= RK_ST[K_TURM].reich) t = e->at; }
                    if (t < 0 && ((w->t + (uint32_t)i) & 3) == 0) t = rk_ziel_suche(w, e, RK_ST[K_TURM].reich);
                    e->at = (int16_t)t;
                    if (t >= 0 && e->cd == 0) rk_feuer(w, e, t);
                }
            }
        }
    }
    rk_trennen(w);
    rk_wirtschaft(w);
    if (w->forschen) rk_forsch_schritt(w);
    for (int i = 0; i < RK_NFX; i++) if (w->fx[i].life > 0) w->fx[i].life--;
    for (int tm = 0; tm < 2; tm++)
        if (w->ki_an[tm] && !w->ende && (w->t + (uint32_t)tm * 7) % RK_HZ == 0) rk_ki_sek(w, tm);
}

typedef struct { uint32_t seed; int rate, fak, erste_welle_s; } rk_szen_t;
static const rk_szen_t RK_SZEN[3] = { { 1337, 55, 220, 480 }, { 2025, 80, 150, 360 }, { 4242, 115, 100, 270 } };
static const char* const RK_SZEN_NAME[3] = { "Erste Front (leicht)", "Gleichstand (normal)", "Eiserne Armee (schwer)" };

static void rk_neues_spiel(rk_welt_t* w, int szen) {
    rk_zero(w, sizeof *w);
    const rk_szen_t* sz = &RK_SZEN[szen % 3];
    w->szen = szen % 3;
    w->rnd = sz->seed * 2654435761u + 12345u; if (!w->rnd) w->rnd = 1;
    w->fgen = 1;
    for (int i = 0; i < RK_MAXSPOT; i++) w->sent[i] = -1;
    rk_karte(w);
    for (int i = 0; i < w->nspot; i++) w->sent[i] = -1;
    for (int t = 0; t < 2; t++) {
        w->stock_m[t] = 300 * 256; w->stock_e[t] = 600 * 256;
        w->rate[t] = 100;
        int sx = w->startx[t] * 256 + 128, sy = w->starty[t] * 256 + 128;
        rk_neu(w, t, K_ACU, sx, sy);
        rk_neu(w, t, K_ING, sx + 3 * 256, sy);
        rk_neu(w, t, K_ING, sx, sy + 3 * 256 * (t ? -1 : 1));
    }
    w->ki_an[1] = 1;
    w->rate[1] = sz->rate;
    w->ki[1].fak = sz->fak; w->ki[1].next = (uint32_t)sz->erste_welle_s * RK_HZ;
    w->ki[0].fak = 100; w->ki[0].next = (uint32_t)sz->erste_welle_s * RK_HZ;
}

#endif
