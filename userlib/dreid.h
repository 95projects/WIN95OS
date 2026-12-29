/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2027 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
/*
 * dreid.h — kleiner 3D-Zeichner fuer Win95OS-Programme (Software, ohne Grafikkarte).
 *
 * Ein Programm legt zwei Puffer an (Farbe 0x00RRGGBB und Tiefe als float), stellt eine
 * Kamera ein, zeichnet Dreiecke und bringt das Bild mit gfx_blit() ins Fenster.
 *
 *   d3_bild g = { farbe, tiefe, breite, hoehe };
 *   d3_kam k;  d3_kam_setzen(&k,  px,py,pz,  zx,zy,zz,  480);   (Kamera, Blickziel, Brennweite)
 *   d3_himmel(&g, &k, 0x004A7CC4);                               (loescht auch die Tiefe)
 *   d3_kasten(&g, &k,  0,0,0,  1,1,1,  0x00C03030);
 *   gfx_blit(win, 0, 0, breite, hoehe, farbe);
 *
 * Achsen: x und z sind der Boden, y zeigt nach oben. Keine Systemaufrufe, keine libm:
 * am PC pruefbar. Ehrlich: Flachschattierung je Dreieck, keine Texturen, keine Spiegelungen.
 * Fahrzeug 3D, Ameisen 3D und Kommandant 3D benutzen denselben Zeichner.
 */
#ifndef DREID_H
#define DREID_H

#include <stdint.h>

/* ───────── Rechnen ───────── */
static inline float d3_abs(float x) { return x < 0 ? -x : x; }
static inline float d3_sqrt(float x) { return x <= 0 ? 0.0f : __builtin_sqrtf(x); }
static inline float d3_min(float a, float b) { return a < b ? a : b; }
static inline float d3_max(float a, float b) { return a > b ? a : b; }
static inline float d3_klemm(float x, float lo, float hi) { return x < lo ? lo : (x > hi ? hi : x); }
/* Sinus/Kosinus (Bogenmass), Genauigkeit fuer Zeichnen mehr als genug */
static inline float d3_sin(float x) {
    int n = (int)(x * 0.15915494f + (x >= 0 ? 0.5f : -0.5f));
    x -= (float)n * 6.28318531f;
    if (x > 1.57079633f) x = 3.14159265f - x;
    else if (x < -1.57079633f) x = -3.14159265f - x;
    float q = x * x;
    return x * (1.0f - q / 6.0f * (1.0f - q / 20.0f * (1.0f - q / 42.0f * (1.0f - q / 72.0f))));
}
static inline float d3_cos(float x) { return d3_sin(x + 1.57079633f); }

/* ───────── Bild und Kamera ───────── */
typedef struct {
    uint32_t* vp;                /* Farbe, vw*vh */
    float*    zb;                /* Tiefe, vw*vh */
    int vw, vh;
    uint32_t* kennung;           /* darf 0 sein; sonst je Pixel die Kennung des Getroffenen (zum Anklicken) */
    uint32_t  marke;             /* Kennung, die die naechsten Dreiecke schreiben */
} d3_bild;

typedef struct {
    float px, py, pz;            /* Position */
    float fx, fy, fz;            /* vorwaerts */
    float rx, ry, rz;            /* rechts */
    float ux, uy, uz;            /* oben */
    float f;                     /* Brennweite in Pixeln (Perspektive) */
    float ortho;                 /* > 0: Parallelprojektion mit so vielen Pixeln je Einheit */
} d3_kam;

#define D3_ZN 0.15f              /* naeher als das wird abgeschnitten */
#define D3_ORTHO_FERN 4000.0f    /* Parallelprojektion: groesste Tiefe */

static inline uint32_t d3_rgb(int r, int g, int b) {
    r = r < 0 ? 0 : (r > 255 ? 255 : r); g = g < 0 ? 0 : (g > 255 ? 255 : g); b = b < 0 ? 0 : (b > 255 ? 255 : b);
    return ((uint32_t)r << 16) | ((uint32_t)g << 8) | (uint32_t)b;
}
static inline uint32_t d3_mix(uint32_t a, uint32_t b, int t256) {
    if (t256 <= 0) return a;
    if (t256 >= 256) return b;
    int ar = (a >> 16) & 255, ag = (a >> 8) & 255, ab = a & 255, br = (b >> 16) & 255, bg = (b >> 8) & 255, bb = b & 255;
    return d3_rgb(ar + (br - ar) * t256 / 256, ag + (bg - ag) * t256 / 256, ab + (bb - ab) * t256 / 256);
}
static inline uint32_t d3_hell(uint32_t c, int f256) {       /* 256 = unveraendert */
    int r = (int)((c >> 16) & 255) * f256 / 256, g = (int)((c >> 8) & 255) * f256 / 256, b = (int)(c & 255) * f256 / 256;
    return d3_rgb(r, g, b);
}

