/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2027 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
/* wwkern.h — Spielkern von "Wuerfelwerk": Welt, Physik, Abbauen/Setzen, Herstellen, Wesen, Tag/Nacht, Speicherformat.
 * Ohne Systemaufrufe, damit er am PC geprueft werden kann (tools/wuerfelwerk_test.c). */
#ifndef WWKERN_H
#define WWKERN_H
#include <stdint.h>

#define WW_B 384
#define WW_H 64
#define WW_T 384
#define WW_N (WW_B * WW_H * WW_T)
#define WW_MEER 18
#define WW_TAG_S 600.0f          /* ein Tag und eine Nacht: 10 Minuten */
#define WW_WESEN 12               /* Ungeheuer (werden nicht gespeichert) */
#define WW_TIERE 40               /* Tiere (werden gespeichert) */
#define WW_DINGE 48               /* herumliegende Sachen */
#define WW_TRUHEN 64
#define WW_OEFEN 32
#define WW_FELDER 512             /* bepflanzte Felder */
#define WW_PFEILE 16
#define WW_SPIELER 4             /* Netzspiel: der Gastgeber und bis zu drei weitere */
#define WW_LAMPEN 256
#define WW_GAESTE 16             /* so viele Gaeste merkt sich eine Welt (Rucksack, Herzen, Standort) */
#define WW_SCHLANGE 8192         /* offene Bloecke fuer Fallen bzw. Fliessen */
#define WW_AENDER 8192           /* geaenderte Bloecke seit dem letzten Abholen (fuer das Netzspiel) */
#define WW_B_SPEICHER (WW_N + 2 * (WW_N / 8))   /* so gross muss w->b sein: Bloecke + zwei Merkbit-Felder */

/* Nummern stehen so in Weltdateien: nur anhaengen, nie umsortieren. */
enum { B_LUFT, B_GRAS, B_ERDE, B_STEIN, B_SAND, B_WASSER, B_STAMM, B_LAUB, B_BRETTER, B_KOHLEERZ, B_EISENERZ, B_GLAS,
       B_WERKBANK, B_BRUCH, B_LAMPE, B_GRUND, B_KIES,
       B_FLUSS1, B_FLUSS7 = B_FLUSS1 + 6,   /* fliessendes Wasser, Hoehe 1..7; B_WASSER ist eine Quelle */
       B_GOLDERZ, B_DIAERZ, B_TRUHE, B_OFEN, B_ACKER, B_WEIZEN1, B_WEIZEN2, B_WEIZEN3,
       B_TUER_X, B_TUER_Z, B_TUER_X_AUF, B_TUER_Z_AUF,      /* Tuer: zwei Felder uebereinander, gleiche Nummer */
       B_ZAUN, B_GATTER_X, B_GATTER_Z, B_GATTER_AUF, B_BETT_FUSS, B_BETT_KOPF,
       B_ANZ,
       I_STOCK = 64, I_KOHLE, I_EISEN, I_APFEL, I_HOLZHACKE, I_STEINHACKE, I_EISENHACKE, I_HOLZSCHWERT, I_STEINSCHWERT,
       I_EISENSCHWERT, I_GOLD, I_DIAMANT, I_DIAHACKE, I_DIASCHWERT, I_GOLDAPFEL, I_EI, I_FEDER, I_WOLLE, I_LEDER,
       I_FLEISCH, I_BRATEN, I_SAMEN, I_WEIZEN, I_BROT, I_FELDHACKE, I_BOGEN, I_PFEIL, I_EIMER, I_MILCH, I_SCHERE,
       I_TUER, I_GATTER, I_BETT,
       I_LEDERHELM, I_LEDERBRUST, I_LEDERHOSE, I_LEDERSTIEFEL,
       I_EISENHELM, I_EISENBRUST, I_EISENHOSE, I_EISENSTIEFEL,
       I_DIAHELM, I_DIABRUST, I_DIAHOSE, I_DIASTIEFEL,
       I_ANZ };

static inline const char* ww_name(int g) {
    static const char* const b[] = { "Luft", "Gras", "Erde", "Stein", "Sand", "Wasser", "Stamm", "Laub", "Bretter", "Kohleerz",
        "Eisenerz", "Glas", "Werkbank", "Bruchstein", "Lampe", "Grundgestein", "Kies" };
    static const char* const n[] = { "Golderz", "Diamanterz", "Truhe", "Ofen", "Acker", "Weizen", "Weizen", "Weizen",
        "Tuer", "Tuer", "Tuer", "Tuer", "Zaun", "Gatter", "Gatter", "Gatter", "Bett", "Bett" };
    static const char* const i[] = { "Stock", "Kohle", "Eisen", "Apfel", "Holzhacke", "Steinhacke", "Eisenhacke",
        "Holzschwert", "Steinschwert", "Eisenschwert", "Gold", "Diamant", "Diamanthacke", "Diamantschwert", "Goldapfel",
        "Ei", "Feder", "Wolle", "Leder", "Rohes Fleisch", "Braten", "Samen", "Korn", "Brot", "Feldhacke", "Bogen", "Pfeil",
        "Eimer", "Milch", "Schere", "Tuer", "Gatter", "Bett", "Lederkappe", "Lederwams", "Lederhose", "Lederstiefel",
        "Eisenhelm", "Brustpanzer", "Beinschienen", "Eisenstiefel", "Diamanthelm", "Diamantpanzer", "Diamanthose",
        "Diamantstiefel" };
    if (g >= I_STOCK && g < I_ANZ) return i[g - I_STOCK];
    if (g >= B_GOLDERZ && g < B_ANZ) return n[g - B_GOLDERZ];
    return g >= 0 && g <= B_KIES ? b[g] : "Wasser";
}

