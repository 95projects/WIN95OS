/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2027 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
/*
 * Import fuer die CAD Werkstatt: STL (binaer und Text) und die Szenen der CAD.ELF (.CAD, Format siehe userprog/cad.c).
 * Die Dateien sind fremde Daten: jede Laenge und jeder Index wird geprueft. Einheiten werden als Millimeter gelesen.
 */
#ifndef WERKIMPORT_H
#define WERKIMPORT_H
#include "werkkern.h"

static uint32_t wi_u32(const uint8_t* q) { return (uint32_t)q[0] | (uint32_t)q[1] << 8 | (uint32_t)q[2] << 16 | (uint32_t)q[3] << 24; }
static float wi_f32(const uint8_t* q) { union { uint32_t u; float f; } c; c.u = wi_u32(q); return c.f; }
static int wi_gut(double v) { return v == v && v > -1e6 && v < 1e6; }

/* Dreieck anhaengen; entartete entfallen. -1 = zu viele */
static int wi_dazu(D3* z, int n, int platz, D3 a, D3 b, D3 c) {
    D3 k = d_cross(d_sub(b, a), d_sub(c, a));
    if (d_dot(k, k) < 1e-14) return n;
    if (n >= platz) return -1;
    z[n * 3] = a; z[n * 3 + 1] = b; z[n * 3 + 2] = c;
    return n + 1;
}
static void wi_richten(D3* t, int n) {          /* Normalen nach aussen */
    if (wk_volumen(t, n) < 0) for (int i = 0; i < n; i++) { D3 h = t[i * 3 + 1]; t[i * 3 + 1] = t[i * 3 + 2]; t[i * 3 + 2] = h; }
}

/* STL -> z. Rueckgabe: Dreiecke, -1 = keine gueltige STL, -2 = zu viele Dreiecke. buf[len] muss 0 sein */
static int wk_stl_lesen(const uint8_t* buf, uint32_t len, D3* z, int platz) {
    int n = 0;
    if (len >= 84 && wi_u32(buf + 80) <= (len - 84) / 50 && len == 84 + 50 * wi_u32(buf + 80)) {
        uint32_t nt = wi_u32(buf + 80);
        for (uint32_t i = 0; i < nt; i++) {
            const uint8_t* q = buf + 84 + 50 * i + 12;
            D3 p[3];
            for (int k = 0; k < 3; k++) {
                p[k] = d3(wi_f32(q + 12 * k), wi_f32(q + 12 * k + 4), wi_f32(q + 12 * k + 8));
                if (!wi_gut(p[k].x) || !wi_gut(p[k].y) || !wi_gut(p[k].z)) return -1;
            }
            n = wi_dazu(z, n, platz, p[0], p[1], p[2]);
            if (n < 0) return -2;
        }
    } else {
        if (len < 15 || buf[0] != 's' || buf[1] != 'o' || buf[2] != 'l' || buf[3] != 'i' || buf[4] != 'd') return -1;
        D3 p[3]; int k = 0;
        const char* s = (const char*)buf; const char* ende = s + len;
        while (s + 6 < ende && *s) {
            if (s[0] == 'v' && s[1] == 'e' && s[2] == 'r' && s[3] == 't' && s[4] == 'e' && s[5] == 'x') {
                s += 6;
                double v[3];
                for (int a = 0; a < 3; a++) {
                    while (*s == ' ' || *s == '\t') s++;
                    const char* nach; v[a] = w_strtod_ex(s, &nach, 0);
                    if (nach == s || !wi_gut(v[a])) return -1;
                    s = nach;
                }
                p[k++] = d3(v[0], v[1], v[2]);
                if (k == 3) { n = wi_dazu(z, n, platz, p[0], p[1], p[2]); if (n < 0) return -2; k = 0; }
            } else s++;
        }
    }
    if (n < 4) return -1;
    wi_richten(z, n);
    return n;
}

/* ───── Szenen der CAD.ELF ───── */
#define WI_OBJ_MAX 32
enum { WI_QUADER, WI_ZYLINDER, WI_KUGEL, WI_KEGEL, WI_NETZ };

