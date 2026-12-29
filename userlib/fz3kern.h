/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
/*
 * fz3kern.h — 3D-Weichkoerper-Fahrzeugphysik fuer "Fahrzeug" (Win95OS), Header-only, ohne Systemaufrufe.
 * Am PC pruefbar: tools/fz3_test.c.
 *
 * Modell (Meter/Kilogramm/Sekunden; x = Fahrtrichtung beim Start, y = oben, z = rechts):
 *   - Knoten (Punktmassen) + Balken (Feder/Daempfer). Die Karosserie ist ein Gitter aus 5 Querschnitten zu je 4 Ecken, jede
 *     Zelle ist rundum mit Balken ausgesteift. Ueberschreitet die Dehnung die Fliessgrenze, aendert sich die Ruhelaenge
 *     BLEIBEND (Beule); weit darueber bricht der Balken. Stark gestauchte Balken werden hart (Knautschzone).
 *   - Vier Raeder: Knoten mit Radius und Drehzahl; Reifen als Feder-Daempfer, Haftreibung nach Laengs- und Quer-Schlupf
 *     (Reibungsgrenze), Antrieb (Hinterrad oder Allrad), Lenkung der Vorderraeder, Bremse, Handbremse.
 *   - Gelaende: Hoehenfeld als Funktion h(x,z) (je Strecke); dazu Quader (Mauern, Pfosten, Bloecke).
 * Ehrlich: kein Selbst-Stoss der Karosserie (zerknitterte Teile koennen sich durchdringen), Reifen sind Punktkontakte,
 * einfache Reibung. Es ist ein Spiel, kein Crash-Simulator.
 */
#ifndef FZ3KERN_H
#define FZ3KERN_H

#include <stdint.h>

#define F3_MAXK   28
#define F3_MAXB   128
#define F3_MAXBOX 12
#define F3_SUB    16             /* Teilschritte je Bild (dt = 1/60/16) */
#define F3_G      9.81f
#define F3_STRECKEN 5
#define F3_STADT 4                  /* Stadt mit Verkehr (userlib/fz3verkehr.h) */
#define F3_BASIS  3                 /* eingebaute Fahrzeuge */
#define F3_MAXTYP 24                /* eingebaute + Mod-Fahrzeuge (userlib/fz3mod.h) */

typedef struct { float x, y, z, vx, vy, vz, m, r; int rad; } f3_k;
typedef struct {
    int a, b;
    float l0, l0o;               /* aktuelle / urspruengliche Ruhelaenge */
    float k, d;
    float fliess, bruch;         /* Dehnung (relativ), ab der es bleibend nachgibt / bricht */
    int typ;                     /* 0 Karosserie, 2 Radarm */
    int gebrochen;
    float dmg;                   /* bleibende Verformung, relativ */
} f3_b;
typedef struct { int k; float r, traeg, om, ph; int antrieb, hinten, lenk; float schlupf; } f3_r;
typedef struct { float x0, z0, x1, z1, h; int art; } f3_box;          /* art 0 Beton, 1 Pfosten, 2 Block */

typedef struct {
    const char* name;
    float sx, sy, sz;            /* Formfaktor Laenge/Hoehe/Breite (1 = Kleinwagen) */
    float masse;
    float moment;                /* Nm je Antriebsrad */
    int   allrad;
    float radr;                  /* Radradius */
    float bodenh;                /* Hoehe der unteren Karosseriekante ueber dem Boden */
    float feder, daempf;         /* Reifen */
    float bremse;                /* Nm je Rad */
    float vmax;                  /* m/s */
    float steif;
    uint32_t lack;
    float uh[5];                 /* Hoehe der oberen Kante je Querschnitt */
    int gl_seite, gl_front, gl_heck;   /* Zwischenraum (0..3) mit Seitenfenster / Frontscheibe / Heckscheibe, -1 = keins */
} f3_typ;

typedef struct {
    f3_k k[F3_MAXK]; int nk, nkoerper;
    f3_b b[F3_MAXB]; int nb;
    f3_r r[4]; int nr;
    const f3_typ* typ;
    int strecke;
    f3_box box[F3_MAXBOX]; int nbox;
    float gas;                   /* -1..1 */
    float lenk;                  /* -1..1 (+ = rechts) */
    float bremse_t;              /* Restzeit Bremse (s) */
    int   hbremse;
    float startx, startz;
    float zeit, weite, vmax_ist, aufprall, aufprall_max, dmg_prozent;
    int   gebrochen_n, sturz;
    float fenster_t, fenster_dv;
    float kontakt_n[F3_MAXK];    /* Stossimpuls je Knoten im letzten Bild (fuer Funken/Staub) */
    int   kontakt_art[F3_MAXK];
    float delta;                 /* aktueller Lenkwinkel (rad) */
    int   nan_reset;
} f3_welt;

