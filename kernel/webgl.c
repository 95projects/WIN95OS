/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
/* WebGL 1.0 und 2.0 als Software-Rasterizer (siehe webgl.h). Alles selbst geschrieben. */
#include "webgl.h"
#include "glsl.h"
#include "par.h"
#include <stdlib.h>
#include <string.h>

/* ═══════════════ GL-Konstanten ═══════════════ */
#define GL_DEPTH_BUFFER_BIT 0x100
#define GL_STENCIL_BUFFER_BIT 0x400
#define GL_COLOR_BUFFER_BIT 0x4000
#define GL_POINTS 0
#define GL_LINES 1
#define GL_LINE_LOOP 2
#define GL_LINE_STRIP 3
#define GL_TRIANGLES 4
#define GL_TRIANGLE_STRIP 5
#define GL_TRIANGLE_FAN 6
#define GL_NEVER 0x200
#define GL_LESS 0x201
#define GL_EQUAL 0x202
#define GL_LEQUAL 0x203
#define GL_GREATER 0x204
#define GL_NOTEQUAL 0x205
#define GL_GEQUAL 0x206
#define GL_ALWAYS 0x207
#define GL_ZERO 0
#define GL_ONE 1
#define GL_NONE 0
#define GL_SRC_COLOR 0x300
#define GL_ONE_MINUS_SRC_COLOR 0x301
#define GL_SRC_ALPHA 0x302
#define GL_ONE_MINUS_SRC_ALPHA 0x303
#define GL_DST_ALPHA 0x304
#define GL_ONE_MINUS_DST_ALPHA 0x305
#define GL_DST_COLOR 0x306
#define GL_ONE_MINUS_DST_COLOR 0x307
#define GL_SRC_ALPHA_SATURATE 0x308
#define GL_CONSTANT_COLOR 0x8001
#define GL_ONE_MINUS_CONSTANT_COLOR 0x8002
#define GL_CONSTANT_ALPHA 0x8003
#define GL_ONE_MINUS_CONSTANT_ALPHA 0x8004
#define GL_FUNC_ADD 0x8006
#define GL_MIN 0x8007
#define GL_MAX 0x8008
#define GL_FUNC_SUBTRACT 0x800A
#define GL_FUNC_REVERSE_SUBTRACT 0x800B
#define GL_FRONT 0x404
#define GL_BACK 0x405
#define GL_FRONT_AND_BACK 0x408
#define GL_CW 0x900
#define GL_CCW 0x901
#define GL_CULL_FACE 0xB44
#define GL_BLEND 0xBE2
#define GL_DEPTH_TEST 0xB71
#define GL_STENCIL_TEST 0xB90
#define GL_SCISSOR_TEST 0xC11
#define GL_POLYGON_OFFSET_FILL 0x8037
#define GL_DITHER 0xBD0
#define GL_SAMPLE_COVERAGE 0x80A0
#define GL_SAMPLE_ALPHA_TO_COVERAGE 0x809E
#define GL_RASTERIZER_DISCARD 0xC89
#define GL_KEEP 0x1E00
#define GL_REPLACE 0x1E01
#define GL_INCR 0x1E02
#define GL_DECR 0x1E03
#define GL_INVERT 0x150A
#define GL_INCR_WRAP 0x8507
#define GL_DECR_WRAP 0x8508
#define GL_BYTE 0x1400
#define GL_UNSIGNED_BYTE 0x1401
#define GL_SHORT 0x1402
#define GL_UNSIGNED_SHORT 0x1403
#define GL_INT 0x1404
#define GL_UNSIGNED_INT 0x1405
#define GL_FLOAT 0x1406
#define GL_HALF_FLOAT 0x140B
#define GL_HALF_FLOAT_OES 0x8D61
#define GL_INT_2_10_10_10_REV 0x8D9F
#define GL_UNSIGNED_INT_2_10_10_10_REV 0x8368
#define GL_UNSIGNED_INT_10F_11F_11F_REV 0x8C3B
#define GL_UNSIGNED_INT_5_9_9_9_REV 0x8C3E
#define GL_UNSIGNED_INT_24_8 0x84FA
#define GL_FLOAT_32_UNSIGNED_INT_24_8_REV 0x8DAD
#define GL_ARRAY_BUFFER 0x8892
#define GL_ELEMENT_ARRAY_BUFFER 0x8893
#define GL_COPY_READ_BUFFER 0x8F36
#define GL_COPY_WRITE_BUFFER 0x8F37
#define GL_PIXEL_PACK_BUFFER 0x88EB
#define GL_PIXEL_UNPACK_BUFFER 0x88EC
#define GL_TRANSFORM_FEEDBACK_BUFFER 0x8C8E
#define GL_UNIFORM_BUFFER 0x8A11
#define GL_TEXTURE_2D 0xDE1
#define GL_TEXTURE_3D 0x806F
#define GL_TEXTURE_2D_ARRAY 0x8C1A
#define GL_TEXTURE_CUBE_MAP 0x8513
#define GL_TEXTURE_CUBE_MAP_POSITIVE_X 0x8515
#define GL_TEXTURE_MAG_FILTER 0x2800
#define GL_TEXTURE_MIN_FILTER 0x2801
#define GL_TEXTURE_WRAP_S 0x2802
#define GL_TEXTURE_WRAP_T 0x2803
#define GL_TEXTURE_WRAP_R 0x8072
#define GL_TEXTURE_BASE_LEVEL 0x813C
#define GL_TEXTURE_MAX_LEVEL 0x813D
#define GL_TEXTURE_MIN_LOD 0x813A
#define GL_TEXTURE_MAX_LOD 0x813B
#define GL_TEXTURE_LOD_BIAS 0x8501
#define GL_TEXTURE_COMPARE_MODE 0x884C
#define GL_TEXTURE_COMPARE_FUNC 0x884D
#define GL_TEXTURE_IMMUTABLE_FORMAT 0x912F
#define GL_TEXTURE_IMMUTABLE_LEVELS 0x82DF
#define GL_TEXTURE_MAX_ANISOTROPY 0x84FE
#define GL_COMPARE_REF_TO_TEXTURE 0x884E
#define GL_NEAREST 0x2600
#define GL_LINEAR 0x2601
#define GL_NEAREST_MIPMAP_NEAREST 0x2700
#define GL_LINEAR_MIPMAP_NEAREST 0x2701
#define GL_NEAREST_MIPMAP_LINEAR 0x2702
#define GL_LINEAR_MIPMAP_LINEAR 0x2703
#define GL_REPEAT 0x2901
#define GL_CLAMP_TO_EDGE 0x812F
#define GL_MIRRORED_REPEAT 0x8370
#define GL_ALPHA 0x1906
#define GL_RGB 0x1907
#define GL_RGBA 0x1908
#define GL_LUMINANCE 0x1909
#define GL_LUMINANCE_ALPHA 0x190A
#define GL_RED 0x1903
#define GL_RG 0x8227
#define GL_RED_INTEGER 0x8D94
#define GL_RG_INTEGER 0x8228
#define GL_RGB_INTEGER 0x8D98
#define GL_RGBA_INTEGER 0x8D99
#define GL_DEPTH_COMPONENT 0x1902
#define GL_UNSIGNED_SHORT_4_4_4_4 0x8033
#define GL_UNSIGNED_SHORT_5_5_5_1 0x8034
#define GL_UNSIGNED_SHORT_5_6_5 0x8363
#define GL_FRAMEBUFFER 0x8D40
#define GL_RENDERBUFFER 0x8D41
#define GL_READ_FRAMEBUFFER 0x8CA8
#define GL_DRAW_FRAMEBUFFER 0x8CA9
#define GL_COLOR_ATTACHMENT0 0x8CE0
#define GL_DEPTH_ATTACHMENT 0x8D00
#define GL_STENCIL_ATTACHMENT 0x8D20
#define GL_DEPTH_STENCIL_ATTACHMENT 0x821A
#define GL_COLOR 0x1800
#define GL_DEPTH 0x1801
#define GL_STENCIL 0x1802
#define GL_DEPTH_STENCIL 0x84F9
#define GL_RGBA4 0x8056
#define GL_RGB5_A1 0x8057
#define GL_RGB565 0x8D62
#define GL_FRAMEBUFFER_COMPLETE 0x8CD5
#define GL_FRAMEBUFFER_INCOMPLETE_ATTACHMENT 0x8CD6
#define GL_FRAMEBUFFER_INCOMPLETE_MISSING_ATTACHMENT 0x8CD7
#define GL_FRAMEBUFFER_INCOMPLETE_DIMENSIONS 0x8CD9
#define GL_FRAMEBUFFER_UNSUPPORTED 0x8CDD
#define GL_FRAMEBUFFER_INCOMPLETE_MULTISAMPLE 0x8D56
#define GL_INVALID_ENUM 0x500
#define GL_INVALID_VALUE 0x501
#define GL_INVALID_OPERATION 0x502
#define GL_OUT_OF_MEMORY 0x505
#define GL_INVALID_FRAMEBUFFER_OPERATION 0x506
#define GL_UNPACK_ALIGNMENT 0xCF5
#define GL_PACK_ALIGNMENT 0xD05
#define GL_UNPACK_ROW_LENGTH 0xCF2
#define GL_UNPACK_SKIP_ROWS 0xCF3
#define GL_UNPACK_SKIP_PIXELS 0xCF4
#define GL_UNPACK_SKIP_IMAGES 0x806D
#define GL_UNPACK_IMAGE_HEIGHT 0x806E
#define GL_PACK_ROW_LENGTH 0xD02
#define GL_PACK_SKIP_ROWS 0xD03
#define GL_PACK_SKIP_PIXELS 0xD04
#define GL_UNPACK_FLIP_Y_WEBGL 0x9240
#define GL_UNPACK_PREMULTIPLY_ALPHA_WEBGL 0x9241
#define GL_UNPACK_COLORSPACE_CONVERSION_WEBGL 0x9243
#define GL_VERTEX_SHADER 0x8B31
#define GL_FRAGMENT_SHADER 0x8B30
#define GL_COMPILE_STATUS 0x8B81
#define GL_LINK_STATUS 0x8B82
#define GL_DELETE_STATUS 0x8B80
#define GL_VALIDATE_STATUS 0x8B83
#define GL_ATTACHED_SHADERS 0x8B85
#define GL_ACTIVE_UNIFORMS 0x8B86
#define GL_ACTIVE_ATTRIBUTES 0x8B89
#define GL_SHADER_TYPE 0x8B4F
#define GL_ACTIVE_UNIFORM_BLOCKS 0x8A36
#define GL_TRANSFORM_FEEDBACK_BUFFER_MODE 0x8C7F
#define GL_TRANSFORM_FEEDBACK_VARYINGS 0x8C83
#define GL_INTERLEAVED_ATTRIBS 0x8C8C
#define GL_SEPARATE_ATTRIBS 0x8C8D
#define GL_ANY_SAMPLES_PASSED 0x8C2F
#define GL_ANY_SAMPLES_PASSED_CONSERVATIVE 0x8D6A
#define GL_TRANSFORM_FEEDBACK_PRIMITIVES_WRITTEN 0x8C88
#define GL_QUERY_RESULT 0x8866
#define GL_QUERY_RESULT_AVAILABLE 0x8867
#define GL_CURRENT_QUERY 0x8865

#define MAXTEXLV 14
#define MAXTEXSIZE 4096
#define MAXTEX3D 256
#define MAXLAYERS 256
#define MAXUNITS 16
#define MAXATTR 16
#define MAXDRAW 4
#define MAXUBO 24
#define MAXTFB 16
#define TEXBYTES_MAX (192L * 1024 * 1024)

/* ═══════════════ Hilfen ═══════════════ */
struct tv { union { float f[4]; int32_t i[4]; uint32_t u[4]; }; };        /* ein Texel/Pixelwert in kanonischer Form */
static float fclamp01(float v) { return v < 0 ? 0 : v > 1 ? 1 : v; }
static float fmin_(float a, float b) { return a < b ? a : b; }
static float fmax_(float a, float b) { return a > b ? a : b; }
static int ist_pot(int v) { return v > 0 && (v & (v - 1)) == 0; }
static int imax_(int a, int b) { return a > b ? a : b; }
static int imin_(int a, int b) { return a < b ? a : b; }
static int iclamp(int v, int lo, int hi) { return v < lo ? lo : v > hi ? hi : v; }
static int is_nan_(float v) { return v != v; }

static float g_s2l[256]; static int g_s2l_ok;
static float srgb_dekodieren(uint8_t b) {
    if (!g_s2l_ok) {
        for (int i = 0; i < 256; i++) { float c = i / 255.0f; g_s2l[i] = c <= 0.04045f ? c / 12.92f : gm_pow((c + 0.055f) / 1.055f, 2.4f); }
        g_s2l_ok = 1;
    }
    return g_s2l[b];
}
static float lin2srgb(float v) { v = fclamp01(v); return v <= 0.0031308f ? 12.92f * v : 1.055f * gm_pow(v, 1.0f / 2.4f) - 0.055f; }

/* ═══════════════ Formate ═══════════════ */
enum { K_U8, K_F, K_I, K_U, K_D };
#define FL_SRGB 1
#define FL_SNORM 2
#define FL_HALF 4
#define FL_SIGN 8
#define FL_REND 16        /* als Farbziel verwendbar */
#define FL_LEG 32         /* Altformat (Luminance/Alpha) */
#define FL_CLAMP01 64     /* Festkomma 0..1 (auch fuer Gleitkomma-Speicher mit Quantisierung) */
struct fmt { int ifmt; uint8_t kind, nch; uint8_t bits[4]; uint8_t sp; uint8_t fl; int base; };
/* sp: 1 = R11F_G11F_B10F, 2 = RGB9_E5, 3 = RGB10_A2, 4 = RGB10_A2UI */
#define GL_R8 0x8229
#define GL_RG8 0x822B
#define GL_RGB8 0x8051
#define GL_RGBA8 0x8058
#define GL_SRGB8 0x8C41
#define GL_SRGB8_ALPHA8 0x8C43
#define GL_R8_SNORM 0x8F94
#define GL_RG8_SNORM 0x8F95
#define GL_RGB8_SNORM 0x8F96
#define GL_RGBA8_SNORM 0x8F97
#define GL_RGB10_A2 0x8059
#define GL_RGB10_A2UI 0x906F
#define GL_R16F 0x822D
#define GL_RG16F 0x822F
#define GL_RGB16F 0x881B
#define GL_RGBA16F 0x881A
#define GL_R32F 0x822E
#define GL_RG32F 0x8230
#define GL_RGB32F 0x8815
#define GL_RGBA32F 0x8814
#define GL_R11F_G11F_B10F 0x8C3A
#define GL_RGB9_E5 0x8C3D
#define GL_DEPTH_COMPONENT16 0x81A5
#define GL_DEPTH_COMPONENT24 0x81A6
#define GL_DEPTH_COMPONENT32F 0x8CAC
#define GL_DEPTH24_STENCIL8 0x88F0
#define GL_DEPTH32F_STENCIL8 0x8CAD
#define GL_STENCIL_INDEX8 0x8D48

#define FU8(id, n, b0, b1, b2, b3, fl, base) { id, K_U8, n, { b0, b1, b2, b3 }, 0, fl, base }
#define FFL(id, n, sp, fl, base) { id, K_F, n, { 32, 32, 32, 32 }, sp, fl, base }
#define FIN(id, n, b, fl, base) { id, K_I, n, { b, b, b, b }, 0, (uint8_t)((fl) | FL_SIGN), base }
#define FUI(id, n, b, fl, base) { id, K_U, n, { b, b, b, b }, 0, fl, base }
static const struct fmt g_fmts[] = {
    FU8(GL_R8, 1, 8, 8, 8, 8, FL_REND | FL_CLAMP01, GL_RED), FU8(GL_RG8, 2, 8, 8, 8, 8, FL_REND | FL_CLAMP01, GL_RG),
    FU8(GL_RGB8, 3, 8, 8, 8, 8, FL_REND | FL_CLAMP01, GL_RGB), FU8(GL_RGBA8, 4, 8, 8, 8, 8, FL_REND | FL_CLAMP01, GL_RGBA),
    FU8(GL_SRGB8, 3, 8, 8, 8, 8, FL_SRGB | FL_CLAMP01, GL_RGB), FU8(GL_SRGB8_ALPHA8, 4, 8, 8, 8, 8, FL_SRGB | FL_REND | FL_CLAMP01, GL_RGBA),
    FU8(GL_RGB565, 3, 5, 6, 5, 8, FL_REND | FL_CLAMP01, GL_RGB), FU8(GL_RGBA4, 4, 4, 4, 4, 4, FL_REND | FL_CLAMP01, GL_RGBA), FU8(GL_RGB5_A1, 4, 5, 5, 5, 1, FL_REND | FL_CLAMP01, GL_RGBA),
    FU8(GL_LUMINANCE, 4, 8, 8, 8, 8, FL_LEG | FL_CLAMP01, GL_LUMINANCE), FU8(GL_LUMINANCE_ALPHA, 4, 8, 8, 8, 8, FL_LEG | FL_CLAMP01, GL_LUMINANCE_ALPHA), FU8(GL_ALPHA, 4, 8, 8, 8, 8, FL_LEG | FL_CLAMP01, GL_ALPHA),
    FFL(GL_R16F, 1, 0, FL_HALF | FL_REND, GL_RED), FFL(GL_RG16F, 2, 0, FL_HALF | FL_REND, GL_RG), FFL(GL_RGB16F, 3, 0, FL_HALF, GL_RGB), FFL(GL_RGBA16F, 4, 0, FL_HALF | FL_REND, GL_RGBA),
    FFL(GL_R32F, 1, 0, FL_REND, GL_RED), FFL(GL_RG32F, 2, 0, FL_REND, GL_RG), FFL(GL_RGB32F, 3, 0, 0, GL_RGB), FFL(GL_RGBA32F, 4, 0, FL_REND, GL_RGBA),
    FFL(GL_R11F_G11F_B10F, 3, 1, FL_REND, GL_RGB), FFL(GL_RGB9_E5, 3, 2, 0, GL_RGB),
    FFL(GL_R8_SNORM, 1, 0, FL_SNORM, GL_RED), FFL(GL_RG8_SNORM, 2, 0, FL_SNORM, GL_RG), FFL(GL_RGB8_SNORM, 3, 0, FL_SNORM, GL_RGB), FFL(GL_RGBA8_SNORM, 4, 0, FL_SNORM, GL_RGBA),
    FFL(GL_RGB10_A2, 4, 3, FL_REND | FL_CLAMP01, GL_RGBA),
    FIN(0x8231, 1, 8, FL_REND, GL_RED), FIN(0x8237, 2, 8, FL_REND, GL_RG), FIN(0x8D8F, 3, 8, 0, GL_RGB), FIN(0x8D8E, 4, 8, FL_REND, GL_RGBA),
    FIN(0x8233, 1, 16, FL_REND, GL_RED), FIN(0x8239, 2, 16, FL_REND, GL_RG), FIN(0x8D89, 3, 16, 0, GL_RGB), FIN(0x8D88, 4, 16, FL_REND, GL_RGBA),
    FIN(0x8235, 1, 32, FL_REND, GL_RED), FIN(0x823B, 2, 32, FL_REND, GL_RG), FIN(0x8D83, 3, 32, 0, GL_RGB), FIN(0x8D82, 4, 32, FL_REND, GL_RGBA),
    FUI(0x8232, 1, 8, FL_REND, GL_RED), FUI(0x8238, 2, 8, FL_REND, GL_RG), FUI(0x8D7D, 3, 8, 0, GL_RGB), FUI(0x8D7C, 4, 8, FL_REND, GL_RGBA),
    FUI(0x8234, 1, 16, FL_REND, GL_RED), FUI(0x823A, 2, 16, FL_REND, GL_RG), FUI(0x8D77, 3, 16, 0, GL_RGB), FUI(0x8D76, 4, 16, FL_REND, GL_RGBA),
    FUI(0x8236, 1, 32, FL_REND, GL_RED), FUI(0x823C, 2, 32, FL_REND, GL_RG), FUI(0x8D71, 3, 32, 0, GL_RGB), FUI(0x8D70, 4, 32, FL_REND, GL_RGBA),
    { GL_RGB10_A2UI, K_U, 4, { 10, 10, 10, 2 }, 4, FL_REND, GL_RGBA },
    { GL_DEPTH_COMPONENT16, K_D, 1, { 16, 0, 0, 0 }, 0, 0, GL_DEPTH_COMPONENT }, { GL_DEPTH_COMPONENT24, K_D, 1, { 24, 0, 0, 0 }, 0, 0, GL_DEPTH_COMPONENT },
    { GL_DEPTH_COMPONENT32F, K_D, 1, { 32, 0, 0, 0 }, 0, 0, GL_DEPTH_COMPONENT },
    { GL_DEPTH24_STENCIL8, K_D, 2, { 24, 8, 0, 0 }, 0, 0, GL_DEPTH_STENCIL }, { GL_DEPTH32F_STENCIL8, K_D, 2, { 32, 8, 0, 0 }, 0, 0, GL_DEPTH_STENCIL },
    { GL_STENCIL_INDEX8, K_D, 1, { 0, 8, 0, 0 }, 0, 0, 0x1901 },
};
#define NFMT ((int)(sizeof g_fmts / sizeof g_fmts[0]))
static const struct fmt* fmt_von(int ifmt) { for (int i = 0; i < NFMT; i++) if (g_fmts[i].ifmt == ifmt) return &g_fmts[i]; return 0; }
static int bpt(const struct fmt* F) { return F->kind == K_U8 ? 4 : F->kind == K_D ? 8 : 16; }
static int fmt_hat_depth(const struct fmt* F) { return F->kind == K_D && F->bits[0] > 0; }
static int fmt_hat_stencil(const struct fmt* F) { return F->kind == K_D && F->bits[1] > 0; }
static int fmt_ganzzahl(const struct fmt* F) { return F->kind == K_I || F->kind == K_U; }

/* Ob (ifmt, format, type) eine gueltige Kombination ist; liefert das aufgeloeste Sized-Format oder 0. ver = 1 (WebGL 1) oder 2 */
static int ifmt_aufloesen(int ifmt, int format, int type, int ver) {
    (void)ver;
    switch (ifmt) {
    case GL_RGBA: case GL_RGB: case GL_LUMINANCE_ALPHA: case GL_LUMINANCE: case GL_ALPHA:
        switch (type) {
        case GL_UNSIGNED_BYTE: return ifmt == GL_RGBA ? GL_RGBA8 : ifmt == GL_RGB ? GL_RGB8 : ifmt;
        case GL_UNSIGNED_SHORT_5_6_5: return ifmt == GL_RGB ? GL_RGB565 : 0;
        case GL_UNSIGNED_SHORT_4_4_4_4: return ifmt == GL_RGBA ? GL_RGBA4 : 0;
        case GL_UNSIGNED_SHORT_5_5_5_1: return ifmt == GL_RGBA ? GL_RGB5_A1 : 0;
        case GL_FLOAT: return GL_RGBA32F;                 /* Luminance/Alpha werden beim Hochladen zu RGBA ausgebreitet */
        case GL_HALF_FLOAT: case GL_HALF_FLOAT_OES: return GL_RGBA16F;
        }
        return 0;
    case GL_DEPTH_COMPONENT: return type == GL_UNSIGNED_SHORT ? GL_DEPTH_COMPONENT16 : type == GL_UNSIGNED_INT ? GL_DEPTH_COMPONENT24 : type == GL_FLOAT ? GL_DEPTH_COMPONENT32F : 0;
    case GL_DEPTH_STENCIL: return type == GL_UNSIGNED_INT_24_8 ? GL_DEPTH24_STENCIL8 : type == GL_FLOAT_32_UNSIGNED_INT_24_8_REV ? GL_DEPTH32F_STENCIL8 : 0;
    }
    (void)format;
    return fmt_von(ifmt) ? ifmt : 0;
}

/* ───── Quantisierung ───── */
static float q_unorm(float v, int bits) { float m = (float)((1 << bits) - 1); return gm_floor(fclamp01(v) * m + 0.5f) / m; }
static float q_fp(float v, int drop) { if (!(v > 0)) return 0; if (v > 65000.0f) v = 65000.0f; uint16_t h = gm_f2h(v); h = (uint16_t)((h >> drop) << drop); return gm_h2f(h); }
static void q_rgb9e5(const float* in, float* out) {
    float r = fclamp01(in[0] / 65408.0f) * 65408.0f, g = fclamp01(in[1] / 65408.0f) * 65408.0f, b = fclamp01(in[2] / 65408.0f) * 65408.0f;
    if (is_nan_(in[0])) r = 0; if (is_nan_(in[1])) g = 0; if (is_nan_(in[2])) b = 0;
    float m = fmax_(r, fmax_(g, b));
    if (m <= 0) { out[0] = out[1] = out[2] = 0; return; }
    float e = gm_floor(gm_log2(m)); if (e < -16) e = -16;
    float ex = e + 1 + 15;
    float denom = gm_exp2(ex - 15 - 9);
    if (gm_floor(m / denom + 0.5f) >= 512) { ex += 1; denom *= 2; }
    out[0] = gm_floor(r / denom + 0.5f) * denom; out[1] = gm_floor(g / denom + 0.5f) * denom; out[2] = gm_floor(b / denom + 0.5f) * denom;
}

/* ───── Texel schreiben / lesen (p zeigt auf das Texel) ───── */
static void tx_put(uint8_t* p, const struct fmt* F, const struct tv* v0) {
    struct tv v = *v0;
    switch (F->kind) {
    case K_U8:
        for (int k = 0; k < 4; k++) {
            float x = k < F->nch || (F->fl & FL_LEG) ? v.f[k] : (k == 3 ? 1.0f : 0.0f);
            if ((F->fl & FL_SRGB) && k < 3) x = lin2srgb(x); else x = fclamp01(x);
            if (is_nan_(x)) x = 0;
            int b = F->bits[k]; if (b > 0 && b < 8) { int m = (1 << b) - 1; int q = (int)(x * m + 0.5f); p[k] = (uint8_t)((q * 255 + m / 2) / m); }
            else p[k] = (uint8_t)(x * 255.0f + 0.5f);
        }
        return;
    case K_F: {
        float o[4];
        for (int k = 0; k < 4; k++) {
            float x = k < F->nch ? v.f[k] : (k == 3 ? 1.0f : 0.0f);
            if (F->fl & FL_HALF) x = gm_h2f(gm_f2h(x));
            else if (F->fl & FL_SNORM) { x = is_nan_(x) ? 0 : x < -1 ? -1 : x > 1 ? 1 : x; float t = x * 127.0f; t = t < 0 ? -gm_floor(-t + 0.5f) : gm_floor(t + 0.5f); x = t / 127.0f; }
            else if (F->sp == 3) { x = is_nan_(x) ? 0 : q_unorm(x, k < 3 ? 10 : 2); }
            o[k] = x;
        }
        if (F->sp == 1) { o[0] = q_fp(o[0], 4); o[1] = q_fp(o[1], 4); o[2] = q_fp(o[2], 5); }
        else if (F->sp == 2) q_rgb9e5(o, o);
        memcpy(p, o, 16); return;
    }
    case K_I: case K_U: {
        int32_t o[4];
        for (int k = 0; k < 4; k++) {
            int b = F->bits[k];
            if (k >= F->nch) { o[k] = k == 3 ? 1 : 0; continue; }
            if (F->kind == K_I) { int64_t x = v.i[k], lo = b >= 32 ? -2147483648LL : -(1LL << (b - 1)), hi = b >= 32 ? 2147483647LL : (1LL << (b - 1)) - 1; o[k] = (int32_t)(x < lo ? lo : x > hi ? hi : x); }
            else { uint64_t x = v.u[k], hi = b >= 32 ? 4294967295ULL : (1ULL << b) - 1; o[k] = (int32_t)(uint32_t)(x > hi ? hi : x); }
        }
        memcpy(p, o, 16); return;
    }
    case K_D: {
        float d = v.f[0]; if (is_nan_(d)) d = 0; d = fclamp01(d);
        uint32_t s = F->bits[1] ? ((uint32_t)(int32_t)v.f[1] & 0xFF) : 0;
        memcpy(p, &d, 4); memcpy(p + 4, &s, 4); return;
    }
    }
}
static void tx_get(const uint8_t* p, const struct fmt* F, struct tv* o) {
    switch (F->kind) {
    case K_U8:
        if (F->fl & FL_SRGB) { o->f[0] = srgb_dekodieren(p[0]); o->f[1] = srgb_dekodieren(p[1]); o->f[2] = srgb_dekodieren(p[2]); o->f[3] = p[3] * (1.0f / 255); }
        else { o->f[0] = p[0] * (1.0f / 255); o->f[1] = p[1] * (1.0f / 255); o->f[2] = p[2] * (1.0f / 255); o->f[3] = p[3] * (1.0f / 255); }
        return;
    case K_F: case K_I: case K_U: memcpy(o, p, 16); return;
    case K_D: { float d; memcpy(&d, p, 4); o->f[0] = d; o->f[1] = 0; o->f[2] = 0; o->f[3] = 1; return; }
    }
}