/* Herstellen: a (und b, c) werden verbraucht. Geschmolzen und gebraten wird im Ofen. */
struct ww_rezept { uint8_t raus, n, a, an, b, bn, c, cn, bank; };
static const struct ww_rezept ww_rezepte[] = {
    { B_BRETTER, 4, B_STAMM, 1, 0, 0, 0, 0, 0 }, { I_STOCK, 4, B_BRETTER, 2, 0, 0, 0, 0, 0 },
    { B_WERKBANK, 1, B_BRETTER, 4, 0, 0, 0, 0, 0 }, { I_HOLZHACKE, 1, B_BRETTER, 3, I_STOCK, 2, 0, 0, 1 },
    { I_HOLZSCHWERT, 1, B_BRETTER, 2, I_STOCK, 1, 0, 0, 1 }, { I_STEINHACKE, 1, B_BRUCH, 3, I_STOCK, 2, 0, 0, 1 },
    { I_STEINSCHWERT, 1, B_BRUCH, 2, I_STOCK, 1, 0, 0, 1 }, { B_OFEN, 1, B_BRUCH, 8, 0, 0, 0, 0, 1 },
    { B_TRUHE, 1, B_BRETTER, 8, 0, 0, 0, 0, 1 }, { I_EISENHACKE, 1, I_EISEN, 3, I_STOCK, 2, 0, 0, 1 },
    { I_EISENSCHWERT, 1, I_EISEN, 2, I_STOCK, 1, 0, 0, 1 }, { I_DIAHACKE, 1, I_DIAMANT, 3, I_STOCK, 2, 0, 0, 1 },
    { I_DIASCHWERT, 1, I_DIAMANT, 2, I_STOCK, 1, 0, 0, 1 }, { B_LAMPE, 2, I_KOHLE, 1, I_STOCK, 1, 0, 0, 1 },
    { I_TUER, 1, B_BRETTER, 6, 0, 0, 0, 0, 1 }, { B_ZAUN, 3, B_BRETTER, 2, I_STOCK, 2, 0, 0, 1 },
    { I_GATTER, 1, B_BRETTER, 2, I_STOCK, 4, 0, 0, 1 }, { I_BETT, 1, I_WOLLE, 3, B_BRETTER, 3, 0, 0, 1 },
    { I_FELDHACKE, 1, B_BRETTER, 2, I_STOCK, 2, 0, 0, 1 }, { I_BROT, 1, I_WEIZEN, 3, 0, 0, 0, 0, 0 },
    { I_BOGEN, 1, I_STOCK, 3, I_WOLLE, 1, 0, 0, 1 }, { I_PFEIL, 4, I_STOCK, 1, I_FEDER, 1, B_BRUCH, 1, 1 },
    { I_EIMER, 1, I_EISEN, 3, 0, 0, 0, 0, 1 }, { I_SCHERE, 1, I_EISEN, 2, 0, 0, 0, 0, 1 },
    { I_GOLDAPFEL, 1, I_APFEL, 1, I_GOLD, 4, 0, 0, 1 },
    { I_LEDERHELM, 1, I_LEDER, 5, 0, 0, 0, 0, 1 }, { I_LEDERBRUST, 1, I_LEDER, 8, 0, 0, 0, 0, 1 },
    { I_LEDERHOSE, 1, I_LEDER, 7, 0, 0, 0, 0, 1 }, { I_LEDERSTIEFEL, 1, I_LEDER, 4, 0, 0, 0, 0, 1 },
    { I_EISENHELM, 1, I_EISEN, 5, 0, 0, 0, 0, 1 }, { I_EISENBRUST, 1, I_EISEN, 8, 0, 0, 0, 0, 1 },
    { I_EISENHOSE, 1, I_EISEN, 7, 0, 0, 0, 0, 1 }, { I_EISENSTIEFEL, 1, I_EISEN, 4, 0, 0, 0, 0, 1 },
    { I_DIAHELM, 1, I_DIAMANT, 5, 0, 0, 0, 0, 1 }, { I_DIABRUST, 1, I_DIAMANT, 8, 0, 0, 0, 0, 1 },
    { I_DIAHOSE, 1, I_DIAMANT, 7, 0, 0, 0, 0, 1 }, { I_DIASTIEFEL, 1, I_DIAMANT, 4, 0, 0, 0, 0, 1 } };
#define WW_REZEPTE ((int)(sizeof ww_rezepte / sizeof ww_rezepte[0]))

enum { W_GLIBBER = 1, W_ZOMBIE, W_SKELETT, W_KNALLER, W_MENSCH /* nur zum Zeichnen: Mitspieler */,
       W_HUHN, W_SCHAF, W_KUH, W_SCHWEIN, W_ARTEN };
struct ww_wesen { int art, leben; float x, y, z, vy, schlag_t, treffer_t, lauf_x, lauf_z, denk_t, gier, gang, zuend; };
struct ww_pfeil { int da; float x, y, z, vx, vy, vz, alter; int von, kraft; };   /* von: 0 Skelett, sonst Spieler+1 */
/* Tier: ablage zaehlt bis zur naechsten Gabe, liebe > 0: will Nachwuchs, kind > 0: waechst noch, gehegt: je gefuettert */
struct ww_tier { int art, leben, gehegt; float x, y, z, vy, gier, gang, treffer_t, denk_t, lauf_x, lauf_z, ablage, liebe, pause, kind; };
struct ww_ding { int was, n; float x, y, z, alter; };
struct ww_truhe { int idx; uint16_t inv[I_ANZ]; };                 /* idx = Feld + 1, 0 = frei */
struct ww_ofen { int idx, ein, n_ein, kohle, aus, n_aus; float fort, glut; };
struct ww_feld { int idx; float t; };
/* Spieler, wie die Wesen ihn sehen; Platz 0 = dieser Rechner. schaden sammelt, was der Schritt ausgeteilt hat. */
struct ww_mit { int da; float x, y, z, gier; int schaden, schlaf, hand; };

struct ww_spieler { float x, y, z, gier, neigung, vy; int boden, leben, luft, hunger; float heil_t, luft_t, weh_t, fall_von, schutz_t, hunger_t; };   /* schutz_t: kurz nach dem Wiederkommen */

struct ww_schlange { int q[WW_SCHLANGE]; int kopf, n; };

/* was eine Welt ueber einen Gast behaelt; die Kennung ist eine Zufallszahl vom Rechner des Gastes */
struct ww_rucksack { uint8_t id[8]; float x, y, z, gier; uint16_t inv[I_ANZ]; uint8_t leiste[9], wahl, leben, hunger, ruest[4];
    int bett; };                                                    /* Feld + 1 des eigenen Betts, 0 = keines */
#define WW_RUCK_BYTES (8 + 4 * 4 + 2 * I_ANZ + 9 + 3 + 4 + 4)

struct ww_welt {
    uint8_t* b;                       /* WW_B_SPEICHER Byte */
    uint32_t seed, rng;
    struct ww_spieler s;
    uint16_t inv[I_ANZ];
    uint8_t leiste[9];                /* Gegenstand je Platz, 0 = leer */
    int wahl;
    float zeit;                       /* 0..1, 0 = Sonnenaufgang, 0.5 = Sonnenuntergang */
    int tage, tode;
    struct ww_wesen w[WW_WESEN];
    struct ww_tier tier[WW_TIERE];
    struct ww_ding ding[WW_DINGE];
    struct ww_truhe truhe[WW_TRUHEN];
    struct ww_ofen ofen[WW_OEFEN];
    struct ww_feld feld[WW_FELDER];
    int nfeld;
    uint8_t ruest[4];                 /* getragen: Kopf, Brust, Beine, Fuesse */
    int bett;                         /* Feld + 1, dort wacht man auf */
    float tier_t;
    uint16_t post[WW_SPIELER][I_ANZ];  /* aufgehoben, noch nicht verteilt */
    struct ww_pfeil pfeil[WW_PFEILE];
    struct ww_mit mit[WW_SPIELER];
    float spawn_t, fall_t, fliess_t;
    int lampen[WW_LAMPEN], nlampen;
    float spawn_x, spawn_z;
    int ab_x, ab_y, ab_z; float ab_p; /* laufendes Abbauen, ab_p 0..1 */
    struct ww_schlange fallen, fliessen;
    struct ww_rucksack ruck[WW_GAESTE];  /* aelteste zuerst */
    int nruck;
    int aender[WW_AENDER], naender;
};

/* Ereignisse fuer Ton und Meldungen (Bitmaske) */
#define EV_ABGEBAUT 1
#define EV_GESETZT  2
#define EV_WEH      4
#define EV_TOT      8
#define EV_TREFFER  16
#define EV_BESIEGT  32
#define EV_ESSEN    64
#define EV_KNALL    128
#define EV_SCHUSS   256
#define EV_AUFGEHOBEN 512
#define EV_GESCHLAFEN 1024