/* ───────── Hilfen ───────── */
static inline float f3_abs(float x) { return x < 0 ? -x : x; }
static inline float f3_sqrt(float x) { return x <= 0 ? 0.0f : __builtin_sqrtf(x); }
static inline float f3_min(float a, float b) { return a < b ? a : b; }
static inline float f3_max(float a, float b) { return a > b ? a : b; }
static inline float f3_klemm(float x, float lo, float hi) { return x < lo ? lo : (x > hi ? hi : x); }
static inline int f3_ok(float x) { return x == x && x < 1e7f && x > -1e7f; }

static float f3_sin(float x) {
    const float PI = 3.14159265f;
    x -= 2.0f * PI * (float)(int)(x / (2.0f * PI));
    if (x > PI) x -= 2.0f * PI;
    if (x < -PI) x += 2.0f * PI;
    if (x > PI * 0.5f) x = PI - x;
    else if (x < -PI * 0.5f) x = -PI - x;
    float x2 = x * x;
    return x * (1.0f - x2 / 6.0f * (1.0f - x2 / 20.0f * (1.0f - x2 / 42.0f * (1.0f - x2 / 72.0f))));
}
static inline float f3_cos(float x) { return f3_sin(x + 1.57079633f); }
static float f3_glatt(float a, float b, float x) {
    float t = f3_klemm((x - a) / (b - a), 0.0f, 1.0f);
    return t * t * (3.0f - 2.0f * t);
}

/* ───────── Strecken ───────── */
static const char* const F3_STRECKE_NAME[F3_STRECKEN] = { "Huegelland", "Crashtest", "Schanzen-Park", "Bergstrasse", "Stadt" };
static const char* const F3_STRECKE_TEXT[F3_STRECKEN] = {
    "Weite Huegel, freie Fahrt.",
    "Mauer, Pfosten und Bloecke.",
    "Rampen ueber tiefe Graeben.",
    "Bergauf, am Ende eine Klippe.",
    "Verkehr, Kreuzungen und Ampeln.",
};
static const char* const F3_STRECKE_HI[F3_STRECKEN] = { "F3H", "F3C", "F3S", "F3B", "F3V" };
static const char* const F3_STRECKE_EINHEIT[F3_STRECKEN] = { "m", "% Schaden", "m", "m", "m" };

static inline float f3_strasse_z(float x) { return 18.0f * f3_sin(x / 55.0f); }

static float f3_hoehe(int s, float x, float z) {
    if (s == 0) {
        float a = f3_glatt(10.0f, 60.0f, x);
        return a * (1.8f * f3_sin(x / 17.0f + 0.6f * f3_sin(z / 23.0f)) + 1.1f * f3_sin(z / 13.0f + x / 41.0f)
                    + 0.35f * f3_sin(x / 4.3f + z / 5.1f));
    }
    if (s == 1 || s == F3_STADT) return 0.0f;
    if (s == 2) {
        float hr = 0;
        if (x >= 70.0f && x < 84.0f) hr = 3.0f * (x - 70.0f) / 14.0f;
        else if (x >= 84.0f && x < 104.0f) hr = -8.0f;
        else if (x >= 170.0f && x < 188.0f) hr = 4.5f * (x - 170.0f) / 18.0f;
        else if (x >= 188.0f && x < 218.0f) hr = -12.0f;
        else if (x >= 270.0f && x < 282.0f) hr = 2.2f * (x - 270.0f) / 12.0f;
        float m = 1.0f - f3_glatt(8.0f, 9.5f, f3_abs(z));
        return hr * m;
    }
    {
        float h = x < 10.0f ? 0.0f : (x - 10.0f) * 0.06f;
        float zc = f3_strasse_z(x);
        float dz = f3_abs(z - zc);
        h += f3_klemm((x - 10.0f) / 30.0f, 0.0f, 1.0f) * (0.10f * f3_sin(x / 3.1f) + 0.06f * f3_sin(x / 1.3f + z));
        h += f3_klemm(dz - 5.0f, 0.0f, 14.0f) * 0.7f;
        if (x > 360.0f) h -= 40.0f * f3_glatt(360.0f, 364.0f, x);
        return h;
    }
}

static void f3_normale(int s, float x, float z, float* nx, float* ny, float* nz) {
    const float e = 0.2f;
    float hx = (f3_hoehe(s, x + e, z) - f3_hoehe(s, x - e, z)) / (2 * e);
    float hz = (f3_hoehe(s, x, z + e) - f3_hoehe(s, x, z - e)) / (2 * e);
    float l = f3_sqrt(hx * hx + 1.0f + hz * hz);
    *nx = -hx / l; *ny = 1.0f / l; *nz = -hz / l;
}