/* ───── Externe Pixel (format/type) <-> kanonische Werte ───── */
static int ext_ncomp(int format) {
    switch (format) {
    case GL_RED: case GL_RED_INTEGER: case GL_ALPHA: case GL_LUMINANCE: case GL_DEPTH_COMPONENT: return 1;
    case GL_RG: case GL_RG_INTEGER: case GL_LUMINANCE_ALPHA: case GL_DEPTH_STENCIL: return 2;
    case GL_RGB: case GL_RGB_INTEGER: return 3;
    case GL_RGBA: case GL_RGBA_INTEGER: return 4;
    }
    return 0;
}
static int ext_ganzzahl(int format) { return format == GL_RED_INTEGER || format == GL_RG_INTEGER || format == GL_RGB_INTEGER || format == GL_RGBA_INTEGER; }
static int typ_gross(int t) {
    switch (t) {
    case GL_BYTE: case GL_UNSIGNED_BYTE: return 1;
    case GL_SHORT: case GL_UNSIGNED_SHORT: case GL_HALF_FLOAT: case GL_HALF_FLOAT_OES: case GL_UNSIGNED_SHORT_5_6_5: case GL_UNSIGNED_SHORT_4_4_4_4: case GL_UNSIGNED_SHORT_5_5_5_1: return 2;
    case GL_INT: case GL_UNSIGNED_INT: case GL_FLOAT: case GL_UNSIGNED_INT_2_10_10_10_REV: case GL_UNSIGNED_INT_10F_11F_11F_REV: case GL_UNSIGNED_INT_5_9_9_9_REV: case GL_UNSIGNED_INT_24_8: return 4;
    case GL_FLOAT_32_UNSIGNED_INT_24_8_REV: return 8;
    }
    return 0;
}
static int typ_gepackt(int t) {
    return t == GL_UNSIGNED_SHORT_5_6_5 || t == GL_UNSIGNED_SHORT_4_4_4_4 || t == GL_UNSIGNED_SHORT_5_5_5_1 || t == GL_UNSIGNED_INT_2_10_10_10_REV || t == GL_UNSIGNED_INT_10F_11F_11F_REV ||
           t == GL_UNSIGNED_INT_5_9_9_9_REV || t == GL_UNSIGNED_INT_24_8 || t == GL_FLOAT_32_UNSIGNED_INT_24_8_REV;
}
/* Bytes je Pixel; 0 bei ungueltiger Kombination */
static int ext_bpp(int format, int type) {
    int tb = typ_gross(type), nc = ext_ncomp(format); if (!tb || !nc) return 0;
    if (typ_gepackt(type)) {
        if (type == GL_UNSIGNED_INT_24_8 || type == GL_FLOAT_32_UNSIGNED_INT_24_8_REV) return format == GL_DEPTH_STENCIL ? tb : 0;
        if (type == GL_UNSIGNED_SHORT_5_6_5) return format == GL_RGB ? 2 : 0;
        if (type == GL_UNSIGNED_SHORT_4_4_4_4 || type == GL_UNSIGNED_SHORT_5_5_5_1) return format == GL_RGBA ? 2 : 0;
        if (type == GL_UNSIGNED_INT_2_10_10_10_REV) return format == GL_RGBA || format == GL_RGBA_INTEGER ? 4 : 0;
        return format == GL_RGB ? 4 : 0;
    }
    if (format == GL_DEPTH_STENCIL) return 0;
    return nc * tb;
}
static float sn(float v, float m) { v /= m; return v < -1 ? -1 : v; }
/* eine Komponente nichtgepackter Typen: normiert (Gleitkomma) */
static float komp_f(int type, const uint8_t* q) {
    switch (type) {
    case GL_UNSIGNED_BYTE: return q[0] * (1.0f / 255);
    case GL_BYTE: return sn((float)(int8_t)q[0], 127.0f);
    case GL_UNSIGNED_SHORT: { uint16_t v; memcpy(&v, q, 2); return v * (1.0f / 65535); }
    case GL_SHORT: { int16_t v; memcpy(&v, q, 2); return sn((float)v, 32767.0f); }
    case GL_UNSIGNED_INT: { uint32_t v; memcpy(&v, q, 4); return (float)((double)v / 4294967295.0); }
    case GL_INT: { int32_t v; memcpy(&v, q, 4); return sn((float)((double)v / 1.0), 2147483647.0f); }
    case GL_FLOAT: { float v; memcpy(&v, q, 4); return v; }
    case GL_HALF_FLOAT: case GL_HALF_FLOAT_OES: { uint16_t v; memcpy(&v, q, 2); return gm_h2f(v); }
    }
    return 0;
}
static int32_t komp_i(int type, const uint8_t* q) {
    switch (type) {
    case GL_UNSIGNED_BYTE: return q[0];
    case GL_BYTE: return (int8_t)q[0];
    case GL_UNSIGNED_SHORT: { uint16_t v; memcpy(&v, q, 2); return v; }
    case GL_SHORT: { int16_t v; memcpy(&v, q, 2); return v; }
    case GL_UNSIGNED_INT: case GL_INT: { int32_t v; memcpy(&v, q, 4); return v; }
    }
    return 0;
}
static float f11_(uint32_t b) { return gm_h2f((uint16_t)(b << 4)); }
static float f10_(uint32_t b) { return gm_h2f((uint16_t)(b << 5)); }
/* Lesen eines externen Pixels in kanonische Form */
static void ext_lesen(int format, int type, const uint8_t* s, struct tv* o) {
    o->f[0] = o->f[1] = o->f[2] = 0; o->f[3] = 1;
    if (typ_gepackt(type)) {
        uint32_t v = 0;
        if (typ_gross(type) == 2) { uint16_t w; memcpy(&w, s, 2); v = w; } else memcpy(&v, s, 4);
        switch (type) {
        case GL_UNSIGNED_SHORT_5_6_5: o->f[0] = ((v >> 11) & 31) / 31.0f; o->f[1] = ((v >> 5) & 63) / 63.0f; o->f[2] = (v & 31) / 31.0f; break;
        case GL_UNSIGNED_SHORT_4_4_4_4: o->f[0] = ((v >> 12) & 15) / 15.0f; o->f[1] = ((v >> 8) & 15) / 15.0f; o->f[2] = ((v >> 4) & 15) / 15.0f; o->f[3] = (v & 15) / 15.0f; break;
        case GL_UNSIGNED_SHORT_5_5_5_1: o->f[0] = ((v >> 11) & 31) / 31.0f; o->f[1] = ((v >> 6) & 31) / 31.0f; o->f[2] = ((v >> 1) & 31) / 31.0f; o->f[3] = (float)(v & 1); break;
        case GL_UNSIGNED_INT_2_10_10_10_REV:
            if (ext_ganzzahl(format)) { o->u[0] = v & 1023; o->u[1] = (v >> 10) & 1023; o->u[2] = (v >> 20) & 1023; o->u[3] = v >> 30; }
            else { o->f[0] = (v & 1023) / 1023.0f; o->f[1] = ((v >> 10) & 1023) / 1023.0f; o->f[2] = ((v >> 20) & 1023) / 1023.0f; o->f[3] = (v >> 30) / 3.0f; }
            break;
        case GL_UNSIGNED_INT_10F_11F_11F_REV: o->f[0] = f11_(v & 2047); o->f[1] = f11_((v >> 11) & 2047); o->f[2] = f10_(v >> 22); break;
        case GL_UNSIGNED_INT_5_9_9_9_REV: { float sc = gm_exp2((float)(int)(v >> 27) - 15.0f - 9.0f); o->f[0] = (v & 511) * sc; o->f[1] = ((v >> 9) & 511) * sc; o->f[2] = ((v >> 18) & 511) * sc; break; }
        case GL_UNSIGNED_INT_24_8: o->f[0] = (v >> 8) / 16777215.0f; o->f[1] = (float)(v & 255); break;
        case GL_FLOAT_32_UNSIGNED_INT_24_8_REV: { float d; uint32_t st; memcpy(&d, s, 4); memcpy(&st, s + 4, 4); o->f[0] = d; o->f[1] = (float)(st & 255); break; }
        }
        return;
    }
    int nc = ext_ncomp(format), tb = typ_gross(type);
    if (ext_ganzzahl(format)) {
        o->i[0] = o->i[1] = o->i[2] = 0; o->i[3] = 1;
        for (int k = 0; k < nc; k++) o->i[k] = komp_i(type, s + k * tb);
        return;
    }
    float c[4] = { 0, 0, 0, 1 };
    for (int k = 0; k < nc; k++) c[k] = komp_f(type, s + k * tb);
    switch (format) {
    case GL_RED: o->f[0] = c[0]; break;
    case GL_RG: o->f[0] = c[0]; o->f[1] = c[1]; break;
    case GL_RGB: o->f[0] = c[0]; o->f[1] = c[1]; o->f[2] = c[2]; break;
    case GL_RGBA: for (int k = 0; k < 4; k++) o->f[k] = c[k]; break;
    case GL_LUMINANCE: o->f[0] = o->f[1] = o->f[2] = c[0]; break;
    case GL_LUMINANCE_ALPHA: o->f[0] = o->f[1] = o->f[2] = c[0]; o->f[3] = c[1]; break;
    case GL_ALPHA: o->f[3] = c[0]; break;
    case GL_DEPTH_COMPONENT: o->f[0] = c[0]; break;
    }
}
/* Schreiben (fuer readPixels): ncomp Komponenten */
static void ext_schreiben(int format, int type, const struct tv* v, int isint_src, uint8_t* d) {
    int nc = ext_ncomp(format), tb = typ_gross(type);
    float f[4]; int32_t iv[4];
    if (isint_src) { for (int k = 0; k < 4; k++) { iv[k] = v->i[k]; f[k] = (float)v->i[k]; } } else { for (int k = 0; k < 4; k++) { f[k] = v->f[k]; iv[k] = (int32_t)v->f[k]; } }
    if (type == GL_UNSIGNED_INT_2_10_10_10_REV) {
        uint32_t r = isint_src ? (uint32_t)iv[0] : (uint32_t)(fclamp01(f[0]) * 1023 + 0.5f), g = isint_src ? (uint32_t)iv[1] : (uint32_t)(fclamp01(f[1]) * 1023 + 0.5f);
        uint32_t b = isint_src ? (uint32_t)iv[2] : (uint32_t)(fclamp01(f[2]) * 1023 + 0.5f), a = isint_src ? (uint32_t)iv[3] : (uint32_t)(fclamp01(f[3]) * 3 + 0.5f);
        uint32_t w = (r & 1023) | ((g & 1023) << 10) | ((b & 1023) << 20) | ((a & 3) << 30); memcpy(d, &w, 4); return;
    }
    if (type == GL_UNSIGNED_SHORT_5_6_5) { uint16_t w = (uint16_t)(((int)(fclamp01(f[0]) * 31 + 0.5f) << 11) | ((int)(fclamp01(f[1]) * 63 + 0.5f) << 5) | (int)(fclamp01(f[2]) * 31 + 0.5f)); memcpy(d, &w, 2); return; }
    if (type == GL_UNSIGNED_SHORT_4_4_4_4) { uint16_t w = (uint16_t)(((int)(fclamp01(f[0]) * 15 + 0.5f) << 12) | ((int)(fclamp01(f[1]) * 15 + 0.5f) << 8) | ((int)(fclamp01(f[2]) * 15 + 0.5f) << 4) | (int)(fclamp01(f[3]) * 15 + 0.5f)); memcpy(d, &w, 2); return; }
    if (type == GL_UNSIGNED_SHORT_5_5_5_1) { uint16_t w = (uint16_t)(((int)(fclamp01(f[0]) * 31 + 0.5f) << 11) | ((int)(fclamp01(f[1]) * 31 + 0.5f) << 6) | ((int)(fclamp01(f[2]) * 31 + 0.5f) << 1) | (int)(fclamp01(f[3]) + 0.5f)); memcpy(d, &w, 2); return; }
    for (int k = 0; k < nc; k++) {
        uint8_t* q = d + k * tb;
        switch (type) {
        case GL_UNSIGNED_BYTE: q[0] = (uint8_t)(isint_src ? (iv[k] < 0 ? 0 : iv[k] > 255 ? 255 : iv[k]) : (int)(fclamp01(f[k]) * 255.0f + 0.5f)); break;
        case GL_BYTE: q[0] = (uint8_t)(int8_t)(isint_src ? iv[k] : (int)(fmax_(-1.0f, fmin_(1.0f, f[k])) * 127.0f + (f[k] < 0 ? -0.5f : 0.5f))); break;
        case GL_UNSIGNED_SHORT: { uint16_t w = (uint16_t)(isint_src ? iv[k] : (int)(fclamp01(f[k]) * 65535.0f + 0.5f)); memcpy(q, &w, 2); break; }
        case GL_SHORT: { int16_t w = (int16_t)(isint_src ? iv[k] : (int)(fmax_(-1.0f, fmin_(1.0f, f[k])) * 32767.0f + (f[k] < 0 ? -0.5f : 0.5f))); memcpy(q, &w, 2); break; }
        case GL_UNSIGNED_INT: { uint32_t w = isint_src ? (uint32_t)iv[k] : (uint32_t)((double)fclamp01(f[k]) * 4294967295.0); memcpy(q, &w, 4); break; }
        case GL_INT: { int32_t w = isint_src ? iv[k] : (int32_t)((double)fmax_(-1.0f, fmin_(1.0f, f[k])) * 2147483647.0); memcpy(q, &w, 4); break; }
        case GL_FLOAT: memcpy(q, &f[k], 4); break;
        case GL_HALF_FLOAT: case GL_HALF_FLOAT_OES: { uint16_t w = gm_f2h(f[k]); memcpy(q, &w, 2); break; }
        }
    }
}

/* ═══════════════ Objekte ═══════════════ */
struct glbuf { uint8_t* d; long n; int usage; };
struct attrib { int en, size, type, norm, integer, stride, off, buf, div; };
struct vao { struct attrib a[MAXATTR]; int ebuf; };
struct img { uint8_t* px; int w, h, d; const struct fmt* F; };
struct sparm { int minf, magf, wraps, wrapt, wrapr, cmpmode, cmpfunc; float minlod, maxlod, lodbias; };
struct gltex {
    int target; struct img lv[6][MAXTEXLV]; struct sparm sp; int base, maxl; int immutable, nimm;
    int cv[2], cok[2], chi[2];      /* Zwischenspeicher der Vollstaendigkeitspruefung (ohne / mit Mip-Filter) */
};
struct glsamp { struct sparm sp; };
struct glrb { struct img im; int samples; int ifmt; };
struct attach { int kind; int id; int level, layer; };       /* kind 0 = nichts, 1 = Textur, 2 = Renderbuffer; layer: Schicht bzw. Cube-Seite */
struct glfb { struct attach c[MAXDRAW], d, s, ds; int drawbuf[MAXDRAW]; int readbuf; };
struct glshader { int type; char* src; struct glsl_shader* sh; char log[512]; int ok, geloescht; };
struct glbind { char name[40]; int loc; };
struct tfvar { char name[48]; int off, size, gltype; };
struct glprog {
    struct glshader* vs; struct glshader* fs; struct glsl_prog* p; char log[512]; int ok; struct glbind bind[16]; int nbind; int geloescht;
    int blkbind[GLSL_MAX_BLOCKS];
    char tfnames[16][48]; int ntfn; int tfmode; struct tfvar tfv[MAXTFB]; int ntfv; int tfstride;
};
struct gltf { int buf[MAXTFB]; long off[MAXTFB], size[MAXTFB], pos[MAXTFB]; int active, paused, mode, prims, prog; };
struct glq { int target; int active; double result; int avail; unsigned long long start; };
struct tbl { void** p; int n; };
union v4 { float f[4]; int32_t i[4]; uint32_t u[4]; };

struct cbuf { uint8_t* p; const struct fmt* F; };
struct target {
    int w, h; int ncb; struct cbuf cb[MAXDRAW];
    float* d; int dstr; uint8_t* s; int sstr; int default_fb;
};
struct omap { int ok, goff, ncomp, cls; };

struct glctx {
    struct dom_node* node; int ver; int w, h;
    int a_alpha, a_depth, a_stencil, a_premul, a_preserve, a_aa;
    uint8_t* c; float* d; uint8_t* s;
    int dirty, needclear;
    int vp[4], sc[4]; unsigned caps;
    float clearc[4], cleard; int clears;
    uint8_t cmask[4]; int dmask; int smask[2];
    int depthfunc; float dr_n, dr_f;
    struct { int func, ref, mask, fail, zfail, zpass; } st[2];
    int bsrc_rgb, bsrc_a, bdst_rgb, bdst_a, beq_rgb, beq_a; float bc[4];
    int cull, front; float linew; float po_f, po_u;
    int ufl, upm, ualign, urow, uimgh, uskpx, uskpr, uskpi, palign, prow, pskpx, pskpr;
    int error;
    struct tbl bufs, texs, fbs, rbs, shs, prgs, vaos, samps, tfs, qrys;
    struct vao vao0; struct vao* vao; int vao_id;
    int arr_buf, copyr_buf, copyw_buf, pbo_pack, pbo_unpack, ubo_gen, tf_gen;
    struct { int buf; long off, size; } ubo[MAXUBO];
    int fb_draw, fb_read, rb_bound, prog_cur;
    int def_drawbuf, def_readbuf;
    int unit_tex[MAXUNITS][4]; int unit_samp[MAXUNITS]; int unit;
    int tf_cur; struct gltf tf0;
    int q_any, q_tf; unsigned long long samples;
    union v4 cattr[MAXATTR]; int cattr_t[MAXATTR];      /* 0 float, 1 int, 2 uint */
    /* Zustand waehrend eines Zeichenbefehls */
    const struct glsl_prog* cp; float* fsg; const struct glsl_tex* tx; float* wkstack; int wkn;
    int need_deriv; struct omap omap[MAXDRAW];
};
#define CAP_BLEND 1
#define CAP_CULL 2
#define CAP_DEPTH 4
#define CAP_STENCIL 8
#define CAP_SCISSOR 16
#define CAP_POFFSET 32
#define CAP_RDISCARD 64

static struct glctx* g_ctx[8]; static int g_nctx;

static int tbl_add(struct tbl* t, void* p) {
    for (int i = 0; i < t->n; i++) if (!t->p[i]) { t->p[i] = p; return i + 1; }
    t->p = (void**)realloc(t->p, sizeof(void*) * (size_t)(t->n + 1)); t->p[t->n++] = p; return t->n;
}
static void* tbl_get(struct tbl* t, int id) { return id >= 1 && id <= t->n ? t->p[id - 1] : 0; }
static void fehler(struct glctx* c, int e) { if (!c->error) c->error = e; }

/* ═══════════════ Bilder und Texturen ═══════════════ */
static void img_frei(struct img* im) { free(im->px); im->px = 0; im->w = im->h = im->d = 0; im->F = 0; }
static int img_neu(struct img* im, const struct fmt* F, int w, int h, int d) {
    img_frei(im);
    if (w < 0 || h < 0 || d < 0) return 0;
    size_t n = (size_t)(w ? w : 1) * (size_t)(h ? h : 1) * (size_t)(d ? d : 1);
    if ((long)n * bpt(F) > TEXBYTES_MAX) return 0;
    im->px = (uint8_t*)calloc(n, (size_t)bpt(F)); if (!im->px) return 0;
    im->w = w; im->h = h; im->d = d; im->F = F; return 1;
}
static void sparm_grund(struct sparm* s) {
    s->minf = GL_NEAREST_MIPMAP_LINEAR; s->magf = GL_LINEAR; s->wraps = s->wrapt = s->wrapr = GL_REPEAT; s->cmpmode = GL_NONE; s->cmpfunc = GL_LEQUAL; s->minlod = -1000; s->maxlod = 1000; s->lodbias = 0;
}
static struct gltex* tex_neu(void) { struct gltex* t = (struct gltex*)calloc(1, sizeof *t); if (t) { sparm_grund(&t->sp); t->maxl = 1000; } return t; }
static void tex_stufen_frei(struct gltex* t) { for (int f = 0; f < 6; f++) for (int l = 0; l < MAXTEXLV; l++) img_frei(&t->lv[f][l]); }
static void tex_ungueltig(struct gltex* t) { t->cv[0] = t->cv[1] = 0; }
static int mip_filter(int f) { return f >= GL_NEAREST_MIPMAP_NEAREST && f <= GL_LINEAR_MIPMAP_LINEAR; }
static int lvl_dim(int n, int l) { n >>= l; return n < 1 ? 1 : n; }
static int tex_bindpunkt(int target) { return target == GL_TEXTURE_2D ? 0 : target == GL_TEXTURE_CUBE_MAP ? 1 : target == GL_TEXTURE_3D ? 2 : target == GL_TEXTURE_2D_ARRAY ? 3 : -1; }
static int tex_ist_3d(int target) { return target == GL_TEXTURE_3D; }

/* Vollstaendigkeit; mip: Min-Filter nutzt Mip-Ebenen. hi = letzte nutzbare Ebene */
static int tex_pruefen(struct gltex* t, int mip, int ver, int* hi) {
    int m = mip ? 1 : 0;
    if (t->cv[m]) { *hi = t->chi[m]; return t->cok[m]; }
    t->cv[m] = 1; t->cok[m] = 0; t->chi[m] = t->base; *hi = t->base;
    int cube = t->target == GL_TEXTURE_CUBE_MAP; int nf = cube ? 6 : 1;
    int base = t->base; if (base < 0 || base >= MAXTEXLV) return 0;
    const struct img* b = &t->lv[0][base];
    if (!b->px || b->w <= 0 || b->h <= 0 || b->d <= 0) return 0;
    if (cube) { if (b->w != b->h) return 0; for (int f = 1; f < 6; f++) { const struct img* o = &t->lv[f][base]; if (!o->px || o->w != b->w || o->h != b->h || o->F != b->F) return 0; } }
    if (ver == 1 && (!ist_pot(b->w) || !ist_pot(b->h))) { if (t->sp.wraps != GL_CLAMP_TO_EDGE || t->sp.wrapt != GL_CLAMP_TO_EDGE || mip) return 0; }
    int top = base;
    if (mip) {
        int w = b->w, h = b->h, d = b->d, l = base; int lim = t->maxl < MAXTEXLV - 1 ? t->maxl : MAXTEXLV - 1;
        if (t->immutable && lim > t->nimm - 1) lim = t->nimm - 1;
        int is3 = tex_ist_3d(t->target);
        while ((w > 1 || h > 1 || (is3 && d > 1)) && l < lim) {
            l++; w = w > 1 ? w / 2 : 1; h = h > 1 ? h / 2 : 1; if (is3) d = d > 1 ? d / 2 : 1;
            for (int f = 0; f < nf; f++) { const struct img* o = &t->lv[f][l]; if (!o->px || o->w != w || o->h != h || o->d != d || o->F != b->F) return 0; }
        }
        top = l;
    }
    t->cok[m] = 1; t->chi[m] = top; *hi = top; return 1;
}

/* ═══════════════ Hochladen und Mip-Ketten ═══════════════ */
static int fmt_komp(const struct fmt* F, int format, int type) {
    int bpp = ext_bpp(format, type); if (!bpp) return 0;
    int isint = ext_ganzzahl(format);
    if (F->kind == K_I || F->kind == K_U) return isint && ext_ncomp(format) == F->nch;
    if (isint) return 0;
    if (F->kind == K_D) return format == GL_DEPTH_COMPONENT || format == GL_DEPTH_STENCIL;
    if (format == GL_DEPTH_COMPONENT || format == GL_DEPTH_STENCIL) return 0;
    if (format == GL_LUMINANCE || format == GL_LUMINANCE_ALPHA || format == GL_ALPHA) return 1;
    return ext_ncomp(format) == F->nch;
}
/* Rueckgabe 0 = ok, sonst GL-Fehler. src darf 0 sein (Null-Fuellung bleibt) */
static int pixel_laden(struct glctx* c, struct img* im, int xo, int yo, int zo, int w, int h, int d, int format, int type, const uint8_t* src, long srclen) {
    if (!fmt_komp(im->F, format, type)) return GL_INVALID_OPERATION;
    if (!src || w <= 0 || h <= 0 || d <= 0) return 0;
    int bpp = ext_bpp(format, type);
    long rowlen = c->urow > 0 ? c->urow : w; long al = c->ualign;
    long rb = (rowlen * bpp + al - 1) / al * al;
    long imgh = c->uimgh > 0 ? c->uimgh : h;
    long base = (long)c->uskpi * imgh * rb + (long)c->uskpr * rb + (long)c->uskpx * bpp;
    long last = base + (long)(d - 1) * imgh * rb + (long)(h - 1) * rb + (long)w * bpp;
    if (c->uskpx < 0 || c->uskpr < 0 || c->uskpi < 0 || last > srclen) return GL_INVALID_OPERATION;
    const struct fmt* F = im->F; int B = bpt(F);
    int has_alpha = format == GL_RGBA || format == GL_LUMINANCE_ALPHA || format == GL_ALPHA || format == GL_RGBA_INTEGER;
    for (int z = 0; z < d; z++) for (int y = 0; y < h; y++) {
        int sy = c->ufl ? h - 1 - y : y;
        const uint8_t* row = src + base + (long)z * imgh * rb + (long)sy * rb;
        uint8_t* dst = im->px + ((((size_t)(zo + z) * im->h) + (yo + y)) * im->w + xo) * B;
        for (int x = 0; x < w; x++, dst += B) {
            struct tv v; ext_lesen(format, type, row + (long)x * bpp, &v);
            if (c->upm && has_alpha && F->kind != K_D && !ext_ganzzahl(format)) { v.f[0] *= v.f[3]; v.f[1] *= v.f[3]; v.f[2] *= v.f[3]; }
            if (F->kind == K_D && format == GL_DEPTH_COMPONENT) v.f[1] = 0;
            if ((F->fl & FL_SRGB) && type == GL_UNSIGNED_BYTE) for (int k = 0; k < 3; k++) v.f[k] = srgb_dekodieren((uint8_t)(v.f[k] * 255.0f + 0.5f));   /* Bytes sind bereits sRGB-kodiert */
            tx_put(dst, F, &v);
        }
    }
    return 0;
}

static void box_mittel(const struct img* S, struct img* D, int x, int y, int z, int is3, uint8_t* out) {
    const struct fmt* F = S->F; int B = bpt(F);
    int x0 = S->w > 1 ? x * 2 : 0, x1 = S->w > 1 ? x * 2 + 1 : 0, y0 = S->h > 1 ? y * 2 : 0, y1 = S->h > 1 ? y * 2 + 1 : 0;
    int z0 = is3 ? (S->d > 1 ? z * 2 : 0) : z, z1 = is3 ? (S->d > 1 ? z * 2 + 1 : 0) : z;
    int nz = z0 == z1 && !is3 ? 1 : 2;
    (void)D;
    if (F->kind == K_U8 && !(F->fl & FL_SRGB)) {
        int sum[4] = { 0, 0, 0, 0 }; int cnt = 0;
        for (int zi = 0; zi < nz; zi++) for (int yi = 0; yi < 2; yi++) for (int xi = 0; xi < 2; xi++) {
            const uint8_t* p = S->px + ((((size_t)(zi ? z1 : z0) * S->h) + (yi ? y1 : y0)) * S->w + (xi ? x1 : x0)) * 4;
            for (int k = 0; k < 4; k++) sum[k] += p[k]; cnt++;
        }
        for (int k = 0; k < 4; k++) out[k] = (uint8_t)((sum[k] + cnt / 2) / cnt);
        return;
    }
    struct tv acc; acc.f[0] = acc.f[1] = acc.f[2] = acc.f[3] = 0; int cnt = 0;
    for (int zi = 0; zi < nz; zi++) for (int yi = 0; yi < 2; yi++) for (int xi = 0; xi < 2; xi++) {
        const uint8_t* p = S->px + ((((size_t)(zi ? z1 : z0) * S->h) + (yi ? y1 : y0)) * S->w + (xi ? x1 : x0)) * B;
        struct tv t; tx_get(p, F, &t); for (int k = 0; k < 4; k++) acc.f[k] += t.f[k]; cnt++;
    }
    for (int k = 0; k < 4; k++) acc.f[k] /= (float)cnt;
    tx_put(out, F, &acc);
}
/* Mip-Kette ab Ebene from einer Seite (face) bis 1x1 bzw. maxl */
static int mipmaps_bauen(struct gltex* t, int face, int from) {
    int is3 = tex_ist_3d(t->target); int lim = t->maxl < MAXTEXLV - 1 ? t->maxl : MAXTEXLV - 1;
    int l = from;
    while (l < lim) {
        struct img* S = &t->lv[face][l]; if (!S->px || (S->w <= 1 && S->h <= 1 && (!is3 || S->d <= 1))) break;
        int nw = S->w > 1 ? S->w / 2 : 1, nh = S->h > 1 ? S->h / 2 : 1, nd = is3 ? (S->d > 1 ? S->d / 2 : 1) : S->d;
        struct img* D = &t->lv[face][l + 1];
        if (!(t->immutable && D->px && D->w == nw && D->h == nh && D->d == nd)) { if (!img_neu(D, S->F, nw, nh, nd)) return 0; }
        int B = bpt(S->F);
        for (int z = 0; z < nd; z++) for (int y = 0; y < nh; y++) for (int x = 0; x < nw; x++)
            box_mittel(S, D, x, y, z, is3, D->px + ((((size_t)z * nh) + y) * nw + x) * B);
        l++;
    }
    return 1;
}

/* ═══════════════ Abtastung ═══════════════ */
static int wrap_koord(int i, int n, int mode) {
    if (mode == GL_CLAMP_TO_EDGE) return i < 0 ? 0 : i >= n ? n - 1 : i;
    if (mode == GL_MIRRORED_REPEAT) { int p = 2 * n; i %= p; if (i < 0) i += p; return i < n ? i : p - 1 - i; }
    i %= n; if (i < 0) i += n; return i;
}
struct sctx { struct gltex* t; const struct sparm* sp; int face; int cmp; float dref; int cmpfunc; int cube; int ganz; };
static int vergleich(int f, float a, float b) {
    switch (f) { case GL_NEVER: return 0; case GL_LESS: return a < b; case GL_EQUAL: return a == b; case GL_LEQUAL: return a <= b; case GL_GREATER: return a > b; case GL_NOTEQUAL: return a != b; case GL_GEQUAL: return a >= b; default: return 1; }
}
/* ein Texel mit Umbruch; o[4] */
static void tap(const struct sctx* sc, int lev, int x, int y, int z, float* o) {
    const struct img* L = &sc->t->lv[sc->face][lev];
    if (sc->cube) { x = iclamp(x, 0, L->w - 1); y = iclamp(y, 0, L->h - 1); }
    else { x = wrap_koord(x, L->w, sc->sp->wraps); y = wrap_koord(y, L->h, sc->sp->wrapt); z = sc->t->target == GL_TEXTURE_3D ? wrap_koord(z, L->d, sc->sp->wrapr) : iclamp(z, 0, L->d - 1); }
    const uint8_t* p = L->px + ((((size_t)z * L->h) + y) * L->w + x) * bpt(L->F);
    struct tv v; tx_get(p, L->F, &v);
    if (sc->ganz) { memcpy(o, &v, 16); return; }
    if (sc->cmp) { o[0] = vergleich(sc->cmpfunc, sc->dref, v.f[0]) ? 1.0f : 0.0f; o[1] = o[2] = 0; o[3] = 1; return; }
    o[0] = v.f[0]; o[1] = v.f[1]; o[2] = v.f[2]; o[3] = v.f[3];
}
/* Filterung in einer Ebene; u,v,w in Texelkoordinaten dieser Ebene (schon mit Versatz) */
static void filter_ebene(const struct sctx* sc, int lev, int linear, float u, float v, float w, int layer, float* o) {
    const struct img* L = &sc->t->lv[sc->face][lev]; int is3 = sc->t->target == GL_TEXTURE_3D;
    if (!linear) { tap(sc, lev, (int)gm_floor(u), (int)gm_floor(v), is3 ? (int)gm_floor(w) : layer, o); return; }
    u -= 0.5f; v -= 0.5f; float fu = gm_floor(u), fv = gm_floor(v); int x0 = (int)fu, y0 = (int)fv; float a = u - fu, b = v - fv;
    if (!is3) {
        float c00[4], c10[4], c01[4], c11[4];
        tap(sc, lev, x0, y0, layer, c00); tap(sc, lev, x0 + 1, y0, layer, c10); tap(sc, lev, x0, y0 + 1, layer, c01); tap(sc, lev, x0 + 1, y0 + 1, layer, c11);
        for (int i = 0; i < 4; i++) o[i] = (c00[i] * (1 - a) + c10[i] * a) * (1 - b) + (c01[i] * (1 - a) + c11[i] * a) * b;
        return;
    }
    w -= 0.5f; float fw = gm_floor(w); int z0 = (int)fw; float cc = w - fw; float r[2][4];
    for (int zi = 0; zi < 2; zi++) {
        float c00[4], c10[4], c01[4], c11[4];
        tap(sc, lev, x0, y0, z0 + zi, c00); tap(sc, lev, x0 + 1, y0, z0 + zi, c10); tap(sc, lev, x0, y0 + 1, z0 + zi, c01); tap(sc, lev, x0 + 1, y0 + 1, z0 + zi, c11);
        for (int i = 0; i < 4; i++) r[zi][i] = (c00[i] * (1 - a) + c10[i] * a) * (1 - b) + (c01[i] * (1 - a) + c11[i] * a) * b;
    }
    (void)L;
    for (int i = 0; i < 4; i++) o[i] = r[0][i] * (1 - cc) + r[1][i] * cc;
}

