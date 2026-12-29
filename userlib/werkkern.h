/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2027 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
#ifndef WERKKERN_H
#define WERKKERN_H

/*
 * werkkern.h — Kern der CAD Werkstatt (ohne Fenster und Systemaufrufe, auf dem PC testbar: tools/cad_test.c).
 *
 * Ein Teil ist eine Liste von Merkmalen (Verlauf). Jedes Merkmal ist eine bemasste Skizze (Rechteck, Kreis, Vieleck,
 * Freiform) auf einer Ebene, die hochgezogen oder gedreht wird und zum Koerper dazukommt, abgezogen wird oder mit ihm
 * geschnitten wird. Aendert sich ein Mass, wird der Koerper aus der Liste neu berechnet (boolesche Operationen: cadcsg.h).
 *
 * Grenzen (bewusst): Rundung/Fase gibt es an den Ecken der Skizze und an der oberen/unteren Kante eines hochgezogenen
 * Merkmals, nicht an beliebigen Kanten des fertigen Koerpers. Masse in Millimetern.
 */

#include "cadcsg.h"
#include "w95math.h"

#define WK_MAXM   48       /* Merkmale je Teil */
#define WK_MAXP   32       /* Punkte einer Freiform */
#define WK_MAXT   60000    /* Dreiecke des fertigen Koerpers */
#define WK_PROFIL 200      /* Punkte eines Umrisses nach dem Verrunden */
#define WK_GRENZE 5000.0   /* groesstes Mass in mm */

enum { WK_HOCH, WK_DREH, WK_KANTE, WK_NETZ };   /* KANTE: Rundung/Fase an einer Koerperkante; NETZ: importiert oder eingefuegtes Teil */
enum { WK_RECHTECK, WK_KREIS, WK_VIELECK, WK_FREI };
enum { WK_DAZU, WK_WEG, WK_GEMEINSAM, WK_EIGEN };   /* EIGEN: Netz bleibt ein eigenes Teil (Baugruppe) */
enum { WK_OK = 0, WK_E_PROFIL = -1, WK_E_GROSS = -2, WK_E_SPEICHER = -3, WK_E_ACHSE = -4, WK_E_KANTE = -5 };

typedef struct {
    uint8_t art, form, op, ebene;          /* ebene: 0 oben (XY), 1 vorne (XZ), 2 Seite (YZ) */
    uint8_t aus, durch, ecke_fase, kante_fase;
    int16_t ecken, muster, kreis, np;
    double u, v, w;                        /* Mitte der Skizze in der Ebene, Lage der Ebene */
    double b, h;                           /* Breite/Hoehe; Kreis und Vieleck: b = Durchmesser */
    double tiefe, winkel;                  /* Hochziehen: Hoehe; Drehen: Winkel in Grad */
    double ecke, oben, unten;              /* Radius/Fase: Ecken, obere Kante, untere Kante */
    double du, dv;                         /* Abstand im geraden Muster */
    double p[WK_MAXP][2];                  /* Freiform, bezogen auf u/v */
} wk_merkmal_t;

typedef struct { int n, material; wk_merkmal_t m[WK_MAXM]; } wk_teil_t;

/* der berechnete Koerper. Die grossen Felder liegen nicht im Programmabbild: wk_speicher() verteilt einen Block. */
typedef struct { D3 a, b; float n1[3], n2[3]; } wk_kn_t;   /* Kante mit den Normalen der beiden Flaechen */
#define WK_MAXKN 90000
#define WK_MAXW 20000
#define WK_EV 40000
#define WK_ET 60000
#define WK_HT (1 << 19)
#define WK_POOL 200000     /* Dreiecke aller importierten Netze */
#define WK_KETTE 512       /* Strecken eines Kantenzugs */
static D3* wk_tri;
static int wk_nt;
static wk_kn_t* wk_kn;
static int wk_nk;
static int wk_fehler_bei = -1;             /* Merkmal, bei dem das Berechnen scheiterte */
/* Werkzeugkoerper eines Merkmals */
static D3* wk_w;
static int wk_nw;
static D3* wk_wk;
static int wk_nwk;
static int *wk_vkopf, *wk_vnaechst, *wk_hk;
static uint8_t* wk_vdreck;
static uint8_t* wk_von;                    /* je Dreieck: 0 = Hauptkoerper, sonst 1 + Nummer des eigenstaendigen Teils */
static int wk_haupt_nt;                    /* die ersten wk_haupt_nt Dreiecke sind der Hauptkoerper */
static float* wk_pool;                     /* Netze (importiert / eingefuegte Teile): 9 Zahlen je Dreieck, nur angehaengt */
static int wk_pool_n;

#define WK_SPEICHER ((uint64_t)WK_MAXT * 3 * sizeof(D3) + (uint64_t)WK_MAXKN * sizeof(wk_kn_t) + (uint64_t)WK_MAXW * 5 * sizeof(D3) + \
                     (uint64_t)(WK_EV + WK_ET * 3) * sizeof(int) + (uint64_t)WK_HT * sizeof(int) + WK_EV + WK_MAXT + (uint64_t)WK_POOL * 9 * sizeof(float) + 128)
