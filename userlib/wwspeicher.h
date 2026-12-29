/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2027 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
/* wwspeicher.h — Weltdatei von "Wuerfelwerk" (und der Rucksack eines Gastes, in Datei und Netz gleich).
 * "WW04": Kopf, Gaeste, Truhen, Oefen, Felder, Tiere, Sachen, dann die Bloecke als Laeufe (Block, Anzahl 2 Byte).
 * "WW02"/"WW03" (frueher) werden gelesen; alles aus der Datei wird geprueft. Wird von wwkern.h eingebunden. */
#ifndef WWSPEICHER_H
#define WWSPEICHER_H

#define WW_DATEI_MAX (8u << 20)

struct ww_strom { uint8_t* p; unsigned n, len; int fehl; };
static inline void ww_s8(struct ww_strom* s, unsigned v) { if (s->n < s->len) s->p[s->n++] = (uint8_t)v; else s->fehl = 1; }
static inline void ww_s16(struct ww_strom* s, unsigned v) { ww_s8(s, v); ww_s8(s, v >> 8); }
static inline void ww_s32(struct ww_strom* s, uint32_t v) { ww_s16(s, v); ww_s16(s, v >> 16); }
static inline void ww_sf(struct ww_strom* s, float f) { union { float f; uint32_t u; } x; x.f = f; ww_s32(s, x.u); }
static inline unsigned ww_l8(struct ww_strom* s) { if (s->n < s->len) return s->p[s->n++]; s->fehl = 1; return 0; }
static inline unsigned ww_l16(struct ww_strom* s) { unsigned a = ww_l8(s); return a | ww_l8(s) << 8; }
static inline uint32_t ww_l32(struct ww_strom* s) { uint32_t a = ww_l16(s); return a | (uint32_t)ww_l16(s) << 16; }
/* Zahl in [lo, hi); sonst (auch NaN) Fehler */
static inline float ww_lf(struct ww_strom* s, float lo, float hi) {
    union { float f; uint32_t u; } x; x.u = ww_l32(s);
    if (!(x.f >= lo && x.f < hi)) { s->fehl = 1; return lo; }
    return x.f;
}
static inline int ww_gegenstand_ok(unsigned g) { return g < I_ANZ; }

/* ein Rucksack als WW_RUCK_BYTES Bytes */
static inline void ww_ruck_schreiben(const struct ww_rucksack* r, uint8_t* p) {
    struct ww_strom s = { p, 0, WW_RUCK_BYTES, 0 };
    for (int i = 0; i < 8; i++) ww_s8(&s, r->id[i]);
    ww_sf(&s, r->x); ww_sf(&s, r->y); ww_sf(&s, r->z); ww_sf(&s, r->gier);
    for (int i = 0; i < I_ANZ; i++) ww_s16(&s, r->inv[i]);
    for (int i = 0; i < 9; i++) ww_s8(&s, r->leiste[i]);
    ww_s8(&s, r->wahl); ww_s8(&s, r->leben); ww_s8(&s, r->hunger);
    for (int i = 0; i < 4; i++) ww_s8(&s, r->ruest[i]);
    ww_s32(&s, (uint32_t)r->bett);
}
/* 0 = ok */
static inline int ww_ruck_lesen(struct ww_rucksack* r, const uint8_t* p) {
    struct ww_strom s = { (uint8_t*)p, 0, WW_RUCK_BYTES, 0 };
    for (int i = 0; i < 8; i++) r->id[i] = (uint8_t)ww_l8(&s);
    r->x = ww_lf(&s, 0, WW_B); r->y = ww_lf(&s, -20, 200); r->z = ww_lf(&s, 0, WW_T); r->gier = ww_lf(&s, -100, 100);
    for (int i = 0; i < I_ANZ; i++) { r->inv[i] = (uint16_t)ww_l16(&s); if (r->inv[i] > 999) r->inv[i] = 999; }
    for (int i = 0; i < 9; i++) { unsigned g = ww_l8(&s); r->leiste[i] = ww_gegenstand_ok(g) ? (uint8_t)g : 0; }
    unsigned a = ww_l8(&s); r->wahl = a < 9 ? (uint8_t)a : 0;
    a = ww_l8(&s); r->leben = a >= 1 && a <= 20 ? (uint8_t)a : 20;
    a = ww_l8(&s); r->hunger = a <= 20 ? (uint8_t)a : 20;
    for (int i = 0; i < 4; i++) { a = ww_l8(&s); r->ruest[i] = ww_ruest_platz((int)a) == i ? (uint8_t)a : 0; }
    uint32_t bett = ww_l32(&s); r->bett = bett <= WW_N ? (int)bett : 0;
    return s.fehl ? -1 : 0;
}
static inline int ww_ruck_suchen(const struct ww_welt* w, const uint8_t* id) {
    for (int i = 0; i < w->nruck; i++) {
        int k = 0; while (k < 8 && w->ruck[i].id[k] == id[k]) k++;
        if (k == 8) return i;
    }
    return -1;
}
/* eintragen oder erneuern; ist kein Platz mehr, faellt der am laengsten nicht Gesehene heraus */
static inline void ww_ruck_merken(struct ww_welt* w, const struct ww_rucksack* r) {
    int i = ww_ruck_suchen(w, r->id);
    if (i < 0 && w->nruck == WW_GAESTE) i = 0;
    if (i >= 0) { for (; i + 1 < w->nruck; i++) w->ruck[i] = w->ruck[i + 1]; w->nruck--; }
    w->ruck[w->nruck++] = *r;
}