static inline float ww_abs(float v) { return v < 0 ? -v : v; }
static inline int ww_floor(float v) { int i = (int)v; return v < (float)i ? i - 1 : i; }
static inline float ww_wurzel(float v) { float r; __asm__("sqrtss %1, %0" : "=x"(r) : "x"(v)); return r; }
/* Sinus als Polynom, keine libm in Win95OS-Programmen */
static inline float ww_sin(float a) {
    const float pi = 3.14159265f;
    a -= (float)ww_floor(a / (2 * pi) + 0.5f) * 2 * pi;
    if (a > pi / 2) a = pi - a; else if (a < -pi / 2) a = -pi - a;
    float q = a * a;
    return a * (1 - q / 6 * (1 - q / 20 * (1 - q / 42 * (1 - q / 72))));
}
static inline float ww_cos(float a) { return ww_sin(a + 1.57079633f); }

static inline uint32_t ww_zufall(struct ww_welt* w) { w->rng ^= w->rng << 13; w->rng ^= w->rng >> 17; w->rng ^= w->rng << 5; return w->rng; }
static inline uint32_t ww_hash(uint32_t s, int x, int y, int z) {
    uint32_t h = s ^ (uint32_t)x * 374761393u ^ (uint32_t)y * 2246822519u ^ (uint32_t)z * 668265263u;
    h = (h ^ (h >> 13)) * 1274126177u;
    return h ^ (h >> 16);
}
/* weiches Rauschen 0..1 */
static inline float ww_rauschen(uint32_t s, float x, float y, float z) {
    int xi = ww_floor(x), yi = ww_floor(y), zi = ww_floor(z);
    float fx = x - (float)xi, fy = y - (float)yi, fz = z - (float)zi, v[8];
    fx = fx * fx * (3 - 2 * fx); fy = fy * fy * (3 - 2 * fy); fz = fz * fz * (3 - 2 * fz);
    for (int i = 0; i < 8; i++) v[i] = (float)(ww_hash(s, xi + (i & 1), yi + ((i >> 1) & 1), zi + (i >> 2)) & 0xFFFF) / 65535.0f;
    for (int i = 0; i < 4; i++) v[i] = v[2 * i] + (v[2 * i + 1] - v[2 * i]) * fx;
    v[0] += (v[1] - v[0]) * fy; v[2] += (v[3] - v[2]) * fy;
    return v[0] + (v[2] - v[0]) * fz;
}

static inline int ww_in(int x, int y, int z) { return (unsigned)x < WW_B && (unsigned)y < WW_H && (unsigned)z < WW_T; }
static inline int ww_idx(int x, int y, int z) { return (y * WW_T + z) * WW_B + x; }
/* ausserhalb: seitlich und unten fest (unsichtbare Wand), oben Luft */
static inline int ww_block(const struct ww_welt* w, int x, int y, int z) {
    if (y >= WW_H) return B_LUFT;
    return ww_in(x, y, z) ? w->b[ww_idx(x, y, z)] : B_GRUND;
}
static inline int ww_wasser(int b) { return b == B_WASSER || (b >= B_FLUSS1 && b <= B_FLUSS7); }
static inline int ww_weizen(int b) { return b >= B_WEIZEN1 && b <= B_WEIZEN3; }
static inline int ww_tuer(int b) { return b >= B_TUER_X && b <= B_TUER_Z_AUF; }
static inline int ww_gatter(int b) { return b >= B_GATTER_X && b <= B_GATTER_AUF; }
/* wie hoch ein Feld im Weg steht (0 = man geht hindurch); Zaun und Gatter sind hoeher als ein Sprung */
static inline float ww_sperre(int b) {
    if (b == B_LUFT || ww_wasser(b) || ww_weizen(b) || b == B_TUER_X_AUF || b == B_TUER_Z_AUF || b == B_GATTER_AUF) return 0;
    if (b == B_BETT_FUSS || b == B_BETT_KOPF) return 0.5625f;
    if (b == B_ZAUN || b == B_GATTER_X || b == B_GATTER_Z) return 1.5f;
    return 1;
}
static inline int ww_fest(int b) { return ww_sperre(b) > 0; }
static inline int ww_faellt(int b) { return b == B_SAND || b == B_KIES; }

static inline uint8_t* ww_merker(const struct ww_welt* w, int nr) { return w->b + WW_N + nr * (WW_N / 8); }
static inline void ww_vormerken(struct ww_welt* w, struct ww_schlange* s, int nr, int idx) {
    uint8_t* m = ww_merker(w, nr);
    if ((m[idx >> 3] >> (idx & 7)) & 1 || s->n >= WW_SCHLANGE) return;
    m[idx >> 3] |= (uint8_t)(1 << (idx & 7));
    s->q[(s->kopf + s->n++) % WW_SCHLANGE] = idx;
}
static inline int ww_holen(struct ww_welt* w, struct ww_schlange* s, int nr) {
    int idx = s->q[s->kopf];
    s->kopf = (s->kopf + 1) % WW_SCHLANGE; s->n--;
    ww_merker(w, nr)[idx >> 3] &= (uint8_t)~(1 << (idx & 7));
    return idx;
}
/* das Feld und seine Nachbarn pruefen lassen */
static inline void ww_wecken(struct ww_welt* w, int x, int y, int z) {
    static const signed char d[7][3] = { {0,0,0}, {1,0,0}, {-1,0,0}, {0,1,0}, {0,-1,0}, {0,0,1}, {0,0,-1} };
    for (int i = 0; i < 7; i++) {
        int nx = x + d[i][0], ny = y + d[i][1], nz = z + d[i][2];
        if (!ww_in(nx, ny, nz)) continue;
        int b = w->b[ww_idx(nx, ny, nz)];
        if (ww_faellt(b)) ww_vormerken(w, &w->fallen, 0, ww_idx(nx, ny, nz));
        else if (ww_wasser(b)) ww_vormerken(w, &w->fliessen, 1, ww_idx(nx, ny, nz));
    }
}

static inline void ww_lampen_suchen(struct ww_welt* w) {
    w->nlampen = 0;
    for (int i = 0; i < WW_N && w->nlampen < WW_LAMPEN; i++) if (w->b[i] == B_LAMPE) w->lampen[w->nlampen++] = i;
}
/* setzt ohne Folgen (Netzspiel: der Gastgeber rechnet Fallen und Fliessen) */
static inline void ww_setze_roh(struct ww_welt* w, int idx, int b) {
    int alt = w->b[idx];
    w->b[idx] = (uint8_t)b;
    if (alt == B_LAMPE && b != B_LAMPE) {
        for (int i = 0; i < w->nlampen; i++) if (w->lampen[i] == idx) { w->lampen[i] = w->lampen[--w->nlampen]; break; }
    } else if (b == B_LAMPE && alt != B_LAMPE && w->nlampen < WW_LAMPEN) w->lampen[w->nlampen++] = idx;
}
static inline void ww_setze_block(struct ww_welt* w, int x, int y, int z, int b) {
    if (!ww_in(x, y, z)) return;
    int idx = ww_idx(x, y, z);
    if (w->b[idx] == b) return;
    ww_setze_roh(w, idx, b);
    if (w->naender < WW_AENDER) w->aender[w->naender++] = idx;
    ww_wecken(w, x, y, z);
}
static inline int ww_oben(const struct ww_welt* w, int x, int z) {
    for (int y = WW_H - 1; y > 0; y--) if (ww_fest(ww_block(w, x, y, z))) return y;
    return 0;
}

