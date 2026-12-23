/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
/* w95crt.dll, Direct3D 11: Zeichnen (Eckpunkte holen, Schattieren, Beschneiden, Rastern, Ausgabe-Zusammenfuehrung), Loeschen, Kopieren, Praesentieren. */
#include "d3d11i.h"
extern void ds_read(int f, const uint8_t* p, float* z, uint32_t* s);
extern void ds_write(int f, uint8_t* p, float z, uint32_t s, int wz, int ws);
#define NV 32
static union { float f; uint32_t u; } cv_;
static float U2F(uint32_t u) { cv_.u = u; return cv_.f; }
static uint32_t F2U(float f) { cv_.f = f; return cv_.u; }
static float f_floor(float x) { if (x > 2e9f || x < -2e9f) return x; int i = (int)x; return (float)(i - (x < (float)i)); }
static int is_int_fmt(int f) { switch (f) { case 3: case 4: case 7: case 8: case 12: case 14: case 17: case 18: case 25: case 30: case 32: case 36: case 38: case 42: case 43: case 50: case 52: case 57: case 59: case 62: case 64: return 1; } return 0; }
static int icmp(const char* a, const char* b) { for (;; a++, b++) { char x = *a, y = *b; if (x >= 'a' && x <= 'z') x -= 32; if (y >= 'a' && y <= 'z') y -= 32; if (x != y) return x - y; if (!x) return 0; } }

struct vtx { float p[4]; float a[NV][4]; };
struct tgt { uint8_t* base; int pitch, slice, fmt, w, h; };
struct ds {
    struct ctx* c; struct dxprog *vs, *ps; int nps; int src_of[NV], special[NV]; struct tgt rt[8]; int nrt; int treg[8]; struct tgt zb; int has_z;
    float vx, vy, vw, vh, zmin, zmax; int bx0, by0, bx1, by1; int cull, frontccw, dclip; float zbias, zslope, zclamp;
    D3D11_DEPTH_STENCIL_DESC dsd; int dsd_set; D3D11_BLEND_DESC bld; int indep;
    uint32_t primid; uint32_t sref; float bf[4]; struct vtx* cache; int64_t* ckey; int instance;
};
static void tgt_of(struct view* v, struct tgt* t) {
    struct res* r = v->r; int fmt = v->fmt ? v->fmt : r->fmt; int a = v->slice0, m = v->mip0; if (m >= r->mips) m = r->mips - 1; struct sub* s = &r->subs[a * r->mips + m];
    t->base = s->data; t->pitch = s->pitch; t->slice = s->slice; t->fmt = fmt; t->w = s->w; t->h = s->h; if (r->dim == 3) { t->base += (size_t)v->slice0 * 0; }
}
static int cmpf(int f, float a, float b) { switch (f) { case 1: return 0; case 2: return a < b; case 3: return a == b; case 4: return a <= b; case 5: return a > b; case 6: return a != b; case 7: return a >= b; default: return 1; } }
static int cmpu(int f, uint32_t a, uint32_t b) { switch (f) { case 1: return 0; case 2: return a < b; case 3: return a == b; case 4: return a <= b; case 5: return a > b; case 6: return a != b; case 7: return a >= b; default: return 1; } }
static uint32_t stop(int op, uint32_t s, uint32_t ref) { switch (op) { case 2: return 0; case 3: return ref; case 4: return s < 255 ? s + 1 : 255; case 5: return s > 0 ? s - 1 : 0; case 6: return ~s & 255; case 7: return (s + 1) & 255; case 8: return (s - 1) & 255; default: return s; } }

/* ───── Eckpunkte ───── */
static void run_vs(struct ds* d, uint32_t index, int inst, int base, struct vtx* out) {
    struct ctx* c = d->c; struct dxio io; memset(&io, 0, sizeof io); struct layout* L = c->il;
    for (int e = 0; e < d->vs->nin; e++) { struct sigel* se = &d->vs->in[e]; uint32_t* dst = io.in[se->reg & 31]; dst[0] = dst[1] = dst[2] = 0; dst[3] = F2U(1.f);
        if (se->sv == 6) { dst[0] = index; continue; } if (se->sv == 8) { dst[0] = (uint32_t)inst; continue; }
        if (!L) continue; for (int k = 0; k < L->n; k++) { const D3D11_INPUT_ELEMENT_DESC* el = &L->el[k]; if (el->SemanticIndex != se->idx || icmp(el->SemanticName, se->name)) continue;
            struct res* b = c->vb[el->InputSlot & 15]; if (!b) break; uint32_t stride = c->vstride[el->InputSlot & 15]; int64_t ei;
            if (el->InputSlotClass == D3D11_INPUT_PER_VERTEX_DATA) ei = (int64_t)index + base; else ei = el->InstanceDataStepRate ? (int64_t)(inst / (int)el->InstanceDataStepRate) : 0;
            int64_t off = (int64_t)c->voff[el->InputSlot & 15] + ei * stride + el->AlignedByteOffset; int es = fmt_bits(el->Format) / 8; if (off < 0 || (size_t)off + (size_t)es > b->bytes) break; fmt_read(el->Format, b->mem + off, dst); break; } }
    dx_run(d->vs, c, 0, &io);
    out->p[0] = out->p[1] = out->p[2] = 0; out->p[3] = 1; for (int e = 0; e < d->vs->nout; e++) if (d->vs->out[e].sv == 1) { for (int k = 0; k < 4; k++) out->p[k] = U2F(io.out[d->vs->out[e].reg & 31][k]); }
    for (int j = 0; j < d->nps; j++) { if (d->src_of[j] >= 0) { const uint32_t* s = io.out[d->vs->out[d->src_of[j]].reg & 31]; for (int k = 0; k < 4; k++) out->a[j][k] = U2F(s[k]); memcpy(out->a[j], s, 16); } else out->a[j][0] = out->a[j][1] = out->a[j][2] = out->a[j][3] = 0; }
}
static struct vtx* getv(struct ds* d, uint32_t index, int inst, int base) {
    int64_t key = ((int64_t)inst << 32) | index; int slot = (int)((index * 2654435761u + (uint32_t)inst) & 1023); if (d->ckey[slot] != key) { run_vs(d, index, inst, base, &d->cache[slot]); d->ckey[slot] = key; } return &d->cache[slot];
}

