/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2027 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
/* wwnetz.h — Netzspiel von "Wuerfelwerk". Der Gastgeber rechnet die Welt (Wesen, Wasser, Sand, Zeit); die Gaeste
 * bewegen sich selbst und melden, was sie abbauen, setzen und schlagen. Nachricht: Art (1 Byte), Laenge (2 Byte), Inhalt.
 * Ohne Systemaufrufe (am PC geprueft). ALLES, was aus dem Netz kommt, wird geprueft; bei Unsinn wird getrennt. */
#ifndef WWNETZ_H
#define WWNETZ_H
#include "wwkern.h"

#define WWN_PORT 9595
#define WWN_VERSION 3
#define WWN_MAX 4000                       /* laengster Inhalt */
#define WWN_AUS (256u << 10)               /* Ausgangs-Puffer je Leitung */
#define WWN_WEIT 8.0f                      /* so weit darf ein Gast abbauen/setzen (Toleranz fuer Verzoegerung) */

enum { N_HALLO = 1, N_ICH, N_TAT, N_SCHAU /* in Truhe oder Ofen sehen */, N_RUCK, N_KISTE = 48,        /* Gast -> Gastgeber; N_KISTE zurueck */
       N_WILLKOMMEN = 32, N_WELT, N_WELT_ENDE, N_BLOCK, N_LAGE, N_SCHADEN, N_GIB, N_EREIGNIS, N_VOLL, N_RUCK_ALT };

struct wwn_leitung { uint8_t* aus; unsigned kopf, n; uint8_t ein[WWN_MAX + 3]; unsigned ein_n; int kaputt; };
struct wwn_gast { struct wwn_leitung l; int da, hallo, welt_fertig; unsigned welt_i; float stille; uint8_t id[8]; int merken; };
struct wwn_klient { struct wwn_leitung l; int platz, bereit, voll, geschuetzt; float stille;      /* geschuetzt: Pause/Tafel, kein Schaden */ uint8_t mit_da[WW_SPIELER];
    uint8_t id[8];                              /* Kennung dieses Rechners */
    int zurueck, nicht_gemerkt;                 /* Rucksack vom letzten Mal erhalten / Kennung spielt schon mit */
    struct ww_rucksack alt; uint8_t gemeldet[WW_RUCK_BYTES]; };

static inline void wwn_leitung_neu(struct wwn_leitung* l, uint8_t* puffer) { l->aus = puffer; l->kopf = l->n = l->ein_n = 0; l->kaputt = 0; }

/* ─── Schreiben ─── */
static inline void wwn_u8(uint8_t* p, unsigned* n, unsigned v) { p[(*n)++] = (uint8_t)v; }
static inline void wwn_u32(uint8_t* p, unsigned* n, uint32_t v) { for (int i = 0; i < 4; i++) p[(*n)++] = (uint8_t)(v >> (8 * i)); }
static inline void wwn_f(uint8_t* p, unsigned* n, float f) { union { float f; uint32_t u; } x; x.f = f; wwn_u32(p, n, x.u); }
static inline int wwn_frei(const struct wwn_leitung* l) { return (int)(WWN_AUS - l->n); }
static inline void wwn_senden(struct wwn_leitung* l, int art, const uint8_t* d, unsigned len) {
    if (l->kaputt) return;
    if (len > WWN_MAX || (unsigned)wwn_frei(l) < len + 3) { l->kaputt = 1; return; }   /* Gegenseite nimmt nichts ab */
    uint8_t kopf[3] = { (uint8_t)art, (uint8_t)len, (uint8_t)(len >> 8) };
    for (unsigned i = 0; i < len + 3; i++) l->aus[(l->kopf + l->n++) % WWN_AUS] = i < 3 ? kopf[i] : d[i - 3];
}
/* naechstes zusammenhaengendes Stueck zum Verschicken */
static inline unsigned wwn_stueck(const struct wwn_leitung* l, const uint8_t** p) {
    unsigned r = WWN_AUS - l->kopf;
    *p = l->aus + l->kopf;
    return l->n < r ? l->n : r;
}
static inline void wwn_verschickt(struct wwn_leitung* l, unsigned k) { l->kopf = (l->kopf + k) % WWN_AUS; l->n -= k; }

