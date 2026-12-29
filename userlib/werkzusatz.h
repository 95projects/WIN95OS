/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2027 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
/*
 * Zusatz zum Kern der CAD Werkstatt (wird nur von werkkern.h eingebunden):
 *  - Rundung/Fase an beliebigen Koerperkanten (gerade, rund, tangential durchlaufende Kantenzuege, aussen und innen)
 *  - Netze (importiert oder als eigenes Teil eingefuegt): Lage, Drehung, Massstab
 * Bewusste Vereinfachung: Wo mehrere gerundete Kanten in einer Ecke zusammentreffen, entsteht eine Gehrung statt
 * einer Kugelecke, weil jede Kante nacheinander bearbeitet wird.
 */
#ifndef WERKZUSATZ_H
#define WERKZUSATZ_H

static inline D3 wk_plus(D3 a, D3 b) { return d3(a.x + b.x, a.y + b.y, a.z + b.z); }
static inline D3 wk_mal(D3 a, double f) { return d3(a.x * f, a.y * f, a.z * f); }
static inline D3 wk_einheit(D3 a) { double l = w_sqrt(d_dot(a, a)); return l > 1e-12 ? wk_mal(a, 1 / l) : a; }
static inline D3 wk_f3(const float* f) { return d3(f[0], f[1], f[2]); }

/* ───── Kantenzuege ───── */
/* eine Kante, an der man runden kann: die Flaechen knicken um mehr als 20 Grad (Mantelflaechen von Rundem zaehlen nicht) */
static inline int wk_scharf(int i) {
    const wk_kn_t* k = &wk_kn[i];
    D3 d = d_sub(k->b, k->a);
    return d_dot(wk_f3(k->n1), wk_f3(k->n2)) < 0.9397 && d_dot(d, d) > 4e-6;
}

static D3 ket_p[WK_KETTE + 1], ket_n1[WK_KETTE], ket_n2[WK_KETTE];
static int ket_i[WK_KETTE];          /* Nummern der benutzten Kanten */
static int ket_m, ket_ni, ket_zu;    /* Strecken, benutzte Kanten, geschlossen */

static void wk_kette_vor(void) {
    while (ket_m < WK_KETTE && !ket_zu) {
        D3 e = ket_p[ket_m], t = wk_einheit(d_sub(e, ket_p[ket_m - 1]));
        int bester = -1, gedreht = 0; double wie = 0.82;
        for (int i = 0; i < wk_nk; i++) {
            const wk_kn_t* k = &wk_kn[i];
            int r;
            if (wk_nah(k->a, e)) r = 0; else if (wk_nah(k->b, e)) r = 1; else continue;
            if (!wk_scharf(i)) continue;
            int benutzt = 0; for (int j = 0; j < ket_ni; j++) if (ket_i[j] == i) { benutzt = 1; break; }
            if (benutzt) continue;
            D3 n1 = wk_f3(r ? k->n2 : k->n1), n2 = wk_f3(r ? k->n1 : k->n2);
            if (d_dot(n1, ket_n1[ket_m - 1]) < 0.82 || d_dot(n2, ket_n2[ket_m - 1]) < 0.82) continue;
            double g = d_dot(t, wk_einheit(d_sub(r ? k->a : k->b, e)));
            if (g > wie) { wie = g; bester = i; gedreht = r; }
        }
        if (bester < 0) break;
        const wk_kn_t* k = &wk_kn[bester];
        ket_n1[ket_m] = wk_f3(gedreht ? k->n2 : k->n1); ket_n2[ket_m] = wk_f3(gedreht ? k->n1 : k->n2);
        ket_p[ket_m + 1] = gedreht ? k->a : k->b;
        ket_i[ket_ni++] = bester; ket_m++;
        if (wk_nah(ket_p[ket_m], ket_p[0])) { ket_zu = 1; ket_p[ket_m] = ket_p[0]; }
    }
}
static void wk_kette_drehen(void) {
    for (int i = 0, j = ket_m; i < j; i++, j--) { D3 h = ket_p[i]; ket_p[i] = ket_p[j]; ket_p[j] = h; }
    for (int i = 0, j = ket_m - 1; i <= j; i++, j--) {
        D3 a1 = ket_n1[i], a2 = ket_n2[i], b1 = ket_n1[j], b2 = ket_n2[j];
        ket_n1[i] = b2; ket_n2[i] = b1; ket_n1[j] = a2; ket_n2[j] = a1;
    }
}
/* Zug ab der scharfen Kante s sammeln (nach beiden Seiten, solange er ohne Knick weitergeht) */
static void wk_kette(int s) {
    ket_p[0] = wk_kn[s].a; ket_p[1] = wk_kn[s].b; ket_n1[0] = wk_f3(wk_kn[s].n1); ket_n2[0] = wk_f3(wk_kn[s].n2);
    ket_i[0] = s; ket_m = ket_ni = 1; ket_zu = 0;
    wk_kette_vor();
    if (!ket_zu) { wk_kette_drehen(); wk_kette_vor(); }
    /* gerade weiterlaufende Stuecke zusammenfassen */
    int m = 1;
    for (int i = 1; i < ket_m; i++) {
        D3 a = wk_einheit(d_sub(ket_p[m], ket_p[m - 1])), b = wk_einheit(d_sub(ket_p[i + 1], ket_p[i]));
        if (d_dot(a, b) > 0.999999 && d_dot(ket_n1[m - 1], ket_n1[i]) > 0.99999 && d_dot(ket_n2[m - 1], ket_n2[i]) > 0.99999) ket_p[m] = ket_p[i + 1];
        else { ket_n1[m] = ket_n1[i]; ket_n2[m] = ket_n2[i]; ket_p[m + 1] = ket_p[i + 1]; m++; }
    }
    ket_m = m;
}

