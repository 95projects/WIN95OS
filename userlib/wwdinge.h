/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2027 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
/* wwdinge.h — alles, was man in "Wuerfelwerk" tun kann: benutzen, bauen, Truhe, Ofen, Felder, Betten, Ruestung,
 * Essen, Tiere und herumliegende Sachen. Wird von wwkern.h eingebunden.
 *
 * Jede Handlung an der Welt ist eine "Tat" (struct ww_tat). Allein, beim Gastgeber und fuer Gaeste laeuft dieselbe
 * Funktion ww_tat_ausfuehren(): Was eine Tat kostet, hat der Handelnde vorher aus seinem Rucksack genommen; was er
 * bekommt (auch die Kosten zurueck, wenn es nicht ging), steht danach in gabe[]. */
#ifndef WWDINGE_H
#define WWDINGE_H

enum { T_NICHTS, T_ABBAU, T_SETZ, T_TUER, T_ACKER, T_SAAT, T_HAU, T_FUETTERN, T_MELKEN, T_SCHEREN, T_SCHUSS,
       T_BETT, T_TRUHE_REIN, T_TRUHE_RAUS, T_OFEN_REIN, T_OFEN_RAUS, T_ANZ };
struct ww_tat { uint8_t art, item; uint16_t n; uint32_t idx; float gier, neigung; };   /* idx: Feld oder Wesen */
/* Wesen unter einer Nummer: 0..WW_WESEN-1 Ungeheuer, dahinter die Tiere */
#define WW_ZIELE (WW_WESEN + WW_TIERE)

/* ─── Essen und Ruestung ─── */
static inline int ww_naehrwert(int g) {
    return g == I_APFEL ? 4 : g == I_EI ? 3 : g == I_FLEISCH ? 3 : g == I_BRATEN ? 9 : g == I_BROT ? 6 : g == I_MILCH ? 4 : g == I_GOLDAPFEL ? 8 : 0;
}
/* 0 = nicht essen (satt), 1 = gegessen */
static inline int ww_essen(struct ww_welt* w, int g) {
    int n = ww_naehrwert(g);
    if (!n || !w->inv[g] || (w->s.hunger >= 20 && g != I_GOLDAPFEL && g != I_MILCH)) return 0;
    w->s.hunger = w->s.hunger + n > 20 ? 20 : w->s.hunger + n;
    if (g == I_GOLDAPFEL) w->s.leben = 20;
    else if (g == I_MILCH) { w->s.leben = w->s.leben + 4 > 20 ? 20 : w->s.leben + 4; ww_gib(w, I_EIMER, 1); }
    ww_nimm(w, g, 1);
    return 1;
}
static inline int ww_ruest_platz(int g) { return g >= I_LEDERHELM && g <= I_DIASTIEFEL ? (g - I_LEDERHELM) % 4 : -1; }
static inline int ww_ruest_punkte(const struct ww_welt* w) {
    static const uint8_t p[3][4] = { { 1, 3, 2, 1 }, { 2, 6, 5, 2 }, { 3, 8, 6, 3 } };
    int s = 0;
    for (int i = 0; i < 4; i++) if (ww_ruest_platz(w->ruest[i]) == i) s += p[(w->ruest[i] - I_LEDERHELM) / 4][i];
    return s;
}
/* anziehen; was vorher getragen wurde, kommt zurueck in den Rucksack */
static inline int ww_anziehen(struct ww_welt* w, int g) {
    int p = ww_ruest_platz(g);
    if (p < 0 || !w->inv[g]) return 0;
    int alt = w->ruest[p];
    ww_nimm(w, g, 1);
    w->ruest[p] = (uint8_t)g;
    if (alt) ww_gib(w, alt, 1);
    return 1;
}
static inline void ww_ausziehen(struct ww_welt* w, int p) { if (w->ruest[p]) { ww_gib(w, w->ruest[p], 1); w->ruest[p] = 0; } }
/* Schaden durch Angriffe (Wesen, Pfeile, Knall): die Ruestung faengt einen Teil ab */
static inline int ww_angriff(struct ww_welt* w, int n) {
    if (n <= 0) return 0;
    int r = n - (n * ww_ruest_punkte(w) + 12) / 25;
    return ww_schaden(w, r < 1 ? 1 : r);
}

/* ─── Aufwachen: am Bett, sonst am Startplatz ─── */
static inline int ww_ist_bett(const struct ww_welt* w, int feld1) {
    if (feld1 < 1 || feld1 > WW_N) return 0;
    int b = w->b[feld1 - 1];
    return b == B_BETT_FUSS || b == B_BETT_KOPF;
}
static inline void ww_aufwachen(struct ww_welt* w) {
    struct ww_spieler* s = &w->s;
    if (ww_ist_bett(w, w->bett)) {
        int i = w->bett - 1;
        s->x = i % WW_B + 0.5f; s->z = (i / WW_B) % WW_T + 0.5f; s->y = (float)(i / (WW_B * WW_T)) + 0.57f;
        if (!ww_frei(w, s->x, s->y, s->z, WW_R, WW_HOCH)) s->y = (float)ww_oben(w, (int)s->x, (int)s->z) + 1.01f;
    } else {
        w->bett = 0;
        s->x = w->spawn_x; s->z = w->spawn_z; s->y = (float)ww_oben(w, (int)s->x, (int)s->z) + 1.01f;
    }
    s->fall_von = s->y; s->vy = 0;
}
/* stoert ein Ungeheuer den Schlaf? */
static inline int ww_unruhe(const struct ww_welt* w, float x, float y, float z) {
    for (int i = 0; i < WW_WESEN; i++) {
        const struct ww_wesen* e = &w->w[i];
        if (e->art && e->art != W_GLIBBER && ww_abs(e->x - x) < 8 && ww_abs(e->z - z) < 8 && ww_abs(e->y - y) < 4) return 1;
    }
    return 0;
}