/* ─── Lesen ─── */
struct wwn_lese { const uint8_t* d; unsigned n, len; int fehl; };
static inline unsigned wwn_l8(struct wwn_lese* r) { if (r->n >= r->len) { r->fehl = 1; return 0; } return r->d[r->n++]; }
static inline uint32_t wwn_l32(struct wwn_lese* r) { uint32_t v = 0; for (int i = 0; i < 4; i++) v |= (uint32_t)wwn_l8(r) << (8 * i); return v; }
/* Zahl im Bereich [lo, hi); sonst (auch NaN) Fehler */
static inline float wwn_lf(struct wwn_lese* r, float lo, float hi) {
    union { float f; uint32_t u; } x; x.u = wwn_l32(r);
    if (!(x.f >= lo && x.f < hi)) { r->fehl = 1; return lo; }
    return x.f;
}
/* Bytes annehmen und vollstaendige Nachrichten an fn geben; fn liefert 0 = ok */
typedef int (*wwn_fn)(void* ctx, int art, struct wwn_lese* r);
static inline int wwn_empfangen(struct wwn_leitung* l, const uint8_t* d, unsigned len, wwn_fn fn, void* ctx) {
    while (len && !l->kaputt) {
        unsigned soll = l->ein_n < 3 ? 3 : 3 + (l->ein[1] | (unsigned)l->ein[2] << 8);
        if (soll > sizeof l->ein) { l->kaputt = 1; break; }
        while (len && l->ein_n < soll) { l->ein[l->ein_n++] = *d++; len--; }
        if (l->ein_n == 3 && (l->ein[1] | (unsigned)l->ein[2] << 8) > WWN_MAX) { l->kaputt = 1; break; }
        if (l->ein_n == 3 && (l->ein[1] | l->ein[2])) continue;
        if (l->ein_n < soll) break;
        struct wwn_lese r = { l->ein + 3, 0, l->ein_n - 3, 0 };
        if (fn(ctx, l->ein[0], &r) || r.fehl) l->kaputt = 1;
        l->ein_n = 0;
    }
    return l->kaputt ? -1 : 0;
}