/* Kasten des Hauptkoerpers */
static void wk_haupt_grenzen(D3* lo, D3* hi) {
    *lo = d3(0, 0, 0); *hi = d3(0, 0, 0);
    for (int i = 0; i < wk_haupt_nt * 3; i++) {
        D3 p = wk_tri[i];
        if (!i) { *lo = *hi = p; continue; }
        if (p.x < lo->x) lo->x = p.x;
        if (p.y < lo->y) lo->y = p.y;
        if (p.z < lo->z) lo->z = p.z;
        if (p.x > hi->x) hi->x = p.x;
        if (p.y > hi->y) hi->y = p.y;
        if (p.z > hi->z) hi->z = p.z;
    }
}
/* gewaehlte Kante im Merkmal merken: Lage im Verhaeltnis zum Kasten, damit sie nach Massaenderungen wiedergefunden wird */
static void wk_kante_merken(wk_merkmal_t* m, D3 p, D3 richtung) {
    D3 lo, hi; wk_haupt_grenzen(&lo, &hi);
    D3 d = d_sub(hi, lo), r = wk_einheit(richtung);
    m->p[0][0] = d.x > 1e-9 ? (p.x - lo.x) / d.x : 0;
    m->p[0][1] = d.y > 1e-9 ? (p.y - lo.y) / d.y : 0;
    m->p[1][0] = d.z > 1e-9 ? (p.z - lo.z) / d.z : 0;
    m->p[1][1] = r.x; m->p[2][0] = r.y; m->p[2][1] = r.z;
    m->np = 0;
}
static int wk_kante_suchen(const wk_merkmal_t* m) {
    D3 lo, hi; wk_haupt_grenzen(&lo, &hi);
    D3 d = d_sub(hi, lo);
    D3 p = d3(lo.x + m->p[0][0] * d.x, lo.y + m->p[0][1] * d.y, lo.z + m->p[1][0] * d.z);
    D3 r = d3(m->p[1][1], m->p[2][0], m->p[2][1]);
    double grenze = 0.15 * w_sqrt(d_dot(d, d)), beste = grenze * grenze; int s = -1;
    for (int i = 0; i < wk_nk; i++) {
        if (!wk_scharf(i)) continue;
        D3 a = wk_kn[i].a, ab = d_sub(wk_kn[i].b, a);
        if (d_abs(d_dot(wk_einheit(ab), r)) < 0.8) continue;
        double t = d_dot(d_sub(p, a), ab) / d_dot(ab, ab);
        t = t < 0 ? 0 : t > 1 ? 1 : t;
        D3 q = d_sub(p, wk_plus(a, wk_mal(ab, t)));
        double l = d_dot(q, q);
        if (l < beste) { beste = l; s = i; }
    }
    return s;
}