/* ─── Truhe und Ofen ─── */
static inline struct ww_truhe* ww_truhe_bei(struct ww_welt* w, int idx, int anlegen) {
    for (int i = 0; i < WW_TRUHEN; i++) if (w->truhe[i].idx == idx + 1) return &w->truhe[i];
    if (anlegen) for (int i = 0; i < WW_TRUHEN; i++) if (!w->truhe[i].idx) {
        for (int k = 0; k < I_ANZ; k++) w->truhe[i].inv[k] = 0;
        w->truhe[i].idx = idx + 1; return &w->truhe[i];
    }
    return 0;
}
static inline struct ww_ofen* ww_ofen_bei(struct ww_welt* w, int idx, int anlegen) {
    for (int i = 0; i < WW_OEFEN; i++) if (w->ofen[i].idx == idx + 1) return &w->ofen[i];
    if (anlegen) for (int i = 0; i < WW_OEFEN; i++) if (!w->ofen[i].idx) {
        struct ww_ofen leer = { idx + 1, 0, 0, 0, 0, 0, 0, 0 };
        w->ofen[i] = leer; return &w->ofen[i];
    }
    return 0;
}
static inline int ww_schmelzt(int g) {
    return g == B_EISENERZ ? I_EISEN : g == B_GOLDERZ ? I_GOLD : g == B_SAND ? B_GLAS : g == B_BRUCH ? B_STEIN : g == I_FLEISCH ? I_BRATEN : 0;
}
#define WW_OFEN_S 8.0f            /* Sekunden je Stueck */
#define WW_KOHLE_STUECK 8         /* so viele Stuecke schafft eine Kohle */
static inline void ww_ofen_schritt(struct ww_ofen* o, float dt) {
    int raus = o->n_ein ? ww_schmelzt(o->ein) : 0;
    if (!raus || (o->n_aus && o->aus != raus) || o->n_aus >= 999) { o->fort = 0; return; }
    if (o->glut < 1) {                        /* glut: so viele Stuecke schafft die brennende Kohle noch */
        if (!o->kohle) { o->fort = 0; return; }
        o->kohle--; o->glut = WW_KOHLE_STUECK;
    }
    o->fort += dt / WW_OFEN_S;
    if (o->fort >= 1) { o->fort = 0; o->n_ein--; o->aus = raus; o->n_aus++; o->glut -= 1; }
}

/* ─── Felder ─── */
static inline void ww_feld_dazu(struct ww_welt* w, int idx) {
    for (int i = 0; i < w->nfeld; i++) if (w->feld[i].idx == idx) { w->feld[i].t = 0; return; }
    if (w->nfeld < WW_FELDER) { w->feld[w->nfeld].idx = idx; w->feld[w->nfeld].t = 0; w->nfeld++; }
}
static inline void ww_felder_schritt(struct ww_welt* w, float dt) {
    for (int i = 0; i < w->nfeld; i++) {
        int idx = w->feld[i].idx, b = w->b[idx];
        int x = idx % WW_B, z = (idx / WW_B) % WW_T, y = idx / (WW_B * WW_T);
        if (!ww_weizen(b) || ww_block(w, x, y - 1, z) != B_ACKER) {
            if (ww_weizen(b)) ww_setze_block(w, x, y, z, B_LUFT);
            w->feld[i--] = w->feld[--w->nfeld]; continue;
        }
        if (b == B_WEIZEN3) continue;
        w->feld[i].t += dt;
        if (w->feld[i].t < 30) continue;
        int nass = 0;                              /* Wasser in der Naehe: doppelt so schnell */
        for (int dz = -4; dz <= 4 && !nass; dz++) for (int dx = -4; dx <= 4 && !nass; dx++) nass = ww_wasser(ww_block(w, x + dx, y - 1, z + dz));
        if (w->feld[i].t >= (nass ? 45.0f : 90.0f)) { w->feld[i].t = 0; ww_setze_block(w, x, y, z, b + 1); }
    }
}

/* ─── Herumliegende Sachen ─── */
static inline void ww_ablegen(struct ww_welt* w, int was, int n, float x, float y, float z) {
    int frei = -1; float alt = -1;
    for (int i = 0; i < WW_DINGE; i++) {
        struct ww_ding* d = &w->ding[i];
        if (d->was == was && ww_abs(d->x - x) < 1 && ww_abs(d->z - z) < 1 && ww_abs(d->y - y) < 1) { d->n += n; d->alter = 0; return; }
        float a = d->was ? d->alter : 1e9f;
        if (a > alt) { alt = a; frei = i; }        /* freier Platz, sonst die aelteste Sache */
    }
    struct ww_ding neu = { was, n, x, y, z, 0 };
    w->ding[frei] = neu;
}
static inline void ww_dinge_schritt(struct ww_welt* w, float dt) {
    for (int i = 0; i < WW_DINGE; i++) {
        struct ww_ding* d = &w->ding[i];
        if (!d->was) continue;
        d->alter += dt;
        if (d->alter > 600) { d->was = 0; continue; }
        if (!ww_fest(ww_block(w, ww_floor(d->x), ww_floor(d->y - 0.05f), ww_floor(d->z))) && d->y > 1) d->y -= 4 * dt;
        if (d->alter < 1) continue;
        for (int j = 0; j < WW_SPIELER; j++) {
            const struct ww_mit* m = &w->mit[j];
            if (!m->da || ww_abs(m->x - d->x) > 1.1f || ww_abs(m->z - d->z) > 1.1f || d->y < m->y - 1 || d->y > m->y + 2) continue;
            int neu = w->post[j][d->was] + d->n;
            w->post[j][d->was] = (uint16_t)(neu > 999 ? 999 : neu);
            d->was = 0; break;
        }
    }
}