/* Dunst in der Ferne (ab = Beginn, bis = voll); fuer keinen Dunst beide sehr gross setzen */
static uint32_t d3_nebel_farbe = 0x00B8CCE0u;
static float    d3_nebel_ab = 70.0f, d3_nebel_bis = 230.0f;
static float    d3_sonne[3] = { 0.42f, 0.78f, 0.46f };       /* Richtung zum Licht, Laenge 1 */

/* Kamera in (px,py,pz), Blick auf (zx,zy,zz) */
static inline void d3_kam_setzen(d3_kam* k, float px, float py, float pz, float zx, float zy, float zz, float f) {
    float dx = zx - px, dy = zy - py, dz = zz - pz;
    float l = d3_sqrt(dx * dx + dy * dy + dz * dz);
    if (l < 1e-4f) { dx = 1; dy = 0; dz = 0; l = 1; }
    dx /= l; dy /= l; dz /= l;
    float rx = -dz, rz = dx, rl = d3_sqrt(rx * rx + rz * rz);
    if (rl < 1e-4f) { rx = 0; rz = 1; rl = 1; }
    rx /= rl; rz /= rl;
    k->px = px; k->py = py; k->pz = pz;
    k->fx = dx; k->fy = dy; k->fz = dz;
    k->rx = rx; k->ry = 0; k->rz = rz;
    k->ux = k->ry * dz - k->rz * dy; k->uy = k->rz * dx - k->rx * dz; k->uz = k->rx * dy - k->ry * dx;
    k->f = f;
    k->ortho = 0;
}
/* Welt -> Kameraraum */
static inline void d3_cam(const d3_kam* k, float x, float y, float z, float* cx, float* cy, float* cz) {
    float dx = x - k->px, dy = y - k->py, dz = z - k->pz;
    *cx = dx * k->rx + dy * k->ry + dz * k->rz;
    *cy = dx * k->ux + dy * k->uy + dz * k->uz;
    *cz = dx * k->fx + dy * k->fy + dz * k->fz;
}
/* Welt -> Bildschirm. 0 = hinter der Kamera */
static inline int d3_punkt(const d3_bild* g, const d3_kam* k, float x, float y, float z, float* sx, float* sy) {
    float cx, cy, cz;
    d3_cam(k, x, y, z, &cx, &cy, &cz);
    if (cz < D3_ZN) return 0;
    float m = k->ortho > 0 ? k->ortho : k->f / cz;
    *sx = (float)g->vw * 0.5f + m * cx; *sy = (float)g->vh * 0.5f - m * cy;
    return 1;
}
/* Strahl durch den Bildpunkt (sx,sy): Start und Richtung */
static inline void d3_strahl(const d3_bild* g, const d3_kam* k, float sx, float sy, float o[3], float r[3]) {
    float x = sx - (float)g->vw * 0.5f, y = (float)g->vh * 0.5f - sy;
    if (k->ortho > 0) {
        x /= k->ortho; y /= k->ortho;
        o[0] = k->px + k->rx * x + k->ux * y; o[1] = k->py + k->ry * x + k->uy * y; o[2] = k->pz + k->rz * x + k->uz * y;
        r[0] = k->fx; r[1] = k->fy; r[2] = k->fz;
    } else {
        x /= k->f; y /= k->f;
        o[0] = k->px; o[1] = k->py; o[2] = k->pz;
        r[0] = k->fx + k->rx * x + k->ux * y; r[1] = k->fy + k->ry * x + k->uy * y; r[2] = k->fz + k->rz * x + k->uz * y;
    }
}
/* Wohin am Boden (Ebene y = h) zeigt der Bildpunkt? 0 = gar nicht */
static inline int d3_boden(const d3_bild* g, const d3_kam* k, float sx, float sy, float h, float* x, float* z) {
    float o[3], r[3];
    d3_strahl(g, k, sx, sy, o, r);
    if (d3_abs(r[1]) < 1e-6f) return 0;
    float t = (h - o[1]) / r[1];
    if (t < 0) return 0;
    *x = o[0] + r[0] * t; *z = o[2] + r[2] * t;
    return 1;
}