static inline void ww_gib(struct ww_welt* w, int gegenstand, int n) {
    if (!gegenstand) return;
    int neu = w->inv[gegenstand] + n;
    w->inv[gegenstand] = (uint16_t)(neu > 999 ? 999 : neu);
    for (int i = 0; i < 9; i++) if (w->leiste[i] == gegenstand) return;
    for (int i = 0; i < 9; i++) if (!w->leiste[i]) { w->leiste[i] = (uint8_t)gegenstand; return; }
}
static inline void ww_nimm(struct ww_welt* w, int gegenstand, int n) {
    w->inv[gegenstand] = (uint16_t)(w->inv[gegenstand] > n ? w->inv[gegenstand] - n : 0);
    if (!w->inv[gegenstand]) for (int i = 0; i < 9; i++) if (w->leiste[i] == gegenstand) w->leiste[i] = 0;
}

/* Gold und Diamanten liegen tief; 0 = keines. Alte Welten bekommen sie beim Laden. */
static inline int ww_edelerz(uint32_t seed, int x, int y, int z) {
    uint32_t r = ww_hash(seed + 8, x / 2, y / 2, z / 2) % 1000;
    return y < 9 && r < 7 ? B_DIAERZ : y < 14 && r >= 7 && r < 19 ? B_GOLDERZ : 0;
}

/* ─── Welt erzeugen ─── */
static inline void ww_tiere_aussetzen(struct ww_welt* w);
static inline void ww_neu(struct ww_welt* w, uint32_t seed) {
    uint8_t* b = w->b;
    for (unsigned i = 0; i < sizeof *w; i++) ((uint8_t*)w)[i] = 0;
    w->b = b; w->seed = seed; w->rng = seed * 2654435761u | 1;
    for (int i = WW_N; i < WW_B_SPEICHER; i++) b[i] = 0;
    for (int z = 0; z < WW_T; z++) for (int x = 0; x < WW_B; x++) {
        float gross = ww_rauschen(seed, x / 46.0f, 0, z / 46.0f), fein = ww_rauschen(seed + 7, x / 13.0f, 0, z / 13.0f);
        float berg = ww_rauschen(seed + 19, x / 60.0f, 0, z / 60.0f);
        float hf = 10 + gross * 17 + fein * 4 + (berg > 0.6f ? (berg - 0.6f) * 34 : 0);
        int h = (int)hf; if (h > WW_H - 10) h = WW_H - 10;
        for (int y = 0; y < WW_H; y++) {
            int t = B_LUFT;
            if (y == 0) t = B_GRUND;
            else if (y < h - 3) t = B_STEIN;
            else if (y < h) t = h <= WW_MEER + 1 ? (fein > 0.62f ? B_KIES : B_SAND) : B_ERDE;
            else if (y == h) t = h <= WW_MEER + 1 ? B_SAND : B_GRAS;
            else if (y <= WW_MEER) t = B_WASSER;
            if (t == B_STEIN) {
                uint32_t r = ww_hash(seed + 3, x / 2, y / 2, z / 2) % 1000;
                if (r < 28) t = B_KOHLEERZ; else if (r < 40 && y < 20) t = B_EISENERZ; else if (r > 975) t = B_KIES;
                else { int e = ww_edelerz(seed, x, y, z); if (e) t = e; }
            }
            /* Hoehlen: nie unter Wasser anschneiden */
            if (t != B_LUFT && t != B_WASSER && t != B_GRUND && y < h - 1 && h > WW_MEER + 2) {
                float a = ww_rauschen(seed + 31, x / 11.0f, y / 7.0f, z / 11.0f), c = ww_rauschen(seed + 47, x / 11.0f, y / 7.0f, z / 11.0f);
                if (ww_abs(a - 0.5f) < 0.07f && ww_abs(c - 0.5f) < 0.09f) t = B_LUFT;
            }
            b[ww_idx(x, y, z)] = (uint8_t)t;
        }
    }
    /* Baeume */
    for (int z = 3; z < WW_T - 3; z++) for (int x = 3; x < WW_B - 3; x++) {
        if (ww_hash(seed + 5, x, 0, z) % 97 != 0) continue;
        int y = ww_oben(w, x, z);
        if (b[ww_idx(x, y, z)] != B_GRAS || y + 8 >= WW_H) continue;
        int h = 4 + (int)(ww_hash(seed + 6, x, 1, z) % 3);
        for (int dy = h - 2; dy <= h + 1; dy++) {
            int r = dy < h ? 2 : 1;
            for (int dz = -r; dz <= r; dz++) for (int dx = -r; dx <= r; dx++) {
                if (ww_abs((float)dx) == r && ww_abs((float)dz) == r && (ww_hash(seed, x + dx, dy, z + dz) & 1)) continue;
                if (b[ww_idx(x + dx, y + dy, z + dz)] == B_LUFT) b[ww_idx(x + dx, y + dy, z + dz)] = B_LAUB;
            }
        }
        for (int dy = 1; dy <= h; dy++) b[ww_idx(x, y + dy, z)] = B_STAMM;
    }
    /* Startplatz: trockenes Gras moeglichst nahe der Mitte, erst mit freiem Platz ringsum (auch fuer Mitspieler daneben) */
    int sx = WW_B / 2, sz = WW_T / 2;
    for (int frei = 1, gefunden = 0; frei >= 0 && !gefunden; frei--)
        for (int r = 0; r < 150 && !gefunden; r++)
            for (int k = 0; k <= 8 * r && !gefunden; k++) {
                int x = WW_B / 2 + (int)(ww_cos(k * 6.2831853f / (8 * r + 1)) * r), z = WW_T / 2 + (int)(ww_sin(k * 6.2831853f / (8 * r + 1)) * r);
                int h = ww_oben(w, x, z);
                if (ww_block(w, x, h, z) != B_GRAS || h <= WW_MEER + 1) continue;
                int gut = 1;
                for (int dz = -3; dz <= 7 && gut && frei; dz++) for (int dx = -3; dx <= 6 && gut; dx++) {
                    int t = ww_oben(w, x + dx, z + dz), b = ww_block(w, x + dx, t, z + dz);
                    gut = b != B_LAUB && b != B_STAMM && t <= h + 1;
                }
                if (gut) { sx = x; sz = z; gefunden = 1; }
            }
    w->spawn_x = sx + 0.5f; w->spawn_z = sz + 0.5f;
    w->s.x = w->spawn_x; w->s.z = w->spawn_z; w->s.y = (float)ww_oben(w, sx, sz) + 1.01f;
    w->s.fall_von = w->s.y; w->s.leben = 20; w->s.luft = 10; w->s.hunger = 20;
    w->zeit = 0.05f;
    ww_lampen_suchen(w);
    ww_tiere_aussetzen(w);
}