static inline void wk_speicher(void* basis) {
    uint8_t* z = (uint8_t*)basis;
    wk_tri = (D3*)z; z += (uint64_t)WK_MAXT * 3 * sizeof(D3);
    wk_kn = (wk_kn_t*)z; z += (uint64_t)WK_MAXKN * sizeof(wk_kn_t);
    wk_w = (D3*)z; z += (uint64_t)WK_MAXW * 3 * sizeof(D3);
    wk_wk = (D3*)z; z += (uint64_t)WK_MAXW * 2 * sizeof(D3);
    wk_vkopf = (int*)z; z += WK_EV * sizeof(int);
    wk_vnaechst = (int*)z; z += (uint64_t)WK_ET * 3 * sizeof(int);
    wk_hk = (int*)z; z += (uint64_t)WK_HT * sizeof(int);
    wk_vdreck = z; z += WK_EV;
    wk_von = z; z += WK_MAXT;
    z += (8 - ((uint64_t)z & 7)) & 7;
    wk_pool = (float*)z; wk_pool_n = 0;
}

static inline void wk_neu(wk_merkmal_t* m, int art, int form) {
    uint8_t* z = (uint8_t*)m; for (unsigned i = 0; i < sizeof *m; i++) z[i] = 0;
    m->art = (uint8_t)art; m->form = (uint8_t)form; m->ecken = 6; m->muster = 1; m->kreis = 1;
    m->b = 40; m->h = 30; m->tiefe = 10; m->winkel = 360; m->du = 20;
    if (form == WK_KREIS) m->b = 20;
    if (form == WK_VIELECK) m->b = 24;
    if (form == WK_FREI) {
        static const double s[6][2] = { {-20,-15}, {20,-15}, {20,0}, {0,0}, {0,15}, {-20,15} };
        m->np = 6; for (int i = 0; i < 6; i++) { m->p[i][0] = s[i][0]; m->p[i][1] = s[i][1]; }
    }
    if (art == WK_DREH) {   /* Umriss rechts der Achse: eine abgesetzte Buchse */
        static const double s[6][2] = { {5,0}, {20,0}, {20,8}, {10,8}, {10,30}, {5,30} };
        m->form = WK_FREI; m->ebene = 1; m->np = 6; for (int i = 0; i < 6; i++) { m->p[i][0] = s[i][0]; m->p[i][1] = s[i][1]; }
    }
}

/* Werte in erlaubte Bereiche bringen (nach Eingabe oder Laden) */
static inline double wk_klemm(double v, double lo, double hi) { if (!(v == v)) return lo; return v < lo ? lo : v > hi ? hi : v; }
static inline void wk_pruefe(wk_merkmal_t* m) {
    if (m->art > WK_NETZ) m->art = WK_HOCH;
    if (m->form > WK_FREI) m->form = WK_RECHTECK;
    if (m->op > (m->art == WK_NETZ ? WK_EIGEN : WK_GEMEINSAM)) m->op = WK_DAZU;
    if (m->ebene > 2) m->ebene = 0;
    m->aus = m->aus != 0; m->durch = m->durch != 0; m->ecke_fase = m->ecke_fase != 0; m->kante_fase = m->kante_fase != 0;
    if (m->ecken < 3) m->ecken = 3;
    if (m->ecken > 24) m->ecken = 24;
    if (m->muster < 1) m->muster = 1;
    if (m->muster > 24) m->muster = 24;
    if (m->kreis < 1) m->kreis = 1;
    if (m->kreis > 36) m->kreis = 36;
    if (m->np < 0) m->np = 0;
    if (m->np > WK_MAXP) m->np = WK_MAXP;
    m->u = wk_klemm(m->u, -WK_GRENZE, WK_GRENZE); m->v = wk_klemm(m->v, -WK_GRENZE, WK_GRENZE); m->w = wk_klemm(m->w, -WK_GRENZE, WK_GRENZE);
    m->b = wk_klemm(m->b, 0.1, WK_GRENZE); m->h = wk_klemm(m->h, 0.1, WK_GRENZE); m->tiefe = wk_klemm(m->tiefe, 0.1, WK_GRENZE);
    m->winkel = wk_klemm(m->winkel, 1, 360);
    m->ecke = wk_klemm(m->ecke, 0, WK_GRENZE); m->oben = wk_klemm(m->oben, 0, WK_GRENZE); m->unten = wk_klemm(m->unten, 0, WK_GRENZE);
    m->du = wk_klemm(m->du, -WK_GRENZE, WK_GRENZE); m->dv = wk_klemm(m->dv, -WK_GRENZE, WK_GRENZE);
    for (int i = 0; i < m->np; i++) { m->p[i][0] = wk_klemm(m->p[i][0], -WK_GRENZE, WK_GRENZE); m->p[i][1] = wk_klemm(m->p[i][1], -WK_GRENZE, WK_GRENZE); }
}

/* scharfer Umriss (ohne Verrundung), gegen den Uhrzeigersinn, bezogen auf den Ursprung der Ebene. Rueckgabe: Punkte, 0 = ungueltig */
static int wk_umriss(const wk_merkmal_t* m, double* x, double* y) {
    int n = 0;
    if (m->form == WK_RECHTECK) {
        double a = m->b / 2, c = m->h / 2; n = 4;
        x[0] = -a; y[0] = -c; x[1] = a; y[1] = -c; x[2] = a; y[2] = c; x[3] = -a; y[3] = c;
    } else if (m->form == WK_KREIS || m->form == WK_VIELECK) {
        n = m->form == WK_KREIS ? 40 : m->ecken;
        for (int i = 0; i < n; i++) { double t = 2 * W_PI * i / n; x[i] = m->b / 2 * w_cos(t); y[i] = m->b / 2 * w_sin(t); }
    } else {
        n = m->np;
        for (int i = 0; i < n; i++) { x[i] = m->p[i][0]; y[i] = m->p[i][1]; }
    }
    if (n < 3 || csg_selbstschnitt(x, y, n)) return 0;
    double fl = 0; for (int i = 0; i < n; i++) { int j = (i + 1) % n; fl += x[i] * y[j] - x[j] * y[i]; }
    if (d_abs(fl) < 1e-6) return 0;
    if (fl < 0) for (int i = 0; i < n / 2; i++) { double t = x[i]; x[i] = x[n-1-i]; x[n-1-i] = t; t = y[i]; y[i] = y[n-1-i]; y[n-1-i] = t; }
    for (int i = 0; i < n; i++) { x[i] += m->u; y[i] += m->v; }
    return n;
}