/* ───────── Rasterizer ───────── */
/* Dreieck in Bildschirmkoordinaten; i = Naehe (groesser = naeher).
 * modus 0: Farbe + Tiefe schreiben; 1: nur abdunkeln (Schatten, Tiefe lesen) */
static inline void d3_tri_s(const d3_bild* g, float x0, float y0, float i0, float x1, float y1, float i1,
                     float x2, float y2, float i2, uint32_t c, int modus) {
    float area = (x1 - x0) * (y2 - y0) - (x2 - x0) * (y1 - y0);
    if (area > -1e-3f && area < 1e-3f) return;
    int minx = (int)d3_min(x0, d3_min(x1, x2)), maxx = (int)d3_max(x0, d3_max(x1, x2)) + 1;
    int miny = (int)d3_min(y0, d3_min(y1, y2)), maxy = (int)d3_max(y0, d3_max(y1, y2)) + 1;
    if (minx < 0) minx = 0;
    if (miny < 0) miny = 0;
    if (maxx > g->vw) maxx = g->vw;
    if (maxy > g->vh) maxy = g->vh;
    if (minx >= maxx || miny >= maxy) return;
    float inv = 1.0f / area;
    float a0 = (y1 - y2) * inv, b0 = (x2 - x1) * inv;
    float a1 = (y2 - y0) * inv, b1 = (x0 - x2) * inv;
    for (int y = miny; y < maxy; y++) {
        float py = (float)y + 0.5f, px = (float)minx + 0.5f;
        float l0 = a0 * (px - x2) + b0 * (py - y2);
        float l1 = a1 * (px - x2) + b1 * (py - y2);
        uint32_t* row = g->vp + y * g->vw;
        float* zr = g->zb + y * g->vw;
        for (int x = minx; x < maxx; x++, l0 += a0, l1 += a1) {
            float l2 = 1.0f - l0 - l1;
            if (l0 < -0.0005f || l1 < -0.0005f || l2 < -0.0005f) continue;
            float id = l0 * i0 + l1 * i1 + l2 * i2;
            if (id <= zr[x]) continue;
            if (modus == 0) {
                row[x] = c; zr[x] = id;
                if (g->kennung) g->kennung[y * g->vw + x] = g->marke;
            } else {
                uint32_t p = row[x];
                row[x] = ((p >> 1) & 0x007F7F7Fu) + ((p >> 3) & 0x001F1F1Fu);
            }
        }
    }
}

/* Dreieck in Kameraraum, mit Nah-Clipping */
static inline void d3_tri_k(const d3_bild* g, const d3_kam* k, const float* a, const float* b, const float* c, uint32_t col, int modus) {
    float v[4][3]; int n = 0;
    const float* P[3] = { a, b, c };
    for (int i = 0; i < 3; i++) {
        const float* p = P[i]; const float* q = P[(i + 1) % 3];
        int pin = p[2] >= D3_ZN, qin = q[2] >= D3_ZN;
        if (pin) { v[n][0] = p[0]; v[n][1] = p[1]; v[n][2] = p[2]; n++; }
        if (pin != qin && n < 4) {
            float t = (D3_ZN - p[2]) / (q[2] - p[2]);
            v[n][0] = p[0] + (q[0] - p[0]) * t; v[n][1] = p[1] + (q[1] - p[1]) * t; v[n][2] = D3_ZN; n++;
        }
    }
    if (n < 3) return;
    float sx[4], sy[4], si[4];
    float cx = (float)g->vw * 0.5f, cy = (float)g->vh * 0.5f;
    for (int i = 0; i < n; i++) {
        if (k->ortho > 0) {
            sx[i] = cx + k->ortho * v[i][0]; sy[i] = cy - k->ortho * v[i][1]; si[i] = D3_ORTHO_FERN - v[i][2];
        } else {
            float iz = 1.0f / v[i][2];
            sx[i] = cx + k->f * v[i][0] * iz; sy[i] = cy - k->f * v[i][1] * iz; si[i] = iz;
        }
    }
    for (int i = 1; i + 1 < n; i++) d3_tri_s(g, sx[0], sy[0], si[0], sx[i], sy[i], si[i], sx[i + 1], sy[i + 1], si[i + 1], col, modus);
}

