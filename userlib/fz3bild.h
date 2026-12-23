/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
/*
 * fz3bild.h — 3D-Darstellung fuer "Fahrzeug": Software-Rasterizer mit Tiefenpuffer, zeichnet Gelaende, Quader, Fahrzeug
 * (aus den verformten Knotenpositionen), Raeder, Schatten und Teilchen in einen 0x00RRGGBB-Puffer.
 * Keine Systemaufrufe, deshalb am PC pruefbar (tools/fz3_test.c schreibt Bilder).
 * Ehrlich: Flachschattierung je Dreieck, keine Texturen, keine Spiegelungen; Nebel macht den Horizont weich.
 */
#ifndef FZ3BILD_H
#define FZ3BILD_H

#include "fz3kern.h"

typedef struct { uint32_t* vp; float* zb; int vw, vh; } b3_bild;
typedef struct {
    float px, py, pz;            /* Position */
    float fx, fy, fz;            /* vorwaerts */
    float rx, ry, rz;            /* rechts */
    float ux, uy, uz;            /* oben */
    float f;                     /* Brennweite in Pixeln */
} b3_kam;

#define B3_ZN 0.15f

static inline uint32_t b3_rgb(int r, int g, int b) {
    r = r < 0 ? 0 : (r > 255 ? 255 : r); g = g < 0 ? 0 : (g > 255 ? 255 : g); b = b < 0 ? 0 : (b > 255 ? 255 : b);
    return ((uint32_t)r << 16) | ((uint32_t)g << 8) | (uint32_t)b;
}
static inline uint32_t b3_mix(uint32_t a, uint32_t b, int t256) {
    if (t256 <= 0) return a;
    if (t256 >= 256) return b;
    int ar = (a >> 16) & 255, ag = (a >> 8) & 255, ab = a & 255, br = (b >> 16) & 255, bg = (b >> 8) & 255, bb = b & 255;
    return b3_rgb(ar + (br - ar) * t256 / 256, ag + (bg - ag) * t256 / 256, ab + (bb - ab) * t256 / 256);
}
static inline uint32_t b3_hell(uint32_t c, int f256) {       /* 256 = unveraendert */
    int r = (int)((c >> 16) & 255) * f256 / 256, g = (int)((c >> 8) & 255) * f256 / 256, b = (int)(c & 255) * f256 / 256;
    return b3_rgb(r, g, b);
}

static uint32_t b3_nebel_farbe = 0x00B8CCE0u;
static float    b3_nebel_ab = 70.0f, b3_nebel_bis = 230.0f;

/* ───────── Kamera ───────── */
static void b3_kam_setzen(b3_kam* k, float px, float py, float pz, float zx, float zy, float zz, float f) {
    float dx = zx - px, dy = zy - py, dz = zz - pz;
    float l = f3_sqrt(dx * dx + dy * dy + dz * dz);
    if (l < 1e-4f) { dx = 1; dy = 0; dz = 0; l = 1; }
    dx /= l; dy /= l; dz /= l;
    float rx = -dz, rz = dx, rl = f3_sqrt(rx * rx + rz * rz);
    if (rl < 1e-4f) { rx = 0; rz = 1; rl = 1; }
    rx /= rl; rz /= rl;
    k->px = px; k->py = py; k->pz = pz;
    k->fx = dx; k->fy = dy; k->fz = dz;
    k->rx = rx; k->ry = 0; k->rz = rz;
    k->ux = k->ry * dz - k->rz * dy; k->uy = k->rz * dx - k->rx * dz; k->uz = k->rx * dy - k->ry * dx;
    k->f = f;
}
static inline void b3_cam(const b3_kam* k, float x, float y, float z, float* cx, float* cy, float* cz) {
    float dx = x - k->px, dy = y - k->py, dz = z - k->pz;
    *cx = dx * k->rx + dy * k->ry + dz * k->rz;
    *cy = dx * k->ux + dy * k->uy + dz * k->uz;
    *cz = dx * k->fx + dy * k->fy + dz * k->fz;
}

/* ───────── Rasterizer ───────── */
/* modus 0: Farbe + Tiefe schreiben; 1: nur abdunkeln (Schatten, Tiefe lesen) */
static void b3_tri_s(const b3_bild* g, float x0, float y0, float i0, float x1, float y1, float i1,
                     float x2, float y2, float i2, uint32_t c, int modus) {
    float area = (x1 - x0) * (y2 - y0) - (x2 - x0) * (y1 - y0);
    if (area > -1e-3f && area < 1e-3f) return;
    int minx = (int)f3_min(x0, f3_min(x1, x2)), maxx = (int)f3_max(x0, f3_max(x1, x2)) + 1;
    int miny = (int)f3_min(y0, f3_min(y1, y2)), maxy = (int)f3_max(y0, f3_max(y1, y2)) + 1;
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
            if (modus == 0) { row[x] = c; zr[x] = id; }
            else {
                uint32_t p = row[x];
                row[x] = ((p >> 1) & 0x007F7F7Fu) + ((p >> 3) & 0x001F1F1Fu);
            }
        }
    }
}