/* ═════════ Gastgeber ═════════ */
struct wwn_hctx { struct ww_welt* w; struct wwn_gast* g; int platz; };
static inline void wwn_gib(struct wwn_gast* g, int was, int wieviel) {
    uint8_t p[3] = { (uint8_t)was, (uint8_t)wieviel, (uint8_t)(wieviel >> 8) };
    if (was > 0 && was < I_ANZ && wieviel > 0) wwn_senden(&g->l, N_GIB, p, 3);
}
static inline void wwn_gaben(struct wwn_gast* g, const uint16_t* gabe) { for (int i = 1; i < I_ANZ; i++) wwn_gib(g, i, gabe[i]); }
/* Inhalt von Truhe oder Ofen an idx */
static inline void wwn_kiste_senden(struct ww_welt* w, struct wwn_gast* g, uint32_t idx) {
    if (idx >= WW_N) return;
    uint8_t p[8 + 2 * I_ANZ]; unsigned n = 0;
    wwn_u32(p, &n, idx);
    if (w->b[idx] == B_TRUHE) {
        const struct ww_truhe* t = ww_truhe_bei(w, (int)idx, 0);
        wwn_u8(p, &n, B_TRUHE);
        for (int i = 0; i < I_ANZ; i++) { unsigned v = t ? t->inv[i] : 0; wwn_u8(p, &n, v); wwn_u8(p, &n, v >> 8); }
    } else if (w->b[idx] == B_OFEN) {
        const struct ww_ofen* o = ww_ofen_bei(w, (int)idx, 0);
        wwn_u8(p, &n, B_OFEN);
        wwn_u8(p, &n, o ? (unsigned)o->ein : 0); wwn_u32(p, &n, o ? (uint32_t)o->n_ein : 0); wwn_u32(p, &n, o ? (uint32_t)o->kohle : 0);
        wwn_u8(p, &n, o ? (unsigned)o->aus : 0); wwn_u32(p, &n, o ? (uint32_t)o->n_aus : 0); wwn_f(p, &n, o ? o->fort : 0);
    } else return;
    wwn_senden(&g->l, N_KISTE, p, n);
}
static inline int wwn_nah(const struct ww_mit* m, int idx) {
    float dx = idx % WW_B + 0.5f - m->x, dz = (idx / WW_B) % WW_T + 0.5f - m->z, dy = idx / (WW_B * WW_T) + 0.5f - (m->y + WW_AUGE);
    return dx * dx + dy * dy + dz * dz < WWN_WEIT * WWN_WEIT;
}
static inline int wwn_host_nachricht(void* ctx, int art, struct wwn_lese* r) {
    struct wwn_hctx* c = ctx;
    struct ww_welt* w = c->w; struct wwn_gast* g = c->g; struct ww_mit* m = &w->mit[c->platz];
    g->stille = 0;
    if (!g->hallo) {
        if (art != N_HALLO || wwn_l8(r) != 'W' || wwn_l8(r) != 'W' || wwn_l8(r) != 'N' || wwn_l8(r) != WWN_VERSION) return -1;
        for (int i = 0; i < 8; i++) g->id[i] = (uint8_t)wwn_l8(r);
        if (r->fehl) return -1;
        /* dieselbe Kennung zweimal (kopiertes Laufwerk): der Zweite wird nicht gemerkt, sonst ueberschreiben sie sich */
        const struct wwn_gast* alle = g - c->platz;
        g->merken = 1;
        for (int j = 1; j < WW_SPIELER; j++) {
            if (j == c->platz || !alle[j].da || !alle[j].hallo) continue;
            int i = 0; while (i < 8 && alle[j].id[i] == g->id[i]) i++;
            if (i == 8) g->merken = 0;
        }
        uint8_t p[32]; unsigned n = 0;
        wwn_u8(p, &n, (unsigned)c->platz); wwn_u32(p, &n, w->seed); wwn_f(p, &n, w->spawn_x); wwn_f(p, &n, w->spawn_z);
        wwn_f(p, &n, w->zeit); wwn_u32(p, &n, (uint32_t)w->tage);
        wwn_u8(p, &n, (unsigned)!g->merken);
        wwn_senden(&g->l, N_WILLKOMMEN, p, n);
        int alt = g->merken ? ww_ruck_suchen(w, g->id) : -1;
        if (alt >= 0) {
            uint8_t b[WW_RUCK_BYTES];
            ww_ruck_schreiben(&w->ruck[alt], b);
            wwn_senden(&g->l, N_RUCK_ALT, b, WW_RUCK_BYTES);
        }
        g->hallo = 1; g->welt_i = 0; g->welt_fertig = 0;
        return 0;
    }
    if (art == N_RUCK) {
        struct ww_rucksack rs;
        if (!g->welt_fertig || r->len != WW_RUCK_BYTES || ww_ruck_lesen(&rs, r->d)) return -1;
        for (int i = 0; i < 8; i++) rs.id[i] = g->id[i];      /* jeder nur seinen eigenen */
        if (g->merken) ww_ruck_merken(w, &rs);
    } else if (art == N_ICH) {
        float x = wwn_lf(r, 0, WW_B), y = wwn_lf(r, -20, 200), z = wwn_lf(r, 0, WW_T), gier = wwn_lf(r, -100, 100);
        unsigned hand = wwn_l8(r), schlaf = wwn_l8(r);
        if (r->fehl || hand >= I_ANZ) return -1;
        m->da = 1; m->x = x; m->y = y; m->z = z; m->gier = gier; m->hand = (int)hand; m->schlaf = schlaf != 0;
    } else if (art == N_TAT) {
        struct ww_tat t;
        t.art = (uint8_t)wwn_l8(r); t.item = (uint8_t)wwn_l8(r);
        unsigned n = wwn_l8(r); n |= wwn_l8(r) << 8; t.n = (uint16_t)n;
        t.idx = wwn_l32(r); t.gier = wwn_lf(r, -100, 100); t.neigung = wwn_lf(r, -2, 2);
        if (r->fehl || t.art >= T_ANZ || t.item >= I_ANZ || n > 999 || !m->da) return -1;
        uint16_t gabe[I_ANZ];
        for (int i = 0; i < I_ANZ; i++) gabe[i] = 0;
        int feld = t.art == T_ABBAU || t.art == T_SETZ || t.art == T_TUER || t.art == T_ACKER || t.art == T_SAAT || t.art >= T_TRUHE_REIN;
        if (feld && t.idx >= WW_N) return -1;
        if (feld && !wwn_nah(m, (int)t.idx)) {           /* zu weit weg: nur die Kosten zurueck */
            if (t.art == T_SETZ) gabe[t.item]++;
            else if (t.art == T_SAAT) gabe[I_SAMEN]++;
            else if (t.art == T_TRUHE_REIN || t.art == T_OFEN_REIN) gabe[t.item] += t.n;
        } else ww_tat_ausfuehren(w, &t, c->platz, m, gabe);
        wwn_gaben(g, gabe);
        if (feld && t.art >= T_TRUHE_REIN) wwn_kiste_senden(w, g, t.idx);
    } else if (art == N_SCHAU) {
        uint32_t idx = wwn_l32(r);
        if (r->fehl || idx >= WW_N) return -1;
        if (m->da && wwn_nah(m, (int)idx)) wwn_kiste_senden(w, g, idx);
    } else return -1;
    return 0;
}
static inline void wwn_gast_neu(struct wwn_gast* g, uint8_t* puffer) {
    wwn_leitung_neu(&g->l, puffer); g->da = 1; g->hallo = g->welt_fertig = 0; g->welt_i = 0; g->stille = 0;
}
static inline void wwn_gast_weg(struct ww_welt* w, struct wwn_gast* g, int platz) { g->da = 0; w->mit[platz].da = 0; }
static inline int wwn_gast_empfang(struct ww_welt* w, struct wwn_gast* g, int platz, const uint8_t* d, unsigned len) {
    struct wwn_hctx c = { w, g, platz };
    return wwn_empfangen(&g->l, d, len, wwn_host_nachricht, &c);
}
/* die Welt in Stuecken nachschieben, solange Platz ist */
static inline void wwn_welt_pumpen(struct ww_welt* w, struct wwn_gast* g) {
    if (!g->hallo || g->welt_fertig) return;
    static uint8_t p[WWN_MAX];
    while (g->welt_i < WW_N && g->l.n < WWN_AUS / 2) {
        unsigned n = 0; wwn_u32(p, &n, g->welt_i);
        n += ww_laeufe(w->b, &g->welt_i, p + n, WWN_MAX - n);
        wwn_senden(&g->l, N_WELT, p, n);
    }
    if (g->welt_i >= WW_N) { wwn_senden(&g->l, N_WELT_ENDE, p, 0); g->welt_fertig = 1; }
}
/* geaenderte Bloecke an alle; danach ist die Liste leer */
static inline void wwn_bloecke_verteilen(struct ww_welt* w, struct wwn_gast* g /* [WW_SPIELER] */) {
    static uint8_t p[WWN_MAX];
    int uebergelaufen = w->naender >= WW_AENDER;
    for (int i = 0; i < w->naender;) {
        unsigned n = 0;
        while (i < w->naender && n + 5 <= WWN_MAX) { wwn_u32(p, &n, (uint32_t)w->aender[i]); wwn_u8(p, &n, w->b[w->aender[i]]); i++; }
        for (int j = 1; j < WW_SPIELER; j++) if (g[j].da && g[j].hallo) wwn_senden(&g[j].l, N_BLOCK, p, n);
    }
    w->naender = 0;
    /* zu viele Aenderungen auf einmal: die ganze Welt noch einmal */
    if (uebergelaufen) for (int j = 1; j < WW_SPIELER; j++) { g[j].welt_i = 0; g[j].welt_fertig = 0; }
}
static inline void wwn_ort(uint8_t* p, unsigned* n, float x, float y, float z) {
    unsigned v[3] = { (unsigned)((x + 8) * 128), (unsigned)((y + 40) * 256), (unsigned)((z + 8) * 128) };
    for (int i = 0; i < 3; i++) { wwn_u8(p, n, v[i]); wwn_u8(p, n, v[i] >> 8); }
}
static inline void wwn_ort_lesen(struct wwn_lese* r, float* x, float* y, float* z) {
    unsigned v[3];
    for (int i = 0; i < 3; i++) { v[i] = wwn_l8(r); v[i] |= wwn_l8(r) << 8; }
    *x = v[0] / 128.0f - 8; *y = v[1] / 256.0f - 40; *z = v[2] / 128.0f - 8;
}
/* Lage (Spieler, Wesen, Tiere, Sachen, Pfeile, Zeit) an alle; knapp 20 mal je Sekunde */
static inline void wwn_lage_verteilen(struct ww_welt* w, struct wwn_gast* g) {
    static uint8_t p[WWN_MAX];
    unsigned n = 0;
    wwn_f(p, &n, w->zeit); wwn_u32(p, &n, (uint32_t)w->tage);
    for (int i = 0; i < WW_SPIELER; i++) {
        const struct ww_mit* m = &w->mit[i];
        wwn_u8(p, &n, (unsigned)m->da);
        wwn_f(p, &n, m->x); wwn_f(p, &n, m->y); wwn_f(p, &n, m->z); wwn_f(p, &n, m->gier);
    }
    for (int i = 0; i < WW_WESEN; i++) {
        const struct ww_wesen* e = &w->w[i];
        wwn_u8(p, &n, (unsigned)e->art);
        if (!e->art) continue;
        wwn_f(p, &n, e->x); wwn_f(p, &n, e->y); wwn_f(p, &n, e->z); wwn_f(p, &n, e->gier); wwn_f(p, &n, e->gang);
        wwn_f(p, &n, e->zuend); wwn_f(p, &n, e->treffer_t);
    }
    for (int i = 0; i < WW_PFEILE; i++) {
        const struct ww_pfeil* a = &w->pfeil[i];
        wwn_u8(p, &n, (unsigned)a->da);
        if (a->da) { wwn_f(p, &n, a->x); wwn_f(p, &n, a->y); wwn_f(p, &n, a->z); }
    }
    /* Tiere und Sachen, knapp verpackt: Ort in 1/128 bzw. 1/256 Block */
    for (int i = 0; i < WW_TIERE; i++) {
        const struct ww_tier* t = &w->tier[i];
        wwn_u8(p, &n, (unsigned)t->art);
        if (!t->art) continue;
        wwn_ort(p, &n, t->x, t->y, t->z);
        float gr = t->gier < 0 ? t->gier + 6.2831853f : t->gier;
        wwn_u8(p, &n, (unsigned)(gr * 40.0f));
        wwn_u8(p, &n, (unsigned)((int)(t->gang * 20.0f) & 255));
        wwn_u8(p, &n, (unsigned)((t->kind > 0) | (t->treffer_t > 0) << 1 | (t->ablage >= 60) << 2));
    }
    for (int i = 0; i < WW_DINGE; i++) {
        const struct ww_ding* d = &w->ding[i];
        wwn_u8(p, &n, (unsigned)d->was);
        if (d->was) wwn_ort(p, &n, d->x, d->y, d->z);
    }
    for (int j = 1; j < WW_SPIELER; j++) if (g[j].da && g[j].welt_fertig && g[j].l.n < 32768) wwn_senden(&g[j].l, N_LAGE, p, n);
}