static struct gltex* tex_fuer(struct glctx* c, int unit, int bp) {
    if (unit < 0 || unit >= MAXUNITS || bp < 0 || bp > 3) return 0;
    return (struct gltex*)tbl_get(&c->texs, c->unit_tex[unit][bp]);
}
static const struct sparm* sparm_fuer(struct glctx* c, const struct gltex* t, int unit) {
    struct glsamp* s = (struct glsamp*)tbl_get(&c->samps, c->unit_samp[unit]); return s ? &s->sp : &t->sp;
}
static int sd_bindpunkt(int sk) { return sk == GLSL_SD_CUBE || sk == GLSL_SD_CUBESH ? 1 : sk == GLSL_SD_3D ? 2 : sk == GLSL_SD_2DARR || sk == GLSL_SD_2DARRSH ? 3 : 0; }
static void schwarz(const struct glsl_texreq* q, float* rgba) {
    rgba[0] = rgba[1] = rgba[2] = 0; rgba[3] = q->cls == GLSL_CLS_FLOAT ? 1.0f : glsl_i2f(1);
}
/* Cube: Hauptachse, Seitenkoordinaten (linear in d, daher auch fuer Ableitungen verwendbar) */
static void cube_komp(int face, const float* d, float* sc, float* tc, float* ma) {
    switch (face) {
    case 0: *ma = d[0]; *sc = -d[2]; *tc = -d[1]; break;
    case 1: *ma = -d[0]; *sc = d[2]; *tc = -d[1]; break;
    case 2: *ma = d[1]; *sc = d[0]; *tc = d[2]; break;
    case 3: *ma = -d[1]; *sc = d[0]; *tc = -d[2]; break;
    case 4: *ma = d[2]; *sc = d[0]; *tc = -d[1]; break;
    default: *ma = -d[2]; *sc = -d[0]; *tc = -d[1]; break;
    }
}
static int cube_seite(const float* c) {
    float ax = c[0] < 0 ? -c[0] : c[0], ay = c[1] < 0 ? -c[1] : c[1], az = c[2] < 0 ? -c[2] : c[2];
    if (ax >= ay && ax >= az) return c[0] > 0 ? 0 : 1;
    if (ay >= az) return c[1] > 0 ? 2 : 3;
    return c[2] > 0 ? 4 : 5;
}

static int sample_cb(void* ud, const struct glsl_texreq* q, float* rgba) {
    struct glctx* c = (struct glctx*)ud;
    int unit = q->unit, bp = sd_bindpunkt(q->skind);
    int shadow = q->skind == GLSL_SD_2DSH || q->skind == GLSL_SD_CUBESH || q->skind == GLSL_SD_2DARRSH;
    struct gltex* t = tex_fuer(c, unit, bp);
    if (!t) { schwarz(q, rgba); return 0; }
    const struct sparm* sp = sparm_fuer(c, t, unit);
    int hi = 0; if (!tex_pruefen(t, mip_filter(sp->minf), c->ver, &hi)) { schwarz(q, rgba); return 0; }
    int base = t->base; const struct img* L0 = &t->lv[0][base]; int ganz = fmt_ganzzahl(L0->F);
    struct sctx sc; sc.t = t; sc.sp = sp; sc.face = 0; sc.cmp = shadow; sc.dref = q->dref; sc.cmpfunc = sp->cmpfunc; sc.cube = bp == 1; sc.ganz = ganz;
    if (q->fetch) {
        int lev = iclamp(base + q->ilod, 0, MAXTEXLV - 1); const struct img* L = &t->lv[0][lev];
        if (!L->px) { schwarz(q, rgba); return 1; }
        int x = q->ic[0] + q->off[0], y = q->ic[1] + q->off[1], z = bp >= 2 ? q->ic[2] + (bp == 2 ? q->off[2] : 0) : 0;
        if (x < 0 || y < 0 || z < 0 || x >= L->w || y >= L->h || z >= L->d) { schwarz(q, rgba); return 1; }
        sc.cmp = 0; tap(&sc, lev, x, y, z, rgba); return 1;
    }
    float u = q->c[0], v = q->c[1], w = q->c[2]; int layer = 0; int face = 0;
    float rho = 0;
    int W = L0->w, H = L0->h, D = L0->d;
    int use_grad = q->has_grad && !q->has_lod;
    if (bp == 1) {
        face = cube_seite(q->c); float s, tc, ma; cube_komp(face, q->c, &s, &tc, &ma);
        if (ma <= 0) ma = 1e-20f;
        u = (s / ma + 1) * 0.5f; v = (tc / ma + 1) * 0.5f;
        if (use_grad) {
            float dsx, dtx, dmx, dsy, dty, dmy; cube_komp(face, q->dx, &dsx, &dtx, &dmx); cube_komp(face, q->dy, &dsy, &dty, &dmy);
            float i2 = 0.5f / (ma * ma);
            float a1 = (dsx * ma - s * dmx) * i2 * W, b1 = (dtx * ma - tc * dmx) * i2 * W, a2 = (dsy * ma - s * dmy) * i2 * W, b2 = (dty * ma - tc * dmy) * i2 * W;
            float px = gm_sqrt(a1 * a1 + b1 * b1), py = gm_sqrt(a2 * a2 + b2 * b2); rho = px > py ? px : py;
        }
        W = H = L0->w;
    } else {
        if (bp == 3) layer = iclamp((int)gm_floor(q->c[2] + 0.5f), 0, L0->d - 1);
        if (use_grad) {
            float dsx = q->dx[0] * W, dtx = q->dx[1] * H, dsy = q->dy[0] * W, dty = q->dy[1] * H, dwx = 0, dwy = 0;
            if (bp == 2) { dwx = q->dx[2] * D; dwy = q->dy[2] * D; }
            float px = gm_sqrt(dsx * dsx + dtx * dtx + dwx * dwx), py = gm_sqrt(dsy * dsy + dty * dty + dwy * dwy); rho = px > py ? px : py;
        }
    }
    sc.face = face;
    float lam = 0;
    if (q->has_lod) lam = q->lod;
    else { if (use_grad) lam = rho > 0 ? gm_log2(rho) : -50.0f; lam += q->bias; }
    lam += sp->lodbias;
    if (lam < sp->minlod) lam = sp->minlod; if (lam > sp->maxlod) lam = sp->maxlod;
    int mag = lam <= 0;
    int filt = mag ? sp->magf : sp->minf;
    if (ganz) filt = mip_filter(filt) ? GL_NEAREST_MIPMAP_NEAREST : GL_NEAREST;
    int lin = filt == GL_LINEAR || filt == GL_LINEAR_MIPMAP_NEAREST || filt == GL_LINEAR_MIPMAP_LINEAR;
    float o[4];
    #define EBENE(lev, out) do { const struct img* Ll = &t->lv[face][lev]; \
        filter_ebene(&sc, (lev), lin, u * Ll->w + (bp == 1 ? 0 : q->off[0]), v * Ll->h + (bp == 1 ? 0 : q->off[1]), w * Ll->d + (bp == 2 ? q->off[2] : 0), layer, out); } while (0)
    if (!mip_filter(filt)) { EBENE(base, o); }
    else {
        float maxlam = (float)(hi - base); if (maxlam < 0) maxlam = 0;
        float lc = lam < 0 ? 0 : lam > maxlam ? maxlam : lam;
        if (filt == GL_NEAREST_MIPMAP_NEAREST || filt == GL_LINEAR_MIPMAP_NEAREST) { int lev = base + (int)(lc + 0.5f); if (lev > hi) lev = hi; EBENE(lev, o); }
        else {
            int l0 = (int)lc; float fr = lc - (float)l0; int l1 = l0 + 1 > hi - base ? hi - base : l0 + 1;
            EBENE(base + l0, o);
            if (fr > 0.001f && l1 != l0) { float o2[4]; EBENE(base + l1, o2); for (int i = 0; i < 4; i++) o[i] = o[i] * (1 - fr) + o2[i] * fr; }
        }
    }
    #undef EBENE
    memcpy(rgba, o, 16);
    return 1;
}
static void size_cb(void* ud, int skind, int unit, int level, int* sz) {
    struct glctx* c = (struct glctx*)ud; sz[0] = sz[1] = sz[2] = 0;
    int bp = sd_bindpunkt(skind); struct gltex* t = tex_fuer(c, unit, bp); if (!t) return;
    const struct sparm* sp = sparm_fuer(c, t, unit); int hi;
    if (!tex_pruefen(t, mip_filter(sp->minf), c->ver, &hi)) return;
    int lev = iclamp(t->base + level, 0, MAXTEXLV - 1); const struct img* L = &t->lv[0][lev]; if (!L->px) return;
    sz[0] = L->w; sz[1] = L->h; if (bp == 2 || bp == 3) sz[2] = L->d;
}

/* ═══════════════ Ziele (Framebuffer) ═══════════════ */
static int att_ziel(struct glctx* c, const struct attach* a, struct img** imo, int* layero) {
    if (a->kind == 1) {
        struct gltex* t = (struct gltex*)tbl_get(&c->texs, a->id); if (!t) return 0;
        int cube = t->target == GL_TEXTURE_CUBE_MAP;
        int face = cube ? a->layer : 0, layer = cube ? 0 : a->layer;
        if (face < 0 || face > 5 || a->level < 0 || a->level >= MAXTEXLV) return 0;
        struct img* im = &t->lv[face][a->level]; if (!im->px || layer < 0 || layer >= im->d) return 0;
        *imo = im; *layero = layer; return 1;
    }
    if (a->kind == 2) { struct glrb* rb = (struct glrb*)tbl_get(&c->rbs, a->id); if (!rb || !rb->im.px) return 0; *imo = &rb->im; *layero = 0; return 1; }
    return 0;
}
/* Aufbau des Ziels; Rueckgabe: Status (GL_FRAMEBUFFER_COMPLETE bei Erfolg) */
static int fb_aufbau(struct glctx* c, int id, int read, struct target* T) {
    memset(T, 0, sizeof *T);
    if (!id) {
        T->w = c->w; T->h = c->h; T->default_fb = 1;
        if (!c->c) return GL_FRAMEBUFFER_UNSUPPORTED;
        T->d = c->d; T->dstr = 1; T->s = c->s; T->sstr = 1;
        int db = read ? c->def_readbuf : c->def_drawbuf;
        if (db == GL_BACK) { T->cb[0].p = c->c; T->cb[0].F = fmt_von(GL_RGBA8); }
        T->ncb = 1; return GL_FRAMEBUFFER_COMPLETE;
    }
    struct glfb* fb = (struct glfb*)tbl_get(&c->fbs, id); if (!fb) return GL_FRAMEBUFFER_UNSUPPORTED;
    int w = -1, h = -1, any = 0;
    #define DIMS(im) do { if (w < 0) { w = (im)->w; h = (im)->h; } else if (w != (im)->w || h != (im)->h) return GL_FRAMEBUFFER_INCOMPLETE_DIMENSIONS; } while (0)
    for (int i = 0; i < MAXDRAW; i++) {
        if (!fb->c[i].kind) continue;
        struct img* im; int layer; if (!att_ziel(c, &fb->c[i], &im, &layer)) return GL_FRAMEBUFFER_INCOMPLETE_ATTACHMENT;
        if (!(im->F->fl & FL_REND) || im->F->kind == K_D) return GL_FRAMEBUFFER_INCOMPLETE_ATTACHMENT;
        DIMS(im); any = 1;
        int sel = read ? (fb->readbuf == GL_COLOR_ATTACHMENT0 + i) : (fb->drawbuf[i] == GL_COLOR_ATTACHMENT0 + i);
        if (sel) { int ix = read ? 0 : i; T->cb[ix].p = im->px + (size_t)layer * im->w * im->h * bpt(im->F); T->cb[ix].F = im->F; }
    }
    T->ncb = read ? 1 : MAXDRAW;
    struct attach* as[3] = { &fb->d, &fb->s, &fb->ds };
    for (int i = 0; i < 3; i++) {
        if (!as[i]->kind) continue;
        struct img* im; int layer; if (!att_ziel(c, as[i], &im, &layer)) return GL_FRAMEBUFFER_INCOMPLETE_ATTACHMENT;
        if (im->F->kind != K_D) return GL_FRAMEBUFFER_INCOMPLETE_ATTACHMENT;
        if ((i == 0 || i == 2) && !fmt_hat_depth(im->F)) return GL_FRAMEBUFFER_INCOMPLETE_ATTACHMENT;
        if ((i == 1 || i == 2) && !fmt_hat_stencil(im->F)) return GL_FRAMEBUFFER_INCOMPLETE_ATTACHMENT;
        if (i == 2 && !fmt_hat_depth(im->F)) return GL_FRAMEBUFFER_INCOMPLETE_ATTACHMENT;
        DIMS(im); any = 1;
        uint8_t* base = im->px + (size_t)layer * im->w * im->h * 8;
        if (i == 0 || i == 2) { T->d = (float*)base; T->dstr = 2; }
        if (i == 1 || i == 2) { T->s = base + 4; T->sstr = 8; }
    }
    #undef DIMS
    if (!any) return GL_FRAMEBUFFER_INCOMPLETE_MISSING_ATTACHMENT;
    T->w = w; T->h = h; return GL_FRAMEBUFFER_COMPLETE;
}
static int ziel_holen(struct glctx* c, int read, struct target* T) { return fb_aufbau(c, read ? c->fb_read : c->fb_draw, read, T) == GL_FRAMEBUFFER_COMPLETE; }

static void vorloeschen(struct glctx* c) {
    if (!c->needclear) return;
    c->needclear = 0;
    if (c->c) memset(c->c, 0, (size_t)c->w * c->h * 4);
    if (c->d) for (long i = 0; i < (long)c->w * c->h; i++) c->d[i] = 1.0f;
    if (c->s) memset(c->s, 0, (size_t)c->w * c->h);
}

/* ═══════════════ Fragment-Stufe ═══════════════ */
static int stencil_neu(int op, int cur, int ref) {
    switch (op) { case GL_KEEP: return cur; case GL_ZERO: return 0; case GL_REPLACE: return ref; case GL_INCR: return cur < 255 ? cur + 1 : 255; case GL_DECR: return cur > 0 ? cur - 1 : 0;
    case GL_INVERT: return ~cur & 255; case GL_INCR_WRAP: return (cur + 1) & 255; case GL_DECR_WRAP: return (cur - 1) & 255; }
    return cur;
}
static float blend_faktor(struct glctx* c, int f, const float* s, const float* d, int alpha_kanal) {
    switch (f) {
    case GL_ZERO: return 0; case GL_ONE: return 1;
    case GL_SRC_COLOR: return alpha_kanal ? s[3] : 0; case GL_DST_COLOR: return alpha_kanal ? d[3] : 0;
    case GL_ONE_MINUS_SRC_COLOR: return 1; case GL_ONE_MINUS_DST_COLOR: return 1;
    case GL_SRC_ALPHA: return s[3]; case GL_ONE_MINUS_SRC_ALPHA: return 1 - s[3];
    case GL_DST_ALPHA: return d[3]; case GL_ONE_MINUS_DST_ALPHA: return 1 - d[3];
    case GL_CONSTANT_ALPHA: return c->bc[3]; case GL_ONE_MINUS_CONSTANT_ALPHA: return 1 - c->bc[3];
    case GL_SRC_ALPHA_SATURATE: return 1;
    }
    return 1;
}
static float blend_f(struct glctx* c, int f, const float* s, const float* d, int k) {
    switch (f) {
    case GL_SRC_COLOR: return s[k]; case GL_ONE_MINUS_SRC_COLOR: return 1 - s[k];
    case GL_DST_COLOR: return d[k]; case GL_ONE_MINUS_DST_COLOR: return 1 - d[k];
    case GL_CONSTANT_COLOR: return c->bc[k]; case GL_ONE_MINUS_CONSTANT_COLOR: return 1 - c->bc[k];
    case GL_SRC_ALPHA_SATURATE: { if (k == 3) return 1; float m = s[3] < 1 - d[3] ? s[3] : 1 - d[3]; return m; }
    }
    return blend_faktor(c, f, s, d, 1);
}

struct drw {
    struct glctx* c; const struct glsl_prog* p; struct target* T; struct glprog* pr;
    int stride, rec, tfn; float* cache; uint8_t* done; long cmin, cn;
    float* vsg; float* vtmp; float* clipA; float* clipB; float* vb; float* vbx; float* vby;
    int inst; int nflat, flato[GLSL_MAX_VARY], flats[GLSL_MAX_VARY];
    const float* pv; struct gltf* tf; int verwerfen;
    struct glsl_deriv dv;
    float* fsg; float* stapel; long nstapel; unsigned long long samples;      /* je Band eigen (siehe d_flush) */
    int par; uint8_t* tl; long ntl, captl; size_t recsz; long arbeit; int ymin, ymax;   /* aufgeschobene Dreiecke */
};

/* Ein Lauf der Fragment-Stufe; Rueckgabe 1 = verworfen */
static int shader_lauf(struct drw* d, const float* vbuf, int x, int y, float z, float invw, int front, int pc_ok, float pcx, float pcy, int dmode, float* g) {
    struct glctx* c = d->c; const struct glsl_prog* p = c->cp;
    memset(g, 0, (size_t)p->fs_g * 4);
    int o = 0;
    for (int k = 0; k < p->nvary; k++) { memcpy(g + p->vary[k].fs_off, vbuf + o, (size_t)p->vary[k].size * 4); o += p->vary[k].size; }
    g[GLSL_G_FRAGCOORD] = (float)x + 0.5f; g[GLSL_G_FRAGCOORD + 1] = (float)y + 0.5f; g[GLSL_G_FRAGCOORD + 2] = z; g[GLSL_G_FRAGCOORD + 3] = invw;
    g[GLSL_G_FRONT] = front ? 1.0f : 0.0f; if (pc_ok) { g[GLSL_G_POINTCOORD] = pcx; g[GLSL_G_POINTCOORD + 1] = pcy; }
    g[GLSL_G_FRAGDEPTH] = z;
    return glsl_fs_run_st(p, g, c->tx, c->need_deriv ? &d->dv : 0, c->need_deriv ? dmode : 0, d->stapel, d->nstapel);
}

/* Farbausgabe in einen Farbpuffer schreiben (Mischen, Maske, Format) */
static void farbe_schreiben(struct glctx* c, const struct cbuf* cb, uint8_t* p, const struct omap* om, const float* g, int default_fb) {
    const struct fmt* F = cb->F; int ganz = F->kind == K_I || F->kind == K_U;
    struct tv sv; int ncomp = om->ncomp;
    for (int k = 0; k < 4; k++) {
        int have = k < ncomp; float raw = have ? g[om->goff + k] : 0;
        if (ganz) { if (have) sv.i[k] = om->cls == GLSL_CLS_FLOAT ? (int32_t)raw : glsl_f2i(raw); else sv.i[k] = k == 3 ? 1 : 0; }
        else { if (have) sv.f[k] = om->cls == GLSL_CLS_FLOAT ? raw : om->cls == GLSL_CLS_INT ? (float)glsl_f2i(raw) : (float)(uint32_t)glsl_f2i(raw); else sv.f[k] = k == 3 ? 1.0f : 0.0f; }
    }
    struct tv out;
    if (ganz) out = sv;
    else {
        struct tv dst; tx_get(p, F, &dst); if (default_fb && !c->a_alpha) dst.f[3] = 1;
        if (F->fl & FL_CLAMP01) { for (int k = 0; k < 4; k++) sv.f[k] = is_nan_(sv.f[k]) ? 0 : fclamp01(sv.f[k]); }
        else if (F->fl & FL_SNORM) { for (int k = 0; k < 4; k++) sv.f[k] = is_nan_(sv.f[k]) ? 0 : sv.f[k] < -1 ? -1 : sv.f[k] > 1 ? 1 : sv.f[k]; }
        if (c->caps & CAP_BLEND) {
            for (int k = 0; k < 4; k++) {
                int rgb = k < 3; int sf = rgb ? c->bsrc_rgb : c->bsrc_a, df = rgb ? c->bdst_rgb : c->bdst_a, eq = rgb ? c->beq_rgb : c->beq_a;
                float a = sv.f[k] * blend_f(c, sf, sv.f, dst.f, k), b = dst.f[k] * blend_f(c, df, sv.f, dst.f, k);
                out.f[k] = eq == GL_FUNC_ADD ? a + b : eq == GL_FUNC_SUBTRACT ? a - b : eq == GL_FUNC_REVERSE_SUBTRACT ? b - a : eq == GL_MIN ? fmin_(sv.f[k], dst.f[k]) : eq == GL_MAX ? fmax_(sv.f[k], dst.f[k]) : a + b;
            }
        } else out = sv;
    }
    uint8_t tmp[16]; tx_put(tmp, F, &out);
    int el = F->kind == K_U8 ? 1 : 4;
    for (int k = 0; k < 4; k++) if (c->cmask[k]) memcpy(p + k * el, tmp + k * el, (size_t)el);
    if (default_fb && !c->a_alpha) p[3] = 255;
}

static void fragment(struct drw* d, int x, int y, float z, float zx, float zy, float invw, int front, int pc_ok, float pcx, float pcy) {
    struct glctx* c = d->c; struct target* T = d->T; const struct glsl_prog* p = c->cp;
    size_t idx = (size_t)y * T->w + x;
    int nodisc = !glsl_nutzt_discard(p->fs) && !p->fs_depth;
    int do_depth = (c->caps & CAP_DEPTH) && T->d; int do_st = (c->caps & CAP_STENCIL) && T->s;
    int fi = front ? 0 : 1;
    int st_pass = 1, d_pass = 1, ran = 0;
    float* g = d->fsg;
    #define SHADER() do { \
        if (c->need_deriv) { shader_lauf(d, d->vbx, x + 1, y, zx, invw, front, pc_ok, pcx, pcy, 1, g); shader_lauf(d, d->vby, x, y + 1, zy, invw, front, pc_ok, pcx, pcy, 2, g); } \
        verw = shader_lauf(d, d->vb, x, y, z, invw, front, pc_ok, pcx, pcy, 3, g); ran = 1; } while (0)
    int verw = 0;
    if (!nodisc) { SHADER(); if (verw) return; }
    if (p->fs_depth && ran) { float zz = g[GLSL_G_FRAGDEPTH]; z = zz < 0 ? 0 : zz > 1 ? 1 : zz; }
    if (do_st) {
        int cur = T->s[idx * T->sstr], mk = c->st[fi].mask;
        st_pass = vergleich(c->st[fi].func, (float)(c->st[fi].ref & mk), (float)(cur & mk));
    }
    if (do_depth) d_pass = vergleich(c->depthfunc, z, T->d[idx * T->dstr]);
    if (do_st) {
        int cur = T->s[idx * T->sstr]; int op = !st_pass ? c->st[fi].fail : !d_pass ? c->st[fi].zfail : c->st[fi].zpass;
        int nv = stencil_neu(op, cur, c->st[fi].ref); int wm = c->smask[fi];
        T->s[idx * T->sstr] = (uint8_t)((cur & ~wm) | (nv & wm));
    }
    if (!st_pass || !d_pass) return;
    if (!ran) { SHADER(); if (verw) return; }
    #undef SHADER
    d->samples++;
    if (do_depth && c->dmask) T->d[idx * T->dstr] = z;
    for (int i = 0; i < MAXDRAW; i++) {
        if (!c->omap[i].ok || !T->cb[i].p) continue;
        farbe_schreiben(c, &T->cb[i], T->cb[i].p + idx * (size_t)bpt(T->cb[i].F), &c->omap[i], g, T->default_fb);
    }
}

/* ═══════════════ Geometrie ═══════════════ */
static int typ_bytes(int t) {
    switch (t) { case GL_BYTE: case GL_UNSIGNED_BYTE: return 1; case GL_SHORT: case GL_UNSIGNED_SHORT: case GL_HALF_FLOAT: return 2;
    case GL_INT: case GL_UNSIGNED_INT: case GL_FLOAT: return 4; case GL_INT_2_10_10_10_REV: case GL_UNSIGNED_INT_2_10_10_10_REV: return 4; }
    return 0;
}
static int attr_elbytes(const struct attrib* a) { return (a->type == GL_INT_2_10_10_10_REV || a->type == GL_UNSIGNED_INT_2_10_10_10_REV) ? 4 : a->size * typ_bytes(a->type); }
static int ssext(uint32_t v, int bits) { int sh = 32 - bits; return (int)(v << sh) >> sh; }
/* o: kanonischer Wert; Rueckgabe 0 = Gleitkomma, 1 = vorzeichenbehaftete Ganzzahl, 2 = vorzeichenlose */
static int attrib_lesen(const struct attrib* a, const struct glbuf* b, long index, union v4* o) {
    int tb = typ_bytes(a->type); long stride = a->stride ? a->stride : (long)attr_elbytes(a);
    const uint8_t* p = b->d + a->off + index * stride;
    int uns = a->type == GL_UNSIGNED_BYTE || a->type == GL_UNSIGNED_SHORT || a->type == GL_UNSIGNED_INT || a->type == GL_UNSIGNED_INT_2_10_10_10_REV;
    if (a->type == GL_INT_2_10_10_10_REV || a->type == GL_UNSIGNED_INT_2_10_10_10_REV) {
        uint32_t v; memcpy(&v, p, 4);
        if (a->integer) {
            if (uns) { o->u[0] = v & 1023; o->u[1] = (v >> 10) & 1023; o->u[2] = (v >> 20) & 1023; o->u[3] = v >> 30; return 2; }
            o->i[0] = ssext(v & 1023, 10); o->i[1] = ssext((v >> 10) & 1023, 10); o->i[2] = ssext((v >> 20) & 1023, 10); o->i[3] = ssext(v >> 30, 2); return 1;
        }
        if (uns) { o->f[0] = a->norm ? (v & 1023) / 1023.0f : (float)(v & 1023); o->f[1] = a->norm ? ((v >> 10) & 1023) / 1023.0f : (float)((v >> 10) & 1023); o->f[2] = a->norm ? ((v >> 20) & 1023) / 1023.0f : (float)((v >> 20) & 1023); o->f[3] = a->norm ? (v >> 30) / 3.0f : (float)(v >> 30); }
        else {
            int c0 = ssext(v & 1023, 10), c1 = ssext((v >> 10) & 1023, 10), c2 = ssext((v >> 20) & 1023, 10), c3 = ssext(v >> 30, 2);
            o->f[0] = a->norm ? fmax_(-1.0f, c0 / 511.0f) : (float)c0; o->f[1] = a->norm ? fmax_(-1.0f, c1 / 511.0f) : (float)c1; o->f[2] = a->norm ? fmax_(-1.0f, c2 / 511.0f) : (float)c2; o->f[3] = a->norm ? fmax_(-1.0f, c3 / 1.0f) : (float)c3;
        }
        return 0;
    }
    if (a->integer) {
        o->i[0] = o->i[1] = o->i[2] = 0; o->i[3] = 1;
        for (int k = 0; k < a->size; k++) {
            const uint8_t* q = p + k * tb;
            switch (a->type) {
            case GL_BYTE: o->i[k] = (int8_t)q[0]; break; case GL_UNSIGNED_BYTE: o->i[k] = q[0]; break;
            case GL_SHORT: { int16_t x; memcpy(&x, q, 2); o->i[k] = x; break; } case GL_UNSIGNED_SHORT: { uint16_t x; memcpy(&x, q, 2); o->i[k] = x; break; }
            case GL_INT: case GL_UNSIGNED_INT: memcpy(&o->i[k], q, 4); break;
            }
        }
        return uns ? 2 : 1;
    }
    o->f[0] = o->f[1] = o->f[2] = 0; o->f[3] = 1;
    for (int k = 0; k < a->size; k++) {
        float v = 0; const uint8_t* q = p + k * tb;
        switch (a->type) {
        case GL_FLOAT: { memcpy(&v, q, 4); break; }
        case GL_HALF_FLOAT: { uint16_t x; memcpy(&x, q, 2); v = gm_h2f(x); break; }
        case GL_BYTE: { int8_t x = (int8_t)q[0]; v = a->norm ? (x < -127 ? -1.0f : x / 127.0f) : (float)x; break; }
        case GL_UNSIGNED_BYTE: v = a->norm ? q[0] / 255.0f : (float)q[0]; break;
        case GL_SHORT: { int16_t x; memcpy(&x, q, 2); v = a->norm ? (x < -32767 ? -1.0f : x / 32767.0f) : (float)x; break; }
        case GL_UNSIGNED_SHORT: { uint16_t x; memcpy(&x, q, 2); v = a->norm ? x / 65535.0f : (float)x; break; }
        case GL_INT: { int32_t x; memcpy(&x, q, 4); v = a->norm ? (float)((double)x / 2147483647.0) : (float)x; break; }
        case GL_UNSIGNED_INT: { uint32_t x; memcpy(&x, q, 4); v = a->norm ? (float)((double)x / 4294967295.0) : (float)x; break; }
        }
        o->f[k] = v;
    }
    return 0;
}
/* Wert an die Klasse des Shader-Attributs anpassen: out[4] als Bitmuster/Gleitkomma */
static void attrib_anpassen(const union v4* in, int kind, int cls, float* out) {
    for (int k = 0; k < 4; k++) {
        if (cls == GLSL_CLS_FLOAT) out[k] = kind == 0 ? in->f[k] : kind == 1 ? (float)in->i[k] : (float)in->u[k];
        else out[k] = glsl_i2f(kind == 0 ? (cls == GLSL_CLS_UINT ? (int32_t)(uint32_t)in->f[k] : (int32_t)in->f[k]) : in->i[k]);
    }
}

static float* vertex_holen(struct drw* d, long idx) {
    struct glctx* c = d->c; const struct glsl_prog* p = d->p;
    float* res;
    if (d->cache && idx >= d->cmin && idx < d->cmin + d->cn) { res = d->cache + (idx - d->cmin) * d->rec; if (d->done[idx - d->cmin]) return res; d->done[idx - d->cmin] = 1; }
    else res = d->vtmp;
    float attrs[GLSL_MAX_ATTR][4];
    for (int i = 0; i < p->nattr; i++) {
        int L = p->attr[i].loc; const struct attrib* a = L >= 0 && L < MAXATTR ? &c->vao->a[L] : 0;
        const struct glbuf* b = a && a->en ? (const struct glbuf*)tbl_get(&c->bufs, a->buf) : 0;
        union v4 v; int kind;
        if (a && a->en && b) { long ix = a->div ? d->inst / a->div : idx; kind = attrib_lesen(a, b, ix, &v); }
        else if (L >= 0 && L < MAXATTR) { v = c->cattr[L]; kind = c->cattr_t[L]; }
        else { v.f[0] = v.f[1] = v.f[2] = 0; v.f[3] = 1; kind = 0; }
        attrib_anpassen(&v, kind, p->attr[i].cls, attrs[i]);
    }
    memset(d->vsg, 0, (size_t)p->vs_g * 4);
    glsl_vs_run(p, (const float(*)[4])attrs, d->vsg, c->tx, (int)idx, d->inst);
    memcpy(res, d->vsg + GLSL_G_POSITION, 16);
    int o = 4; for (int k = 0; k < p->nvary; k++) { memcpy(res + o, d->vsg + p->vary[k].vs_off, (size_t)p->vary[k].size * 4); o += p->vary[k].size; }
    res[o] = d->vsg[GLSL_G_POINTSIZE];
    if (d->tfn) { float* t = res + d->stride; for (int j = 0; j < d->pr->ntfv; j++) { memcpy(t, d->vsg + d->pr->tfv[j].off, (size_t)d->pr->tfv[j].size * 4); t += d->pr->tfv[j].size; } }
    return res;
}