/* ───── Ausgabe ───── */
static float bfac(int f, int alpha, const float* s, const float* ds, const float* bf) {
    if (alpha) { switch (f) { case 3: f = 5; break; case 4: f = 6; break; case 9: f = 7; break; case 10: f = 8; break; case 17: f = 19; break; case 18: f = 20; break; } }
    switch (f) { case 1: return 0; case 2: return 1; case 3: return s[0]; case 4: return 1 - s[0]; case 5: return s[3]; case 6: return 1 - s[3]; case 7: return ds[3]; case 8: return 1 - ds[3]; case 9: return ds[0]; case 10: return 1 - ds[0]; case 11: return 1; case 14: return bf[0]; case 15: return 1 - bf[0]; default: return 1; }
}
static void blend_px(struct ds* d, int i, const uint32_t src[4], uint8_t* p, int fmt) {
    const D3D11_RENDER_TARGET_BLEND_DESC* b = &d->bld.RenderTarget[d->indep ? i : 0]; uint32_t cur[4]; fmt_read(fmt, p, cur); uint32_t res[4]; memcpy(res, cur, 16);
    if (is_int_fmt(fmt)) { for (int k = 0; k < 4; k++) if (b->RenderTargetWriteMask & (1 << k)) res[k] = src[k]; fmt_write(fmt, res, p); return; }
    float s[4], dd[4], o[4]; for (int k = 0; k < 4; k++) { s[k] = U2F(src[k]); dd[k] = U2F(cur[k]); o[k] = s[k]; }
    if (b->BlendEnable) { float bf[4] = { d->bf[0], d->bf[1], d->bf[2], d->bf[3] };
        for (int k = 0; k < 3; k++) { float sf, df; { float bc[4] = { d->bf[k], d->bf[k], d->bf[k], d->bf[k] }; (void)bc; }
            int sfi = (int)b->SrcBlend, dfi = (int)b->DestBlend; sf = (sfi == 3 || sfi == 4 || sfi == 9 || sfi == 10) ? 0 : 0; df = 0; (void)sf; (void)df;
            float fs, fd; { float t[4]; for (int q = 0; q < 4; q++) t[q] = s[q]; float tdd[4]; for (int q = 0; q < 4; q++) tdd[q] = dd[q]; float bfk[4] = { d->bf[k], 0, 0, 0 };
                int f1 = sfi, f2 = dfi; float sc = s[k], dc = dd[k];
                switch (f1) { case 1: fs = 0; break; case 2: fs = 1; break; case 3: fs = sc; break; case 4: fs = 1 - sc; break; case 5: fs = s[3]; break; case 6: fs = 1 - s[3]; break; case 7: fs = dd[3]; break; case 8: fs = 1 - dd[3]; break; case 9: fs = dc; break; case 10: fs = 1 - dc; break; case 11: { float m = s[3] < 1 - dd[3] ? s[3] : 1 - dd[3]; fs = m; break; } case 14: fs = bfk[0]; break; case 15: fs = 1 - bfk[0]; break; default: fs = 1; }
                switch (f2) { case 1: fd = 0; break; case 2: fd = 1; break; case 3: fd = sc; break; case 4: fd = 1 - sc; break; case 5: fd = s[3]; break; case 6: fd = 1 - s[3]; break; case 7: fd = dd[3]; break; case 8: fd = 1 - dd[3]; break; case 9: fd = dc; break; case 10: fd = 1 - dc; break; case 11: fd = 1; break; case 14: fd = bfk[0]; break; case 15: fd = 1 - bfk[0]; break; default: fd = 1; }
                float a = sc * fs, bq = dc * fd; switch ((int)b->BlendOp) { case 1: o[k] = a + bq; break; case 2: o[k] = a - bq; break; case 3: o[k] = bq - a; break; case 4: o[k] = sc < dc ? sc : dc; break; case 5: o[k] = sc > dc ? sc : dc; break; default: o[k] = a + bq; } } }
        { float fs = bfac((int)b->SrcBlendAlpha, 1, s, dd, bf), fd = bfac((int)b->DestBlendAlpha, 1, s, dd, bf); float a = s[3] * fs, bq = dd[3] * fd; switch ((int)b->BlendOpAlpha) { case 1: o[3] = a + bq; break; case 2: o[3] = a - bq; break; case 3: o[3] = bq - a; break; case 4: o[3] = s[3] < dd[3] ? s[3] : dd[3]; break; case 5: o[3] = s[3] > dd[3] ? s[3] : dd[3]; break; default: o[3] = a + bq; } } }
    for (int k = 0; k < 4; k++) if (b->RenderTargetWriteMask & (1 << k)) res[k] = F2U(o[k]); fmt_write(fmt, res, p);
}
static void pixel(struct ds* d, int x, int y, float z, const float* bw /*persp b0..b2*/, const float* aw /*affine*/, const struct vtx* v0, const struct vtx* v1, const struct vtx* v2, int front, float invw) {
    struct ctx* c = d->c; uint32_t zst = 0; float zold = 1; uint8_t* zp = 0; int doz = 0, dost = 0;
    if (d->has_z) { zp = d->zb.base + (size_t)y * d->zb.pitch + (size_t)x * (fmt_bits(d->zb.fmt) / 8); ds_read(d->zb.fmt, zp, &zold, &zst); doz = d->dsd.DepthEnable; dost = d->dsd.StencilEnable; }
    const D3D11_DEPTH_STENCILOP_DESC* so = front ? &d->dsd.FrontFace : &d->dsd.BackFace; int zpass = 1, spass = 1;
    if (z < 0) z = 0; if (z > 1) z = 1;
    if (d->ps && !d->ps->depth_out) { if (doz) zpass = cmpf((int)d->dsd.DepthFunc, z, zold); if (dost) { spass = cmpu((int)so->StencilFunc, d->sref & d->dsd.StencilReadMask, zst & d->dsd.StencilReadMask); }
        if (!spass || !zpass) { if (dost) { uint32_t ns = stop(!spass ? (int)so->StencilFailOp : (int)so->StencilDepthFailOp, zst, d->sref); ds_write(d->zb.fmt, zp, 0, (zst & ~d->dsd.StencilWriteMask) | (ns & d->dsd.StencilWriteMask), 0, 1); } return; } }
    struct dxio io; uint32_t col[8][4]; int ncol = 0; memset(&io, 0, sizeof io);
    if (d->ps) {
        for (int j = 0; j < d->nps; j++) { uint32_t* dst = io.in[d->ps->in[j].reg & 31]; int sp = d->special[j];
            if (sp == 1) { dst[0] = F2U((float)x + .5f); dst[1] = F2U((float)y + .5f); dst[2] = F2U(z); dst[3] = F2U(invw); }
            else if (sp == 2) dst[0] = front ? 0xFFFFFFFFu : 0; else if (sp == 3) dst[0] = d->primid; else if (sp) {}
            else { int im = d->ps->interp[d->ps->in[j].reg & 31]; for (int k = 0; k < 4; k++) { float v; if (im == 1) v = v0->a[j][k]; else if (im == 4 || im == 5) v = aw[0] * v0->a[j][k] + aw[1] * v1->a[j][k] + aw[2] * v2->a[j][k]; else v = bw[0] * v0->a[j][k] + bw[1] * v1->a[j][k] + bw[2] * v2->a[j][k]; dst[k] = F2U(v); } if (im == 1) memcpy(dst, v0->a[j], 16); } }
        dx_run(d->ps, c, 1, &io); if (io.kill) { return; }
        if (d->ps->depth_out) { z = U2F(io.depth); if (z < 0) z = 0; if (z > 1) z = 1; if (doz) zpass = cmpf((int)d->dsd.DepthFunc, z, zold); if (dost) spass = cmpu((int)so->StencilFunc, d->sref & d->dsd.StencilReadMask, zst & d->dsd.StencilReadMask);
            if (!spass || !zpass) { if (dost) { uint32_t ns = stop(!spass ? (int)so->StencilFailOp : (int)so->StencilDepthFailOp, zst, d->sref); ds_write(d->zb.fmt, zp, 0, (zst & ~d->dsd.StencilWriteMask) | (ns & d->dsd.StencilWriteMask), 0, 1); } return; } }
        for (int i = 0; i < d->nrt; i++) { int r = d->treg[i]; if (r < 0) { memset(col[i], 0, 16); continue; } memcpy(col[i], io.out[r & 31], 16); } ncol = d->nrt;
    }
    if (d->has_z) { int wz = doz && d->dsd.DepthWriteMask == D3D11_DEPTH_WRITE_MASK_ALL; uint32_t ns = zst; if (dost) ns = (zst & ~d->dsd.StencilWriteMask) | (stop((int)so->StencilPassOp, zst, d->sref) & d->dsd.StencilWriteMask); if (wz || dost) ds_write(d->zb.fmt, zp, z, ns, wz, dost); }
    for (int i = 0; i < ncol; i++) { if (!d->rt[i].base) continue; blend_px(d, i, col[i], d->rt[i].base + (size_t)y * d->rt[i].pitch + (size_t)x * (fmt_bits(d->rt[i].fmt) / 8), d->rt[i].fmt); }
}