/* ═════════ Gast ═════════ */
struct wwn_kctx { struct ww_welt* w; struct wwn_klient* k; int ev; };
static inline int wwn_klient_nachricht(void* ctx, int art, struct wwn_lese* r) {
    struct wwn_kctx* c = ctx; struct ww_welt* w = c->w; struct wwn_klient* k = c->k;
    k->stille = 0;
    if (art == N_VOLL) { k->voll = 1; return 0; }
    if (art == N_WILLKOMMEN) {
        unsigned platz = wwn_l8(r); uint32_t seed = wwn_l32(r);
        float sx = wwn_lf(r, 0, WW_B), sz = wwn_lf(r, 0, WW_T), zeit = wwn_lf(r, 0, 1); int tage = (int)wwn_l32(r);
        unsigned doppelt = wwn_l8(r);
        if (r->fehl || platz < 1 || platz >= WW_SPIELER || k->platz) return -1;
        k->platz = (int)platz; k->nicht_gemerkt = doppelt != 0;
        /* eigener Rucksack beginnt leer */
        uint8_t* b = w->b;
        for (unsigned i = 0; i < sizeof *w; i++) ((uint8_t*)w)[i] = 0;
        w->b = b; w->seed = seed; w->rng = seed | 1; w->spawn_x = sx; w->spawn_z = sz; w->zeit = zeit; w->tage = tage;
        w->s.hunger = 20;
        for (int i = 0; i < WW_B_SPEICHER; i++) b[i] = 0;
        return 0;
    }
    if (!k->platz) return -1;
    if (art == N_RUCK_ALT) {
        if (k->bereit || r->len != WW_RUCK_BYTES || ww_ruck_lesen(&k->alt, r->d)) return -1;
        k->zurueck = 1;
    } else if (art == N_WELT) {
        unsigned i = wwn_l32(r);
        if (r->fehl || i >= WW_N || ww_laeufe_lesen(w->b, &i, r->d + r->n, r->len - r->n)) return -1;
    } else if (art == N_WELT_ENDE) {
        ww_lampen_suchen(w);
        if (!k->bereit) {
            /* der eigene Startplatz liegt neben dem des Gastgebers, auch beim Wiederkommen */
            w->spawn_x += w->spawn_x < WW_B - 8 ? 1.5f * k->platz : -1.5f * k->platz;
            w->s.x = w->spawn_x; w->s.z = w->spawn_z; w->s.y = (float)ww_oben(w, (int)w->s.x, (int)w->s.z) + 1.01f;
            w->s.schutz_t = 6;
            w->s.leben = 20; w->s.luft = 10; w->s.hunger = 20;
            if (k->zurueck) {                       /* wie beim letzten Mal: Sachen, Herzen, Standort */
                const struct ww_rucksack* a = &k->alt;
                for (int i = 0; i < I_ANZ; i++) w->inv[i] = a->inv[i];
                for (int i = 0; i < 9; i++) w->leiste[i] = a->leiste[i];
                for (int i = 0; i < 4; i++) w->ruest[i] = a->ruest[i];
                w->bett = a->bett; w->s.hunger = a->hunger;
                w->wahl = a->wahl; w->s.leben = a->leben; w->s.x = a->x; w->s.y = a->y; w->s.z = a->z; w->s.gier = a->gier;
                if (!ww_frei(w, a->x, a->y, a->z, 0.3f, 1.7f))     /* dort ist inzwischen zugebaut */
                    w->s.y = (float)ww_oben(w, (int)a->x, (int)a->z) + 1.01f;
            }
            w->s.fall_von = w->s.y;
        }
        k->bereit = 1;
    } else if (art == N_BLOCK) {
        if (r->len % 5) return -1;
        while (r->n < r->len) {
            uint32_t idx = wwn_l32(r); unsigned bl = wwn_l8(r);
            if (idx >= WW_N || bl >= B_ANZ) return -1;
            ww_setze_roh(w, (int)idx, (int)bl);
        }
    } else if (art == N_LAGE) {
        w->zeit = wwn_lf(r, 0, 1); w->tage = (int)wwn_l32(r);
        int ziel = 1;
        for (int i = 1; i < WW_SPIELER; i++) w->mit[i].da = 0;
        for (int i = 0; i < WW_SPIELER; i++) {
            int da = wwn_l8(r) != 0;
            float x = wwn_lf(r, -1, WW_B), y = wwn_lf(r, -30, 200), z = wwn_lf(r, -1, WW_T), gier = wwn_lf(r, -100, 100);
            if (r->fehl) return -1;
            k->mit_da[i] = (uint8_t)da;
            if (i != k->platz && da && ziel < WW_SPIELER) { struct ww_mit* m = &w->mit[ziel++]; m->da = 1; m->x = x; m->y = y; m->z = z; m->gier = gier; }
        }
        for (int i = 0; i < WW_WESEN; i++) {
            struct ww_wesen* e = &w->w[i];
            unsigned a = wwn_l8(r);
            if (a > W_KNALLER) return -1;
            e->art = (int)a;
            if (!a) continue;
            e->x = wwn_lf(r, -2, WW_B + 2); e->y = wwn_lf(r, -30, 200); e->z = wwn_lf(r, -2, WW_T + 2);
            e->gier = wwn_lf(r, -100, 100); e->gang = wwn_lf(r, 0, 1e7f); e->zuend = wwn_lf(r, -1, 10); e->treffer_t = wwn_lf(r, -10, 10);
        }
        for (int i = 0; i < WW_PFEILE; i++) {
            struct ww_pfeil* p = &w->pfeil[i];
            p->da = wwn_l8(r) != 0;
            if (p->da) { p->x = wwn_lf(r, -50, WW_B + 50); p->y = wwn_lf(r, -50, 300); p->z = wwn_lf(r, -50, WW_T + 50); }
        }
        for (int i = 0; i < WW_TIERE; i++) {
            struct ww_tier* t = &w->tier[i];
            unsigned a = wwn_l8(r);
            if (a && !ww_ist_tier((int)a)) return -1;
            t->art = (int)a;
            if (!a) continue;
            wwn_ort_lesen(r, &t->x, &t->y, &t->z);
            t->gier = wwn_l8(r) / 40.0f; t->gang = wwn_l8(r) / 20.0f;
            unsigned f = wwn_l8(r);
            t->kind = f & 1 ? 1 : 0; t->treffer_t = f & 2 ? 0.2f : 0; t->ablage = f & 4 ? 60 : 0;
        }
        for (int i = 0; i < WW_DINGE; i++) {
            struct ww_ding* d = &w->ding[i];
            unsigned a = wwn_l8(r);
            if (a >= I_ANZ) return -1;
            d->was = (int)a;
            if (a) wwn_ort_lesen(r, &d->x, &d->y, &d->z);
        }
    } else if (art == N_SCHADEN) {
        unsigned n = wwn_l8(r);
        if (r->fehl || n > 100) return -1;
        if (k->bereit && !k->geschuetzt) c->ev |= ww_angriff(w, (int)n);
    } else if (art == N_GIB) {
        unsigned was = wwn_l8(r), wieviel = wwn_l8(r); wieviel |= wwn_l8(r) << 8;
        if (r->fehl || !was || was >= I_ANZ || wieviel > 999) return -1;
        ww_gib(w, (int)was, (int)wieviel);
        c->ev |= EV_AUFGEHOBEN;
    } else if (art == N_KISTE) {
        /* der Gast haelt immer nur die eine Truhe bzw. den einen Ofen, in den er gerade sieht */
        uint32_t idx = wwn_l32(r); unsigned was = wwn_l8(r);
        if (r->fehl || idx >= WW_N) return -1;
        if (was == B_TRUHE) {
            struct ww_truhe* t = &w->truhe[0];
            t->idx = (int)idx + 1;
            for (int i = 0; i < I_ANZ; i++) { unsigned v = wwn_l8(r); v |= wwn_l8(r) << 8; t->inv[i] = (uint16_t)(v > 999 ? 999 : v); }
        } else if (was == B_OFEN) {
            struct ww_ofen* o = &w->ofen[0];
            o->idx = (int)idx + 1;
            unsigned ein = wwn_l8(r); uint32_t ne = wwn_l32(r), ko = wwn_l32(r); unsigned aus = wwn_l8(r); uint32_t na = wwn_l32(r);
            o->fort = wwn_lf(r, 0, 2);
            if (ein >= I_ANZ || aus >= I_ANZ || ne > 999 || ko > 999 || na > 999) return -1;
            o->ein = (int)ein; o->n_ein = (int)ne; o->kohle = (int)ko; o->aus = (int)aus; o->n_aus = (int)na;
        } else return -1;
    } else if (art == N_EREIGNIS) {
        c->ev |= (int)(wwn_l8(r) << 7) & (EV_KNALL | EV_SCHUSS | EV_GESCHLAFEN);
    } else return -1;
    return 0;
}
static inline void wwn_klient_neu(struct wwn_klient* k, uint8_t* puffer) {
    wwn_leitung_neu(&k->l, puffer); k->platz = k->bereit = k->voll = k->geschuetzt = 0; k->stille = 0;
    k->zurueck = k->nicht_gemerkt = 0;
    for (int i = 0; i < WW_RUCK_BYTES; i++) k->gemeldet[i] = 0;
    uint8_t p[12] = { 'W', 'W', 'N', WWN_VERSION };
    for (int i = 0; i < 8; i++) p[4 + i] = k->id[i];          /* id vorher setzen */
    wwn_senden(&k->l, N_HALLO, p, 12);
}
/* liefert Ereignisse (EV_...), -1 = Verbindung unbrauchbar */
static inline int wwn_klient_empfang(struct ww_welt* w, struct wwn_klient* k, const uint8_t* d, unsigned len) {
    struct wwn_kctx c = { w, k, 0 };
    return wwn_empfangen(&k->l, d, len, wwn_klient_nachricht, &c) ? -1 : c.ev;
}
static inline void wwn_ich(struct wwn_klient* k, const struct ww_welt* w, int schlaf) {
    uint8_t p[24]; unsigned n = 0;
    wwn_f(p, &n, w->s.x); wwn_f(p, &n, w->s.y); wwn_f(p, &n, w->s.z); wwn_f(p, &n, w->s.gier);
    wwn_u8(p, &n, w->inv[w->leiste[w->wahl]] ? w->leiste[w->wahl] : 0); wwn_u8(p, &n, (unsigned)schlaf);
    wwn_senden(&k->l, N_ICH, p, n);
}
static inline void wwn_tat(struct wwn_klient* k, const struct ww_tat* t) {
    uint8_t p[24]; unsigned n = 0;
    wwn_u8(p, &n, t->art); wwn_u8(p, &n, t->item); wwn_u8(p, &n, t->n); wwn_u8(p, &n, t->n >> 8);
    wwn_u32(p, &n, t->idx); wwn_f(p, &n, t->gier); wwn_f(p, &n, t->neigung);
    wwn_senden(&k->l, N_TAT, p, n);
}
static inline void wwn_schau(struct wwn_klient* k, int idx) {
    uint8_t p[4]; unsigned n = 0; wwn_u32(p, &n, (uint32_t)idx);
    wwn_senden(&k->l, N_SCHAU, p, n);
}
/* dem Gastgeber sagen, was zu merken ist - nur wenn sich etwas geaendert hat */
static inline void wwn_rucksack(struct wwn_klient* k, const struct ww_welt* w) {
    if (!k->bereit) return;
    struct ww_rucksack a;
    for (int i = 0; i < 8; i++) a.id[i] = k->id[i];
    a.x = w->s.x; a.y = w->s.y; a.z = w->s.z; a.gier = w->s.gier;
    while (a.gier > 6.2831853f) a.gier -= 6.2831853f;
    while (a.gier < -6.2831853f) a.gier += 6.2831853f;
    for (int i = 0; i < I_ANZ; i++) a.inv[i] = w->inv[i];
    for (int i = 0; i < 9; i++) a.leiste[i] = w->leiste[i];
    a.wahl = (uint8_t)w->wahl; a.leben = (uint8_t)w->s.leben; a.hunger = (uint8_t)w->s.hunger;
    for (int i = 0; i < 4; i++) a.ruest[i] = w->ruest[i];
    a.bett = w->bett;
    uint8_t p[WW_RUCK_BYTES];
    ww_ruck_schreiben(&a, p);
    int i = 0; while (i < WW_RUCK_BYTES && p[i] == k->gemeldet[i]) i++;
    if (i == WW_RUCK_BYTES) return;
    for (i = 0; i < WW_RUCK_BYTES; i++) k->gemeldet[i] = p[i];
    wwn_senden(&k->l, N_RUCK, p, WW_RUCK_BYTES);
}
#endif