static void f3_strecke_bauen(f3_welt* w, int id) {
    w->strecke = id; w->nbox = 0;
#define BOX(a, b, c, d, hh, art_) do { f3_box* q = &w->box[w->nbox++]; q->x0 = a; q->z0 = b; q->x1 = c; q->z1 = d; q->h = hh; q->art = art_; } while (0)
    if (id == 1) {
        BOX(150, -16, 154, 16, 4.0f, 0);          /* Betonwand */
        BOX(60, -3, 62, 3, 0.9f, 2);              /* niedrige Barriere */
        BOX(100, -0.3f, 100.6f, 0.3f, 3.0f, 1);   /* Pfosten */
        BOX(100, 5.7f, 100.6f, 6.3f, 3.0f, 1);
        BOX(100, -6.3f, 100.6f, -5.7f, 3.0f, 1);
        BOX(120, 6, 124, 10, 1.5f, 2);            /* Bloecke */
        BOX(120, -10, 124, -6, 1.5f, 2);
        BOX(135, -2, 138, 2, 2.0f, 2);
    }
#undef BOX
}

/* ───────── Stadt: Raster aus Strassen (alle 80 m, x und z von 0 bis 400), dazwischen Haeuserbloecke, rundum eine Mauer ───────── */
#define F3_ST_ABST 80.0f
#define F3_ST_N    6                 /* Strassen je Richtung */
#define F3_ST_HALB 5.5f              /* halbe Fahrbahnbreite */
#define F3_ST_HAUS 9.0f              /* Abstand der Haeuser von der Strassenmitte */
#define F3_ST_ENDE (F3_ST_ABST * (F3_ST_N - 1))
static float f3_haus_hoehe(int i, int j) { return 6.0f + (float)((unsigned)(i * 7 + j * 13 + i * j * 3 + 40) % 11u); }
static void f3_block(int i, int j, f3_box* b) {
    b->x0 = (float)i * F3_ST_ABST + F3_ST_HAUS; b->x1 = (float)(i + 1) * F3_ST_ABST - F3_ST_HAUS;
    b->z0 = (float)j * F3_ST_ABST + F3_ST_HAUS; b->z1 = (float)(j + 1) * F3_ST_ABST - F3_ST_HAUS;
    b->h = f3_haus_hoehe(i, j); b->art = 3;
}
/* die Quader in der Naehe eines Punktes (hoechstens 5) */
static int f3_stadt_boxen(float x, float z, f3_box* aus) {
    int n = 0, i = (int)(x / F3_ST_ABST), j = (int)(z / F3_ST_ABST);
    if (x >= 0 && z >= 0 && i < F3_ST_N - 1 && j < F3_ST_N - 1) f3_block(i, j, &aus[n++]);
    float a = -F3_ST_HAUS, e = F3_ST_ENDE + F3_ST_HAUS;
    if (x < a + 2.0f) aus[n++] = (f3_box){ a - 30.0f, a - 30.0f, a, e + 30.0f, 5.0f, 0 };
    if (x > e - 2.0f) aus[n++] = (f3_box){ e, a - 30.0f, e + 30.0f, e + 30.0f, 5.0f, 0 };
    if (z < a + 2.0f) aus[n++] = (f3_box){ a - 30.0f, a - 30.0f, e + 30.0f, a, 5.0f, 0 };
    if (z > e - 2.0f) aus[n++] = (f3_box){ a - 30.0f, e, e + 30.0f, e + 30.0f, 5.0f, 0 };
    return n;
}

/* ───────── Fahrzeuge ───────── */
static f3_typ F3_TYP[F3_MAXTYP] = {
    { "Kleinwagen", 1.00f, 1.00f, 1.00f,  850.0f,  650.0f, 0, 0.30f, 0.42f, 42000.0f, 2800.0f, 700.0f, 34.0f, 1.00f, 0x00C03030u,
      { 1.05f, 1.50f, 1.50f, 1.00f, 0.90f }, 1, 2, 0 },
    { "Pickup",     1.18f, 1.20f, 1.12f, 1700.0f,  520.0f, 1, 0.40f, 0.55f, 70000.0f, 4800.0f, 1100.0f, 32.0f, 1.25f, 0x003060B0u,
      { 0.95f, 1.60f, 1.65f, 1.05f, 0.95f }, 1, 2, -1 },
    { "Rennwagen",  1.05f, 0.72f, 1.05f,  720.0f,  760.0f, 0, 0.28f, 0.30f, 60000.0f, 3200.0f, 800.0f, 52.0f, 0.85f, 0x00E0C020u,
      { 0.85f, 1.10f, 1.10f, 0.80f, 0.62f }, 1, 2, 0 },
};

static int f3_typen = F3_BASIS;       /* aktuelle Anzahl (Mods haengen sich hinten an) */
#define F3_TYPEN f3_typen

