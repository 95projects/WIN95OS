/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
/* Host-Test Render-Pipeline (Stufe B): Dreieck, Interpolation, Tiefe, Blend, MSAA, Textur */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <math.h>
#include <stdint.h>
#include "wgsl.h"
static int fails, tests;
#define CHECK(c, ...) do { tests++; if (!(c)) { fails++; printf("FAIL %s:%d: ", __FILE__, __LINE__); printf(__VA_ARGS__); printf("\n"); } } while (0)

static struct wg_mod* comp(const char* src) { char err[256]; int l, c; struct wg_mod* m = wg_compile(src, 0, 0, 0, err, sizeof err, &l, &c); if (!m) printf("compile error %d:%d: %s\n", l, c, err); return m; }
static int vfid(const char* n) { for (int i = 1; i < wp_nvfmt(); i++) { int a, b, c; if (!strcmp(wp_vfmt_name(i, &a, &b, &c), n)) return i; } return 0; }
static struct wg_tex mk(const char* fmt, int w, int h, int samples) {
    struct wg_tex t; memset(&t, 0, sizeof t); t.fmt = wp_fmt_find(fmt); t.dim = 2; t.w = w; t.h = h; t.d = 1; t.levels = 1; t.samples = samples; t.nlevels = 1; t.nlayers = 1; t.vdim = 2;
    size_t n = wp_tex_prep(&t); t.data = (uint8_t*)calloc(1, n + 16); return t;
}
static uint32_t px(struct wg_tex* t, int x, int y, int s) { uint32_t o[4]; wp_fetch(t, 0, 0, x, y, s, o); return o[0]; }
static void rgba(struct wg_tex* t, int x, int y, uint8_t o[4]) { memcpy(o, t->data + ((size_t)y * t->w + x) * 4, 4); }

/* Pipelinebeschreibung */
struct pd { double a[256]; int n, sidx; };
static void P(struct pd* d, double v) { d->a[d->n++] = v; }
static void pipe_basic(struct pd* d, int topo, int nattr, const char* const* fm, const int* off, int stride, const char* tfmt, int blend, const int* bl, int dfmt, int dwrite, int dcmp, int samples) {
    d->n = 0; P(d, topo); P(d, 0); P(d, 0); P(d, 0); P(d, 1); P(d, stride); P(d, 0); P(d, nattr);
    for (int i = 0; i < nattr; i++) { P(d, vfid(fm[i])); P(d, off[i]); P(d, i); }
    P(d, 1); P(d, wp_fmt_find(tfmt)); P(d, 15); P(d, blend);
    for (int i = 0; i < 6; i++) P(d, bl ? bl[i] : (i % 3 == 0 ? 0 : i % 3 == 1 ? 1 : 0));
    P(d, dfmt); P(d, dwrite); P(d, dcmp); d->sidx = d->n;
    for (int i = 0; i < 8; i++) P(d, i % 4 == 0 ? 8 : 0);   /* Schablone: always, keep */
    P(d, 255); P(d, 255); P(d, 0); P(d, 0); P(d, 0); P(d, samples); P(d, 0xFFFFFFFFu);
}
static struct wp_drawcmd base_cmd(int pipe, struct wg_tex* col, struct wg_tex* dep, float* vb, size_t vbn, unsigned count) {
    struct wp_drawcmd c; memset(&c, 0, sizeof c); c.pipe = pipe; c.count = count; c.ninst = 1; c.vb[0] = (const uint8_t*)vb; c.vbsize[0] = vbn;
    if (col) { c.ncolor = 1; c.color[0] = *col; } if (dep) { c.has_depth = 1; c.depth = *dep; }
    struct wg_tex* r = col ? col : dep; c.vp[0] = 0; c.vp[1] = 0; c.vp[2] = (float)r->w; c.vp[3] = (float)r->h; c.vp[4] = 0; c.vp[5] = 1; c.sc[2] = r->w; c.sc[3] = r->h;
    return c;
}
static const char* SH =
    "struct VO { @builtin(position) p : vec4<f32>, @location(0) c : vec4<f32> };\n"
    "@vertex fn vs(@location(0) pos : vec3<f32>, @location(1) col : vec4<f32>) -> VO { var o : VO; o.p = vec4<f32>(pos, 1.0); o.c = col; return o; }\n"
    "@fragment fn fs(@location(0) c : vec4<f32>) -> @location(0) vec4<f32> { return c; }\n";