/* ─── Kollision ─── */
static inline int ww_frei(const struct ww_welt* w, float x, float y, float z, float r, float h) {
    for (int by = ww_floor(y) - 1; by <= ww_floor(y + h); by++)
        for (int bz = ww_floor(z - r); bz <= ww_floor(z + r); bz++)
            for (int bx = ww_floor(x - r); bx <= ww_floor(x + r); bx++) {
                float s = ww_sperre(ww_block(w, bx, by, bz));
                if (s > 0 && y < (float)by + s && y + h >= (float)by) return 0;
            }
    return 1;
}
/* bewegt um (dx,dy,dz) in kleinen Schritten, achsweise; Rueckgabe Bit0 = unten aufgesetzt, Bit1 = seitlich angestossen */
static inline int ww_bewege(const struct ww_welt* w, float* x, float* y, float* z, float dx, float dy, float dz, float r, float h) {
    int flags = 0, n = 1 + (int)((ww_abs(dx) + ww_abs(dy) + ww_abs(dz)) / 0.2f);
    for (int i = 0; i < n; i++) {
        if (ww_frei(w, *x + dx / n, *y, *z, r, h)) *x += dx / n; else flags |= 2;
        if (ww_frei(w, *x, *y, *z + dz / n, r, h)) *z += dz / n; else flags |= 2;
        if (ww_frei(w, *x, *y + dy / n, *z, r, h)) *y += dy / n;
        else if (dy < 0) {
            flags |= 1;
            /* auf die Oberkante setzen: erst Feldgrenze, sonst halbe Hoehen (Bett, Zaun) */
            float u = (float)ww_floor(*y + dy / n) + 1.001f;
            if (u < *y && ww_frei(w, *x, u, *z, r, h)) *y = u;
            else for (int k = 15; k > 0; k--) { float v = (float)ww_floor(*y) + k / 16.0f + 0.001f;
                if (v < *y && !ww_frei(w, *x, v - 0.05f, *z, r, h) && ww_frei(w, *x, v, *z, r, h)) { *y = v; break; } }
        }
    }
    return flags;
}

#define WW_R 0.3f
#define WW_HOCH 1.7f
#define WW_AUGE 1.55f

static inline void ww_aufwachen(struct ww_welt* w);
static inline int ww_schaden(struct ww_welt* w, int n) {
    if (w->s.schutz_t > 0) return 0;
    struct ww_spieler* s = &w->s;
    s->leben -= n; s->weh_t = 0.4f;
    if (s->leben > 0) return EV_WEH;
    /* Zurueck an den Start oder ans Bett; Gegenstaende bleiben */
    w->tode++; s->leben = 20; s->luft = 10; s->vy = 0; s->hunger = 20; s->hunger_t = 0;
    w->s.schutz_t = 6;
    ww_aufwachen(w);
    if (!w->mit[1].da && !w->mit[2].da && !w->mit[3].da)     /* im Netzspiel bleiben die Wesen fuer die anderen */
        for (int i = 0; i < WW_WESEN; i++) w->w[i].art = 0;
    return EV_WEH | EV_TOT;
}

/* vor/seit: -1..1 */
static inline int ww_spieler_schritt(struct ww_welt* w, float dt, float vor, float seit, int springen, int rennen) {
    if (w->s.schutz_t > 0) w->s.schutz_t -= dt;
    struct ww_spieler* s = &w->s;
    int ev = 0;
    int fuss = ww_block(w, ww_floor(s->x), ww_floor(s->y + 0.4f), ww_floor(s->z));
    int kopf = ww_block(w, ww_floor(s->x), ww_floor(s->y + WW_AUGE), ww_floor(s->z));
    int nass = ww_wasser(fuss);
    float v = nass ? 2.4f : (rennen ? 6.2f : 4.3f);
    float sg = ww_sin(s->gier), cg = ww_cos(s->gier);
    float l = ww_wurzel(vor * vor + seit * seit); if (l > 1) { vor /= l; seit /= l; }
    float dx = (sg * vor + cg * seit) * v * dt, dz = (cg * vor - sg * seit) * v * dt;
    if (nass) {
        s->vy -= 6.0f * dt; if (s->vy < -2.0f) s->vy = -2.0f;
        if (springen) s->vy = 3.0f;
        s->fall_von = s->y;
    } else {
        s->vy -= 22.0f * dt; if (s->vy < -40) s->vy = -40;
        if (springen && s->boden) s->vy = 7.6f;
    }
    int f = ww_bewege(w, &s->x, &s->y, &s->z, dx, s->vy * dt, dz, WW_R, WW_HOCH);
    int war = s->boden;
    s->boden = (f & 1) != 0;
    if (s->vy > 0 && !ww_frei(w, s->x, s->y + 0.05f, s->z, WW_R, WW_HOCH)) s->vy = 0;
    if (s->boden) {
        if (!war && !nass) { int tief = (int)(s->fall_von - s->y - 3.0f); if (tief > 0) ev |= ww_schaden(w, tief * 2); }
        s->vy = 0; s->fall_von = s->y;
    } else if (s->y > s->fall_von) s->fall_von = s->y;
    if (ww_wasser(kopf)) {
        s->luft_t += dt;
        if (s->luft_t >= 1.0f) { s->luft_t = 0; if (s->luft > 0) s->luft--; else ev |= ww_schaden(w, 2); }
    } else { s->luft = 10; s->luft_t = 0; }
    /* Hunger: Zeit zaehlt, Rennen und Springen zaehlen mehr */
    s->hunger_t += dt * (1 + (rennen && (vor || seit) ? 2.0f : 0) + (springen ? 1.0f : 0));
    if (s->hunger_t >= 45.0f) { s->hunger_t = 0; if (s->hunger > 0) s->hunger--; }
    s->heil_t += dt;
    if (s->heil_t >= 6.0f) {
        s->heil_t = 0;
        if (s->hunger >= 14 && s->leben < 20) { s->leben++; s->hunger_t += 9; }
        else if (s->hunger == 0 && s->leben > 1) { s->leben--; s->weh_t = 0.4f; ev |= EV_WEH; }   /* Hunger allein toetet nicht */
    }
    if (s->weh_t > 0) s->weh_t -= dt;
    return ev;
}

/* ─── Blickstrahl ─── */
struct ww_treffer { int block, x, y, z, fx, fy, fz; float t; };   /* f*: Normale der getroffenen Seite */
static inline void ww_richtung(float gier, float neigung, float* dx, float* dy, float* dz) {
    float c = ww_cos(neigung);
    *dx = ww_sin(gier) * c; *dy = ww_sin(neigung); *dz = ww_cos(gier) * c;
}
static inline int ww_strahl(const struct ww_welt* w, float ox, float oy, float oz, float dx, float dy, float dz, float weit, struct ww_treffer* tr, int alles) {
    int x = ww_floor(ox), y = ww_floor(oy), z = ww_floor(oz);
    int sx = dx > 0 ? 1 : -1, sy = dy > 0 ? 1 : -1, sz = dz > 0 ? 1 : -1;
    float ax = dx != 0 ? ww_abs(1 / dx) : 1e9f, ay = dy != 0 ? ww_abs(1 / dy) : 1e9f, az = dz != 0 ? ww_abs(1 / dz) : 1e9f;
    float tx = (dx > 0 ? x + 1 - ox : ox - x) * ax, ty = (dy > 0 ? y + 1 - oy : oy - y) * ay, tz = (dz > 0 ? z + 1 - oz : oz - z) * az;
    for (;;) {
        float t; int fx = 0, fy = 0, fz = 0;
        if (tx < ty && tx < tz) { t = tx; x += sx; tx += ax; fx = -sx; }
        else if (ty < tz)       { t = ty; y += sy; ty += ay; fy = -sy; }
        else                    { t = tz; z += sz; tz += az; fz = -sz; }
        if (t > weit) return 0;
        if (!ww_in(x, y, z)) continue;
        int b = w->b[ww_idx(x, y, z)];
        if (alles ? b != B_LUFT && !ww_wasser(b) : ww_fest(b)) { tr->block = b; tr->x = x; tr->y = y; tr->z = z; tr->fx = fx; tr->fy = fy; tr->fz = fz; tr->t = t; return 1; }
    }
}
static inline int ww_ziel(const struct ww_welt* w, struct ww_treffer* tr) {
    float dx, dy, dz; ww_richtung(w->s.gier, w->s.neigung, &dx, &dy, &dz);
    return ww_strahl(w, w->s.x, w->s.y + WW_AUGE, w->s.z, dx, dy, dz, 5.0f, tr, 1);
}