static void f3_balken(f3_welt* w, int a, int b, float k, float fl, float bruch, int typ, float dmpf) {
    if (w->nb >= F3_MAXB) return;
    f3_b* s = &w->b[w->nb++];
    float dx = w->k[b].x - w->k[a].x, dy = w->k[b].y - w->k[a].y, dz = w->k[b].z - w->k[a].z;
    s->a = a; s->b = b;
    s->l0 = s->l0o = f3_sqrt(dx * dx + dy * dy + dz * dz);
    s->k = k;
    float mm = f3_min(w->k[a].m, w->k[b].m);
    s->d = 2.0f * dmpf * f3_sqrt(k * mm);
    s->fliess = fl; s->bruch = bruch; s->typ = typ; s->gebrochen = 0; s->dmg = 0;
}

/* Knoten-Indizes: Querschnitt st (0..4), Ecke e: 0 links unten, 1 rechts unten, 2 links oben, 3 rechts oben; Raeder 20..23 */
#define F3_KN(st, e) ((st) * 4 + (e))

static void f3_auto_bauen(f3_welt* w, const f3_typ* t, float x0, float z0) {
    static const float SX[5] = { -1.95f, -1.00f, 0.0f, 1.00f, 1.95f };
    static const float BR[5] = { 0.78f, 0.80f, 0.80f, 0.82f, 0.80f };      /* halbe Breite unten */
    static const float BO[5] = { 0.74f, 0.72f, 0.72f, 0.78f, 0.78f };      /* halbe Breite oben */
    w->nk = 0; w->nb = 0; w->nr = 0;
    /* Boden unter dem Fahrzeug: hoechster Punkt */
    float hb = -1e9f;
    for (int i = -2; i <= 2; i++) for (int j = -1; j <= 1; j++) {
        float h = f3_hoehe(w->strecke, x0 + (float)i * 0.9f * t->sx, z0 + (float)j * 0.9f * t->sz);
        if (h > hb) hb = h;
    }
    float base = hb + 0.02f;
    int nk = 20;
    float masse_rad = t->masse * 0.02f;
    float masse_k = (t->masse - 4 * masse_rad) / (float)nk;
    for (int st = 0; st < 5; st++) {
        for (int e = 0; e < 4; e++) {
            f3_k* n = &w->k[w->nk++];
            int oben = e >= 2, rechts = e & 1;
            float hw = (oben ? BO[st] : BR[st]) * t->sz;
            n->x = x0 + SX[st] * t->sx;
            n->y = base + (oben ? t->uh[st] * t->sy : t->bodenh);
            n->z = z0 + (rechts ? hw : -hw);
            n->vx = n->vy = n->vz = 0; n->m = masse_k; n->r = 0.08f; n->rad = 0;
        }
    }
    w->nkoerper = nk;
    /* Raeder: 0 hinten links, 1 hinten rechts, 2 vorn links, 3 vorn rechts */
    float rxs[2] = { -1.38f * t->sx, 1.32f * t->sx };
    for (int i = 0; i < 4; i++) {
        f3_k* n = &w->k[w->nk++];
        int vorn = i >= 2, rechts = i & 1;
        n->x = x0 + rxs[vorn]; n->y = base + t->radr;
        n->z = z0 + (rechts ? 1.0f : -1.0f) * 0.96f * t->sz;
        n->vx = n->vy = n->vz = 0; n->m = masse_rad; n->r = t->radr; n->rad = 1;
        f3_r* r = &w->r[w->nr++];
        r->k = w->nk - 1; r->r = t->radr; r->traeg = 0.5f * masse_rad * t->radr * t->radr * 1.6f;
        r->om = 0; r->ph = 0; r->schlupf = 0;
        r->hinten = !vorn; r->lenk = vorn;
        r->antrieb = t->allrad ? 1 : !vorn;
    }
    /* Karosserienetz */
    float ks = t->steif * (t->masse / 850.0f) * 0.42f;
    for (int st = 0; st < 5; st++) {
        int kab = st >= 1 && st <= 3;
        float k = (kab ? 6.0e5f : 3.0e5f) * ks, fl = kab ? 0.045f : 0.065f;
        int LL = F3_KN(st, 0), LR = F3_KN(st, 1), UL = F3_KN(st, 2), UR = F3_KN(st, 3);
        f3_balken(w, LL, LR, k, fl, 0.55f, 0, 0.12f); f3_balken(w, UL, UR, k, fl, 0.55f, 0, 0.12f);
        f3_balken(w, LL, UL, k, fl, 0.55f, 0, 0.12f); f3_balken(w, LR, UR, k, fl, 0.55f, 0, 0.12f);
        f3_balken(w, LL, UR, k, fl, 0.55f, 0, 0.12f); f3_balken(w, LR, UL, k, fl, 0.55f, 0, 0.12f);
    }
    for (int st = 0; st < 4; st++) {
        int kab = st >= 1 && st <= 2;
        float k = (kab ? 6.0e5f : 3.0e5f) * ks, fl = kab ? 0.045f : 0.065f;
        int A[4], B[4];
        for (int e = 0; e < 4; e++) { A[e] = F3_KN(st, e); B[e] = F3_KN(st + 1, e); }
        for (int e = 0; e < 4; e++) f3_balken(w, A[e], B[e], k, fl, 0.55f, 0, 0.12f);
        f3_balken(w, A[0], B[2], k, fl, 0.55f, 0, 0.12f); f3_balken(w, A[2], B[0], k, fl, 0.55f, 0, 0.12f);   /* links */
        f3_balken(w, A[1], B[3], k, fl, 0.55f, 0, 0.12f); f3_balken(w, A[3], B[1], k, fl, 0.55f, 0, 0.12f);   /* rechts */
        f3_balken(w, A[2], B[3], k, fl, 0.55f, 0, 0.12f); f3_balken(w, A[3], B[2], k, fl, 0.55f, 0, 0.12f);   /* oben */
        f3_balken(w, A[0], B[1], k, fl, 0.55f, 0, 0.12f); f3_balken(w, A[1], B[0], k, fl, 0.55f, 0, 0.12f);   /* unten */
    }
    /* Radaufhaengung: Nabe starr an sechs Karosserieknoten; Federung steckt im Reifen */
    float karm = 7.0e5f * (t->masse / 850.0f);
    for (int i = 0; i < 4; i++) {
        int rk = nk + i, vorn = i >= 2, rechts = i & 1;
        int s0 = vorn ? 3 : 0, s1 = vorn ? 4 : 1;
        int se = rechts ? 1 : 0, so = rechts ? 0 : 1;     /* eigene / gegenueberliegende Seite */
        int eg[6] = { F3_KN(s0, se), F3_KN(s1, se), F3_KN(s0, 2 + se), F3_KN(s1, 2 + se), F3_KN(s0, so), F3_KN(s1, so) };
        for (int j = 0; j < 6; j++) f3_balken(w, eg[j], rk, karm, 0.07f, 0.60f, 2, 0.15f);
    }
    w->gas = 0; w->lenk = 0; w->bremse_t = 0; w->hbremse = 0; w->delta = 0;
    w->typ = t;
    w->startx = x0; w->startz = z0;
    w->zeit = 0; w->weite = 0; w->vmax_ist = 0; w->aufprall = 0; w->aufprall_max = 0; w->dmg_prozent = 0;
    w->gebrochen_n = 0; w->sturz = 0; w->fenster_t = 0; w->fenster_dv = 0; w->nan_reset = 0;
    for (int i = 0; i < F3_MAXK; i++) { w->kontakt_n[i] = 0; w->kontakt_art[i] = 0; }
}