/* Transform Feedback: Ecken eines zusammengesetzten Grundelements aufzeichnen */
static void tf_prim(struct drw* d, float** v, int nv) {
    struct gltf* tf = d->tf; struct glprog* pr = d->pr; if (!tf) return;
    int sep = pr->tfmode == GL_SEPARATE_ATTRIBS;
    long need[MAXTFB]; memset(need, 0, sizeof need);
    if (sep) { for (int j = 0; j < pr->ntfv; j++) need[j] = (long)pr->tfv[j].size * 4 * nv; } else need[0] = (long)pr->tfstride * 4 * nv;
    int nb = sep ? pr->ntfv : 1;
    for (int j = 0; j < nb; j++) { if (tf->pos[j] + need[j] > tf->size[j]) return; }
    for (int i = 0; i < nv; i++) {
        const float* t = v[i] + d->stride;
        for (int j = 0; j < pr->ntfv; j++) {
            int b = sep ? j : 0; struct glbuf* gb = (struct glbuf*)tbl_get(&d->c->bufs, tf->buf[b]); if (!gb) continue;
            long o = tf->off[b] + tf->pos[b]; int sz = pr->tfv[j].size * 4;
            if (o + sz <= gb->n) memcpy(gb->d + o, t, (size_t)sz);
            tf->pos[b] += sz; t += pr->tfv[j].size;
        }
    }
    tf->prims++;
}

/* Interpolation der Varyings (perspektivisch korrekt); flache Varyings vom ausloesenden Vertex */
static void varyings_mischen(const struct drw* d, double w0, double w1, double w2, const float* v0, const float* v1, const float* v2, float* vb) {
    int nv = d->p->vary_floats; double sum = w0 + w1 + w2; double inv = sum > 1e-30 ? 1.0 / sum : 0.0;
    for (int k = 0; k < nv; k++) vb[k] = (float)((w0 * v0[k] + w1 * v1[k] + w2 * v2[k]) * inv);
    for (int i = 0; i < d->nflat; i++) memcpy(vb + d->flato[i], d->pv + d->flato[i], (size_t)d->flats[i] * 4);
}

/* Rasterisierung eines Dreiecks in Fensterkoordinaten */
static void raster_tri_b(struct drw* d, const double* X, const double* Y, const double* Z, const double* IW, const float* v0, const float* v1, const float* v2, int nocull, int ylo, int yhi) {
    struct glctx* c = d->c; struct target* T = d->T;
    double area = (X[1] - X[0]) * (Y[2] - Y[0]) - (X[2] - X[0]) * (Y[1] - Y[0]);
    if (area == 0 || area != area) return;
    int front = (area > 0) == (c->front == GL_CCW);
    if (!nocull && (c->caps & CAP_CULL)) {
        if (c->cull == GL_FRONT_AND_BACK) return;
        if (front && c->cull == GL_FRONT) return;
        if (!front && c->cull == GL_BACK) return;
    }
    double mnx = X[0], mxx = X[0], mny = Y[0], mxy = Y[0];
    for (int i = 1; i < 3; i++) { if (X[i] < mnx) mnx = X[i]; if (X[i] > mxx) mxx = X[i]; if (Y[i] < mny) mny = Y[i]; if (Y[i] > mxy) mxy = Y[i]; }
    int rx0 = c->vp[0], ry0 = c->vp[1], rx1 = c->vp[0] + c->vp[2], ry1 = c->vp[1] + c->vp[3];
    if (rx0 < 0) rx0 = 0; if (ry0 < 0) ry0 = 0; if (rx1 > T->w) rx1 = T->w; if (ry1 > T->h) ry1 = T->h;
    if (c->caps & CAP_SCISSOR) { if (c->sc[0] > rx0) rx0 = c->sc[0]; if (c->sc[1] > ry0) ry0 = c->sc[1]; if (c->sc[0] + c->sc[2] < rx1) rx1 = c->sc[0] + c->sc[2]; if (c->sc[1] + c->sc[3] < ry1) ry1 = c->sc[1] + c->sc[3]; }
    long bx0 = (long)(mnx - 0.5 > -1e9 ? mnx - 0.5 : -1e9), bx1 = (long)(mxx + 0.5 < 1e9 ? mxx + 0.5 : 1e9) + 1, by0 = (long)(mny - 0.5 > -1e9 ? mny - 0.5 : -1e9), by1 = (long)(mxy + 0.5 < 1e9 ? mxy + 0.5 : 1e9) + 1;
    if (bx0 < rx0) bx0 = rx0; if (by0 < ry0) by0 = ry0; if (bx1 > rx1) bx1 = rx1; if (by1 > ry1) by1 = ry1;
    if (by0 < ylo) by0 = ylo; if (by1 > yhi) by1 = yhi;
    if (bx0 >= bx1 || by0 >= by1) return;
    double A[3], B[3], C[3]; int tie[3];
    double s = area > 0 ? 1.0 : -1.0;
    for (int i = 0; i < 3; i++) {
        int a = (i + 1) % 3, b = (i + 2) % 3;
        double dx = X[b] - X[a], dy = Y[b] - Y[a];
        A[i] = -dy; B[i] = dx; C[i] = -dx * Y[a] + dy * X[a];
        double sdx = dx * s, sdy = dy * s;
        tie[i] = sdy > 0 || (sdy == 0 && sdx < 0);
    }
    double inv_area = 1.0 / area;
    double dzdx = 0, dzdy = 0; for (int i = 0; i < 3; i++) { dzdx += Z[i] * A[i] * inv_area; dzdy += Z[i] * B[i] * inv_area; }
    double zoff = 0;
    if (c->caps & CAP_POFFSET) { double m = (dzdx < 0 ? -dzdx : dzdx); double m2 = dzdy < 0 ? -dzdy : dzdy; if (m2 > m) m = m2; zoff = c->po_f * m + c->po_u * 5.96e-8; }
    int deriv = c->need_deriv;
    for (long y = by0; y < by1; y++) {
        double py = (double)y + 0.5;
        for (long x = bx0; x < bx1; x++) {
            double px = (double)x + 0.5;
            double e0 = A[0] * px + B[0] * py + C[0], e1 = A[1] * px + B[1] * py + C[1], e2 = A[2] * px + B[2] * py + C[2];
            e0 *= s; e1 *= s; e2 *= s;
            if (e0 < 0 || e1 < 0 || e2 < 0) continue;
            if ((e0 == 0 && !tie[0]) || (e1 == 0 && !tie[1]) || (e2 == 0 && !tie[2])) continue;
            double l0 = e0 * s * inv_area, l1 = e1 * s * inv_area, l2 = e2 * s * inv_area;
            double z = l0 * Z[0] + l1 * Z[1] + l2 * Z[2] + zoff; if (z < 0) z = 0; if (z > 1) z = 1;
            double w0 = l0 * IW[0], w1 = l1 * IW[1], w2 = l2 * IW[2], sum = w0 + w1 + w2;
            if (sum <= 0) continue;
            varyings_mischen(d, w0, w1, w2, v0, v1, v2, d->vb);
            float zx = (float)z, zy = (float)z;
            if (deriv) {
                double ax = A[0] * s * inv_area, bx = A[1] * s * inv_area, cx = A[2] * s * inv_area;
                double ay = B[0] * s * inv_area, by = B[1] * s * inv_area, cy = B[2] * s * inv_area;
                double m0 = l0 + ax, m1 = l1 + bx, m2 = l2 + cx, n0 = l0 + ay, n1 = l1 + by, n2 = l2 + cy;
                zx = (float)(m0 * Z[0] + m1 * Z[1] + m2 * Z[2] + zoff); zy = (float)(n0 * Z[0] + n1 * Z[1] + n2 * Z[2] + zoff);
                double sx = m0 * IW[0] + m1 * IW[1] + m2 * IW[2], sy = n0 * IW[0] + n1 * IW[1] + n2 * IW[2];
                if (sx > 1e-30) varyings_mischen(d, m0 * IW[0], m1 * IW[1], m2 * IW[2], v0, v1, v2, d->vbx); else memcpy(d->vbx, d->vb, (size_t)d->p->vary_floats * 4);
                if (sy > 1e-30) varyings_mischen(d, n0 * IW[0], n1 * IW[1], n2 * IW[2], v0, v1, v2, d->vby); else memcpy(d->vby, d->vb, (size_t)d->p->vary_floats * 4);
            }
            fragment(d, (int)x, (int)y, (float)z, zx, zy, (float)sum, front, 0, 0, 0);
        }
    }
}


/* ───── Mehrkern: Dreiecke eines Zeichenbefehls sammeln und nach Bildschirmbaendern auf die Kerne verteilen.
 * Jedes Band geht alle Dreiecke in Reihenfolge durch, aber nur seine Zeilen -> je Pixel dieselbe Reihenfolge wie seriell (Ergebnis bitgleich). ───── */
#define WK_STAPEL (1L << 17)
#define WK_MAX 8
struct wkslot { float* fsg; float* vb; float* vbx; float* vby; float* stapel; volatile int used; unsigned long long samples; };
struct bandjob { struct drw* d; struct wkslot* sl; int nsl; int ytop, rows, ybot; };
static void band_fn(void* ctx, int von, int bis) {
    struct bandjob* j = (struct bandjob*)ctx; int k = -1;
    for (long spin = 0; k < 0; spin++) {
        for (int i = 0; i < j->nsl; i++) if (__sync_lock_test_and_set(&j->sl[i].used, 1) == 0) { k = i; break; }
        if (k < 0 && spin > 400000000L) return;      /* kann nicht vorkommen (Plaetze >= gleichzeitige Laeufer); lieber Luecke als Haenger */
    }
    struct wkslot* w = &j->sl[k]; int nv = j->d->p->vary_floats;
    struct drw bd = *j->d; bd.vb = w->vb; bd.vbx = w->vbx; bd.vby = w->vby; bd.fsg = w->fsg; bd.stapel = w->stapel; bd.nstapel = WK_STAPEL; bd.par = 0; bd.samples = 0;
    for (int b = von; b < bis; b++) {
        int ylo = j->ytop + b * j->rows, yhi = ylo + j->rows; if (yhi > j->ybot) yhi = j->ybot;
        for (long t = 0; t < j->d->ntl; t++) {
            const uint8_t* r = j->d->tl + (size_t)t * j->d->recsz; const double* q = (const double*)r; int nocull = *(const int*)(r + 96);
            const float* f = (const float*)(r + 104);
            bd.pv = f;
            raster_tri_b(&bd, q, q + 3, q + 6, q + 9, f + nv, f + 2 * nv, f + 3 * nv, nocull, ylo, yhi);
        }
    }
    w->samples += bd.samples;
    __sync_synchronize(); __sync_lock_release(&w->used);
}
static void d_flush(struct drw* d) {
    if (!d->ntl) return;
    struct glctx* c = d->c; int nv = d->p->vary_floats, vf = nv + 4;
    for (int u = 0; u < MAXUNITS; u++) for (int bp = 0; bp < 4; bp++) { struct gltex* t = tex_fuer(c, u, bp); int hi; if (t) { tex_pruefen(t, 0, c->ver, &hi); tex_pruefen(t, 1, c->ver, &hi); } }   /* Zwischenspeicher vor dem Mehrkernlauf fuellen */
    int nsl = par_kerne(); if (nsl > WK_MAX) nsl = WK_MAX; if (nsl < 1) nsl = 1;
    struct wkslot* sl = (struct wkslot*)calloc((size_t)nsl, sizeof *sl); int ok = sl != 0;
    if (ok && c->wkn < nsl) { free(c->wkstack); c->wkstack = (float*)malloc((size_t)nsl * WK_STAPEL * 4); c->wkn = c->wkstack ? nsl : 0; if (!c->wkstack) ok = 0; }
    if (ok) for (int i = 0; i < nsl; i++) {
        sl[i].fsg = (float*)malloc((size_t)(d->p->fs_g ? d->p->fs_g : 1) * 4); sl[i].vb = (float*)malloc((size_t)vf * 4); sl[i].vbx = (float*)malloc((size_t)vf * 4); sl[i].vby = (float*)malloc((size_t)vf * 4);
        sl[i].stapel = c->wkstack + (size_t)i * WK_STAPEL;
        if (!sl[i].fsg || !sl[i].vb || !sl[i].vbx || !sl[i].vby) ok = 0;
    }
    if (!ok) {     /* zu wenig Speicher: seriell mit dem Zustand des Zeichenbefehls */
        struct drw bd = *d; bd.par = 0;
        for (long t = 0; t < d->ntl; t++) {
            const uint8_t* r = d->tl + (size_t)t * d->recsz; const double* q = (const double*)r; const float* f = (const float*)(r + 104);
            bd.pv = f; raster_tri_b(&bd, q, q + 3, q + 6, q + 9, f + nv, f + 2 * nv, f + 3 * nv, *(const int*)(r + 96), 0, 0x7FFFFFFF);
        }
        d->samples = bd.samples;
    } else {
        int H = d->ymax - d->ymin; if (H < 1) H = 1;
        int nb = nsl > 1 ? nsl * 6 : 1; if (nb > H) nb = H;
        struct bandjob job; job.d = d; job.sl = sl; job.nsl = nsl; job.ytop = d->ymin; job.rows = (H + nb - 1) / nb; job.ybot = d->ymax;
        nb = (H + job.rows - 1) / job.rows;
        par_fuer(nb, 1, d->arbeit, band_fn, &job);
        for (int i = 0; i < nsl; i++) d->samples += sl[i].samples;
    }
    if (sl) for (int i = 0; i < nsl; i++) { free(sl[i].fsg); free(sl[i].vb); free(sl[i].vbx); free(sl[i].vby); }
    free(sl);
    d->ntl = 0; d->arbeit = 0; d->ymin = 0x7FFFFFFF; d->ymax = -1;
}
static void raster_tri(struct drw* d, const double* X, const double* Y, const double* Z, const double* IW, const float* v0, const float* v1, const float* v2, int nocull) {
    if (!d->par) { raster_tri_b(d, X, Y, Z, IW, v0, v1, v2, nocull, 0, 0x7FFFFFFF); return; }
    double area = (X[1] - X[0]) * (Y[2] - Y[0]) - (X[2] - X[0]) * (Y[1] - Y[0]);
    if (area == 0 || area != area) return;
    double mnx = X[0], mxx = X[0], mny = Y[0], mxy = Y[0];
    for (int i = 1; i < 3; i++) { if (X[i] < mnx) mnx = X[i]; if (X[i] > mxx) mxx = X[i]; if (Y[i] < mny) mny = Y[i]; if (Y[i] > mxy) mxy = Y[i]; }
    struct target* T = d->T;
    if (mxx < 0 || mxy < 0 || mnx > T->w || mny > T->h) return;
    long y0 = mny < 0 ? 0 : (long)mny, y1 = mxy > T->h ? T->h : (long)mxy + 1, x0 = mnx < 0 ? 0 : (long)mnx, x1 = mxx > T->w ? T->w : (long)mxx + 1;
    if (y1 <= y0 || x1 <= x0) return;
    if (d->ntl >= d->captl) d_flush(d);
    uint8_t* r = d->tl + (size_t)d->ntl * d->recsz; int nv = d->p->vary_floats;
    memcpy(r, X, 24); memcpy(r + 24, Y, 24); memcpy(r + 48, Z, 24); memcpy(r + 72, IW, 24); *(int*)(r + 96) = nocull; *(int*)(r + 100) = 0;
    float* f = (float*)(r + 104); memcpy(f, d->pv, (size_t)nv * 4); memcpy(f + nv, v0, (size_t)nv * 4); memcpy(f + 2 * nv, v1, (size_t)nv * 4); memcpy(f + 3 * nv, v2, (size_t)nv * 4);
    d->ntl++; d->arbeit += (x1 - x0) * (y1 - y0) * 40;
    if (y0 < d->ymin) d->ymin = (int)y0; if (y1 > d->ymax) d->ymax = (int)y1;
}

/* Clipping gegen die Ebenen z >= -w, z <= w und w >= eps (Sutherland-Hodgman); in: n Ecken mit je stride Floats */
static int clip_ebene(float* in, int n, float* out, int stride, int pl) {
    int m = 0;
    for (int i = 0; i < n; i++) {
        float* a = in + (size_t)i * stride; float* b = in + (size_t)((i + 1) % n) * stride;
        float da = pl == 0 ? a[2] + a[3] : pl == 1 ? a[3] - a[2] : a[3] - 1e-6f;
        float db = pl == 0 ? b[2] + b[3] : pl == 1 ? b[3] - b[2] : b[3] - 1e-6f;
        if (da >= 0) { memcpy(out + (size_t)m * stride, a, (size_t)stride * 4); m++; }
        if ((da >= 0) != (db >= 0)) {
            float t = da / (da - db); float* o = out + (size_t)m * stride;
            for (int k = 0; k < stride; k++) o[k] = a[k] + (b[k] - a[k]) * t;
            m++;
        }
        if (m > 8) break;
    }
    return m;
}
static void zu_fenster(struct glctx* c, const float* v, double* X, double* Y, double* Z, double* IW) {
    double iw = 1.0 / (double)v[3];
    double xn = v[0] * iw, yn = v[1] * iw, zn = v[2] * iw;
    *X = (xn * 0.5 + 0.5) * c->vp[2] + c->vp[0]; *Y = (yn * 0.5 + 0.5) * c->vp[3] + c->vp[1];
    *Z = (double)c->dr_n + ((double)c->dr_f - c->dr_n) * (zn * 0.5 + 0.5); *IW = iw;
}
static void dreieck(struct drw* d, float* a, float* b, float* c3) {
    struct glctx* c = d->c; int st = d->stride;
    float* buf1 = d->clipA; float* buf2 = d->clipB;
    memcpy(buf1, a, (size_t)st * 4); memcpy(buf1 + st, b, (size_t)st * 4); memcpy(buf1 + 2 * st, c3, (size_t)st * 4);
    int n = 3, inside = 1;
    for (int i = 0; i < 3; i++) { float* v = buf1 + (size_t)i * st; if (!(v[2] + v[3] >= 0 && v[3] - v[2] >= 0 && v[3] > 1e-6f)) inside = 0; }
    if (!inside) {
        n = clip_ebene(buf1, n, buf2, st, 0); if (n < 3) return;
        n = clip_ebene(buf2, n, buf1, st, 1); if (n < 3) return;
        n = clip_ebene(buf1, n, buf2, st, 2); if (n < 3) return;
        memcpy(buf1, buf2, (size_t)n * st * 4);
    }
    double X[9], Y[9], Z[9], IW[9];
    for (int i = 0; i < n; i++) zu_fenster(c, buf1 + (size_t)i * st, &X[i], &Y[i], &Z[i], &IW[i]);
    for (int i = 1; i + 1 < n; i++) {
        double x3[3] = { X[0], X[i], X[i + 1] }, y3[3] = { Y[0], Y[i], Y[i + 1] }, z3[3] = { Z[0], Z[i], Z[i + 1] }, w3[3] = { IW[0], IW[i], IW[i + 1] };
        raster_tri(d, x3, y3, z3, w3, buf1 + 4, buf1 + (size_t)i * st + 4, buf1 + (size_t)(i + 1) * st + 4, 0);
    }
}
static void linie(struct drw* d, float* a, float* b) {
    struct glctx* c = d->c; int st = d->stride;
    float* buf1 = d->clipA;
    memcpy(buf1, a, (size_t)st * 4); memcpy(buf1 + st, b, (size_t)st * 4);
    for (int pl = 0; pl < 3; pl++) {
        float* p0 = buf1; float* p1 = buf1 + st;
        float d0 = pl == 0 ? p0[2] + p0[3] : pl == 1 ? p0[3] - p0[2] : p0[3] - 1e-6f, d1 = pl == 0 ? p1[2] + p1[3] : pl == 1 ? p1[3] - p1[2] : p1[3] - 1e-6f;
        if (d0 < 0 && d1 < 0) return;
        if (d0 < 0) { float t = d0 / (d0 - d1); for (int k = 0; k < st; k++) p0[k] = p0[k] + (p1[k] - p0[k]) * t; }
        else if (d1 < 0) { float t = d0 / (d0 - d1); for (int k = 0; k < st; k++) p1[k] = p0[k] + (p1[k] - p0[k]) * t; }
    }
    double X[2], Y[2], Z[2], IW[2];
    zu_fenster(c, buf1, &X[0], &Y[0], &Z[0], &IW[0]); zu_fenster(c, buf1 + st, &X[1], &Y[1], &Z[1], &IW[1]);
    double dx = X[1] - X[0], dy = Y[1] - Y[0], len = dx * dx + dy * dy;
    if (len < 1e-12) return;
    len = 1.0 / __builtin_sqrt(len); dx *= len; dy *= len;
    double hw = (c->linew < 1 ? 1 : c->linew) * 0.5, nx = -dy * hw, ny = dx * hw;
    double qx[4] = { X[0] + nx, X[0] - nx, X[1] - nx, X[1] + nx }, qy[4] = { Y[0] + ny, Y[0] - ny, Y[1] - ny, Y[1] + ny };
    double qz[4] = { Z[0], Z[0], Z[1], Z[1] }, qw[4] = { IW[0], IW[0], IW[1], IW[1] };
    const float* va = buf1 + 4; const float* vb2 = buf1 + st + 4;
    const float* qv[4] = { va, va, vb2, vb2 };
    int idx[2][3] = { { 0, 1, 2 }, { 0, 2, 3 } };
    for (int t = 0; t < 2; t++) {
        double x3[3], y3[3], z3[3], w3[3]; const float* v3[3];
        for (int k = 0; k < 3; k++) { int i = idx[t][k]; x3[k] = qx[i]; y3[k] = qy[i]; z3[k] = qz[i]; w3[k] = qw[i]; v3[k] = qv[i]; }
        raster_tri(d, x3, y3, z3, w3, v3[0], v3[1], v3[2], 1);
    }
}
static void punkt(struct drw* d, float* a) {
    d_flush(d);
    struct glctx* c = d->c; struct target* T = d->T; const struct glsl_prog* p = d->p; int nv = p->vary_floats;
    if (!(a[0] >= -a[3] && a[0] <= a[3] && a[1] >= -a[3] && a[1] <= a[3] && a[2] >= -a[3] && a[2] <= a[3] && a[3] > 1e-6f)) return;
    double X, Y, Z, IW; zu_fenster(c, a, &X, &Y, &Z, &IW);
    float size = a[4 + nv]; if (size < 1) size = 1;
    int rx0 = 0, ry0 = 0, rx1 = T->w, ry1 = T->h;
    if (c->caps & CAP_SCISSOR) { if (c->sc[0] > rx0) rx0 = c->sc[0]; if (c->sc[1] > ry0) ry0 = c->sc[1]; if (c->sc[0] + c->sc[2] < rx1) rx1 = c->sc[0] + c->sc[2]; if (c->sc[1] + c->sc[3] < ry1) ry1 = c->sc[1] + c->sc[3]; }
    int x0 = (int)gm_floor((float)X - size * 0.5f + 0.5f), x1 = (int)gm_floor((float)X + size * 0.5f - 0.5f); if (x1 < x0) x1 = x0;
    int y0 = (int)gm_floor((float)Y - size * 0.5f + 0.5f), y1 = (int)gm_floor((float)Y + size * 0.5f - 0.5f); if (y1 < y0) y1 = y0;
    memcpy(d->vb, a + 4, (size_t)nv * 4); memcpy(d->vbx, d->vb, (size_t)nv * 4); memcpy(d->vby, d->vb, (size_t)nv * 4);
    double zz = Z; if (zz < 0) zz = 0; if (zz > 1) zz = 1;
    for (int y = y0; y <= y1; y++) for (int x = x0; x <= x1; x++) {
        if (x < rx0 || x >= rx1 || y < ry0 || y >= ry1) continue;
        float pcx = ((float)x + 0.5f - ((float)X - size * 0.5f)) / size, pcy = 1.0f - ((float)y + 0.5f - ((float)Y - size * 0.5f)) / size;
        fragment(d, x, y, (float)zz, (float)zz, (float)zz, (float)IW, 1, 1, pcx, pcy);
    }
}

/* ═══════════════ Zeichenbefehle ═══════════════ */
static long index_lesen(const uint8_t* b, int typ, long i) {
    if (typ == GL_UNSIGNED_BYTE) return b[i];
    if (typ == GL_UNSIGNED_SHORT) { uint16_t v; memcpy(&v, b + i * 2, 2); return v; }
    uint32_t v; memcpy(&v, b + i * 4, 4); return v;
}
static int gltype_bp(int t) {
    switch (t) {
    case 0x8B5E: case 0x8B62: case 0x8DCA: case 0x8DD2: return 0;
    case 0x8B60: case 0x8DC5: case 0x8DCC: case 0x8DD4: return 1;
    case 0x8B5F: case 0x8DCB: case 0x8DD3: return 2;
    case 0x8DC1: case 0x8DC4: case 0x8DCF: case 0x8DD7: return 3;
    }
    return -1;
}
/* Uniform-Bloecke aus gebundenen Puffern laden */
static void ubo_laden(struct glctx* c, struct glprog* pr) {
    struct glsl_prog* p = pr->p;
    for (int b = 0; b < p->nblk; b++) {
        int bp = pr->blkbind[b]; if (bp < 0 || bp >= MAXUBO) continue;
        struct glbuf* gb = (struct glbuf*)tbl_get(&c->bufs, c->ubo[bp].buf); if (!gb) continue;
        long off = c->ubo[bp].off, sz = c->ubo[bp].size; if (off < 0 || off > gb->n) continue; if (sz <= 0 || off + sz > gb->n) sz = gb->n - off;
        glsl_block_laden(p, b, gb->d + off, (unsigned)sz);
    }
}
static int braucht_ableitungen(struct glctx* c, const struct glsl_prog* p) {
    if (p->fs_deriv) return 1;
    if (!p->fs_itex) return 0;
    for (int i = 0; i < p->nuni; i++) {
        const struct glsl_uni* u = &p->uni[i]; int bp = gltype_bp(u->gltype); if (bp < 0) continue;
        for (int e = 0; e < u->count; e++) {
            int unit = glsl_f2i(p->U[u->uoff + e * u->ncomp]); struct gltex* t = tex_fuer(c, unit, bp); if (!t) continue;
            const struct sparm* sp = sparm_fuer(c, t, unit);
            if (mip_filter(sp->minf) || sp->minf != sp->magf) return 1;
        }
    }
    return 0;
}