/* Dreieck in Weltkoordinaten, flach beleuchtet, mit Dunst. Von beiden Seiten sichtbar.
 * hell_extra: 0 = normal, positiv heller (256 = doppelt) */
static inline void d3_tri_w(const d3_bild* g, const d3_kam* k, const float* a, const float* b, const float* c, uint32_t col, int hell_extra) {
    float ux = b[0] - a[0], uy = b[1] - a[1], uz = b[2] - a[2];
    float vx = c[0] - a[0], vy = c[1] - a[1], vz = c[2] - a[2];
    float nx = uy * vz - uz * vy, ny = uz * vx - ux * vz, nz = ux * vy - uy * vx;
    float nl = d3_sqrt(nx * nx + ny * ny + nz * nz);
    if (nl < 1e-8f) return;
    nx /= nl; ny /= nl; nz /= nl;
    float mx = (a[0] + b[0] + c[0]) * (1.0f / 3.0f), my = (a[1] + b[1] + c[1]) * (1.0f / 3.0f), mz = (a[2] + b[2] + c[2]) * (1.0f / 3.0f);
    float ex = k->px - mx, ey = k->py - my, ez = k->pz - mz;
    float dist = d3_sqrt(ex * ex + ey * ey + ez * ez);
    if (k->ortho > 0) { ex = -k->fx; ey = -k->fy; ez = -k->fz; dist = 0; }
    if (nx * ex + ny * ey + nz * ez < 0) { nx = -nx; ny = -ny; nz = -nz; }
    float d = nx * d3_sonne[0] + ny * d3_sonne[1] + nz * d3_sonne[2];
    if (d < 0) d = 0;
    int h = 118 + (int)(d * 150.0f) + hell_extra;
    uint32_t cc = d3_hell(col, h);
    if (dist > d3_nebel_ab) cc = d3_mix(cc, d3_nebel_farbe, (int)(256.0f * (dist - d3_nebel_ab) / (d3_nebel_bis - d3_nebel_ab)));
    float A[3], B[3], C[3];
    d3_cam(k, a[0], a[1], a[2], &A[0], &A[1], &A[2]);
    d3_cam(k, b[0], b[1], b[2], &B[0], &B[1], &B[2]);
    d3_cam(k, c[0], c[1], c[2], &C[0], &C[1], &C[2]);
    if (A[2] < D3_ZN && B[2] < D3_ZN && C[2] < D3_ZN) return;
    d3_tri_k(g, k, A, B, C, cc, 0);
}
static inline void d3_quad_w(const d3_bild* g, const d3_kam* k, const float* a, const float* b, const float* c, const float* d, uint32_t col, int hell_extra) {
    d3_tri_w(g, k, a, b, c, col, hell_extra);
    d3_tri_w(g, k, a, c, d, col, hell_extra);
}

/* Linie in Weltkoordinaten (ohne Tiefentest), Nah-Clipping */
static inline void d3_linie_w(const d3_bild* g, const d3_kam* k, const float* a, const float* b, uint32_t col) {
    float A[3], B[3];
    d3_cam(k, a[0], a[1], a[2], &A[0], &A[1], &A[2]);
    d3_cam(k, b[0], b[1], b[2], &B[0], &B[1], &B[2]);
    if (A[2] < D3_ZN && B[2] < D3_ZN) return;
    if (A[2] < D3_ZN) { float t = (D3_ZN - A[2]) / (B[2] - A[2]); A[0] += (B[0] - A[0]) * t; A[1] += (B[1] - A[1]) * t; A[2] = D3_ZN; }
    if (B[2] < D3_ZN) { float t = (D3_ZN - B[2]) / (A[2] - B[2]); B[0] += (A[0] - B[0]) * t; B[1] += (A[1] - B[1]) * t; B[2] = D3_ZN; }
    float cx = (float)g->vw * 0.5f, cy = (float)g->vh * 0.5f;
    float ma = k->ortho > 0 ? k->ortho : k->f / A[2], mb = k->ortho > 0 ? k->ortho : k->f / B[2];
    int x0 = (int)(cx + ma * A[0]), y0 = (int)(cy - ma * A[1]);
    int x1 = (int)(cx + mb * B[0]), y1 = (int)(cy - mb * B[1]);
    if ((x0 < -2000 && x1 < -2000) || (x0 > 3000 && x1 > 3000)) return;
    int dx = x1 > x0 ? x1 - x0 : x0 - x1, dy = y1 > y0 ? y0 - y1 : y1 - y0;
    int sx = x0 < x1 ? 1 : -1, sy = y0 < y1 ? 1 : -1, e = dx + dy;
    for (int n = 0; n < 3000; n++) {
        if ((unsigned)x0 < (unsigned)g->vw && (unsigned)y0 < (unsigned)g->vh) g->vp[y0 * g->vw + x0] = col;
        if (x0 == x1 && y0 == y1) break;
        int e2 = 2 * e;
        if (e2 >= dy) { e += dy; x0 += sx; }
        if (e2 <= dx) { e += dx; y0 += sy; }
    }
}