/* Umriss nach innen versetzen (d < 0: nach aussen). 0 = geht nicht (Mass zu gross) */
static int wk_versatz(const double* x, const double* y, int n, double d, double* ax, double* ay) {
    for (int i = 0; i < n; i++) {
        int a = (i + n - 1) % n, b = (i + 1) % n;
        double e1x = x[i] - x[a], e1y = y[i] - y[a], e2x = x[b] - x[i], e2y = y[b] - y[i];
        double l1 = w_sqrt(e1x * e1x + e1y * e1y), l2 = w_sqrt(e2x * e2x + e2y * e2y);
        if (l1 < 1e-9 || l2 < 1e-9) return 0;
        double n1x = -e1y / l1, n1y = e1x / l1, n2x = -e2y / l2, n2y = e2x / l2;
        double k = 1 + n1x * n2x + n1y * n2y;
        if (k < 0.05) return 0;
        ax[i] = x[i] + d * (n1x + n2x) / k; ay[i] = y[i] + d * (n1y + n2y) / k;
    }
    for (int i = 0; i < n; i++) {
        int b = (i + 1) % n;
        if ((ax[b] - ax[i]) * (x[b] - x[i]) + (ay[b] - ay[i]) * (y[b] - y[i]) <= 0) return 0;
    }
    return !csg_selbstschnitt(ax, ay, n);
}

/* Ecken verrunden oder fasen. seg Stuecke je Ecke (immer gleich viele Punkte, damit die Ringe zueinander passen).
 * Rueckgabe: Punkte, 0 = Radius zu gross */
static int wk_ecken(const double* x, const double* y, int n, double r, int fase, int seg, double* ax, double* ay) {
    if (seg == 0) { for (int i = 0; i < n; i++) { ax[i] = x[i]; ay[i] = y[i]; } return n; }
    int m = 0;
    for (int i = 0; i < n; i++) {
        int a = (i + n - 1) % n, b = (i + 1) % n;
        double d1x = x[a] - x[i], d1y = y[a] - y[i], d2x = x[b] - x[i], d2y = y[b] - y[i];
        double l1 = w_sqrt(d1x * d1x + d1y * d1y), l2 = w_sqrt(d2x * d2x + d2y * d2y);
        d1x /= l1; d1y /= l1; d2x /= l2; d2y /= l2;
        double c = wk_klemm(d1x * d2x + d1y * d2y, -0.999999, 0.999999);
        double halb = w_acos(c) / 2;
        double t = r <= 0 ? 0 : fase ? r : r / w_tan(halb);
        if (t > l1 * 0.5 + 1e-9 || t > l2 * 0.5 + 1e-9) return 0;
        double p1x = x[i] + d1x * t, p1y = y[i] + d1y * t, p2x = x[i] + d2x * t, p2y = y[i] + d2y * t;
        /* Bogen als rationale Bezierkurve mit dem Eckpunkt als Stuetzpunkt = exakter Kreisbogen */
        double g = w_sin(halb);
        for (int k = 0; k <= seg; k++) {
            double s = (double)k / seg, q = 1 - s;
            if (m >= WK_PROFIL) return 0;
            if (fase) { ax[m] = p1x * q + p2x * s; ay[m] = p1y * q + p2y * s; }
            else {
                double b0 = q * q, b1 = 2 * q * s * g, b2 = s * s, sum = b0 + b1 + b2;
                ax[m] = (b0 * p1x + b1 * x[i] + b2 * p2x) / sum; ay[m] = (b0 * p1y + b1 * y[i] + b2 * p2y) / sum;
            }
            m++;
        }
    }
    return m;
}

/* Ebene -> Raum. (a, b) in der Ebene, n entlang der Normalen; alle drei Abbildungen sind Drehungen */
static inline D3 wk_raum(int ebene, double a, double b, double n) {
    if (ebene == 1) return d3(a, -n, b);
    if (ebene == 2) return d3(n, a, b);
    return d3(a, b, n);
}