/* ───── Dreiecke ───── */
struct sv { float x, y, z, iw; };
static void raster_tri(struct ds* d, const struct vtx* a, const struct vtx* b, const struct vtx* c0, const struct vtx* fv) {
    struct sv p[3]; const struct vtx* V[3] = { a, b, c0 };
    for (int i = 0; i < 3; i++) { float iw = 1.f / V[i]->p[3]; p[i].iw = iw; p[i].x = d->vx + (V[i]->p[0] * iw * .5f + .5f) * d->vw; p[i].y = d->vy + (.5f - V[i]->p[1] * iw * .5f) * d->vh; p[i].z = d->zmin + V[i]->p[2] * iw * (d->zmax - d->zmin); }
    float area = (p[1].x - p[0].x) * (p[2].y - p[0].y) - (p[2].x - p[0].x) * (p[1].y - p[0].y); if (area == 0) return;
    int front = (area > 0) != (d->frontccw != 0); if (d->cull == D3D11_CULL_BACK && !front) { return; } if (d->cull == D3D11_CULL_FRONT && front) { return; }
    float minx = p[0].x, maxx = p[0].x, miny = p[0].y, maxy = p[0].y; for (int i = 1; i < 3; i++) { if (p[i].x < minx) minx = p[i].x; if (p[i].x > maxx) maxx = p[i].x; if (p[i].y < miny) miny = p[i].y; if (p[i].y > maxy) maxy = p[i].y; }
    int x0 = (int)f_floor(minx - .5f), x1 = (int)f_floor(maxx + .5f) + 1, y0 = (int)f_floor(miny - .5f), y1 = (int)f_floor(maxy + .5f) + 1; if (x0 < d->bx0) x0 = d->bx0; if (y0 < d->by0) y0 = d->by0; if (x1 > d->bx1) x1 = d->bx1; if (y1 > d->by1) y1 = d->by1; if (x0 >= x1 || y0 >= y1) { return; }
    float ia = 1.f / area; float zdx = ((p[1].z - p[0].z) * (p[2].y - p[0].y) - (p[2].z - p[0].z) * (p[1].y - p[0].y)) * ia, zdy = ((p[2].z - p[0].z) * (p[1].x - p[0].x) - (p[1].z - p[0].z) * (p[2].x - p[0].x)) * ia;
    float bias = d->zbias + d->zslope * ((zdx < 0 ? -zdx : zdx) > (zdy < 0 ? -zdy : zdy) ? (zdx < 0 ? -zdx : zdx) : (zdy < 0 ? -zdy : zdy)); if (d->zclamp > 0 && bias > d->zclamp) bias = d->zclamp; if (d->zclamp > 0 && bias < -d->zclamp) bias = -d->zclamp;
    for (int y = y0; y < y1; y++) for (int x = x0; x < x1; x++) {
        float px = (float)x + .5f, py = (float)y + .5f;
        float e0 = ((p[2].x - p[1].x) * (py - p[1].y) - (p[2].y - p[1].y) * (px - p[1].x)), e1 = ((p[0].x - p[2].x) * (py - p[2].y) - (p[0].y - p[2].y) * (px - p[2].x)), e2 = ((p[1].x - p[0].x) * (py - p[0].y) - (p[1].y - p[0].y) * (px - p[0].x));
        float s = area > 0 ? 1.f : -1.f; e0 *= s; e1 *= s; e2 *= s; if (e0 < 0 || e1 < 0 || e2 < 0) continue;
        if (e0 == 0 || e1 == 0 || e2 == 0) { /* Oben-links-Regel */ int ok = 1; float ex[3][2] = { { p[2].x - p[1].x, p[2].y - p[1].y }, { p[0].x - p[2].x, p[0].y - p[2].y }, { p[1].x - p[0].x, p[1].y - p[0].y } }; float ev[3] = { e0, e1, e2 };
            for (int k = 0; k < 3; k++) if (ev[k] == 0) { float dx = ex[k][0] * s, dy = ex[k][1] * s; int tl = (dy == 0 && dx < 0) || dy > 0; if (!tl) ok = 0; } if (!ok) continue; }
        float aw[3] = { e0 / (area > 0 ? area : -area), e1 / (area > 0 ? area : -area), e2 / (area > 0 ? area : -area) }; float z = aw[0] * p[0].z + aw[1] * p[1].z + aw[2] * p[2].z + bias; float iw = aw[0] * p[0].iw + aw[1] * p[1].iw + aw[2] * p[2].iw;
        float bw[3] = { aw[0] * p[0].iw, aw[1] * p[1].iw, aw[2] * p[2].iw }; float sw = bw[0] + bw[1] + bw[2]; if (sw <= 0) continue; bw[0] /= sw; bw[1] /= sw; bw[2] /= sw;
        pixel(d, x, y, z, bw, aw, V[0], V[1], V[2], front, iw);
        (void)fv; }
}
static void lerpv(const struct vtx* a, const struct vtx* b, float t, int n, struct vtx* o) { for (int k = 0; k < 4; k++) o->p[k] = a->p[k] + (b->p[k] - a->p[k]) * t; for (int j = 0; j < n; j++) for (int k = 0; k < 4; k++) o->a[j][k] = a->a[j][k] + (b->a[j][k] - a->a[j][k]) * t; }
static float planed(const struct vtx* v, int pl) { switch (pl) { case 0: return v->p[3] - 1e-5f; case 1: return v->p[2]; default: return v->p[3] - v->p[2]; } }
static void draw_tri(struct ds* d, const struct vtx* t0, const struct vtx* t1, const struct vtx* t2) {
    const struct vtx* T[3] = { t0, t1, t2 };
    { int o[4] = { 0, 0, 0, 0 }; for (int i = 0; i < 3; i++) { if (T[i]->p[0] < -T[i]->p[3]) o[0]++; if (T[i]->p[0] > T[i]->p[3]) o[1]++; if (T[i]->p[1] < -T[i]->p[3]) o[2]++; if (T[i]->p[1] > T[i]->p[3]) o[3]++; } if (o[0] == 3 || o[1] == 3 || o[2] == 3 || o[3] == 3) return; }
    int need = 0; for (int i = 0; i < 3; i++) { if (T[i]->p[3] <= 1e-5f || T[i]->p[2] < 0) need = 1; if (d->dclip && T[i]->p[2] > T[i]->p[3]) need = 1; }
    if (!need) { raster_tri(d, t0, t1, t2, t0); return; }
    struct vtx* buf = malloc(sizeof(struct vtx) * 16); if (!buf) return; struct vtx* in = buf; struct vtx* out = buf + 8; int n = 3; in[0] = *t0; in[1] = *t1; in[2] = *t2;
    for (int pl = 0; pl < 3; pl++) { if (pl == 2 && !d->dclip) continue; int m = 0; for (int i = 0; i < n; i++) { const struct vtx* A = &in[i]; const struct vtx* B = &in[(i + 1) % n]; float da = planed(A, pl), db = planed(B, pl); int ia = da >= 0, ib = db >= 0;
            if (ia) out[m++] = *A; if (ia != ib && m < 8) { float t = da / (da - db); lerpv(A, B, t, d->nps, &out[m++]); } if (m >= 7) break; }
        struct vtx* tmp = in; in = out; out = tmp; n = m; if (n < 3) { free(buf); return; } }
    for (int i = 1; i + 1 < n; i++) raster_tri(d, &in[0], &in[i], &in[i + 1], t0); free(buf);
}
static void draw_line(struct ds* d, const struct vtx* a, const struct vtx* b) {
    struct vtx A = *a, B = *b; if (A.p[3] <= 1e-5f && B.p[3] <= 1e-5f) return;
    if (A.p[2] < 0 || B.p[2] < 0 || A.p[3] <= 1e-5f || B.p[3] <= 1e-5f) { float da = A.p[2], db = B.p[2]; if (da < 0 && db < 0) return; if (da < 0) { float t = da / (da - db); struct vtx m; lerpv(&A, &B, t, d->nps, &m); A = m; } else if (db < 0) { float t = da / (da - db); struct vtx m; lerpv(&A, &B, t, d->nps, &m); B = m; } }
    float ax = d->vx + (A.p[0] / A.p[3] * .5f + .5f) * d->vw, ay = d->vy + (.5f - A.p[1] / A.p[3] * .5f) * d->vh, bx = d->vx + (B.p[0] / B.p[3] * .5f + .5f) * d->vw, by = d->vy + (.5f - B.p[1] / B.p[3] * .5f) * d->vh;
    float az = d->zmin + A.p[2] / A.p[3] * (d->zmax - d->zmin), bz = d->zmin + B.p[2] / B.p[3] * (d->zmax - d->zmin); float dx = bx - ax, dy = by - ay; int n = (int)((dx < 0 ? -dx : dx) > (dy < 0 ? -dy : dy) ? (dx < 0 ? -dx : dx) : (dy < 0 ? -dy : dy)) + 1; if (n > 8192) n = 8192;
    for (int i = 0; i <= n; i++) { float t = (float)i / (float)n; int x = (int)f_floor(ax + dx * t), y = (int)f_floor(ay + dy * t); if (x < d->bx0 || y < d->by0 || x >= d->bx1 || y >= d->by1) continue; float bw[3] = { 1 - t, t, 0 }; float aw[3] = { 1 - t, t, 0 }; pixel(d, x, y, az + (bz - az) * t, bw, aw, &A, &B, &B, 1, 1.f); }
}
static void draw_pt(struct ds* d, const struct vtx* a) {
    if (a->p[3] <= 1e-5f || a->p[2] < 0) return; int x = (int)f_floor(d->vx + (a->p[0] / a->p[3] * .5f + .5f) * d->vw), y = (int)f_floor(d->vy + (.5f - a->p[1] / a->p[3] * .5f) * d->vh); if (x < d->bx0 || y < d->by0 || x >= d->bx1 || y >= d->by1) return;
    float bw[3] = { 1, 0, 0 }; pixel(d, x, y, d->zmin + a->p[2] / a->p[3] * (d->zmax - d->zmin), bw, bw, a, a, a, 1, 1.f);
}