static void f3_schwerpunkt(const f3_welt* w, float* x, float* y, float* z, float* vx, float* vy, float* vz) {
    float sx = 0, sy = 0, sz = 0, svx = 0, svy = 0, svz = 0, sm = 0;
    for (int i = 0; i < w->nkoerper; i++) {
        const f3_k* n = &w->k[i];
        sx += n->x * n->m; sy += n->y * n->m; sz += n->z * n->m;
        svx += n->vx * n->m; svy += n->vy * n->m; svz += n->vz * n->m; sm += n->m;
    }
    *x = sx / sm; *y = sy / sm; *z = sz / sm; *vx = svx / sm; *vy = svy / sm; *vz = svz / sm;
}

/* ───────── Kontakte ───────── */

/* Harter Stoss eines Karosserie- oder Radknotens an einer Flaeche (Normale n, Eindringtiefe pen) */
static void f3_stoss(f3_welt* w, int i, float nx, float ny, float nz, float pen) {
    f3_k* n = &w->k[i];
    if (pen > 0.5f) pen = 0.5f;
    n->x += nx * pen; n->y += ny * pen; n->z += nz * pen;
    float vn = n->vx * nx + n->vy * ny + n->vz * nz;
    float jn = 0;
    if (vn < 0) {
        const float rest = 0.12f;
        jn = -vn * (1.0f + rest) * n->m;
        n->vx -= (1.0f + rest) * vn * nx; n->vy -= (1.0f + rest) * vn * ny; n->vz -= (1.0f + rest) * vn * nz;
        w->kontakt_n[i] += jn;
    }
    w->kontakt_art[i] = 1;
    float vn2 = n->vx * nx + n->vy * ny + n->vz * nz;
    float tx = n->vx - vn2 * nx, ty = n->vy - vn2 * ny, tz = n->vz - vn2 * nz;
    float vt = f3_sqrt(tx * tx + ty * ty + tz * tz);
    if (vt > 1e-5f && jn > 0) {
        float jt = f3_min(vt * n->m, 0.55f * jn);
        float f = jt / n->m / vt;
        n->vx -= tx * f; n->vy -= ty * f; n->vz -= tz * f;
    }
}