/* ─── Abbauen und Setzen ─── */
static inline int ww_hacke(int g) { return g == I_HOLZHACKE ? 1 : g == I_STEINHACKE ? 2 : g == I_EISENHACKE ? 3 : g == I_DIAHACKE ? 4 : 0; }
static inline int ww_steinartig(int b) { return b == B_STEIN || b == B_BRUCH || b == B_KOHLEERZ || b == B_EISENERZ || b == B_GOLDERZ || b == B_DIAERZ || b == B_OFEN; }
static inline float ww_dauer(int block, int werkzeug) {
    static const float d[B_ANZ] = { [B_GRAS] = 0.6f, [B_ERDE] = 0.5f, [B_STEIN] = 4, [B_SAND] = 0.5f, [B_STAMM] = 2, [B_LAUB] = 0.25f,
        [B_BRETTER] = 1.5f, [B_KOHLEERZ] = 5, [B_EISENERZ] = 6, [B_GLAS] = 0.4f, [B_WERKBANK] = 1.5f, [B_BRUCH] = 4, [B_LAMPE] = 0.4f,
        [B_KIES] = 0.6f, [B_GOLDERZ] = 6, [B_DIAERZ] = 7, [B_TRUHE] = 1.5f, [B_OFEN] = 4, [B_ACKER] = 0.5f, [B_WEIZEN1] = 0.1f,
        [B_WEIZEN2] = 0.1f, [B_WEIZEN3] = 0.1f, [B_TUER_X] = 1, [B_TUER_Z] = 1, [B_TUER_X_AUF] = 1, [B_TUER_Z_AUF] = 1, [B_ZAUN] = 1,
        [B_GATTER_X] = 1, [B_GATTER_Z] = 1, [B_GATTER_AUF] = 1, [B_BETT_FUSS] = 0.6f, [B_BETT_KOPF] = 0.6f };
    float t = d[block];
    int h = ww_hacke(werkzeug);
    if (ww_steinartig(block) && h) t /= h == 1 ? 3.0f : h == 2 ? 5.0f : h == 3 ? 8.0f : 12.0f;
    return t;
}
/* solange die Abbau-Taste gehalten wird; 1 = der Block in *t ist jetzt fertig abgebaut (noch nicht entfernt) */
static inline int ww_abbau_fortschritt(struct ww_welt* w, float dt, struct ww_treffer* t) {
    if (!ww_ziel(w, t) || t->block == B_GRUND) { w->ab_p = 0; return 0; }
    if (t->x != w->ab_x || t->y != w->ab_y || t->z != w->ab_z) { w->ab_x = t->x; w->ab_y = t->y; w->ab_z = t->z; w->ab_p = 0; }
    w->ab_p += dt / ww_dauer(t->block, w->leiste[w->wahl]);
    if (w->ab_p < 1) return 0;
    w->ab_p = 0;
    return 1;
}
/* steht ein Spieler (Fuesse in px,py,pz) in diesem Feld? */
static inline int ww_im_weg(int x, int y, int z, float px, float py, float pz) {
    return x + 1 > px - 0.3f && x < px + 0.3f && z + 1 > pz - 0.3f && z < pz + 0.3f && y + 1 > py && y < py + 1.7f;
}

/* ─── Herstellen ─── */
static inline int ww_bank_nah(const struct ww_welt* w) {
    for (int dy = -3; dy <= 3; dy++) for (int dz = -4; dz <= 4; dz++) for (int dx = -4; dx <= 4; dx++)
        if (ww_block(w, (int)w->s.x + dx, (int)w->s.y + dy, (int)w->s.z + dz) == B_WERKBANK) return 1;
    return 0;
}
/* 0 = geht, 1 = Material fehlt, 2 = Werkbank fehlt */
static inline int ww_kann(const struct ww_welt* w, int i) {
    const struct ww_rezept* r = &ww_rezepte[i];
    if (w->inv[r->a] < r->an || (r->bn && w->inv[r->b] < r->bn) || (r->cn && w->inv[r->c] < r->cn)) return 1;
    return r->bank && !ww_bank_nah(w) ? 2 : 0;
}
static inline int ww_herstellen(struct ww_welt* w, int i) {
    if (i < 0 || i >= WW_REZEPTE || ww_kann(w, i)) return 0;
    const struct ww_rezept* r = &ww_rezepte[i];
    ww_nimm(w, r->a, r->an); if (r->bn) ww_nimm(w, r->b, r->bn); if (r->cn) ww_nimm(w, r->c, r->cn);
    ww_gib(w, r->raus, r->n);
    return 1;
}

/* ─── Tag, Nacht, Wesen ─── */
static inline float ww_helligkeit(float zeit) {
    float h = ww_sin(zeit * 6.2831853f) * 2.5f + 0.5f;
    if (h < 0) h = 0;
    if (h > 1) h = 1;
    return 0.22f + 0.78f * h;
}
static inline int ww_nacht(const struct ww_welt* w) { return w->zeit > 0.52f && w->zeit < 0.98f; }
static inline float ww_breite(int art) { return art == W_GLIBBER ? 0.4f : art == W_KNALLER ? 0.36f : 0.3f; }
static inline float ww_hoehe(int art) { return art == W_GLIBBER ? 0.7f : art == W_KNALLER ? 1.25f : 1.75f; }