/* Hintergrund: Verlauf von "oben" bis zur Dunstfarbe am Horizont. Loescht Tiefe und Kennung. */
static inline void d3_himmel(const d3_bild* g, const d3_kam* k, uint32_t oben) {
    float hor = (float)g->vh * 0.5f + k->f * k->fy / d3_sqrt(1.0f - k->fy * k->fy + 1e-6f);
    uint32_t unten = d3_nebel_farbe;
    for (int y = 0; y < g->vh; y++) {
        uint32_t c;
        if ((float)y >= hor) c = unten;
        else {
            int t = (int)(256.0f * ((float)y - 0.0f) / (hor > 1 ? hor : 1));
            c = d3_mix(oben, unten, t * t / 256);
        }
        uint32_t* row = g->vp + y * g->vw;
        for (int x = 0; x < g->vw; x++) row[x] = c;
    }
    for (int i = 0; i < g->vw * g->vh; i++) g->zb[i] = 0.0f;
    if (g->kennung) for (int i = 0; i < g->vw * g->vh; i++) g->kennung[i] = 0;
}

/* ───────── Fertige Formen ───────── */
/* Ist ein Kreis am Boden (grob) im Blick? */
static inline int d3_sichtbar(const d3_kam* k, float x, float z, float r, float weit) {
    float dx = x - k->px, dz = z - k->pz;
    float vor = dx * k->fx + dz * k->fz, seit = dx * k->rx + dz * k->rz;
    if (vor < -r || vor > weit + r) return 0;
    return d3_abs(seit) < d3_max(vor, 0.0f) * 1.25f + r * 1.6f + 4.0f;
}
/* waagrechtes Rechteck in Hoehe y */
static inline void d3_flaeche(const d3_bild* g, const d3_kam* k, float x0, float z0, float x1, float z1, float y, uint32_t c) {
    float A[3] = { x0, y, z0 }, B[3] = { x1, y, z0 }, C[3] = { x1, y, z1 }, D[3] = { x0, y, z1 };
    d3_quad_w(g, k, A, D, C, B, c, 0);
}
/* grosse Flaechen in Stuecke teilen, damit Dunst und Abschneiden stimmen */
static inline void d3_teppich(const d3_bild* g, const d3_kam* k, float x0, float z0, float x1, float z1, float y, uint32_t c, float st) {
    for (float x = x0; x < x1 - 0.01f; x += st) for (float z = z0; z < z1 - 0.01f; z += st) {
        float xe = d3_min(x + st, x1), ze = d3_min(z + st, z1);
        if (d3_sichtbar(k, (x + xe) * 0.5f, (z + ze) * 0.5f, st, d3_nebel_bis)) d3_flaeche(g, k, x, z, xe, ze, y, c);
    }
}
/* achsenparalleler Kasten (Boden wird nicht gezeichnet) */
static inline void d3_kasten(const d3_bild* g, const d3_kam* k, float x0, float y0, float z0, float x1, float y1, float z1, uint32_t c) {
    float P[8][3] = { { x0, y0, z0 }, { x1, y0, z0 }, { x1, y0, z1 }, { x0, y0, z1 }, { x0, y1, z0 }, { x1, y1, z0 }, { x1, y1, z1 }, { x0, y1, z1 } };
    if (k->py > y1 || k->ortho > 0) d3_quad_w(g, k, P[4], P[7], P[6], P[5], c, 0);
    if (k->pz < z0 || k->ortho > 0) d3_quad_w(g, k, P[0], P[1], P[5], P[4], c, 0);
    if (k->px > x1 || k->ortho > 0) d3_quad_w(g, k, P[1], P[2], P[6], P[5], c, 0);
    if (k->pz > z1 || k->ortho > 0) d3_quad_w(g, k, P[2], P[3], P[7], P[6], c, 0);
    if (k->px < x0 || k->ortho > 0) d3_quad_w(g, k, P[3], P[0], P[4], P[7], c, 0);
}
/* gedrehter Kasten: Mitte (x,z), Blickrichtung (vx,vz) mit Laenge 1; l = entlang, q = quer */
static inline void d3_dreh_kasten(const d3_bild* g, const d3_kam* k, float x, float z, float vx, float vz,
                           float l0, float l1, float y0, float y1, float q0, float q1, uint32_t c) {
    float P[8][3];
    for (int i = 0; i < 8; i++) {
        float l = (i == 1 || i == 2 || i == 5 || i == 6) ? l1 : l0, q = (i == 2 || i == 3 || i == 6 || i == 7) ? q1 : q0;
        P[i][0] = x + vx * l - vz * q; P[i][2] = z + vz * l + vx * q; P[i][1] = i < 4 ? y0 : y1;
    }
    d3_quad_w(g, k, P[4], P[7], P[6], P[5], c, 0);
    d3_quad_w(g, k, P[0], P[1], P[5], P[4], c, 0);
    d3_quad_w(g, k, P[1], P[2], P[6], P[5], c, 0);
    d3_quad_w(g, k, P[2], P[3], P[7], P[6], c, 0);
    d3_quad_w(g, k, P[3], P[0], P[4], P[7], c, 0);
}
/* Kegelstumpf, stehend: Radius r0 unten (y0), r1 oben (y1); r1 = 0 gibt einen Kegel */
static inline void d3_kegel(const d3_bild* g, const d3_kam* k, float x, float z, float y0, float y1, float r0, float r1, int ecken, uint32_t c) {
    float m[3] = { x, y1, z };
    for (int i = 0; i < ecken; i++) {
        float a = 6.28318531f * (float)i / (float)ecken, b = 6.28318531f * (float)(i + 1) / (float)ecken;
        float A[3] = { x + r0 * d3_cos(a), y0, z + r0 * d3_sin(a) }, B[3] = { x + r0 * d3_cos(b), y0, z + r0 * d3_sin(b) };
        float C[3] = { x + r1 * d3_cos(b), y1, z + r1 * d3_sin(b) }, D[3] = { x + r1 * d3_cos(a), y1, z + r1 * d3_sin(a) };
        if (r1 > 0) { d3_quad_w(g, k, A, B, C, D, c, 0); d3_tri_w(g, k, m, D, C, c, 0); }
        else d3_tri_w(g, k, A, B, m, c, 0);
    }
}
/* Kugel / Ellipsoid aus wenigen Flaechen: Radien rx (x), ry (hoch), rz (z) */
static inline void d3_kugel(const d3_bild* g, const d3_kam* k, float x, float y, float z, float rx, float ry, float rz, int ecken, uint32_t c) {
    int ringe = ecken / 2 < 2 ? 2 : ecken / 2;
    for (int j = 0; j < ringe; j++) {
        float p = -1.57079633f + 3.14159265f * (float)j / (float)ringe, q = -1.57079633f + 3.14159265f * (float)(j + 1) / (float)ringe;
        for (int i = 0; i < ecken; i++) {
            float a = 6.28318531f * (float)i / (float)ecken, b = 6.28318531f * (float)(i + 1) / (float)ecken;
            float A[3] = { x + rx * d3_cos(p) * d3_cos(a), y + ry * d3_sin(p), z + rz * d3_cos(p) * d3_sin(a) };
            float B[3] = { x + rx * d3_cos(p) * d3_cos(b), y + ry * d3_sin(p), z + rz * d3_cos(p) * d3_sin(b) };
            float C[3] = { x + rx * d3_cos(q) * d3_cos(b), y + ry * d3_sin(q), z + rz * d3_cos(q) * d3_sin(b) };
            float D[3] = { x + rx * d3_cos(q) * d3_cos(a), y + ry * d3_sin(q), z + rz * d3_cos(q) * d3_sin(a) };
            d3_quad_w(g, k, A, B, C, D, c, 0);
        }
    }
}

#endif