static void zeichnen(struct glctx* c, int mode, int first, int count, int itype, long ioff, int ninst, int elemente) {
    if (mode < GL_POINTS || mode > GL_TRIANGLE_FAN) { fehler(c, GL_INVALID_ENUM); return; }
    if (count < 0 || first < 0 || ninst < 0) { fehler(c, GL_INVALID_VALUE); return; }
    struct glprog* pr = (struct glprog*)tbl_get(&c->prgs, c->prog_cur);
    if (!pr || !pr->ok || !pr->p) { fehler(c, GL_INVALID_OPERATION); return; }
    if (count == 0 || ninst == 0) return;
    struct target T;
    int fst = fb_aufbau(c, c->fb_draw, 0, &T);
    if (fst != GL_FRAMEBUFFER_COMPLETE) { fehler(c, GL_INVALID_FRAMEBUFFER_OPERATION); return; }
    const uint8_t* ib = 0; long minI = first, maxI = (long)first + count - 1;
    int restart_idx_ok = 0; long restart = 0;
    if (elemente) {
        if (itype != GL_UNSIGNED_BYTE && itype != GL_UNSIGNED_SHORT && itype != GL_UNSIGNED_INT) { fehler(c, GL_INVALID_ENUM); return; }
        struct glbuf* eb = (struct glbuf*)tbl_get(&c->bufs, c->vao->ebuf);
        int tb = typ_bytes(itype);
        if (!eb || ioff < 0 || ioff % tb || ioff + (long)count * tb > eb->n) { fehler(c, GL_INVALID_OPERATION); return; }
        ib = eb->d + ioff;
        restart_idx_ok = c->ver >= 2; restart = itype == GL_UNSIGNED_BYTE ? 0xFF : itype == GL_UNSIGNED_SHORT ? 0xFFFF : 0xFFFFFFFFL;
        minI = 0x7FFFFFFF; maxI = 0;
        for (long i = 0; i < count; i++) { long v = index_lesen(ib, itype, i); if (restart_idx_ok && v == restart) continue; if (v < minI) minI = v; if (v > maxI) maxI = v; }
        if (minI > maxI) { minI = 0; maxI = -1; }
    }
    const struct glsl_prog* p = pr->p;
    for (int i = 0; i < p->nattr; i++) {
        int L = p->attr[i].loc; if (L < 0 || L >= MAXATTR) continue;
        const struct attrib* a = &c->vao->a[L]; if (!a->en) continue;
        struct glbuf* b = (struct glbuf*)tbl_get(&c->bufs, a->buf); if (!b) { fehler(c, GL_INVALID_OPERATION); return; }
        long stride = a->stride ? a->stride : (long)attr_elbytes(a);
        long last = a->div ? (long)(ninst - 1) / a->div : maxI;
        if (last >= 0 && a->off + last * stride + (long)attr_elbytes(a) > b->n) { fehler(c, GL_INVALID_OPERATION); return; }
    }
    struct gltf* tf = 0;
    if (pr->ntfv && c->tf_cur >= 0) { struct gltf* t = c->tf_cur ? (struct gltf*)tbl_get(&c->tfs, c->tf_cur) : &c->tf0; if (t && t->active && !t->paused) tf = t; }
    vorloeschen(c);
    ubo_laden(c, pr);
    struct drw* d = (struct drw*)calloc(1, sizeof *d); if (!d) { fehler(c, GL_OUT_OF_MEMORY); return; }
    d->c = c; d->p = p; d->T = &T; d->pr = pr; d->tf = tf;
    d->stride = 4 + p->vary_floats + 1;
    d->tfn = tf ? (pr->tfmode == GL_SEPARATE_ATTRIBS ? 0 : 0) + pr->tfstride : 0;
    if (tf && pr->tfmode == GL_SEPARATE_ATTRIBS) { int s = 0; for (int j = 0; j < pr->ntfv; j++) s += pr->tfv[j].size; d->tfn = s; }
    d->rec = d->stride + d->tfn;
    for (int k = 0, o = 0; k < p->nvary; k++) { if (p->vary[k].flat) { d->flato[d->nflat] = o; d->flats[d->nflat] = p->vary[k].size; d->nflat++; } o += p->vary[k].size; }
    c->cp = p; struct glsl_tex tx = { sample_cb, size_cb, c }; c->tx = &tx;
    c->need_deriv = braucht_ableitungen(c, p);
    memset(c->omap, 0, sizeof c->omap);
    for (int i = 0; i < p->nout; i++) {
        const struct glsl_fout* o = &p->out[i];
        for (int e = 0; e < o->count; e++) { int slot = o->loc + e; if (slot >= 0 && slot < MAXDRAW) { c->omap[slot].ok = 1; c->omap[slot].goff = o->goff + e * o->ncomp; c->omap[slot].ncomp = o->ncomp; c->omap[slot].cls = o->cls; } }
    }
    int vf = p->vary_floats + 4;
    c->fsg = (float*)malloc((size_t)(p->fs_g ? p->fs_g : 1) * 4); d->vsg = (float*)malloc((size_t)(p->vs_g ? p->vs_g : 1) * 4);
    d->vtmp = (float*)malloc((size_t)d->rec * 4); d->clipA = (float*)malloc((size_t)d->stride * 12 * 4); d->clipB = (float*)malloc((size_t)d->stride * 12 * 4);
    d->vb = (float*)malloc((size_t)vf * 4); d->vbx = (float*)malloc((size_t)vf * 4); d->vby = (float*)malloc((size_t)vf * 4);
    long span = maxI - minI + 1;
    if (span > 0 && span * d->rec <= 8L * 1024 * 1024) { d->cache = (float*)malloc((size_t)span * d->rec * 4); d->done = (uint8_t*)calloc((size_t)span, 1); d->cmin = minI; d->cn = span; if (!d->cache || !d->done) { free(d->cache); free(d->done); d->cache = 0; d->done = 0; } }
    int32_t* ids = 0;
    if (elemente) { ids = (int32_t*)malloc((size_t)count * 4); if (ids) for (long i = 0; i < count; i++) { long v = index_lesen(ib, itype, i); ids[i] = restart_idx_ok && v == restart ? -1 : (int32_t)v; } }
    if (!c->fsg || !d->vsg || !d->vtmp || !d->clipA || !d->clipB || !d->vb || !d->vbx || !d->vby || (elemente && !ids)) { fehler(c, GL_OUT_OF_MEMORY); goto ende; }
    d->verwerfen = (c->caps & CAP_RDISCARD) != 0;
    d->fsg = c->fsg; d->ymin = 0x7FFFFFFF; d->ymax = -1;
    if (mode >= GL_TRIANGLES && !d->verwerfen && (long)T.w * T.h >= 2048 && par_kerne() > 1) {
        d->recsz = (size_t)(104 + 16 * p->vary_floats + 7) & ~(size_t)7; d->captl = (long)(2 * 1024 * 1024 / d->recsz); if (d->captl > 8192) d->captl = 8192; if (d->captl < 16) d->captl = 16;
        d->tl = (uint8_t*)malloc((size_t)d->captl * d->recsz); d->par = d->tl != 0;
    }
    float* local = (float*)malloc((size_t)d->rec * 4 * 3);
    if (!local) { fehler(c, GL_OUT_OF_MEMORY); goto ende; }
    for (int inst = 0; inst < ninst; inst++) {
        d->inst = inst; if (d->done) memset(d->done, 0, (size_t)d->cn);
        float* vtx[3];
        #define VID(k) (ids ? (long)ids[(k)] : (long)first + (k))
        #define ECKE(k, slot) do { float* r_ = vertex_holen(d, VID(k)); memcpy(local + (size_t)(slot) * d->rec, r_, (size_t)d->rec * 4); vtx[slot] = local + (size_t)(slot) * d->rec; } while (0)
        #define PRIM1(fn1) do { float* tv_[1] = { vtx[0] }; tf_prim(d, tv_, 1); d->pv = vtx[0] + 4; if (!d->verwerfen) fn1; } while (0)
        #define PRIM2(fn2) do { float* tv_[2] = { vtx[0], vtx[1] }; tf_prim(d, tv_, 2); d->pv = vtx[1] + 4; if (!d->verwerfen) fn2; } while (0)
        #define PRIM3(fn3) do { float* tv_[3] = { vtx[0], vtx[1], vtx[2] }; tf_prim(d, tv_, 3); d->pv = vtx[2] + 4; if (!d->verwerfen) fn3; } while (0)
        long s0 = 0;
        for (long e = 0; e <= count; e++) {
            if (e < count && !(ids && ids[e] < 0)) continue;
            long n = e - s0; long o = s0; s0 = e + 1;       /* Teilstrecke [o, o+n) */
            if (n <= 0) continue;
            #define V(j) ((int)(o + (j)))
            switch (mode) {
            case GL_POINTS: for (int k = 0; k < n; k++) { ECKE(V(k), 0); PRIM1(punkt(d, vtx[0])); } break;
            case GL_LINES: for (long k = 0; k + 1 < n; k += 2) { ECKE(V(k), 0); ECKE(V(k + 1), 1); PRIM2(linie(d, vtx[0], vtx[1])); } break;
            case GL_LINE_STRIP: for (long k = 0; k + 1 < n; k++) { ECKE(V(k), 0); ECKE(V(k + 1), 1); PRIM2(linie(d, vtx[0], vtx[1])); } break;
            case GL_LINE_LOOP: if (n >= 2) { for (long k = 0; k < n; k++) { ECKE(V(k), 0); ECKE(V((k + 1) % n), 1); PRIM2(linie(d, vtx[0], vtx[1])); } } break;
            case GL_TRIANGLES: for (long k = 0; k + 2 < n; k += 3) { ECKE(V(k), 0); ECKE(V(k + 1), 1); ECKE(V(k + 2), 2); PRIM3(dreieck(d, vtx[0], vtx[1], vtx[2])); } break;
            case GL_TRIANGLE_STRIP: for (long k = 0; k + 2 < n; k++) { if (k & 1) { ECKE(V(k + 1), 0); ECKE(V(k), 1); } else { ECKE(V(k), 0); ECKE(V(k + 1), 1); } ECKE(V(k + 2), 2); PRIM3(dreieck(d, vtx[0], vtx[1], vtx[2])); } break;
            case GL_TRIANGLE_FAN: for (long k = 1; k + 1 < n; k++) { ECKE(V(0), 0); ECKE(V(k), 1); ECKE(V(k + 1), 2); PRIM3(dreieck(d, vtx[0], vtx[1], vtx[2])); } break;
            }
            #undef V
        }
        #undef ECKE
        #undef VID
        #undef PRIM1
        #undef PRIM2
        #undef PRIM3
    }
    free(local);
    d_flush(d);
    c->samples += d->samples;
    c->dirty = 1;
ende:
    free(d->tl);
    free(ids);
    free(c->fsg); c->fsg = 0; free(d->vsg); free(d->vtmp); free(d->clipA); free(d->clipB); free(d->vb); free(d->vbx); free(d->vby); free(d->cache); free(d->done); free(d);
    c->cp = 0; c->tx = 0;
}

/* ═══════════════ Anbindung an die Zeichenflaeche (canvas.c) ═══════════════ */
extern uint32_t* cv_gl_flaeche(struct dom_node* n, int* w, int* h);       /* Flaeche des Knotens (legt sie an), markiert sie als GL */
extern void cv_gl_gemalt(struct dom_node* n);                             /* neu zu zeichnen */
extern void cv_gl_hook(void (*fn)(struct dom_node*));

static struct glctx* ctx_von(struct dom_node* n) { for (int i = 0; i < g_nctx; i++) if (g_ctx[i] && g_ctx[i]->node == n) return g_ctx[i]; return 0; }

/* antialias: true -> Kantenglaettung beim Anzeigen. Der Rasterizer rechnet mit einer Abtastung je Pixel; statt Mehrfachabtastung glaettet dieser Nachfilter (nach Art von FXAA)
 * nur Pixel an harten Helligkeitskanten: Gewichtung 2:1:1:1:1 mit den vier Nachbarn. Flaechen ohne Kante bleiben unveraendert. */
static void aa_nachfilter(uint32_t* px, int w, int h) {
    uint32_t* q = (uint32_t*)malloc((size_t)w * h * 4); if (!q) return;
    memcpy(q, px, (size_t)w * h * 4);
    #define LUMA(v) ((((v) >> 16 & 255) * 77 + ((v) >> 8 & 255) * 150 + ((v) & 255) * 29 + ((v) >> 24) * 8) >> 8)
    for (int y = 1; y < h - 1; y++) for (int x = 1; x < w - 1; x++) {
        uint32_t m = q[(size_t)y * w + x], n = q[(size_t)(y - 1) * w + x], so = q[(size_t)(y + 1) * w + x], e = q[(size_t)y * w + x + 1], we = q[(size_t)y * w + x - 1];
        int lm = LUMA(m), ln = LUMA(n), ls = LUMA(so), le = LUMA(e), lw = LUMA(we);
        int mx = lm, mn = lm; if (ln > mx) mx = ln; if (ln < mn) mn = ln; if (ls > mx) mx = ls; if (ls < mn) mn = ls; if (le > mx) mx = le; if (le < mn) mn = le; if (lw > mx) mx = lw; if (lw < mn) mn = lw;
        int rng = mx - mn; if (rng < 24 || rng < (mx >> 3)) continue;
        uint32_t out = 0;
        for (int sh = 0; sh < 32; sh += 8) {
            uint32_t v = (((m >> sh) & 255) * 2 + ((n >> sh) & 255) + ((so >> sh) & 255) + ((e >> sh) & 255) + ((we >> sh) & 255)) / 6;
            out |= v << sh;
        }
        px[(size_t)y * w + x] = out;
    }
    #undef LUMA
    free(q);
}

static void praesentieren(struct dom_node* n) {
    struct glctx* c = ctx_von(n); if (!c || !c->dirty || !c->c) return;
    int w = 0, h = 0; uint32_t* px = cv_gl_flaeche(n, &w, &h);
    if (!px || w != c->w || h != c->h) return;
    for (int y = 0; y < h; y++) {
        const uint8_t* s = c->c + (size_t)(h - 1 - y) * w * 4; uint32_t* d = px + (size_t)y * w;
        for (int x = 0; x < w; x++, s += 4) {
            uint32_t r = s[0], g = s[1], b = s[2], a = c->a_alpha ? s[3] : 255;
            if (c->a_alpha && !c->a_premul) { r = r * a / 255; g = g * a / 255; b = b * a / 255; }
            else if (c->a_alpha) { if (r > a) r = a; if (g > a) g = a; if (b > a) b = a; }
            d[x] = (a << 24) | (r << 16) | (g << 8) | b;
        }
    }
    if (c->a_aa && w >= 3 && h >= 3) aa_nachfilter(px, w, h);
    c->dirty = 0;
    if (!c->a_preserve) c->needclear = 1;
}

static void ctx_loeschen(struct glctx* c) {
    free(c->c); free(c->d); free(c->s); c->c = 0; c->d = 0; c->s = 0;
}
static int puffer_anlegen(struct glctx* c, int w, int h) {
    ctx_loeschen(c); c->w = w; c->h = h;
    c->c = (uint8_t*)calloc((size_t)w * h, 4);
    if (c->a_depth) { c->d = (float*)malloc((size_t)w * h * 4); if (c->d) for (long i = 0; i < (long)w * h; i++) c->d[i] = 1.0f; }
    if (c->a_stencil) c->s = (uint8_t*)calloc((size_t)w * h, 1);
    c->vp[0] = c->vp[1] = 0; c->vp[2] = w; c->vp[3] = h; c->sc[0] = c->sc[1] = 0; c->sc[2] = w; c->sc[3] = h;
    c->dirty = 1; c->needclear = 0;
    return c->c != 0;
}
static void zustand_grund(struct glctx* c) {
    c->caps = 0; c->clearc[0] = c->clearc[1] = c->clearc[2] = c->clearc[3] = 0; c->cleard = 1; c->clears = 0;
    for (int i = 0; i < 4; i++) c->cmask[i] = 1; c->dmask = 1; c->smask[0] = c->smask[1] = 0xFF;
    c->depthfunc = GL_LESS; c->dr_n = 0; c->dr_f = 1;
    for (int i = 0; i < 2; i++) { c->st[i].func = GL_ALWAYS; c->st[i].ref = 0; c->st[i].mask = 0xFF; c->st[i].fail = c->st[i].zfail = c->st[i].zpass = GL_KEEP; }
    c->bsrc_rgb = c->bsrc_a = GL_ONE; c->bdst_rgb = c->bdst_a = GL_ZERO; c->beq_rgb = c->beq_a = GL_FUNC_ADD; c->bc[0] = c->bc[1] = c->bc[2] = c->bc[3] = 0;
    c->cull = GL_BACK; c->front = GL_CCW; c->linew = 1; c->po_f = c->po_u = 0;
    c->ufl = 0; c->upm = 0; c->ualign = 4; c->palign = 4; c->urow = c->uimgh = c->uskpx = c->uskpr = c->uskpi = 0; c->prow = c->pskpx = c->pskpr = 0;
    c->def_drawbuf = c->def_readbuf = GL_BACK;
    for (int i = 0; i < MAXATTR; i++) { c->cattr[i].f[0] = c->cattr[i].f[1] = c->cattr[i].f[2] = 0; c->cattr[i].f[3] = 1; c->cattr_t[i] = 0; }
}

/* ═══════════════ Uniforms ═══════════════ */
/* cls: 0 float, 1 int, 2 uint, 3 bool, 4 Sampler; cols x rows (Vektor: 1 x n) */
static int ut_info(int gt, int* cls, int* cols, int* rows) {
    *cols = 1;
    switch (gt) {
    case GLT_FLOAT: *cls = 0; *rows = 1; return 1; case GLT_FLOAT_VEC2: *cls = 0; *rows = 2; return 1; case GLT_FLOAT_VEC3: *cls = 0; *rows = 3; return 1; case GLT_FLOAT_VEC4: *cls = 0; *rows = 4; return 1;
    case GLT_INT: *cls = 1; *rows = 1; return 1; case GLT_INT_VEC2: *cls = 1; *rows = 2; return 1; case GLT_INT_VEC3: *cls = 1; *rows = 3; return 1; case GLT_INT_VEC4: *cls = 1; *rows = 4; return 1;
    case GLT_UINT: *cls = 2; *rows = 1; return 1; case GLT_UINT_VEC2: *cls = 2; *rows = 2; return 1; case GLT_UINT_VEC3: *cls = 2; *rows = 3; return 1; case GLT_UINT_VEC4: *cls = 2; *rows = 4; return 1;
    case GLT_BOOL: *cls = 3; *rows = 1; return 1; case GLT_BOOL_VEC2: *cls = 3; *rows = 2; return 1; case GLT_BOOL_VEC3: *cls = 3; *rows = 3; return 1; case GLT_BOOL_VEC4: *cls = 3; *rows = 4; return 1;
    case GLT_MAT2: *cls = 0; *cols = 2; *rows = 2; return 1; case GLT_MAT3: *cls = 0; *cols = 3; *rows = 3; return 1; case GLT_MAT4: *cls = 0; *cols = 4; *rows = 4; return 1;
    case GLT_MAT2x3: *cls = 0; *cols = 2; *rows = 3; return 1; case GLT_MAT2x4: *cls = 0; *cols = 2; *rows = 4; return 1;
    case GLT_MAT3x2: *cls = 0; *cols = 3; *rows = 2; return 1; case GLT_MAT3x4: *cls = 0; *cols = 3; *rows = 4; return 1;
    case GLT_MAT4x2: *cls = 0; *cols = 4; *rows = 2; return 1; case GLT_MAT4x3: *cls = 0; *cols = 4; *rows = 3; return 1;
    }
    if (gltype_bp(gt) >= 0) { *cls = 4; *rows = 1; return 1; }
    *cls = 0; *rows = 1; return 0;
}
static float* uni_ziel(struct glprog* pr, int loc, struct glsl_uni** ue, int* elem) {
    if (!pr || !pr->p || loc < 0) return 0;
    int e = loc / 1024, el = loc % 1024; if (e >= pr->p->nuni) return 0;
    struct glsl_uni* u = &pr->p->uni[e]; if (el >= u->count) return 0;
    *ue = u; *elem = el; return pr->p->U + u->uoff + el * u->ncomp;
}

#define RET1(val) do { r->v[0] = (double)(val); r->nv = 1; return 1; } while (0)
#define A(i) ((i) < na ? a[i] : 0.0)
#define AI(i) ((int)((i) < na ? a[i] : 0.0))

static int uniform_schreiben(struct glctx* c, const double* a, int na, const void* buf, unsigned blen) {
    struct glprog* pr = (struct glprog*)tbl_get(&c->prgs, c->prog_cur); if (!pr) { fehler(c, GL_INVALID_OPERATION); return 0; }
    int loc = AI(0), kind = AI(1), nc = AI(2);
    if (loc < 0) return 1;
    struct glsl_uni* u; int el; float* dst = uni_ziel(pr, loc, &u, &el);
    if (!dst) { fehler(c, GL_INVALID_OPERATION); return 0; }
    int cls, cols, rows; ut_info(u->gltype, &cls, &cols, &rows);
    if (cols != 1 || rows != nc) { fehler(c, GL_INVALID_OPERATION); return 0; }
    if ((kind == 0 && (cls != 0 && cls != 3)) || (kind == 1 && (cls != 1 && cls != 3 && cls != 4)) || (kind == 2 && (cls != 2 && cls != 3))) { fehler(c, GL_INVALID_OPERATION); return 0; }
    int n = 1; double tmp[4]; const float* fs = 0; const int32_t* is = 0;
    if (buf) { n = (int)(blen / 4 / (unsigned)nc); if (kind) is = (const int32_t*)buf; else fs = (const float*)buf; if (n < 1) { fehler(c, GL_INVALID_VALUE); return 0; } }
    else for (int k = 0; k < nc; k++) tmp[k] = A(3 + k);
    if (n > u->count - el) n = u->count - el;
    if (cls == 4) { for (int i = 0; i < n; i++) { int v = buf ? is[i] : (int)tmp[0]; if (v < 0 || v >= MAXUNITS) { fehler(c, GL_INVALID_VALUE); return 0; } } }
    for (int i = 0; i < n; i++) for (int k = 0; k < nc; k++) {
        float o;
        if (kind == 0) { float v = buf ? fs[i * nc + k] : (float)tmp[k]; o = cls == 3 ? (v != 0 ? 1.0f : 0.0f) : v; }
        else if (kind == 1) { int32_t v = buf ? is[i * nc + k] : (int32_t)tmp[k]; o = cls == 3 ? (v != 0 ? 1.0f : 0.0f) : glsl_i2f(v); }
        else { uint32_t v = buf ? (uint32_t)is[i * nc + k] : (uint32_t)(int64_t)tmp[k]; o = cls == 3 ? (v != 0 ? 1.0f : 0.0f) : glsl_i2f((int32_t)v); }
        dst[i * nc + k] = o;
    }
    return 1;
}
static int matrix_schreiben(struct glctx* c, const double* a, int na, const void* buf, unsigned blen) {
    struct glprog* pr = (struct glprog*)tbl_get(&c->prgs, c->prog_cur); if (!pr) { fehler(c, GL_INVALID_OPERATION); return 0; }
    int loc = AI(0), cols = AI(1), rows = AI(2), tr = AI(3);
    if (loc < 0) return 1;
    struct glsl_uni* u; int el; float* dst = uni_ziel(pr, loc, &u, &el);
    if (!dst || !buf) { fehler(c, GL_INVALID_OPERATION); return 0; }
    int cls, uc, ur; ut_info(u->gltype, &cls, &uc, &ur);
    if (cls != 0 || uc != cols || ur != rows || (uc == 1)) { fehler(c, GL_INVALID_OPERATION); return 0; }
    int per = cols * rows; int n = (int)(blen / 4 / (unsigned)per); if (n < 1) { fehler(c, GL_INVALID_VALUE); return 0; } if (n > u->count - el) n = u->count - el;
    const float* f = (const float*)buf;
    for (int i = 0; i < n; i++) for (int cc = 0; cc < cols; cc++) for (int rr = 0; rr < rows; rr++) dst[i * per + cc * rows + rr] = tr ? f[i * per + rr * cols + cc] : f[i * per + cc * rows + rr];
    return 1;
}

/* Aktive Uniforms einschliesslich der Mitglieder von Bloecken (Index: erst Standard-Uniforms, dann Bloecke der Reihe nach) */
static int akt_uni_zahl(const struct glsl_prog* p) { int n = p->nuni; for (int b = 0; b < p->nblk; b++) n += p->blk[b].nleaf; return n; }
static const struct glsl_leaf* leaf_von(const struct glsl_prog* p, int idx, int* blk) {
    idx -= p->nuni;
    for (int b = 0; b < p->nblk; b++) { if (idx < p->blk[b].nleaf) { *blk = b; return &p->blk[b].leaf[idx]; } idx -= p->blk[b].nleaf; }
    return 0;
}

static int attrib_loc_cb(void* ud, const char* name) {
    struct glprog* pr = (struct glprog*)ud;
    for (int i = 0; i < pr->nbind; i++) if (!strcmp(pr->bind[i].name, name)) return pr->bind[i].loc;
    return -1;
}
static void prog_neu_binden(struct glctx* c, struct glprog* pr) {
    glsl_prog_free(pr->p); pr->p = 0; pr->ok = 0; pr->log[0] = 0; pr->ntfv = 0; pr->tfstride = 0;
    if (!pr->vs || !pr->fs || !pr->vs->ok || !pr->fs->ok) { strcpy(pr->log, "ERROR: Shader nicht (erfolgreich) uebersetzt\n"); return; }
    pr->p = glsl_link(pr->vs->sh, pr->fs->sh, attrib_loc_cb, pr, pr->log, sizeof pr->log);
    pr->ok = pr->p != 0;
    if (pr->p) for (int i = 0; i < pr->p->nattr; i++) if (pr->p->attr[i].loc >= MAXATTR) { pr->ok = 0; strcpy(pr->log, "ERROR: Attributposition zu gross\n"); glsl_prog_free(pr->p); pr->p = 0; break; }
    if (pr->ok && pr->ntfn) {
        if (pr->tfmode == GL_SEPARATE_ATTRIBS && pr->ntfn > 4) { pr->ok = 0; strcpy(pr->log, "ERROR: zu viele Transform-Feedback-Varyings fuer SEPARATE_ATTRIBS\n"); }
        for (int i = 0; pr->ok && i < pr->ntfn && i < MAXTFB; i++) {
            struct tfvar* tv = &pr->tfv[i]; int off, size, gt;
            if (!glsl_vs_ausgabe(pr->p, pr->tfnames[i], &off, &size, &gt)) { pr->ok = 0; { const char* m = "ERROR: Transform-Feedback-Varying nicht gefunden: "; int l = 0; while (*m) pr->log[l++] = *m++; for (const char* q = pr->tfnames[i]; *q && l < 300; q++) pr->log[l++] = *q; pr->log[l++] = 10; pr->log[l] = 0; } break; }
            strcpy(tv->name, pr->tfnames[i]); tv->off = off; tv->size = size; tv->gltype = gt; pr->tfstride += size;
        }
        if (pr->ok) pr->ntfv = pr->ntfn < MAXTFB ? pr->ntfn : MAXTFB;
        else { glsl_prog_free(pr->p); pr->p = 0; }
    }
    (void)c;
}

/* ═══════════════ Hilfen fuer die Operationen ═══════════════ */
static void rb_frei(struct glrb* rb) { img_frei(&rb->im); free(rb); }
static void tex_frei(struct gltex* t) { tex_stufen_frei(t); free(t); }

static int* buf_slot(struct glctx* c, int target) {
    switch (target) { case GL_ARRAY_BUFFER: return &c->arr_buf; case GL_ELEMENT_ARRAY_BUFFER: return &c->vao->ebuf; }
    if (c->ver < 2) return 0;
    switch (target) {
    case GL_COPY_READ_BUFFER: return &c->copyr_buf; case GL_COPY_WRITE_BUFFER: return &c->copyw_buf;
    case GL_PIXEL_PACK_BUFFER: return &c->pbo_pack; case GL_PIXEL_UNPACK_BUFFER: return &c->pbo_unpack;
    case GL_UNIFORM_BUFFER: return &c->ubo_gen; case GL_TRANSFORM_FEEDBACK_BUFFER: return &c->tf_gen;
    }
    return 0;
}
static void buf_entbinden(struct glctx* c, int id) {
    if (c->arr_buf == id) c->arr_buf = 0; if (c->copyr_buf == id) c->copyr_buf = 0; if (c->copyw_buf == id) c->copyw_buf = 0;
    if (c->pbo_pack == id) c->pbo_pack = 0; if (c->pbo_unpack == id) c->pbo_unpack = 0; if (c->ubo_gen == id) c->ubo_gen = 0; if (c->tf_gen == id) c->tf_gen = 0;
    if (c->vao->ebuf == id) c->vao->ebuf = 0;
    for (int i = 0; i < MAXUBO; i++) if (c->ubo[i].buf == id) c->ubo[i].buf = 0;
    for (int i = 0; i < MAXTFB; i++) if (c->tf0.buf[i] == id) c->tf0.buf[i] = 0;
    for (int k = 0; k < c->tfs.n; k++) { struct gltf* t = (struct gltf*)c->tfs.p[k]; if (t) for (int i = 0; i < MAXTFB; i++) if (t->buf[i] == id) t->buf[i] = 0; }
}

static int sparm_setzen(struct sparm* s, int pn, double dv, struct gltex* t, int ver) {
    int v = (int)dv;
    switch (pn) {
    case GL_TEXTURE_MIN_FILTER: if (!((v >= GL_NEAREST && v <= GL_LINEAR) || (v >= GL_NEAREST_MIPMAP_NEAREST && v <= GL_LINEAR_MIPMAP_LINEAR))) return GL_INVALID_ENUM; s->minf = v; return 0;
    case GL_TEXTURE_MAG_FILTER: if (v != GL_NEAREST && v != GL_LINEAR) return GL_INVALID_ENUM; s->magf = v; return 0;
    case GL_TEXTURE_WRAP_S: case GL_TEXTURE_WRAP_T: case GL_TEXTURE_WRAP_R:
        if (v != GL_REPEAT && v != GL_CLAMP_TO_EDGE && v != GL_MIRRORED_REPEAT) return GL_INVALID_ENUM;
        if (pn == GL_TEXTURE_WRAP_R && ver < 2) return GL_INVALID_ENUM;
        if (pn == GL_TEXTURE_WRAP_S) s->wraps = v; else if (pn == GL_TEXTURE_WRAP_T) s->wrapt = v; else s->wrapr = v; return 0;
    case GL_TEXTURE_COMPARE_MODE: if (ver < 2 || (v != GL_NONE && v != GL_COMPARE_REF_TO_TEXTURE)) return GL_INVALID_ENUM; s->cmpmode = v; return 0;
    case GL_TEXTURE_COMPARE_FUNC: if (ver < 2 || v < GL_NEVER || v > GL_ALWAYS) return GL_INVALID_ENUM; s->cmpfunc = v; return 0;
    case GL_TEXTURE_MIN_LOD: if (ver < 2) return GL_INVALID_ENUM; s->minlod = (float)dv; return 0;
    case GL_TEXTURE_MAX_LOD: if (ver < 2) return GL_INVALID_ENUM; s->maxlod = (float)dv; return 0;
    case GL_TEXTURE_LOD_BIAS: if (ver < 2 || t) return GL_INVALID_ENUM; s->lodbias = (float)dv; return 0;
    case GL_TEXTURE_BASE_LEVEL: if (ver < 2 || !t) return GL_INVALID_ENUM; if (v < 0) return GL_INVALID_VALUE; t->base = v; return 0;
    case GL_TEXTURE_MAX_LEVEL: if (ver < 2 || !t) return GL_INVALID_ENUM; if (v < 0) return GL_INVALID_VALUE; t->maxl = v; return 0;
    case GL_TEXTURE_MAX_ANISOTROPY: return 0;
    }
    return GL_INVALID_ENUM;
}
static struct gltex* texziel(struct glctx* c, int target, int* face, int* bp) {
    *face = 0;
    if (target == GL_TEXTURE_2D) *bp = 0;
    else if (target >= GL_TEXTURE_CUBE_MAP_POSITIVE_X && target < GL_TEXTURE_CUBE_MAP_POSITIVE_X + 6) { *bp = 1; *face = target - GL_TEXTURE_CUBE_MAP_POSITIVE_X; }
    else if (target == GL_TEXTURE_CUBE_MAP) *bp = 1;
    else if (target == GL_TEXTURE_3D) *bp = 2; else if (target == GL_TEXTURE_2D_ARRAY) *bp = 3; else { *bp = -1; return 0; }
    if (c->ver < 2 && *bp >= 2) { *bp = -1; return 0; }
    return (struct gltex*)tbl_get(&c->texs, c->unit_tex[c->unit][*bp]);
}

/* texImage/texSubImage: a = (target, level, [ifmt,] ...) siehe qjs_prelude.js */
static void op_teximage(struct glctx* c, const double* a, int na, const void* buf, unsigned blen, int sub) {
    int target = AI(0), level = AI(1);
    int bp, face; struct gltex* t = texziel(c, target, &face, &bp);
    if (bp < 0 || (target == GL_TEXTURE_CUBE_MAP && 1)) { fehler(c, GL_INVALID_ENUM); return; }
    if (!t) { fehler(c, GL_INVALID_OPERATION); return; }
    int xo = 0, yo = 0, zo = 0, w, h, d, format, type, ifmt = 0; long srcoff;
    if (sub) { xo = AI(2); yo = AI(3); zo = AI(4); w = AI(5); h = AI(6); d = AI(7); format = AI(8); type = AI(9); srcoff = (long)A(10); }
    else { ifmt = AI(2); w = AI(3); h = AI(4); d = AI(5); format = AI(7); type = AI(8); srcoff = (long)A(9); if (AI(6) != 0) { fehler(c, GL_INVALID_VALUE); return; } }
    if (level < 0 || level >= MAXTEXLV || w < 0 || h < 0 || d < 0 || w > MAXTEXSIZE || h > MAXTEXSIZE) { fehler(c, GL_INVALID_VALUE); return; }
    if ((bp == 2 && d > MAXTEX3D) || (bp == 3 && d > MAXLAYERS) || (bp < 2 && d != 1)) { fehler(c, GL_INVALID_VALUE); return; }
    if (bp == 1 && w != h && !sub) { /* wird bei der Vollstaendigkeitspruefung erfasst */ }
    const uint8_t* src = 0; long srclen = 0;
    if (c->ver >= 2 && c->pbo_unpack) {
        struct glbuf* gb = (struct glbuf*)tbl_get(&c->bufs, c->pbo_unpack); if (!gb) { fehler(c, GL_INVALID_OPERATION); return; }
        if (srcoff < 0 || srcoff > gb->n) { fehler(c, GL_INVALID_VALUE); return; }
        src = gb->d + srcoff; srclen = gb->n - srcoff;
    } else if (buf) { src = (const uint8_t*)buf; srclen = (long)blen; }
    struct img* L = &t->lv[face][level];
    if (!sub) {
        if (t->immutable) { fehler(c, GL_INVALID_OPERATION); return; }
        int rf = ifmt_aufloesen(ifmt, format, type, c->ver); const struct fmt* F = rf ? fmt_von(rf) : 0;
        if (!F) { fehler(c, GL_INVALID_ENUM); return; }
        if (c->ver == 1 && ifmt != format) { fehler(c, GL_INVALID_OPERATION); return; }
        if (!fmt_komp(F, format, type)) { fehler(c, GL_INVALID_OPERATION); return; }
        if (!img_neu(L, F, w, h, d)) { fehler(c, GL_OUT_OF_MEMORY); return; }
        tex_ungueltig(t);
        if (src) { int e = pixel_laden(c, L, 0, 0, 0, w, h, d, format, type, src, srclen); if (e) fehler(c, e); }
    } else {
        if (!L->px) { fehler(c, GL_INVALID_OPERATION); return; }
        if (xo < 0 || yo < 0 || zo < 0 || xo + w > L->w || yo + h > L->h || zo + d > L->d) { fehler(c, GL_INVALID_VALUE); return; }
        if (!fmt_komp(L->F, format, type)) { fehler(c, GL_INVALID_OPERATION); return; }
        if (src) { int e = pixel_laden(c, L, xo, yo, zo, w, h, d, format, type, src, srclen); if (e) fehler(c, e); }
        tex_ungueltig(t);
    }
}
static void op_texstorage(struct glctx* c, const double* a, int na) {
    int target = AI(0), levels = AI(1), ifmt = AI(2), w = AI(3), h = AI(4), d = AI(5);
    int bp, face; struct gltex* t = texziel(c, target, &face, &bp);
    if (bp < 0 || (target >= GL_TEXTURE_CUBE_MAP_POSITIVE_X && target < GL_TEXTURE_CUBE_MAP_POSITIVE_X + 6)) { fehler(c, GL_INVALID_ENUM); return; }
    if (c->ver < 2) { fehler(c, GL_INVALID_OPERATION); return; }
    if (!t) { fehler(c, GL_INVALID_OPERATION); return; }
    const struct fmt* F = fmt_von(ifmt);
    if (!F || (F->fl & FL_LEG) || F->base == 0x1901) { fehler(c, GL_INVALID_ENUM); return; }
    if (levels < 1 || w < 1 || h < 1 || d < 1 || w > MAXTEXSIZE || h > MAXTEXSIZE) { fehler(c, GL_INVALID_VALUE); return; }
    if ((bp == 2 && d > MAXTEX3D) || (bp == 3 && d > MAXLAYERS) || (bp < 2 && d != 1)) { fehler(c, GL_INVALID_VALUE); return; }
    if (t->immutable) { fehler(c, GL_INVALID_OPERATION); return; }
    int mx = imax_(w, imax_(h, bp == 2 ? d : 1)), maxlv = 1; while (mx > 1) { mx >>= 1; maxlv++; }
    if (levels > maxlv || levels > MAXTEXLV) { fehler(c, GL_INVALID_OPERATION); return; }
    int nf = bp == 1 ? 6 : 1;
    for (int f = 0; f < nf; f++) for (int l = 0; l < MAXTEXLV; l++) img_frei(&t->lv[f][l]);
    for (int f = 0; f < nf; f++) for (int l = 0; l < levels; l++) {
        if (!img_neu(&t->lv[f][l], F, lvl_dim(w, l), lvl_dim(h, l), bp == 2 ? lvl_dim(d, l) : d)) { fehler(c, GL_OUT_OF_MEMORY); return; }
    }
    t->immutable = 1; t->nimm = levels; tex_ungueltig(t);
}