/* ─── Fallende Bloecke: ein Feld je Schritt ─── */
static inline void ww_fall_schritt(struct ww_welt* w) {
    for (int n = w->fallen.n; n > 0; n--) {
        int idx = ww_holen(w, &w->fallen, 0);
        int x = idx % WW_B, z = (idx / WW_B) % WW_T, y = idx / (WW_B * WW_T), b = w->b[idx];
        if (!ww_faellt(b) || y < 1 || ww_fest(ww_block(w, x, y - 1, z))) continue;
        ww_setze_block(w, x, y, z, B_LUFT);
        ww_setze_block(w, x, y - 1, z, b);
    }
}
/* ─── Wasser: Quelle = Hoehe 8, fliessend 1..7 ─── */
static inline int ww_pegel(int b) { return b == B_WASSER ? 8 : b >= B_FLUSS1 && b <= B_FLUSS7 ? b - B_FLUSS1 + 1 : 0; }
static inline void ww_fliess_schritt(struct ww_welt* w) {
    static const signed char d[4][2] = { {1,0}, {-1,0}, {0,1}, {0,-1} };
    for (int n = w->fliessen.n; n > 0; n--) {
        int idx = ww_holen(w, &w->fliessen, 1);
        int x = idx % WW_B, z = (idx / WW_B) % WW_T, y = idx / (WW_B * WW_T), b = w->b[idx], l = ww_pegel(b);
        if (!l) continue;
        int unten = y > 0 ? w->b[ww_idx(x, y - 1, z)] : B_GRUND;
        if (b != B_WASSER) {
            /* woher kommt Nachschub? */
            int neu = ww_wasser(ww_block(w, x, y + 1, z)) ? 7 : 0, quellen = 0;
            for (int i = 0; i < 4; i++) {
                int nb = ww_block(w, x + d[i][0], y, z + d[i][1]), nl = ww_pegel(nb);
                quellen += nb == B_WASSER;
                if (nl - 1 > neu) neu = nl - 1;
            }
            if (quellen >= 2 && (ww_fest(unten) || unten == B_WASSER)) { ww_setze_block(w, x, y, z, B_WASSER); continue; }
            if (neu != l) { ww_setze_block(w, x, y, z, neu ? B_FLUSS1 + neu - 1 : B_LUFT); continue; }
        }
        if (unten == B_LUFT) { ww_setze_block(w, x, y - 1, z, B_FLUSS7); continue; }
        if (!ww_fest(unten) && unten != B_WASSER) continue;       /* faellt: nicht seitlich ausbreiten */
        if (l < 2) continue;
        for (int i = 0; i < 4; i++) {
            int nx = x + d[i][0], nz = z + d[i][1], nl = l - 1;
            if (!ww_in(nx, y, nz)) continue;
            int nb = w->b[ww_idx(nx, y, nz)];
            if (nl > 7) nl = 7;
            if (nb == B_LUFT || (nb >= B_FLUSS1 && ww_wasser(nb) && ww_pegel(nb) < nl)) ww_setze_block(w, nx, y, nz, B_FLUSS1 + nl - 1);
        }
    }
}
/* nach dem Laden: alles vormerken, was noch in Bewegung ist */
static inline void ww_bewegtes_suchen(struct ww_welt* w) {
    for (int i = WW_B * WW_T; i < WW_N; i++) {
        int b = w->b[i];
        if (b >= B_FLUSS1 && b <= B_FLUSS7) ww_vormerken(w, &w->fliessen, 1, i);
        else if (ww_faellt(b) && !ww_fest(w->b[i - WW_B * WW_T])) ww_vormerken(w, &w->fallen, 0, i);
    }
}

/* ─── Explosion des Knallers ─── */
#define WW_KNALL_R 3
static inline void ww_knall(struct ww_welt* w, float x, float y, float z) {
    for (int dy = -WW_KNALL_R; dy <= WW_KNALL_R; dy++) for (int dz = -WW_KNALL_R; dz <= WW_KNALL_R; dz++) for (int dx = -WW_KNALL_R; dx <= WW_KNALL_R; dx++) {
        if (dx * dx + dy * dy + dz * dz > WW_KNALL_R * WW_KNALL_R + 1) continue;
        int bx = ww_floor(x) + dx, by = ww_floor(y + 0.5f) + dy, bz = ww_floor(z) + dz;
        int b = ww_block(w, bx, by, bz);
        if (by > 0 && b != B_LUFT && !ww_wasser(b) && b != B_GRUND && b != B_TRUHE && b != B_OFEN) ww_setze_block(w, bx, by, bz, B_LUFT);   /* Truhen und Oefen halten */
    }
    for (int i = 0; i < WW_SPIELER; i++) {
        if (!w->mit[i].da) continue;
        float ex = w->mit[i].x - x, ey = w->mit[i].y - y, ez = w->mit[i].z - z, d = ww_wurzel(ex * ex + ey * ey + ez * ez);
        if (d < 5) w->mit[i].schaden += (int)(14 * (1 - d / 5)) + 1;
    }
}

/* ─── Wesen ─── */
static inline void ww_spawnen(struct ww_welt* w) {
    int i, n[6] = { 0 };
    for (i = 0; i < WW_WESEN; i++) n[w->w[i].art]++;
    int art = 0;
    if (ww_nacht(w)) {
        static const int hoechstens[6] = { 0, 0, 4, 3, 2, 0 };
        int a = W_ZOMBIE + (int)(ww_zufall(w) % 3);
        if (n[a] < hoechstens[a]) art = a;
    } else if (n[W_GLIBBER] < 2) art = W_GLIBBER;
    if (!art) return;
    for (i = 0; i < WW_WESEN && w->w[i].art; i++) {}
    if (i == WW_WESEN) return;
    int wer = (int)(ww_zufall(w) % WW_SPIELER); if (!w->mit[wer].da) wer = 0;
    float a = (ww_zufall(w) % 628) / 100.0f, d = 14 + ww_zufall(w) % 12;
    int x = (int)(w->mit[wer].x + ww_cos(a) * d), z = (int)(w->mit[wer].z + ww_sin(a) * d);
    if (x < 1 || z < 1 || x >= WW_B - 1 || z >= WW_T - 1) return;
    int y = ww_oben(w, x, z);
    if (ww_wasser(ww_block(w, x, y + 1, z))) return;
    for (int l = 0; l < w->nlampen; l++) {          /* Lampen halten die Nachtwesen fern */
        int p = w->lampen[l], lx = p % WW_B, lz = (p / WW_B) % WW_T;
        if (art != W_GLIBBER && (lx - x) * (lx - x) + (lz - z) * (lz - z) < 100) return;
    }
    struct ww_wesen* e = &w->w[i];
    for (unsigned k = 0; k < sizeof *e; k++) ((uint8_t*)e)[k] = 0;
    e->art = art; e->x = x + 0.5f; e->y = y + 1.01f; e->z = z + 0.5f;
    e->leben = art == W_GLIBBER ? 6 : art == W_ZOMBIE ? 14 : art == W_SKELETT ? 10 : 12;
}

/* Winkel wie bei ww_richtung: 0 = +z */
static inline float ww_winkel(float x, float z) {
    float ax = ww_abs(x), az = ww_abs(z);
    float t = (ax < az ? ax / (az + 1e-6f) : az / (ax + 1e-6f));
    float a = t * (0.7854f + 0.273f * (1 - t));
    if (ax > az) a = 1.5708f - a;
    if (z < 0) a = 3.14159265f - a;
    return x < 0 ? -a : a;
}
static inline int ww_sicht(const struct ww_welt* w, float x, float y, float z, float zx, float zy, float zz) {
    float dx = zx - x, dy = zy - y, dz = zz - z, l = ww_wurzel(dx * dx + dy * dy + dz * dz);
    struct ww_treffer t;
    return l < 0.01f || !ww_strahl(w, x, y, z, dx / l, dy / l, dz / l, l, &t, 0);
}
static inline int ww_schiessen(struct ww_welt* w, const struct ww_wesen* e, const struct ww_mit* m) {
    for (int i = 0; i < WW_PFEILE; i++) {
        struct ww_pfeil* p = &w->pfeil[i];
        if (p->da) continue;
        float ex = m->x - e->x, ey = m->y + 1.1f - (e->y + 1.4f), ez = m->z - e->z, l = ww_wurzel(ex * ex + ey * ey + ez * ez) + 0.001f;
        float t = l / 18.0f;
        p->da = 1; p->von = 0; p->kraft = 3; p->alter = 0; p->x = e->x; p->y = e->y + 1.4f; p->z = e->z;
        p->vx = ex / t; p->vy = ey / t + 4.0f * t; p->vz = ez / t;       /* Schwerkraft 8 ausgleichen */
        return 1;
    }
    return 0;
}
static inline void ww_pfeil_trifft(struct ww_welt* w, struct ww_pfeil* p);
static inline void ww_pfeil_schritt(struct ww_welt* w, float dt) {
    for (int i = 0; i < WW_PFEILE; i++) {
        struct ww_pfeil* p = &w->pfeil[i];
        if (!p->da) continue;
        p->alter += dt; p->vy -= 8.0f * dt;
        for (int k = 0; k < 4 && p->da; k++) {
            p->x += p->vx * dt / 4; p->y += p->vy * dt / 4; p->z += p->vz * dt / 4;
            if (p->alter > 3 || p->y < 0 || ww_fest(ww_block(w, ww_floor(p->x), ww_floor(p->y), ww_floor(p->z)))) p->da = 0;
            if (p->da && p->von) ww_pfeil_trifft(w, p);
            for (int j = 0; j < WW_SPIELER && p->da && !p->von; j++) {
                const struct ww_mit* m = &w->mit[j];
                if (m->da && ww_abs(p->x - m->x) < 0.4f && ww_abs(p->z - m->z) < 0.4f && p->y > m->y && p->y < m->y + 1.8f) {
                    w->mit[j].schaden += p->kraft; p->da = 0;
                }
            }
        }
    }
}

