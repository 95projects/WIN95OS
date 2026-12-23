/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
/* w95crt.dll, Direct3D 11 / DXGI: gemeinsame Typen (d3d11.c = Objekte und Aufrufe, d3d11r.c = Formate, Abtastung, Rasterisierung,
 * d3d11s.c = DXBC-Shader-Maschine). Alles von Grund auf. */
#ifndef D3D11I_H
#define D3D11I_H
#define CINTERFACE
#define COBJMACROS
#include <windows.h>
#include <d3d11.h>
#include <dxgi1_2.h>
#include <stdint.h>
#include <string.h>
#include <stdlib.h>

enum { K_BUF = 1, K_TEX, K_SRV, K_RTV, K_DSV, K_UAV, K_LAYOUT, K_VS, K_PS, K_GS, K_CS, K_BLEND, K_DSS, K_RAST, K_SAMP, K_QUERY, K_CLASSLINK };
struct dev11; struct ctx;
struct obj { void** vt; LONG ref; struct dev11* d; int kind; };

struct sub { uint8_t* data; int w, h, dep, pitch, slice; uint32_t* dec; };
struct res {
    struct obj o; UINT bind, usage, cpu, misc, stride; int dim; /* 1 Puffer, 2 Textur2D, 3 Textur3D */
    int w, h, dep, mips, arr, fmt, cube, is1d; size_t bytes; uint8_t* mem; struct sub* subs; int nsub; int mapped;
};
struct view { struct obj o; struct res* r; int fmt, vdim, mip0, nmip, slice0, nslice, cube, first, num, flags; };
struct shader { struct obj o; void* prog; };
struct layout { struct obj o; int n; D3D11_INPUT_ELEMENT_DESC el[32]; char names[32][32]; struct shader* vsig; };
struct state_blend { struct obj o; D3D11_BLEND_DESC d; };
struct state_ds { struct obj o; D3D11_DEPTH_STENCIL_DESC d; };
struct state_rast { struct obj o; D3D11_RASTERIZER_DESC d; };
struct state_samp { struct obj o; D3D11_SAMPLER_DESC d; };
struct query { struct obj o; D3D11_QUERY_DESC d; UINT64 val; };

struct cbind { struct res* b; UINT first, num; };
struct ctx {
    struct obj o; struct dev11* dv;
    struct res* vb[16]; UINT vstride[16], voff[16]; struct res* ib; int ibfmt; UINT iboff; struct layout* il; int topo;
    struct shader* sh[3]; /* VS 0, PS 1, GS 2 */
    struct cbind cb[3][14]; struct view* srv[3][128]; struct state_samp* smp[3][16];
    struct view* rtv[8]; struct view* dsv; struct state_blend* bs; float bfactor[4]; UINT smask; struct state_ds* dss; UINT sref; struct state_rast* rs;
    D3D11_VIEWPORT vp[16]; int nvp; D3D11_RECT sc[16]; int nsc;
};
struct dev11 {
    struct obj o; struct ctx ctx; UINT flags; int level; void** dxgidev_vt; struct obj dxgi; struct obj* adapter; struct obj* factory;
};

/* Formate / Abtastung / Zeichnen (d3d11r.c) */
int fmt_bits(int fmt);               /* Bits je Element (Bloecke: je Block) */
int fmt_compressed(int fmt);
int fmt_blockbytes(int fmt);
int fmt_bpp_pitch(int fmt, int w);   /* Zeilenabstand in Bytes (bei Bloecken je Blockzeile) */
void fmt_read(int fmt, const uint8_t* p, uint32_t out[4]);
void fmt_write(int fmt, const uint32_t in[4], uint8_t* p);
int fmt_is_depth(int fmt);
struct res* res_new(struct dev11* d, int dim, int w, int h, int dep, int mips, int arr, int fmt, UINT bind, int cube);
void res_free(struct res* r);
void ctx_draw(struct ctx* c, int indexed, UINT count, UINT start, INT base, UINT ninst, UINT firstinst);
void ctx_clear_rtv(struct view* v, const float col[4]);
void ctx_clear_dsv(struct view* v, UINT flags, float z, UINT8 st);
void ctx_genmips(struct view* v);
void ctx_copy(struct res* dst, UINT dsub, UINT dx, UINT dy, UINT dz, struct res* src, UINT ssub, const D3D11_BOX* box);
/* mode: 0 impliziter LOD (0), 1 expliziter LOD, 2 Bias, 3 Gradienten; gather: 0 oder Komponente+1 */
int dx_sample(struct ctx* c, int stage, int tex, int smp, const float coord[4], int mode, float lodv, const float* ddx, const float* ddy, int cmp, float cmpref, const int8_t* off, uint32_t out[4], int gather);
int dx_load(struct ctx* c, int stage, int tex, const int* coord, const int8_t* off, uint32_t out[4]);
int dx_texinfo(struct ctx* c, int stage, int tex, int mip, uint32_t out[4]);   /* b,h,tiefe/anzahl,mips; Puffer: Elemente in out[0] */
uint32_t* dx_bufptr(struct ctx* c, int stage, int tex, size_t* bytes, UINT* stride);
void present_res(struct res* r, HWND hw);

/* DXBC (d3d11s.c) */
struct sigel { char name[32]; uint32_t idx, sv, ctype, reg, mask, rw; };
struct dxprog {
    int type, major, minor, nin, nout, ntemps, ninst, depth_out, uses_discard, nicb; struct sigel in[32], out[32]; uint8_t interp[32]; struct dinst* ins; uint32_t* icb;
    uint32_t (*tmp)[4]; uint32_t (*xtmp[8])[4]; int xn[8]; int nxt; int cbsize[14];
};
struct dxio { uint32_t in[32][4], out[32][4]; uint32_t depth; int kill; };
struct dxprog* dx_parse(const void* code, size_t n);
void dx_free(struct dxprog* p);
void dx_run(struct dxprog* p, struct ctx* c, int stage, struct dxio* io);
extern int g_d3d11_ok;
#endif
