/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
/* Host-Test GLSL ES 3.00 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <math.h>
#include "../../kernel/glsl.h"
static int fehler;
static void pruefe(const char* was, float ist, float soll) { if (fabsf(ist - soll) > 1e-3f * (1 + fabsf(soll))) { printf("FEHLER %s: %f statt %f\n", was, ist, soll); fehler++; } }
static void pruefei(const char* was, int32_t ist, int32_t soll) { if (ist != soll) { printf("FEHLER %s: %d statt %d\n", was, ist, soll); fehler++; } }
static struct glsl_texreq last;
static int tex(void* ud, const struct glsl_texreq* q, float* rgba) {
    last = *q;
    if (q->cls == 1) { rgba[0] = glsl_i2f(q->fetch ? q->ic[0] * 10 + q->ic[1] : -5); rgba[1] = glsl_i2f(q->fetch ? q->ilod : 7); rgba[2] = glsl_i2f(q->off[0]); rgba[3] = glsl_i2f(1); return 1; }
    rgba[0] = q->c[0]; rgba[1] = q->c[1]; rgba[2] = q->dref; rgba[3] = q->has_lod ? q->lod : (q->bias + 0.5f); return 1;
}
static void tsize(void* ud, int sk, int unit, int lv, int* sz) { sz[0] = 64 >> lv; sz[1] = 32 >> lv; sz[2] = 4 + sk; }
static const char* VSN = "#version 300 es\nlayout(location=0) in vec2 pos; layout(location=1) in ivec2 ip; flat out ivec2 vi; out vec2 vp; flat out uint vid;\nvoid main(){ vi = ip; vp = pos; vid = uint(gl_VertexID) + uint(gl_InstanceID) * 100u; gl_Position = vec4(pos, 0.0, 1.0); }\n";
static struct glsl_prog* mk(const char* fsrc, const char* vsrc) {
    char log[1024]; struct glsl_shader* vs = glsl_compile(0, vsrc ? vsrc : VSN, log, sizeof log); if (!vs) { printf("VS: %s\n", log); fehler++; return 0; }
    struct glsl_shader* fs = glsl_compile(1, fsrc, log, sizeof log); if (!fs) { printf("FS: %s\n", log); fehler++; return 0; }
    struct glsl_prog* p = glsl_link(vs, fs, 0, 0, log, sizeof log); if (!p) { printf("LINK: %s\n", log); fehler++; return 0; }
    return p;
}
static float fg[1024];
static int runfs(struct glsl_prog* p) {
    struct glsl_tex tx = { tex, tsize, 0 };
    memset(fg, 0, sizeof fg);
    return glsl_fs_run(p, fg, &tx, 0, 0);
}
static float* out0(struct glsl_prog* p) { return fg + p->out[0].goff; }
static uint32_t pcg(uint32_t v) { uint32_t s = v * 747796405u + 2891336453u; uint32_t w = ((s >> ((s >> 28u) + 4u)) ^ s) * 277803737u; return (w >> 22u) ^ w; }

int main(void) {
    struct glsl_prog* p;
    /* 1. uint-Hash */
    p = mk("#version 300 es\nprecision highp float;\nout vec4 o;\nuint pcg(uint v){ uint s = v*747796405u+2891336453u; uint w=((s>>((s>>28u)+4u))^s)*277803737u; return (w>>22u)^w; }\n"
           "void main(){ uint h = pcg(12345u); o = vec4(float(h & 0xFFFFu), float(h >> 16u), float(int(h) < 0 ? 1 : 0), float(h % 7u)); }\n", 0);
    if (p) { runfs(p); uint32_t h = pcg(12345u); float* o = out0(p); pruefe("pcg lo", o[0], (float)(h & 0xFFFF)); pruefe("pcg hi", o[1], (float)(h >> 16)); pruefe("pcg neg", o[2], (int32_t)h < 0); pruefe("pcg mod", o[3], (float)(h % 7u)); printf("pcg=%u\n", h); }
    /* 2. switch, Operatoren, int-Funktionen */
    p = mk("#version 300 es\nprecision highp float;\nout vec4 o;\nuniform int uK;\n"
           "void main(){ int r = 0; switch (uK) { case 1: r = 10; break; case 2: r = 20; case 3: r += 30; break; default: r = -1; }\n"
           " ivec3 v = ivec3(7, -9, 100); ivec3 w = v / 2 + (v % 4) + (v << 1) + (v >> 1) + (v & 5) + (v | 8) + (v ^ 3) + ~v; w = clamp(w, ivec3(-50), ivec3(50)); w = abs(w) + max(w, 3) + min(w, ivec3(1,2,3));\n"
           " o = vec4(float(r), float(w.x), float(w.y), float(w.z)); }\n", 0);
    if (p) {
        int loc = glsl_uniform_ort(p, "uK"); int ui = loc / 1024;
        int ks[4] = { 1, 2, 3, 9 }; int er[4] = { 10, 50, 30, -1 };
        for (int t = 0; t < 4; t++) { p->U[p->uni[ui].uoff] = glsl_i2f(ks[t]); runfs(p); pruefe("switch", out0(p)[0], (float)er[t]); }
        int vv[3] = { 7, -9, 100 }; int ww[3];
        for (int i = 0; i < 3; i++) { int v = vv[i]; int w = v / 2 + (v % 4) + (v << 1) + (v >> 1) + (v & 5) + (v | 8) + (v ^ 3) + ~v; w = w < -50 ? -50 : w > 50 ? 50 : w; ww[i] = abs(w) + (w > 3 ? w : 3) + (w < (i + 1) ? w : (i + 1)); }
        pruefe("w.x", out0(p)[1], (float)ww[0]); pruefe("w.y", out0(p)[2], (float)ww[1]); pruefe("w.z", out0(p)[3], (float)ww[2]);
    }
    /* 3. Felder, length, Struct-Konstruktor, Schleifen */
    p = mk("#version 300 es\nprecision highp float;\nout vec4 o;\nstruct S { float a; int b[2]; };\n"
           "float sum(float x[4]) { float s = 0.0; for (int i = 0; i < x.length(); i++) s += x[i]; return s; }\n"
           "void main(){ float arr[] = float[](1.0, 2.0, 3.0, 4.5); const int N = 3; vec2 q[N] = vec2[N](vec2(1.0), vec2(2.0, 3.0), vec2(4.0));\n"
           " S s = S(2.5, int[2](3, 4)); int k = 0; while (k < 10) { k += 3; if (k > 7) break; } uint u = 0u; do { u++; } while (u < 5u);\n"
           " o = vec4(sum(arr), q[1].y + q[2].x + float(q.length()), s.a + float(s.b[1]), float(k) + float(u)); }\n", 0);
    if (p) { runfs(p); float* o = out0(p); pruefe("sum", o[0], 10.5f); pruefe("q", o[1], 3 + 4 + 3); pruefe("S", o[2], 6.5f); pruefe("loops", o[3], 9 + 5); }
    /* 4. Matrizen */
    p = mk("#version 300 es\nprecision highp float;\nout vec4 o;\n"
           "void main(){ mat2x3 m = mat2x3(1.0, 2.0, 3.0, 4.0, 5.0, 6.0); vec2 v = vec2(1.0, 2.0); vec3 r = m * v; mat3x2 t = transpose(m); vec3 r2 = vec3(1.0, 0.0, 1.0) * m == vec2(4.0, 10.0) ? vec3(1.0) : vec3(0.0);\n"
           " mat3 a = mat3(2.0, 0.0, 0.0, 0.0, 3.0, 0.0, 1.0, 0.0, 1.0); float d = determinant(a); mat3 ia = inverse(a); vec3 z = ia * (a * vec3(1.0, 2.0, 3.0));\n"
           " mat2 op = outerProduct(vec2(1.0, 2.0), vec2(3.0, 4.0));\n"
           " o = vec4(r.x + r.y * 10.0 + r.z * 100.0, t[2].y + t[0].x * 10.0, d + z.x + z.y * 10.0 + z.z * 100.0, op[1].y); }\n", 0);
    if (p) { runfs(p); float* o = out0(p); pruefe("m*v", o[0], 9 + 12 * 10 + 15 * 100); pruefe("t", o[1], 6 + 10); pruefe("det", o[2], 6 + 1 + 20 + 300); pruefe("outer", o[3], 8); }
    /* 5. Bits, Packen */
    p = mk("#version 300 es\nprecision highp float;\nout vec4 o; uniform float uF;\n"
           "void main(){ int bi = floatBitsToInt(uF); float back = intBitsToFloat(bi); uint pk = packHalf2x16(vec2(1.5, -2.0)); vec2 up = unpackHalf2x16(pk); uint un = packUnorm2x16(vec2(0.5, 1.0)); vec2 uu = unpackUnorm2x16(un); uint sn = packSnorm2x16(vec2(-1.0, 0.5)); vec2 us = unpackSnorm2x16(sn);\n"
           " o = vec4(float(bi == 0x3fc00000) + back, up.x + up.y * 10.0, uu.x + float(un >> 16u), us.x + us.y * 10.0); }\n", 0);
    if (p) { int ui = glsl_uniform_ort(p, "uF") / 1024; p->U[p->uni[ui].uoff] = 1.5f; runfs(p); float* o = out0(p); pruefe("bits", o[0], 2.5f); pruefe("half", o[1], 1.5f - 20); pruefe("unorm", o[2], 0.5f + 65535); pruefe("snorm", o[3], -1 + 5.0f); }
    /* 6. Texturfunktionen */
    p = mk("#version 300 es\nprecision highp float;\nprecision highp isampler2D;\nout vec4 o; uniform sampler2D s2; uniform isampler2D si; uniform sampler2DShadow ss; uniform sampler3D s3;\n"
           "void main(){ vec4 a = texture(s2, vec2(0.25, 0.5)); vec4 b = textureLod(s2, vec2(0.75, 0.5), 2.0); ivec4 c = texelFetch(si, ivec2(3, 4), 1); ivec2 sz = textureSize(s2, 1); float sh = texture(ss, vec3(0.1, 0.2, 0.3)); ivec3 s3z = textureSize(s3, 0);\n"
           " vec4 d = textureOffset(s2, vec2(0.5), ivec2(1, -1)); vec4 e = textureProj(s2, vec3(1.0, 2.0, 2.0));\n"
           " o = vec4(a.x + b.w + float(c.x), float(sz.x * 100 + sz.y) + sh, float(s3z.z) + float(c.y), d.x + e.x); }\n", 0);
    if (p) {
        int ui = glsl_uniform_ort(p, "si") / 1024; p->U[p->uni[ui].uoff] = glsl_i2f(2);
        runfs(p); float* o = out0(p);
        pruefe("tex", o[0], 0.25f + 2.0f + 34), pruefe("size", o[1], 32 * 100 + 16 + 0.3f), pruefe("3d", o[2], 4 + 2 + 1), pruefe("off", o[3], 0.5f + 0.5f);
        printf("texreq proj c=%f %f unit=%d\n", last.c[0], last.c[1], last.unit);
    }
    /* 7. Ableitungen: Aufzeichnen / Wiedergeben */
    p = mk("#version 300 es\nprecision highp float;\nin vec2 vp; out vec4 o;\nvoid main(){ vec2 t = vp * 3.0; o = vec4(dFdx(t.x), dFdy(t.y), fwidth(t.x + t.y), 0.0); }\n", 0);
    if (p) {
        struct glsl_tex tx = { tex, tsize, 0 }; struct glsl_deriv dv; memset(&dv, 0, sizeof dv);
        float v0[2] = { 0.5f, 0.25f }, vx[2] = { 0.75f, 0.25f }, vy[2] = { 0.5f, 0.5f };
        float g1[1024], g2[1024], g3[1024];
        memset(g1, 0, sizeof g1); memset(g2, 0, sizeof g2); memset(g3, 0, sizeof g3);
        memcpy(g1 + p->vary[0].fs_off, vx, 8); glsl_fs_run(p, g1, &tx, &dv, 1);
        memcpy(g2 + p->vary[0].fs_off, vy, 8); glsl_fs_run(p, g2, &tx, &dv, 2);
        memcpy(g3 + p->vary[0].fs_off, v0, 8); glsl_fs_run(p, g3, &tx, &dv, 3);
        float* o = g3 + p->out[0].goff; pruefe("dFdx", o[0], 0.75f); pruefe("dFdy", o[1], 0.75f); pruefe("fwidth", o[2], 0.75f + 0.75f);
    }
    /* 8. Mehrere Ausgaben mit Orten, Tiefe */
    p = mk("#version 300 es\nprecision highp float;\nlayout(location = 1) out vec4 b; layout(location = 0) out ivec2 a; layout(location = 3) out uvec4 c;\nvoid main(){ a = ivec2(-3, 4); b = vec4(0.5); c = uvec4(4000000000u, 1u, 2u, 3u); gl_FragDepth = 0.25; }\n", 0);
    if (p) {
        runfs(p); pruefei("nout", p->nout, 3);
        for (int i = 0; i < p->nout; i++) printf("  out %s loc %d cls %d ncomp %d depth=%d\n", p->out[i].name, p->out[i].loc, p->out[i].cls, p->out[i].ncomp, p->fs_depth);
        for (int i = 0; i < p->nout; i++) {
            float* g = fg + p->out[i].goff;
            if (p->out[i].loc == 0) { pruefei("a0", glsl_f2i(g[0]), -3); pruefei("a1", glsl_f2i(g[1]), 4); }
            if (p->out[i].loc == 3) { if ((uint32_t)glsl_f2i(g[0]) != 4000000000u) { printf("FEHLER uvec\n"); fehler++; } }
        }
        pruefe("depth", fg[GLSL_G_FRAGDEPTH], 0.25f);
    }
    /* 9. Uniform-Block std140 */
    p = mk("#version 300 es\nprecision highp float;\nlayout(std140) uniform Mat { vec3 col; float a; mat3 m; float arr[3]; vec2 v2; bool flag; } mm; uniform Cam { vec4 pos; ivec2 id; };\nout vec4 o;\n"
           "void main(){ o = vec4(mm.col * mm.m * vec3(1.0) + vec3(mm.a), mm.arr[2] + mm.v2.y + (mm.flag ? 100.0 : 0.0)) + pos + vec4(id, 0, 0); }\n", 0);
    if (p) {
        printf("blocks %d size %d %d\n", p->nblk, p->blk[0].size, p->nblk > 1 ? p->blk[1].size : -1);
        for (int i = 0; i < p->blk[0].nleaf; i++) printf("  leaf %s t=%x off=%d stride=%d\n", p->blk[0].leaf[i].name, p->blk[0].leaf[i].gltype, p->blk[0].leaf[i].boff, p->blk[0].leaf[i].bstride);
        uint8_t buf[256]; memset(buf, 0, sizeof buf); float* fb = (float*)buf; uint32_t* ub = (uint32_t*)buf;
        fb[0] = 1; fb[1] = 2; fb[2] = 3; fb[3] = 0.5f;            /* col (0), a at 12 */
        /* mat3: 3 Spalten je 16 Byte ab 16 */
        for (int c = 0; c < 3; c++) for (int r = 0; r < 3; r++) fb[4 + c * 4 + r] = (float)(c * 3 + r + 1);
        fb[16] = 10; fb[20] = 20; fb[24] = 30;                    /* arr ab 64, Abstand 16 */
        fb[28] = 7; fb[29] = 8;                                   /* v2 bei 112 */
        ub[30] = 5;                                               /* flag bei 120 */
        pruefei("size0", p->blk[0].size, 128);
        glsl_block_laden(p, 0, buf, sizeof buf);
        uint8_t b2[64]; memset(b2, 0, sizeof b2); float* f2 = (float*)b2; f2[0] = 1; f2[1] = 2; f2[2] = 3; f2[3] = 4; ((int32_t*)b2)[4] = 9; ((int32_t*)b2)[5] = -2;
        glsl_block_laden(p, 1, b2, sizeof b2);
        runfs(p); float* o = out0(p);
        /* col * m: (1,2,3)*m: m cols: c0=(1,2,3) c1=(4,5,6) c2=(7,8,9): vec*mat = (dot(col,c0), dot(col,c1), dot(col,c2)) = (14, 32, 50) + 0.5 */
        pruefe("ubo x", o[0], 14.5f + 1 + 9); pruefe("ubo y", o[1], 32.5f + 2 - 2); pruefe("ubo z", o[2], 50.5f + 3); pruefe("ubo w", o[3], 30 + 8 + 100 + 4);
    }
    /* 10. Vertex: gl_VertexID, flat, int-Attribute */
    p = mk("#version 300 es\nprecision highp float;\nflat in ivec2 vi; in vec2 vp; flat in uint vid; out vec4 o;\nvoid main(){ o = vec4(vp, float(vi.x * 10 + vi.y), float(vid)); }\n", 0);
    if (p) {
        float attrs[GLSL_MAX_ATTR][4]; memset(attrs, 0, sizeof attrs);
        for (int i = 0; i < p->nattr; i++) { printf("  attr %s loc %d cls %d\n", p->attr[i].name, p->attr[i].loc, p->attr[i].cls); if (p->attr[i].loc == 0) { attrs[i][0] = 0.25f; attrs[i][1] = 0.5f; } if (p->attr[i].loc == 1) { attrs[i][0] = glsl_i2f(3); attrs[i][1] = glsl_i2f(4); } }
        float g[512]; memset(g, 0, sizeof g); struct glsl_tex tx = { tex, tsize, 0 };
        glsl_vs_run(p, (const float(*)[4])attrs, g, &tx, 7, 2);
        float f[1024]; memset(f, 0, sizeof f);
        for (int i = 0; i < p->nvary; i++) { memcpy(f + p->vary[i].fs_off, g + p->vary[i].vs_off, p->vary[i].size * 4); printf("  vary flat=%d size=%d\n", p->vary[i].flat, p->vary[i].size); }
        glsl_fs_run(p, f, &tx, 0, 0); float* o = f + p->out[0].goff;
        pruefe("vp.x", o[0], 0.25f); pruefe("vp.y", o[1], 0.5f); pruefe("vi", o[2], 34); pruefe("vid", o[3], 207);
    }
    /* 11. Fehlerfaelle */
    char log[512];
    const char* bad[] = {
        "#version 300 es\nprecision highp float; out vec4 o; void main(){ int a = 1; float b = a; o = vec4(b); }",
        "#version 300 es\nprecision highp float; out vec4 o; void main(){ uint a = 1; o = vec4(float(a)); }",
        "#version 300 es\nprecision highp float; out vec4 o; void main(){ float a = 1.0; float b = a % 2.0; o = vec4(b); }",
        "#version 300 es\nprecision highp float; out vec4 o; void main(){ switch (1.0) { default: break; } o = vec4(0.0); }",
    };
    for (int i = 0; i < 4; i++) { struct glsl_shader* s = glsl_compile(1, bad[i], log, sizeof log); if (s) { printf("FEHLER: Fall %d haette abgelehnt werden muessen\n", i); fehler++; } else printf("abgelehnt %d: %s", i, log); }
    printf(fehler ? "%d FEHLER\n" : "alles ok\n", fehler);
    return fehler != 0;
}