static void f3_quader(f3_welt* w, int i) {
    f3_k* n = &w->k[i];
    float rr = n->r;
    f3_box st[6]; int ns = w->strecke == F3_STADT ? f3_stadt_boxen(n->x, n->z, st) : 0;
    for (int q = 0; q < w->nbox + ns; q++) {
        const f3_box* b = q < w->nbox ? &w->box[q] : &st[q - w->nbox];
        if (n->x < b->x0 - rr || n->x > b->x1 + rr || n->z < b->z0 - rr || n->z > b->z1 + rr || n->y > b->h + rr) continue;
        float p[5] = { n->x - (b->x0 - rr), (b->x1 + rr) - n->x, n->z - (b->z0 - rr), (b->z1 + rr) - n->z, (b->h + rr) - n->y };
        int m = 0;
        for (int j = 1; j < 5; j++) if (p[j] < p[m]) m = j;
        static const float NN[5][3] = { { -1, 0, 0 }, { 1, 0, 0 }, { 0, 0, -1 }, { 0, 0, 1 }, { 0, 1, 0 } };
        f3_stoss(w, i, NN[m][0], NN[m][1], NN[m][2], p[m]);
    }
}

/* Rad-Hilfsvektoren (Fahrtrichtung der Achsen) */
typedef struct { float fx, fz; } f3_dir;
static f3_dir f3_fahrtrichtung(const f3_welt* w) {
    const f3_k* a = &w->k[w->r[0].k]; const f3_k* b = &w->k[w->r[1].k];
    const f3_k* c = &w->k[w->r[2].k]; const f3_k* d = &w->k[w->r[3].k];
    float fx = (c->x + d->x - a->x - b->x) * 0.5f, fz = (c->z + d->z - a->z - b->z) * 0.5f;
    float l = f3_sqrt(fx * fx + fz * fz);
    f3_dir r;
    if (l < 1e-4f) { r.fx = 1; r.fz = 0; } else { r.fx = fx / l; r.fz = fz / l; }
    return r;
}

static void f3_gelaende_knoten(f3_welt* w, int i) {
    f3_k* n = &w->k[i];
    float h = f3_hoehe(w->strecke, n->x, n->z);
    if (n->y - h > n->r + 0.9f) return;
    float nx, ny, nz;
    f3_normale(w->strecke, n->x, n->z, &nx, &ny, &nz);
    float dist = (n->y - h) * ny;
    float pen = n->r - dist;
    if (pen <= 0) return;
    f3_stoss(w, i, nx, ny, nz, pen);
}

static void f3_rad_kontakt(f3_welt* w, int q, float dt, float fx_, float fz_) {
    f3_r* r = &w->r[q];
    f3_k* n = &w->k[r->k];
    float R = r->r;
    float h = f3_hoehe(w->strecke, n->x, n->z);
    if (n->y - h > R + 0.9f) { r->schlupf = 0; return; }
    float Nx, Ny, Nz;
    f3_normale(w->strecke, n->x, n->z, &Nx, &Ny, &Nz);
    float dist = (n->y - h) * Ny;
    float pen = R - dist;
    if (pen <= 0) { r->schlupf = 0; return; }
    if (pen > 0.5f) pen = 0.5f;
    const f3_typ* ty = w->typ;
    float vn = n->vx * Nx + n->vy * Ny + n->vz * Nz;
    float pe = f3_min(pen, 0.14f);
    float F = ty->feder * pe + (vn < 0 ? ty->daempf * -vn : 0.0f);
    if (pen > 0.14f) {
        float ex = pen - 0.14f;
        n->x += Nx * ex; n->y += Ny * ex; n->z += Nz * ex;
        if (vn < 0) { n->vx -= vn * Nx; n->vy -= vn * Ny; n->vz -= vn * Nz; F += -vn * n->m / dt; }
    }
    n->vx += Nx * F / n->m * dt; n->vy += Ny * F / n->m * dt; n->vz += Nz * F / n->m * dt;
    float jn = F * dt;
    w->kontakt_n[r->k] += jn;
    w->kontakt_art[r->k] = 1;
    /* Radrichtung (gelenkt), in die Beruehrebene projiziert */
    float fx = fx_, fz = fz_;
    if (r->lenk) {
        float c = f3_cos(w->delta), s = f3_sin(w->delta);
        fx = fx_ * c - fz_ * s; fz = fx_ * s + fz_ * c;
    }
    float fy = 0;
    float d = fx * Nx + fy * Ny + fz * Nz;
    float tx = fx - d * Nx, tyy = fy - d * Ny, tz = fz - d * Nz;
    float tl = f3_sqrt(tx * tx + tyy * tyy + tz * tz);
    if (tl < 1e-4f) return;
    tx /= tl; tyy /= tl; tz /= tl;
    float sx = Ny * tz - Nz * tyy, sy = Nz * tx - Nx * tz, sz = Nx * tyy - Ny * tx;     /* seitlich = N x t */
    float vf = n->vx * tx + n->vy * tyy + n->vz * tz;
    float vs = n->vx * sx + n->vy * sy + n->vz * sz;
    float slip = vf - r->om * R;
    float meff = 1.0f / (1.0f / n->m + R * R / r->traeg);
    float jf = -slip * meff;
    float js = -vs * n->m * 0.9f;
    float muf = 1.15f, mus = 1.05f;
    if (r->hinten && w->hbremse) { muf = 0.9f; mus = 0.45f; }
    float limf = muf * jn, lims = mus * jn;
    /* Reibungsellipse */
    float ef = limf > 1e-9f ? jf / limf : 0, es = lims > 1e-9f ? js / lims : 0;
    float e = f3_sqrt(ef * ef + es * es);
    if (e > 1.0f) { jf /= e; js /= e; }
    n->vx += (jf * tx + js * sx) / n->m; n->vy += (jf * tyy + js * sy) / n->m; n->vz += (jf * tz + js * sz) / n->m;
    r->om -= jf * R / r->traeg;
    r->schlupf = slip;
}

