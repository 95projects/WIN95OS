/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
/* Host-Test des GLSL-Uebersetzers/Interpreters */
#include <stdio.h>
#include <string.h>
#include <math.h>
#include "../../kernel/glsl.h"

static int fehler;
static void pruefe(const char* was, float ist, float soll) { if (fabsf(ist - soll) > 1e-3f * (1 + fabsf(soll))) { printf("FEHLER %s: %f statt %f\n", was, ist, soll); fehler++; } }

static const char* VS =
 "#version 100\nprecision mediump float;\n#define SCALE 2.0\nattribute vec3 aPos; attribute vec2 aUV;\nuniform mat4 uM; uniform float uT;\nvarying vec2 vUV; varying vec3 vN;\n"
 "struct Licht { vec3 pos; float st; };\nuniform Licht uL[2];\n"
 "float sq(float x) { return x * x; }\n"
 "void main() { vUV = aUV; vN = vec3(sq(aPos.x), aPos.y * SCALE, uL[1].st); gl_Position = uM * vec4(aPos, 1.0) + vec4(uT, 0.0, 0.0, 0.0); }\n";
static const char* FS =
 "precision mediump float;\nvarying vec2 vUV; varying vec3 vN;\nuniform vec4 uC;\nuniform sampler2D uS;\n"
 "const float K = 3.0 * 2.0;\n"
 "vec3 f(vec3 v, out float o) { o = length(v); return normalize(v); }\n"
 "void main() {\n float o; vec3 n = f(vN, o);\n float s = 0.0; for (int i = 0; i < 5; i++) { if (i == 3) continue; s += float(i); }\n"
 " int k = 7 / 2; bool b = k == 3 && s > 5.0;\n vec4 t = texture2D(uS, vUV);\n mat2 m = mat2(1.0, 2.0, 3.0, 4.0); vec2 mv = m * vec2(1.0, 1.0);\n"
 " vec4 r = vec4(n.x * K, o, s, b ? 1.0 : 0.0); r.wz = vec2(mv.x, mv.y + float(k)); r += uC; r.xy += t.xy;\n"
 " gl_FragColor = r; }\n";

static int tex(void* ud, const struct glsl_texreq* q, float* rgba) { rgba[0] = q->c[0]; rgba[1] = q->c[1]; rgba[2] = 0; rgba[3] = 1; return 1; }
static void tsize(void* ud, int sk, int unit, int lv, int* sz) { sz[0] = 64 >> lv; sz[1] = 32 >> lv; sz[2] = 4; }
static int aloc(void* ud, const char* n) { return -1; }

int main(void) {
    char log[512];
    struct glsl_shader* vs = glsl_compile(0, VS, log, sizeof log); if (!vs) { printf("VS: %s\n", log); return 1; }
    struct glsl_shader* fs = glsl_compile(1, FS, log, sizeof log); if (!fs) { printf("FS: %s\n", log); return 1; }
    struct glsl_prog* p = glsl_link(vs, fs, aloc, 0, log, sizeof log); if (!p) { printf("LINK: %s\n", log); return 1; }
    printf("attribs %d uniforms %d varyings %d\n", p->nattr, p->nuni, p->nvary);
    for (int i = 0; i < p->nuni; i++) printf("  uniform %s type %x count %d off %d\n", p->uni[i].name, p->uni[i].gltype, p->uni[i].count, p->uni[i].uoff);
    int lM = glsl_uniform_ort(p, "uM"), lT = glsl_uniform_ort(p, "uT"), lL = glsl_uniform_ort(p, "uL[1].st"), lC = glsl_uniform_ort(p, "uC");
    printf("locs %d %d %d %d\n", lM, lT, lL, lC);
    /* identity matrix */
    for (int i = 0; i < 16; i++) p->U[p->uni[lM / 1024].uoff + i] = (i % 5 == 0);
    p->U[p->uni[lT / 1024].uoff] = 0.25f; p->U[p->uni[lL / 1024].uoff] = 9.0f;
    p->U[p->uni[lC / 1024].uoff + 0] = 0.1f;
    float attrs[GLSL_MAX_ATTR][4]; memset(attrs, 0, sizeof attrs);
    for (int i = 0; i < p->nattr; i++) { if (!strcmp(p->attr[i].name, "aPos")) { attrs[i][0] = 3; attrs[i][1] = 4; attrs[i][2] = 5; } else { attrs[i][0] = 0.5f; attrs[i][1] = 0.25f; } }
    float g[256]; memset(g, 0, sizeof g);
    struct glsl_tex tx = { tex, tsize, 0 };
    glsl_vs_run(p, (const float(*)[4])attrs, g, &tx, 0, 0);
    pruefe("pos.x", g[0], 3.25f); pruefe("pos.y", g[1], 4); pruefe("pos.w", g[3], 1);
    float f[256]; memset(f, 0, sizeof f);
    for (int i = 0; i < p->nvary; i++) memcpy(f + p->vary[i].fs_off, g + p->vary[i].vs_off, p->vary[i].size * 4);
    int disc = glsl_fs_run(p, f, &tx, 0, 0);
    float* c = f + GLSL_G_FRAGCOLOR;
    float vn[3] = { 9, 8, 9 }; float len = sqrtf(81 + 64 + 81);
    pruefe("c.x", c[0] , vn[0] / len * 6 + 0.1f + 0.5f);   /* + uC.x + t.x */
    pruefe("c.y", c[1], len + 0.25f);
    pruefe("c.z", c[2], 9.0f);
    printf("discard %d color %f %f %f %f\n", disc, c[0], c[1], c[2], c[3]);
    pruefe("mathe sin", gm_sin(1.0f), sinf(1.0f)); pruefe("mathe cos", gm_cos(2.5f), cosf(2.5f)); pruefe("mathe pow", gm_pow(2.5f, 3.3f), powf(2.5f, 3.3f));
    pruefe("mathe exp", gm_exp(-2.2f), expf(-2.2f)); pruefe("mathe log", gm_log(7.7f), logf(7.7f)); pruefe("mathe atan2", gm_atan2(-1.f, -2.f), atan2f(-1.f, -2.f));
    pruefe("mathe asin", gm_asin(0.3f), asinf(0.3f)); pruefe("mathe tan", gm_tan(0.7f), tanf(0.7f)); pruefe("sin gross", gm_sin(1234.5f), sinf(1234.5f));
    /* Fehlerfaelle */
    const char* bad = "void main() { float x = vec2(1.0); }";
    struct glsl_shader* b = glsl_compile(1, bad, log, sizeof log); printf("bad compile: %s -> %s", b ? "ok?!" : "abgelehnt", log); if (b) fehler++;
    printf(fehler ? "%d FEHLER\n" : "alles ok\n", fehler);
    return fehler != 0;
}