/* Pixel aus dem Lesepuffer in ein Bild kopieren (copyTexImage/copyTexSubImage) */
static int copy_aus_fb(struct glctx* c, struct img* im, int xo, int yo, int zo, int x, int y, int w, int h) {
    struct target T; if (!ziel_holen(c, 1, &T)) return GL_INVALID_FRAMEBUFFER_OPERATION;
    if (!T.cb[0].p) return GL_INVALID_OPERATION;
    const struct fmt* SF = T.cb[0].F; const struct fmt* DF = im->F;
    if (DF->kind == K_D || (fmt_ganzzahl(SF) != fmt_ganzzahl(DF)) || (SF->kind == K_I) != (DF->kind == K_I)) return GL_INVALID_OPERATION;
    int sb = bpt(SF), db = bpt(DF);
    for (int yy = 0; yy < h; yy++) for (int xx = 0; xx < w; xx++) {
        int sx = x + xx, sy = y + yy; if (sx < 0 || sy < 0 || sx >= T.w || sy >= T.h) continue;
        struct tv v; tx_get(T.cb[0].p + ((size_t)sy * T.w + sx) * sb, SF, &v);
        if (T.default_fb && !c->a_alpha) v.f[3] = 1;
        if (DF->fl & FL_LEG) { if (DF->base == GL_ALPHA) { v.f[0] = v.f[1] = v.f[2] = 0; } else { v.f[1] = v.f[2] = v.f[0]; if (DF->base == GL_LUMINANCE) v.f[3] = 1; } }
        tx_put(im->px + ((((size_t)zo * im->h) + yo + yy) * im->w + xo + xx) * db, DF, &v);
    }
    return 0;
}

/* Renderbuffer-Speicher */
static int rb_speicher(struct glctx* c, struct glrb* rb, int f, int w, int h, int samples) {
    if (f == GL_RGBA) f = GL_RGBA8; else if (f == GL_RGB) f = GL_RGB8;
    else if (f == GL_DEPTH_STENCIL) f = GL_DEPTH24_STENCIL8; else if (f == GL_DEPTH_COMPONENT) f = GL_DEPTH_COMPONENT24;
    const struct fmt* F = fmt_von(f);
    if (!F || (F->fl & FL_LEG)) return GL_INVALID_ENUM;
    if (F->kind != K_D && !(F->fl & FL_REND)) return GL_INVALID_ENUM;
    if (c->ver < 2 && !(f == GL_RGBA4 || f == GL_RGB5_A1 || f == GL_RGB565 || f == GL_DEPTH_COMPONENT16 || f == GL_STENCIL_INDEX8 || f == GL_DEPTH24_STENCIL8 || f == GL_RGBA8)) return GL_INVALID_ENUM;
    if (w < 0 || h < 0 || w > MAXTEXSIZE || h > MAXTEXSIZE || samples < 0) return GL_INVALID_VALUE;
    if (!img_neu(&rb->im, F, w, h, 1)) return GL_OUT_OF_MEMORY;
    if (F->kind == K_D && fmt_hat_depth(F)) for (size_t i = 0; i < (size_t)(w ? w : 1) * (h ? h : 1); i++) { float one = 1.0f; memcpy(rb->im.px + i * 8, &one, 4); }
    rb->samples = samples; rb->ifmt = f; return 0;
}
static int tiefe_init_fuer(const struct fmt* F) { return F->kind == K_D && fmt_hat_depth(F); }

/* Teilbereich einer Loeschoperation (Scheren-Test) */
static void clear_bereich(struct glctx* c, int w, int h, int* x0, int* y0, int* x1, int* y1) {
    *x0 = 0; *y0 = 0; *x1 = w; *y1 = h;
    if (c->caps & CAP_SCISSOR) { if (c->sc[0] > *x0) *x0 = c->sc[0]; if (c->sc[1] > *y0) *y0 = c->sc[1]; if (c->sc[0] + c->sc[2] < *x1) *x1 = c->sc[0] + c->sc[2]; if (c->sc[1] + c->sc[3] < *y1) *y1 = c->sc[1] + c->sc[3]; }
}
static void farbe_loeschen(struct glctx* c, const struct target* T, int i, const struct tv* v, int x0, int y0, int x1, int y1) {
    const struct cbuf* cb = &T->cb[i]; if (!cb->p) return;
    int el = cb->F->kind == K_U8 ? 1 : 4; int B = bpt(cb->F);
    struct tv vv = *v; uint8_t tmp[16];
    if (T->default_fb && !c->a_alpha) vv.f[3] = 1;
    tx_put(tmp, cb->F, &vv);
    for (int y = y0; y < y1; y++) for (int x = x0; x < x1; x++) {
        uint8_t* p = cb->p + ((size_t)y * T->w + x) * B;
        for (int k = 0; k < 4; k++) if (c->cmask[k]) memcpy(p + k * el, tmp + k * el, (size_t)el);
        if (T->default_fb && !c->a_alpha) p[3] = 255;
    }
}
static void op_clear(struct glctx* c, int m) {
    struct target T;
    if (!ziel_holen(c, 0, &T)) { fehler(c, GL_INVALID_FRAMEBUFFER_OPERATION); return; }
    vorloeschen(c);
    int x0, y0, x1, y1; clear_bereich(c, T.w, T.h, &x0, &y0, &x1, &y1);
    if (m & GL_COLOR_BUFFER_BIT) {
        for (int i = 0; i < MAXDRAW; i++) {
            if (!T.cb[i].p) continue; struct tv v;
            if (fmt_ganzzahl(T.cb[i].F)) { for (int k = 0; k < 4; k++) v.i[k] = (int32_t)c->clearc[k]; } else for (int k = 0; k < 4; k++) v.f[k] = c->clearc[k];
            farbe_loeschen(c, &T, i, &v, x0, y0, x1, y1);
        }
    }
    for (int y = y0; y < y1; y++) for (int x = x0; x < x1; x++) {
        size_t i = (size_t)y * T.w + x;
        if ((m & GL_DEPTH_BUFFER_BIT) && T.d && c->dmask) T.d[i * T.dstr] = fclamp01(c->cleard);
        if ((m & GL_STENCIL_BUFFER_BIT) && T.s) { uint8_t* sp = &T.s[i * T.sstr]; *sp = (uint8_t)((*sp & ~c->smask[0]) | (c->clears & c->smask[0])); }
    }
}
static void op_clearbuffer(struct glctx* c, const double* a, int na) {
    int kind = AI(0), buffer = AI(1), di = AI(2);
    struct target T;
    if (!ziel_holen(c, 0, &T)) { fehler(c, GL_INVALID_FRAMEBUFFER_OPERATION); return; }
    vorloeschen(c);
    int x0, y0, x1, y1; clear_bereich(c, T.w, T.h, &x0, &y0, &x1, &y1);
    if (buffer == GL_COLOR) {
        if (di < 0 || di >= MAXDRAW) { fehler(c, GL_INVALID_VALUE); return; }
        if (!T.cb[di].p) return;
        int ganz = fmt_ganzzahl(T.cb[di].F);
        if ((kind == 0) == ganz || kind > 2) { fehler(c, GL_INVALID_OPERATION); return; }
        struct tv v;
        for (int k = 0; k < 4; k++) { if (kind == 0) v.f[k] = (float)A(3 + k); else if (kind == 1) v.i[k] = (int32_t)A(3 + k); else v.u[k] = (uint32_t)(int64_t)A(3 + k); }
        farbe_loeschen(c, &T, di, &v, x0, y0, x1, y1);
    } else if (buffer == GL_DEPTH || buffer == GL_DEPTH_STENCIL) {
        float dv = (float)A(3); int sv = kind == 3 ? AI(4) : 0;
        for (int y = y0; y < y1; y++) for (int x = x0; x < x1; x++) {
            size_t i = (size_t)y * T.w + x;
            if (T.d && c->dmask) T.d[i * T.dstr] = fclamp01(dv);
            if (kind == 3 && T.s) { uint8_t* sp = &T.s[i * T.sstr]; *sp = (uint8_t)((*sp & ~c->smask[0]) | (sv & c->smask[0])); }
        }
    } else if (buffer == GL_STENCIL) {
        int sv = AI(3);
        for (int y = y0; y < y1; y++) for (int x = x0; x < x1; x++) { size_t i = (size_t)y * T.w + x; if (T.s) { uint8_t* sp = &T.s[i * T.sstr]; *sp = (uint8_t)((*sp & ~c->smask[0]) | (sv & c->smask[0])); } }
    } else fehler(c, GL_INVALID_ENUM);
}
static void op_blit(struct glctx* c, const double* a, int na) {
    int sx0 = AI(0), sy0 = AI(1), sx1 = AI(2), sy1 = AI(3), dx0 = AI(4), dy0 = AI(5), dx1 = AI(6), dy1 = AI(7), mask = AI(8), filter = AI(9);
    struct target S, D;
    if (!ziel_holen(c, 1, &S) || !ziel_holen(c, 0, &D)) { fehler(c, GL_INVALID_FRAMEBUFFER_OPERATION); return; }
    if (mask & ~(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT | GL_STENCIL_BUFFER_BIT)) { fehler(c, GL_INVALID_VALUE); return; }
    if (filter != GL_NEAREST && filter != GL_LINEAR) { fehler(c, GL_INVALID_ENUM); return; }
    vorloeschen(c);
    int sw = sx1 - sx0, sh = sy1 - sy0, dw = dx1 - dx0, dh = dy1 - dy0; if (!sw || !sh || !dw || !dh) return;
    if (S.cb[0].p && (mask & GL_COLOR_BUFFER_BIT)) for (int i = 0; i < MAXDRAW; i++) if (D.cb[i].p) {
        const struct fmt* sf = S.cb[0].F; const struct fmt* df = D.cb[i].F;
        if (fmt_ganzzahl(sf) != fmt_ganzzahl(df) || (sf->kind == K_I) != (df->kind == K_I)) { fehler(c, GL_INVALID_OPERATION); return; }
    }
    int rx0, ry0, rx1, ry1; clear_bereich(c, D.w, D.h, &rx0, &ry0, &rx1, &ry1);
    int lx0 = imin_(dx0, dx1), lx1 = imax_(dx0, dx1), ly0 = imin_(dy0, dy1), ly1 = imax_(dy0, dy1);
    if (lx0 < rx0) lx0 = rx0; if (ly0 < ry0) ly0 = ry0; if (lx1 > rx1) lx1 = rx1; if (ly1 > ry1) ly1 = ry1;
    int lin = filter == GL_LINEAR && (sw != dw || sh != dh);
    for (int y = ly0; y < ly1; y++) for (int x = lx0; x < lx1; x++) {
        float fx = sx0 + ((float)x + 0.5f - dx0) * sw / (float)dw, fy = sy0 + ((float)y + 0.5f - dy0) * sh / (float)dh;
        int ix = (int)gm_floor(fx), iy = (int)gm_floor(fy);
        if (ix < 0 || iy < 0 || ix >= S.w || iy >= S.h) continue;
        size_t di = (size_t)y * D.w + x, si = (size_t)iy * S.w + ix;
        if ((mask & GL_COLOR_BUFFER_BIT) && S.cb[0].p) {
            const struct fmt* sf = S.cb[0].F; int sb = bpt(sf);
            struct tv v; tx_get(S.cb[0].p + si * sb, sf, &v);
            if (lin && !fmt_ganzzahl(sf)) {
                float u = fx - 0.5f, w2 = fy - 0.5f; float uf = gm_floor(u), wf = gm_floor(w2); int x0 = (int)uf, y0 = (int)wf; float fu = u - uf, fw = w2 - wf;
                struct tv t[4]; int xs[2] = { iclamp(x0, 0, S.w - 1), iclamp(x0 + 1, 0, S.w - 1) }, ys[2] = { iclamp(y0, 0, S.h - 1), iclamp(y0 + 1, 0, S.h - 1) };
                for (int j = 0; j < 4; j++) tx_get(S.cb[0].p + ((size_t)ys[j >> 1] * S.w + xs[j & 1]) * sb, sf, &t[j]);
                for (int k = 0; k < 4; k++) v.f[k] = (t[0].f[k] * (1 - fu) + t[1].f[k] * fu) * (1 - fw) + (t[2].f[k] * (1 - fu) + t[3].f[k] * fu) * fw;
            }
            if (S.default_fb && !c->a_alpha) v.f[3] = 1;
            for (int i = 0; i < MAXDRAW; i++) if (D.cb[i].p) { tx_put(D.cb[i].p + di * bpt(D.cb[i].F), D.cb[i].F, &v); if (D.default_fb && !c->a_alpha) D.cb[i].p[di * 4 + 3] = 255; }
        }
        if ((mask & GL_DEPTH_BUFFER_BIT) && S.d && D.d) D.d[di * D.dstr] = S.d[si * S.dstr];
        if ((mask & GL_STENCIL_BUFFER_BIT) && S.s && D.s) D.s[di * D.sstr] = S.s[si * S.sstr];
    }
}

/* readPixels: a = (x, y, w, h, format, type, dstoffset) */
static int op_readpixels(struct glctx* c, const double* a, int na, struct gl_ret* r) {
    int x = AI(0), y = AI(1), w = AI(2), h = AI(3), fmt = AI(4), ty = AI(5); long dstoff = (long)A(6);
    if (w < 0 || h < 0 || (long)w * h > 64L * 1024 * 1024 / 4) { fehler(c, GL_INVALID_VALUE); return 1; }
    struct target T; if (!ziel_holen(c, 1, &T)) { fehler(c, GL_INVALID_FRAMEBUFFER_OPERATION); return 1; }
    if (!T.cb[0].p) { fehler(c, GL_INVALID_OPERATION); return 1; }
    const struct fmt* F = T.cb[0].F; int bpp = ext_bpp(fmt, ty);
    if (!bpp || fmt == GL_DEPTH_COMPONENT || fmt == GL_DEPTH_STENCIL || ext_ganzzahl(fmt) != fmt_ganzzahl(F)) { fehler(c, bpp ? GL_INVALID_OPERATION : GL_INVALID_ENUM); return 1; }
    if (c->ver == 1 && (fmt != GL_RGBA || ty != GL_UNSIGNED_BYTE) && ty != GL_FLOAT && ty != GL_HALF_FLOAT_OES) { fehler(c, GL_INVALID_OPERATION); return 1; }
    long rowlen = c->prow > 0 ? c->prow : w; long al = c->palign; long rb = (rowlen * bpp + al - 1) / al * al;
    long first = (long)c->pskpr * rb + (long)c->pskpx * bpp;
    long total = h > 0 && w > 0 ? first + (long)(h - 1) * rb + (long)w * bpp : first;
    uint8_t* out; struct glbuf* gb = 0;
    if (c->ver >= 2 && c->pbo_pack) {
        gb = (struct glbuf*)tbl_get(&c->bufs, c->pbo_pack); if (!gb) { fehler(c, GL_INVALID_OPERATION); return 1; }
        if (dstoff < 0 || dstoff + total > gb->n) { fehler(c, GL_INVALID_OPERATION); return 1; }
        out = gb->d + dstoff;
    } else { r->bytes = calloc((size_t)(total ? total : 1), 1); r->nbytes = (unsigned)total; if (!r->bytes) return 0; out = (uint8_t*)r->bytes; }
    int sb = bpt(F);
    for (int yy = 0; yy < h; yy++) for (int xx = 0; xx < w; xx++) {
        int sx = x + xx, sy = y + yy; if (sx < 0 || sy < 0 || sx >= T.w || sy >= T.h) continue;
        struct tv v; tx_get(T.cb[0].p + ((size_t)sy * T.w + sx) * sb, F, &v);
        if (T.default_fb && !c->a_alpha) v.f[3] = 1;
        ext_schreiben(fmt, ty, &v, fmt_ganzzahl(F), out + first + (long)yy * rb + (long)xx * bpp);
    }
    if (gb) { r->bytes = 0; r->nbytes = 0; r->v[0] = 1; r->nv = 1; }
    return 1;
}

/* ═══════════════ Operationen ═══════════════ */
static void str_kopieren(struct gl_ret* r, const char* s) { size_t l = s ? strlen(s) : 0; if (l > 1000) l = 1000; if (l) memcpy(r->str, s, l); r->str[l] = 0; r->has_str = 1; }

