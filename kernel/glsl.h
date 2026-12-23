/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
#ifndef GLSL_H
#define GLSL_H
/*
 * GLSL ES 1.00 (WebGL 1) und GLSL ES 3.00 (WebGL 2): Vorverarbeitung, Uebersetzer in einen getypten Syntaxbaum und Interpreter,
 * alles von Grund auf selbst. Jeder Wert belegt einen 32-Bit-Platz (ein "float"-Platz): float als Gleitkommazahl, int/uint/Sampler als
 * Bitmuster der Ganzzahl (memcpy), bool als 0.0/1.0. Matrizen spaltenweise. Gleitkomma braucht SSE2: diese Datei gehoert zur
 * QuickJS-Gruppe des Makefiles (dort wird der SSE-Zustand beim Taskwechsel gesichert), nicht zum uebrigen Kernel.
 */
#include <stdint.h>
#include <string.h>

#define GLSL_MAX_ATTR 16
#define GLSL_MAX_VARY 32
#define GLSL_MAX_UNI 256
#define GLSL_MAX_BLOCKS 16
#define GLSL_MAX_LEAF 96
#define GLSL_MAX_OUT 8
#define GLSL_G_POSITION 0       /* feste Lage der eingebauten Variablen im Globalbereich */
#define GLSL_G_POINTSIZE 4
#define GLSL_G_VERTEXID 8       /* nur Vertex-Stufe */
#define GLSL_G_INSTANCEID 9
#define GLSL_G_FRAGCOORD 8      /* nur Fragment-Stufe */
#define GLSL_G_FRONT 12
#define GLSL_G_POINTCOORD 13
#define GLSL_G_FRAGCOLOR 16
#define GLSL_G_FRAGDEPTH 20
#define GLSL_G_USER 32

/* GL-Typkonstanten (wie in WebGL) */
#define GLT_FLOAT 0x1406
#define GLT_FLOAT_VEC2 0x8B50
#define GLT_FLOAT_VEC3 0x8B51
#define GLT_FLOAT_VEC4 0x8B52
#define GLT_INT 0x1404
#define GLT_INT_VEC2 0x8B53
#define GLT_INT_VEC3 0x8B54
#define GLT_INT_VEC4 0x8B55
#define GLT_UINT 0x1405
#define GLT_UINT_VEC2 0x8DC6
#define GLT_UINT_VEC3 0x8DC7
#define GLT_UINT_VEC4 0x8DC8
#define GLT_BOOL 0x8B56
#define GLT_BOOL_VEC2 0x8B57
#define GLT_BOOL_VEC3 0x8B58
#define GLT_BOOL_VEC4 0x8B59
#define GLT_MAT2 0x8B5A
#define GLT_MAT3 0x8B5B
#define GLT_MAT4 0x8B5C
#define GLT_MAT2x3 0x8B65
#define GLT_MAT2x4 0x8B66
#define GLT_MAT3x2 0x8B67
#define GLT_MAT3x4 0x8B68
#define GLT_MAT4x2 0x8B69
#define GLT_MAT4x3 0x8B6A
#define GLT_SAMPLER2D 0x8B5E
#define GLT_SAMPLER3D 0x8B5F
#define GLT_SAMPLERCUBE 0x8B60
#define GLT_SAMPLER2D_SHADOW 0x8B62
#define GLT_SAMPLER2D_ARRAY 0x8DC1
#define GLT_SAMPLER2D_ARRAY_SHADOW 0x8DC4
#define GLT_SAMPLERCUBE_SHADOW 0x8DC5
#define GLT_ISAMPLER2D 0x8DCA
#define GLT_ISAMPLER3D 0x8DCB
#define GLT_ISAMPLERCUBE 0x8DCC
#define GLT_ISAMPLER2D_ARRAY 0x8DCF
#define GLT_USAMPLER2D 0x8DD2
#define GLT_USAMPLER3D 0x8DD3
#define GLT_USAMPLERCUBE 0x8DD4
#define GLT_USAMPLER2D_ARRAY 0x8DD7

/* Sampler-Arten (Dimension) und Wertklassen */
enum { GLSL_SD_2D, GLSL_SD_CUBE, GLSL_SD_3D, GLSL_SD_2DARR, GLSL_SD_2DSH, GLSL_SD_CUBESH, GLSL_SD_2DARRSH };
enum { GLSL_CLS_FLOAT, GLSL_CLS_INT, GLSL_CLS_UINT };

struct glsl_shader;

struct glsl_attr { char name[40]; int gltype; int ncomp; int goff; int loc; int cls; };
struct glsl_uni { char name[56]; int gltype; int count; int uoff; int ncomp; int sampler; };    /* ncomp = Plaetze je Element */
struct glsl_vary { int vs_off, fs_off, size, flat; };
struct glsl_fout { char name[40]; int loc; int goff; int gltype; int ncomp; int cls; int count; };
/* Ein Blatt eines Uniform-Blocks (std140): Quelle im Puffer -> Plaetze im Uniformbereich */
struct glsl_leaf { char name[56]; int gltype; int count; int boff, bstride, cols, rows, cls; int uoff, ncomp; };
struct glsl_block { char name[40]; int size; int nleaf; struct glsl_leaf leaf[GLSL_MAX_LEAF]; };