/* ─── Tiere ─── */
static inline int ww_ist_tier(int art) { return art >= W_HUHN && art < W_ARTEN; }
static inline int ww_futter(int art) { return art == W_HUHN ? I_SAMEN : I_WEIZEN; }
static inline int ww_tierleben(int art) { return art == W_HUHN ? 4 : art == W_SCHAF ? 8 : 10; }
static inline int ww_tier_setzen(struct ww_welt* w, int art, float x, float y, float z) {
    for (int i = 0; i < WW_TIERE; i++) {
        struct ww_tier* t = &w->tier[i];
        if (t->art) continue;
        for (unsigned k = 0; k < sizeof *t; k++) ((uint8_t*)t)[k] = 0;
        t->art = art; t->leben = ww_tierleben(art); t->x = x; t->y = y; t->z = z;
        t->ablage = (float)(ww_zufall(w) % 250); t->gier = (ww_zufall(w) % 628) / 100.0f;
        return i;
    }
    return -1;
}
/* eine kleine Gruppe auf Gras nahe (x,z); 1 = gesetzt */
static inline int ww_herde(struct ww_welt* w, int art, int x, int z, int wieviele) {
    int n = 0;
    for (int k = 0; k < wieviele * 4 && n < wieviele; k++) {
        int ax = x + (int)(ww_zufall(w) % 7) - 3, az = z + (int)(ww_zufall(w) % 7) - 3;
        if (ax < 2 || az < 2 || ax >= WW_B - 2 || az >= WW_T - 2) continue;
        int y = ww_oben(w, ax, az);
        if (ww_block(w, ax, y, az) != B_GRAS || y + 4 >= WW_H || ww_wasser(ww_block(w, ax, y + 1, az))) continue;
        if (ww_tier_setzen(w, art, ax + 0.5f, y + 1.01f, az + 0.5f) >= 0) n++;
    }
    return n;
}
/* neue Welt: je Art eine Herde in Sichtweite des Starts */
static inline void ww_tiere_aussetzen(struct ww_welt* w) {
    for (int art = W_HUHN; art < W_ARTEN; art++) {
        int gesetzt = 0;
        for (int versuch = 0; versuch < 60 && !gesetzt; versuch++) {
            float a = (ww_zufall(w) % 628) / 100.0f, d = 10 + ww_zufall(w) % 30;
            gesetzt = ww_herde(w, art, (int)(w->spawn_x + ww_cos(a) * d), (int)(w->spawn_z + ww_sin(a) * d), 3);
        }
    }
}
/* tagsueber: ist um einen Spieler wenig los, kommt anderswo eine Herde nach */
static inline void ww_tiere_nachschub(struct ww_welt* w) {
    if (ww_nacht(w)) return;
    int wer = (int)(ww_zufall(w) % WW_SPIELER); if (!w->mit[wer].da) wer = 0;
    if (!w->mit[wer].da) return;
    const struct ww_mit* m = &w->mit[wer];
    int nah = 0, frei = 0, fern = -1; float weit = 90;
    for (int i = 0; i < WW_TIERE; i++) {
        const struct ww_tier* t = &w->tier[i];
        if (!t->art) { frei++; continue; }
        float d = ww_abs(t->x - m->x) + ww_abs(t->z - m->z);
        if (d < 60) nah++;
        else if (!t->gehegt && d > weit) { weit = d; fern = i; }
    }
    if (nah >= 8) return;
    if (frei < 3 && fern >= 0) { w->tier[fern].art = 0; frei++; }     /* nie gefuetterte, ferne Tiere machen Platz */
    if (frei < 3) return;
    float a = (ww_zufall(w) % 628) / 100.0f, d = 28 + ww_zufall(w) % 16;
    ww_herde(w, W_HUHN + (int)(ww_zufall(w) % 4), (int)(m->x + ww_cos(a) * d), (int)(m->z + ww_sin(a) * d), 2);
}
static inline void ww_tiere_schritt(struct ww_welt* w, float dt) {
    for (int i = 0; i < WW_TIERE; i++) {
        struct ww_tier* t = &w->tier[i];
        if (!t->art) continue;
        /* ferne Tiere ruhen: kein Laufen, aber sie legen weiter nichts ab, was niemand findet */
        int wer = -1; float d = 1e9f;
        for (int j = 0; j < WW_SPIELER; j++) {
            if (!w->mit[j].da) continue;
            float q = ww_abs(w->mit[j].x - t->x) + ww_abs(w->mit[j].z - t->z);
            if (q < d) { d = q; wer = j; }
        }
        if (wer < 0 || d > 70) continue;
        if (t->y < -5) { t->art = 0; continue; }
        if (t->pause > 0) t->pause -= dt;
        if (t->liebe > 0) t->liebe -= dt;
        if (t->kind > 0) t->kind -= dt;
        else {
            t->ablage += dt;
            float soll = t->art == W_KUH ? 60.0f : 300.0f;        /* Huhn, Schaf, Schwein: alle 5 Minuten */
            if (t->ablage >= soll && t->art != W_KUH) {
                t->ablage = 0;
                ww_ablegen(w, t->art == W_HUHN ? I_EI : t->art == W_SCHAF ? I_WOLLE : I_SAMEN, 1, t->x, t->y + 0.1f, t->z);
            }
            if (t->ablage > soll) t->ablage = soll;
        }
        float v = 0;
        t->denk_t -= dt;
        const struct ww_mit* m = &w->mit[wer];
        float mx = m->x - t->x, mz = m->z - t->z, ab = ww_wurzel(mx * mx + mz * mz) + 0.001f;
        if (t->treffer_t > 0) { t->treffer_t -= dt; t->lauf_x = -mx / ab; t->lauf_z = -mz / ab; v = 3.5f; t->denk_t = 2.5f; }
        else if (t->denk_t > 2.0f && t->leben < ww_tierleben(t->art)) v = 2.5f;                 /* noch auf der Flucht */
        else if (m->hand == ww_futter(t->art) && ab < 10) { t->lauf_x = mx / ab; t->lauf_z = mz / ab; v = ab > 1.6f ? 1.8f : 0; }
        else if (t->liebe > 0) {                                     /* zum Partner; bei ihm gibt es Nachwuchs */
            for (int k = 0; k < WW_TIERE; k++) {
                struct ww_tier* p = &w->tier[k];
                if (k == i || p->art != t->art || p->liebe <= 0) continue;
                float px = p->x - t->x, pz = p->z - t->z, q = ww_wurzel(px * px + pz * pz) + 0.001f;
                if (q > 10) continue;
                t->lauf_x = px / q; t->lauf_z = pz / q; v = 1.2f;
                if (q < 1.4f) {
                    int k2 = ww_tier_setzen(w, t->art, t->x, t->y + 0.05f, t->z);
                    if (k2 >= 0) { w->tier[k2].kind = 300; w->tier[k2].gehegt = 1; w->tier[k2].ablage = 0; }
                    t->liebe = p->liebe = 0; t->pause = p->pause = 120; v = 0;
                }
                break;
            }
        } else {
            if (t->denk_t <= 0) {
                float a = (ww_zufall(w) % 628) / 100.0f, s = ww_zufall(w) % 3 ? 0.0f : 0.8f;
                t->denk_t = 1.0f + (ww_zufall(w) % 30) / 10.0f;
                t->lauf_x = ww_cos(a) * s; t->lauf_z = ww_sin(a) * s;
            }
            v = 1;
        }
        if (v > 0 && (t->lauf_x || t->lauf_z)) t->gier = ww_winkel(t->lauf_x, t->lauf_z);
        int nass = ww_wasser(ww_block(w, ww_floor(t->x), ww_floor(t->y + 0.2f), ww_floor(t->z)));
        t->vy -= (nass ? 4.0f : 22.0f) * dt;
        if (nass) t->vy = t->vy < -1 ? 2.0f : t->vy;
        else if (t->art == W_HUHN && t->vy < -3) t->vy = -3;      /* Huehner flattern */
        float ax = t->x, az = t->z, breit = t->art == W_HUHN ? 0.2f : 0.36f, hoch = t->art == W_HUHN ? 0.6f : 1.0f;
        int f = ww_bewege(w, &t->x, &t->y, &t->z, t->lauf_x * v * dt, t->vy * dt, t->lauf_z * v * dt, breit, hoch);
        t->gang += ww_abs(t->x - ax) + ww_abs(t->z - az);
        if (f & 1) { t->vy = 0; if ((f & 2) && v > 0) t->vy = 7.6f; }   /* ueber eine Stufe - Zaeune sind hoeher */
    }
}
static inline void ww_leben_schritt(struct ww_welt* w, float dt) {
    ww_tiere_schritt(w, dt);
    ww_dinge_schritt(w, dt);
    ww_felder_schritt(w, dt);
    for (int i = 0; i < WW_OEFEN; i++) if (w->ofen[i].idx) ww_ofen_schritt(&w->ofen[i], dt);
    w->tier_t += dt;
    if (w->tier_t > 20) { w->tier_t = 0; ww_tiere_nachschub(w); }
}