/* Bloecke ab Index *i als Laeufe schreiben, hoechstens max Byte; liefert die Laenge (auch fuer das Netzspiel) */
static inline unsigned ww_laeufe(const uint8_t* b, unsigned* i, uint8_t* out, unsigned max) {
    unsigned n = 0;
    while (*i < WW_N && n + 3 <= max) {
        unsigned l = 1;
        while (*i + l < WW_N && l < 65535 && b[*i + l] == b[*i]) l++;
        out[n++] = b[*i]; out[n++] = (uint8_t)l; out[n++] = (uint8_t)(l >> 8);
        *i += l;
    }
    return n;
}
/* Laeufe lesen und ab *i eintragen; 0 = ok, -1 = ungueltig */
static inline int ww_laeufe_lesen(uint8_t* b, unsigned* i, const uint8_t* d, unsigned len) {
    if (len % 3) return -1;
    for (unsigned n = 0; n < len; n += 3) {
        unsigned t = d[n], l = d[n + 1] | (unsigned)d[n + 2] << 8;
        if (t >= B_ANZ || !l || *i > WW_N || l > WW_N - *i) return -1;
        while (l--) b[(*i)++] = (uint8_t)t;
    }
    return 0;
}

/* 0 = passt nicht in WW_DATEI_MAX */
static inline unsigned ww_speichern(const struct ww_welt* w, uint8_t* out) {
    struct ww_strom s = { out, 0, WW_DATEI_MAX, 0 };
    ww_s8(&s, 'W'); ww_s8(&s, 'W'); ww_s8(&s, '0'); ww_s8(&s, '4');
    ww_s32(&s, w->seed); ww_s32(&s, w->rng);
    ww_sf(&s, w->s.x); ww_sf(&s, w->s.y); ww_sf(&s, w->s.z); ww_sf(&s, w->s.gier); ww_sf(&s, w->s.neigung);
    ww_sf(&s, w->spawn_x); ww_sf(&s, w->spawn_z); ww_sf(&s, w->zeit);
    ww_s8(&s, (unsigned)w->s.leben); ww_s8(&s, (unsigned)w->s.luft); ww_s8(&s, (unsigned)w->s.hunger); ww_s8(&s, (unsigned)w->wahl);
    ww_s32(&s, (uint32_t)w->tage); ww_s32(&s, (uint32_t)w->tode); ww_s32(&s, (uint32_t)w->bett);
    for (int i = 0; i < I_ANZ; i++) ww_s16(&s, w->inv[i]);
    for (int i = 0; i < 9; i++) ww_s8(&s, w->leiste[i]);
    for (int i = 0; i < 4; i++) ww_s8(&s, w->ruest[i]);
    ww_s8(&s, (unsigned)w->nruck);
    for (int j = 0; j < w->nruck; j++, s.n += WW_RUCK_BYTES) ww_ruck_schreiben(&w->ruck[j], out + s.n);
    int n = 0; for (int i = 0; i < WW_TRUHEN; i++) n += w->truhe[i].idx != 0;
    ww_s8(&s, (unsigned)n);
    for (int i = 0; i < WW_TRUHEN; i++) {
        const struct ww_truhe* t = &w->truhe[i];
        if (!t->idx) continue;
        int m = 0; for (int k = 1; k < I_ANZ; k++) m += t->inv[k] != 0;
        ww_s32(&s, (uint32_t)t->idx); ww_s8(&s, (unsigned)m);
        for (int k = 1; k < I_ANZ; k++) if (t->inv[k]) { ww_s8(&s, (unsigned)k); ww_s16(&s, t->inv[k]); }
    }
    n = 0; for (int i = 0; i < WW_OEFEN; i++) n += w->ofen[i].idx != 0;
    ww_s8(&s, (unsigned)n);
    for (int i = 0; i < WW_OEFEN; i++) {
        const struct ww_ofen* o = &w->ofen[i];
        if (!o->idx) continue;
        ww_s32(&s, (uint32_t)o->idx); ww_s8(&s, (unsigned)o->ein); ww_s16(&s, (unsigned)o->n_ein); ww_s16(&s, (unsigned)o->kohle);
        ww_s8(&s, (unsigned)o->aus); ww_s16(&s, (unsigned)o->n_aus); ww_sf(&s, o->fort); ww_sf(&s, o->glut < 0 ? 0 : o->glut);
    }
    ww_s16(&s, (unsigned)w->nfeld);
    for (int i = 0; i < w->nfeld; i++) { ww_s32(&s, (uint32_t)w->feld[i].idx); ww_sf(&s, w->feld[i].t); }
    n = 0; for (int i = 0; i < WW_TIERE; i++) n += w->tier[i].art != 0;
    ww_s8(&s, (unsigned)n);
    for (int i = 0; i < WW_TIERE; i++) {
        const struct ww_tier* t = &w->tier[i];
        if (!t->art) continue;
        ww_s8(&s, (unsigned)t->art); ww_s8(&s, (unsigned)(t->leben > 0 ? t->leben : 1)); ww_s8(&s, (unsigned)t->gehegt);
        ww_sf(&s, t->x); ww_sf(&s, t->y); ww_sf(&s, t->z); ww_sf(&s, t->gier);
        ww_sf(&s, t->ablage); ww_sf(&s, t->kind > 0 ? t->kind : 0);
    }
    n = 0; for (int i = 0; i < WW_DINGE; i++) n += w->ding[i].was != 0;
    ww_s8(&s, (unsigned)n);
    for (int i = 0; i < WW_DINGE; i++) {
        const struct ww_ding* d = &w->ding[i];
        if (!d->was) continue;
        ww_s8(&s, (unsigned)d->was); ww_s16(&s, (unsigned)(d->n > 999 ? 999 : d->n));
        ww_sf(&s, d->x); ww_sf(&s, d->y); ww_sf(&s, d->z); ww_sf(&s, d->alter);
    }
    if (s.fehl) return 0;
    unsigned i = 0, len = s.n + ww_laeufe(w->b, &i, out + s.n, WW_DATEI_MAX - s.n);
    return i == WW_N ? len : 0;
}