/* Grundkoerper mit Kantenlaenge 1 um den Ursprung (wie in cad.c) */
static int wi_grundkoerper(int typ, D3* z) {
    int n = 0;
    if (typ == WI_QUADER) {
        D3 v[8]; for (int i = 0; i < 8; i++) v[i] = d3((i & 1) ? 0.5 : -0.5, (i & 2) ? 0.5 : -0.5, (i & 4) ? 0.5 : -0.5);
        static const uint8_t f[6][4] = { {0,4,6,2}, {1,3,7,5}, {0,1,5,4}, {2,6,7,3}, {0,2,3,1}, {4,5,7,6} };
        for (int i = 0; i < 6; i++) { n = wi_dazu(z, n, 1000, v[f[i][0]], v[f[i][1]], v[f[i][2]]); n = wi_dazu(z, n, 1000, v[f[i][0]], v[f[i][2]], v[f[i][3]]); }
    } else if (typ == WI_ZYLINDER || typ == WI_KEGEL) {
        for (int i = 0; i < 24; i++) {
            double a = 2 * W_PI * i / 24, b = 2 * W_PI * ((i + 1) % 24) / 24;
            D3 u0 = d3(0.5 * w_cos(a), 0.5 * w_sin(a), -0.5), u1 = d3(0.5 * w_cos(b), 0.5 * w_sin(b), -0.5);
            n = wi_dazu(z, n, 1000, d3(0, 0, -0.5), u1, u0);
            if (typ == WI_KEGEL) n = wi_dazu(z, n, 1000, u0, u1, d3(0, 0, 0.5));
            else {
                D3 o0 = d3(u0.x, u0.y, 0.5), o1 = d3(u1.x, u1.y, 0.5);
                n = wi_dazu(z, n, 1000, u0, u1, o1); n = wi_dazu(z, n, 1000, u0, o1, o0);
                n = wi_dazu(z, n, 1000, d3(0, 0, 0.5), o0, o1);
            }
        }
    } else {                                        /* Kugel: 12 Baender, 20 Streifen */
        for (int k = 0; k < 12; k++) for (int j = 0; j < 20; j++) {
            D3 p[4];
            for (int q = 0; q < 4; q++) {
                int kk = k + (q >= 2), jj = (j + (q == 1 || q == 2)) % 20;
                double ph = W_PI * kk / 12, th = 2 * W_PI * jj / 20;
                double sp = kk == 0 || kk == 12 ? 0 : w_sin(ph);
                p[q] = d3(0.5 * sp * w_cos(th), 0.5 * sp * w_sin(th), 0.5 * (kk == 0 ? 1 : kk == 12 ? -1 : w_cos(ph)));
            }
            n = wi_dazu(z, n, 1000, p[0], p[3], p[2]); n = wi_dazu(z, n, 1000, p[0], p[2], p[1]);
        }
    }
    wi_richten(z, n);
    return n;
}

/*
 * .CAD lesen: jedes Objekt wird in z gebaut (Weltkoordinaten) und an fertig(name, z, n) gegeben.
 * Rueckgabe: Objekte, -1 = keine gueltige Datei, -2 = zu gross, -3 = fertig() hat abgelehnt
 */
static int wk_cadelf_lesen(const uint8_t* buf, uint32_t len, D3* z, int platz, int (*fertig)(const char*, const D3*, int)) {
    static const char mg[8] = "W95CAD1";
    if (len < 48) return -1;
    for (int i = 0; i < 8; i++) if (buf[i] != (uint8_t)mg[i]) return -1;
    if (wi_u32(buf + 8) != 1) return -1;
    uint32_t no = wi_u32(buf + 12), nm = wi_u32(buf + 16);
    if (no > WI_OBJ_MAX || nm > WI_OBJ_MAX) return -1;
    uint32_t kopf = 20 + 28;                      /* dahinter: Kamera (7 Zahlen) */
    if ((uint64_t)kopf + (uint64_t)no * 72 > len) return -1;
    uint32_t netz_bei[WI_OBJ_MAX], p = kopf + no * 72;
    for (uint32_t j = 0; j < nm; j++) {
        if ((uint64_t)p + 12 > len) return -1;
        uint32_t nv = wi_u32(buf + p), nt = wi_u32(buf + p + 4), ne = wi_u32(buf + p + 8);
        uint64_t g = 12 + 12ULL * nv + 12ULL * nt + 8ULL * ne;
        if (!nv || (uint64_t)p + g > len) return -1;
        netz_bei[j] = p; p += (uint32_t)g;
    }
    static D3 grund[3000];                       /* 1000 Dreiecke */
    for (uint32_t i = 0; i < no; i++) {
        const uint8_t* o = buf + kopf + i * 72;
        uint32_t typ = wi_u32(o), netz = wi_u32(o + 12);
        if (typ > WI_NETZ || (typ == WI_NETZ && netz >= nm)) return -1;
        char name[20]; for (int k = 0; k < 19; k++) name[k] = (char)o[16 + k]; name[19] = 0;
        double f[9]; for (int k = 0; k < 9; k++) { f[k] = wi_f32(o + 36 + 4 * k); if (!wi_gut(f[k])) return -1; }
        int n = 0, ng = 0;
        const uint8_t* mv = 0; const uint8_t* mt = 0; uint32_t nv = 0;
        if (typ == WI_NETZ) {
            const uint8_t* m = buf + netz_bei[netz];
            nv = wi_u32(m); ng = (int)wi_u32(m + 4); mv = m + 12; mt = mv + 12 * nv;
        } else ng = wi_grundkoerper((int)typ, grund);
        if (ng < 0 || ng > platz) return -2;
        for (int t = 0; t < ng; t++) {
            D3 e[3];
            for (int k = 0; k < 3; k++) {
                D3 v;
                if (typ == WI_NETZ) {
                    uint32_t ix = wi_u32(mt + 12 * t + 4 * k);
                    if (ix >= nv) return -1;
                    v = d3(wi_f32(mv + 12 * ix), wi_f32(mv + 12 * ix + 4), wi_f32(mv + 12 * ix + 8));
                    if (!wi_gut(v.x) || !wi_gut(v.y) || !wi_gut(v.z)) return -1;
                } else v = grund[t * 3 + k];
                double x = v.x * f[6], y = v.y * f[7], zz = v.z * f[8];
                wk_dreh3(&y, &zz, f[3]); wk_dreh3(&zz, &x, f[4]); wk_dreh3(&x, &y, f[5]);
                e[k] = d3(x + f[0], y + f[1], zz + f[2]);
            }
            n = wi_dazu(z, n, platz, e[0], e[1], e[2]);
            if (n < 0) return -2;
        }
        if (!n) continue;
        wi_richten(z, n);
        if (fertig(name, z, n) != 0) return -3;
    }
    return (int)no;
}
#endif