/* schlafen alle, die da sind? Dann wird es Morgen */
static inline int ww_alle_schlafen(struct ww_welt* w) {
    int da = 0;
    for (int i = 0; i < WW_SPIELER; i++) { if (!w->mit[i].da) continue; if (!w->mit[i].schlaf) return 0; da++; }
    if (!da || !ww_nacht(w)) return 0;
    w->zeit = 0.03f; w->tage++;
    for (int i = 0; i < WW_SPIELER; i++) w->mit[i].schlaf = 0;
    for (int i = 0; i < WW_WESEN; i++) w->w[i].art = 0;
    return 1;
}

/* ─── Ziele: Ungeheuer und Tiere ─── */
static inline int ww_ziel_wesen(const struct ww_welt* w, int i, float* x, float* y, float* z, float* br, float* ho) {
    if (i < 0 || i >= WW_ZIELE) return 0;
    if (i < WW_WESEN) {
        const struct ww_wesen* e = &w->w[i];
        if (!e->art) return 0;
        *x = e->x; *y = e->y; *z = e->z; *br = ww_breite(e->art); *ho = ww_hoehe(e->art);
        return e->art;
    }
    const struct ww_tier* t = &w->tier[i - WW_WESEN];
    if (!t->art) return 0;
    float g = t->kind > 0 ? 0.6f : 1.0f;
    *x = t->x; *y = t->y; *z = t->z; *br = (t->art == W_HUHN ? 0.25f : 0.45f) * g; *ho = (t->art == W_HUHN ? 0.75f : t->art == W_KUH ? 1.4f : 1.1f) * g;
    return t->art;
}
/* welches liegt in Blickrichtung? -1 = keines */
static inline int ww_wesen_im_blick(const struct ww_welt* w) {
    float dx, dy, dz; ww_richtung(w->s.gier, w->s.neigung, &dx, &dy, &dz);
    struct ww_treffer tr; float wand = ww_ziel(w, &tr) ? tr.t : 4.0f;
    for (float t = 0.3f; t < 3.5f && t < wand; t += 0.15f) {
        float px = w->s.x + dx * t, py = w->s.y + WW_AUGE + dy * t, pz = w->s.z + dz * t;
        for (int i = 0; i < WW_ZIELE; i++) {
            float x, y, z, br, ho;
            if (ww_ziel_wesen(w, i, &x, &y, &z, &br, &ho) && ww_abs(px - x) <= br + 0.1f && ww_abs(pz - z) <= br + 0.1f
                && py >= y - 0.1f && py <= y + ho + 0.1f) return i;
        }
    }
    return -1;
}
/* Treffer mit der Staerke kraft von (vx,vz) aus; gabe[] = Beute */
static inline int ww_treffen(struct ww_welt* w, int i, int kraft, float vx, float vz, uint16_t* gabe) {
    float x, y, z, br, ho;
    int art = ww_ziel_wesen(w, i, &x, &y, &z, &br, &ho);
    if (!art) return 0;
    if (i >= WW_WESEN) {
        struct ww_tier* t = &w->tier[i - WW_WESEN];
        t->leben -= kraft; t->treffer_t = 0.4f;
        if (t->leben > 0) return EV_TREFFER;
        if (t->kind <= 0) {
            if (art == W_HUHN) { gabe[I_FLEISCH] += 1; gabe[I_FEDER] += 1 + ww_zufall(w) % 2; }
            else if (art == W_SCHAF) { gabe[I_FLEISCH] += 1; gabe[I_WOLLE] += 1; }
            else if (art == W_KUH) { gabe[I_FLEISCH] += 2; gabe[I_LEDER] += 1 + ww_zufall(w) % 2; }
            else gabe[I_FLEISCH] += 2;
        }
        t->art = 0;
        return EV_TREFFER | EV_BESIEGT;
    }
    struct ww_wesen* e = &w->w[i];
    e->leben -= kraft;
    e->treffer_t = 0.15f; e->lauf_x = e->x - vx; e->lauf_z = e->z - vz;
    float l = ww_wurzel(e->lauf_x * e->lauf_x + e->lauf_z * e->lauf_z) + 0.001f;
    e->lauf_x /= -l; e->lauf_z /= -l;           /* v ist beim Rueckstoss negativ */
    if (e->leben > 0) return EV_TREFFER;
    if (art == W_ZOMBIE) gabe[ww_zufall(w) % 2 ? I_APFEL : I_SAMEN] += 1;
    else if (art == W_SKELETT) gabe[I_PFEIL] += 2;
    else if (art == W_KNALLER) gabe[I_KOHLE] += 1;
    else if (ww_zufall(w) % 2) gabe[I_APFEL] += 1;
    e->art = 0;
    return EV_TREFFER | EV_BESIEGT;
}
static inline void ww_pfeil_trifft(struct ww_welt* w, struct ww_pfeil* p) {
    for (int i = 0; i < WW_ZIELE; i++) {
        float x, y, z, br, ho;
        if (!ww_ziel_wesen(w, i, &x, &y, &z, &br, &ho) || ww_abs(p->x - x) > br + 0.1f || ww_abs(p->z - z) > br + 0.1f
            || p->y < y || p->y > y + ho) continue;
        uint16_t beute[I_ANZ];
        for (int k = 0; k < I_ANZ; k++) beute[k] = 0;
        ww_treffen(w, i, p->kraft, p->x - p->vx, p->z - p->vz, beute);
        for (int k = 0; k < I_ANZ; k++) w->post[p->von - 1][k] += beute[k];
        p->da = 0;
        return;
    }
}