static inline void ww_leeren(struct ww_welt* w) {
    uint8_t* b = w->b;
    for (unsigned j = 0; j < sizeof *w; j++) ((uint8_t*)w)[j] = 0;
    w->b = b;
    for (int j = WW_N; j < WW_B_SPEICHER; j++) b[j] = 0;
}

/* Frueheres Format: fester Kopf mit 42 Gegenstaenden (Werkzeuge ab 32, heute ab 64), dann Gaeste (nur "WW03"), Bloecke */
static inline int ww_alt_nr(unsigned g) { return g < B_GOLDERZ ? (int)g : g >= 32 && g < 42 ? (int)g - 32 + I_STOCK : 0; }
static inline int ww_laden_alt(struct ww_welt* w, const uint8_t* d, unsigned len, int fassung) {
    struct ww_strom s = { (uint8_t*)d, 4, len, 0 };
    uint32_t seed = ww_l32(&s), rng = ww_l32(&s);
    float x = ww_lf(&s, 0, WW_B), y = ww_lf(&s, 0, 200), z = ww_lf(&s, 0, WW_T), gier = ww_lf(&s, -1e6f, 1e6f), neig = ww_lf(&s, -2, 2);
    float sx = ww_lf(&s, 0, WW_B), sz = ww_lf(&s, 0, WW_T), zeit = ww_lf(&s, 0, 1);
    int leben = (int)ww_l32(&s), luft = (int)ww_l32(&s), wahl = (int)ww_l32(&s), tage = (int)ww_l32(&s), tode = (int)ww_l32(&s);
    if (s.fehl) return -1;
    ww_leeren(w);
    for (int i = 0; i < 42; i++) { unsigned n = ww_l16(&s); if (ww_alt_nr((unsigned)i)) w->inv[ww_alt_nr((unsigned)i)] = (uint16_t)(n > 999 ? 999 : n); }
    for (int i = 0; i < 9; i++) w->leiste[i] = (uint8_t)ww_alt_nr(ww_l8(&s));
    s.n += 3;
    unsigned ng = fassung == 3 ? ww_l8(&s) : 0;
    if (s.fehl || ng > WW_GAESTE) return -1;
    for (unsigned g = 0; g < ng; g++) {
        struct ww_rucksack r;
        for (unsigned k = 0; k < sizeof r; k++) ((uint8_t*)&r)[k] = 0;
        for (int i = 0; i < 8; i++) r.id[i] = (uint8_t)ww_l8(&s);
        r.x = ww_lf(&s, 0, WW_B); r.y = ww_lf(&s, -20, 200); r.z = ww_lf(&s, 0, WW_T); r.gier = ww_lf(&s, -100, 100);
        for (int i = 0; i < 42; i++) { unsigned n = ww_l16(&s); if (ww_alt_nr((unsigned)i)) r.inv[ww_alt_nr((unsigned)i)] = (uint16_t)n; }
        for (int i = 0; i < 9; i++) r.leiste[i] = (uint8_t)ww_alt_nr(ww_l8(&s));
        unsigned a = ww_l8(&s); r.wahl = a < 9 ? (uint8_t)a : 0;
        a = ww_l8(&s); r.leben = a >= 1 && a <= 20 ? (uint8_t)a : 20;
        r.hunger = 20;
        if (s.fehl) return -1;
        w->ruck[w->nruck++] = r;
    }
    unsigned i = 0;
    if (ww_laeufe_lesen(w->b, &i, d + s.n, len - s.n) || i != WW_N) return -1;
    w->seed = seed; w->rng = rng | 1;
    w->s.x = x; w->s.y = y; w->s.z = z; w->s.gier = gier; w->s.neigung = neig; w->s.fall_von = y;
    w->spawn_x = sx; w->spawn_z = sz; w->zeit = zeit;
    w->s.leben = leben > 0 && leben <= 20 ? leben : 20; w->s.luft = luft >= 0 && luft <= 10 ? luft : 10; w->s.hunger = 20;
    w->wahl = wahl >= 0 && wahl < 9 ? wahl : 0; w->tage = tage; w->tode = tode;
    /* was es damals noch nicht gab: Gold, Diamanten und Tiere */
    for (int k = 0; k < WW_N; k++)
        if (w->b[k] == B_STEIN) { int e = ww_edelerz(seed, k % WW_B, k / (WW_B * WW_T), (k / WW_B) % WW_T); if (e) w->b[k] = (uint8_t)e; }
    ww_tiere_aussetzen(w);
    return 0;
}