int main(void) {
    char err[256];
    struct wg_mod *vm = comp(SH), *fm = comp(SH);
    int ve = 0, fe = 0; for (int i = 0; i < wg_nentry(vm); i++) { if (wg_entry(vm, i)->stage == 2) ve = i; if (wg_entry(fm, i)->stage == 3) fe = i; }
    const char* fmts[2] = { "float32x3", "float32x4" }; int offs[2] = { 0, 12 };
    struct pd d; pipe_basic(&d, 3, 2, fmts, offs, 28, "rgba8unorm", 0, 0, 0, 0, 8, 1);
    int pid = wp_pipe_create(vm, ve, fm, fe, d.a, d.n, err, sizeof err); CHECK(pid > 0, "pipe: %s", err);
    if (pid > 0) {
        /* 1. Vollbilddreieck, rot */
        float tri[] = { -1, -1, 0.5f, 1, 0, 0, 1,   3, -1, 0.5f, 1, 0, 0, 1,   -1, 3, 0.5f, 1, 0, 0, 1 };
        struct wg_tex col = mk("rgba8unorm", 8, 8, 1);
        struct wp_drawcmd c = base_cmd(pid, &col, 0, tri, sizeof tri, 3);
        CHECK(wp_draw(&c, err, sizeof err), "draw1: %s", err);
        int bad = 0; for (int y = 0; y < 8; y++) for (int x = 0; x < 8; x++) { uint8_t o[4]; rgba(&col, x, y, o); if (o[0] != 255 || o[1] || o[2] || o[3] != 255) bad++; }
        CHECK(bad == 0, "fullscreen red bad=%d", bad);
        /* 2. Dreieck links unten: Diagonale; Eckpixel */
        memset(col.data, 0, 8 * 8 * 4);
        float t2[] = { -1, -1, 0.5f, 0, 1, 0, 1,   1, -1, 0.5f, 0, 1, 0, 1,   -1, 1, 0.5f, 0, 1, 0, 1 };
        c = base_cmd(pid, &col, 0, t2, sizeof t2, 3); CHECK(wp_draw(&c, err, sizeof err), "draw2: %s", err);
        int cnt = 0; for (int y = 0; y < 8; y++) for (int x = 0; x < 8; x++) { uint8_t o[4]; rgba(&col, x, y, o); if (o[3]) cnt++; }
        CHECK(cnt == 28, "half triangle covers %d (expect 28)", cnt);   /* 8*7/2, Top-left-Regel: keine doppelten/fehlenden Pixel an der Diagonale */
        { uint8_t o[4]; rgba(&col, 0, 7, o); CHECK(o[1] == 255 && o[3] == 255, "corner pixel"); rgba(&col, 7, 0, o); CHECK(o[3] == 0, "far corner empty"); }
        /* 3. Zwei Dreiecke ergeben ein Quad ohne Luecke/Doppel */
        memset(col.data, 0, 8 * 8 * 4);
        float qd[] = { -1, -1, .5f, 0, 0, 1, 1,  1, -1, .5f, 0, 0, 1, 1,  1, 1, .5f, 0, 0, 1, 1,   -1, -1, .5f, 0, 0, 1, 1,  1, 1, .5f, 0, 0, 1, 1,  -1, 1, .5f, 0, 0, 1, 1 };
        pipe_basic(&d, 3, 2, fmts, offs, 28, "rgba8unorm", 1, 0, 0, 0, 8, 1);   /* Blend an: add, one, zero => Ueberschreiben; Doppeltreffer waeren unsichtbar - daher Zaehlung ueber Additiv unten */
        int bl[6] = { 0, 4, 5, 0, 1, 1 };   /* add, src-alpha, one-minus-src-alpha | add one one */
        pipe_basic(&d, 3, 2, fmts, offs, 28, "rgba8unorm", 1, bl, 0, 0, 8, 1);
        int pid2 = wp_pipe_create(comp(SH), ve, comp(SH), fe, d.a, d.n, err, sizeof err); CHECK(pid2 > 0, "pipe2: %s", err);
        float qa[sizeof qd / 4]; memcpy(qa, qd, sizeof qd); for (int i = 0; i < 6; i++) qa[i * 7 + 6] = 0.25f;   /* alpha 0.25 */
        c = base_cmd(pid2, &col, 0, qa, sizeof qa, 6); CHECK(wp_draw(&c, err, sizeof err), "draw3: %s", err);
        { uint8_t o[4]; int mn = 255, mx = 0; for (int y = 0; y < 8; y++) for (int x = 0; x < 8; x++) { rgba(&col, x, y, o); if (o[3] < mn) mn = o[3]; if (o[3] > mx) mx = o[3]; }
          CHECK(mn == mx && mn > 0, "quad: gleichmaessig ueberdeckt (alpha %d..%d) - sonst Luecke/Doppeltreffer", mn, mx); }
        /* 4. Tiefentest */
        struct wg_tex dep = mk("depth32float", 8, 8, 1); { uint32_t one[4] = { 0x3F800000u, 0, 0, 0 }; wp_clear_view(&dep, one, 1.0f, 0, 0, 1, 0); }
        pipe_basic(&d, 3, 2, fmts, offs, 28, "rgba8unorm", 0, 0, wp_fmt_find("depth32float"), 1, 2, 1);   /* less, write */
        int pid3 = wp_pipe_create(comp(SH), ve, comp(SH), fe, d.a, d.n, err, sizeof err); CHECK(pid3 > 0, "pipe3: %s", err);
        memset(col.data, 0, 8 * 8 * 4);
        float near_[] = { -1, -1, 0.25f, 1, 0, 0, 1,   3, -1, 0.25f, 1, 0, 0, 1,   -1, 3, 0.25f, 1, 0, 0, 1 };
        float far_[] = { -1, -1, 0.75f, 0, 1, 0, 1,   3, -1, 0.75f, 0, 1, 0, 1,   -1, 3, 0.75f, 0, 1, 0, 1 };
        c = base_cmd(pid3, &col, &dep, near_, sizeof near_, 3); CHECK(wp_draw(&c, err, sizeof err), "draw4a: %s", err);
        c = base_cmd(pid3, &col, &dep, far_, sizeof far_, 3); CHECK(wp_draw(&c, err, sizeof err), "draw4b: %s", err);
        { uint8_t o[4]; rgba(&col, 3, 3, o); CHECK(o[0] == 255 && o[1] == 0, "depth: near stays (r=%d g=%d)", o[0], o[1]); }
        { union { uint32_t u; float f; } z; z.u = px(&dep, 3, 3, 0); CHECK(fabsf(z.f - 0.25f) < 1e-6f, "depth value %f", z.f); }
        /* 5. Interpolation: Farbverlauf horizontal */
        memset(col.data, 0, 8 * 8 * 4);
        float gr[] = { -1, -1, .5f, 0, 0, 0, 1,   1, -1, .5f, 1, 0, 0, 1,   -1, 1, .5f, 0, 0, 0, 1,   1, -1, .5f, 1, 0, 0, 1,   1, 1, .5f, 1, 0, 0, 1,   -1, 1, .5f, 0, 0, 0, 1 };
        c = base_cmd(pid, &col, 0, gr, sizeof gr, 6); CHECK(wp_draw(&c, err, sizeof err), "draw5: %s", err);
        { uint8_t a[4], b[4]; rgba(&col, 0, 4, a); rgba(&col, 7, 4, b); CHECK(a[0] < 25 && b[0] > 230, "gradient %d..%d", a[0], b[0]); rgba(&col, 4, 4, a); CHECK(a[0] > 120 && a[0] < 150, "gradient mid %d", a[0]); }
        /* 6. Verdeckung/Culling: Rueckseite mit cull=back */
        /* 7. MSAA 4x + Resolve */
        pipe_basic(&d, 3, 2, fmts, offs, 28, "rgba8unorm", 0, 0, 0, 0, 8, 4);
        int pid4 = wp_pipe_create(comp(SH), ve, comp(SH), fe, d.a, d.n, err, sizeof err); CHECK(pid4 > 0, "pipe4: %s", err);
        struct wg_tex mc = mk("rgba8unorm", 8, 8, 4), rs = mk("rgba8unorm", 8, 8, 1);
        float dg[] = { -1, -1, .5f, 1, 1, 1, 1,   1, -1, .5f, 1, 1, 1, 1,   -1, 1, .5f, 1, 1, 1, 1 };
        c = base_cmd(pid4, &mc, 0, dg, sizeof dg, 3); CHECK(wp_draw(&c, err, sizeof err), "draw7: %s", err);
        wp_resolve(&mc, 0, &rs, 0, 0);
        { uint8_t o[4]; int partial = 0; for (int y = 0; y < 8; y++) for (int x = 0; x < 8; x++) { rgba(&rs, x, y, o); if (o[0] > 0 && o[0] < 255) partial++; }
          CHECK(partial >= 6 && partial <= 12, "msaa partial pixels along diagonal=%d", partial); }
    }

    /* 8. Textur + Sampler im Fragment-Shader, Index-Puffer */
    {
        static const char* TS =
            "struct VO { @builtin(position) p : vec4<f32>, @location(0) uv : vec2<f32> };\n"
            "@vertex fn vs(@location(0) pos : vec2<f32>, @location(1) uv : vec2<f32>) -> VO { var o : VO; o.p = vec4<f32>(pos, 0.5, 1.0); o.uv = uv; return o; }\n"
            "@group(0) @binding(0) var t : texture_2d<f32>;\n@group(0) @binding(1) var s : sampler;\n"
            "@fragment fn fs(@location(0) uv : vec2<f32>) -> @location(0) vec4<f32> { if (uv.x > 0.9) { discard; } return textureSample(t, s, uv); }\n";
        struct wg_mod *vm2 = comp(TS), *fm2 = comp(TS); int ve2 = 0, fe2 = 0; for (int i = 0; i < wg_nentry(vm2); i++) { if (wg_entry(vm2, i)->stage == 2) ve2 = i; if (wg_entry(fm2, i)->stage == 3) fe2 = i; }
        const char* f2[2] = { "float32x2", "float32x2" }; int o2[2] = { 0, 8 }; struct pd d2; pipe_basic(&d2, 3, 2, f2, o2, 16, "rgba8unorm", 0, 0, 0, 0, 8, 1);
        int pid = wp_pipe_create(vm2, ve2, fm2, fe2, d2.a, d2.n, err, sizeof err); CHECK(pid > 0, "texpipe: %s", err);
        struct wg_tex tx = mk("rgba8unorm", 2, 2, 1); uint8_t texels[16] = { 255, 0, 0, 255, 0, 255, 0, 255, 0, 0, 255, 255, 255, 255, 255, 255 }; memcpy(tx.data, texels, 16);
        struct wg_samp sp; memset(&sp, 0, sizeof sp); sp.lmax = 32;
        struct wg_data fb[2]; memset(fb, 0, sizeof fb); for (int i = 0; i < wg_nbind(fm2); i++) { const struct wg_bindinfo* bi = wg_bind(fm2, i); if (bi->space == 5) fb[i].tex = &tx; if (bi->space == 6) fb[i].smp = &sp; }
        float v[] = { -1, 1, 0, 0,   1, 1, 1, 0,   1, -1, 1, 1,   -1, -1, 0, 1 }; uint16_t idx[] = { 0, 2, 1, 0, 3, 2 };   /* uv-y nach unten, Quad aus 4 Vertices */
        struct wg_tex col = mk("rgba8unorm", 8, 8, 1); struct wp_drawcmd c = base_cmd(pid, &col, 0, v, sizeof v, 6);
        c.indexed = 1; c.ib = (const uint8_t*)idx; c.ibsize = sizeof idx; c.fbind = fb; c.nfbind = wg_nbind(fm2);
        CHECK(wp_draw(&c, err, sizeof err), "draw8: %s", err);
        uint8_t o[4]; rgba(&col, 1, 1, o); CHECK(o[0] == 255 && o[1] == 0 && o[2] == 0, "tex tl red %d %d %d", o[0], o[1], o[2]);
        rgba(&col, 6, 1, o); CHECK(o[1] == 255 && o[0] == 0, "tex tr green %d %d %d", o[0], o[1], o[2]);
        rgba(&col, 1, 6, o); CHECK(o[2] == 255 && o[0] == 0, "tex bl blue");
        rgba(&col, 6, 6, o); CHECK(o[0] == 255 && o[1] == 255 && o[2] == 255, "tex br white");
        rgba(&col, 7, 3, o); CHECK(o[3] == 0, "discard at uv.x>0.9 (a=%d)", o[3]);
    }
    /* 9. Punkte, Linie, Triangle-Strip mit Restart, Instanzen */
    {
        static const char* IS =
            "struct VO { @builtin(position) p : vec4<f32>, @location(0) @interpolate(flat) i : u32 };\n"
            "@vertex fn vs(@location(0) pos : vec2<f32>, @builtin(instance_index) ii : u32) -> VO { var o : VO; o.p = vec4<f32>(pos.x + f32(ii) * 0.5, pos.y, 0.5, 1.0); o.i = ii; return o; }\n"
            "@fragment fn fs(@location(0) @interpolate(flat) i : u32) -> @location(0) vec4<f32> { return vec4<f32>(f32(i) * 0.25 + 0.25, 0.0, 0.0, 1.0); }\n";
        struct wg_mod *vm2 = comp(IS), *fm2 = comp(IS); int ve2 = 0, fe2 = 0; for (int i = 0; i < wg_nentry(vm2); i++) { if (wg_entry(vm2, i)->stage == 2) ve2 = i; if (wg_entry(fm2, i)->stage == 3) fe2 = i; }
        const char* f1[1] = { "float32x2" }; int o1[1] = { 0 }; struct pd d2; pipe_basic(&d2, 0, 1, f1, o1, 8, "rgba8unorm", 0, 0, 0, 0, 8, 1);
        int pid = wp_pipe_create(vm2, ve2, fm2, fe2, d2.a, d2.n, err, sizeof err); CHECK(pid > 0, "pointpipe: %s", err);
        struct wg_tex col = mk("rgba8unorm", 8, 8, 1); float pt[] = { -0.5f, 0.0f }; struct wp_drawcmd c = base_cmd(pid, &col, 0, pt, sizeof pt, 1); c.ninst = 3;
        CHECK(wp_draw(&c, err, sizeof err), "draw9: %s", err);
        uint8_t o[4]; rgba(&col, 2, 4, o); CHECK(o[0] == 64, "point inst0 at (2,4): r=%d", o[0]); rgba(&col, 4, 4, o); CHECK(o[0] == 128, "point inst1 at (4,4): r=%d", o[0]); rgba(&col, 6, 4, o); CHECK(o[0] == 191 || o[0] == 192, "point inst2 at (6,4): r=%d", o[0]);
        /* Linie */
        memset(col.data, 0, 256); pipe_basic(&d2, 1, 1, f1, o1, 8, "rgba8unorm", 0, 0, 0, 0, 8, 1); int pl = wp_pipe_create(comp(IS), ve2, comp(IS), fe2, d2.a, d2.n, err, sizeof err);
        float ln[] = { -1, 0, 1, 0 }; c = base_cmd(pl, &col, 0, ln, sizeof ln, 2); CHECK(wp_draw(&c, err, sizeof err), "line: %s", err);
        int n = 0; for (int x = 0; x < 8; x++) for (int y = 0; y < 8; y++) { rgba(&col, x, y, o); if (o[3]) n++; } CHECK(n == 8, "horizontal line covers %d pixels", n);
        /* Strip mit Restart: zwei Dreiecke */
        memset(col.data, 0, 256); pipe_basic(&d2, 4, 1, f1, o1, 8, "rgba8unorm", 0, 0, 0, 0, 8, 1); d2.a[1] = 1;   /* strip index format u16 */
        int ps = wp_pipe_create(comp(IS), ve2, comp(IS), fe2, d2.a, d2.n, err, sizeof err); CHECK(ps > 0, "strippipe: %s", err);
        float sv[] = { -1, -1, 1, -1, -1, 1, 1, 1 }; uint16_t si[] = { 0, 1, 2, 3, 0xFFFF, 0, 1, 2 };
        c = base_cmd(ps, &col, 0, sv, sizeof sv, 8); c.indexed = 1; c.ib = (const uint8_t*)si; c.ibsize = sizeof si; CHECK(wp_draw(&c, err, sizeof err), "strip: %s", err);
        n = 0; for (int x = 0; x < 8; x++) for (int y = 0; y < 8; y++) { rgba(&col, x, y, o); if (o[3]) n++; } CHECK(n == 64, "strip quad covers %d", n);
    }
    /* 10. Schablone: erst links markieren, dann nur dort zeichnen */
    {
        const char* fmts2[2] = { "float32x3", "float32x4" }; int offs2[2] = { 0, 12 }; struct pd d2; int df = wp_fmt_find("depth24plus-stencil8");
        pipe_basic(&d2, 3, 2, fmts2, offs2, 28, "rgba8unorm", 0, 0, df, 0, 8, 1);
        for (int i = 0; i < 4; i++) d2.a[d2.sidx + i] = (double[]){ 8, 0, 0, 2 }[i];   /* front: always, keep, keep, replace */
        for (int i = 0; i < 4; i++) d2.a[d2.sidx + 4 + i] = (double[]){ 8, 0, 0, 2 }[i];
        d2.a[d2.sidx + 8] = 255; d2.a[d2.sidx + 9] = 255;
        int p1 = wp_pipe_create(comp(SH), ve, comp(SH), fe, d2.a, d2.n, err, sizeof err); CHECK(p1 > 0, "stpipe1: %s", err);
        for (int i = 0; i < 4; i++) d2.a[d2.sidx + i] = (double[]){ 3, 0, 0, 0 }[i];   /* front: equal, keep... */
        for (int i = 0; i < 4; i++) d2.a[d2.sidx + 4 + i] = (double[]){ 3, 0, 0, 0 }[i];
        int p2 = wp_pipe_create(comp(SH), ve, comp(SH), fe, d2.a, d2.n, err, sizeof err); CHECK(p2 > 0, "stpipe2: %s", err);
        struct wg_tex col = mk("rgba8unorm", 8, 8, 1), dep = mk("depth24plus-stencil8", 8, 8, 1);
        { uint32_t z4[4] = { 0, 0, 0, 0 }; wp_clear_view(&dep, z4, 1.0f, 0, 0, 1, 1); }
        float left[] = { -1, -1, .5f, 0, 0, 0, 1,   0, -1, .5f, 0, 0, 0, 1,   -1, 1, .5f, 0, 0, 0, 1,   0, -1, .5f, 0, 0, 0, 1,   0, 1, .5f, 0, 0, 0, 1,   -1, 1, .5f, 0, 0, 0, 1 };
        struct wp_drawcmd c = base_cmd(p1, &col, &dep, left, sizeof left, 6); c.sref = 1; CHECK(wp_draw(&c, err, sizeof err), "stdraw1: %s", err);
        float all[] = { -1, -1, .5f, 1, 0, 0, 1,   3, -1, .5f, 1, 0, 0, 1,   -1, 3, .5f, 1, 0, 0, 1 };
        c = base_cmd(p2, &col, &dep, all, sizeof all, 3); c.sref = 1; CHECK(wp_draw(&c, err, sizeof err), "stdraw2: %s", err);
        int nl = 0, nr = 0; for (int y = 0; y < 8; y++) for (int x = 0; x < 8; x++) { uint8_t o[4]; rgba(&col, x, y, o); if (o[3]) { if (x < 4) nl++; else nr++; } }
        CHECK(nl == 32 && nr == 0, "stencil: left=%d right=%d", nl, nr);
    }
    printf("%d Tests, %d Fehler\n", tests, fails); return fails != 0;
}