/* Werkzeugkoerper entlang des Zugs in wk_w. *innen = 1: Kehle (wird angefuegt), sonst abgezogen */
#define WK_QK 16
static int wk_kantenwerkzeug(const wk_merkmal_t* m, int* innen) {
    static D3 ab[WK_KETTE][WK_QK], ring[WK_KETTE + 1][WK_QK];
    double r = m->ecke;
    if (r < 0.01) return WK_E_GROSS;
    int seg = m->kante_fase ? 1 : 8, K = seg + 4, konvex = -1;
    for (int i = 0; i < ket_m; i++) {
        D3 t = wk_einheit(d_sub(ket_p[i + 1], ket_p[i])), n1 = ket_n1[i], n2 = ket_n2[i];
        D3 d1 = wk_einheit(d_cross(n1, t)), d2 = wk_einheit(d_cross(t, n2));
        double c = wk_klemm(d_dot(d1, d2), -0.999999, 0.999999), halb = w_acos(c) / 2;
        int kv = d_dot(n2, d1) < 0;
        if (konvex < 0) konvex = kv; else if (konvex != kv) return WK_E_KANTE;
        double s = m->kante_fase ? r : r / w_tan(halb);
        double eps = kv ? 0.05 : -0.05, nn = 1 + d_dot(n1, n2);
        if (nn < 0.05) return WK_E_KANTE;
        D3 t1 = wk_mal(d1, s), t2 = wk_mal(d2, s);
        double g = w_sin(halb);
        for (int k = 0; k <= seg; k++) {
            double u = (double)k / seg, q = 1 - u;
            if (m->kante_fase) ab[i][k] = wk_plus(wk_mal(t1, q), wk_mal(t2, u));
            else {
                double b0 = q * q, b1 = 2 * q * u * g, b2 = u * u;
                ab[i][k] = wk_mal(wk_plus(wk_mal(t1, b0), wk_mal(t2, b2)), 1 / (b0 + b1 + b2));   /* Stuetzpunkt = Ecke (0) */
            }
        }
        ab[i][seg + 1] = wk_plus(t2, wk_mal(n2, eps));
        ab[i][seg + 2] = wk_mal(wk_plus(n1, n2), eps / nn);
        ab[i][seg + 3] = wk_plus(t1, wk_mal(n1, eps));
    }
    *innen = !konvex;
    int nr = ket_zu ? ket_m : ket_m + 1;
    for (int j = 0; j < nr; j++) {
        int vor = j > 0 ? j - 1 : ket_zu ? ket_m - 1 : -1;
        int nach = j < ket_m ? j : -1;
        int s = nach >= 0 ? nach : vor;
        D3 t = wk_einheit(d_sub(ket_p[s + 1], ket_p[s])), mt = t;
        if (vor >= 0 && nach >= 0) mt = wk_einheit(wk_plus(wk_einheit(d_sub(ket_p[vor + 1], ket_p[vor])), t));
        double ueber = 0;
        if (vor < 0) ueber = konvex ? -0.05 : 0;
        else if (nach < 0) ueber = konvex ? 0.05 : 0;
        for (int k = 0; k < K; k++) {
            D3 o = ab[s][k];
            if (vor >= 0 && nach >= 0) o = d_sub(o, wk_mal(t, d_dot(o, mt) / d_dot(t, mt)));
            ring[j][k] = wk_plus(wk_plus(ket_p[j], o), wk_mal(t, ueber));
        }
    }
    csg_reset();
    struct cpoly* liste = 0;
    for (int j = 0; j < ket_m; j++) {
        D3 t = wk_einheit(d_sub(ket_p[j + 1], ket_p[j]));
        D3* a = ring[j]; D3* b = ring[(j + 1) % nr];
        for (int k = 0; k < K; k++) {
            if (d_dot(d_sub(b[k], a[k]), t) < -1e-4) return WK_E_GROSS;     /* der Bogen ueberschlaegt sich */
            int l = (k + 1) % K;
            D3 t1[3] = { a[k], a[l], b[l] }, t2[3] = { a[k], b[l], b[k] };
            liste = wk_poly_an(liste, t1, 3); liste = wk_poly_an(liste, t2, 3);
        }
    }
    if (!ket_zu) {
        D3 kappe[WK_QK];
        for (int k = 0; k < K; k++) kappe[k] = ring[0][K - 1 - k];
        liste = wk_poly_an(liste, kappe, K);
        liste = wk_poly_an(liste, ring[ket_m], K);
    }
    return wk_abschluss(liste);
}