static struct cpoly* wk_poly_an(struct cpoly* liste, const D3* v, int n) {
    /* Flaeche mit Normale nach Newell; doppelte Punkte entfallen */
    struct cpoly* p = cp_neu(n, 0, 0, 0, 0);
    int k = 0;
    for (int i = 0; i < n; i++) {
        D3 d = d_sub(v[i], v[(i + n - 1) % n]);
        if (k && d_dot(d_sub(v[i], p->v[k - 1]), d_sub(v[i], p->v[k - 1])) < 1e-10) continue;
        (void)d; p->v[k++] = v[i];
    }
    while (k > 1 && d_dot(d_sub(p->v[0], p->v[k - 1]), d_sub(p->v[0], p->v[k - 1])) < 1e-10) k--;
    if (k < 3) return liste;
    D3 nn = d3(0, 0, 0);
    for (int i = 0; i < k; i++) { D3 c = d_cross(p->v[i], p->v[(i + 1) % k]); nn.x += c.x; nn.y += c.y; nn.z += c.z; }
    double l = w_sqrt(d_dot(nn, nn));
    if (l < 1e-9) return liste;
    p->n = k; p->nx = nn.x / l; p->ny = nn.y / l; p->nz = nn.z / l;
    p->w = p->nx * p->v[0].x + p->ny * p->v[0].y + p->nz * p->v[0].z;
    p->next = liste; return p;
}

static double wk_volumen(const D3* t, int nt) {
    double v = 0;
    for (int i = 0; i < nt; i++) v += d_dot(t[i * 3], d_cross(t[i * 3 + 1], t[i * 3 + 2]));
    return v / 6;
}

/* Polygonliste -> wk_w (Dreiecke, Normalen nach aussen) */
static int wk_abschluss(struct cpoly* liste) {
    struct csg_erg e;
    if (ca_voll) return WK_E_SPEICHER;
    if (csg_netz(liste, &e) != 0 || ca_voll) return ca_voll ? WK_E_SPEICHER : WK_E_PROFIL;
    if (e.nt > WK_MAXW || e.ne > WK_MAXW) return WK_E_GROSS;
    wk_nw = e.nt;
    for (int i = 0; i < e.nt; i++) for (int k = 0; k < 3; k++) wk_w[i * 3 + k] = e.v[e.t[i][k]];
    wk_nwk = e.ne;
    for (int i = 0; i < e.ne; i++) for (int k = 0; k < 2; k++) wk_wk[i * 2 + k] = e.v[e.e[i][k]];
    if (wk_volumen(wk_w, wk_nw) < 0)
        for (int i = 0; i < wk_nw; i++) { D3 t = wk_w[i * 3 + 1]; wk_w[i * 3 + 1] = wk_w[i * 3 + 2]; wk_w[i * 3 + 2] = t; }
    return WK_OK;
}

static int wk_netz_dreiecke(const wk_merkmal_t* m, D3* z, int platz);   /* werkzusatz.h */