/* ───────── Ein Teilschritt ───────── */
static void f3_teilschritt(f3_welt* w, float dt) {
    const f3_typ* t = w->typ;
    float fx[F3_MAXK], fy[F3_MAXK], fz[F3_MAXK];
    for (int i = 0; i < w->nk; i++) { fx[i] = 0; fy[i] = -F3_G * w->k[i].m; fz[i] = 0; }

    for (int i = 0; i < w->nb; i++) {
        f3_b* s = &w->b[i];
        if (s->gebrochen) continue;
        f3_k* A = &w->k[s->a]; f3_k* B = &w->k[s->b];
        float dx = B->x - A->x, dy = B->y - A->y, dz = B->z - A->z;
        float l = f3_sqrt(dx * dx + dy * dy + dz * dz);
        if (l < 1e-4f) continue;
        float ex = dx / l, ey = dy / l, ez = dz / l;
        float e = (l - s->l0) / s->l0;
        float rv = (B->vx - A->vx) * ex + (B->vy - A->vy) * ey + (B->vz - A->vz) * ez;
        if (e > s->fliess) { float nl = l / (1.0f + s->fliess); s->dmg += (nl - s->l0) / s->l0o; s->l0 = nl; e = s->fliess; }
        else if (e < -s->fliess) { float nl = l / (1.0f - s->fliess); s->dmg += (s->l0 - nl) / s->l0o; s->l0 = nl; e = -s->fliess; }
        float F = s->k * (l - s->l0) + s->d * rv;
        float lmin = 0.50f * s->l0o;
        if (l < lmin) F += 8.0f * s->k * (l - lmin);
        if (e > s->bruch || (s->typ == 0 && l > 1.9f * s->l0o)) { s->gebrochen = 1; w->gebrochen_n++; continue; }
        float Fx = F * ex, Fy = F * ey, Fz = F * ez;
        fx[s->a] += Fx; fy[s->a] += Fy; fz[s->a] += Fz;
        fx[s->b] -= Fx; fy[s->b] -= Fy; fz[s->b] -= Fz;
    }

    for (int i = 0; i < w->nk; i++) {
        float c = 0.09f;
        fx[i] -= c * w->k[i].vx * f3_sqrt(w->k[i].vx * w->k[i].vx + w->k[i].vy * w->k[i].vy + w->k[i].vz * w->k[i].vz) * 0.1f
                 + c * w->k[i].vx;
        fy[i] -= c * w->k[i].vy; fz[i] -= c * w->k[i].vz;
    }

    for (int i = 0; i < w->nk; i++) {
        f3_k* n = &w->k[i];
        n->vx += fx[i] / n->m * dt; n->vy += fy[i] / n->m * dt; n->vz += fz[i] / n->m * dt;
        n->x += n->vx * dt; n->y += n->vy * dt; n->z += n->vz * dt;
        w->kontakt_art[i] = 0;
    }

    /* Raeder: Antrieb / Bremse */
    for (int q = 0; q < w->nr; q++) {
        f3_r* r = &w->r[q];
        if (r->antrieb && w->gas != 0) {
            float omax = t->vmax / r->r;
            float xo = f3_abs(r->om) / omax;
            float f = 1.0f - xo * xo * xo;
            if (w->gas > 0 && r->om > omax) f = 0;
            if (w->gas < 0) { f = 1.0f - f3_abs(r->om) / (omax * 0.35f); if (r->om < -omax * 0.35f) f = 0; }
            if (f < 0) f = 0;
            r->om += w->gas * t->moment * f / r->traeg * dt;
        }
        float bt = 0;
        if (w->bremse_t > 0) bt = t->bremse;
        if (w->hbremse && r->hinten) bt = 3000.0f;
        if (bt > 0) {
            float dom = bt / r->traeg * dt;
            if (r->om > dom) r->om -= dom; else if (r->om < -dom) r->om += dom; else r->om = 0;
        }
        r->om *= 1.0f - 0.02f * dt;
    }

    f3_dir fd = f3_fahrtrichtung(w);
    for (int i = 0; i < w->nk; i++) {
        if (!w->k[i].rad) f3_gelaende_knoten(w, i);
        f3_quader(w, i);
    }
    for (int q = 0; q < w->nr; q++) f3_rad_kontakt(w, q, dt, fd.fx, fd.fz);
    for (int q = 0; q < w->nr; q++) w->r[q].ph += w->r[q].om * dt;
}