/* ───── Netze ───── */
static inline void wk_dreh3(double* x, double* y, double grad) {
    double a = grad / 180 * W_PI, c = w_cos(a), s = w_sin(a), u = *x, v = *y;
    *x = u * c - v * s; *y = u * s + v * c;
}
/* Dreiecke eines Netz-Merkmals an seinem Platz. Rueckgabe: Anzahl, -1 = passt nicht */
static int wk_netz_dreiecke(const wk_merkmal_t* m, D3* z, int platz) {
    int ab = (int)m->p[3][0], n = (int)m->p[3][1];
    if (ab < 0 || n < 0 || ab + n > wk_pool_n || n > platz) return -1;
    double f = m->b / 100;
    for (int i = 0; i < n * 3; i++) {
        const float* q = wk_pool + (uint64_t)ab * 9 + i * 3;
        double x = q[0] * f, y = q[1] * f, zz = q[2] * f;
        wk_dreh3(&y, &zz, m->p[1][0]); wk_dreh3(&zz, &x, m->p[1][1]); wk_dreh3(&x, &y, m->p[2][0]);   /* X, dann Y, dann Z */
        z[i] = d3(x + m->u, y + m->v, zz + m->w);
    }
    return n;
}
/* Dreiecke in den Vorrat uebernehmen. Rueckgabe: Anfang, -1 = Vorrat voll */
static int wk_pool_dazu(const D3* t, int n) {
    if (n <= 0 || wk_pool_n + n > WK_POOL) return -1;
    int ab = wk_pool_n;
    for (int i = 0; i < n * 3; i++) { float* z = wk_pool + (uint64_t)ab * 9 + i * 3; z[0] = (float)t[i].x; z[1] = (float)t[i].y; z[2] = (float)t[i].z; }
    wk_pool_n += n;
    return ab;
}
static inline char* wk_netz_name(wk_merkmal_t* m) { return (char*)&m->p[4][0]; }
#define WK_NAME 24
static void wk_netz_neu(wk_merkmal_t* m, int ab, int n, const char* name) {
    uint8_t* z = (uint8_t*)m; for (unsigned i = 0; i < sizeof *m; i++) z[i] = 0;
    m->art = WK_NETZ; m->muster = 1; m->kreis = 1; m->ecken = 3; m->b = 100; m->h = 1; m->tiefe = 1; m->winkel = 360; m->np = 3;
    m->p[3][0] = ab; m->p[3][1] = n;
    char* t = wk_netz_name(m); int i = 0; while (name[i] && i < WK_NAME - 1) { t[i] = name[i]; i++; }
}

/* Anzahl der Dreiecksraender ohne Gegenstueck; 0 = das Netz ist geschlossen */
static int wk_offene_raender(const D3* t, int n) {
    if (n * 3 > WK_HT / 2) return 0;
    for (int i = 0; i < WK_HT; i++) wk_hk[i] = 0;
    int offen = 0;
    for (int i = 0; i < n; i++) for (int k = 0; k < 3; k++) {
        D3 a = t[i * 3 + k], b = t[i * 3 + (k + 1) % 3];
        uint32_t h = (wk_hash_punkt(a) + wk_hash_punkt(b)) & (WK_HT - 1);
        for (;;) {
            int e = wk_hk[h];
            if (!e) { wk_hk[h] = 1 + i * 3 + k; offen++; break; }
            if (e > 0) {
                int j = (e - 1) / 3, q = (e - 1) % 3;
                if (wk_nah(a, t[j * 3 + (q + 1) % 3]) && wk_nah(b, t[j * 3 + q])) { wk_hk[h] = -1; offen--; break; }
            }
            h = (h + 1) & (WK_HT - 1);
        }
    }
    return offen;
}
#endif