int gl_op(struct dom_node* n, int op, const double* a, int na, const char* s, const void* buf, unsigned blen, struct gl_ret* r) {
    r->nv = 0; r->has_str = 0; r->bytes = 0; r->nbytes = 0;
    struct glctx* c = ctx_von(n);
    if (op == GLO_init) {
        int w = AI(6), h = AI(7); if (w < 1) w = 1; if (h < 1) h = 1;
        if ((long)w * h > 16L * 1024 * 1024) { RET1(0); }
        if (!c) {
            if (g_nctx >= 8) { int slot = -1; for (int i = 0; i < 8; i++) if (!g_ctx[i]) slot = i; if (slot < 0) RET1(0); }
            c = (struct glctx*)calloc(1, sizeof *c); if (!c) RET1(0);
            c->node = n; c->a_alpha = AI(0); c->a_depth = AI(1); c->a_stencil = AI(2); c->a_premul = AI(4); c->a_preserve = AI(5); c->a_aa = AI(3); c->ver = AI(8) >= 2 ? 2 : 1;
            int slot = -1; for (int i = 0; i < g_nctx; i++) if (!g_ctx[i]) slot = i; if (slot < 0) slot = g_nctx++;
            g_ctx[slot] = c;
            c->vao = &c->vao0; zustand_grund(c);
            if (!puffer_anlegen(c, w, h)) { g_ctx[slot] = 0; free(c); RET1(0); }
            cv_gl_hook(praesentieren);
            cv_gl_flaeche(n, &w, &h);
            cv_gl_gemalt(n);
        } else if (c->w != w || c->h != h) { puffer_anlegen(c, w, h); cv_gl_gemalt(n); }
        RET1(1);
    }
    if (!c) return 0;
    #define MARK() do { c->dirty = 1; cv_gl_gemalt(c->node); } while (0)
    switch (op) {
    case GLO_viewport: c->vp[0] = AI(0); c->vp[1] = AI(1); c->vp[2] = AI(2); c->vp[3] = AI(3); if (c->vp[2] < 0 || c->vp[3] < 0) { fehler(c, GL_INVALID_VALUE); c->vp[2] = c->vp[3] = 0; } return 1;
    case GLO_scissor: c->sc[0] = AI(0); c->sc[1] = AI(1); c->sc[2] = AI(2); c->sc[3] = AI(3); return 1;
    case GLO_enable: case GLO_disable: {
        int cap = AI(0), v = op == GLO_enable; unsigned bit = 0;
        switch (cap) { case GL_BLEND: bit = CAP_BLEND; break; case GL_CULL_FACE: bit = CAP_CULL; break; case GL_DEPTH_TEST: bit = CAP_DEPTH; break; case GL_STENCIL_TEST: bit = CAP_STENCIL; break;
        case GL_SCISSOR_TEST: bit = CAP_SCISSOR; break; case GL_POLYGON_OFFSET_FILL: bit = CAP_POFFSET; break;
        case GL_RASTERIZER_DISCARD: if (c->ver < 2) { fehler(c, GL_INVALID_ENUM); return 1; } bit = CAP_RDISCARD; break;
        case GL_DITHER: case GL_SAMPLE_COVERAGE: case GL_SAMPLE_ALPHA_TO_COVERAGE: return 1; default: fehler(c, GL_INVALID_ENUM); return 1; }
        if (v) c->caps |= bit; else c->caps &= ~bit; return 1;
    }
    case GLO_isenabled: { int cap = AI(0); unsigned bit = cap == GL_BLEND ? CAP_BLEND : cap == GL_CULL_FACE ? CAP_CULL : cap == GL_DEPTH_TEST ? CAP_DEPTH : cap == GL_STENCIL_TEST ? CAP_STENCIL : cap == GL_SCISSOR_TEST ? CAP_SCISSOR : cap == GL_POLYGON_OFFSET_FILL ? CAP_POFFSET : cap == GL_RASTERIZER_DISCARD ? CAP_RDISCARD : 0; RET1((c->caps & bit) != 0); }
    case GLO_clearcolor: for (int i = 0; i < 4; i++) c->clearc[i] = (float)A(i); return 1;
    case GLO_cleardepth: c->cleard = fclamp01((float)A(0)); return 1;
    case GLO_clearstencil: c->clears = AI(0) & 0xFF; return 1;
    case GLO_clear: {
        int m = AI(0);
        if (m & ~(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT | GL_STENCIL_BUFFER_BIT)) { fehler(c, GL_INVALID_VALUE); return 1; }
        op_clear(c, m); MARK(); return 1;
    }
    case GLO_colormask: for (int i = 0; i < 4; i++) c->cmask[i] = AI(i) != 0; return 1;
    case GLO_depthmask: c->dmask = AI(0) != 0; return 1;
    case GLO_depthfunc: c->depthfunc = AI(0); return 1;
    case GLO_depthrange: c->dr_n = fclamp01((float)A(0)); c->dr_f = fclamp01((float)A(1)); return 1;
    case GLO_stencilfunc: { int face = AI(0); for (int i = 0; i < 2; i++) if (face == GL_FRONT_AND_BACK || (i == 0 && face == GL_FRONT) || (i == 1 && face == GL_BACK)) { c->st[i].func = AI(1); c->st[i].ref = AI(2) & 0xFF; c->st[i].mask = AI(3) & 0xFF; } return 1; }
    case GLO_stencilop: { int face = AI(0); for (int i = 0; i < 2; i++) if (face == GL_FRONT_AND_BACK || (i == 0 && face == GL_FRONT) || (i == 1 && face == GL_BACK)) { c->st[i].fail = AI(1); c->st[i].zfail = AI(2); c->st[i].zpass = AI(3); } return 1; }
    case GLO_stencilmask: { int face = AI(0); for (int i = 0; i < 2; i++) if (face == GL_FRONT_AND_BACK || (i == 0 && face == GL_FRONT) || (i == 1 && face == GL_BACK)) c->smask[i] = AI(1) & 0xFF; return 1; }
    case GLO_blendfunc: c->bsrc_rgb = AI(0); c->bdst_rgb = AI(1); c->bsrc_a = AI(2); c->bdst_a = AI(3); return 1;
    case GLO_blendequation: c->beq_rgb = AI(0); c->beq_a = AI(1); return 1;
    case GLO_blendcolor: for (int i = 0; i < 4; i++) c->bc[i] = fclamp01((float)A(i)); return 1;
    case GLO_cullface: c->cull = AI(0); return 1;
    case GLO_frontface: c->front = AI(0); return 1;
    case GLO_linewidth: if (A(0) > 0) c->linew = (float)A(0); else fehler(c, GL_INVALID_VALUE); return 1;
    case GLO_polygonoffset: c->po_f = (float)A(0); c->po_u = (float)A(1); return 1;
    case GLO_pixelstorei: { int pn = AI(0), v = AI(1);
        switch (pn) {
        case GL_UNPACK_ALIGNMENT: if (v == 1 || v == 2 || v == 4 || v == 8) c->ualign = v; else fehler(c, GL_INVALID_VALUE); break;
        case GL_PACK_ALIGNMENT: if (v == 1 || v == 2 || v == 4 || v == 8) c->palign = v; else fehler(c, GL_INVALID_VALUE); break;
        case GL_UNPACK_FLIP_Y_WEBGL: c->ufl = v != 0; break; case GL_UNPACK_PREMULTIPLY_ALPHA_WEBGL: c->upm = v != 0; break; case GL_UNPACK_COLORSPACE_CONVERSION_WEBGL: break;
        case GL_UNPACK_ROW_LENGTH: case GL_UNPACK_SKIP_ROWS: case GL_UNPACK_SKIP_PIXELS: case GL_UNPACK_SKIP_IMAGES: case GL_UNPACK_IMAGE_HEIGHT:
        case GL_PACK_ROW_LENGTH: case GL_PACK_SKIP_ROWS: case GL_PACK_SKIP_PIXELS:
            if (c->ver < 2) { fehler(c, GL_INVALID_ENUM); break; } if (v < 0) { fehler(c, GL_INVALID_VALUE); break; }
            switch (pn) { case GL_UNPACK_ROW_LENGTH: c->urow = v; break; case GL_UNPACK_SKIP_ROWS: c->uskpr = v; break; case GL_UNPACK_SKIP_PIXELS: c->uskpx = v; break; case GL_UNPACK_SKIP_IMAGES: c->uskpi = v; break;
            case GL_UNPACK_IMAGE_HEIGHT: c->uimgh = v; break; case GL_PACK_ROW_LENGTH: c->prow = v; break; case GL_PACK_SKIP_ROWS: c->pskpr = v; break; default: c->pskpx = v; break; }
            break;
        default: fehler(c, GL_INVALID_ENUM);
        }
        return 1; }
    case GLO_geterror: { int e = c->error; c->error = 0; RET1(e); }
    case GLO_getparameter: {
        int pn = AI(0);
        switch (pn) {
        case 0xBA2: for (int i = 0; i < 4; i++) r->v[i] = c->vp[i]; r->nv = 4; return 1;
        case 0xC10: for (int i = 0; i < 4; i++) r->v[i] = c->sc[i]; r->nv = 4; return 1;
        case 0xC22: for (int i = 0; i < 4; i++) r->v[i] = c->clearc[i]; r->nv = 4; return 1;
        case 0x8005: for (int i = 0; i < 4; i++) r->v[i] = c->bc[i]; r->nv = 4; return 1;
        case 0xB70: r->v[0] = c->dr_n; r->v[1] = c->dr_f; r->nv = 2; return 1;
        case 0xC23: for (int i = 0; i < 4; i++) r->v[i] = c->cmask[i]; r->nv = 4; return 1;
        case 0xB21: RET1(c->linew);
        case 0xB72: RET1(c->dmask);
        case 0xB74: RET1(c->depthfunc);
        case 0xB73: RET1(c->cleard);
        case 0xB91: RET1(c->clears);
        case 0xB92: RET1(c->st[0].func); case 0xB93: RET1(c->st[0].mask); case 0xB94: RET1(c->st[0].fail); case 0xB95: RET1(c->st[0].zfail); case 0xB96: RET1(c->st[0].zpass); case 0xB97: RET1(c->st[0].ref); case 0xB98: RET1(c->smask[0]);
        case 0x8800: RET1(c->st[1].func); case 0x8801: RET1(c->st[1].fail); case 0x8802: RET1(c->st[1].zfail); case 0x8803: RET1(c->st[1].zpass); case 0x8CA3: RET1(c->st[1].ref); case 0x8CA4: RET1(c->st[1].mask); case 0x8CA5: RET1(c->smask[1]);
        case 0x80C9: RET1(c->bsrc_rgb); case 0x80C8: RET1(c->bdst_rgb); case 0x80CB: RET1(c->bsrc_a); case 0x80CA: RET1(c->bdst_a); case 0x8009: RET1(c->beq_rgb); case 0x883D: RET1(c->beq_a);
        case 0x8038: RET1(c->po_f); case 0x2A00: RET1(c->po_u);
        case 0x8CA6: case 0x8CA9: RET1(c->fb_draw); case 0x8CAA: RET1(c->fb_read); case 0x8CA7: RET1(c->rb_bound);
        case 0x8894: RET1(c->arr_buf); case 0x8895: RET1(c->vao->ebuf); case 0x8F36: RET1(c->copyr_buf); case 0x8F37: RET1(c->copyw_buf);
        case 0x88ED: RET1(c->pbo_pack); case 0x88EF: RET1(c->pbo_unpack); case 0x8A28: RET1(c->ubo_gen); case 0x8C8F: RET1(c->tf_gen); case 0x8E25: RET1(c->tf_cur);
        case 0x85B5: RET1(c->vao_id); case 0x8B8D: RET1(c->prog_cur);
        case 0x8069: RET1(c->unit_tex[c->unit][0]); case 0x8514: RET1(c->unit_tex[c->unit][1]); case 0x806A: RET1(c->unit_tex[c->unit][2]); case 0x8C1D: RET1(c->unit_tex[c->unit][3]);
        case 0x8919: RET1(c->unit_samp[c->unit]); case 0x84E0: RET1(0x84C0 + c->unit);
        case 0xC02: { if (c->fb_read) { struct glfb* fb = (struct glfb*)tbl_get(&c->fbs, c->fb_read); RET1(fb ? fb->readbuf : 0); } RET1(c->def_readbuf); }
        case 0x8825: case 0x8826: case 0x8827: case 0x8828: { int i = pn - 0x8825; if (c->fb_draw) { struct glfb* fb = (struct glfb*)tbl_get(&c->fbs, c->fb_draw); RET1(fb ? fb->drawbuf[i] : 0); } RET1(i == 0 ? c->def_drawbuf : GL_NONE); }
        case GL_UNPACK_ROW_LENGTH: RET1(c->urow); case GL_UNPACK_SKIP_ROWS: RET1(c->uskpr); case GL_UNPACK_SKIP_PIXELS: RET1(c->uskpx); case GL_UNPACK_SKIP_IMAGES: RET1(c->uskpi); case GL_UNPACK_IMAGE_HEIGHT: RET1(c->uimgh);
        case GL_PACK_ROW_LENGTH: RET1(c->prow); case GL_PACK_SKIP_ROWS: RET1(c->pskpr); case GL_PACK_SKIP_PIXELS: RET1(c->pskpx);
        case GL_UNPACK_ALIGNMENT: RET1(c->ualign); case GL_PACK_ALIGNMENT: RET1(c->palign);
        case GL_UNPACK_FLIP_Y_WEBGL: RET1(c->ufl); case GL_UNPACK_PREMULTIPLY_ALPHA_WEBGL: RET1(c->upm);
        case 0x8E24: case 0x8E23: { struct gltf* t = c->tf_cur ? (struct gltf*)tbl_get(&c->tfs, c->tf_cur) : &c->tf0; RET1(t ? (pn == 0x8E24 ? t->active : t->paused) : 0); }
        case 0xB45: RET1(c->cull); case 0xB46: RET1(c->front);
        }
        fehler(c, GL_INVALID_ENUM); return 0;
    }
    case GLO_finish: MARK(); return 1;
    case GLO_readpixels: return op_readpixels(c, a, na, r);
    /* ── Puffer ── */
    case GLO_createbuffer: { struct glbuf* b = (struct glbuf*)calloc(1, sizeof *b); RET1(tbl_add(&c->bufs, b)); }
    case GLO_deletebuffer: { int id = AI(0); struct glbuf* b = (struct glbuf*)tbl_get(&c->bufs, id); if (b) { free(b->d); free(b); c->bufs.p[id - 1] = 0; buf_entbinden(c, id); } return 1; }
    case GLO_isbuffer: RET1(tbl_get(&c->bufs, AI(0)) != 0);
    case GLO_bindbuffer: { int t = AI(0), id = AI(1); int* slot = buf_slot(c, t); if (!slot) { fehler(c, GL_INVALID_ENUM); return 1; } if (id && !tbl_get(&c->bufs, id)) { fehler(c, GL_INVALID_OPERATION); return 1; } *slot = id; return 1; }
    case GLO_bufferdata: {
        int t = AI(0); int* slot = buf_slot(c, t); if (!slot) { fehler(c, GL_INVALID_ENUM); return 1; }
        struct glbuf* b = (struct glbuf*)tbl_get(&c->bufs, *slot); if (!b) { fehler(c, GL_INVALID_OPERATION); return 1; }
        long size = buf ? (long)blen : (long)A(2); if (size < 0 || size > 256L * 1024 * 1024) { fehler(c, GL_INVALID_VALUE); return 1; }
        free(b->d); b->d = (uint8_t*)calloc((size_t)(size ? size : 1), 1); b->n = size; b->usage = AI(1);
        if (!b->d) { b->n = 0; fehler(c, GL_OUT_OF_MEMORY); return 1; }
        if (buf) memcpy(b->d, buf, (size_t)size);
        return 1;
    }
    case GLO_buffersubdata: {
        int t = AI(0); int* slot = buf_slot(c, t); if (!slot) { fehler(c, GL_INVALID_ENUM); return 1; }
        struct glbuf* b = (struct glbuf*)tbl_get(&c->bufs, *slot); if (!b) { fehler(c, GL_INVALID_OPERATION); return 1; }
        long off = (long)A(1); if (!buf || off < 0 || off + (long)blen > b->n) { fehler(c, GL_INVALID_VALUE); return 1; }
        memcpy(b->d + off, buf, blen); return 1;
    }
    case GLO_getbufferparameter: { int* slot = buf_slot(c, AI(0)); if (!slot) { fehler(c, GL_INVALID_ENUM); return 0; } struct glbuf* b = (struct glbuf*)tbl_get(&c->bufs, *slot); if (!b) { fehler(c, GL_INVALID_OPERATION); return 0; } RET1(AI(1) == 0x8764 ? (double)b->n : (double)b->usage); }
    case GLO_copybuffersub: {
        int* rs = buf_slot(c, AI(0)); int* ws = buf_slot(c, AI(1)); if (!rs || !ws) { fehler(c, GL_INVALID_ENUM); return 1; }
        struct glbuf* rb = (struct glbuf*)tbl_get(&c->bufs, *rs); struct glbuf* wb = (struct glbuf*)tbl_get(&c->bufs, *ws); if (!rb || !wb) { fehler(c, GL_INVALID_OPERATION); return 1; }
        long ro = (long)A(2), wo = (long)A(3), sz = (long)A(4);
        if (ro < 0 || wo < 0 || sz < 0 || ro + sz > rb->n || wo + sz > wb->n || (rb == wb && ro < wo + sz && wo < ro + sz)) { fehler(c, GL_INVALID_VALUE); return 1; }
        memmove(wb->d + wo, rb->d + ro, (size_t)sz); return 1;
    }
    case GLO_getbuffersub: {
        int* slot = buf_slot(c, AI(0)); if (!slot) { fehler(c, GL_INVALID_ENUM); return 0; } struct glbuf* b = (struct glbuf*)tbl_get(&c->bufs, *slot); if (!b) { fehler(c, GL_INVALID_OPERATION); return 0; }
        long off = (long)A(1), sz = (long)A(2); if (off < 0 || sz < 0 || off + sz > b->n) { fehler(c, GL_INVALID_VALUE); return 0; }
        r->bytes = malloc((size_t)(sz ? sz : 1)); if (!r->bytes) return 0; memcpy(r->bytes, b->d + off, (size_t)sz); r->nbytes = (unsigned)sz; return 1;
    }
    case GLO_bindbufferbase: case GLO_bindbufferrange: {
        int t = AI(0), idx = AI(1), id = AI(2); long off = op == GLO_bindbufferrange ? (long)A(3) : 0, sz = op == GLO_bindbufferrange ? (long)A(4) : 0;
        if (c->ver < 2 || (t != GL_UNIFORM_BUFFER && t != GL_TRANSFORM_FEEDBACK_BUFFER)) { fehler(c, GL_INVALID_ENUM); return 1; }
        if (id && !tbl_get(&c->bufs, id)) { fehler(c, GL_INVALID_OPERATION); return 1; }
        if (off < 0 || sz < 0 || (op == GLO_bindbufferrange && id && sz == 0)) { fehler(c, GL_INVALID_VALUE); return 1; }
        if (t == GL_UNIFORM_BUFFER) {
            if (idx < 0 || idx >= MAXUBO || off % 256) { fehler(c, idx < 0 || idx >= MAXUBO ? GL_INVALID_VALUE : GL_INVALID_VALUE); return 1; }
            c->ubo[idx].buf = id; c->ubo[idx].off = off; c->ubo[idx].size = sz; c->ubo_gen = id;
        } else {
            struct gltf* tf = c->tf_cur ? (struct gltf*)tbl_get(&c->tfs, c->tf_cur) : &c->tf0;
            if (!tf || idx < 0 || idx >= MAXTFB || off % 4) { fehler(c, GL_INVALID_VALUE); return 1; }
            if (tf->active) { fehler(c, GL_INVALID_OPERATION); return 1; }
            struct glbuf* gb = (struct glbuf*)tbl_get(&c->bufs, id);
            tf->buf[idx] = id; tf->off[idx] = off; tf->size[idx] = op == GLO_bindbufferrange ? sz : (gb ? gb->n : 0); c->tf_gen = id;
        }
        return 1;
    }
    /* ── Vertex-Attribute ── */
    case GLO_enableattrib: case GLO_disableattrib: { int i = AI(0); if (i < 0 || i >= MAXATTR) { fehler(c, GL_INVALID_VALUE); return 1; } c->vao->a[i].en = op == GLO_enableattrib; return 1; }
    case GLO_attribpointer: case GLO_attribipointer: {
        int ip = op == GLO_attribipointer;
        int i = AI(0), sz = AI(1), ty = AI(2), nm = ip ? 0 : AI(3), st = AI(ip ? 3 : 4), off = AI(ip ? 4 : 5);
        int packed = ty == GL_INT_2_10_10_10_REV || ty == GL_UNSIGNED_INT_2_10_10_10_REV;
        if (i < 0 || i >= MAXATTR || sz < 1 || sz > 4 || st < 0 || off < 0 || (packed && sz != 4)) { fehler(c, GL_INVALID_VALUE); return 1; }
        int okt = ip ? (ty >= GL_BYTE && ty <= GL_UNSIGNED_INT) : (ty >= GL_BYTE && ty <= GL_FLOAT && (c->ver >= 2 || ty < GL_INT || ty == GL_FLOAT)) || (c->ver >= 2 && (ty == GL_HALF_FLOAT || packed));
        if (!okt || !typ_bytes(ty)) { fehler(c, GL_INVALID_ENUM); return 1; }
        int tb = typ_bytes(ty); if ((st % tb) || (off % tb)) { fehler(c, GL_INVALID_OPERATION); return 1; }
        struct attrib* at = &c->vao->a[i]; at->size = sz; at->type = ty; at->norm = nm; at->integer = ip; at->stride = st; at->off = off; at->buf = c->arr_buf; return 1;
    }
    case GLO_attrib4f: { int i = AI(0); if (i < 0 || i >= MAXATTR) { fehler(c, GL_INVALID_VALUE); return 1; } for (int k = 0; k < 4; k++) c->cattr[i].f[k] = (float)A(1 + k); c->cattr_t[i] = 0; return 1; }
    case GLO_attribi4: { int i = AI(0), kind = AI(1); if (i < 0 || i >= MAXATTR) { fehler(c, GL_INVALID_VALUE); return 1; } for (int k = 0; k < 4; k++) c->cattr[i].i[k] = kind == 2 ? (int32_t)(uint32_t)(int64_t)A(2 + k) : (int32_t)A(2 + k); c->cattr_t[i] = kind == 2 ? 2 : 1; return 1; }
    case GLO_attribdivisor: { int i = AI(0); if (i < 0 || i >= MAXATTR) { fehler(c, GL_INVALID_VALUE); return 1; } c->vao->a[i].div = AI(1); return 1; }
    case GLO_getvertexattrib: {
        int i = AI(0), pn = AI(1); if (i < 0 || i >= MAXATTR) { fehler(c, GL_INVALID_VALUE); return 0; } const struct attrib* at = &c->vao->a[i];
        switch (pn) {
        case 0x8622: RET1(at->en); case 0x8623: RET1(at->size ? at->size : 4); case 0x8624: RET1(at->stride); case 0x8625: RET1(at->type ? at->type : GL_FLOAT); case 0x886A: RET1(at->norm);
        case 0x889F: RET1(at->buf); case 0x88FE: RET1(at->div); case 0x88FD: RET1(at->integer); case 0x8645: RET1(at->off);
        case 0x8626: for (int k = 0; k < 4; k++) r->v[k] = c->cattr_t[i] == 0 ? c->cattr[i].f[k] : c->cattr_t[i] == 1 ? (double)c->cattr[i].i[k] : (double)c->cattr[i].u[k]; r->nv = 4; return 1;
        }
        fehler(c, GL_INVALID_ENUM); return 0;
    }
    /* ── Shader und Programme ── */
    case GLO_createshader: { int t = AI(0); if (t != GL_VERTEX_SHADER && t != GL_FRAGMENT_SHADER) { fehler(c, GL_INVALID_ENUM); RET1(0); } struct glshader* sh = (struct glshader*)calloc(1, sizeof *sh); sh->type = t; RET1(tbl_add(&c->shs, sh)); }
    case GLO_shadersource: { struct glshader* sh = (struct glshader*)tbl_get(&c->shs, AI(0)); if (!sh) { fehler(c, GL_INVALID_VALUE); return 1; } free(sh->src); size_t l = s ? strlen(s) : 0; sh->src = (char*)malloc(l + 1); memcpy(sh->src, s ? s : "", l + 1); return 1; }
    case GLO_compileshader: { struct glshader* sh = (struct glshader*)tbl_get(&c->shs, AI(0)); if (!sh) { fehler(c, GL_INVALID_VALUE); return 1; }
        glsl_shader_free(sh->sh); sh->sh = glsl_compile(sh->type == GL_VERTEX_SHADER ? 0 : 1, sh->src ? sh->src : "", sh->log, sizeof sh->log); sh->ok = sh->sh != 0;
        if (sh->ok && c->ver < 2 && glsl_version(sh->sh) >= 300) { glsl_shader_free(sh->sh); sh->sh = 0; sh->ok = 0; strcpy(sh->log, "ERROR: 0:1: '#version 300 es' ist in WebGL 1 nicht verfuegbar\n"); }
        return 1; }
    case GLO_getshaderparam: { struct glshader* sh = (struct glshader*)tbl_get(&c->shs, AI(0)); if (!sh) return 0; int pn = AI(1); RET1(pn == GL_COMPILE_STATUS ? sh->ok : pn == GL_SHADER_TYPE ? sh->type : pn == GL_DELETE_STATUS ? sh->geloescht : 0); }
    case GLO_getshaderlog: { struct glshader* sh = (struct glshader*)tbl_get(&c->shs, AI(0)); if (!sh) return 0; str_kopieren(r, sh->log); return 1; }
    case GLO_getshadersource: { struct glshader* sh = (struct glshader*)tbl_get(&c->shs, AI(0)); if (!sh) return 0; str_kopieren(r, sh->src); return 1; }
    case GLO_deleteshader: { int id = AI(0); struct glshader* sh = (struct glshader*)tbl_get(&c->shs, id); if (!sh) return 1; sh->geloescht = 1; return 1; }
    case GLO_createprogram: { struct glprog* p = (struct glprog*)calloc(1, sizeof *p); p->tfmode = GL_INTERLEAVED_ATTRIBS; RET1(tbl_add(&c->prgs, p)); }
    case GLO_attachshader: { struct glprog* p = (struct glprog*)tbl_get(&c->prgs, AI(0)); struct glshader* sh = (struct glshader*)tbl_get(&c->shs, AI(1)); if (!p || !sh) { fehler(c, GL_INVALID_OPERATION); return 1; }
        if (sh->type == GL_VERTEX_SHADER) { if (p->vs) { fehler(c, GL_INVALID_OPERATION); return 1; } p->vs = sh; } else { if (p->fs) { fehler(c, GL_INVALID_OPERATION); return 1; } p->fs = sh; } return 1; }
    case GLO_detachshader: { struct glprog* p = (struct glprog*)tbl_get(&c->prgs, AI(0)); struct glshader* sh = (struct glshader*)tbl_get(&c->shs, AI(1)); if (!p || !sh) return 1; if (p->vs == sh) p->vs = 0; else if (p->fs == sh) p->fs = 0; else fehler(c, GL_INVALID_OPERATION); return 1; }
    case GLO_linkprogram: { struct glprog* p = (struct glprog*)tbl_get(&c->prgs, AI(0)); if (!p) { fehler(c, GL_INVALID_VALUE); return 1; } prog_neu_binden(c, p); return 1; }
    case GLO_useprogram: { int id = AI(0); struct glprog* p = (struct glprog*)tbl_get(&c->prgs, id); if (id && (!p || !p->ok)) { fehler(c, GL_INVALID_OPERATION); return 1; } c->prog_cur = id; return 1; }
    case GLO_getprogramparam: { struct glprog* p = (struct glprog*)tbl_get(&c->prgs, AI(0)); if (!p) return 0; int pn = AI(1);
        if (pn == GL_LINK_STATUS) RET1(p->ok); if (pn == GL_DELETE_STATUS) RET1(p->geloescht); if (pn == GL_VALIDATE_STATUS) RET1(p->ok);
        if (pn == GL_ATTACHED_SHADERS) RET1((p->vs != 0) + (p->fs != 0));
        if (pn == GL_ACTIVE_ATTRIBUTES) RET1(p->p ? p->p->nattr : 0);
        if (pn == GL_ACTIVE_UNIFORMS) RET1(p->p ? akt_uni_zahl(p->p) : 0);
        if (pn == GL_ACTIVE_UNIFORM_BLOCKS) RET1(p->p ? p->p->nblk : 0);
        if (pn == GL_TRANSFORM_FEEDBACK_BUFFER_MODE) RET1(p->tfmode);
        if (pn == GL_TRANSFORM_FEEDBACK_VARYINGS) RET1(p->ok ? p->ntfv : p->ntfn);
        RET1(0); }
    case GLO_getprogramlog: { struct glprog* p = (struct glprog*)tbl_get(&c->prgs, AI(0)); if (!p) return 0; str_kopieren(r, p->log); return 1; }
    case GLO_bindattriblocation: { struct glprog* p = (struct glprog*)tbl_get(&c->prgs, AI(0)); if (!p || !s) { fehler(c, GL_INVALID_VALUE); return 1; } int loc = AI(1); if (loc < 0 || loc >= MAXATTR) { fehler(c, GL_INVALID_VALUE); return 1; }
        for (int i = 0; i < p->nbind; i++) if (!strcmp(p->bind[i].name, s)) { p->bind[i].loc = loc; return 1; }
        if (p->nbind < 16) { size_t l = strlen(s); if (l > 39) l = 39; memcpy(p->bind[p->nbind].name, s, l); p->bind[p->nbind].name[l] = 0; p->bind[p->nbind].loc = loc; p->nbind++; } return 1; }
    case GLO_getattriblocation: { struct glprog* p = (struct glprog*)tbl_get(&c->prgs, AI(0)); if (!p || !p->p || !s) { if (p && !p->ok) fehler(c, GL_INVALID_OPERATION); RET1(-1); } for (int i = 0; i < p->p->nattr; i++) if (!strcmp(p->p->attr[i].name, s)) RET1(p->p->attr[i].loc); RET1(-1); }
    case GLO_getfragdataloc: { struct glprog* p = (struct glprog*)tbl_get(&c->prgs, AI(0)); if (!p || !p->p || !s) { if (p && !p->ok) fehler(c, GL_INVALID_OPERATION); RET1(-1); } for (int i = 0; i < p->p->nout; i++) if (!strcmp(p->p->out[i].name, s)) RET1(p->p->out[i].loc); RET1(-1); }
    case GLO_getuniformlocation: { struct glprog* p = (struct glprog*)tbl_get(&c->prgs, AI(0)); if (!p || !p->p || !s) { if (p && !p->ok) fehler(c, GL_INVALID_OPERATION); RET1(-1); } RET1(glsl_uniform_ort(p->p, s)); }
    case GLO_getactiveattrib: { struct glprog* p = (struct glprog*)tbl_get(&c->prgs, AI(0)); int i = AI(1); if (!p || !p->p || i < 0 || i >= p->p->nattr) { fehler(c, GL_INVALID_VALUE); return 0; }
        strcpy(r->str, p->p->attr[i].name); r->has_str = 1; r->v[0] = p->p->attr[i].gltype; r->v[1] = 1; r->nv = 2; return 1; }
    case GLO_getactiveuniform: { struct glprog* p = (struct glprog*)tbl_get(&c->prgs, AI(0)); int i = AI(1); if (!p || !p->p || i < 0 || i >= akt_uni_zahl(p->p)) { fehler(c, GL_INVALID_VALUE); return 0; }
        if (i < p->p->nuni) {
            const struct glsl_uni* u = &p->p->uni[i]; strcpy(r->str, u->name); if (u->count > 1) { size_t l = strlen(r->str); if (l + 4 < sizeof r->str) strcpy(r->str + l, "[0]"); }
            r->v[0] = u->gltype; r->v[1] = u->count;
        } else { int b; const struct glsl_leaf* L = leaf_von(p->p, i, &b); strcpy(r->str, L->name); r->v[0] = L->gltype; r->v[1] = L->count; }
        r->has_str = 1; r->nv = 2; return 1; }
    case GLO_uniform: uniform_schreiben(c, a, na, buf, blen); return 1;
    case GLO_uniformmatrix: matrix_schreiben(c, a, na, buf, blen); return 1;
    case GLO_getuniform: { struct glprog* p = (struct glprog*)tbl_get(&c->prgs, AI(0)); if (!p) return 0; struct glsl_uni* u; int el; float* d = uni_ziel(p, AI(1), &u, &el); if (!d) { fehler(c, GL_INVALID_OPERATION); return 0; }
        int k = u->ncomp; r->bytes = malloc((size_t)(k + 1) * 4); if (!r->bytes) return 0; int32_t gt = u->gltype; memcpy(r->bytes, &gt, 4); memcpy((uint8_t*)r->bytes + 4, d, (size_t)k * 4); r->nbytes = (unsigned)(k + 1) * 4; return 1; }
    case GLO_deleteprogram: { int id = AI(0); struct glprog* p = (struct glprog*)tbl_get(&c->prgs, id); if (!p) return 1; if (c->prog_cur == id) { p->geloescht = 1; return 1; } glsl_prog_free(p->p); free(p); c->prgs.p[id - 1] = 0; return 1; }
    case GLO_validateprogram: return 1;
    case GLO_getuniformblockindex: { struct glprog* p = (struct glprog*)tbl_get(&c->prgs, AI(0)); if (!p || !p->p || !s) RET1(-1); for (int b = 0; b < p->p->nblk; b++) if (!strcmp(p->p->blk[b].name, s)) RET1(b); RET1(-1); }
    case GLO_getublockparam: { struct glprog* p = (struct glprog*)tbl_get(&c->prgs, AI(0)); int b = AI(1), pn = AI(2); if (!p || !p->p || b < 0 || b >= p->p->nblk) { fehler(c, GL_INVALID_VALUE); return 0; }
        const struct glsl_block* B = &p->p->blk[b];
        switch (pn) {
        case 0x8A3F: RET1(p->blkbind[b]); case 0x8A40: RET1(B->size); case 0x8A42: RET1(B->nleaf); case 0x8A44: RET1(1); case 0x8A46: RET1(1);
        case 0x8A41: RET1(strlen(B->name) + 1);
        case 0x8A43: { int base = p->p->nuni; for (int q = 0; q < b; q++) base += p->p->blk[q].nleaf; r->bytes = malloc((size_t)(B->nleaf + 1) * 4); if (!r->bytes) return 0; for (int q = 0; q < B->nleaf; q++) ((int32_t*)r->bytes)[q] = base + q; r->nbytes = (unsigned)B->nleaf * 4; return 1; }
        }
        fehler(c, GL_INVALID_ENUM); return 0; }
    case GLO_getublockname: { struct glprog* p = (struct glprog*)tbl_get(&c->prgs, AI(0)); int b = AI(1); if (!p || !p->p || b < 0 || b >= p->p->nblk) { fehler(c, GL_INVALID_VALUE); return 0; } str_kopieren(r, p->p->blk[b].name); return 1; }
    case GLO_ublockbinding: { struct glprog* p = (struct glprog*)tbl_get(&c->prgs, AI(0)); int b = AI(1), bd = AI(2); if (!p || !p->p || b < 0 || b >= p->p->nblk || bd < 0 || bd >= MAXUBO) { fehler(c, GL_INVALID_VALUE); return 1; } p->blkbind[b] = bd; return 1; }
    case GLO_getuniformindices: {
        struct glprog* p = (struct glprog*)tbl_get(&c->prgs, AI(0)); if (!p || !p->p || !s) { fehler(c, GL_INVALID_VALUE); return 0; }
        int cnt = 1; for (const char* q = s; *q; q++) if (*q == ',') cnt++; if (!*s) cnt = 0;
        r->bytes = malloc((size_t)(cnt + 1) * 4); if (!r->bytes) return 0; r->nbytes = (unsigned)cnt * 4;
        const char* q = s;
        for (int k = 0; k < cnt; k++) {
            char nm[64]; int l = 0; while (*q && *q != ',' && l < 63) nm[l++] = *q++; nm[l] = 0; if (*q == ',') q++;
            char base[64]; strcpy(base, nm); size_t bl = strlen(base); if (bl > 3 && !strcmp(base + bl - 3, "[0]")) base[bl - 3] = 0;
            int32_t idx = -1;
            for (int i = 0; i < p->p->nuni && idx < 0; i++) if (!strcmp(p->p->uni[i].name, base) || !strcmp(p->p->uni[i].name, nm)) idx = i;
            for (int i = p->p->nuni; i < akt_uni_zahl(p->p) && idx < 0; i++) { int b; const struct glsl_leaf* L = leaf_von(p->p, i, &b); if (!strcmp(L->name, nm) || !strcmp(L->name, base)) idx = i; }
            ((int32_t*)r->bytes)[k] = idx;
        }
        return 1; }
    case GLO_getactiveuniforms: {
        struct glprog* p = (struct glprog*)tbl_get(&c->prgs, AI(0)); int pn = AI(1); if (!p || !p->p || !buf) { fehler(c, GL_INVALID_VALUE); return 0; }
        int cnt = (int)(blen / 4); const int32_t* ix = (const int32_t*)buf; int total = akt_uni_zahl(p->p);
        r->bytes = malloc((size_t)(cnt + 1) * 4); if (!r->bytes) return 0; r->nbytes = (unsigned)cnt * 4;
        for (int k = 0; k < cnt; k++) {
            int i = ix[k]; if (i < 0 || i >= total) { free(r->bytes); r->bytes = 0; r->nbytes = 0; fehler(c, GL_INVALID_VALUE); return 0; }
            int32_t v = 0;
            if (i < p->p->nuni) {
                const struct glsl_uni* u = &p->p->uni[i];
                switch (pn) { case 0x8A37: v = u->gltype; break; case 0x8A38: v = u->count; break; case 0x8A39: v = (int32_t)strlen(u->name) + (u->count > 1 ? 3 : 0) + 1; break; case 0x8A3A: v = -1; break; case 0x8A3B: v = -1; break; case 0x8A3C: v = -1; break; case 0x8A3D: v = -1; break; case 0x8A3E: v = 0; break; default: free(r->bytes); r->bytes = 0; r->nbytes = 0; fehler(c, GL_INVALID_ENUM); return 0; }
            } else {
                int b; const struct glsl_leaf* L = leaf_von(p->p, i, &b); int cls, uc, ur; ut_info(L->gltype, &cls, &uc, &ur);
                switch (pn) { case 0x8A37: v = L->gltype; break; case 0x8A38: v = L->count; break; case 0x8A39: v = (int32_t)strlen(L->name) + 1; break; case 0x8A3A: v = b; break; case 0x8A3B: v = L->boff; break;
                case 0x8A3C: v = L->count > 1 || strstr(L->name, "[0]") ? L->bstride : 0; break; case 0x8A3D: v = uc > 1 ? 16 : 0; break; case 0x8A3E: v = 0; break; default: free(r->bytes); r->bytes = 0; r->nbytes = 0; fehler(c, GL_INVALID_ENUM); return 0; }
            }
            ((int32_t*)r->bytes)[k] = v;
        }
        return 1; }
    case GLO_getindexed: {
        int t = AI(0), idx = AI(1), pn = AI(2);
        if (t == GL_UNIFORM_BUFFER) { if (idx < 0 || idx >= MAXUBO) { fehler(c, GL_INVALID_VALUE); return 0; } RET1(pn == 0x8A29 ? (double)c->ubo[idx].off : pn == 0x8A2A ? (double)c->ubo[idx].size : (double)c->ubo[idx].buf); }
        if (t == GL_TRANSFORM_FEEDBACK_BUFFER) { struct gltf* tf = c->tf_cur ? (struct gltf*)tbl_get(&c->tfs, c->tf_cur) : &c->tf0; if (!tf || idx < 0 || idx >= MAXTFB) { fehler(c, GL_INVALID_VALUE); return 0; } RET1(pn == 0x8C84 ? (double)tf->off[idx] : pn == 0x8C85 ? (double)tf->size[idx] : (double)tf->buf[idx]); }
        fehler(c, GL_INVALID_ENUM); return 0; }
    /* ── Texturen ── */
    case GLO_createtexture: RET1(tbl_add(&c->texs, tex_neu()));
    case GLO_deletetexture: { int id = AI(0); struct gltex* t = (struct gltex*)tbl_get(&c->texs, id); if (!t) return 1; tex_frei(t); c->texs.p[id - 1] = 0; for (int u = 0; u < MAXUNITS; u++) for (int k = 0; k < 4; k++) if (c->unit_tex[u][k] == id) c->unit_tex[u][k] = 0; return 1; }
    case GLO_activetexture: { int u = AI(0); if (u < 0 || u >= MAXUNITS) { fehler(c, GL_INVALID_ENUM); return 1; } c->unit = u; return 1; }
    case GLO_bindtexture: {
        int t = AI(0), id = AI(1); int bp = tex_bindpunkt(t); if (bp < 0 || (c->ver < 2 && bp >= 2)) { fehler(c, GL_INVALID_ENUM); return 1; }
        struct gltex* tx = (struct gltex*)tbl_get(&c->texs, id);
        if (id && !tx) { fehler(c, GL_INVALID_OPERATION); return 1; }
        if (tx) { if (!tx->target) tx->target = t; else if (tx->target != t) { fehler(c, GL_INVALID_OPERATION); return 1; } }
        c->unit_tex[c->unit][bp] = id; return 1;
    }
    case GLO_teximage: op_teximage(c, a, na, buf, blen, 0); return 1;
    case GLO_texsubimage: op_teximage(c, a, na, buf, blen, 1); return 1;
    case GLO_texstorage: op_texstorage(c, a, na); return 1;
    case GLO_texparameter: {
        int target = AI(0), pn = AI(1); int face, bp; struct gltex* t = texziel(c, target, &face, &bp);
        if (bp < 0) { fehler(c, GL_INVALID_ENUM); return 1; } if (!t) { fehler(c, GL_INVALID_OPERATION); return 1; }
        int e = sparm_setzen(&t->sp, pn, A(2), t, c->ver); if (e) fehler(c, e); tex_ungueltig(t); return 1;
    }
    case GLO_gettexparameter: {
        int face, bp; struct gltex* t = texziel(c, AI(0), &face, &bp); if (bp < 0) { fehler(c, GL_INVALID_ENUM); return 0; } if (!t) { fehler(c, GL_INVALID_OPERATION); return 0; } int pn = AI(1);
        switch (pn) {
        case GL_TEXTURE_MIN_FILTER: RET1(t->sp.minf); case GL_TEXTURE_MAG_FILTER: RET1(t->sp.magf); case GL_TEXTURE_WRAP_S: RET1(t->sp.wraps); case GL_TEXTURE_WRAP_T: RET1(t->sp.wrapt); case GL_TEXTURE_WRAP_R: RET1(t->sp.wrapr);
        case GL_TEXTURE_BASE_LEVEL: RET1(t->base); case GL_TEXTURE_MAX_LEVEL: RET1(t->maxl > 1000 ? 1000 : t->maxl); case GL_TEXTURE_MIN_LOD: RET1(t->sp.minlod); case GL_TEXTURE_MAX_LOD: RET1(t->sp.maxlod);
        case GL_TEXTURE_COMPARE_MODE: RET1(t->sp.cmpmode); case GL_TEXTURE_COMPARE_FUNC: RET1(t->sp.cmpfunc);
        case GL_TEXTURE_IMMUTABLE_FORMAT: RET1(t->immutable); case GL_TEXTURE_IMMUTABLE_LEVELS: RET1(t->immutable ? t->nimm : 0);
        case GL_TEXTURE_MAX_ANISOTROPY: RET1(1);
        }
        fehler(c, GL_INVALID_ENUM); return 0;
    }
    case GLO_gettexlevelparam: {
        int face, bp; struct gltex* t = texziel(c, AI(0), &face, &bp); int lv = AI(1); if (bp < 0 || !t || lv < 0 || lv >= MAXTEXLV) { fehler(c, GL_INVALID_OPERATION); return 0; }
        const struct img* L = &t->lv[face][lv]; RET1(AI(2) == 0x1000 ? L->w : AI(2) == 0x1001 ? L->h : AI(2) == 0x8071 ? L->d : L->F ? L->F->ifmt : 0);
    }
    case GLO_generatemipmap: {
        int face, bp; struct gltex* t = texziel(c, AI(0), &face, &bp); if (bp < 0) { fehler(c, GL_INVALID_ENUM); return 1; }
        if (!t || t->base < 0 || t->base >= MAXTEXLV || !t->lv[0][t->base].px) { fehler(c, GL_INVALID_OPERATION); return 1; }
        const struct fmt* F = t->lv[0][t->base].F;
        if (F->kind == K_D || F->kind == K_I || F->kind == K_U || (F->kind == K_F && (F->fl & FL_SNORM) == 0 && F->kind != K_F && 0)) { fehler(c, GL_INVALID_OPERATION); return 1; }
        int nf = bp == 1 ? 6 : 1;
        for (int f = 0; f < nf; f++) { if (!t->lv[f][t->base].px) { fehler(c, GL_INVALID_OPERATION); return 1; } if (!mipmaps_bauen(t, f, t->base)) { fehler(c, GL_OUT_OF_MEMORY); return 1; } }
        tex_ungueltig(t); return 1;
    }
    case GLO_copytex: {
        /* a0: 0 = copyTexImage2D(target, level, ifmt, x, y, w, h), 1 = copyTexSubImage2D(target, level, xo, yo, x, y, w, h) */
        int sub = AI(0); int target = AI(1), level = AI(2);
        int face, bp; struct gltex* t = texziel(c, target, &face, &bp);
        if (bp < 0 || bp > 1) { fehler(c, GL_INVALID_ENUM); return 1; }
        if (!t || level < 0 || level >= MAXTEXLV) { fehler(c, GL_INVALID_OPERATION); return 1; }
        int xo = sub ? AI(3) : 0, yo = sub ? AI(4) : 0, x = sub ? AI(5) : AI(4), y = sub ? AI(6) : AI(5), w = sub ? AI(7) : AI(6), h = sub ? AI(8) : AI(7);
        if (w < 0 || h < 0 || w > MAXTEXSIZE || h > MAXTEXSIZE) { fehler(c, GL_INVALID_VALUE); return 1; }
        struct img* L = &t->lv[face][level];
        if (!sub) {
            if (t->immutable) { fehler(c, GL_INVALID_OPERATION); return 1; }
            int ifmt = AI(3); int rf = ifmt == GL_RGBA ? GL_RGBA8 : ifmt == GL_RGB ? GL_RGB8 : ifmt; const struct fmt* F = fmt_von(rf);
            if (!F || F->kind == K_D) { fehler(c, GL_INVALID_ENUM); return 1; }
            if (!img_neu(L, F, w, h, 1)) { fehler(c, GL_OUT_OF_MEMORY); return 1; }
        } else if (!L->px || xo < 0 || yo < 0 || xo + w > L->w || yo + h > L->h) { fehler(c, GL_INVALID_VALUE); return 1; }
        int e = copy_aus_fb(c, L, xo, yo, 0, x, y, w, h); if (e) fehler(c, e);
        tex_ungueltig(t); return 1;
    }
    case GLO_copytexsub3d: {
        /* (target, level, xo, yo, zo, x, y, w, h) */
        int face, bp; struct gltex* t = texziel(c, AI(0), &face, &bp); int level = AI(1); if (bp < 2) { fehler(c, GL_INVALID_ENUM); return 1; }
        if (!t || level < 0 || level >= MAXTEXLV) { fehler(c, GL_INVALID_OPERATION); return 1; }
        struct img* L = &t->lv[0][level]; int xo = AI(2), yo = AI(3), zo = AI(4), x = AI(5), y = AI(6), w = AI(7), h = AI(8);
        if (!L->px || xo < 0 || yo < 0 || zo < 0 || xo + w > L->w || yo + h > L->h || zo >= L->d) { fehler(c, GL_INVALID_VALUE); return 1; }
        int e = copy_aus_fb(c, L, xo, yo, zo, x, y, w, h); if (e) fehler(c, e);
        tex_ungueltig(t); return 1;
    }
    /* ── Sampler-Objekte ── */
    case GLO_createsampler: { struct glsamp* sm = (struct glsamp*)calloc(1, sizeof *sm); if (!sm) RET1(0); sparm_grund(&sm->sp); RET1(tbl_add(&c->samps, sm)); }
    case GLO_deletesampler: { int id = AI(0); struct glsamp* sm = (struct glsamp*)tbl_get(&c->samps, id); if (!sm) return 1; free(sm); c->samps.p[id - 1] = 0; for (int u = 0; u < MAXUNITS; u++) if (c->unit_samp[u] == id) c->unit_samp[u] = 0; return 1; }
    case GLO_bindsampler: { int u = AI(0), id = AI(1); if (u < 0 || u >= MAXUNITS) { fehler(c, GL_INVALID_VALUE); return 1; } if (id && !tbl_get(&c->samps, id)) { fehler(c, GL_INVALID_OPERATION); return 1; } c->unit_samp[u] = id; return 1; }
    case GLO_samplerparam: { struct glsamp* sm = (struct glsamp*)tbl_get(&c->samps, AI(0)); if (!sm) { fehler(c, GL_INVALID_OPERATION); return 1; } int e = sparm_setzen(&sm->sp, AI(1), A(2), 0, c->ver); if (e) fehler(c, e); return 1; }
    case GLO_getsamplerparam: {
        struct glsamp* sm = (struct glsamp*)tbl_get(&c->samps, AI(0)); if (!sm) { fehler(c, GL_INVALID_OPERATION); return 0; }
        switch (AI(1)) {
        case GL_TEXTURE_MIN_FILTER: RET1(sm->sp.minf); case GL_TEXTURE_MAG_FILTER: RET1(sm->sp.magf); case GL_TEXTURE_WRAP_S: RET1(sm->sp.wraps); case GL_TEXTURE_WRAP_T: RET1(sm->sp.wrapt); case GL_TEXTURE_WRAP_R: RET1(sm->sp.wrapr);
        case GL_TEXTURE_MIN_LOD: RET1(sm->sp.minlod); case GL_TEXTURE_MAX_LOD: RET1(sm->sp.maxlod); case GL_TEXTURE_LOD_BIAS: RET1(sm->sp.lodbias); case GL_TEXTURE_COMPARE_MODE: RET1(sm->sp.cmpmode); case GL_TEXTURE_COMPARE_FUNC: RET1(sm->sp.cmpfunc);
        }
        fehler(c, GL_INVALID_ENUM); return 0;
    }
    /* ── Framebuffer / Renderbuffer ── */
    case GLO_createframebuffer: { struct glfb* fb = (struct glfb*)calloc(1, sizeof *fb); if (!fb) RET1(0); for (int i = 0; i < MAXDRAW; i++) fb->drawbuf[i] = GL_NONE; fb->drawbuf[0] = GL_COLOR_ATTACHMENT0; fb->readbuf = GL_COLOR_ATTACHMENT0; RET1(tbl_add(&c->fbs, fb)); }
    case GLO_deleteframebuffer: { int id = AI(0); void* p = tbl_get(&c->fbs, id); if (p) { free(p); c->fbs.p[id - 1] = 0; if (c->fb_draw == id) c->fb_draw = 0; if (c->fb_read == id) c->fb_read = 0; } return 1; }
    case GLO_bindframebuffer: {
        int t = AI(0), id = AI(1); if (id && !tbl_get(&c->fbs, id)) { fehler(c, GL_INVALID_OPERATION); return 1; }
        if (t == GL_FRAMEBUFFER) { c->fb_draw = id; c->fb_read = id; } else if (c->ver >= 2 && t == GL_DRAW_FRAMEBUFFER) c->fb_draw = id; else if (c->ver >= 2 && t == GL_READ_FRAMEBUFFER) c->fb_read = id; else fehler(c, GL_INVALID_ENUM);
        return 1;
    }
    case GLO_framebuffertexture: {
        /* (fbtarget, attachment, textarget, tex, level, layer) */
        int ft = AI(0); int fid = ft == GL_READ_FRAMEBUFFER ? c->fb_read : c->fb_draw;
        struct glfb* fb = (struct glfb*)tbl_get(&c->fbs, fid); if (!fb) { fehler(c, GL_INVALID_OPERATION); return 1; }
        int att = AI(1), tt = AI(2), id = AI(3), lv = AI(4), layer = AI(5);
        struct attach* at = att >= GL_COLOR_ATTACHMENT0 && att < GL_COLOR_ATTACHMENT0 + MAXDRAW ? &fb->c[att - GL_COLOR_ATTACHMENT0] : att == GL_DEPTH_ATTACHMENT ? &fb->d : att == GL_STENCIL_ATTACHMENT ? &fb->s : att == GL_DEPTH_STENCIL_ATTACHMENT ? &fb->ds : 0;
        if (!at) { fehler(c, GL_INVALID_ENUM); return 1; }
        if (att == GL_DEPTH_ATTACHMENT || att == GL_STENCIL_ATTACHMENT) fb->ds.kind = 0; else if (att == GL_DEPTH_STENCIL_ATTACHMENT) { fb->d.kind = 0; fb->s.kind = 0; }
        if (!id) { at->kind = 0; return 1; }
        struct gltex* tx = (struct gltex*)tbl_get(&c->texs, id); if (!tx || lv < 0 || lv >= MAXTEXLV) { fehler(c, GL_INVALID_OPERATION); return 1; }
        if (c->ver < 2 && lv != 0) { fehler(c, GL_INVALID_VALUE); return 1; }
        at->kind = 1; at->id = id; at->level = lv;
        at->layer = tt >= GL_TEXTURE_CUBE_MAP_POSITIVE_X && tt < GL_TEXTURE_CUBE_MAP_POSITIVE_X + 6 ? tt - GL_TEXTURE_CUBE_MAP_POSITIVE_X : layer;
        return 1;
    }
    case GLO_framebufferrenderbuffer: {
        int ft = AI(0); int fid = ft == GL_READ_FRAMEBUFFER ? c->fb_read : c->fb_draw;
        struct glfb* fb = (struct glfb*)tbl_get(&c->fbs, fid); if (!fb) { fehler(c, GL_INVALID_OPERATION); return 1; }
        int att = AI(1), id = AI(2);
        struct attach* at = att >= GL_COLOR_ATTACHMENT0 && att < GL_COLOR_ATTACHMENT0 + MAXDRAW ? &fb->c[att - GL_COLOR_ATTACHMENT0] : att == GL_DEPTH_ATTACHMENT ? &fb->d : att == GL_STENCIL_ATTACHMENT ? &fb->s : att == GL_DEPTH_STENCIL_ATTACHMENT ? &fb->ds : 0;
        if (!at) { fehler(c, GL_INVALID_ENUM); return 1; }
        if (att == GL_DEPTH_ATTACHMENT || att == GL_STENCIL_ATTACHMENT) fb->ds.kind = 0; else if (att == GL_DEPTH_STENCIL_ATTACHMENT) { fb->d.kind = 0; fb->s.kind = 0; }
        if (!id) { at->kind = 0; return 1; } if (!tbl_get(&c->rbs, id)) { fehler(c, GL_INVALID_OPERATION); return 1; }
        at->kind = 2; at->id = id; return 1;
    }
    case GLO_checkframebuffer: {
        int ft = AI(0); int read = ft == GL_READ_FRAMEBUFFER; struct target T; RET1(fb_aufbau(c, read ? c->fb_read : c->fb_draw, read, &T));
    }
    case GLO_getfbattachparam: {
        int ft = AI(0), att = AI(1), pn = AI(2); int fid = ft == GL_READ_FRAMEBUFFER ? c->fb_read : c->fb_draw;
        if (!fid) {
            if (att != GL_BACK && att != GL_DEPTH && att != GL_STENCIL) { fehler(c, GL_INVALID_ENUM); return 0; }
            int has = att == GL_BACK ? 1 : att == GL_DEPTH ? c->a_depth : c->a_stencil;
            switch (pn) {
            case 0x8CD0: RET1(has ? 0x8218 : 0); case 0x8212: case 0x8213: case 0x8214: RET1(att == GL_BACK ? 8 : 0); case 0x8215: RET1(att == GL_BACK && c->a_alpha ? 8 : 0);
            case 0x8216: RET1(att == GL_DEPTH && has ? 24 : 0); case 0x8217: RET1(att == GL_STENCIL && has ? 8 : 0);
            case 0x8211: RET1(0x8C17); case 0x8210: RET1(0x2601);
            }
            fehler(c, GL_INVALID_ENUM); return 0;
        }
        struct glfb* fb = (struct glfb*)tbl_get(&c->fbs, fid); if (!fb) return 0;
        struct attach* at = att >= GL_COLOR_ATTACHMENT0 && att < GL_COLOR_ATTACHMENT0 + MAXDRAW ? &fb->c[att - GL_COLOR_ATTACHMENT0] : att == GL_DEPTH_ATTACHMENT ? (fb->d.kind ? &fb->d : &fb->ds) : att == GL_STENCIL_ATTACHMENT ? (fb->s.kind ? &fb->s : &fb->ds) : att == GL_DEPTH_STENCIL_ATTACHMENT ? &fb->ds : 0;
        if (!at) { fehler(c, GL_INVALID_ENUM); return 0; }
        struct img* im = 0; int layer = 0; if (at->kind) att_ziel(c, at, &im, &layer);
        switch (pn) {
        case 0x8CD0: RET1(at->kind == 1 ? 0x1702 : at->kind == 2 ? GL_RENDERBUFFER : 0);
        case 0x8CD1: RET1(at->kind ? at->id : 0);
        case 0x8CD2: RET1(at->level);
        case 0x8CD3: { struct gltex* t = (struct gltex*)tbl_get(&c->texs, at->id); RET1(at->kind == 1 && t && t->target == GL_TEXTURE_CUBE_MAP ? GL_TEXTURE_CUBE_MAP_POSITIVE_X + at->layer : 0); }
        case 0x8CD4: { struct gltex* t = (struct gltex*)tbl_get(&c->texs, at->id); RET1(at->kind == 1 && t && t->target != GL_TEXTURE_CUBE_MAP ? at->layer : 0); }
        case 0x8211: if (!im) { fehler(c, GL_INVALID_OPERATION); return 0; } RET1(im->F->kind == K_I ? GL_INT : im->F->kind == K_U ? GL_UNSIGNED_INT : im->F->kind == K_D ? (im->F->bits[0] == 32 ? GL_FLOAT : 0x8C17) : (im->F->fl & FL_SNORM) ? 0x8F9C : (im->F->kind == K_F && !(im->F->fl & FL_CLAMP01)) ? GL_FLOAT : 0x8C17);
        case 0x8210: if (!im) { fehler(c, GL_INVALID_OPERATION); return 0; } RET1((im->F->fl & FL_SRGB) ? 0x8C40 : 0x2601);
        case 0x8212: case 0x8213: case 0x8214: case 0x8215: { if (!im) { fehler(c, GL_INVALID_OPERATION); return 0; } int k = pn - 0x8212; RET1(im->F->kind == K_D ? 0 : k < im->F->nch ? (im->F->kind == K_F ? (im->F->fl & FL_HALF ? 16 : 32) : im->F->bits[k]) : 0); }
        case 0x8216: RET1(im && fmt_hat_depth(im->F) ? im->F->bits[0] : 0);
        case 0x8217: RET1(im && fmt_hat_stencil(im->F) ? 8 : 0);
        }
        fehler(c, GL_INVALID_ENUM); return 0;
    }
    case GLO_createrenderbuffer: { struct glrb* rb = (struct glrb*)calloc(1, sizeof *rb); RET1(tbl_add(&c->rbs, rb)); }
    case GLO_deleterenderbuffer: { int id = AI(0); struct glrb* rb = (struct glrb*)tbl_get(&c->rbs, id); if (rb) { rb_frei(rb); c->rbs.p[id - 1] = 0; if (c->rb_bound == id) c->rb_bound = 0; } return 1; }
    case GLO_bindrenderbuffer: { int id = AI(0); if (id && !tbl_get(&c->rbs, id)) { fehler(c, GL_INVALID_OPERATION); return 1; } c->rb_bound = id; return 1; }
    case GLO_renderbufferstorage: {
        struct glrb* rb = (struct glrb*)tbl_get(&c->rbs, c->rb_bound); if (!rb) { fehler(c, GL_INVALID_OPERATION); return 1; }
        int e = rb_speicher(c, rb, AI(0), AI(1), AI(2), AI(3)); if (e) fehler(c, e); return 1;
    }
    case GLO_getrbparam: {
        struct glrb* rb = (struct glrb*)tbl_get(&c->rbs, c->rb_bound); if (!rb) { fehler(c, GL_INVALID_OPERATION); return 0; }
        const struct fmt* F = rb->im.F;
        switch (AI(0)) {
        case 0x8D42: RET1(rb->im.w); case 0x8D43: RET1(rb->im.h); case 0x8D44: RET1(rb->ifmt ? rb->ifmt : GL_RGBA4); case 0x8CAB: RET1(rb->samples);
        case 0x8D50: case 0x8D51: case 0x8D52: case 0x8D53: { int k = AI(0) - 0x8D50; RET1(F && F->kind != K_D && k < F->nch ? (F->kind == K_F ? (F->fl & FL_HALF ? 16 : 32) : F->bits[k]) : 0); }
        case 0x8D54: RET1(F && fmt_hat_depth(F) ? F->bits[0] : 0); case 0x8D55: RET1(F && fmt_hat_stencil(F) ? 8 : 0);
        }
        fehler(c, GL_INVALID_ENUM); return 0;
    }
    case GLO_drawbuffers: {
        int nb = AI(0);
        if (nb < 0 || nb > MAXDRAW) { fehler(c, GL_INVALID_VALUE); return 1; }
        int b[MAXDRAW]; for (int i = 0; i < MAXDRAW; i++) b[i] = i < nb ? AI(1 + i) : GL_NONE;
        if (!c->fb_draw) { if (nb != 1 || (b[0] != GL_BACK && b[0] != GL_NONE)) { fehler(c, GL_INVALID_OPERATION); return 1; } c->def_drawbuf = b[0]; return 1; }
        struct glfb* fb = (struct glfb*)tbl_get(&c->fbs, c->fb_draw); if (!fb) return 1;
        for (int i = 0; i < nb; i++) if (b[i] != GL_NONE && b[i] != GL_COLOR_ATTACHMENT0 + i) { fehler(c, GL_INVALID_OPERATION); return 1; }
        for (int i = 0; i < MAXDRAW; i++) fb->drawbuf[i] = b[i];
        return 1;
    }
    case GLO_readbuffer: {
        int b = AI(0);
        if (!c->fb_read) { if (b != GL_BACK && b != GL_NONE) { fehler(c, GL_INVALID_OPERATION); return 1; } c->def_readbuf = b; return 1; }
        struct glfb* fb = (struct glfb*)tbl_get(&c->fbs, c->fb_read); if (!fb) return 1;
        if (b != GL_NONE && (b < GL_COLOR_ATTACHMENT0 || b >= GL_COLOR_ATTACHMENT0 + MAXDRAW)) { fehler(c, GL_INVALID_OPERATION); return 1; }
        fb->readbuf = b; return 1;
    }
    case GLO_clearbuffer: op_clearbuffer(c, a, na); MARK(); return 1;
    case GLO_blitfb: op_blit(c, a, na); MARK(); return 1;
    case GLO_getinternalformat: {
        int f = AI(1), pn = AI(2); const struct fmt* F = fmt_von(f); if (f == GL_DEPTH_COMPONENT16 || f == GL_STENCIL_INDEX8) F = fmt_von(f);
        if (pn == 0x80A9) { if (F && (F->kind == K_D || (F->fl & FL_REND) )) { r->v[0] = 4; r->v[1] = 2; r->v[2] = 1; r->nv = 3; return 1; } r->nv = 0; return 1; }
        if (pn == 0x9380) RET1(F && (F->kind == K_D || (F->fl & FL_REND)) ? 3 : 0);
        fehler(c, GL_INVALID_ENUM); return 0;
    }
    /* ── Vertex-Array-Objekte ── */
    case GLO_createvao: RET1(tbl_add(&c->vaos, calloc(1, sizeof(struct vao))));
    case GLO_deletevao: { int id = AI(0); struct vao* v = (struct vao*)tbl_get(&c->vaos, id); if (v) { if (c->vao == v) { c->vao = &c->vao0; c->vao_id = 0; } free(v); c->vaos.p[id - 1] = 0; } return 1; }
    case GLO_bindvao: { int id = AI(0); struct vao* v = id ? (struct vao*)tbl_get(&c->vaos, id) : &c->vao0; if (!v) { fehler(c, GL_INVALID_OPERATION); return 1; } c->vao = v; c->vao_id = id; return 1; }
    /* ── Transform Feedback ── */
    case GLO_createtf: { struct gltf* t = (struct gltf*)calloc(1, sizeof *t); RET1(tbl_add(&c->tfs, t)); }
    case GLO_deletetf: { int id = AI(0); struct gltf* t = (struct gltf*)tbl_get(&c->tfs, id); if (!t) return 1; free(t); c->tfs.p[id - 1] = 0; if (c->tf_cur == id) c->tf_cur = 0; return 1; }
    case GLO_bindtf: {
        int id = AI(0); struct gltf* cur = c->tf_cur ? (struct gltf*)tbl_get(&c->tfs, c->tf_cur) : &c->tf0;
        if (id && !tbl_get(&c->tfs, id)) { fehler(c, GL_INVALID_OPERATION); return 1; }
        if (cur && cur->active && !cur->paused) { fehler(c, GL_INVALID_OPERATION); return 1; }
        c->tf_cur = id; return 1;
    }
    case GLO_begintf: {
        struct gltf* t = c->tf_cur ? (struct gltf*)tbl_get(&c->tfs, c->tf_cur) : &c->tf0; struct glprog* pr = (struct glprog*)tbl_get(&c->prgs, c->prog_cur);
        int mode = AI(0); if (mode != GL_POINTS && mode != GL_LINES && mode != GL_TRIANGLES) { fehler(c, GL_INVALID_ENUM); return 1; }
        if (!t || t->active || !pr || !pr->ntfv) { fehler(c, GL_INVALID_OPERATION); return 1; }
        int nb = pr->tfmode == GL_SEPARATE_ATTRIBS ? pr->ntfv : 1;
        for (int i = 0; i < nb; i++) if (!tbl_get(&c->bufs, t->buf[i])) { fehler(c, GL_INVALID_OPERATION); return 1; }
        t->active = 1; t->paused = 0; t->mode = mode; t->prims = 0; t->prog = c->prog_cur; for (int i = 0; i < MAXTFB; i++) t->pos[i] = 0;
        return 1;
    }
    case GLO_endtf: { struct gltf* t = c->tf_cur ? (struct gltf*)tbl_get(&c->tfs, c->tf_cur) : &c->tf0; if (!t || !t->active) { fehler(c, GL_INVALID_OPERATION); return 1; } t->active = 0; t->paused = 0; MARK(); return 1; }
    case GLO_pausetf: { struct gltf* t = c->tf_cur ? (struct gltf*)tbl_get(&c->tfs, c->tf_cur) : &c->tf0; if (!t || !t->active || t->paused) { fehler(c, GL_INVALID_OPERATION); return 1; } t->paused = 1; return 1; }
    case GLO_resumetf: { struct gltf* t = c->tf_cur ? (struct gltf*)tbl_get(&c->tfs, c->tf_cur) : &c->tf0; if (!t || !t->active || !t->paused) { fehler(c, GL_INVALID_OPERATION); return 1; } t->paused = 0; return 1; }
    case GLO_tfvaryings: {
        struct glprog* p = (struct glprog*)tbl_get(&c->prgs, AI(0)); int mode = AI(1); if (!p) { fehler(c, GL_INVALID_VALUE); return 1; }
        if (mode != GL_INTERLEAVED_ATTRIBS && mode != GL_SEPARATE_ATTRIBS) { fehler(c, GL_INVALID_ENUM); return 1; }
        p->tfmode = mode; p->ntfn = 0;
        if (s && *s) { const char* q = s; while (*q && p->ntfn < 16) { int l = 0; while (*q && *q != ',' && l < 47) p->tfnames[p->ntfn][l++] = *q++; p->tfnames[p->ntfn][l] = 0; p->ntfn++; if (*q == ',') q++; } }
        if (mode == GL_SEPARATE_ATTRIBS && p->ntfn > 4) { fehler(c, GL_INVALID_VALUE); p->ntfn = 0; }
        return 1;
    }
    case GLO_gettfvarying: {
        struct glprog* p = (struct glprog*)tbl_get(&c->prgs, AI(0)); int i = AI(1); if (!p || i < 0 || i >= p->ntfv) { fehler(c, GL_INVALID_VALUE); return 0; }
        str_kopieren(r, p->tfv[i].name); r->v[0] = p->tfv[i].gltype; r->v[1] = p->tfv[i].size > 0 ? 1 : 0; r->nv = 2; return 1;
    }
    /* ── Abfragen ── */
    case GLO_createquery: { struct glq* q = (struct glq*)calloc(1, sizeof *q); RET1(tbl_add(&c->qrys, q)); }
    case GLO_deletequery: { int id = AI(0); struct glq* q = (struct glq*)tbl_get(&c->qrys, id); if (!q) return 1; free(q); c->qrys.p[id - 1] = 0; if (c->q_any == id) c->q_any = 0; if (c->q_tf == id) c->q_tf = 0; return 1; }
    case GLO_beginquery: {
        int t = AI(0), id = AI(1); struct glq* q = (struct glq*)tbl_get(&c->qrys, id); int any = t == GL_ANY_SAMPLES_PASSED || t == GL_ANY_SAMPLES_PASSED_CONSERVATIVE, tfq = t == GL_TRANSFORM_FEEDBACK_PRIMITIVES_WRITTEN;
        if (c->ver < 2 || (!any && !tfq)) { fehler(c, GL_INVALID_ENUM); return 1; } if (!q || q->active || (q->target && q->target != t) || (any ? c->q_any : c->q_tf)) { fehler(c, GL_INVALID_OPERATION); return 1; }
        q->target = t; q->active = 1; q->avail = 0;
        if (any) { q->start = c->samples; c->q_any = id; } else { struct gltf* tf = c->tf_cur ? (struct gltf*)tbl_get(&c->tfs, c->tf_cur) : &c->tf0; q->start = tf ? (unsigned long long)tf->prims : 0; c->q_tf = id; }
        return 1;
    }
    case GLO_endquery: {
        int t = AI(0); int any = t == GL_ANY_SAMPLES_PASSED || t == GL_ANY_SAMPLES_PASSED_CONSERVATIVE, tfq = t == GL_TRANSFORM_FEEDBACK_PRIMITIVES_WRITTEN;
        if (!any && !tfq) { fehler(c, GL_INVALID_ENUM); return 1; }
        int id = any ? c->q_any : c->q_tf; struct glq* q = (struct glq*)tbl_get(&c->qrys, id); if (!q || !q->active) { fehler(c, GL_INVALID_OPERATION); return 1; }
        if (any) q->result = c->samples > q->start ? 1 : 0;
        else { struct gltf* tf = c->tf_cur ? (struct gltf*)tbl_get(&c->tfs, c->tf_cur) : &c->tf0; q->result = tf ? (double)((unsigned long long)tf->prims - q->start) : 0; }
        q->active = 0; q->avail = 1; if (any) c->q_any = 0; else c->q_tf = 0; return 1;
    }
    case GLO_getquery: {
        struct glq* q = (struct glq*)tbl_get(&c->qrys, AI(0)); if (!q) { fehler(c, GL_INVALID_OPERATION); return 0; }
        if (AI(1) == GL_QUERY_RESULT_AVAILABLE) RET1(q->avail); if (AI(1) == GL_QUERY_RESULT) RET1(q->result);
        fehler(c, GL_INVALID_ENUM); return 0;
    }
    case GLO_getqueryparam: {
        int t = AI(0); if (AI(1) != GL_CURRENT_QUERY) { fehler(c, GL_INVALID_ENUM); return 0; }
        if (t == GL_ANY_SAMPLES_PASSED || t == GL_ANY_SAMPLES_PASSED_CONSERVATIVE) RET1(c->q_any); if (t == GL_TRANSFORM_FEEDBACK_PRIMITIVES_WRITTEN) RET1(c->q_tf);
        fehler(c, GL_INVALID_ENUM); return 0;
    }
    /* ── Zeichnen ── */
    case GLO_drawarrays: zeichnen(c, AI(0), AI(1), AI(2), 0, 0, 1, 0); MARK(); return 1;
    case GLO_drawelements: zeichnen(c, AI(0), 0, AI(1), AI(2), (long)A(3), 1, 1); MARK(); return 1;
    case GLO_drawarrays_inst: zeichnen(c, AI(0), AI(1), AI(2), 0, 0, AI(3), 0); MARK(); return 1;
    case GLO_drawelements_inst: zeichnen(c, AI(0), 0, AI(1), AI(2), (long)A(3), AI(4), 1); MARK(); return 1;
    case GLO_release: gl_knoten_frei(n); return 1;
    }
    return 0;
    #undef MARK
}