/* Dreieck in Kameraraum, mit Nah-Clipping */
static void b3_tri_k(const b3_bild* g, const b3_kam* k, const float* a, const float* b, const float* c, uint32_t col, int modus) {
    float v[4][3]; int n = 0;
    const float* P[3] = { a, b, c };
    for (int i = 0; i < 3; i++) {
        const float* p = P[i]; const float* q = P[(i + 1) % 3];
        int pin = p[2] >= B3_ZN, qin = q[2] >= B3_ZN;
        if (pin) { v[n][0] = p[0]; v[n][1] = p[1]; v[n][2] = p[2]; n++; }
        if (pin != qin && n < 4) {
            float t = (B3_ZN - p[2]) / (q[2] - p[2]);
            v[n][0] = p[0] + (q[0] - p[0]) * t; v[n][1] = p[1] + (q[1] - p[1]) * t; v[n][2] = B3_ZN; n++;
        }
    }
    if (n < 3) return;
    float sx[4], sy[4], si[4];
    float cx = (float)g->vw * 0.5f, cy = (float)g->vh * 0.5f;
    for (int i = 0; i < n; i++) {
        float iz = 1.0f / v[i][2];
        sx[i] = cx + k->f * v[i][0] * iz; sy[i] = cy - k->f * v[i][1] * iz; si[i] = iz;
    }
    for (int i = 1; i + 1 < n; i++) b3_tri_s(g, sx[0], sy[0], si[0], sx[i], sy[i], si[i], sx[i + 1], sy[i + 1], si[i + 1], col, modus);
}

static const float B3_SONNE[3] = { 0.42f, 0.78f, 0.46f };

/* Dreieck in Weltkoordinaten, flach beleuchtet, mit Nebel */
static void b3_tri_w(const b3_bild* g, const b3_kam* k, const float* a, const float* b, const float* c, uint32_t col, int hell_extra) {
    float ux = b[0] - a[0], uy = b[1] - a[1], uz = b[2] - a[2];
    float vx = c[0] - a[0], vy = c[1] - a[1], vz = c[2] - a[2];
    float nx = uy * vz - uz * vy, ny = uz * vx - ux * vz, nz = ux * vy - uy * vx;
    float nl = f3_sqrt(nx * nx + ny * ny + nz * nz);
    if (nl < 1e-8f) return;
    nx /= nl; ny /= nl; nz /= nl;
    float mx = (a[0] + b[0] + c[0]) * (1.0f / 3.0f), my = (a[1] + b[1] + c[1]) * (1.0f / 3.0f), mz = (a[2] + b[2] + c[2]) * (1.0f / 3.0f);
    float ex = k->px - mx, ey = k->py - my, ez = k->pz - mz;
    float dist = f3_sqrt(ex * ex + ey * ey + ez * ez);
    if (nx * ex + ny * ey + nz * ez < 0) { nx = -nx; ny = -ny; nz = -nz; }
    float d = nx * B3_SONNE[0] + ny * B3_SONNE[1] + nz * B3_SONNE[2];
    if (d < 0) d = 0;
    int h = 118 + (int)(d * 150.0f) + hell_extra;
    uint32_t cc = b3_hell(col, h);
    if (dist > b3_nebel_ab) cc = b3_mix(cc, b3_nebel_farbe, (int)(256.0f * (dist - b3_nebel_ab) / (b3_nebel_bis - b3_nebel_ab)));
    float A[3], B[3], C[3];
    b3_cam(k, a[0], a[1], a[2], &A[0], &A[1], &A[2]);
    b3_cam(k, b[0], b[1], b[2], &B[0], &B[1], &B[2]);
    b3_cam(k, c[0], c[1], c[2], &C[0], &C[1], &C[2]);
    if (A[2] < B3_ZN && B[2] < B3_ZN && C[2] < B3_ZN) return;
    b3_tri_k(g, k, A, B, C, cc, 0);
}
static void b3_quad_w(const b3_bild* g, const b3_kam* k, const float* a, const float* b, const float* c, const float* d, uint32_t col, int hell_extra) {
    b3_tri_w(g, k, a, b, c, col, hell_extra);
    b3_tri_w(g, k, a, c, d, col, hell_extra);
}