/* ───────── Schaden ───────── */
static float f3_schaden(const f3_welt* w) {
    float sum = 0, ges = 0;
    for (int i = 0; i < w->nb; i++) {
        const f3_b* s = &w->b[i];
        if (s->typ != 0) continue;
        float l = s->l0o;
        ges += l;
        if (s->gebrochen) { sum += 0.35f * l; continue; }
        sum += f3_abs(s->dmg) * l;
    }
    float p = ges > 0 ? sum / ges * 100.0f * 2.6f : 0;
    for (int i = 0; i < w->nb; i++) if (w->b[i].gebrochen && w->b[i].typ != 0) p += 6.0f;
    return f3_min(100.0f, p);
}

typedef struct { float vx, vy, vz; } f3_vorher;
static f3_vorher f3_anfang(f3_welt* w, float dt_bild) {
    if (w->bremse_t > 0) { w->bremse_t -= dt_bild; if (w->bremse_t < 0) w->bremse_t = 0; }
    for (int i = 0; i < w->nk; i++) w->kontakt_n[i] = 0;
    float cx, cy, cz, cvx, cvy, cvz;
    f3_schwerpunkt(w, &cx, &cy, &cz, &cvx, &cvy, &cvz);
    float v0x = cvx, v0y = cvy, v0z = cvz;
    float vh = f3_sqrt(cvx * cvx + cvz * cvz);
    w->delta = w->lenk * 0.55f / (1.0f + vh / 14.0f);
    return (f3_vorher){ v0x, v0y, v0z };
}
static void f3_ende(f3_welt* w, float dt_bild, f3_vorher vor) {
    float cx, cy, cz, cvx, cvy, cvz, v0x = vor.vx, v0y = vor.vy, v0z = vor.vz;
    f3_schwerpunkt(w, &cx, &cy, &cz, &cvx, &cvy, &cvz);

    float dvx = cvx - v0x, dvy = cvy - v0y + F3_G * dt_bild, dvz = cvz - v0z;
    float dv = f3_sqrt(dvx * dvx + dvy * dvy + dvz * dvz);
    w->fenster_t += dt_bild;
    w->fenster_dv += dv;
    if (w->fenster_t >= 0.12f) {
        w->aufprall = w->fenster_dv;
        if (w->aufprall > w->aufprall_max) w->aufprall_max = w->aufprall;
        w->fenster_t = 0; w->fenster_dv = 0;
    }
    w->zeit += dt_bild;
    float v = f3_sqrt(cvx * cvx + cvy * cvy + cvz * cvz);
    if (v > w->vmax_ist) w->vmax_ist = v;
    if (cx - w->startx > w->weite) w->weite = cx - w->startx;
    w->dmg_prozent = f3_schaden(w);
    if (cy < f3_hoehe(w->strecke, cx, cz) - 25.0f) w->sturz = 1;
    int bad = 0;
    for (int i = 0; i < w->nk; i++) {
        const f3_k* n = &w->k[i];
        if (!f3_ok(n->x) || !f3_ok(n->y) || !f3_ok(n->z) || !f3_ok(n->vx) || !f3_ok(n->vy) || !f3_ok(n->vz)) bad = 1;
    }
    if (bad) w->nan_reset = 1;
}
/* Ein Bild (dt Sekunden, meist 1/60). Lenkwinkel aus w->lenk. */
static inline void f3_schritt(f3_welt* w, float dt_bild) {
    f3_vorher v = f3_anfang(w, dt_bild);
    for (int s = 0; s < F3_SUB; s++) f3_teilschritt(w, dt_bild / (float)F3_SUB);
    f3_ende(w, dt_bild, v);
}

#endif