void gl_knoten_frei(struct dom_node* n) {
    for (int i = 0; i < g_nctx; i++) {
        struct glctx* c = g_ctx[i]; if (!c || c->node != n) continue;
        for (int k = 0; k < c->bufs.n; k++) if (c->bufs.p[k]) { free(((struct glbuf*)c->bufs.p[k])->d); free(c->bufs.p[k]); }
        for (int k = 0; k < c->texs.n; k++) if (c->texs.p[k]) tex_frei((struct gltex*)c->texs.p[k]);
        for (int k = 0; k < c->fbs.n; k++) free(c->fbs.p[k]);
        for (int k = 0; k < c->rbs.n; k++) if (c->rbs.p[k]) rb_frei((struct glrb*)c->rbs.p[k]);
        for (int k = 0; k < c->shs.n; k++) if (c->shs.p[k]) { struct glshader* sh = (struct glshader*)c->shs.p[k]; glsl_shader_free(sh->sh); free(sh->src); free(sh); }
        for (int k = 0; k < c->prgs.n; k++) if (c->prgs.p[k]) { struct glprog* p = (struct glprog*)c->prgs.p[k]; glsl_prog_free(p->p); free(p); }
        for (int k = 0; k < c->vaos.n; k++) free(c->vaos.p[k]);
        for (int k = 0; k < c->samps.n; k++) free(c->samps.p[k]);
        for (int k = 0; k < c->tfs.n; k++) free(c->tfs.p[k]);
        for (int k = 0; k < c->qrys.n; k++) free(c->qrys.p[k]);
        free(c->wkstack);
        free(c->bufs.p); free(c->texs.p); free(c->fbs.p); free(c->rbs.p); free(c->shs.p); free(c->prgs.p); free(c->vaos.p); free(c->samps.p); free(c->tfs.p); free(c->qrys.p);
        ctx_loeschen(c); free(c); g_ctx[i] = 0;
    }
}