/* Werkzeugkoerper eines Merkmals in wk_w. kopie_u/kopie_v: Versatz (gerades Muster), dreh: Winkel (Kreismuster) */
static int wk_werkzeug(const wk_merkmal_t* m, double kopie_u, double kopie_v, double dreh) {
    static double sx[WK_PROFIL], sy[WK_PROFIL], vx[WK_PROFIL], vy[WK_PROFIL];
    static double rx[WK_PROFIL], ry[WK_PROFIL];
    csg_reset();
    if (m->art == WK_NETZ) {
        int nt = wk_netz_dreiecke(m, wk_w, WK_MAXW);
        if (nt < 0) return WK_E_GROSS;
        wk_nw = nt; wk_nwk = 0;
        D3 lo = d3(0, 0, 0), hi = d3(0, 0, 0);
        for (int i = 0; i < nt * 3; i++) {
            D3 p = wk_w[i];
            if (!i) { lo = hi = p; continue; }
            if (p.x < lo.x) lo.x = p.x;
            if (p.y < lo.y) lo.y = p.y;
            if (p.z < lo.z) lo.z = p.z;
            if (p.x > hi.x) hi.x = p.x;
            if (p.y > hi.y) hi.y = p.y;
            if (p.z > hi.z) hi.z = p.z;
        }
        for (int a = 0; a < 3; a++) for (int b = 0; b < 4; b++, wk_nwk++) {   /* Kasten als Markierung */
            double v[3];
            for (int ende = 0; ende < 2; ende++) {
                v[a] = ende; v[(a + 1) % 3] = b & 1; v[(a + 2) % 3] = b >> 1;
                wk_wk[wk_nwk * 2 + ende] = d3(v[0] ? hi.x : lo.x, v[1] ? hi.y : lo.y, v[2] ? hi.z : lo.z);
            }
        }
        return WK_OK;
    }
    if (m->art == WK_KANTE) return WK_E_KANTE;         /* braucht den Koerper: wk_berechne */
    int n = wk_umriss(m, sx, sy);
    if (!n) return WK_E_PROFIL;
    double cd = w_cos(dreh), sd = w_sin(dreh);
    struct cpoly* liste = 0;

    if (m->art == WK_DREH) {
        for (int i = 0; i < n; i++) if (sx[i] < -1e-9) return WK_E_ACHSE;
        int voll = m->winkel >= 359.999;
        int s = (int)(48 * m->winkel / 360.0); if (s < 3) s = 3;
        static D3 ring[2][WK_PROFIL];
        for (int k = 0; k <= s; k++) {
            double t = m->winkel / 180.0 * W_PI * k / s, c = w_cos(t), sn = w_sin(t);
            D3* r = ring[k & 1];
            for (int i = 0; i < n; i++) {
                D3 p = wk_raum(m->ebene, sx[i] * c, sy[i] + kopie_v, (voll && k == s) ? 0 : sx[i] * sn + m->w);
                if (voll && k == s) p = wk_raum(m->ebene, sx[i], sy[i] + kopie_v, m->w);
                r[i] = p;
            }
            if (!voll && (k == 0 || k == s)) {
                static D3 kappe[WK_PROFIL];
                for (int i = 0; i < n; i++) kappe[i] = k == 0 ? r[i] : r[n - 1 - i];
                liste = wk_poly_an(liste, kappe, n);
            }
            if (k) {
                D3* a = ring[(k - 1) & 1];
                for (int i = 0; i < n; i++) {
                    int j = (i + 1) % n;
                    D3 t1[3] = { a[i], r[j], a[j] }, t2[3] = { a[i], r[i], r[j] };
                    liste = wk_poly_an(liste, t1, 3); liste = wk_poly_an(liste, t2, 3);
                }
            }
        }
        return wk_abschluss(liste);
    }

    /* Hochziehen: Ringe von unten nach oben */
    int rund_ecken = m->ecke > 0 && m->form != WK_KREIS;
    int seg = rund_ecken ? (m->ecke_fase ? 1 : 5) : 0;
    double z1 = m->w, z2 = m->w + m->tiefe;
    double vorz = 1;                                   /* +1: Kanten nach innen (Rundung/Fase), -1: Senkung */
    double oben = m->oben, unten = m->unten;
    if (m->op == WK_WEG) {                             /* abziehen: von der Ebene nach unten */
        z2 = m->w; z1 = m->w - m->tiefe; vorz = -1;
        if (m->durch) { z1 = m->w - WK_GRENZE; z2 = m->w + WK_GRENZE; oben = unten = 0; }
    }
    if (oben + unten > z2 - z1 + 1e-9) return WK_E_GROSS;
    double zz[16], dd[16]; int nr = 0;
    int es = m->kante_fase ? 1 : 5;
    if (unten > 0) for (int k = 0; k <= es; k++) {
        double t = (double)k / es, a = t * W_PI / 2;
        if (m->kante_fase) { zz[nr] = z1 + unten * t; dd[nr] = vorz * unten * (1 - t); }
        else { zz[nr] = z1 + unten * (1 - w_cos(a)); dd[nr] = vorz * unten * (1 - w_sin(a)); }
        nr++;
    } else { zz[nr] = z1; dd[nr] = 0; nr++; }
    if (oben > 0) for (int k = 0; k <= es; k++) {
        double t = (double)k / es, a = t * W_PI / 2;
        if (m->kante_fase) { zz[nr] = z2 - oben * (1 - t); dd[nr] = vorz * oben * t; }
        else { zz[nr] = z2 - oben * (1 - w_sin(a)); dd[nr] = vorz * oben * (1 - w_cos(a)); }
        nr++;
    } else { zz[nr] = z2; dd[nr] = 0; nr++; }
    /* beim Abziehen etwas ueberstehen lassen, sonst bleiben Hautreste auf der Flaeche */
    double ueber_o = 0, mund = 0;
    if (m->op == WK_WEG && !m->durch) { ueber_o = 0.05; mund = dd[nr - 1]; }
    if (ueber_o > 0) { zz[nr] = z2 + ueber_o; dd[nr] = mund; nr++; }

    static D3 ring[2][WK_PROFIL];
    int np = 0;
    for (int k = 0; k < nr; k++) {
        if (dd[k] > -1e-12 && dd[k] < 1e-12) { for (int i = 0; i < n; i++) { vx[i] = sx[i]; vy[i] = sy[i]; } }
        else if (!wk_versatz(sx, sy, n, dd[k], vx, vy)) return WK_E_GROSS;
        double r = m->ecke - dd[k]; if (r < 0) r = 0;
        np = wk_ecken(vx, vy, n, seg ? r : 0, m->ecke_fase, seg, rx, ry);
        if (!np) return WK_E_GROSS;
        D3* akt = ring[k & 1];
        for (int i = 0; i < np; i++) {
            double a = rx[i] + kopie_u, b = ry[i] + kopie_v;
            akt[i] = wk_raum(m->ebene, a * cd - b * sd, a * sd + b * cd, zz[k]);
        }
        if (k == 0) {
            static D3 kappe[WK_PROFIL];
            for (int i = 0; i < np; i++) kappe[i] = akt[np - 1 - i];
            liste = wk_poly_an(liste, kappe, np);
        } else {
            D3* a = ring[(k - 1) & 1];
            for (int i = 0; i < np; i++) {
                int j = (i + 1) % np;
                D3 t1[3] = { a[i], a[j], akt[j] }, t2[3] = { a[i], akt[j], akt[i] };
                liste = wk_poly_an(liste, t1, 3); liste = wk_poly_an(liste, t2, 3);
            }
        }
        if (k == nr - 1) liste = wk_poly_an(liste, akt, np);
    }
    return wk_abschluss(liste);
}

/*
 * Netz ausduennen, ohne die Form zu aendern: Die booleschen Operationen zerschneiden Flaechen immer weiter. Eine Ecke,
 * die mitten in einer ebenen Flaeche (oder auf einer geraden Kante) liegt, wird auf eine Nachbarecke gezogen, wenn
 * dabei keine Flaeche ihre Ebene verlaesst oder umklappt. Ohne das waechst z. B. ein Lochkreis ins Unbrauchbare.
 */