/* ─── Abbauen und Setzen ─── */
/* Block entfernen; die Ausbeute kommt nach gabe[]. 0 = geht nicht */
static inline int ww_abbau_ausfuehren(struct ww_welt* w, int x, int y, int z, int werkzeug, uint16_t* gabe) {
    int b = ww_block(w, x, y, z);
    if (!ww_in(x, y, z) || b == B_LUFT || ww_wasser(b) || b == B_GRUND) return 0;
    int idx = ww_idx(x, y, z), h = ww_hacke(werkzeug);
    if (b == B_TRUHE) {
        struct ww_truhe* t = ww_truhe_bei(w, idx, 0);
        if (t) { for (int k = 0; k < I_ANZ; k++) gabe[k] += t->inv[k]; t->idx = 0; }
    } else if (b == B_OFEN) {
        struct ww_ofen* o = ww_ofen_bei(w, idx, 0);
        if (o) { if (o->n_ein) gabe[o->ein] += o->n_ein; if (o->n_aus) gabe[o->aus] += o->n_aus; gabe[I_KOHLE] += o->kohle; o->idx = 0; }
    }
    ww_setze_block(w, x, y, z, B_LUFT);
    if (ww_tuer(b)) {                                       /* die andere Haelfte gleich mit */
        for (int dy = -1; dy <= 1; dy += 2) if (ww_block(w, x, y + dy, z) == b) { ww_setze_block(w, x, y + dy, z, B_LUFT); break; }
        gabe[I_TUER]++;
    } else if (b == B_BETT_FUSS || b == B_BETT_KOPF) {
        int sonst = b == B_BETT_FUSS ? B_BETT_KOPF : B_BETT_FUSS;
        static const signed char d[4][2] = { {1,0}, {-1,0}, {0,1}, {0,-1} };
        for (int i = 0; i < 4; i++) if (ww_block(w, x + d[i][0], y, z + d[i][1]) == sonst) { ww_setze_block(w, x + d[i][0], y, z + d[i][1], B_LUFT); break; }
        gabe[I_BETT]++;
    } else if (ww_gatter(b)) gabe[I_GATTER]++;
    else if (ww_weizen(b)) {
        if (b == B_WEIZEN3) { gabe[I_WEIZEN]++; gabe[I_SAMEN] += 1 + ww_zufall(w) % 2; }
        else gabe[I_SAMEN]++;
    } else if (b == B_GRAS || b == B_ACKER) gabe[B_ERDE]++;
    else if (b == B_LAUB) { if (ww_zufall(w) % 8 == 0) gabe[I_APFEL]++; }
    else if (ww_steinartig(b)) {
        int min = b == B_EISENERZ ? 2 : b == B_GOLDERZ || b == B_DIAERZ ? 3 : 1;
        if (h >= min) gabe[b == B_STEIN ? B_BRUCH : b == B_KOHLEERZ ? I_KOHLE : b == B_DIAERZ ? I_DIAMANT : b]++;
    } else gabe[b]++;
    return 1;
}
/* Block, Tuer, Gatter, Bett oder Saat an das leere Feld (x,y,z); gier: Blickrichtung des Setzenden. 0 = geht nicht */
static inline int ww_setzen_ausfuehren(struct ww_welt* w, int x, int y, int z, int g, float gier) {
    int block = g == I_TUER || g == I_GATTER || g == I_BETT ? 0 : g;
    if (!ww_in(x, y, z) || (ww_block(w, x, y, z) != B_LUFT && !ww_wasser(ww_block(w, x, y, z)))) return 0;
    if (block && (g <= B_LUFT || g >= B_ANZ || ww_wasser(g) || g == B_GRUND || (g >= B_ACKER && g != B_ZAUN))) return 0;
    float sg = ww_sin(gier), cg = ww_cos(gier);
    int laengs_x = ww_abs(sg) > ww_abs(cg);                  /* schaut man entlang der x-Achse? */
    int x2 = x, y2 = y, z2 = z;
    if (g == I_TUER) y2++;
    else if (g == I_BETT) { if (laengs_x) x2 += sg > 0 ? 1 : -1; else z2 += cg > 0 ? 1 : -1; }
    if (g == I_TUER || g == I_BETT) {
        if (!ww_in(x2, y2, z2) || ww_block(w, x2, y2, z2) != B_LUFT) return 0;
        if (g == I_BETT && (!ww_fest(ww_block(w, x, y - 1, z)) || !ww_fest(ww_block(w, x2, y2 - 1, z2)))) return 0;
    }
    /* niemand darf darin stehen */
    for (int teil = 0; teil < 2; teil++) {
        int ax = teil ? x2 : x, ay = teil ? y2 : y, az = teil ? z2 : z;
        if (ww_im_weg(ax, ay, az, w->s.x, w->s.y, w->s.z)) return 0;
        for (int i = 0; i < WW_SPIELER; i++) if (w->mit[i].da && ww_im_weg(ax, ay, az, w->mit[i].x, w->mit[i].y, w->mit[i].z)) return 0;
    }
    if (g == I_TUER) { int t = laengs_x ? B_TUER_X : B_TUER_Z; ww_setze_block(w, x, y, z, t); ww_setze_block(w, x, y + 1, z, t); }
    else if (g == I_GATTER) ww_setze_block(w, x, y, z, laengs_x ? B_GATTER_X : B_GATTER_Z);
    else if (g == I_BETT) { ww_setze_block(w, x, y, z, B_BETT_FUSS); ww_setze_block(w, x2, y2, z2, B_BETT_KOPF); }
    else {
        if (g == B_TRUHE && !ww_truhe_bei(w, ww_idx(x, y, z), 1)) return 0;   /* mehr Truhen traegt die Welt nicht */
        if (g == B_OFEN && !ww_ofen_bei(w, ww_idx(x, y, z), 1)) return 0;
        ww_setze_block(w, x, y, z, g);
    }
    return 1;
}
static inline void ww_tuer_schalten(struct ww_welt* w, int x, int y, int z) {
    int b = ww_block(w, x, y, z), neu = 0;
    if (b == B_TUER_X) neu = B_TUER_X_AUF; else if (b == B_TUER_X_AUF) neu = B_TUER_X;
    else if (b == B_TUER_Z) neu = B_TUER_Z_AUF; else if (b == B_TUER_Z_AUF) neu = B_TUER_Z;
    if (neu) {
        for (int dy = -1; dy <= 1; dy += 2) if (ww_block(w, x, y + dy, z) == b) { ww_setze_block(w, x, y + dy, z, neu); break; }
        ww_setze_block(w, x, y, z, neu);
    } else if (b == B_GATTER_AUF) {                          /* zu: passend zu den Nachbarn */
        int laengs = ww_block(w, x, y, z - 1) == B_ZAUN || ww_block(w, x, y, z + 1) == B_ZAUN;
        ww_setze_block(w, x, y, z, laengs ? B_GATTER_X : B_GATTER_Z);
    } else if (ww_gatter(b)) ww_setze_block(w, x, y, z, B_GATTER_AUF);
}