void ctx_draw(struct ctx* c, int indexed, UINT count, UINT start, INT base, UINT ninst, UINT firstinst) {
    if (!c->sh[0] || !c->sh[0]->prog) return; struct ds* d = calloc(1, sizeof *d); if (!d) return; d->c = c; d->vs = c->sh[0]->prog; d->ps = c->sh[1] ? c->sh[1]->prog : 0;
    /* Ziele */
    for (int i = 0; i < 8; i++) if (c->rtv[i] && c->rtv[i]->r) { tgt_of(c->rtv[i], &d->rt[i]); d->nrt = i + 1; }
    if (c->dsv && c->dsv->r) { tgt_of(c->dsv, &d->zb); d->has_z = 1; }
    int tw = 0, th = 0; if (d->nrt) { for (int i = 0; i < d->nrt; i++) if (d->rt[i].base) { tw = d->rt[i].w; th = d->rt[i].h; break; } } else if (d->has_z) { tw = d->zb.w; th = d->zb.h; }
    if (tw <= 0 || th <= 0) { free(d); return; }
    D3D11_VIEWPORT vp; if (c->nvp > 0) vp = c->vp[0]; else { vp.TopLeftX = 0; vp.TopLeftY = 0; vp.Width = (float)tw; vp.Height = (float)th; vp.MinDepth = 0; vp.MaxDepth = 1; }
    d->vx = vp.TopLeftX; d->vy = vp.TopLeftY; d->vw = vp.Width; d->vh = vp.Height; d->zmin = vp.MinDepth; d->zmax = vp.MaxDepth;
    d->bx0 = (int)f_floor(vp.TopLeftX); d->by0 = (int)f_floor(vp.TopLeftY); d->bx1 = (int)f_floor(vp.TopLeftX + vp.Width + .999f); d->by1 = (int)f_floor(vp.TopLeftY + vp.Height + .999f); if (d->bx0 < 0) d->bx0 = 0; if (d->by0 < 0) d->by0 = 0; if (d->bx1 > tw) d->bx1 = tw; if (d->by1 > th) d->by1 = th;
    D3D11_RASTERIZER_DESC rd; if (c->rs) rd = c->rs->d; else { memset(&rd, 0, sizeof rd); rd.FillMode = D3D11_FILL_SOLID; rd.CullMode = D3D11_CULL_BACK; rd.DepthClipEnable = TRUE; }
    d->cull = (int)rd.CullMode; d->frontccw = rd.FrontCounterClockwise; d->dclip = rd.DepthClipEnable; d->zbias = (float)rd.DepthBias / 16777216.f; d->zslope = rd.SlopeScaledDepthBias; d->zclamp = rd.DepthBiasClamp;
    if (rd.ScissorEnable && c->nsc > 0) { if (c->sc[0].left > d->bx0) d->bx0 = c->sc[0].left; if (c->sc[0].top > d->by0) d->by0 = c->sc[0].top; if (c->sc[0].right < d->bx1) d->bx1 = c->sc[0].right; if (c->sc[0].bottom < d->by1) d->by1 = c->sc[0].bottom; }
    if (c->dss) d->dsd = c->dss->d; else { memset(&d->dsd, 0, sizeof d->dsd); d->dsd.DepthEnable = TRUE; d->dsd.DepthWriteMask = D3D11_DEPTH_WRITE_MASK_ALL; d->dsd.DepthFunc = D3D11_COMPARISON_LESS; d->dsd.StencilReadMask = 255; d->dsd.StencilWriteMask = 255; d->dsd.FrontFace.StencilFunc = d->dsd.BackFace.StencilFunc = D3D11_COMPARISON_ALWAYS; d->dsd.FrontFace.StencilFailOp = d->dsd.FrontFace.StencilDepthFailOp = d->dsd.FrontFace.StencilPassOp = D3D11_STENCIL_OP_KEEP; d->dsd.BackFace = d->dsd.FrontFace; }
    d->sref = c->sref; if (c->bs) { d->bld = c->bs->d; d->indep = c->bs->d.IndependentBlendEnable; } else { memset(&d->bld, 0, sizeof d->bld); for (int i = 0; i < 8; i++) d->bld.RenderTarget[i].RenderTargetWriteMask = 15; }
    memcpy(d->bf, c->bfactor, 16);
    /* Pixel-Eingaben den Eckpunkt-Ausgaben zuordnen */
    if (d->ps) { d->nps = d->ps->nin; for (int j = 0; j < d->nps; j++) { struct sigel* e = &d->ps->in[j]; d->src_of[j] = -1; d->special[j] = 0;
            if (e->sv == 1) d->special[j] = 1; else if (e->sv == 9) d->special[j] = 2; else if (e->sv == 7) d->special[j] = 3; else if (e->sv) d->special[j] = 4;
            else for (int k = 0; k < d->vs->nout; k++) if (d->vs->out[k].idx == e->idx && !icmp(d->vs->out[k].name, e->name)) { d->src_of[j] = k; break; } }
        for (int i = 0; i < 8; i++) { d->treg[i] = -1; for (int k = 0; k < d->ps->nout; k++) if (!icmp(d->ps->out[k].name, "SV_Target") && (int)d->ps->out[k].idx == i) d->treg[i] = (int)d->ps->out[k].reg; } }
    d->cache = malloc(sizeof(struct vtx) * 1024); d->ckey = malloc(sizeof(int64_t) * 1024); if (!d->cache || !d->ckey) { free(d->cache); free(d->ckey); free(d); return; } for (int i = 0; i < 1024; i++) d->ckey[i] = -1;
    uint32_t* idx32 = 0; if (indexed) { if (!c->ib) { free(d->cache); free(d->ckey); free(d); return; } }
    if (ninst < 1) ninst = 1; int topo = c->topo; (void)idx32;
    for (UINT inst = 0; inst < ninst; inst++) {
        d->instance = (int)(inst + firstinst); for (int i = 0; i < 1024; i++) d->ckey[i] = -1; uint32_t prim = 0; uint32_t win[3]; int nw = 0; int parity = 0;
        for (UINT i = 0; i < count; i++) {
            uint32_t vi; if (indexed) { size_t off = c->iboff + ((size_t)start + i) * (c->ibfmt == 57 ? 2 : 4); size_t es = c->ibfmt == 57 ? 2 : 4; if (off + es > c->ib->bytes) break; vi = c->ibfmt == 57 ? *(const uint16_t*)(c->ib->mem + off) : *(const uint32_t*)(c->ib->mem + off);
                if ((c->ibfmt == 57 && vi == 0xFFFF) || (c->ibfmt != 57 && vi == 0xFFFFFFFFu)) { nw = 0; parity = 0; continue; } } else vi = start + i;
            if (topo == D3D11_PRIMITIVE_TOPOLOGY_POINTLIST) { d->primid = prim++; draw_pt(d, getv(d, vi, d->instance, base)); continue; }
            if (topo == D3D11_PRIMITIVE_TOPOLOGY_LINELIST || topo == D3D11_PRIMITIVE_TOPOLOGY_LINESTRIP) { win[nw++] = vi; if (nw == 2) { struct vtx A = *getv(d, win[0], d->instance, base); struct vtx* B = getv(d, win[1], d->instance, base); d->primid = prim++; draw_line(d, &A, B); if (topo == D3D11_PRIMITIVE_TOPOLOGY_LINELIST) nw = 0; else { win[0] = win[1]; nw = 1; } } continue; }
            if (topo == D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST || topo == D3D11_PRIMITIVE_TOPOLOGY_TRIANGLESTRIP) { win[nw++] = vi;
                if (nw == 3) { struct vtx A = *getv(d, win[0], d->instance, base); struct vtx B = *getv(d, win[1], d->instance, base); struct vtx* C = getv(d, win[2], d->instance, base); d->primid = prim++;
                    if (topo == D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST) { draw_tri(d, &A, &B, C); nw = 0; } else { if (parity) draw_tri(d, &B, &A, C); else draw_tri(d, &A, &B, C); parity ^= 1; win[0] = win[1]; win[1] = win[2]; nw = 2; } } continue; }
            break; } }
    free(d->cache); free(d->ckey); free(d);
}

