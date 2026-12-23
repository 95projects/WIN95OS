/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
#ifndef WGPU_H
#define WGPU_H
/*
 * WebGPU Stufe B: Texturformate, Texel-Kodierung, Abtastung (Sampler), Kopien und Render-Pipeline (Rasterizer) als Software.
 * Alles selbst geschrieben. Texturen liegen als ArrayBuffer im JavaScript-Speicher; hier kommen nur Beschreiber (struct wg_tex) und Zeiger an.
 * Layout eines Texturspeichers: Ebene 0 = Tiefenebene (bzw. Farbe, bzw. nur Schablone bei stencil8), danach - bei Tiefe+Schablone - Ebene 1 = Schablone.
 * Innerhalb einer Ebene: Mip-Level nacheinander; je Level: Schicht/Tiefenscheibe, Zeile, Texel; Texel = bpt * samples Byte (Sample-weise).
 * Gehoert zur QuickJS-Gruppe des Makefiles (SSE2-Gleitkomma).
 */
#include <stdint.h>
#include <stddef.h>

#define WP_MAXLV 16

enum { WP_UNORM, WP_SNORM, WP_UINT, WP_SINT, WP_FLOAT, WP_PACKED };
enum { WPF_RENDER = 1, WPF_BLEND = 2, WPF_STORAGE = 4, WPF_MSAA = 8, WPF_FILTER = 16, WPF_FEAT_RG11 = 32, WPF_FEAT_F32BLEND = 64, WPF_FEAT_BGRA_STOR = 128 };

struct wp_fmt {
    const char* name;
    uint8_t bpt;       /* Byte je Texel der Ebene 0 */
    uint8_t nch;       /* Kanaele (Farbe) */
    uint8_t bits;      /* Bits je Kanal (8/16/32) bzw. 0 = gepackt */
    uint8_t type;      /* WP_* */
    uint8_t srgb, bgra, depth, stencil;
    uint8_t cls;       /* Shader-Klasse: 0 f32, 1 i32, 2 u32 */
    uint8_t spare;
    unsigned flags;    /* WPF_* */
};
int wp_nfmt(void);
const struct wp_fmt* wp_fmt(int id);
int wp_fmt_find(const char* name);
/* Formatnummern, die der Rasterizer direkt braucht */
extern int wpf_depth16, wpf_depth24, wpf_depth24s8, wpf_depth32, wpf_depth32s8, wpf_stencil8;

struct wg_tex {
    uint8_t* data;                 /* gesamter Texturspeicher */
    int fmt, dim;                  /* Format, Dimension 1/2/3 */
    int w, h, d;                   /* Level 0: Breite, Hoehe, Tiefe (3D) bzw. Schichten (1D/2D) */
    int levels, samples;
    int base_level, nlevels, base_layer, nlayers;
    int vdim;                      /* Ansicht: 1 = 1d, 2 = 2d, 3 = 2d-array, 4 = cube, 5 = cube-array, 6 = 3d */
    int aspect;                    /* 0 = alles, 1 = nur Tiefe, 2 = nur Schablone */
    /* abgeleitet (wp_tex_prep) */
    size_t lv0[WP_MAXLV + 1], lv1[WP_MAXLV + 1], total;
    int bpt0, bpt1;
};
struct wg_samp {
    uint8_t addr[3];               /* 0 clamp-to-edge, 1 repeat, 2 mirror-repeat */
    uint8_t mag, min, mip;         /* 0 nearest, 1 linear */
    uint8_t cmp;                   /* 0 = keiner, 1 never, 2 less, 3 equal, 4 less-equal, 5 greater, 6 not-equal, 7 greater-equal, 8 always */
    float lmin, lmax; int aniso;
};
/* berechnet Abmessungen/Offsets; liefert Gesamtgroesse in Byte (0 bei ungueltig/zu gross) */
size_t wp_tex_prep(struct wg_tex* t);
int wp_lvw(const struct wg_tex* t, int l); int wp_lvh(const struct wg_tex* t, int l); int wp_lvd(const struct wg_tex* t, int l);   /* Abmessungen des Levels l (Tiefe/Schichten) */
/* Texel lesen: out[0..3] = Rohbits (f32 bei Klasse 0/Tiefe, i32/u32 sonst). z = Schicht (2D/1D) bzw. Tiefenscheibe (3D) der Textur. */
void wp_fetch(const struct wg_tex* t, int level, int z, int x, int y, int sample, uint32_t out[4]);
void wp_put(const struct wg_tex* t, int level, int z, int x, int y, int sample, const uint32_t in[4]);
/* Abtastung wie textureSample*: mode 0 = implizit (ddx/ddy), 1 = Level, 2 = Gradient, 3 = Bias (dann ddx/ddy implizit). c = Koordinate (1-3 Werte; Cube: Richtung),
 * layer = Array-Index, off = Texel-Versatz (3 Werte oder NULL), dref = Vergleichswert (nur mit cmp). out wie wp_fetch (f32). */
void wp_sample(const struct wg_tex* t, const struct wg_samp* s, const float* c, int layer, int mode, float lod, const float* ddx, const float* ddy, const int* off, float dref, uint32_t out[4]);
/* textureGather: comp = 0..3 (Farbe) bzw. -1 bei Tiefe; mit s->cmp != 0 Vergleich gegen dref */
void wp_gather(const struct wg_tex* t, const struct wg_samp* s, const float* c, int layer, int comp, const int* off, float dref, uint32_t out[4]);

/* Kopien/Fuellen (op-Familie 4x der Bruecke): Rechteckbereich einer Textur <-> Puffer mit Zeilenabstand.
 * Gemeinsame Beschreibung: level, ox,oy,oz (Ursprung; oz = Schicht/Scheibe), w,h,d (Ausdehnung), aspect (0 alles, 1 Tiefe, 2 Schablone) */
int wp_buf_to_tex(const struct wg_tex* t, int level, int ox, int oy, int oz, int w, int h, int d, int aspect, const uint8_t* src, size_t srclen, size_t off, size_t bpr, size_t rpi);
int wp_tex_to_buf(const struct wg_tex* t, int level, int ox, int oy, int oz, int w, int h, int d, int aspect, uint8_t* dst, size_t dstlen, size_t off, size_t bpr, size_t rpi);
int wp_tex_to_tex(const struct wg_tex* s, int slv, int sx, int sy, int sz, const struct wg_tex* dst, int dlv, int dx, int dy, int dz, int w, int h, int d, int aspect);
/* RGBA8 (nicht vormultipliziert, 4 Byte/Pixel, Zeilen dicht) in beliebiges Farbformat schreiben (copyExternalImageToTexture); flipy, premul */
int wp_rgba8_to_tex(const struct wg_tex* t, int level, int ox, int oy, int oz, int w, int h, const uint8_t* rgba, int flipy, int premul);
/* Auffuellen: Farbe (f32/i32/u32 je Klasse als Rohbits) bzw. Tiefe/Schablone ueber die ganze Ansicht (Level, Schichten) */
void wp_clear_view(const struct wg_tex* t, const uint32_t color[4], float depth, uint32_t stencil, int do_color, int do_depth, int do_stencil);
/* 4x MSAA aufloesen: src (multisampled, Level 0, Schicht sl) -> dst (Level dl, Schicht dz) */
void wp_resolve(const struct wg_tex* src, int sl, const struct wg_tex* dst, int dl, int dz);

/* ---- Render-Pipeline (Rasterizer) ---- */
struct wp_pipe;
#endif