/* ─── Die Tat ausfuehren (nur wer die Welt rechnet). m: wo der Handelnde steht, wer: sein Platz ─── */
static inline int ww_tat_ausfuehren(struct ww_welt* w, const struct ww_tat* t, int wer, const struct ww_mit* m, uint16_t* gabe) {
    int feld = t->art != T_HAU && t->art != T_FUETTERN && t->art != T_MELKEN && t->art != T_SCHEREN && t->art != T_SCHUSS;
    int g = t->item, x = 0, y = 0, z = 0;
    if (g >= I_ANZ) return 0;
    if (feld) {
        if (t->idx >= WW_N) return 0;
        x = (int)(t->idx % WW_B); z = (int)((t->idx / WW_B) % WW_T); y = (int)(t->idx / (WW_B * WW_T));
    }
    switch (t->art) {
    case T_ABBAU: return ww_abbau_ausfuehren(w, x, y, z, g, gabe) ? EV_ABGEBAUT : 0;
    case T_SETZ:
        if (ww_setzen_ausfuehren(w, x, y, z, g, t->gier)) return EV_GESETZT;
        gabe[g]++; return 0;                                 /* ging nicht: zurueckgeben */
    case T_TUER: ww_tuer_schalten(w, x, y, z); return EV_GESETZT;
    case T_ACKER: {
        int b = ww_block(w, x, y, z);
        if ((b != B_GRAS && b != B_ERDE) || ww_block(w, x, y + 1, z) != B_LUFT) return 0;
        ww_setze_block(w, x, y, z, B_ACKER);
        if (b == B_GRAS && ww_zufall(w) % 2) gabe[I_SAMEN]++;
        return EV_GESETZT;
    }
    case T_SAAT:
        if (ww_block(w, x, y, z) != B_LUFT || ww_block(w, x, y - 1, z) != B_ACKER || w->nfeld >= WW_FELDER) { gabe[I_SAMEN]++; return 0; }
        ww_setze_block(w, x, y, z, B_WEIZEN1); ww_feld_dazu(w, (int)t->idx);
        return EV_GESETZT;
    case T_HAU: {
        float ex, ey, ez, br, ho;
        if (!ww_ziel_wesen(w, (int)t->idx, &ex, &ey, &ez, &br, &ho)) return 0;
        if ((ex - m->x) * (ex - m->x) + (ez - m->z) * (ez - m->z) > 36) return 0;
        return ww_treffen(w, (int)t->idx, ww_waffe(g), m->x, m->z, gabe);
    }
    case T_FUETTERN: case T_MELKEN: case T_SCHEREN: {
        struct ww_tier* e = t->idx >= WW_WESEN && t->idx < WW_ZIELE ? &w->tier[t->idx - WW_WESEN] : 0;
        if (t->art == T_FUETTERN) {
            if (!e || !e->art || g != ww_futter(e->art) || e->kind > 0 || e->pause > 0 || e->liebe > 0) { if (g) gabe[g]++; return 0; }
            e->liebe = 30; e->gehegt = 1; e->leben = ww_tierleben(e->art);
            return EV_ESSEN;
        }
        if (t->art == T_MELKEN) {
            if (!e || e->art != W_KUH || e->kind > 0 || e->ablage < 60) { gabe[I_EIMER]++; return 0; }
            e->ablage = 0; gabe[I_MILCH]++; return EV_ESSEN;
        }
        if (!e || e->art != W_SCHAF || e->kind > 0 || e->ablage < 60) return 0;
        e->ablage = 0; gabe[I_WOLLE] += 2 + ww_zufall(w) % 2; return EV_GESETZT;
    }
    case T_SCHUSS: {
        for (int i = 0; i < WW_PFEILE; i++) {
            struct ww_pfeil* p = &w->pfeil[i];
            if (p->da) continue;
            float dx, dy, dz; ww_richtung(t->gier, t->neigung, &dx, &dy, &dz);
            p->da = 1; p->alter = 0; p->von = wer + 1; p->kraft = 6;
            p->x = m->x; p->y = m->y + WW_AUGE - 0.1f; p->z = m->z;
            p->vx = dx * 24; p->vy = dy * 24 + 0.6f; p->vz = dz * 24;
            return EV_SCHUSS;
        }
        gabe[I_PFEIL]++; return 0;
    }
    case T_BETT: return 0;                                   /* nur fuer die Netz-Meldung; siehe ww_benutzen */
    case T_TRUHE_REIN: case T_TRUHE_RAUS: {
        struct ww_truhe* k = ww_block(w, x, y, z) == B_TRUHE ? ww_truhe_bei(w, (int)t->idx, 1) : 0;
        if (t->art == T_TRUHE_REIN) {
            if (!k || !g || k->inv[g] + t->n > 999) { if (g) gabe[g] += t->n; return 0; }
            k->inv[g] += t->n; return EV_GESETZT;
        }
        if (!k || !g || !k->inv[g]) return 0;
        gabe[g] += k->inv[g]; k->inv[g] = 0; return EV_GESETZT;
    }
    case T_OFEN_REIN: {
        struct ww_ofen* o = ww_block(w, x, y, z) == B_OFEN ? ww_ofen_bei(w, (int)t->idx, 1) : 0;
        if (o && g == I_KOHLE && o->kohle + t->n <= 999) { o->kohle += t->n; return EV_GESETZT; }
        if (o && ww_schmelzt(g) && (!o->n_ein || o->ein == g) && o->n_ein + t->n <= 999) { o->ein = g; o->n_ein += t->n; return EV_GESETZT; }
        if (g) gabe[g] += t->n;
        return 0;
    }
    case T_OFEN_RAUS: {
        struct ww_ofen* o = ww_block(w, x, y, z) == B_OFEN ? ww_ofen_bei(w, (int)t->idx, 0) : 0;
        if (!o) return 0;
        if (o->n_aus) { gabe[o->aus] += o->n_aus; o->n_aus = 0; }
        else if (o->n_ein) { gabe[o->ein] += o->n_ein; o->n_ein = 0; o->fort = 0; }
        else if (o->kohle) { gabe[I_KOHLE] += o->kohle; o->kohle = 0; }
        else return 0;
        return EV_GESETZT;
    }
    }
    return 0;
}