struct glsl_prog {
    struct glsl_shader *vs, *fs;
    int version;
    int nattr; struct glsl_attr attr[GLSL_MAX_ATTR];
    int nuni; struct glsl_uni uni[GLSL_MAX_UNI];
    float* U; int usize;                 /* Werte aller Uniforms */
    int nvary; struct glsl_vary vary[GLSL_MAX_VARY]; int vary_floats;
    int nout; struct glsl_fout out[GLSL_MAX_OUT];
    int nblk; struct glsl_block blk[GLSL_MAX_BLOCKS];
    int fs_g, vs_g;                      /* Globalbereich je Stufe */
    int fs_deriv, fs_depth, fs_itex;              /* nutzt dFdx/dFdy/fwidth; schreibt gl_FragDepth */
    int vs_uoff[GLSL_MAX_UNI], fs_uoff[GLSL_MAX_UNI];     /* Lage der Uniforms der jeweiligen Stufe im Bereich U */
};

struct glsl_shader* glsl_compile(int stage, const char* src, char* log, int loglen);    /* stage 0 = Vertex, 1 = Fragment; 0 bei Fehler */
void glsl_shader_free(struct glsl_shader* s);
int  glsl_nutzt_discard(const struct glsl_shader* s);
int  glsl_version(const struct glsl_shader* s);
/* Binden: attrib_loc(name) liefert eine vorbelegte Position oder -1 */
struct glsl_prog* glsl_link(struct glsl_shader* vs, struct glsl_shader* fs, int (*attrib_loc)(void*, const char*), void* ud, char* log, int loglen);
void glsl_prog_free(struct glsl_prog* p);
int  glsl_uniform_ort(const struct glsl_prog* p, const char* name);       /* Ortsnummer oder -1; Ort = Eintrag*1024 + Elementnummer */
/* Ausgaben der Vertex-Stufe (fuer Transform Feedback): Name -> Lage im Globalbereich; "gl_Position" eingeschlossen */
int  glsl_vs_ausgabe(const struct glsl_prog* p, const char* name, int* off, int* size, int* gltype);
int  glsl_vs_ausgabe_nr(const struct glsl_prog* p, int i, char* name, int* gltype, int* count);     /* Anzahl Varyings der Vertex-Stufe bei i<0 */
/* Uniform-Block: Quellpuffer (std140) in die Uniformplaetze uebertragen */
void glsl_block_laden(struct glsl_prog* p, int blk, const uint8_t* data, unsigned n);

/* Ausfuehren */
struct glsl_texreq {
    int skind, cls, unit;           /* Sampler-Art, Wertklasse, Textureinheit */
    float c[4];                     /* Koordinaten (bei Projektion schon geteilt) */
    float dref;                     /* Vergleichswert (Shadow-Sampler) */
    float bias, lod; int has_lod;   /* has_lod: lod ist ausdruecklich angegeben */
    int fetch; int ic[3]; int ilod; /* texelFetch: ganzzahlige Koordinaten */
    int off[3];                     /* Versatz */
    int has_grad, implicit; float dx[3], dy[3];
};
struct glsl_tex {
    int (*sample)(void* ud, const struct glsl_texreq* q, float* rgba);           /* rgba: bei Ganzzahl-Samplern Bitmuster */
    void (*size)(void* ud, int skind, int unit, int level, int* sz);               /* sz[3] */
    void* ud;
};
#define GLSL_DERIV_MAX 48
struct glsl_deriv { float x[GLSL_DERIV_MAX][4]; float y[GLSL_DERIV_MAX][4]; int n; };
/* Vertex: attrs[i] = vec4 je angemeldetem Attribut (Reihenfolge p->attr; Ganzzahl-Attribute als Bitmuster), out_g = Globalbereich (vs_g Floats, vorher genullt) */
void glsl_vs_run(const struct glsl_prog* p, const float (*attrs)[4], float* g, const struct glsl_tex* tx, int vertex_id, int instance_id);
/* Fragment: g = Globalbereich (fs_g Floats, vorher genullt, Varyings und gl_FragCoord eingetragen); Rueckgabe 1 = verworfen.
 * dmode: 0 = ohne Ableitungen, 1 = Nachbarlauf nach dv->x, 2 = nach dv->y (nur aufzeichnen), 3 = eigentlicher Lauf mit Ableitungen aus dv */
int  glsl_fs_run(const struct glsl_prog* p, float* g, const struct glsl_tex* tx, struct glsl_deriv* dv, int dmode);
/* wie glsl_fs_run, aber mit eigenem Zwischenspeicher (gleichzeitige Laeufe auf mehreren Kernen); stapel=0: der gemeinsame */
int  glsl_fs_run_st(const struct glsl_prog* p, float* g, const struct glsl_tex* tx, struct glsl_deriv* dv, int dmode, float* stapel, long nstapel);

/* Mathe (selbst geschrieben) */
float gm_sin(float x); float gm_cos(float x); float gm_tan(float x);
float gm_asin(float x); float gm_acos(float x); float gm_atan(float x); float gm_atan2(float y, float x);
float gm_exp(float x); float gm_log(float x); float gm_exp2(float x); float gm_log2(float x); float gm_pow(float x, float y);
float gm_sqrt(float x); float gm_floor(float x); float gm_ceil(float x); float gm_fract(float x);
float gm_sinh(float x); float gm_cosh(float x); float gm_tanh(float x); float gm_asinh(float x); float gm_acosh(float x); float gm_atanh(float x);
uint16_t gm_f2h(float f); float gm_h2f(uint16_t h);

static inline int32_t glsl_f2i(float f) { int32_t i; memcpy(&i, &f, 4); return i; }
static inline float glsl_i2f(int32_t i) { float f; memcpy(&f, &i, 4); return f; }
#endif
