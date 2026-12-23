/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
#ifndef WGSL_H
#define WGSL_H
/*
 * WGSL (WebGPU Shading Language): Frontend (Lexer, Parser, Typpruefung) und Compute-Interpreter, alles selbst geschrieben, kein JIT.
 * Ausfuehrung: alle Invocations einer Workgroup laufen Anweisung fuer Anweisung im Gleichschritt (Aktivmasken, je Lane eigener Ablaufzustand),
 * dadurch sind workgroupBarrier()/storageBarrier() einfache Synchronisationspunkte. Workgroups verteilen sich ueber par_fuer auf mehrere Kerne.
 * Speicherlayout aller Werte = WGSL-Layout (vec3 belegt 16 Byte Raster, Matrixspalten nach Spaltenausrichtung, Arrays mit Stride).
 * Gehoert zur QuickJS-Gruppe des Makefiles (SSE2-Gleitkomma).
 */
#include <stdint.h>
#include "wgpu.h"

struct wg_mod;

/* space: 3 = storage-Puffer, 4 = uniform-Puffer, 5 = Textur, 6 = Sampler, 7 = Speichertextur. access: Puffer 0 = read / 1 = read_write; Speichertextur 0 read / 1 write / 2 read_write.
 * tk = Textur-/Samplerart (TK_*), stype = Abtasttyp (0 float, 1 sint, 2 uint, 3 depth), sfmt = Formatnummer der Speichertextur (wgpu.h) */
struct wg_bindinfo { int group, binding; int space; int access; unsigned minsize; char name[40]; int tk, stype, sfmt; };
struct wg_entryinfo { char name[48]; int stage; /* 1 compute, 2 vertex, 3 fragment */ int wx, wy, wz; unsigned long long bindmask; /* Bits = Indizes in wg_bind() */ };
struct wg_data { void* data; unsigned size; const struct wg_tex* tex; const struct wg_samp* smp; };

/* ovn/ovv: Namen und Werte der override-Konstanten. Fehler -> NULL, err = Text, Zeile/Spalte in *line und *col (1-basiert) */
struct wg_mod* wg_compile(const char* src, const char** ovn, const double* ovv, int nov, char* err, int errlen, int* line, int* col);
void wg_free(struct wg_mod* m);
int wg_nentry(const struct wg_mod* m);
const struct wg_entryinfo* wg_entry(const struct wg_mod* m, int i);
int wg_nbind(const struct wg_mod* m);
unsigned wg_wgbytes(const struct wg_mod* m);   /* Workgroup-Speicher der Module in Byte */
const struct wg_bindinfo* wg_bind(const struct wg_mod* m, int i);
/* b[i] gehoert zu wg_bind(m, i). 1 = ok, 0 = Fehler (err) */
int wg_dispatch(struct wg_mod* m, int entry, const struct wg_data* b, int nb, unsigned x, unsigned y, unsigned z, char* err, int errlen);

/* ---- Vertex-/Fragmentstufen (Render-Pipeline, wgpu.c) ---- */
/* Ein-/Ausgabeliste eines Eintrittspunkts. builtin: 6 position, 7 vertex_index, 8 instance_index, 9 front_facing, 10 frag_depth, 11 sample_index, 12 sample_mask; sonst loc. sk: 0 f32, 1 i32, 2 u32, 3 bool */
struct wg_io { int builtin, loc, ncomp, sk, interp /* 0 perspective, 1 linear, 2 flat */, samp; };
struct wg_sig { int n; struct wg_io e[32]; };
int wg_entry_sig(const struct wg_mod* m, int entry, struct wg_sig* in, struct wg_sig* out);
struct wg_stage;
/* maxlanes: Invocations je Aufruf (Vertex: bis 256, Fragment: 4 = ein Quad), nslots: gleichzeitig laufende Aufrufer */
struct wg_stage* wg_stage_new(struct wg_mod* m, int entry, const struct wg_data* b, int nb, int maxlanes, int nslots, char* err, int errlen);
void wg_stage_free(struct wg_stage* s);
int wg_stage_claim(struct wg_stage* s);
void wg_stage_release(struct wg_stage* s, int slot);
struct wg_vsin { uint32_t attr[16][4]; uint32_t vindex, iindex; };
struct wg_vsout { float pos[4]; uint32_t var[16][4]; };
/* 0 = ok, sonst Fehlertext in wg_stage_err */
int wg_stage_vs(struct wg_stage* s, int slot, int n, const struct wg_vsin* in, struct wg_vsout* out);
struct wg_fsin { float pos[4]; uint32_t front, sidx, smask; uint32_t var[16][4]; };
struct wg_fsout { uint32_t color[8][4]; float depth; uint32_t smask; uint8_t has_depth, has_mask, disc; };
int wg_stage_fs(struct wg_stage* s, int slot, const struct wg_fsin in[4], struct wg_fsout out[4]);
const char* wg_stage_err(int code);

/* ---- Render-Pipeline (wgpu.c) ---- */
#define MAXVB 8
#define MAXRT 8
/* a[] = Pipeline-Beschreibung (Reihenfolge siehe wp_pipe_create); vm/fm gehen in den Besitz der Pipeline ueber (fm darf NULL sein). Rueckgabe Pipeline-Nr. (>0) oder 0 + err */
int wp_pipe_create(struct wg_mod* vm, int ve, struct wg_mod* fm, int fe, const double* a, int na, char* err, int errlen);
void wp_pipe_destroy(int id);
void wp_pipe_all_free(void);
int wp_nvfmt(void);
const char* wp_vfmt_name(int id, int* n, int* cls, int* sz);
struct wp_drawcmd {
    int pipe, indexed; unsigned count, ninst, first, firstinst; int basevtx;
    const uint8_t* vb[MAXVB]; size_t vbsize[MAXVB];
    const uint8_t* ib; size_t ibsize; int ifmt32;
    const struct wg_data *vbind, *fbind; int nvbind, nfbind;
    int ncolor; struct wg_tex color[MAXRT]; int has_depth; struct wg_tex depth; int dro, sro;
    float vp[6]; int sc[4]; float blendc[4]; unsigned sref;
    unsigned* occ;   /* nicht 0: zaehlt Samples, die Tiefen-/Schablonentest bestehen (Okklusionsabfrage) */
};
int wp_draw(const struct wp_drawcmd* d, char* err, int errlen);
#endif