/* ─── Was der Spieler mit dem in der Hand tun will ─── */
/* Ergebnis: */
enum { BN_NICHTS, BN_TAT /* *t ausfuehren */, BN_GEGESSEN, BN_ANGEZOGEN, BN_TRUHE, BN_OFEN, BN_BETT };
/* Rechte Taste / R. Kosten einer Tat werden hier schon aus dem Rucksack genommen. */
static inline int ww_benutzen_plan(struct ww_welt* w, struct ww_tat* t) {
    int g = w->leiste[w->wahl];
    if (g && !w->inv[g]) g = 0;
    struct ww_tat leer = { T_NICHTS, (uint8_t)g, 1, 0, w->s.gier, w->s.neigung };
    *t = leer;
    int e = ww_wesen_im_blick(w);
    if (e >= WW_WESEN) {
        const struct ww_tier* tier = &w->tier[e - WW_WESEN];
        t->idx = (uint32_t)e;
        if (g == ww_futter(tier->art)) t->art = T_FUETTERN;
        else if (g == I_EIMER && tier->art == W_KUH) t->art = T_MELKEN;
        else if (g == I_SCHERE && tier->art == W_SCHAF) t->art = T_SCHEREN;
        if (t->art) { if (t->art != T_SCHEREN) ww_nimm(w, g, 1); return BN_TAT; }
    }
    struct ww_treffer z;
    if (ww_ziel(w, &z)) {
        t->idx = (uint32_t)ww_idx(z.x, z.y, z.z);
        if (z.block == B_TRUHE) return BN_TRUHE;
        if (z.block == B_OFEN) return BN_OFEN;
        if (ww_tuer(z.block) || ww_gatter(z.block)) { t->art = T_TUER; return BN_TAT; }
        if (z.block == B_BETT_FUSS || z.block == B_BETT_KOPF) { t->art = T_BETT; return BN_BETT; }
    }
    if (ww_ruest_platz(g) >= 0) return ww_anziehen(w, g) ? BN_ANGEZOGEN : BN_NICHTS;
    if (ww_naehrwert(g)) return ww_essen(w, g) ? BN_GEGESSEN : BN_NICHTS;
    if (g == I_BOGEN) {
        if (!w->inv[I_PFEIL]) return BN_NICHTS;
        ww_nimm(w, I_PFEIL, 1); t->art = T_SCHUSS; return BN_TAT;
    }
    if (!ww_ziel(w, &z)) return BN_NICHTS;
    if (g == I_FELDHACKE) {
        if (z.block != B_GRAS && z.block != B_ERDE) return BN_NICHTS;
        t->art = T_ACKER; return BN_TAT;
    }
    int x = z.x + z.fx, y = z.y + z.fy, zz = z.z + z.fz;
    if (ww_weizen(z.block)) { x = z.x; y = z.y; zz = z.z; }
    if (!ww_in(x, y, zz)) return BN_NICHTS;
    t->idx = (uint32_t)ww_idx(x, y, zz);
    if (g == I_SAMEN) {
        if (z.block != B_ACKER || z.fy != 1 || ww_block(w, x, y, zz) != B_LUFT) return BN_NICHTS;
        t->art = T_SAAT;
    } else if (g == I_TUER || g == I_GATTER || g == I_BETT || (g > B_LUFT && g < B_ANZ)) {
        int da = ww_block(w, x, y, zz);
        if (ww_fest(da) || (da != B_LUFT && !ww_wasser(da)) || (ww_sperre(g < B_ANZ ? g : B_ERDE) > 0 && ww_im_weg(x, y, zz, w->s.x, w->s.y, w->s.z))) return BN_NICHTS;
        t->art = T_SETZ;
    } else return BN_NICHTS;
    ww_nimm(w, g, 1);
    return BN_TAT;
}
/* Linke Taste / F auf ein Wesen oder mit dem Bogen; 0 = nichts davon (dann wird abgebaut) */
static inline int ww_angriff_plan(struct ww_welt* w, struct ww_tat* t) {
    int g = w->leiste[w->wahl], e = ww_wesen_im_blick(w);
    if (g && !w->inv[g]) g = 0;
    struct ww_tat leer = { T_NICHTS, (uint8_t)g, 1, 0, w->s.gier, w->s.neigung };
    *t = leer;
    if (e >= 0) { t->art = T_HAU; t->idx = (uint32_t)e; return 1; }
    if (g == I_BOGEN && w->inv[I_PFEIL]) { ww_nimm(w, I_PFEIL, 1); t->art = T_SCHUSS; return 1; }
    return 0;
}
/* was der Gastgeber (oder der einzige Spieler) sofort selbst ausfuehrt */
static inline int ww_selbst_tun(struct ww_welt* w, const struct ww_tat* t) {
    uint16_t gabe[I_ANZ];
    for (int i = 0; i < I_ANZ; i++) gabe[i] = 0;
    struct ww_mit ich = { 1, w->s.x, w->s.y, w->s.z, w->s.gier, 0, 0, 0 };
    int ev = ww_tat_ausfuehren(w, t, 0, &ich, gabe);
    for (int i = 1; i < I_ANZ; i++) if (gabe[i]) ww_gib(w, i, gabe[i]);
    return ev;
}
/* was fuer den eigenen Spieler aufgehoben oder mit Pfeilen erbeutet wurde */
static inline int ww_post_holen(struct ww_welt* w) {
    int ev = 0;
    for (int i = 1; i < I_ANZ; i++) if (w->post[0][i]) { ww_gib(w, i, w->post[0][i]); w->post[0][i] = 0; ev = EV_AUFGEHOBEN; }
    return ev;
}

/* Kurzformen fuer das Alleinspiel (und die Pruefung am PC) */
static inline int ww_benutzen(struct ww_welt* w) {
    struct ww_tat t;
    int r = ww_benutzen_plan(w, &t);
    return r == BN_TAT ? ww_selbst_tun(w, &t) : r == BN_GEGESSEN ? EV_ESSEN : r == BN_ANGEZOGEN ? EV_GESETZT : 0;
}
static inline int ww_angreifen(struct ww_welt* w) {
    struct ww_tat t;
    return ww_angriff_plan(w, &t) ? ww_selbst_tun(w, &t) | EV_TREFFER : 0;
}
static inline int ww_abbauen(struct ww_welt* w, float dt) {
    struct ww_treffer z;
    if (!ww_abbau_fortschritt(w, dt, &z)) return 0;
    struct ww_tat t = { T_ABBAU, w->leiste[w->wahl], 1, (uint32_t)ww_idx(z.x, z.y, z.z), 0, 0 };
    return ww_selbst_tun(w, &t);
}
#endif