static inline int ww_laden_neu(struct ww_welt* w, const uint8_t* d, unsigned len) {
    struct ww_strom s = { (uint8_t*)d, 4, len, 0 };
    ww_leeren(w);
    w->seed = ww_l32(&s); w->rng = ww_l32(&s) | 1;
    w->s.x = ww_lf(&s, 0, WW_B); w->s.y = ww_lf(&s, 0, 200); w->s.z = ww_lf(&s, 0, WW_T);
    w->s.gier = ww_lf(&s, -1e6f, 1e6f); w->s.neigung = ww_lf(&s, -2, 2);
    w->spawn_x = ww_lf(&s, 0, WW_B); w->spawn_z = ww_lf(&s, 0, WW_T); w->zeit = ww_lf(&s, 0, 1);
    unsigned a = ww_l8(&s); w->s.leben = a >= 1 && a <= 20 ? (int)a : 20;
    a = ww_l8(&s); w->s.luft = a <= 10 ? (int)a : 10;
    a = ww_l8(&s); w->s.hunger = a <= 20 ? (int)a : 20;
    a = ww_l8(&s); w->wahl = a < 9 ? (int)a : 0;
    w->tage = (int)ww_l32(&s); w->tode = (int)ww_l32(&s);
    a = ww_l32(&s); w->bett = a <= WW_N ? (int)a : 0;
    w->s.fall_von = w->s.y;
    for (int i = 0; i < I_ANZ; i++) { a = ww_l16(&s); w->inv[i] = (uint16_t)(a > 999 ? 999 : a); }
    for (int i = 0; i < 9; i++) { a = ww_l8(&s); w->leiste[i] = ww_gegenstand_ok(a) ? (uint8_t)a : 0; }
    for (int i = 0; i < 4; i++) { a = ww_l8(&s); w->ruest[i] = ww_ruest_platz((int)a) == i ? (uint8_t)a : 0; }
    unsigned n = ww_l8(&s);
    if (n > WW_GAESTE || s.fehl || s.n + n * WW_RUCK_BYTES > len) return -1;
    for (unsigned j = 0; j < n; j++, s.n += WW_RUCK_BYTES)
        if (!ww_ruck_lesen(&w->ruck[w->nruck], d + s.n)) w->nruck++;
    n = ww_l8(&s);
    if (n > WW_TRUHEN) return -1;
    for (unsigned j = 0; j < n; j++) {
        uint32_t idx = ww_l32(&s); unsigned m = ww_l8(&s);
        if (idx < 1 || idx > WW_N) return -1;
        w->truhe[j].idx = (int)idx;
        for (unsigned k = 0; k < m; k++) {
            unsigned g = ww_l8(&s), z = ww_l16(&s);
            if (!ww_gegenstand_ok(g) || s.fehl) return -1;
            w->truhe[j].inv[g] = (uint16_t)(z > 999 ? 999 : z);
        }
    }
    n = ww_l8(&s);
    if (n > WW_OEFEN) return -1;
    for (unsigned j = 0; j < n; j++) {
        struct ww_ofen* o = &w->ofen[j];
        uint32_t idx = ww_l32(&s);
        unsigned ein = ww_l8(&s), ne = ww_l16(&s), ko = ww_l16(&s), aus = ww_l8(&s), na = ww_l16(&s);
        o->fort = ww_lf(&s, 0, 2); o->glut = ww_lf(&s, 0, 1000);
        if (idx < 1 || idx > WW_N || !ww_gegenstand_ok(ein) || !ww_gegenstand_ok(aus) || ne > 999 || ko > 999 || na > 999 || s.fehl) return -1;
        o->idx = (int)idx; o->ein = (int)ein; o->n_ein = (int)ne; o->kohle = (int)ko; o->aus = (int)aus; o->n_aus = (int)na;
    }
    n = ww_l16(&s);
    if (n > WW_FELDER) return -1;
    for (unsigned j = 0; j < n; j++) {
        uint32_t idx = ww_l32(&s); float t = ww_lf(&s, 0, 1e6f);
        if (idx >= WW_N || s.fehl) return -1;
        w->feld[w->nfeld].idx = (int)idx; w->feld[w->nfeld].t = t; w->nfeld++;
    }
    n = ww_l8(&s);
    if (n > WW_TIERE) return -1;
    for (unsigned j = 0; j < n; j++) {
        struct ww_tier* t = &w->tier[j];
        unsigned art = ww_l8(&s), leben = ww_l8(&s), gehegt = ww_l8(&s);
        t->x = ww_lf(&s, -2, WW_B + 2); t->y = ww_lf(&s, -30, 200); t->z = ww_lf(&s, -2, WW_T + 2); t->gier = ww_lf(&s, -100, 100);
        t->ablage = ww_lf(&s, 0, 1e6f); t->kind = ww_lf(&s, 0, 1000);
        if (!ww_ist_tier((int)art) || s.fehl) return -1;
        t->art = (int)art; t->leben = (int)leben; t->gehegt = gehegt != 0;
    }
    n = ww_l8(&s);
    if (n > WW_DINGE) return -1;
    for (unsigned j = 0; j < n; j++) {
        struct ww_ding* di = &w->ding[j];
        unsigned was = ww_l8(&s), z = ww_l16(&s);
        di->x = ww_lf(&s, -2, WW_B + 2); di->y = ww_lf(&s, -30, 200); di->z = ww_lf(&s, -2, WW_T + 2); di->alter = ww_lf(&s, 0, 1000);
        if (!was || !ww_gegenstand_ok(was) || s.fehl) return -1;
        di->was = (int)was; di->n = (int)z;
    }
    if (s.fehl) return -1;
    unsigned i = 0;
    if (ww_laeufe_lesen(w->b, &i, d + s.n, len - s.n) || i != WW_N) return -1;
    return 0;
}
/* 0 = ok, -1 = keine gueltige Weltdatei (w bleibt dann unbrauchbar und muss neu erzeugt werden) */
static inline int ww_laden(struct ww_welt* w, const uint8_t* d, unsigned len) {
    if (len < 8 || d[0] != 'W' || d[1] != 'W' || d[2] != '0' || d[3] < '2' || d[3] > '4') return -1;
    int r = d[3] == '4' ? ww_laden_neu(w, d, len) : ww_laden_alt(w, d, len, d[3] - '0');
    if (r) return -1;
    ww_lampen_suchen(w);
    ww_bewegtes_suchen(w);
    return 0;
}
#endif
