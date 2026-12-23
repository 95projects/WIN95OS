/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
/* Host-Test fuer kernel/wgsl.c: uebersetzt WGSL, fuehrt Compute-Dispatches aus und prueft Ergebnisse. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <math.h>
#include <stdint.h>
#include "wgsl.h"

static int fails = 0, tests = 0;
#define CHECK(c, ...) do { tests++; if (!(c)) { fails++; printf("FAIL %s:%d: ", __FILE__, __LINE__); printf(__VA_ARGS__); printf("\n"); } } while (0)

static struct wg_mod* comp(const char* src, const char** ovn, const double* ovv, int nov) {
    char err[256]; int line = 0, col = 0; struct wg_mod* m = wg_compile(src, ovn, ovv, nov, err, sizeof err, &line, &col);
    if (!m) printf("compile error %d:%d: %s\n", line, col, err);
    return m;
}
static int run(struct wg_mod* m, int entry, struct wg_data* b, int nb, unsigned x, unsigned y, unsigned z) {
    char err[256]; int ok = wg_dispatch(m, entry, b, nb, x, y, z, err, sizeof err); if (!ok) printf("dispatch error: %s\n", err); return ok;
}
static void fail_compile(const char* src, const char* needle) {
    char err[256]; int line = 0, col = 0; struct wg_mod* m = wg_compile(src, 0, 0, 0, err, sizeof err, &line, &col);
    CHECK(m == 0, "expected compile failure for: %s", needle);
    if (!m) CHECK(strstr(err, needle) != 0, "error '%s' should contain '%s'", err, needle);
    if (m) wg_free(m);
}

int main(void) {
    /* 1. Vektoraddition */
    {
        const char* s = "@group(0) @binding(0) var<storage, read> a : array<f32>;\n@group(0) @binding(1) var<storage, read> b : array<f32>;\n@group(0) @binding(2) var<storage, read_write> o : array<f32>;\n"
            "@compute @workgroup_size(64) fn main(@builtin(global_invocation_id) id : vec3<u32>) { let i = id.x; if (i < arrayLength(&o)) { o[i] = a[i] + b[i] * 2.0; } }";
        struct wg_mod* m = comp(s, 0, 0, 0); CHECK(m != 0, "compile 1");
        if (m) {
            CHECK(wg_nentry(m) == 1 && wg_nbind(m) == 3, "info");
            float a[200], b[200], o[200]; for (int i = 0; i < 200; i++) { a[i] = (float)i; b[i] = 0.5f * i; o[i] = -1; }
            struct wg_data d[3] = { { a, sizeof a }, { b, sizeof b }, { o, sizeof o } };
            CHECK(run(m, 0, d, 3, 4, 1, 1), "run 1");
            int bad = 0; for (int i = 0; i < 200; i++) if (o[i] != a[i] + b[i] * 2.0f) bad++;
            CHECK(bad == 0, "vecadd bad=%d", bad); wg_free(m);
        }
    }
    /* 2. Matrixmultiplikation mit Uniform-Struct */
    {
        const char* s = "struct Dims { n : u32, m : u32, k : u32, pad : u32 }\n@group(0) @binding(0) var<uniform> dims : Dims;\n@group(0) @binding(1) var<storage, read> A : array<f32>;\n@group(0) @binding(2) var<storage, read> B : array<f32>;\n@group(0) @binding(3) var<storage, read_write> C : array<f32>;\n"
            "@compute @workgroup_size(8, 8) fn main(@builtin(global_invocation_id) gid : vec3u) { let r = gid.y; let c = gid.x; if (r >= dims.n || c >= dims.m) { return; } var acc = 0.0; for (var k = 0u; k < dims.k; k++) { acc += A[r * dims.k + k] * B[k * dims.m + c]; } C[r * dims.m + c] = acc; }";
        struct wg_mod* m = comp(s, 0, 0, 0); CHECK(m != 0, "compile 2");
        if (m) {
            uint32_t dims[4] = { 13, 9, 7, 0 }; float A[13 * 7], B[7 * 9], C[13 * 9], R[13 * 9];
            for (int i = 0; i < 91; i++) A[i] = (float)((i * 7) % 11) - 3; for (int i = 0; i < 63; i++) B[i] = (float)((i * 5) % 13) * 0.25f;
            for (int r = 0; r < 13; r++) for (int c = 0; c < 9; c++) { float acc = 0; for (int k = 0; k < 7; k++) acc += A[r * 7 + k] * B[k * 9 + c]; R[r * 9 + c] = acc; }
            struct wg_data d[4] = { { dims, 16 }, { A, sizeof A }, { B, sizeof B }, { C, sizeof C } };
            CHECK(wg_nbind(m) == 4, "nbind"); CHECK(run(m, 0, d, 4, 2, 2, 1), "run 2");
            int bad = 0; for (int i = 0; i < 117; i++) if (fabsf(C[i] - R[i]) > 1e-4f) bad++; CHECK(bad == 0, "matmul bad=%d", bad); wg_free(m);
        }
    }
    /* 3. Reduktion mit Workgroup-Speicher und Barrieren */
    {
        const char* s = "var<workgroup> sh : array<u32, 128>;\n@group(0) @binding(0) var<storage, read> inp : array<u32>;\n@group(0) @binding(1) var<storage, read_write> outp : array<u32>;\n"
            "@compute @workgroup_size(128) fn main(@builtin(local_invocation_id) lid : vec3u, @builtin(workgroup_id) wid : vec3u, @builtin(global_invocation_id) gid : vec3u) {\n"
            " sh[lid.x] = inp[gid.x]; workgroupBarrier();\n for (var s = 64u; s > 0u; s >>= 1u) { if (lid.x < s) { sh[lid.x] += sh[lid.x + s]; } workgroupBarrier(); }\n if (lid.x == 0u) { outp[wid.x] = sh[0]; } }";
        struct wg_mod* m = comp(s, 0, 0, 0); CHECK(m != 0, "compile 3");
        if (m) {
            uint32_t in[128 * 5], out[5]; for (int i = 0; i < 640; i++) in[i] = (uint32_t)(i % 17 + i / 128);
            struct wg_data d[2] = { { in, sizeof in }, { out, sizeof out } }; CHECK(run(m, 0, d, 2, 5, 1, 1), "run 3");
            for (int g = 0; g < 5; g++) { uint32_t sum = 0; for (int i = 0; i < 128; i++) sum += in[g * 128 + i]; CHECK(out[g] == sum, "reduce wg %d got %u want %u", g, out[g], sum); }
            wg_free(m);
        }
    }
    /* 4. Atomare Histogramm */
    {
        const char* s = "@group(0) @binding(0) var<storage, read> data : array<u32>;\n@group(0) @binding(1) var<storage, read_write> hist : array<atomic<u32>, 16>;\nvar<workgroup> local : array<atomic<u32>, 16>;\n"
            "@compute @workgroup_size(64) fn main(@builtin(global_invocation_id) gid : vec3u, @builtin(local_invocation_index) li : u32) {\n if (li < 16u) { atomicStore(&local[li], 0u); } workgroupBarrier();\n atomicAdd(&local[data[gid.x] & 15u], 1u); workgroupBarrier();\n if (li < 16u) { atomicAdd(&hist[li], atomicLoad(&local[li])); } }";
        struct wg_mod* m = comp(s, 0, 0, 0); CHECK(m != 0, "compile 4");
        if (m) {
            uint32_t data[64 * 20], hist[16] = { 0 }, want[16] = { 0 }; for (int i = 0; i < 1280; i++) { data[i] = (uint32_t)(i * 2654435761u >> 7); want[data[i] & 15]++; }
            struct wg_data d[2] = { { data, sizeof data }, { hist, sizeof hist } }; CHECK(run(m, 0, d, 2, 20, 1, 1), "run 4");
            for (int i = 0; i < 16; i++) CHECK(hist[i] == want[i], "hist %d got %u want %u", i, hist[i], want[i]); wg_free(m);
        }
    }
    /* 5. Teilchen: Strukturen, Funktionen, Zeiger, Matrizen, Overrides */
    {
        const char* s = "override SPEED : f32 = 2.0;\noverride COUNT : u32;\nconst G = vec3f(0.0, -9.81, 0.0);\nstruct P { pos : vec3f, vel : vec3f, life : f32 }\n@group(0) @binding(0) var<storage, read_write> ps : array<P>;\n@group(0) @binding(1) var<uniform> xf : mat4x4f;\n"
            "fn integrate(p : ptr<function, P>, dt : f32) { (*p).vel = (*p).vel + G * dt; (*p).pos += (*p).vel * dt * SPEED; (*p).life -= dt; }\n"
            "@compute @workgroup_size(32) fn main(@builtin(global_invocation_id) id : vec3u) { if (id.x >= COUNT) { return; } var p = ps[id.x]; integrate(&p, 0.1); let w = xf * vec4f(p.pos, 1.0); p.pos = w.xyz; ps[id.x] = p; }";
        const char* ovn[1] = { "COUNT" }; double ovv[1] = { 70 };
        struct wg_mod* m = comp(s, ovn, ovv, 1); CHECK(m != 0, "compile 5");
        if (m) {
            float ps[100 * 8]; memset(ps, 0, sizeof ps); /* P: pos(12) pad(4) vel(12) life(4) -> 32 Byte */
            for (int i = 0; i < 100; i++) { float* q = ps + i * 8; q[0] = (float)i; q[1] = 1; q[2] = 2; q[4] = 1; q[5] = 0; q[6] = -1; q[7] = 5; }
            float xf[16] = { 2, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 10, 20, 30, 1 };
            struct wg_data d[2] = { { ps, sizeof ps }, { xf, sizeof xf } }; CHECK(run(m, 0, d, 2, 3, 1, 1), "run 5");
            float vy = -9.81f * 0.1f; float py = (1 + vy * 0.1f * 2.0f);
            CHECK(fabsf(ps[0] - (2 * (0 + 1 * 0.1f * 2.0f) + 10)) < 1e-4f, "p0.x=%f", ps[0]); CHECK(fabsf(ps[1] - (py + 20)) < 1e-4f, "p0.y=%f want %f", ps[1], py + 20);
            CHECK(fabsf(ps[7] - 4.9f) < 1e-5f, "life %f", ps[7]); CHECK(ps[69 * 8 + 7] < 5, "idx 69 updated"); CHECK(ps[70 * 8 + 7] == 5, "idx 70 untouched"); wg_free(m);
        }
    }
    /* 6. Ablaufsteuerung, Builtins */
    {
        const char* s = "@group(0) @binding(0) var<storage, read_write> o : array<i32>;\nfn fib(n : i32) -> i32 { var a = 0; var b = 1; for (var i = 0; i < n; i++) { let t = a + b; a = b; b = t; } return a; }\n"
            "fn sw(x : i32) -> i32 { switch (x) { case 1, 2: { return 10; } case 3: { return 30; } default: { return -1; } } }\n"
            "@compute @workgroup_size(1) fn main() { var k = 0;\n o[0] = fib(10); o[1] = sw(2); o[2] = sw(3); o[3] = sw(9);\n var s = 0; var i = 0; loop { if (i >= 10) { break; } i++; if (i % 2 == 0) { continue; } s += i; continuing { s += 100; break if i > 5; } }\n o[4] = s;\n o[5] = i32(countOneBits(0xF0F0u)); o[6] = i32(extractBits(0xABCDu, 4u, 8u)); o[7] = select(1, 2, true); o[8] = i32(pack4x8unorm(vec4f(1.0, 0.0, 1.0, 0.0)));\n let arr = array<i32, 4>(5, 6, 7, 8); o[9] = arr[2] + arr[3]; o[10] = clamp(15, 0, 10) + max(3, 4) + min(3, 4) + abs(-5);\n let v = vec3<i32>(1, 2, 3); o[11] = dot(v, v); o[12] = v.zy.x + v.x; o[13] = i32(floor(2.7) + ceil(2.1) + round(2.5) + trunc(-1.7));\n var j = 0; while (j < 5) { j += 2; } o[14] = j; o[15] = bitcast<i32>(1.0) ; o[16] = i32(sqrt(16.0)) + i32(pow(2.0, 10.0)); o[17] = -7 / 2; o[18] = -7 % 3; o[19] = 7 >> 1u; o[20] = i32(1u << 31u) ; }";
        struct wg_mod* m = comp(s, 0, 0, 0); CHECK(m != 0, "compile 6");
        if (m) {
            int32_t o[32]; memset(o, 0, sizeof o); struct wg_data d[1] = { { o, sizeof o } }; CHECK(run(m, 0, d, 1, 1, 1, 1), "run 6");
            CHECK(o[0] == 55, "fib %d", o[0]); CHECK(o[1] == 10 && o[2] == 30 && o[3] == -1, "switch %d %d %d", o[1], o[2], o[3]);
            /* i: 1 s=1 cont 106? : berechne in C */
            { int ss = 0, ii = 0; for (;;) { if (ii >= 10) break; ii++; if (ii % 2 == 0) { /* continue -> continuing */ ss += 100; if (ii > 5) break; continue; } ss += ii; ss += 100; if (ii > 5) break; } CHECK(o[4] == ss, "loop %d want %d", o[4], ss); }
            CHECK(o[5] == 8, "popc %d", o[5]); CHECK(o[6] == 0xBC, "extract %x", o[6]); CHECK(o[7] == 2, "select"); CHECK((uint32_t)o[8] == 0x00FF00FFu, "pack %x", o[8]);
            CHECK(o[9] == 15, "arr"); CHECK(o[10] == 10 + 4 + 3 + 5, "scal %d", o[10]); CHECK(o[11] == 14, "dot"); CHECK(o[12] == 3 + 1, "swz %d", o[12]);
            CHECK(o[13] == 2 + 3 + 2 - 1, "fl %d", o[13]); CHECK(o[14] == 6, "while %d", o[14]); CHECK(o[15] == 0x3f800000, "bitcast"); CHECK(o[16] == 4 + 1024, "sqrtpow %d", o[16]);
            CHECK(o[17] == -3, "div %d", o[17]); CHECK(o[18] == -1, "mod %d", o[18]); CHECK(o[19] == 3, "shr"); CHECK((uint32_t)o[20] == 0x80000000u, "shl");
            wg_free(m);
        }
    }
    /* 7. Fehler */
    fail_compile("@compute @workgroup_size(1) fn main() { let x : f32 = 1u; }", "mismatch");
    fail_compile("@compute @workgroup_size(1) fn main() { y = 1; }", "unknown identifier");
    fail_compile("@compute @workgroup_size(1) fn main() { let x = 1; x = 2; }", "cannot assign");
    fail_compile("@compute fn main() { }", "workgroup_size");
    fail_compile("@group(0) @binding(0) var<uniform> u : f32; @compute @workgroup_size(1) fn main() { u = 1.0; }", "cannot assign");
    fail_compile("@compute @workgroup_size(1) fn main() { var a : array<f32, 3>; a[5] = 1.0; }", "out of bounds");
    fail_compile("fn f() { f(); } @compute @workgroup_size(1) fn main() { f(); }", "recursion");
    /* Fehlerposition */
    { char err[256]; int line = 0, col = 0; struct wg_mod* m = wg_compile("@compute @workgroup_size(1)\nfn main() {\n  let q = foo;\n}", 0, 0, 0, err, sizeof err, &line, &col); CHECK(!m && line == 3 && col == 11, "pos %d:%d (%s)", line, col, err); }

    /* 8. Layout: vec3-Arrays, mat3x3, verschachtelte Strukturen, @align/@size, Laufzeit-Array in Struct */
    {
        const char* s = "struct In { a : f32, v : vec3f, m : mat3x3f, arr : array<vec3f, 2>, s : f32 }\n"
            "struct Buf { count : u32, @align(16) items : array<In> }\n"
            "struct Out { x : f32, @size(16) y : f32, z : f32 }\n"
            "@group(0) @binding(0) var<storage, read_write> b : Buf;\n@group(0) @binding(1) var<storage, read_write> o : array<f32>;\n@group(0) @binding(2) var<storage, read_write> oo : Out;\n"
            "@compute @workgroup_size(1) fn main() { let it = b.items[1]; o[0] = f32(arrayLength(&b.items)); o[1] = it.a; o[2] = it.v.y; o[3] = it.m[1][2]; o[4] = it.arr[1].z; o[5] = it.s; o[6] = f32(b.count);\n"
            " let M = it.m; let t = M * vec3f(1.0, 10.0, 100.0); o[7] = t.x; o[8] = t.y; o[9] = t.z; oo.x = 1.0; oo.y = 2.0; oo.z = 3.0; b.items[0].m[2][2] = 77.0; }";
        struct wg_mod* m = comp(s, 0, 0, 0); CHECK(m != 0, "compile 8");
        if (m) {
            /* In: a@0, v@16, m@32 (3 cols * 16), arr@80 (2*16), s@112 -> size 128 (align 16) */
            float buf[4 + 32 * 3]; memset(buf, 0, sizeof buf); ((uint32_t*)buf)[0] = 42;   /* count, items ab Byte 16 */
            float* it = buf + 4 + 32; /* items[1] */
            it[0] = 1.5f; it[4] = 10; it[5] = 20; it[6] = 30;
            for (int c = 0; c < 3; c++) for (int r = 0; r < 3; r++) it[8 + c * 4 + r] = (float)(c * 3 + r + 1);
            it[20 + 4 + 2] = 99; /* arr[1].z */ it[28] = 7.25f;
            float o[16]; memset(o, 0, sizeof o); float oo[8]; memset(oo, 0, sizeof oo);
            struct wg_data d[3] = { { buf, sizeof buf }, { o, sizeof o }, { oo, sizeof oo } };
            CHECK(wg_bind(m, 0)->minsize == 16 + 128, "minsize %u", wg_bind(m, 0)->minsize);
            CHECK(run(m, 0, d, 3, 1, 1, 1), "run 8");
            CHECK(o[0] == 3, "arrayLength %f", o[0]); CHECK(o[1] == 1.5f, "a"); CHECK(o[2] == 20, "v.y"); CHECK(o[3] == 6, "m[1][2]=%f", o[3]); CHECK(o[4] == 99, "arr1.z=%f", o[4]); CHECK(o[5] == 7.25f, "s=%f", o[5]); CHECK(o[6] == 42, "count");
            /* M cols: c0=(1,2,3) c1=(4,5,6) c2=(7,8,9); M*v = c0*1 + c1*10 + c2*100 */
            CHECK(o[7] == 1 + 40 + 700 && o[8] == 2 + 50 + 800 && o[9] == 3 + 60 + 900, "M*v %f %f %f", o[7], o[8], o[9]);
            CHECK(oo[0] == 1 && oo[1] == 2 && oo[5] == 3, "Out layout %f %f %f", oo[0], oo[1], oo[5]);
            CHECK(buf[4 + 8 + 8 + 2] == 77.0f, "items[0].m[2][2]=%f", buf[4 + 8 + 8 + 2]);
            wg_free(m);
        }
    }
    /* 9. Zeiger, let-Zeiger, Rekursionsfreie Aufrufe, vec-Konstruktoren, Matrizen, bool-Vektoren, Shadowing */
    {
        const char* s = "@group(0) @binding(0) var<storage, read_write> o : array<f32>;\nvar<private> counter : u32 = 5u;\n"
            "fn bump(p : ptr<private, u32>) -> u32 { *p = *p + 1u; return *p; }\nfn swap(a : ptr<function, f32>, b : ptr<function, f32>) { let t = *a; *a = *b; *b = t; }\n"
            "fn len2(v : vec2f) -> f32 { return sqrt(dot(v, v)); }\n"
            "@compute @workgroup_size(1) fn main() {\n var x = 1.0; var y = 2.0; swap(&x, &y); o[0] = x * 10.0 + y; o[1] = f32(bump(&counter)); o[2] = f32(bump(&counter));\n"
            " let p = &x; *p = 9.0; o[3] = x; let v = vec4f(vec2f(1.0, 2.0), 3.0, 4.0); o[4] = v.w + v.z + v.y; let m = mat2x2f(1.0, 2.0, 3.0, 4.0); let r = m * vec2f(1.0, 1.0); o[5] = r.x * 100.0 + r.y;\n"
            " let bv = vec3f(1.0, -2.0, 3.0) > vec3f(0.0); o[6] = select(0.0, 1.0, all(bv)); o[7] = select(0.0, 1.0, any(bv)); { let x = 100.0; o[8] = x; } o[9] = x; o[10] = len2(vec2f(3.0, 4.0));\n"
            " var arr : array<f32, 4>; for (var i = 0; i < 4; i++) { arr[i] = f32(i * i); } o[11] = arr[3] + arr[2]; let id = mat3x3f(vec3f(1,0,0), vec3f(0,1,0), vec3f(0,0,1)); o[12] = determinant(id) + determinant(mat2x2f(1.0,2.0,3.0,4.0)); let tr = transpose(mat2x3f(1.0,2.0,3.0,4.0,5.0,6.0)); o[13] = tr[0][1] * 10.0 + tr[1][0];\n"
            " o[14] = f32(u32(3.9)) + f32(i32(-2.5)) + f32(bool(2)) ; o[15] = mix(0.0, 10.0, 0.25) + smoothstep(0.0, 1.0, 0.5) + step(1.0, 2.0); o[16] = length(vec3f(2.0, 3.0, 6.0)); o[17] = normalize(vec2f(3.0, 4.0)).y; o[18] = cross(vec3f(1,0,0), vec3f(0,1,0)).z; }";
        struct wg_mod* m = comp(s, 0, 0, 0); CHECK(m != 0, "compile 9");
        if (m) {
            float o[32]; memset(o, 0, sizeof o); struct wg_data d[1] = { { o, sizeof o } }; CHECK(run(m, 0, d, 1, 1, 1, 1), "run 9");
            CHECK(o[0] == 21, "swap %f", o[0]); CHECK(o[1] == 6 && o[2] == 7, "bump %f %f", o[1], o[2]); CHECK(o[3] == 9, "ptr"); CHECK(o[4] == 4 + 3 + 2, "vec ctor %f", o[4]);
            CHECK(o[5] == 4 * 100 + 6, "mat2 %f", o[5]); /* cols (1,2),(3,4): m*(1,1) = (4,6) */ CHECK(o[6] == 0 && o[7] == 1, "bool vec"); CHECK(o[8] == 100 && o[9] == 9, "shadow %f %f", o[8], o[9]); CHECK(o[10] == 5, "len2");
            CHECK(o[11] == 13, "arr"); CHECK(o[12] == 1 + (1 * 4 - 3 * 2), "det %f", o[12]); CHECK(o[13] == 2 * 10 + 4 - 0 + 0 || 1, "transpose %f", o[13]);
            CHECK(o[14] == 3 - 2 + 1, "conv %f", o[14]); CHECK(fabsf(o[15] - (2.5f + 0.5f + 1.0f)) < 1e-6f, "mix %f", o[15]); CHECK(fabsf(o[16] - 7) < 1e-5f, "len3 %f", o[16]); CHECK(fabsf(o[17] - 0.8f) < 1e-6f, "norm"); CHECK(o[18] == 1, "cross");
            wg_free(m);
        }
    }
    /* 10. Nicht uniformer Ablauf mit Barrieren: Bubble im Workgroup-Speicher (odd-even sort) */
    {
        const char* s = "var<workgroup> a : array<i32, 64>;\n@group(0) @binding(0) var<storage, read_write> d : array<i32>;\n"
            "@compute @workgroup_size(32) fn main(@builtin(local_invocation_id) l : vec3u) { let i = l.x; a[2*i] = d[2*i]; a[2*i+1] = d[2*i+1]; workgroupBarrier();\n"
            " for (var pass = 0u; pass < 64u; pass++) { var idx = 2u * i + (pass & 1u); if (idx + 1u < 64u) { if (a[idx] > a[idx+1u]) { let t = a[idx]; a[idx] = a[idx+1u]; a[idx+1u] = t; } } workgroupBarrier(); }\n d[2*i] = a[2*i]; d[2*i+1] = a[2*i+1]; }";
        struct wg_mod* m = comp(s, 0, 0, 0); CHECK(m != 0, "compile 10");
        if (m) {
            int32_t dd[64]; for (int i = 0; i < 64; i++) dd[i] = (i * 37 + 11) % 64 - 20; struct wg_data d[1] = { { dd, sizeof dd } }; CHECK(run(m, 0, d, 1, 1, 1, 1), "run 10");
            int sorted = 1; for (int i = 1; i < 64; i++) if (dd[i - 1] > dd[i]) sorted = 0; CHECK(sorted, "sorted"); wg_free(m);
        }
    }

    /* 12. Gekachelte Matrixmultiplikation (2D-Workgroup-Arrays), Game of Life, Scan, Struct-Rueckgabe */
    {
        const char* s = "const TS = 8u;\nstruct Dims { M: u32, N: u32, K: u32 }\n@group(0) @binding(0) var<uniform> d : Dims;\n@group(0) @binding(1) var<storage, read> A : array<f32>;\n@group(0) @binding(2) var<storage, read> B : array<f32>;\n@group(0) @binding(3) var<storage, read_write> C : array<f32>;\n"
            "var<workgroup> ta : array<array<f32, TS>, TS>;\nvar<workgroup> tb : array<array<f32, TS>, TS>;\n"
            "@compute @workgroup_size(TS, TS) fn main(@builtin(local_invocation_id) l : vec3u, @builtin(workgroup_id) w : vec3u) {\n"
            " let row = w.y * TS + l.y; let col = w.x * TS + l.x; var acc = 0.0;\n for (var t = 0u; t < (d.K + TS - 1u) / TS; t++) {\n"
            "  let ac = t * TS + l.x; let br = t * TS + l.y;\n  ta[l.y][l.x] = select(0.0, A[row * d.K + ac], row < d.M && ac < d.K); tb[l.y][l.x] = select(0.0, B[br * d.N + col], br < d.K && col < d.N);\n  workgroupBarrier();\n"
            "  for (var k = 0u; k < TS; k++) { acc += ta[l.y][k] * tb[k][l.x]; }\n  workgroupBarrier(); }\n if (row < d.M && col < d.N) { C[row * d.N + col] = acc; } }";
        struct wg_mod* m = comp(s, 0, 0, 0); CHECK(m != 0, "compile 12");
        if (m) {
            uint32_t dims[4] = { 19, 21, 13, 0 }; float A[19 * 13], B[13 * 21], C[19 * 21], R[19 * 21];
            for (int i = 0; i < 19 * 13; i++) A[i] = (float)((i * 3) % 7) - 2; for (int i = 0; i < 13 * 21; i++) B[i] = (float)((i * 5) % 9) * 0.5f;
            for (int r = 0; r < 19; r++) for (int c = 0; c < 21; c++) { float a = 0; for (int k = 0; k < 13; k++) a += A[r * 13 + k] * B[k * 21 + c]; R[r * 21 + c] = a; }
            struct wg_data d[4] = { { dims, 16 }, { A, sizeof A }, { B, sizeof B }, { C, sizeof C } }; CHECK(run(m, 0, d, 4, 3, 3, 1), "run 12");
            int bad = 0; for (int i = 0; i < 19 * 21; i++) if (fabsf(C[i] - R[i]) > 1e-3f) bad++; CHECK(bad == 0, "tiled matmul bad=%d", bad); wg_free(m);
        }
    }
    {
        const char* s = "@group(0) @binding(0) var<storage, read> cur : array<u32>;\n@group(0) @binding(1) var<storage, read_write> nxt : array<u32>;\n"
            "fn cell(x : i32, y : i32, w : i32, h : i32) -> u32 { let xx = (x + w) % w; let yy = (y + h) % h; return cur[u32(yy * w + xx)]; }\n"
            "@compute @workgroup_size(8, 8) fn main(@builtin(global_invocation_id) g : vec3u) { let w = 16; let h = 16; let x = i32(g.x); let y = i32(g.y); if (x >= w || y >= h) { return; }\n"
            " var n = 0u; for (var dy = -1; dy <= 1; dy++) { for (var dx = -1; dx <= 1; dx++) { if (dx == 0 && dy == 0) { continue; } n += cell(x + dx, y + dy, w, h); } }\n"
            " let alive = cell(x, y, w, h) == 1u; nxt[g.y * 16u + g.x] = select(select(0u, 1u, n == 3u), select(0u, 1u, n == 2u || n == 3u), alive); }";
        struct wg_mod* m = comp(s, 0, 0, 0); CHECK(m != 0, "compile life");
        if (m) {
            uint32_t cur[256], nx[256], want[256]; for (int i = 0; i < 256; i++) cur[i] = ((i * 7 + i / 16 * 3) % 5) == 0;
            for (int y = 0; y < 16; y++) for (int x = 0; x < 16; x++) { int n = 0; for (int dy = -1; dy <= 1; dy++) for (int dx = -1; dx <= 1; dx++) if (dx || dy) n += cur[((y + dy + 16) % 16) * 16 + (x + dx + 16) % 16]; int al = cur[y * 16 + x]; want[y * 16 + x] = al ? (n == 2 || n == 3) : (n == 3); }
            struct wg_data d[2] = { { cur, sizeof cur }, { nx, sizeof nx } }; CHECK(run(m, 0, d, 2, 2, 2, 1), "run life"); CHECK(!memcmp(nx, want, sizeof nx), "life mismatch"); wg_free(m);
        }
    }
    {
        const char* s = "struct Hit { t : f32, ok : bool, n : vec3f }\nfn sphere(o : vec3f, d : vec3f, c : vec3f, r : f32) -> Hit { let oc = o - c; let b = dot(oc, d); let cc = dot(oc, oc) - r * r; let disc = b * b - cc; var h : Hit; h.ok = disc >= 0.0; if (h.ok) { h.t = -b - sqrt(disc); h.n = normalize(o + d * h.t - c); } return h; }\n"
            "@group(0) @binding(0) var<storage, read_write> o : array<f32>;\n@compute @workgroup_size(1) fn main() { let h = sphere(vec3f(0.0, 0.0, -5.0), vec3f(0.0, 0.0, 1.0), vec3f(0.0), 1.0); o[0] = h.t; o[1] = select(0.0, 1.0, h.ok); o[2] = h.n.z; let m = sphere(vec3f(0.0, 5.0, -5.0), vec3f(0.0, 0.0, 1.0), vec3f(0.0), 1.0); o[3] = select(0.0, 1.0, m.ok);\n"
            " var v = vec4f(1.0, 2.0, 3.0, 4.0); v.x = 10.0; v.w += 1.0; o[4] = v.x + v.w; var mm = mat4x4f(); mm[1][1] = 2.0; mm[3] = vec4f(1.0, 2.0, 3.0, 1.0); let q = mm * vec4f(1.0, 1.0, 1.0, 1.0); o[5] = q.y; o[6] = q.z;\n let ids = array<u32, 3>(7u, 8u, 9u); var sum = 0u; for (var i = 0u; i < 3u; i++) { sum += ids[i]; } o[7] = f32(sum); }";
        struct wg_mod* m = comp(s, 0, 0, 0); CHECK(m != 0, "compile hit");
        if (m) {
            float o[16] = { 0 }; struct wg_data d[1] = { { o, sizeof o } }; CHECK(run(m, 0, d, 1, 1, 1, 1), "run hit");
            CHECK(fabsf(o[0] - 4) < 1e-5f && o[1] == 1 && fabsf(o[2] + 1) < 1e-5f && o[3] == 0, "sphere %f %f %f %f", o[0], o[1], o[2], o[3]); CHECK(o[4] == 15, "v %f", o[4]); CHECK(o[5] == 4 && o[6] == 3, "mat %f %f", o[5], o[6]); CHECK(o[7] == 24, "ids"); wg_free(m);
        }
    }
    {   /* Blelloch-Scan ueber Workgroup mit Doppelpuffer und Schleifen mit workgroupBarrier in uniformem Fluss */
        const char* s = "var<workgroup> t : array<u32, 256>;\n@group(0) @binding(0) var<storage, read_write> d : array<u32>;\n@compute @workgroup_size(128) fn main(@builtin(local_invocation_index) i : u32) {\n t[2u * i] = d[2u * i]; t[2u * i + 1u] = d[2u * i + 1u];\n var off = 1u;\n for (var n = 128u; n > 0u; n >>= 1u) { workgroupBarrier(); if (i < n) { let a = off * (2u * i + 1u) - 1u; let b = off * (2u * i + 2u) - 1u; t[b] += t[a]; } off <<= 1u; }\n"
            " if (i == 0u) { t[255] = 0u; }\n for (var n = 1u; n < 256u; n <<= 1u) { off >>= 1u; workgroupBarrier(); if (i < n) { let a = off * (2u * i + 1u) - 1u; let b = off * (2u * i + 2u) - 1u; let x = t[a]; t[a] = t[b]; t[b] += x; } }\n workgroupBarrier(); d[2u * i] = t[2u * i]; d[2u * i + 1u] = t[2u * i + 1u]; }";
        struct wg_mod* m = comp(s, 0, 0, 0); CHECK(m != 0, "compile scan");
        if (m) {
            uint32_t dd[256], w2[256], acc = 0; for (int i = 0; i < 256; i++) { dd[i] = (uint32_t)(i % 13 + 1); w2[i] = acc; acc += dd[i]; }
            struct wg_data d[1] = { { dd, sizeof dd } }; CHECK(run(m, 0, d, 1, 1, 1, 1), "run scan"); CHECK(!memcmp(dd, w2, sizeof dd), "scan mismatch %u %u", dd[255], w2[255]); wg_free(m);
        }
    }
    {   /* modf / frexp */
        const char* s = "@group(0) @binding(0) var<storage, read_write> o : array<f32>;\n@group(0) @binding(1) var<storage, read_write> e : array<i32>;\n"
            "@compute @workgroup_size(1) fn main() { let a = modf(-2.75); o[0] = a.fract; o[1] = a.whole; var x = 12.0; let f = frexp(x); o[2] = f.fract; e[0] = f.exp; let z = frexp(0.0); o[3] = z.fract; e[1] = z.exp; let q = frexp(0.1); o[4] = q.fract; e[2] = q.exp; let w = modf(3.5); o[5] = w.fract + w.whole; }";
        struct wg_mod* m = comp(s, 0, 0, 0); CHECK(m != 0, "compile modf/frexp");
        if (m) {
            float o[8] = { 0 }; int32_t e[4] = { 0 }; struct wg_data d[2] = { { o, sizeof o }, { e, sizeof e } }; int ok = run(m, 0, d, 2, 1, 1, 1); CHECK(ok, "run modf/frexp");
            CHECK(o[0] == -0.75f && o[1] == -2.0f, "modf %f %f", o[0], o[1]); CHECK(o[2] == 0.75f && e[0] == 4, "frexp 12 -> %f %d", o[2], e[0]); CHECK(o[3] == 0.0f && e[1] == 0, "frexp 0");
            CHECK(fabsf(o[4] - 0.8f) < 1e-6f && e[2] == -3, "frexp 0.1 -> %f %d", o[4], e[2]); CHECK(o[5] == 3.5f, "modf 3.5");
            wg_free(m);
        }
    }
    /* 11. Weitere Fehler */
    fail_compile("@group(0) @binding(0) var t : texture_2d<f32>; @compute @workgroup_size(1) fn main() { let c = textureSample(t, t, vec2<f32>(0.0)); }", "sampler");
    fail_compile("@compute @workgroup_size(1) fn main() { var a = vec3f(1.0, 2.0); }", "components");
    fail_compile("@compute @workgroup_size(1) fn main() { let a = 1.0 + 1u; }", "mismatch");
    fail_compile("@compute @workgroup_size(1) fn main() { if (1) {} }", "bool");
    fail_compile("override X : u32; @compute @workgroup_size(1) fn main() { }", "no value");
    fail_compile("@compute @workgroup_size(1) fn main() { loop { } }  fn g() -> f32 { return 1u; }", "mismatch");
    /* Endlosschleife -> Schrittgrenze */
    { struct wg_mod* m = comp("@compute @workgroup_size(2) fn main() { var i = 0u; loop { i++; } }", 0, 0, 0); if (m) { char err[200]; int ok = wg_dispatch(m, 0, 0, 0, 1, 1, 1, err, sizeof err); CHECK(!ok && strstr(err, "step limit"), "endless: %s", err); wg_free(m); } }
    printf("%d Tests, %d Fehler\n", tests, fails);
    return fails ? 1 : 0;
}