static inline int ww_wesen_schritt(struct ww_welt* w, float dt) {
    int ev = 0;
    for (int i = 0; i < WW_WESEN; i++) {
        struct ww_wesen* e = &w->w[i];
        if (!e->art) continue;
        /* naechsten Spieler suchen */
        int wer = -1; float d = 1e9f;
        for (int j = 0; j < WW_SPIELER; j++) {
            if (!w->mit[j].da) continue;
            float ex = w->mit[j].x - e->x, ez = w->mit[j].z - e->z, q = ww_wurzel(ex * ex + ez * ez) + 0.001f;
            if (q < d) { d = q; wer = j; }
        }
        if (wer < 0 || d > 48 || (e->art != W_GLIBBER && !ww_nacht(w)) || e->y < -5) { e->art = 0; continue; }
        struct ww_mit* m = &w->mit[wer];
        float ex = m->x - e->x, ez = m->z - e->z, v = 0;
        e->denk_t -= dt;
        if (d < 20) { e->lauf_x = ex / d; e->lauf_z = ez / d; v = 1; }
        else {
            if (e->denk_t <= 0) {
                float a = (ww_zufall(w) % 628) / 100.0f;
                e->denk_t = 2 + ww_zufall(w) % 4;
                e->lauf_x = ww_cos(a) * 0.5f; e->lauf_z = ww_sin(a) * 0.5f;
            }
            v = 1;
        }
        e->gier = ww_winkel(e->lauf_x, e->lauf_z);
        v *= e->art == W_GLIBBER ? 1.6f : e->art == W_ZOMBIE ? 2.3f : e->art == W_SKELETT ? 2.4f : 2.8f;
        if (d < 0.9f) v = 0;
        e->schlag_t -= dt;
        if (e->art == W_SKELETT && d < 20) {
            v = d > 10 ? v : d < 5 ? -v * 0.7f : 0;
            if (d < 17 && e->schlag_t <= 0 && ww_sicht(w, e->x, e->y + 1.4f, e->z, m->x, m->y + 1.1f, m->z)) {
                e->schlag_t = 2.2f;
                if (ww_schiessen(w, e, m)) ev |= EV_SCHUSS;
            }
        }
        if (e->art == W_KNALLER) {
            if (d < 2.4f && ww_abs(m->y - e->y) < 2) { e->zuend += dt; v = 0; }
            else if (e->zuend > 0) { if (d > 4) e->zuend -= dt; else { e->zuend += dt; v = 0; } }
            if (e->zuend >= 1.4f) {
                ww_knall(w, e->x, e->y, e->z);
                e->art = 0; ev |= EV_KNALL;
                continue;
            }
        }
        if (e->treffer_t > 0) { e->treffer_t -= dt; v = -4.0f; }
        int nass = ww_wasser(ww_block(w, ww_floor(e->x), ww_floor(e->y + 0.2f), ww_floor(e->z)));
        e->vy -= (nass ? 4.0f : 22.0f) * dt; if (nass && e->vy < -1) e->vy = 2.0f;
        float ax = e->x, az = e->z;
        int f = ww_bewege(w, &e->x, &e->y, &e->z, e->lauf_x * v * dt, e->vy * dt, e->lauf_z * v * dt, ww_breite(e->art), ww_hoehe(e->art));
        e->gang += ww_abs(e->x - ax) + ww_abs(e->z - az);
        if (f & 1) {
            e->vy = 0;
            if ((f & 2) || (e->art == W_GLIBBER && ww_zufall(w) % 40 == 0)) e->vy = 7.6f;
        }
        if ((e->art == W_GLIBBER || e->art == W_ZOMBIE) && d < 1.1f && ww_abs(m->y - e->y) < 1.6f && e->schlag_t <= 0) {
            e->schlag_t = 1.2f;
            m->schaden += e->art == W_GLIBBER ? 2 : 3;
        }
    }
    ww_pfeil_schritt(w, dt);
    return ev;
}

static inline int ww_waffe(int g) { return g == I_HOLZSCHWERT ? 4 : g == I_STEINSCHWERT ? 5 : g == I_EISENSCHWERT ? 7 : g == I_DIASCHWERT ? 9 : 1; }
/* Ein Schritt der Welt (ohne den eigenen Spieler). Der Aufrufer fuellt mit[] und verteilt danach mit[i].schaden. */
static inline void ww_leben_schritt(struct ww_welt* w, float dt);
static inline int ww_angriff(struct ww_welt* w, int n);
static inline int ww_post_holen(struct ww_welt* w);
static inline int ww_welt_schritt(struct ww_welt* w, float dt) {
    w->zeit += dt / WW_TAG_S;
    if (w->zeit >= 1) { w->zeit -= 1; w->tage++; }
    w->spawn_t += dt;
    if (w->spawn_t > 2.5f) { w->spawn_t = 0; ww_spawnen(w); }
    w->fall_t += dt;
    if (w->fall_t >= 0.08f) { w->fall_t = 0; ww_fall_schritt(w); }
    w->fliess_t += dt;
    if (w->fliess_t >= 0.3f) { w->fliess_t = 0; ww_fliess_schritt(w); }
    ww_leben_schritt(w, dt);
    return ww_wesen_schritt(w, dt);
}
/* Alleinspiel: Welt-Schritt samt Schaden fuer den eigenen Spieler */
static inline int ww_allein_schritt(struct ww_welt* w, float dt) {
    w->mit[0].da = 1; w->mit[0].x = w->s.x; w->mit[0].y = w->s.y; w->mit[0].z = w->s.z; w->mit[0].schaden = 0;
    w->mit[0].hand = w->inv[w->leiste[w->wahl]] ? w->leiste[w->wahl] : 0;
    int ev = ww_welt_schritt(w, dt);
    ev |= ww_post_holen(w);
    if (w->mit[0].schaden) ev |= ww_angriff(w, w->mit[0].schaden);
    w->naender = 0;
    return ev;
}

#include "wwdinge.h"
#include "wwspeicher.h"
#endif