static inline D3 wk_normale(D3 a, D3 b, D3 c, double* laenge) {
    D3 n = d_cross(d_sub(b, a), d_sub(c, a));
    double l = w_sqrt(d_dot(n, n)); *laenge = l;
    if (l > 1e-12) { n.x /= l; n.y /= l; n.z /= l; }
    return n;
}
static int wk_ecke_weg(const D3* v, uint32_t (*t)[3], int a, int b) {   /* Ecke a auf b ziehen; 1 = gemacht */
    int nachbarn[64], nn = 0, spitzen[8], ns = 0;
    int vor[64], nach[64], nf = 0;
    for (int c = wk_vkopf[a]; c >= 0; c = wk_vnaechst[c]) {
        uint32_t* d = t[c / 3];
        if (d[0] == d[1]) continue;
        if (nf >= 64) return 0;
        nach[nf] = (int)d[(c % 3 + 1) % 3]; vor[nf] = (int)d[(c % 3 + 2) % 3]; nf++;
        int hat_b = d[0] == (uint32_t)b || d[1] == (uint32_t)b || d[2] == (uint32_t)b;
        for (int k = 0; k < 3; k++) {
            int e = (int)d[k]; if (e == a || e == b) continue;
            if (hat_b) { if (ns < 8) spitzen[ns++] = e; else return 0; }
            int j; for (j = 0; j < nn; j++) if (nachbarn[j] == e) break;
            if (j == nn) { if (nn < 64) nachbarn[nn++] = e; else return 0; }
        }
        if (!hat_b) {   /* Flaeche bleibt: gleiche Ebene, gleiche Richtung */
            double l0, l1; D3 p[3] = { v[d[0]], v[d[1]], v[d[2]] };
            D3 n0 = wk_normale(p[0], p[1], p[2], &l0);
            if (l0 < 1e-9) return 0;
            if (d_abs(d_dot(n0, d_sub(v[b], v[a]))) > 1e-6) return 0;
            for (int k = 0; k < 3; k++) if (d[k] == (uint32_t)a) p[k] = v[b];
            D3 n1 = wk_normale(p[0], p[1], p[2], &l1);
            if (l1 < 1e-7 || d_dot(n0, n1) < 0.999999) return 0;
        }
    }
    if (ns != 2) return 0;
    /* der Flaechenkranz um a muss geschlossen sein (jeder Nachbar genau einmal davor und einmal danach) */
    for (int i = 0; i < nf; i++) {
        int zv = 0, zn = 0;
        for (int j = 0; j < nf; j++) { if (vor[j] == nach[i]) zv++; if (nach[j] == nach[i]) zn++; }
        if (zv != 1 || zn != 1) return 0;
    }
    /* gemeinsame Nachbarn von a und b duerfen nur die beiden Spitzen sein, sonst entstuende ein doppelter Flaechenrand */
    for (int c = wk_vkopf[b]; c >= 0; c = wk_vnaechst[c]) {
        uint32_t* d = t[c / 3];
        if (d[0] == d[1]) continue;
        for (int k = 0; k < 3; k++) {
            int e = (int)d[k]; if (e == a || e == b || e == spitzen[0] || e == spitzen[1]) continue;
            for (int j = 0; j < nn; j++) if (nachbarn[j] == e) return 0;
        }
    }
    for (int c = wk_vkopf[a]; c >= 0; c = wk_vnaechst[c]) {
        uint32_t* d = t[c / 3];
        if (d[0] == d[1]) continue;
        for (int k = 0; k < 3; k++) wk_vdreck[d[k]] = 1;
        if (d[0] == (uint32_t)b || d[1] == (uint32_t)b || d[2] == (uint32_t)b) d[0] = d[1] = d[2] = 0;   /* faellt weg */
        else for (int k = 0; k < 3; k++) if (d[k] == (uint32_t)a) d[k] = (uint32_t)b;
    }
    wk_vdreck[b] = 1;
    return 1;
}
static int wk_ausduennen(const D3* v, int nv, uint32_t (*t)[3], int nt) {
    if (nv > WK_EV || nt > WK_ET) return nt;
    for (int runde = 0; runde < 40; runde++) {
        for (int i = 0; i < nv; i++) { wk_vkopf[i] = -1; wk_vdreck[i] = 0; }
        for (int c = 0; c < nt * 3; c++) { int e = (int)t[c / 3][c % 3]; wk_vnaechst[c] = wk_vkopf[e]; wk_vkopf[e] = c; }
        int weg = 0;
        for (int a = 0; a < nv; a++) {
            if (wk_vdreck[a] || wk_vkopf[a] < 0) continue;
            for (int c = wk_vkopf[a]; c >= 0; c = wk_vnaechst[c]) {
                int i = c / 3, k = c % 3;
                if (t[i][0] == t[i][1]) continue;
                int b = (int)t[i][(k + 1) % 3];
                if (!wk_vdreck[b] && wk_ecke_weg(v, t, a, b)) { weg++; break; }
            }
        }
        int m = 0;
        for (int i = 0; i < nt; i++) if (t[i][0] != t[i][1]) { t[m][0] = t[i][0]; t[m][1] = t[i][1]; t[m][2] = t[i][2]; m++; }
        nt = m;
        if (!weg) break;
    }
    return nt;
}