/* ───── Loeschen, Kopieren, Mip-Ketten ───── */
void ctx_clear_rtv(struct view* v, const float col[4]) {
    struct res* r = v->r; if (!r || r->dim == 1) return; int fmt = v->fmt ? v->fmt : r->fmt; uint32_t t[4]; for (int i = 0; i < 4; i++) t[i] = F2U(col[i]); int ns = v->nslice ? v->nslice : 1; int es = fmt_bits(fmt) / 8; if (es <= 0) return;
    for (int a = 0; a < ns; a++) { struct tgt T; struct view tmp = *v; tmp.slice0 = v->slice0 + a; tgt_of(&tmp, &T); uint8_t one[16]; fmt_write(fmt, t, one);
        for (int y = 0; y < T.h; y++) { uint8_t* p = T.base + (size_t)y * T.pitch; for (int x = 0; x < T.w; x++, p += es) memcpy(p, one, (size_t)es); } }
}
void ctx_clear_dsv(struct view* v, UINT flags, float z, UINT8 st) {
    struct res* r = v->r; if (!r || r->dim == 1) return; int fmt = v->fmt ? v->fmt : r->fmt; int ns = v->nslice ? v->nslice : 1; int es = fmt_bits(fmt) / 8; if (es <= 0) return;
    for (int a = 0; a < ns; a++) { struct tgt T; struct view tmp = *v; tmp.slice0 = v->slice0 + a; tgt_of(&tmp, &T);
        for (int y = 0; y < T.h; y++) { uint8_t* p = T.base + (size_t)y * T.pitch; for (int x = 0; x < T.w; x++, p += es) ds_write(fmt, p, z, st, (flags & 1) != 0, (flags & 2) != 0); } }
}
void ctx_copy(struct res* dst, UINT dsub, UINT dx, UINT dy, UINT dz, struct res* src, UINT ssub, const D3D11_BOX* box) {
    if (!dst || !src) return;
    if (dst->dim == 1 || src->dim == 1) { if (dst->dim != 1 || src->dim != 1) return; size_t so = box ? box->left : 0, n = box ? (size_t)(box->right - box->left) : src->bytes; if (dx + n > dst->bytes || so + n > src->bytes) return; memmove(dst->mem + dx, src->mem + so, n); return; }
    if ((int)dsub >= dst->nsub || (int)ssub >= src->nsub) return; struct sub* D = &dst->subs[dsub]; struct sub* S = &src->subs[ssub]; int comp = fmt_compressed(src->fmt); int bw = comp ? 4 : 1, bs = comp ? fmt_blockbytes(src->fmt) : fmt_bits(src->fmt) / 8; if (bs <= 0) return;
    int l = box ? (int)box->left : 0, t = box ? (int)box->top : 0, f = box ? (int)box->front : 0, rgt = box ? (int)box->right : S->w, bot = box ? (int)box->bottom : S->h, bk = box ? (int)box->back : S->dep;
    for (int z = f; z < bk; z++) for (int y = t; y < bot; y += bw) { int n = (rgt - l + bw - 1) / bw * bs; int dyy = (int)dy + (y - t), dxx = (int)dx + (l - l); int dzz = (int)dz + (z - f); if (dzz >= D->dep || dyy >= D->h) continue;
        size_t so = (size_t)z * S->slice + (size_t)(y / bw) * S->pitch + (size_t)(l / bw) * bs, dof = (size_t)dzz * D->slice + (size_t)(dyy / bw) * D->pitch + (size_t)(dxx / bw) * bs; if ((int)(dxx / bw * bs) + n > D->pitch) n = D->pitch - dxx / bw * bs; if (n <= 0) continue; memmove(D->data + dof, S->data + so, (size_t)n); }
    free(D->dec); D->dec = 0;
}
void ctx_genmips(struct view* v) {
    struct res* r = v->r; if (!r || r->dim == 1 || fmt_compressed(r->fmt)) return; int fmt = v->fmt ? v->fmt : r->fmt; int es = fmt_bits(fmt) / 8; if (es <= 0 || fmt_is_depth(fmt)) return; int ns = r->arr;
    for (int a = 0; a < ns; a++) for (int m = 1; m < r->mips; m++) { struct sub* P = &r->subs[a * r->mips + m - 1]; struct sub* Q = &r->subs[a * r->mips + m];
        for (int z = 0; z < Q->dep; z++) for (int y = 0; y < Q->h; y++) for (int x = 0; x < Q->w; x++) { uint32_t acc[4] = { 0, 0, 0, 0 }; float f[4] = { 0, 0, 0, 0 }; int n = 0;
                for (int k = 0; k < 4; k++) { int sx = x * 2 + (k & 1), sy = y * 2 + (k >> 1); if (sx >= P->w) sx = P->w - 1; if (sy >= P->h) sy = P->h - 1; uint32_t t[4]; fmt_read(fmt, P->data + (size_t)(z * 2 < P->dep ? z * 2 : P->dep - 1) * P->slice + (size_t)sy * P->pitch + (size_t)sx * es, t); if (k == 0) memcpy(acc, t, 16); for (int q = 0; q < 4; q++) { union { uint32_t u; float f; } cc; cc.u = t[q]; f[q] += cc.f; } n++; }
                for (int q = 0; q < 4; q++) { union { uint32_t u; float f; } cc; cc.f = f[q] / (float)n; acc[q] = cc.u; } fmt_write(fmt, acc, Q->data + (size_t)z * Q->slice + (size_t)y * Q->pitch + (size_t)x * es); }
        free(Q->dec); Q->dec = 0; }
}