/* Linie in Weltkoordinaten (ohne Tiefentest), Nah-Clipping */
static void b3_linie_w(const b3_bild* g, const b3_kam* k, const float* a, const float* b, uint32_t col) {
    float A[3], B[3];
    b3_cam(k, a[0], a[1], a[2], &A[0], &A[1], &A[2]);
    b3_cam(k, b[0], b[1], b[2], &B[0], &B[1], &B[2]);
    if (A[2] < B3_ZN && B[2] < B3_ZN) return;
    if (A[2] < B3_ZN) { float t = (B3_ZN - A[2]) / (B[2] - A[2]); A[0] += (B[0] - A[0]) * t; A[1] += (B[1] - A[1]) * t; A[2] = B3_ZN; }
    if (B[2] < B3_ZN) { float t = (B3_ZN - B[2]) / (A[2] - B[2]); B[0] += (A[0] - B[0]) * t; B[1] += (A[1] - B[1]) * t; B[2] = B3_ZN; }
    float cx = (float)g->vw * 0.5f, cy = (float)g->vh * 0.5f;
    int x0 = (int)(cx + k->f * A[0] / A[2]), y0 = (int)(cy - k->f * A[1] / A[2]);
    int x1 = (int)(cx + k->f * B[0] / B[2]), y1 = (int)(cy - k->f * B[1] / B[2]);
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

/* ───────── Himmel ───────── */
static void b3_himmel(const b3_bild* g, const b3_kam* k, int strecke) {
    float hor = (float)g->vh * 0.5f + k->f * k->fy / f3_sqrt(1.0f - k->fy * k->fy + 1e-6f);
    uint32_t oben = strecke == 3 ? 0x003F6FB0u : 0x004A7CC4u;
    uint32_t unten = b3_nebel_farbe;
    for (int y = 0; y < g->vh; y++) {
        uint32_t c;
        if ((float)y >= hor) c = unten;
        else {
            int t = (int)(256.0f * ((float)y - 0.0f) / (hor > 1 ? hor : 1));
            c = b3_mix(oben, unten, t * t / 256);
        }
        uint32_t* row = g->vp + y * g->vw;
        for (int x = 0; x < g->vw; x++) row[x] = c;
    }
    for (int i = 0; i < g->vw * g->vh; i++) g->zb[i] = 0.0f;
}

/* ───────── Gelaende ───────── */
static uint32_t b3_boden_farbe(int s, float x, float z, float h, float hang) {
    if (s == 0) {
        uint32_t c = b3_mix(0x00508A38u, 0x007AA048u, (int)(f3_klemm((h + 2.0f) / 5.0f, 0.0f, 1.0f) * 256.0f));
        return b3_mix(c, 0x008A7448u, (int)(f3_klemm((hang - 0.18f) * 4.0f, 0.0f, 1.0f) * 256.0f));
    }
    if (s == 1) return 0x00686C70u;
    if (s == 2) {
        if (h < -1.0f) return 0x00403830u;
        if (f3_abs(z) < 9.0f && ((x >= 70 && x < 84) || (x >= 170 && x < 188) || (x >= 270 && x < 282))) return 0x00B09060u;
        return 0x00B0A078u;
    }
    {
        float dz = f3_abs(z - f3_strasse_z(x));
        if (dz < 5.0f && x < 362.0f) return (dz < 0.35f && ((int)(x / 4.0f) & 1)) ? 0x00D8D0A0u : 0x004C4C52u;
        return b3_mix(0x007C6A50u, 0x00A08C6Cu, (int)(f3_klemm(h / 25.0f, 0.0f, 1.0f) * 256.0f));
    }
}

#define B3_GN 48
static float b3_hg[(B3_GN + 1) * (B3_GN + 1)];

static void b3_gitter(const b3_bild* g, const b3_kam* k, int s, float mx, float mz, float schritt, int n, float tiefer,
                      float ix0, float iz0, float ix1, float iz1) {
    float x0 = (float)(int)(mx / schritt) * schritt - schritt * (float)(n / 2);
    float z0 = (float)(int)(mz / schritt) * schritt - schritt * (float)(n / 2);
    int w = n + 1;
    for (int j = 0; j <= n; j++) for (int i = 0; i <= n; i++) b3_hg[j * w + i] = f3_hoehe(s, x0 + (float)i * schritt, z0 + (float)j * schritt) - tiefer;
    for (int j = 0; j < n; j++) for (int i = 0; i < n; i++) {
        float xa = x0 + (float)i * schritt, za = z0 + (float)j * schritt, xb = xa + schritt, zb = za + schritt;
        if (xa >= ix0 && xb <= ix1 && za >= iz0 && zb <= iz1) continue;
        float h00 = b3_hg[j * w + i], h10 = b3_hg[j * w + i + 1], h01 = b3_hg[(j + 1) * w + i], h11 = b3_hg[(j + 1) * w + i + 1];
        /* grob ausserhalb des Blickfelds weglassen */
        float cxm = (xa + xb) * 0.5f, czm = (za + zb) * 0.5f;
        float dx = cxm - k->px, dz = czm - k->pz;
        float vor = dx * k->fx + dz * k->fz;
        if (vor < -schritt * 1.5f) continue;
        float seit = dx * k->rx + dz * k->rz;
        if (f3_abs(seit) > (vor + schritt * 1.5f) * 1.25f + schritt * 3.0f) continue;
        float hang = f3_max(f3_max(f3_abs(h10 - h00), f3_abs(h01 - h00)), f3_abs(h11 - h00)) / schritt;
        uint32_t c = b3_boden_farbe(s, cxm, czm, (h00 + h11) * 0.5f, hang);
        if ((i + j + (int)(x0 / schritt) + (int)(z0 / schritt)) & 1) c = b3_hell(c, 244);
        float A[3] = { xa, h00, za }, B[3] = { xb, h10, za }, C[3] = { xb, h11, zb }, D[3] = { xa, h01, zb };
        b3_tri_w(g, k, A, D, C, c, 0);
        b3_tri_w(g, k, A, C, B, c, 0);
    }
}

static void b3_gelaende(const b3_bild* g, const b3_kam* k, int s, float mx, float mz) {
    const float ns = 1.5f;
    float ext = ns * (float)(B3_GN / 2);
    float nx0 = (float)(int)(mx / ns) * ns - ext, nz0 = (float)(int)(mz / ns) * ns - ext;
    b3_gitter(g, k, s, mx, mz, 8.0f, 40, 0.3f, nx0, nz0, nx0 + 2 * ext, nz0 + 2 * ext);
    b3_gitter(g, k, s, mx, mz, ns, B3_GN, 0.0f, 1e9f, 1e9f, -1e9f, -1e9f);
}

static void b3_quader(const b3_bild* g, const b3_kam* k, const f3_welt* w) {
    for (int q = 0; q < w->nbox; q++) {
        const f3_box* b = &w->box[q];
        float dx = (b->x0 + b->x1) * 0.5f - k->px, dz = (b->z0 + b->z1) * 0.5f - k->pz;
        if (dx * k->fx + dz * k->fz < -30.0f && dx * dx + dz * dz > 900.0f) continue;
        float y0 = f3_hoehe(w->strecke, b->x0, b->z0) - 0.2f, y1 = b->h;
        uint32_t c = b->art == 0 ? 0x00A8A8A4u : (b->art == 1 ? 0x00D8A020u : 0x00989490u);
        float P[8][3] = {
            { b->x0, y0, b->z0 }, { b->x1, y0, b->z0 }, { b->x1, y0, b->z1 }, { b->x0, y0, b->z1 },
            { b->x0, y1, b->z0 }, { b->x1, y1, b->z0 }, { b->x1, y1, b->z1 }, { b->x0, y1, b->z1 } };
        b3_quad_w(g, k, P[4], P[7], P[6], P[5], b3_hell(c, 270), 0);          /* oben */
        b3_quad_w(g, k, P[0], P[1], P[5], P[4], c, 0);
        b3_quad_w(g, k, P[1], P[2], P[6], P[5], c, 0);
        b3_quad_w(g, k, P[2], P[3], P[7], P[6], c, 0);
        b3_quad_w(g, k, P[3], P[0], P[4], P[7], c, 0);
        if (b->art == 0) {                                                       /* gelbes Warnband an der Mauer */
            float hy0 = y1 * 0.72f, hy1 = y1 * 0.86f;
            float Q0[3] = { b->x0 - 0.02f, hy0, b->z0 }, Q1[3] = { b->x0 - 0.02f, hy0, b->z1 };
            float Q2[3] = { b->x0 - 0.02f, hy1, b->z1 }, Q3[3] = { b->x0 - 0.02f, hy1, b->z0 };
            b3_quad_w(g, k, Q0, Q1, Q2, Q3, 0x00E8C020u, 0);
        }
    }
}

/* ───────── Teilchen ───────── */
#define B3_TEILCHEN 96
typedef struct { float x, y, z, vx, vy, vz, t, t0; int art; } b3_teil;
static b3_teil b3_tl[B3_TEILCHEN];
static unsigned b3_rng = 12345;
static inline float b3_zuf(void) { b3_rng = b3_rng * 1664525u + 1013904223u; return (float)((b3_rng >> 8) & 0xFFFF) / 65535.0f; }

static void b3_teil_neu(float x, float y, float z, float vx, float vy, float vz, float t, int art) {
    for (int i = 0; i < B3_TEILCHEN; i++) if (b3_tl[i].t <= 0) { b3_tl[i] = (b3_teil){ x, y, z, vx, vy, vz, t, t, art }; return; }
}
static void b3_teilchen_schritt(float dt) {
    for (int i = 0; i < B3_TEILCHEN; i++) {
        b3_teil* p = &b3_tl[i];
        if (p->t <= 0) continue;
        p->t -= dt;
        p->x += p->vx * dt; p->y += p->vy * dt; p->z += p->vz * dt;
        if (p->art == 0) p->vy -= 9.81f * dt;
        else if (p->art == 1) { p->vy += 0.5f * dt; p->vx *= 1.0f - 1.5f * dt; p->vz *= 1.0f - 1.5f * dt; }
        else { p->vy += 1.5f * dt; p->vx *= 1.0f - 0.8f * dt; p->vz *= 1.0f - 0.8f * dt; }
    }
}
static void b3_teilchen_erzeugen(const f3_welt* w) {
    for (int i = 0; i < w->nk; i++) {
        const f3_k* n = &w->k[i];
        if (w->kontakt_n[i] > 120.0f * n->m * 0.12f && !n->rad && b3_zuf() < 0.6f) {
            int c = 1 + (int)(w->kontakt_n[i] / (n->m * 4.0f));
            if (c > 4) c = 4;
            for (int j = 0; j < c; j++)
                b3_teil_neu(n->x, n->y, n->z, n->vx * 0.3f + (b3_zuf() - 0.5f) * 6.0f, 1.0f + b3_zuf() * 4.0f, n->vz * 0.3f + (b3_zuf() - 0.5f) * 6.0f,
                            0.3f + b3_zuf() * 0.4f, 0);
        }
    }
    for (int q = 0; q < w->nr; q++) {
        const f3_r* r = &w->r[q]; const f3_k* n = &w->k[r->k];
        if (w->kontakt_art[r->k] && f3_abs(r->schlupf) > 3.0f && b3_zuf() < 0.5f)
            b3_teil_neu(n->x, n->y - n->r * 0.7f, n->z, n->vx * 0.2f + (b3_zuf() - 0.5f) * 1.5f, 0.6f + b3_zuf(), n->vz * 0.2f + (b3_zuf() - 0.5f) * 1.5f,
                        0.6f + b3_zuf() * 0.5f, 1);
    }
    if (w->dmg_prozent > 55.0f && b3_zuf() < 0.35f) {
        const f3_k* n = &w->k[F3_KN(4, 2)];
        b3_teil_neu(n->x, n->y + 0.1f, n->z, 0, 1.2f + b3_zuf(), 0, 1.4f + b3_zuf(), 2);
    }
}
static void b3_teilchen_zeichnen(const b3_bild* g, const b3_kam* k) {
    float cx = (float)g->vw * 0.5f, cy = (float)g->vh * 0.5f;
    for (int i = 0; i < B3_TEILCHEN; i++) {
        const b3_teil* p = &b3_tl[i];
        if (p->t <= 0) continue;
        float X, Y, Z; b3_cam(k, p->x, p->y, p->z, &X, &Y, &Z);
        if (Z < B3_ZN) continue;
        float iz = 1.0f / Z;
        int sx = (int)(cx + k->f * X * iz), sy = (int)(cy - k->f * Y * iz);
        float fr = p->t / p->t0;
        int sz = (int)(k->f * (p->art == 0 ? 0.05f : (p->art == 1 ? 0.25f : 0.35f)) * iz) + 1;
        uint32_t c = p->art == 0 ? (fr > 0.5f ? 0x00FFE060u : 0x00FF8020u) : (p->art == 1 ? b3_mix(0x00988868u, b3_nebel_farbe, (int)((1 - fr) * 200)) : b3_mix(0x00303030u, 0x00909090u, (int)((1 - fr) * 256)));
        for (int dy = -sz; dy <= sz; dy++) for (int dx = -sz; dx <= sz; dx++) {
            int x = sx + dx, y = sy + dy;
            if ((unsigned)x >= (unsigned)g->vw || (unsigned)y >= (unsigned)g->vh) continue;
            if (p->art != 0 && dx * dx + dy * dy > sz * sz + 1) continue;
            if (iz <= g->zb[y * g->vw + x]) continue;
            g->vp[y * g->vw + x] = c;
        }
    }
}

/* ───────── Fahrzeug ───────── */
static uint32_t b3_lack(const f3_welt* w, float dmg) {
    uint32_t c = w->typ->lack;
    int t = (int)(f3_klemm(dmg * 6.0f, 0.0f, 1.0f) * 150.0f);
    return b3_mix(c, 0x00302C28u, t);
}

static inline void b3_bilin(const float* a, const float* b, const float* c, const float* d, float u, float v, float* o) {
    /* a-b entlang u, d-c entlang u; v von a/b nach d/c */
    for (int i = 0; i < 3; i++) {
        float p = a[i] + (b[i] - a[i]) * u, q = d[i] + (c[i] - d[i]) * u;
        o[i] = p + (q - p) * v;
    }
}

static void b3_scheibe(const b3_bild* g, const b3_kam* k, const float* a, const float* b, const float* c, const float* d,
                       float u0, float u1, float v0, float v1, uint32_t col, int hell) {
    float P[4][3];
    b3_bilin(a, b, c, d, u0, v0, P[0]); b3_bilin(a, b, c, d, u1, v0, P[1]);
    b3_bilin(a, b, c, d, u1, v1, P[2]); b3_bilin(a, b, c, d, u0, v1, P[3]);
    {   /* leicht zur Kamera hin verschieben, damit Scheibe und Karosserie sich nicht beim Tiefentest streiten */
        float ux = P[1][0] - P[0][0], uy = P[1][1] - P[0][1], uz = P[1][2] - P[0][2];
        float vx = P[3][0] - P[0][0], vy = P[3][1] - P[0][1], vz = P[3][2] - P[0][2];
        float nx = uy * vz - uz * vy, ny = uz * vx - ux * vz, nz = ux * vy - uy * vx;
        float nl = f3_sqrt(nx * nx + ny * ny + nz * nz);
        if (nl > 1e-8f) {
            nx /= nl; ny /= nl; nz /= nl;
            if (nx * (k->px - P[0][0]) + ny * (k->py - P[0][1]) + nz * (k->pz - P[0][2]) < 0) { nx = -nx; ny = -ny; nz = -nz; }
            for (int i = 0; i < 4; i++) { P[i][0] += nx * 0.03f; P[i][1] += ny * 0.03f; P[i][2] += nz * 0.03f; }
        }
    }
    b3_quad_w(g, k, P[0], P[1], P[2], P[3], col, hell);
}

static void b3_zyl_rad(const b3_bild* g, const b3_kam* k, const float* h, const float* ax, const float* fv, const float* uv,
                       float R, float halb, float ph) {
    const int N = 12;
    float ring[2][12][3];
    for (int i = 0; i < N; i++) {
        float th = ph + (float)i * (6.2831853f / (float)N);
        float cs = f3_cos(th), sn = f3_sin(th);
        for (int j = 0; j < 2; j++) {
            float s = j ? halb : -halb;
            for (int m = 0; m < 3; m++) ring[j][i][m] = h[m] + R * (cs * fv[m] + sn * uv[m]) + s * ax[m];
        }
    }
    float m0[2][3], dummy[3] = { 0, 0, 0 };
    for (int j = 0; j < 2; j++) for (int m = 0; m < 3; m++) m0[j][m] = h[m] + (j ? halb : -halb) * ax[m] * 1.02f;
    (void)dummy;
    for (int i = 0; i < N; i++) {
        int i2 = (i + 1) % N;
        b3_quad_w(g, k, ring[0][i], ring[0][i2], ring[1][i2], ring[1][i], 0x00202022u, -30);
        uint32_t felge = (i & 1) ? 0x00B8BCC0u : 0x00707478u;
        for (int j = 0; j < 2; j++) {
            float inner[2][3];
            for (int m = 0; m < 3; m++) {
                float th0 = ph + (float)i * (6.2831853f / (float)N), th1 = ph + (float)(i + 1) * (6.2831853f / (float)N);
                (void)th0; (void)th1;
                inner[0][m] = m0[j][m] + (ring[j][i][m] - m0[j][m]) * 0.62f;
                inner[1][m] = m0[j][m] + (ring[j][i2][m] - m0[j][m]) * 0.62f;
            }
            b3_tri_w(g, k, m0[j], inner[0], inner[1], felge, 0);
            b3_quad_w(g, k, inner[0], ring[j][i], ring[j][i2], inner[1], 0x00181819u, -20);
        }
    }
}

/* Fahrzeug zeichnen. gitter: 1 = Balkenansicht darueber */
static void b3_auto(const b3_bild* g, const b3_kam* k, const f3_welt* w, int gitter) {
    const f3_typ* t = w->typ;
    /* Schaden je Knoten */
    float nd[F3_MAXK];
    float cnt[F3_MAXK];
    for (int i = 0; i < w->nk; i++) { nd[i] = 0; cnt[i] = 0; }
    for (int i = 0; i < w->nb; i++) {
        const f3_b* s = &w->b[i];
        float d = s->gebrochen ? 0.2f : f3_abs(s->dmg);
        nd[s->a] += d; cnt[s->a] += 1; nd[s->b] += d; cnt[s->b] += 1;
    }
    for (int i = 0; i < w->nk; i++) if (cnt[i] > 0) nd[i] /= cnt[i];
    #define NP(i) (&np[(i)][0])
    float np[F3_MAXK][3];
    for (int i = 0; i < w->nk; i++) { np[i][0] = w->k[i].x; np[i][1] = w->k[i].y; np[i][2] = w->k[i].z; }

    /* Schatten: Eckpunkte auf das Gelaende gelegt */
    {
        int e[4] = { F3_KN(0, 0), F3_KN(0, 1), F3_KN(4, 1), F3_KN(4, 0) };
        float S[4][3];
        for (int i = 0; i < 4; i++) {
            float x = np[e[i]][0], z = np[e[i]][2];
            float cxm = 0, czm = 0;
            (void)cxm; (void)czm;
            S[i][0] = x; S[i][2] = z; S[i][1] = f3_hoehe(w->strecke, x, z) + 0.12f;
        }
        float A[3], B[3], C[3], D[3];
        b3_cam(k, S[0][0], S[0][1], S[0][2], &A[0], &A[1], &A[2]);
        b3_cam(k, S[1][0], S[1][1], S[1][2], &B[0], &B[1], &B[2]);
        b3_cam(k, S[2][0], S[2][1], S[2][2], &C[0], &C[1], &C[2]);
        b3_cam(k, S[3][0], S[3][1], S[3][2], &D[0], &D[1], &D[2]);
        b3_tri_k(g, k, A, B, C, 0, 1);
        b3_tri_k(g, k, A, C, D, 0, 1);
    }

    uint32_t glas = 0x00243448u;
    int GL_SEITE = t->gl_seite, GL_FRONT = t->gl_front, GL_HECK = t->gl_heck;
    for (int gp = 0; gp < 4; gp++) {
        int s0 = gp, s1 = gp + 1;
        const float *LL0 = NP(F3_KN(s0, 0)), *LR0 = NP(F3_KN(s0, 1)), *UL0 = NP(F3_KN(s0, 2)), *UR0 = NP(F3_KN(s0, 3));
        const float *LL1 = NP(F3_KN(s1, 0)), *LR1 = NP(F3_KN(s1, 1)), *UL1 = NP(F3_KN(s1, 2)), *UR1 = NP(F3_KN(s1, 3));
        float dl = (nd[F3_KN(s0, 0)] + nd[F3_KN(s1, 0)] + nd[F3_KN(s0, 2)] + nd[F3_KN(s1, 2)]) * 0.25f;
        float dr = (nd[F3_KN(s0, 1)] + nd[F3_KN(s1, 1)] + nd[F3_KN(s0, 3)] + nd[F3_KN(s1, 3)]) * 0.25f;
        float dt_ = (nd[F3_KN(s0, 2)] + nd[F3_KN(s1, 2)] + nd[F3_KN(s0, 3)] + nd[F3_KN(s1, 3)]) * 0.25f;
        /* links (z-) */
        b3_quad_w(g, k, LL0, LL1, UL1, UL0, b3_lack(w, dl), 0);
        if (gp == GL_SEITE) b3_scheibe(g, k, LL0, LL1, UL1, UL0, 0.10f, 0.90f, 0.50f, 0.90f, dl > 0.07f ? 0x00667088u : glas, 6);
        /* rechts (z+) */
        b3_quad_w(g, k, LR0, LR1, UR1, UR0, b3_lack(w, dr), 0);
        if (gp == GL_SEITE) b3_scheibe(g, k, LR0, LR1, UR1, UR0, 0.10f, 0.90f, 0.50f, 0.90f, dr > 0.07f ? 0x00667088u : glas, 6);
        /* oben */
        b3_quad_w(g, k, UL0, UL1, UR1, UR0, b3_lack(w, dt_), 8);
        if (gp == GL_FRONT || gp == GL_HECK) b3_scheibe(g, k, UL0, UL1, UR1, UR0, 0.10f, 0.90f, 0.10f, 0.90f, dt_ > 0.07f ? 0x00667088u : glas, 10);
        /* unten */
        b3_quad_w(g, k, LL0, LR0, LR1, LL1, 0x00282624u, -40);
    }
    {   /* Heck */
        const float *LL = NP(F3_KN(0, 0)), *LR = NP(F3_KN(0, 1)), *UL = NP(F3_KN(0, 2)), *UR = NP(F3_KN(0, 3));
        float d = (nd[F3_KN(0, 0)] + nd[F3_KN(0, 1)] + nd[F3_KN(0, 2)] + nd[F3_KN(0, 3)]) * 0.25f;
        b3_quad_w(g, k, LL, UL, UR, LR, b3_lack(w, d), 0);
        b3_scheibe(g, k, LL, LR, UR, UL, 0.06f, 0.30f, 0.55f, 0.80f, 0x00E02020u, 12);
        b3_scheibe(g, k, LL, LR, UR, UL, 0.70f, 0.94f, 0.55f, 0.80f, 0x00E02020u, 12);
        /* Front */
        const float *FL = NP(F3_KN(4, 0)), *FR = NP(F3_KN(4, 1)), *GL = NP(F3_KN(4, 2)), *GR = NP(F3_KN(4, 3));
        float d2 = (nd[F3_KN(4, 0)] + nd[F3_KN(4, 1)] + nd[F3_KN(4, 2)] + nd[F3_KN(4, 3)]) * 0.25f;
        b3_quad_w(g, k, FL, GL, GR, FR, b3_lack(w, d2), 0);
        b3_scheibe(g, k, FL, FR, GR, GL, 0.06f, 0.30f, 0.45f, 0.80f, 0x00F8F4D0u, 20);
        b3_scheibe(g, k, FL, FR, GR, GL, 0.70f, 0.94f, 0.45f, 0.80f, 0x00F8F4D0u, 20);
        b3_scheibe(g, k, FL, FR, GR, GL, 0.34f, 0.66f, 0.15f, 0.40f, 0x00202020u, 0);
    }
    /* Raeder */
    for (int axle = 0; axle < 2; axle++) {
        const f3_k* L = &w->k[w->r[axle * 2].k]; const f3_k* Rr = &w->k[w->r[axle * 2 + 1].k];
        float ax[3] = { Rr->x - L->x, Rr->y - L->y, Rr->z - L->z };
        float al = f3_sqrt(ax[0] * ax[0] + ax[1] * ax[1] + ax[2] * ax[2]);
        if (al < 1e-4f) continue;
        for (int m = 0; m < 3; m++) ax[m] /= al;
        float up[3] = { 0, 0, 0 };
        for (int st = 0; st < 5; st++) {
            up[0] += np[F3_KN(st, 2)][0] + np[F3_KN(st, 3)][0] - np[F3_KN(st, 0)][0] - np[F3_KN(st, 1)][0];
            up[1] += np[F3_KN(st, 2)][1] + np[F3_KN(st, 3)][1] - np[F3_KN(st, 0)][1] - np[F3_KN(st, 1)][1];
            up[2] += np[F3_KN(st, 2)][2] + np[F3_KN(st, 3)][2] - np[F3_KN(st, 0)][2] - np[F3_KN(st, 1)][2];
        }
        float ul = f3_sqrt(up[0] * up[0] + up[1] * up[1] + up[2] * up[2]);
        if (ul < 1e-4f) continue;
        for (int m = 0; m < 3; m++) up[m] /= ul;
        /* vorwaerts = oben x seitlich, danach neu orthogonalisieren */
        float fv[3] = { up[1] * ax[2] - up[2] * ax[1], up[2] * ax[0] - up[0] * ax[2], up[0] * ax[1] - up[1] * ax[0] };
        float fl = f3_sqrt(fv[0] * fv[0] + fv[1] * fv[1] + fv[2] * fv[2]);
        if (fl < 1e-4f) continue;
        for (int m = 0; m < 3; m++) fv[m] /= fl;
        float uv[3] = { ax[1] * fv[2] - ax[2] * fv[1], ax[2] * fv[0] - ax[0] * fv[2], ax[0] * fv[1] - ax[1] * fv[0] };
        float axs[3] = { ax[0], ax[1], ax[2] }, fvs[3] = { fv[0], fv[1], fv[2] };
        if (axle == 1) {
            float c = f3_cos(w->delta), s = f3_sin(w->delta);
            for (int m = 0; m < 3; m++) { fvs[m] = fv[m] * c + ax[m] * s; axs[m] = ax[m] * c - fv[m] * s; }
        }
        for (int side = 0; side < 2; side++) {
            const f3_k* n = side ? Rr : L;
            const f3_r* r = &w->r[axle * 2 + side];
            float h[3] = { n->x, n->y, n->z };
            b3_zyl_rad(g, k, h, axs, fvs, uv, r->r, 0.11f * (r->r / 0.3f) + 0.03f, r->ph);
        }
    }
    if (gitter) {
        for (int i = 0; i < w->nb; i++) {
            const f3_b* s = &w->b[i];
            if (s->gebrochen) continue;
            float d = f3_abs(s->dmg) * 8.0f;
            uint32_t c = s->typ == 2 ? 0x0090B0FFu : b3_mix(0x0060FF60u, 0x00FF3030u, (int)(f3_klemm(d, 0.0f, 1.0f) * 256.0f));
            b3_linie_w(g, k, np[s->a], np[s->b], c);
        }
    }
    #undef NP
}

static void b3_szene(const b3_bild* g, const b3_kam* k, const f3_welt* w, int gitter) {
    float cx, cy, cz, vx, vy, vz;
    f3_schwerpunkt(w, &cx, &cy, &cz, &vx, &vy, &vz);
    b3_himmel(g, k, w->strecke);
    b3_gelaende(g, k, w->strecke, k->px + k->fx * 40.0f, k->pz + k->fz * 40.0f);
    b3_quader(g, k, w);
    b3_auto(g, k, w, gitter);
    b3_teilchen_zeichnen(g, k);
}

#endif