/* Kanten des fertigen Koerpers mit beiden Flaechennormalen (scharfe Kante oder Umriss entscheidet die Anzeige) */
static uint32_t wk_hash_punkt(D3 p) {
    int64_t x = (int64_t)(p.x * 1e3 + (p.x < 0 ? -0.5 : 0.5)), y = (int64_t)(p.y * 1e3 + (p.y < 0 ? -0.5 : 0.5)), z = (int64_t)(p.z * 1e3 + (p.z < 0 ? -0.5 : 0.5));
    return (uint32_t)((uint64_t)x * 73856093ULL ^ (uint64_t)y * 19349663ULL ^ (uint64_t)z * 83492791ULL);
}
static inline int wk_nah(D3 a, D3 b) { D3 d = d_sub(a, b); return d_dot(d, d) < 4e-6; }
static void wk_kanten_finden(void) {
    for (int i = 0; i < WK_HT; i++) wk_hk[i] = 0;       /* 1 + Dreieck * 3 + Ecke */
    wk_nk = 0;
    for (int i = 0; i < wk_nt; i++) for (int k = 0; k < 3; k++) {
        D3 a = wk_tri[i * 3 + k], b = wk_tri[i * 3 + (k + 1) % 3];
        uint32_t h = (wk_hash_punkt(a) + wk_hash_punkt(b)) & (WK_HT - 1);
        for (;;) {
            int e = wk_hk[h];
            if (!e) { wk_hk[h] = 1 + i * 3 + k; break; }
            if (e > 0) {
                int j = (e - 1) / 3, q = (e - 1) % 3;
                D3 c = wk_tri[j * 3 + q], d = wk_tri[j * 3 + (q + 1) % 3];
                if (wk_nah(a, d) && wk_nah(b, c)) {
                    double l; D3 n1 = wk_normale(wk_tri[i*3], wk_tri[i*3+1], wk_tri[i*3+2], &l), n2 = wk_normale(wk_tri[j*3], wk_tri[j*3+1], wk_tri[j*3+2], &l);
                    if (d_dot(n1, n2) < 0.99999 && wk_nk < WK_MAXKN) {
                        wk_kn_t* z = &wk_kn[wk_nk++];
                        z->a = a; z->b = b;
                        z->n1[0] = (float)n1.x; z->n1[1] = (float)n1.y; z->n1[2] = (float)n1.z;
                        z->n2[0] = (float)n2.x; z->n2[1] = (float)n2.y; z->n2[2] = (float)n2.z;
                    }
                    wk_hk[h] = -1;          /* Paar gefunden, Platz bleibt fuer die Suchkette belegt */
                    break;
                }
            }
            h = (h + 1) & (WK_HT - 1);
        }
    }
}

#include "werkzusatz.h"

static void wk_uebernehmen(const D3* t, int nt) {
    wk_nt = nt; for (int i = 0; i < nt * 3; i++) wk_tri[i] = t[i];
}

static int wk_zeig_fuer = -1, wk_zeig_n;   /* Kantenzug dieses Merkmals zum Markieren aufheben */
static D3 wk_zeig[WK_KETTE + 1];

/* wk_w mit dem Hauptkoerper verknuepfen. 0 = gut */
static int wk_verknuepfen(int wop) {
    if (wk_nt == 0) {
        if (wop == CSG_VEREINIGUNG) wk_uebernehmen(wk_w, wk_nw);
        return WK_OK;
    }
    csg_reset();
    struct csg_erg e;
    int r = csg_boolesch(wop, wk_tri, wk_nt, wk_w, wk_nw, &e);
    if (r == -2) { wk_nt = 0; return WK_OK; }             /* nichts uebrig */
    if (r != 0 || ca_voll) return WK_E_SPEICHER;
    int nt = wk_ausduennen(e.v, e.nv, e.t, e.nt);
    if (nt > WK_MAXT) return WK_E_GROSS;
    wk_nt = nt; for (int i = 0; i < nt; i++) for (int k = 0; k < 3; k++) wk_tri[i * 3 + k] = e.v[e.t[i][k]];
    return WK_OK;
}

static int wk_kante_anwenden(const wk_merkmal_t* m, int f) {
    wk_haupt_nt = wk_nt;
    wk_kanten_finden();
    int s = wk_kante_suchen(m);
    if (s < 0) return WK_E_KANTE;
    wk_kette(s);
    if (f == wk_zeig_fuer) { wk_zeig_n = ket_m + 1; for (int i = 0; i <= ket_m; i++) wk_zeig[i] = ket_p[i]; }
    int innen, r = wk_kantenwerkzeug(m, &innen);
    if (r != WK_OK) return r;
    return wk_verknuepfen(innen ? CSG_VEREINIGUNG : CSG_DIFFERENZ);
}

/* den ganzen Verlauf neu berechnen. csg_arena() muss gesetzt sein. */
static int wk_berechne(const wk_teil_t* t) {
    wk_nt = wk_nk = 0; wk_haupt_nt = 0; wk_fehler_bei = -1; wk_zeig_n = 0;
    int fehler = WK_OK;
    for (int f = 0; f < t->n && fehler == WK_OK; f++) {
        const wk_merkmal_t* m = &t->m[f];
        if (m->aus || (m->art == WK_NETZ && m->op == WK_EIGEN)) continue;
        if (m->art == WK_KANTE) {
            if (wk_nt) fehler = wk_kante_anwenden(m, f); else fehler = WK_E_KANTE;
            if (fehler != WK_OK) wk_fehler_bei = f;
            continue;
        }
        int nm = m->muster, nk = m->art == WK_DREH ? 1 : m->kreis;
        for (int a = 0; a < nm && fehler == WK_OK; a++) for (int b = 0; b < nk && fehler == WK_OK; b++) {
            fehler = wk_werkzeug(m, a * m->du, a * m->dv, 2 * W_PI * b / nk);
            if (fehler == WK_OK)
                fehler = wk_verknuepfen(m->op == WK_DAZU ? CSG_VEREINIGUNG : m->op == WK_WEG ? CSG_DIFFERENZ : CSG_SCHNITT);
            if (fehler != WK_OK) wk_fehler_bei = f;
        }
    }
    wk_haupt_nt = wk_nt;
    for (int i = 0; i < wk_nt; i++) wk_von[i] = 0;
    for (int f = 0; f < t->n; f++) {                 /* eigenstaendige Teile bleiben getrennt */
        const wk_merkmal_t* m = &t->m[f];
        if (m->aus || m->art != WK_NETZ || m->op != WK_EIGEN) continue;
        int n = wk_netz_dreiecke(m, wk_tri + wk_nt * 3, WK_MAXT - wk_nt);
        if (n < 0) { if (fehler == WK_OK) { fehler = WK_E_GROSS; wk_fehler_bei = f; } continue; }
        for (int i = 0; i < n; i++) wk_von[wk_nt + i] = (uint8_t)(f + 1);
        wk_nt += n;
    }
    wk_kanten_finden();
    return fehler;
}