/* ───── Praesentieren ───── */
void present_res(struct res* r, HWND hw) {
    if (!r || !hw || r->dim != 2) return; struct sub* s = &r->subs[0]; HDC dc = GetDC(hw); if (!dc) return; RECT rc; GetClientRect(hw, &rc); int w = s->w, h = s->h; uint32_t* px = (uint32_t*)s->data; int tmpb = 0; int f = r->fmt;
    if (f != 87 && f != 88 && f != 90 && f != 91 && f != 92 && f != 93) { px = malloc((size_t)w * (size_t)h * 4); if (!px) { ReleaseDC(hw, dc); return; } tmpb = 1; int es = fmt_bits(f) / 8;
        for (int y = 0; y < h; y++) for (int x = 0; x < w; x++) { uint32_t t[4]; fmt_read(f, s->data + (size_t)y * s->pitch + (size_t)x * es, t); float c[3]; for (int k = 0; k < 3; k++) { union { uint32_t u; float f; } cc; cc.u = t[k]; c[k] = cc.f; if (!(c[k] > 0)) c[k] = 0; if (c[k] > 1) c[k] = 1; }
            if (f >= 27 && f <= 32 && f != 29) { px[y * w + x] = s->data[y * s->pitch + x * 4] | 0; px[y * w + x] = ((uint32_t)s->data[y * s->pitch + x * 4] << 16) | ((uint32_t)s->data[y * s->pitch + x * 4 + 1] << 8) | s->data[y * s->pitch + x * 4 + 2]; }
            else if (f == 29) px[y * w + x] = ((uint32_t)s->data[y * s->pitch + x * 4] << 16) | ((uint32_t)s->data[y * s->pitch + x * 4 + 1] << 8) | s->data[y * s->pitch + x * 4 + 2];
            else px[y * w + x] = ((uint32_t)(c[0] * 255.f + .5f) << 16) | ((uint32_t)(c[1] * 255.f + .5f) << 8) | (uint32_t)(c[2] * 255.f + .5f); } }
    BITMAPINFO bi; memset(&bi, 0, sizeof bi); bi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER); bi.bmiHeader.biWidth = w; bi.bmiHeader.biHeight = -h; bi.bmiHeader.biPlanes = 1; bi.bmiHeader.biBitCount = 32; bi.bmiHeader.biCompression = BI_RGB;
    if (rc.right == w && rc.bottom == h) SetDIBitsToDevice(dc, 0, 0, (DWORD)w, (DWORD)h, 0, 0, 0, (UINT)h, px, &bi, DIB_RGB_COLORS); else StretchDIBits(dc, 0, 0, rc.right, rc.bottom, 0, 0, w, h, px, &bi, DIB_RGB_COLORS, SRCCOPY);
    ReleaseDC(hw, dc); if (tmpb) free(px);
}