static void wk_grenzen(D3* lo, D3* hi) {
    *lo = d3(0, 0, 0); *hi = d3(0, 0, 0);
    for (int i = 0; i < wk_nt * 3; i++) {
        D3 p = wk_tri[i];
        if (!i) { *lo = *hi = p; continue; }
        if (p.x < lo->x) lo->x = p.x;
        if (p.y < lo->y) lo->y = p.y; if (p.z < lo->z) lo->z = p.z;
        if (p.x > hi->x) hi->x = p.x;
        if (p.y > hi->y) hi->y = p.y; if (p.z > hi->z) hi->z = p.z;
    }
}

static double wk_flaeche(void) {
    double s = 0;
    for (int i = 0; i < wk_nt; i++) {
        D3 c = d_cross(d_sub(wk_tri[i * 3 + 1], wk_tri[i * 3]), d_sub(wk_tri[i * 3 + 2], wk_tri[i * 3]));
        s += w_sqrt(d_dot(c, c)) / 2;
    }
    return s;
}

/* ───── Datei: "W95CWS1", Werkstoff, Anzahl, Groesse je Merkmal, Merkmale, danach je Netz-Merkmal seine Dreiecke ───── */
#define WK_DATEI_MAX (16u << 20)
/* Rueckgabe: Bytes, 0 = passt nicht in platz */
static uint32_t wk_speichern(const wk_teil_t* t, uint8_t* z, uint32_t platz) {
    const char* mg = "W95CWS1"; for (int i = 0; i < 8; i++) z[i] = (uint8_t)mg[i];
    z[7] = (uint8_t)t->material;                   /* 8. Byte: Werkstoff */
    uint32_t n = (uint32_t)t->n, g = (uint32_t)sizeof(wk_merkmal_t);
    for (int i = 0; i < 4; i++) { z[8 + i] = (uint8_t)(n >> (8 * i)); z[12 + i] = (uint8_t)(g >> (8 * i)); }
    const uint8_t* q = (const uint8_t*)t->m;
    for (uint32_t i = 0; i < n * g; i++) z[16 + i] = q[i];
    uint32_t p = 16 + n * g;
    for (uint32_t f = 0; f < n; f++) {
        if (t->m[f].art != WK_NETZ) continue;
        uint32_t ab = (uint32_t)t->m[f].p[3][0], len = (uint32_t)t->m[f].p[3][1] * 36;
        if (p + len > platz) return 0;
        const uint8_t* d = (const uint8_t*)(wk_pool + (uint64_t)ab * 9);
        for (uint32_t i = 0; i < len; i++) z[p + i] = d[i];
        p += len;
    }
    return p;
}
static int wk_laden(wk_teil_t* t, const uint8_t* q, uint32_t len) {
    const char* mg = "W95CWS1";
    if (len < 16) return -1;
    for (int i = 0; i < 7; i++) if (q[i] != (uint8_t)mg[i]) return -1;
    if (q[7] > 2) return -1;
    uint32_t n = 0, g = 0;
    for (int i = 0; i < 4; i++) { n |= (uint32_t)q[8 + i] << (8 * i); g |= (uint32_t)q[12 + i] << (8 * i); }
    if (n > WK_MAXM || g != sizeof(wk_merkmal_t) || len < 16 + n * g) return -1;
    uint8_t* z = (uint8_t*)t->m;
    for (uint32_t i = 0; i < n * g; i++) z[i] = q[16 + i];
    t->n = (int)n; t->material = q[7];
    uint32_t p = 16 + n * g; int pool_vorher = wk_pool_n;
    for (int f = 0; f < t->n; f++) {
        wk_merkmal_t* m = &t->m[f];
        wk_pruefe(m);
        if (m->art != WK_NETZ) continue;
        double wie = m->p[3][1];
        if (!(wie >= 1 && wie <= WK_MAXW) || wk_pool_n + (int)wie > WK_POOL || p + (uint32_t)wie * 36 > len) { wk_pool_n = pool_vorher; return -1; }
        uint8_t* d = (uint8_t*)(wk_pool + (uint64_t)wk_pool_n * 9);
        for (uint32_t i = 0; i < (uint32_t)wie * 36; i++) d[i] = q[p + i];
        p += (uint32_t)wie * 36;
        m->p[3][0] = wk_pool_n; m->p[3][1] = (int)wie; wk_netz_name(m)[WK_NAME - 1] = 0;
        wk_pool_n += (int)wie;
    }
    return 0;
}

#endif
