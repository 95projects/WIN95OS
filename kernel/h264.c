/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
/*
 * Win95OS - H.264/AVC-Decoder. Eigene Umsetzung nach ITU-T H.264 (Abschnitt-Nummern in den Kommentaren).
 * Siehe h264.h fuer den Umfang. Teil 1: Hilfsfunktionen, Parametersaetze, Slice-Kopf.
 */
#ifdef H264_HOST
#include <stdlib.h>
#include <string.h>
#include <stdio.h>
#define H_ALLOC(n) calloc(1, (n))
#define H_FREE(p)  free(p)
#else
#include "heap.h"
#include "string.h"
static void* h_calloc(unsigned long n) { void* p = kmalloc(n); if (p) memset(p, 0, n); return p; }
#define H_ALLOC(n) h_calloc(n)
#define H_FREE(p)  kfree(p)
#endif
#include "h264.h"

extern const uint8_t h264_cabac_lps[64][4];
extern const int8_t h264_cabac_init_i[1024][2];
extern const int8_t h264_cabac_init_pb[3][1024][2];
extern const uint8_t h264_cavlc_ct_len[4][68], h264_cavlc_ct_bits[4][68];
extern const uint8_t h264_cavlc_cdc_len[20], h264_cavlc_cdc_bits[20];
extern const uint8_t h264_cavlc_tz_len[15][16], h264_cavlc_tz_bits[15][16];
extern const uint8_t h264_cavlc_cdtz_len[3][4], h264_cavlc_cdtz_bits[3][4];
extern const uint8_t h264_cavlc_run_len[7][16], h264_cavlc_run_bits[7][16];
extern const uint8_t h264_cavlc_cbp_intra[48], h264_cavlc_cbp_inter[48];

#define FR_MAX 18
#define MIN(a, b) ((a) < (b) ? (a) : (b))
#define MAX(a, b) ((a) > (b) ? (a) : (b))

static inline int clip3(int lo, int hi, int v) { return v < lo ? lo : v > hi ? hi : v; }
static inline uint8_t clip1(int v) { return (uint8_t)(v < 0 ? 0 : v > 255 ? 255 : v); }
static inline int iabs(int v) { return v < 0 ? -v : v; }
static inline int median3(int a, int b, int c) { int mx = MAX(a, MAX(b, c)), mn = MIN(a, MIN(b, c)); return a + b + c - mx - mn; }

/* ───────── Bitleser ───────── */
struct br { const uint8_t* b; int n; int pos; };   /* n in Bytes, pos in Bits */
static inline int br_bit(struct br* r) {
    int p = r->pos++;
    if ((p >> 3) >= r->n) return 0;
    return (r->b[p >> 3] >> (7 - (p & 7))) & 1;
}
static uint32_t br_u(struct br* r, int n) { uint32_t v = 0; while (n-- > 0) v = (v << 1) | (uint32_t)br_bit(r); return v; }
static uint32_t br_ue(struct br* r) {
    int z = 0;
    while (!br_bit(r)) { if (++z > 31 || (r->pos >> 3) > r->n + 4) return 0; }
    if (z == 0) return 0;
    return (1u << z) - 1 + br_u(r, z);
}
static int br_se(struct br* r) { uint32_t k = br_ue(r); return (k & 1) ? (int)((k + 1) >> 1) : -(int)(k >> 1); }
static int br_mehr(struct br* r) {   /* more_rbsp_data() */
    int bits = r->n * 8;
    if (r->pos >= bits) return 0;
    int last = r->n - 1;
    while (last >= 0 && r->b[last] == 0) last--;
    if (last < 0) return 0;
    int v = r->b[last], t = 0;
    while (!((v >> t) & 1)) t++;
    int stop_pos = last * 8 + (7 - t);   /* Bitposition des Stop-Bits */
    return r->pos < stop_pos;
}

/* ───────── Parametersaetze ───────── */
struct sps {
    int ok, profile, level, chroma_format;
    int log2_max_fn, poc_type, log2_max_poc_lsb;
    int delta_pic_order_always_zero, offset_non_ref, offset_top_bottom, n_ref_cycle;
    int offset_ref[256];
    int num_ref_frames, mbw, mbh, frame_mbs_only, direct8x8;
    int crop_l, crop_r, crop_t, crop_b;
    int has_reorder, reorder;
    uint32_t nu, ts;
    int unsupported;   /* Grund */
};
struct pps {
    int ok, sps_id, cabac, bottom_poc_present, nref[2], weighted_pred, weighted_bipred;
    int init_qp, cqp[2], deblock_ctl, constrained_intra, redundant_cnt, t8x8;
    int unsupported;
};
enum { U_NONE = 0, U_FIELD, U_SKALIERUNG, U_FORMAT, U_SLICEGRUPPEN, U_SPSLISTE, U_TEMPORAL, U_SLICETYP, U_POC1, U_BITTIEFE, U_GROESSE, U_VERLUSTFREI, U_ANZAHL };
static const char* const u_text[U_ANZAHL] = {
    "", "Zeilensprung-Video (Interlaced) wird nicht unterstuetzt", "Skalierungslisten werden nicht unterstuetzt",
    "Nur 4:2:0 mit 8 Bit wird unterstuetzt", "Mehrere Slice-Gruppen werden nicht unterstuetzt",
    "Parametersatz fehlt", "Zeitliche Direkt-Vorhersage wird nicht unterstuetzt", "SP/SI-Bilder werden nicht unterstuetzt",
    "Bildzaehler-Typ 1 wird nicht unterstuetzt", "Nur 8 Bit werden unterstuetzt", "Bildgroesse ausserhalb des unterstuetzten Bereichs",
    "Verlustfreie Codierung wird nicht unterstuetzt",
};

static void vui_lesen(struct br* r, struct sps* s) {
    if (br_bit(r)) { if (br_u(r, 8) == 255) br_u(r, 32); }        /* aspect ratio */
    if (br_bit(r)) br_bit(r);                                        /* overscan */
    if (br_bit(r)) { br_u(r, 4); if (br_bit(r)) br_u(r, 24); }       /* video signal */
    if (br_bit(r)) { br_ue(r); br_ue(r); }                           /* chroma loc */
    if (br_bit(r)) { s->nu = br_u(r, 32); s->ts = br_u(r, 32); br_bit(r); }   /* timing */
    int nal_hrd = br_bit(r);
    if (nal_hrd) { int n = (int)br_ue(r) + 1; br_u(r, 8); for (int i = 0; i < n && i < 32; i++) { br_ue(r); br_ue(r); br_bit(r); } br_u(r, 20); }
    int vcl_hrd = br_bit(r);
    if (vcl_hrd) { int n = (int)br_ue(r) + 1; br_u(r, 8); for (int i = 0; i < n && i < 32; i++) { br_ue(r); br_ue(r); br_bit(r); } br_u(r, 20); }
    if (nal_hrd || vcl_hrd) br_bit(r);
    br_bit(r);                                                        /* pic_struct_present */
    if (br_bit(r)) {                                                  /* bitstream_restriction */
        br_bit(r); br_ue(r); br_ue(r); br_ue(r); br_ue(r);
        s->reorder = (int)br_ue(r); s->has_reorder = 1;
        br_ue(r);
    }
}

static int sps_lesen(struct br* r, struct sps* s, int* id) {
    memset(s, 0, sizeof *s);
    s->profile = (int)br_u(r, 8); br_u(r, 8); s->level = (int)br_u(r, 8);
    *id = (int)br_ue(r);
    s->chroma_format = 1;
    if (s->profile == 100 || s->profile == 110 || s->profile == 122 || s->profile == 244 || s->profile == 44 || s->profile == 83 ||
        s->profile == 86 || s->profile == 118 || s->profile == 128 || s->profile == 138 || s->profile == 139 || s->profile == 134 || s->profile == 135) {
        s->chroma_format = (int)br_ue(r);
        if (s->chroma_format == 3) br_bit(r);
        int bd_l = (int)br_ue(r), bd_c = (int)br_ue(r);
        int lossless = br_bit(r);
        if (br_bit(r)) { s->unsupported = U_SKALIERUNG; /* Listen werden nicht gelesen */ }
        if (s->chroma_format != 1 || bd_l != 0 || bd_c != 0) s->unsupported = bd_l || bd_c ? U_BITTIEFE : U_FORMAT;
        else if (lossless) s->unsupported = U_VERLUSTFREI;
    }
    s->log2_max_fn = (int)br_ue(r) + 4;
    s->poc_type = (int)br_ue(r);
    if (s->poc_type == 0) s->log2_max_poc_lsb = (int)br_ue(r) + 4;
    else if (s->poc_type == 1) {
        s->delta_pic_order_always_zero = br_bit(r); s->offset_non_ref = br_se(r); s->offset_top_bottom = br_se(r);
        s->n_ref_cycle = (int)br_ue(r); if (s->n_ref_cycle > 255) return 0;
        for (int i = 0; i < s->n_ref_cycle; i++) s->offset_ref[i] = br_se(r);
    }
    s->num_ref_frames = (int)br_ue(r);
    br_bit(r);
    s->mbw = (int)br_ue(r) + 1; s->mbh = (int)br_ue(r) + 1;
    s->frame_mbs_only = br_bit(r);
    if (!s->frame_mbs_only) { br_bit(r); if (!s->unsupported) s->unsupported = U_FIELD; }
    s->direct8x8 = br_bit(r);
    if (br_bit(r)) { s->crop_l = (int)br_ue(r); s->crop_r = (int)br_ue(r); s->crop_t = (int)br_ue(r); s->crop_b = (int)br_ue(r); }
    if (br_bit(r)) vui_lesen(r, s);
    if (s->mbw > 120 || s->mbh > 68 || s->num_ref_frames > 16) { if (!s->unsupported) s->unsupported = U_GROESSE; }
    s->ok = 1;
    return 1;
}

static int pps_lesen(struct br* r, struct pps* p, int* id, const struct sps* sp_tab) {
    (void)sp_tab;
    memset(p, 0, sizeof *p);
    *id = (int)br_ue(r);
    p->sps_id = (int)br_ue(r);
    p->cabac = br_bit(r);
    p->bottom_poc_present = br_bit(r);
    int groups = (int)br_ue(r) + 1;
    if (groups > 1) p->unsupported = U_SLICEGRUPPEN;
    p->nref[0] = (int)br_ue(r) + 1; p->nref[1] = (int)br_ue(r) + 1;
    p->weighted_pred = br_bit(r); p->weighted_bipred = (int)br_u(r, 2);
    p->init_qp = 26 + br_se(r);
    br_se(r);
    p->cqp[0] = br_se(r); p->cqp[1] = p->cqp[0];
    p->deblock_ctl = br_bit(r);
    p->constrained_intra = br_bit(r);
    p->redundant_cnt = br_bit(r);
    p->t8x8 = 0;
    if (br_mehr(r)) {
        p->t8x8 = br_bit(r);
        if (br_bit(r)) p->unsupported = U_SKALIERUNG;
        p->cqp[1] = br_se(r);
    }
    p->ok = 1;
    return 1;
}

/* ───────── Bilder, Decoder-Zustand ───────── */
struct frame {
    uint8_t* buf; uint8_t *y, *u, *v;
    int16_t* mv;     /* ((mb*2+l)*16+blk)*2+c */
    int8_t*  ref;    /* (mb*2+l)*4+b8 */
    int poc, frame_num, fnw, longterm, lt_idx, is_ref, need_out, epoch;
    uint32_t serial;
};
#define MBI_INTRA 1
#define MBI_PCM   2
#define MBI_I16   4
#define MBI_INXN  8
#define MBI_SKIP  16
#define MBI_DIRECT 32
#define MBI_T8    64

struct slice {
    int first_mb, type, pps_id, frame_num, idr, idr_id, poc_lsb, delta_bottom, direct_spatial, nal_ref_idc;
    int nref[2], qp, cabac_init_idc, dbk_idc, dbk_a, dbk_b;
    int mod_n[2], mod_idc[2][34], mod_val[2][34];
    int luma_denom, chroma_denom;
    int8_t wflag[2][32];            /* explizite Gewichte vorhanden (Luma|Chroma<<1) */
    int16_t lw[2][32], lo[2][32], cw[2][32][2], co[2][32][2];
    int mmco_n, mmco_op[34], mmco_a[34], mmco_b[34];
    int no_output_prior, long_term_ref;
    int adaptive;
    int hdr_len_bits, wp_explicit;
};

struct h264_ctx {
    struct sps sps[32]; struct pps pps[256];
    int sps_ok_id;            /* aktiver SPS */
    int lenfeld;              /* Laengenfeld der NALs (0 = Annex-B) */
    int err; const char* errtext;
    /* Ausmasse */
    int mbw, mbh, nmb, w, h, cw, ch, stride_y, stride_c, alloc_ok;
    struct frame fr[FR_MAX]; int nfr;
    struct frame* cur;
    struct sps* sp; struct pps* pp;
    struct slice sl, prev_sl;
    int have_pic, slice_count;
    uint32_t serial;
    /* POC */
    int prev_poc_msb, prev_poc_lsb, prev_fn, prev_fn_offset, prev_ref_has_mmco5, poc_msb;
    int max_fn;
    int fn_gap_pending;
    /* Referenzlisten */
    struct frame* rl[2][34]; int rl_n[2];
    /* Arbeitsfelder fuer das aktuelle Bild (pro Makroblock) */
    uint8_t* mbf; uint16_t* cbp; uint8_t* cpm; int8_t* qpy; int16_t* sno;
    int8_t* dbk;            /* 3 pro MB: idc, a, b */
    uint8_t* nz;            /* 24 pro MB: 16 Luma (raster), 4 Cb, 4 Cr */
    uint8_t* dcb;           /* Bit0 Y-DC, Bit1 Cb-DC, Bit2 Cr-DC */
    int8_t* ipm;            /* 16 pro MB */
    uint8_t* mvd;           /* ((mb*2+l)*16+blk)*2+c */
    uint8_t* d8;            /* direkt-Maske je MB */
    int32_t* refid;         /* (mb*2+l)*4+b8: laufende Nummer des Referenzbildes oder -1 */
    /* Ausgabe */
    int out_pending, epoch, flush, max_lt_idx;
};

static void fehler(struct h264_ctx* c, int art, const char* text) { if (!c->err) { c->err = art; c->errtext = text; } }

static void frame_freigeben(struct frame* f) {
    if (f->buf) H_FREE(f->buf);
    if (f->mv) H_FREE(f->mv);
    if (f->ref) H_FREE(f->ref);
    memset(f, 0, sizeof *f);
}
static void arbeitsfelder_freigeben(struct h264_ctx* c) {
    H_FREE(c->mbf); H_FREE(c->cbp); H_FREE(c->cpm); H_FREE(c->qpy); H_FREE(c->sno); H_FREE(c->dbk); H_FREE(c->nz);
    H_FREE(c->dcb); H_FREE(c->ipm); H_FREE(c->mvd); H_FREE(c->d8); H_FREE(c->refid);
    c->mbf = 0; c->cbp = 0; c->cpm = 0; c->qpy = 0; c->sno = 0; c->dbk = 0; c->nz = 0; c->dcb = 0; c->ipm = 0; c->mvd = 0; c->d8 = 0; c->refid = 0;
}
static int arbeitsfelder_anlegen(struct h264_ctx* c) {
    int n = c->nmb;
    c->mbf = H_ALLOC((size_t)n); c->cbp = H_ALLOC((size_t)n * 2); c->cpm = H_ALLOC((size_t)n); c->qpy = H_ALLOC((size_t)n);
    c->sno = H_ALLOC((size_t)n * 2); c->dbk = H_ALLOC((size_t)n * 3); c->nz = H_ALLOC((size_t)n * 24); c->dcb = H_ALLOC((size_t)n);
    c->ipm = H_ALLOC((size_t)n * 16); c->mvd = H_ALLOC((size_t)n * 64); c->d8 = H_ALLOC((size_t)n); c->refid = H_ALLOC((size_t)n * 32);
    return c->mbf && c->cbp && c->cpm && c->qpy && c->sno && c->dbk && c->nz && c->dcb && c->ipm && c->mvd && c->d8 && c->refid;
}

struct h264_ctx* h264_neu(void) { return (struct h264_ctx*)H_ALLOC(sizeof(struct h264_ctx)); }
void h264_frei(struct h264_ctx* c) {
    if (!c) return;
    for (int i = 0; i < FR_MAX; i++) frame_freigeben(&c->fr[i]);
    arbeitsfelder_freigeben(c);
    H_FREE(c);
}
int h264_breite(const struct h264_ctx* c) { return c->w; }
int h264_hoehe(const struct h264_ctx* c) { return c->h; }
int h264_letzter_fehler(const struct h264_ctx* c) { return c->err; }
const char* h264_fehlertext(const struct h264_ctx* c) { return c->errtext ? c->errtext : ""; }
void h264_zeitbasis(const struct h264_ctx* c, uint32_t* a, uint32_t* b) {
    *a = 0; *b = 0; if (c->sp) { *a = c->sp->nu; *b = c->sp->ts; }
}
void h264_zuruecksetzen(struct h264_ctx* c) {
    for (int i = 0; i < FR_MAX; i++) { c->fr[i].is_ref = 0; c->fr[i].need_out = 0; }
    c->have_pic = 0; c->cur = 0; c->prev_poc_msb = 0; c->prev_poc_lsb = 0; c->prev_fn = 0; c->prev_fn_offset = 0;
}

/* Bildspeicher fuer den aktiven SPS anlegen */
static int speicher_vorbereiten(struct h264_ctx* c, struct sps* s) {
    int mbw = s->mbw, mbh = s->mbh;
    if (c->alloc_ok && c->mbw == mbw && c->mbh == mbh) return 1;
    for (int i = 0; i < FR_MAX; i++) frame_freigeben(&c->fr[i]);
    arbeitsfelder_freigeben(c);
    c->mbw = mbw; c->mbh = mbh; c->nmb = mbw * mbh;
    c->w = mbw * 16; c->h = mbh * 16; c->cw = c->w / 2; c->ch = c->h / 2;
    c->stride_y = c->w; c->stride_c = c->cw;
    c->nfr = MIN(FR_MAX, s->num_ref_frames + 3 + (s->has_reorder ? s->reorder : s->num_ref_frames));
    if (c->nfr < 4) c->nfr = 4;
    size_t ysz = (size_t)c->w * c->h, csz = (size_t)c->cw * c->ch;
    for (int i = 0; i < c->nfr; i++) {
        struct frame* f = &c->fr[i];
        f->buf = H_ALLOC(ysz + 2 * csz);
        f->mv = H_ALLOC((size_t)c->nmb * 64 * 2);
        f->ref = H_ALLOC((size_t)c->nmb * 8);
        if (!f->buf || !f->mv || !f->ref) { fehler(c, H264_F_SPEICHER, "Zu wenig Arbeitsspeicher fuer das Video"); return 0; }
        f->y = f->buf; f->u = f->buf + ysz; f->v = f->buf + ysz + csz;
    }
    if (!arbeitsfelder_anlegen(c)) { fehler(c, H264_F_SPEICHER, "Zu wenig Arbeitsspeicher fuer das Video"); return 0; }
    c->alloc_ok = 1;
    return 1;
}

/* ───────── Slice-Kopf (7.3.3) ───────── */
static int slice_kopf(struct h264_ctx* c, struct br* r, int nal_type, int nal_ref_idc, struct slice* s) {
    memset(s, 0, sizeof *s);
    s->nal_ref_idc = nal_ref_idc; s->idr = (nal_type == 5);
    s->first_mb = (int)br_ue(r);
    int t = (int)br_ue(r); if (t > 9) return 0; t %= 5;
    s->pps_id = (int)br_ue(r); if (s->pps_id > 255) return 0;
    struct pps* p = &c->pps[s->pps_id];
    if (!p->ok) { fehler(c, H264_F_SYNTAX, "Parametersatz fehlt"); return 0; }
    struct sps* sp = &c->sps[p->sps_id & 31];
    if (!sp->ok) { fehler(c, H264_F_SYNTAX, "Parametersatz fehlt"); return 0; }
    if (t >= 3) { fehler(c, H264_F_NICHT_UNTERSTUETZT, u_text[U_SLICETYP]); return 0; }
    s->type = (t == 0) ? 0 : (t == 1) ? 1 : 2;   /* 0 P, 1 B, 2 I */
    s->frame_num = (int)br_u(r, sp->log2_max_fn);
    if (!sp->frame_mbs_only) { if (br_bit(r)) { fehler(c, H264_F_NICHT_UNTERSTUETZT, u_text[U_FIELD]); return 0; } }
    if (s->idr) s->idr_id = (int)br_ue(r);
    if (sp->poc_type == 0) {
        s->poc_lsb = (int)br_u(r, sp->log2_max_poc_lsb);
        if (p->bottom_poc_present) s->delta_bottom = br_se(r);
    } else if (sp->poc_type == 1) { fehler(c, H264_F_NICHT_UNTERSTUETZT, u_text[U_POC1]); return 0; }
    if (p->redundant_cnt) br_ue(r);
    if (s->type == 1) s->direct_spatial = br_bit(r);
    s->nref[0] = p->nref[0]; s->nref[1] = p->nref[1];
    if (s->type != 2) {
        if (br_bit(r)) { s->nref[0] = (int)br_ue(r) + 1; if (s->type == 1) s->nref[1] = (int)br_ue(r) + 1; }
        if (s->nref[0] > 32 || s->nref[1] > 32) return 0;
    }
    if (s->type != 1) s->nref[1] = 0;
    if (s->type == 2) s->nref[0] = 0;
    /* ref_pic_list_modification */
    for (int l = 0; l < (s->type == 1 ? 2 : s->type == 0 ? 1 : 0); l++) {
        if (br_bit(r)) {
            for (;;) {
                int idc = (int)br_ue(r);
                if (idc == 3) break;
                if (idc > 3 || s->mod_n[l] >= 33) return 0;
                s->mod_idc[l][s->mod_n[l]] = idc; s->mod_val[l][s->mod_n[l]] = (int)br_ue(r); s->mod_n[l]++;
            }
        }
    }
    /* pred_weight_table */
    if ((p->weighted_pred && s->type == 0) || (p->weighted_bipred == 1 && s->type == 1)) {
        s->luma_denom = (int)br_ue(r); s->chroma_denom = (int)br_ue(r);
        if (s->luma_denom > 7 || s->chroma_denom > 7) return 0;
        for (int l = 0; l < (s->type == 1 ? 2 : 1); l++) {
            for (int i = 0; i < s->nref[l]; i++) {
                s->lw[l][i] = (int16_t)(1 << s->luma_denom); s->lo[l][i] = 0;
                s->cw[l][i][0] = s->cw[l][i][1] = (int16_t)(1 << s->chroma_denom); s->co[l][i][0] = s->co[l][i][1] = 0;
                if (br_bit(r)) { s->lw[l][i] = (int16_t)br_se(r); s->lo[l][i] = (int16_t)br_se(r); s->wflag[l][i] |= 1; }
                if (br_bit(r)) { for (int k = 0; k < 2; k++) { s->cw[l][i][k] = (int16_t)br_se(r); s->co[l][i][k] = (int16_t)br_se(r); } s->wflag[l][i] |= 2; }
            }
        }
        s->wp_explicit = 1;
    }
    /* dec_ref_pic_marking */
    if (nal_ref_idc) {
        if (s->idr) { s->no_output_prior = br_bit(r); s->long_term_ref = br_bit(r); }
        else {
            s->adaptive = br_bit(r);
            if (s->adaptive) {
                for (;;) {
                    int op = (int)br_ue(r);
                    if (op == 0) break;
                    if (op > 6 || s->mmco_n >= 33) return 0;
                    int a = 0, b = 0;
                    if (op == 1 || op == 3) a = (int)br_ue(r);
                    if (op == 2) a = (int)br_ue(r);
                    if (op == 3 || op == 6) b = (int)br_ue(r);
                    if (op == 4) a = (int)br_ue(r);
                    s->mmco_op[s->mmco_n] = op; s->mmco_a[s->mmco_n] = a; s->mmco_b[s->mmco_n] = b; s->mmco_n++;
                }
            }
        }
    }
    if (p->cabac && s->type != 2) s->cabac_init_idc = (int)br_ue(r);
    if (s->cabac_init_idc > 2) return 0;
    s->qp = p->init_qp + br_se(r);
    if (s->qp < 0 || s->qp > 51) return 0;
    if (p->deblock_ctl) {
        s->dbk_idc = (int)br_ue(r);
        if (s->dbk_idc != 1) { s->dbk_a = br_se(r) * 2; s->dbk_b = br_se(r) * 2; }
        if (s->dbk_idc > 2) return 0;
    }
    s->hdr_len_bits = r->pos;
    return 1;
}

/* ───────── Bildzaehler, Referenzlisten, Markierung (8.2) ───────── */
static void poc_berechnen(struct h264_ctx* c, struct slice* s, int* poc_out) {
    struct sps* sp = c->sp;
    if (sp->poc_type == 0) {
        int pm = c->prev_poc_msb, pl = c->prev_poc_lsb;
        if (s->idr) { pm = 0; pl = 0; }
        int maxl = 1 << sp->log2_max_poc_lsb, lsb = s->poc_lsb, msb;
        if (lsb < pl && (pl - lsb) >= maxl / 2) msb = pm + maxl;
        else if (lsb > pl && (lsb - pl) > maxl / 2) msb = pm - maxl;
        else msb = pm;
        int top = msb + lsb, bot = top + s->delta_bottom;
        *poc_out = MIN(top, bot);
        c->poc_msb = msb;
    } else {   /* Typ 2 */
        int off;
        if (s->idr) off = 0; else off = (c->prev_fn > s->frame_num) ? c->prev_fn_offset + c->max_fn : c->prev_fn_offset;
        *poc_out = s->idr ? 0 : 2 * (off + s->frame_num) - (s->nal_ref_idc ? 0 : 1);
        c->prev_fn_offset = off;
    }
}

static void fnw_setzen(struct h264_ctx* c, int frame_num) {
    for (int i = 0; i < c->nfr; i++) {
        struct frame* f = &c->fr[i];
        if (f->is_ref && !f->longterm) f->fnw = (f->frame_num > frame_num) ? f->frame_num - c->max_fn : f->frame_num;
    }
}

static void liste_sortieren(struct frame** a, int n, int mode) {   /* mode: 0 fnw absteigend, 1 poc absteigend, 2 poc aufsteigend, 3 lt aufsteigend */
    for (int i = 1; i < n; i++) {
        struct frame* x = a[i]; int j = i - 1;
        for (; j >= 0; j--) {
            int k1 = mode == 0 ? a[j]->fnw : mode == 3 ? a[j]->lt_idx : a[j]->poc;
            int k2 = mode == 0 ? x->fnw : mode == 3 ? x->lt_idx : x->poc;
            int vor = (mode == 0 || mode == 1) ? (k1 < k2) : (k1 > k2);
            if (!vor) break;
            a[j + 1] = a[j];
        }
        a[j + 1] = x;
    }
}

static void referenzlisten(struct h264_ctx* c, struct slice* s) {
    struct frame* sh[FR_MAX]; struct frame* lg[FR_MAX]; int ns = 0, nl = 0;
    fnw_setzen(c, s->frame_num);
    for (int i = 0; i < c->nfr; i++) {
        struct frame* f = &c->fr[i];
        if (f == c->cur || !f->is_ref) continue;
        if (f->longterm) lg[nl++] = f; else sh[ns++] = f;
    }
    liste_sortieren(lg, nl, 3);
    c->rl_n[0] = c->rl_n[1] = 0;
    for (int l = 0; l < 2; l++) for (int i = 0; i < 34; i++) c->rl[l][i] = 0;
    if (s->type == 0) {
        liste_sortieren(sh, ns, 0);
        int n = 0; for (int i = 0; i < ns; i++) c->rl[0][n++] = sh[i]; for (int i = 0; i < nl; i++) c->rl[0][n++] = lg[i];
        c->rl_n[0] = n;
    } else if (s->type == 1) {
        struct frame* before[FR_MAX]; struct frame* after[FR_MAX]; int nb = 0, na = 0;
        for (int i = 0; i < ns; i++) { if (sh[i]->poc < c->cur->poc) before[nb++] = sh[i]; else after[na++] = sh[i]; }
        liste_sortieren(before, nb, 1); liste_sortieren(after, na, 2);
        int n = 0;
        for (int i = 0; i < nb; i++) c->rl[0][n++] = before[i];
        for (int i = 0; i < na; i++) c->rl[0][n++] = after[i];
        for (int i = 0; i < nl; i++) c->rl[0][n++] = lg[i];
        c->rl_n[0] = n;
        n = 0;
        for (int i = 0; i < na; i++) c->rl[1][n++] = after[i];
        for (int i = 0; i < nb; i++) c->rl[1][n++] = before[i];
        for (int i = 0; i < nl; i++) c->rl[1][n++] = lg[i];
        c->rl_n[1] = n;
        if (n > 1) {
            int gleich = (c->rl_n[0] == n);
            for (int i = 0; gleich && i < n; i++) if (c->rl[0][i] != c->rl[1][i]) gleich = 0;
            if (gleich) { struct frame* t = c->rl[1][0]; c->rl[1][0] = c->rl[1][1]; c->rl[1][1] = t; }
        }
    }
    /* Umsortierung */
    for (int l = 0; l < (s->type == 1 ? 2 : s->type == 0 ? 1 : 0); l++) {
        int nref = s->nref[l];
        struct frame* tmp[36];
        for (int i = 0; i < 34; i++) tmp[i] = c->rl[l][i];
        for (int i = c->rl_n[l]; i < 34; i++) tmp[i] = 0;
        int pred = s->frame_num, idx = 0;
        for (int m = 0; m < s->mod_n[l]; m++) {
            int idc = s->mod_idc[l][m], val = s->mod_val[l][m];
            struct frame* f = 0;
            int picnum = 0, lt = 0;
            if (idc < 2) {
                int d = val + 1, nw;
                if (idc == 0) { nw = pred - d; if (nw < 0) nw += c->max_fn; }
                else { nw = pred + d; if (nw >= c->max_fn) nw -= c->max_fn; }
                pred = nw;
                picnum = nw > s->frame_num ? nw - c->max_fn : nw;
                for (int i = 0; i < c->nfr; i++) { struct frame* g = &c->fr[i]; if (g != c->cur && g->is_ref && !g->longterm && g->fnw == picnum) f = g; }
            } else {
                lt = 1; picnum = val;
                for (int i = 0; i < c->nfr; i++) { struct frame* g = &c->fr[i]; if (g != c->cur && g->is_ref && g->longterm && g->lt_idx == val) f = g; }
            }
            if (!f || idx >= nref) continue;
            for (int i = nref; i > idx; i--) tmp[i] = tmp[i - 1];
            tmp[idx++] = f;
            int n2 = idx;
            for (int i = idx; i <= nref; i++) {
                struct frame* g = tmp[i];
                int same = g && (lt ? (g->longterm && g->lt_idx == picnum) : (!g->longterm && g->fnw == picnum));
                if (!same) tmp[n2++] = g;
            }
        }
        for (int i = 0; i < 34; i++) c->rl[l][i] = tmp[i];
        c->rl_n[l] = nref;
        /* Luecken fuellen (kaputte/fehlende Referenzen) */
        struct frame* fb = 0;
        for (int i = 0; i < nref && !fb; i++) fb = c->rl[l][i];
        for (int i = 0; i < c->nfr && !fb; i++) if (c->fr[i].is_ref && &c->fr[i] != c->cur) fb = &c->fr[i];
        if (!fb) fb = c->cur;
        for (int i = 0; i < nref; i++) if (!c->rl[l][i]) c->rl[l][i] = fb;
    }
}

static void frei_von_lt(struct h264_ctx* c, int idx, struct frame* ausser) {
    for (int i = 0; i < c->nfr; i++) { struct frame* f = &c->fr[i]; if (f != ausser && f->is_ref && f->longterm && f->lt_idx == idx) f->is_ref = 0; }
}

static void markieren(struct h264_ctx* c, struct slice* s) {
    struct frame* cur = c->cur;
    if (!s->nal_ref_idc) return;
    if (s->idr) {
        for (int i = 0; i < c->nfr; i++) if (&c->fr[i] != cur) c->fr[i].is_ref = 0;
        cur->is_ref = 1;
        if (s->long_term_ref) { cur->longterm = 1; cur->lt_idx = 0; c->max_lt_idx = 0; } else { cur->longterm = 0; c->max_lt_idx = -1; }
        return;
    }
    cur->longterm = 0;
    fnw_setzen(c, s->frame_num);
    if (s->adaptive) {
        for (int m = 0; m < s->mmco_n; m++) {
            int op = s->mmco_op[m], a = s->mmco_a[m], b = s->mmco_b[m];
            if (op == 1) {
                int px = s->frame_num - (a + 1);
                for (int i = 0; i < c->nfr; i++) { struct frame* f = &c->fr[i]; if (f != cur && f->is_ref && !f->longterm && f->fnw == px) f->is_ref = 0; }
            } else if (op == 2) {
                for (int i = 0; i < c->nfr; i++) { struct frame* f = &c->fr[i]; if (f != cur && f->is_ref && f->longterm && f->lt_idx == a) f->is_ref = 0; }
            } else if (op == 3) {
                int px = s->frame_num - (a + 1);
                struct frame* t = 0;
                for (int i = 0; i < c->nfr; i++) { struct frame* f = &c->fr[i]; if (f != cur && f->is_ref && !f->longterm && f->fnw == px) t = f; }
                if (t) { frei_von_lt(c, b, t); t->longterm = 1; t->lt_idx = b; }
            } else if (op == 4) {
                c->max_lt_idx = a - 1;
                for (int i = 0; i < c->nfr; i++) { struct frame* f = &c->fr[i]; if (f != cur && f->is_ref && f->longterm && f->lt_idx > c->max_lt_idx) f->is_ref = 0; }
            } else if (op == 5) {
                for (int i = 0; i < c->nfr; i++) if (&c->fr[i] != cur) c->fr[i].is_ref = 0;
                c->max_lt_idx = -1;
                c->epoch++; cur->epoch = c->epoch;
                cur->poc = 0; c->prev_poc_msb = 0; c->prev_poc_lsb = 0; c->prev_fn = 0; c->prev_fn_offset = 0;
                cur->frame_num = 0;
                c->flush = 1;
            } else if (op == 6) {
                frei_von_lt(c, b, cur);
                cur->longterm = 1; cur->lt_idx = b;
            }
        }
    } else {
        int ns = 0, nl = 0;
        for (int i = 0; i < c->nfr; i++) { struct frame* f = &c->fr[i]; if (f != cur && f->is_ref) { if (f->longterm) nl++; else ns++; } }
        if (ns + nl >= MAX(c->sp->num_ref_frames, 1) && ns > 0) {
            struct frame* k = 0;
            for (int i = 0; i < c->nfr; i++) { struct frame* f = &c->fr[i]; if (f != cur && f->is_ref && !f->longterm && (!k || f->fnw < k->fnw)) k = f; }
            if (k) k->is_ref = 0;
        }
    }
    cur->is_ref = 1;
}

/* ───────── CABAC (9.3) ───────── */
static const uint8_t trans_lps[64] = { 0,0,1,2,2,4,4,5,6,7,8,9,9,11,11,12,13,13,15,15,16,16,18,18,19,19,21,21,22,22,23,24,24,25,26,26,27,27,28,29,29,30,30,30,31,32,32,33,33,33,34,34,35,35,35,36,36,36,37,37,37,38,38,63 };

struct cabac {
    const uint8_t* b; int n; int pos;     /* Bytes / Bitposition */
    uint32_t range, off;
    uint8_t st[1024], mps[1024];
};
static inline int cb_bit(struct cabac* k) {
    int p = k->pos++;
    if ((p >> 3) >= k->n) return 0;
    return (k->b[p >> 3] >> (7 - (p & 7))) & 1;
}
static void cabac_start(struct cabac* k, const uint8_t* b, int n, int bitpos) {
    k->b = b; k->n = n; k->pos = bitpos; k->range = 510; k->off = 0;
    for (int i = 0; i < 9; i++) k->off = (k->off << 1) | (uint32_t)cb_bit(k);
}
static void cabac_ctx_init(struct cabac* k, int slice_type, int idc, int qp) {
    for (int i = 0; i < 1024; i++) {
        int m, n;
        if (slice_type == 2) { m = h264_cabac_init_i[i][0]; n = h264_cabac_init_i[i][1]; }
        else { m = h264_cabac_init_pb[idc][i][0]; n = h264_cabac_init_pb[idc][i][1]; }
        int pre = clip3(1, 126, ((m * clip3(0, 51, qp)) >> 4) + n);
        if (pre <= 63) { k->st[i] = (uint8_t)(63 - pre); k->mps[i] = 0; }
        else { k->st[i] = (uint8_t)(pre - 64); k->mps[i] = 1; }
    }
}
static inline int cabac_dec(struct cabac* k, int ctx) {
    int s = k->st[ctx], bin;
    uint32_t lps = h264_cabac_lps[s][(k->range >> 6) & 3];
    k->range -= lps;
    if (k->off >= k->range) {
        bin = !k->mps[ctx]; k->off -= k->range; k->range = lps;
        if (s == 0) k->mps[ctx] = (uint8_t)!k->mps[ctx];
        k->st[ctx] = trans_lps[s];
    } else {
        bin = k->mps[ctx];
        if (s < 62) k->st[ctx] = (uint8_t)(s + 1);
    }
    while (k->range < 256) { k->range <<= 1; k->off = (k->off << 1) | (uint32_t)cb_bit(k); }
    return bin;
}
static inline int cabac_byp(struct cabac* k) {
    k->off = (k->off << 1) | (uint32_t)cb_bit(k);
    if (k->off >= k->range) { k->off -= k->range; return 1; }
    return 0;
}
static int cabac_term(struct cabac* k) {
    k->range -= 2;
    if (k->off >= k->range) return 1;
    while (k->range < 256) { k->range <<= 1; k->off = (k->off << 1) | (uint32_t)cb_bit(k); }
    return 0;
}

/* ───────── Scans, Tabellen ───────── */
static const uint8_t zz4[16] = { 0, 1, 4, 8, 5, 2, 3, 6, 9, 12, 13, 10, 7, 11, 14, 15 };
static const uint8_t zz8[64] = {
    0, 1, 8, 16, 9, 2, 3, 10, 17, 24, 32, 25, 18, 11, 4, 5, 12, 19, 26, 33, 40, 48, 41, 34, 27, 20, 13, 6, 7, 14, 21, 28,
    35, 42, 49, 56, 57, 50, 43, 36, 29, 22, 15, 23, 30, 37, 44, 51, 58, 59, 52, 45, 38, 31, 39, 46, 53, 60, 61, 54, 47, 55, 62, 63 };
static const uint8_t sig8[63] = { 0, 1, 2, 3, 4, 5, 5, 4, 4, 3, 3, 4, 4, 4, 5, 5, 4, 4, 4, 4, 3, 3, 6, 7, 7, 7, 8, 9, 10, 9, 8, 7, 7, 6, 11, 12, 13, 11, 6, 7, 8, 9, 14, 10, 9, 8, 6, 11, 12, 13, 11, 6, 9, 14, 10, 9, 11, 12, 13, 11, 14, 10, 12 };
static const uint8_t last8[63] = { 0, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 2, 2, 2, 2, 2, 2, 2, 2, 2, 2, 2, 2, 2, 2, 2, 2, 3, 3, 3, 3, 3, 3, 3, 3, 4, 4, 4, 4, 4, 4, 4, 4, 5, 5, 5, 5, 6, 6, 6, 6, 7, 7, 7, 7, 8, 8, 8 };
/* Entschluesselungsreihenfolge der 4x4-Bloecke (Index -> Rasterposition x,y in 4x4-Einheiten) */
static const uint8_t blkx[16] = { 0, 1, 0, 1, 2, 3, 2, 3, 0, 1, 0, 1, 2, 3, 2, 3 };
static const uint8_t blky[16] = { 0, 0, 1, 1, 0, 0, 1, 1, 2, 2, 3, 3, 2, 2, 3, 3 };
static const uint8_t blk_dec[16] = { 0, 1, 4, 5, 2, 3, 6, 7, 8, 9, 12, 13, 10, 11, 14, 15 };   /* Raster (y*4+x) -> Dekodierindex */
static const uint8_t sigofs[6] = { 0, 15, 29, 44, 47, 0 };
static const uint8_t absofs[6] = { 0, 10, 20, 30, 39, 0 };
static const uint8_t qpc_tab[22] = { 29, 30, 31, 32, 32, 33, 34, 34, 35, 35, 36, 36, 37, 37, 37, 38, 38, 38, 39, 39, 39, 39 };
static inline int qp_chroma(int qpy, int off) { int q = clip3(0, 51, qpy + off); return q < 30 ? q : qpc_tab[q - 30]; }
static const uint8_t norm4[6][3] = { {10,16,13}, {11,18,14}, {13,20,16}, {14,23,18}, {16,25,20}, {18,29,23} };
static const uint8_t norm8[6][6] = { {20,18,32,19,25,24}, {22,19,35,21,28,26}, {26,23,42,24,33,31}, {28,25,45,26,35,33}, {32,28,51,30,40,38}, {36,32,58,34,46,43} };

/* ───────── Makroblock-Zustand ───────── */
struct mbs {
    struct h264_ctx* c;
    struct cabac k;
    struct slice* s;
    int mbx, mby, mb;
    int mbA, mbB, mbC, mbD;          /* Nachbar-Makroblockindex oder -1 (nicht verfuegbar / anderer Slice) */
    int qp, qp_delta_prev;           /* QP_Y und "vorheriger MB hatte mb_qp_delta != 0" */
    int mbtype_flags, cbp, i16mode, cpmode, t8;
    struct br brs; struct br* cv;    /* CAVLC-Bitleser (cv != 0: CAVLC statt CABAC) */
    int skip_in, ref0, bad;          /* CAVLC: Skip von aussen, P_8x8ref0, Syntaxfehler */
    uint8_t t8nz[4];                 /* 8x8-Transformation: Block hat Koeffizienten */
    int skip_run_end;
    int16_t coef[256];               /* Luma-Koeffizienten (roh, Rasterposition im Block) */
    int16_t ccoef[2][64];            /* Chroma: 4 Bloecke je 16 (Index 0 = DC, vom DC-Schritt gesetzt) */
    int16_t dcy[16], dcc[2][4];
    int nzmask;                      /* Bit n: Luma-Block n (Dekodierindex) hat Koeffizienten (im 8x8-Fall alle 4) */
    uint16_t cur_done;               /* Raster-4x4-Bloecke, deren Bewegung schon festliegt */
    int sub_type[4];
    int p_part[16][4]; int n_part;   /* Teilbloecke x4,y4,w4,h4 */
    int ref_[2][4];                  /* Referenzindex je 8x8 und Liste */
    int mvp_ok;
};

#define NZ(h, mb, i) ((h)->c->nz[(size_t)(mb) * 24 + (i)])

/* Nachbar-Makroblocks bestimmen (Verfuegbarkeit = gleicher Slice, 6.4.x) */
static void mb_nachbarn(struct mbs* h) {
    struct h264_ctx* c = h->c; int w = c->mbw, mb = h->mb, sn = h->c->slice_count;
    h->mbA = (h->mbx > 0 && c->sno[mb - 1] == sn) ? mb - 1 : -1;
    h->mbB = (h->mby > 0 && c->sno[mb - w] == sn) ? mb - w : -1;
    h->mbC = (h->mby > 0 && h->mbx < w - 1 && c->sno[mb - w + 1] == sn) ? mb - w + 1 : -1;
    h->mbD = (h->mby > 0 && h->mbx > 0 && c->sno[mb - w - 1] == sn) ? mb - w - 1 : -1;
}

/* ─── Residuum (CABAC, 7.3.5.3.3 / 9.3.2.x) ─── */
/* cat: 0 I16-DC, 1 I16-AC, 2 Luma 4x4, 3 Chroma-DC, 4 Chroma-AC, 5 Luma 8x8.
 * cbf_inc >= 0: coded_block_flag mit diesem ctxIdxInc lesen, sonst als gesetzt annehmen.
 * out[scan[i]] = Pegel; Rueckgabe: Anzahl von Null verschiedener Pegel (0 = Block leer). */
static int cabac_residuum(struct mbs* h, int cat, int cbf_inc, int16_t* out, const uint8_t* scan, int maxn) {
    struct cabac* k = &h->k;
    if (cbf_inc >= 0) {
        if (!cabac_dec(k, 85 + cat * 4 + cbf_inc)) return 0;
    }
    int sigbase = cat == 5 ? 402 : 105 + sigofs[cat], lastbase = cat == 5 ? 417 : 166 + sigofs[cat];
    int absbase = cat == 5 ? 426 : 227 + absofs[cat];
    int pos[64]; int cnt = 0;
    int i;
    for (i = 0; i < maxn - 1; i++) {
        int si, li;
        if (cat == 5) { si = sig8[i]; li = last8[i]; }
        else if (cat == 3) { si = li = MIN(i, 2); }
        else { si = li = i; }
        if (cabac_dec(k, sigbase + si)) {
            pos[cnt++] = i;
            if (cabac_dec(k, lastbase + li)) break;
        }
    }
    if (i == maxn - 1) pos[cnt++] = maxn - 1;   /* letzter Koeffizient ist implizit signifikant */
    int gt1 = 0, eq1 = 0;
    for (int j = cnt - 1; j >= 0; j--) {
        int ctx = absbase + (gt1 ? 0 : MIN(4, 1 + eq1));
        int abs;
        if (!cabac_dec(k, ctx)) { abs = 1; eq1++; }
        else {
            int ctx2 = absbase + 5 + MIN(4 - (cat == 3 ? 1 : 0), gt1);
            int m = 1;
            while (m < 14 && cabac_dec(k, ctx2)) m++;
            if (m >= 14) {
                int kk = 0;
                while (cabac_byp(k)) { m += 1 << kk; kk++; if (kk > 24) break; }
                while (kk--) m += cabac_byp(k) << kk;
            }
            abs = m + 1; gt1++;
        }
        int v = cabac_byp(k) ? -abs : abs;
        out[scan[pos[j]]] = (int16_t)v;
    }
    return cnt;
}


/* ─── Residuum (CAVLC, 9.2) ─── */
static uint8_t lut_ct0[65536], lut_ct1[16384], lut_ct2[1024], lut_ct3[64], lut_cdc[256], lut_tz[15][512], lut_cdtz[3][8], lut_run[7][2048];
static int lut_ok;
static void lut_fuellen(uint8_t* lut, int maxlen, const uint8_t* len, const uint8_t* bits, int n) {
    for (int i = 0; i < n; i++) {
        int l = len[i];
        if (!l) continue;
        int lo = (int)bits[i] << (maxlen - l), cnt = 1 << (maxlen - l);
        for (int j = 0; j < cnt; j++) lut[lo + j] = (uint8_t)(i + 1);
    }
}
static void lut_init(void) {
    if (lut_ok) return;
    lut_fuellen(lut_ct0, 16, h264_cavlc_ct_len[0], h264_cavlc_ct_bits[0], 68);
    lut_fuellen(lut_ct1, 14, h264_cavlc_ct_len[1], h264_cavlc_ct_bits[1], 68);
    lut_fuellen(lut_ct2, 10, h264_cavlc_ct_len[2], h264_cavlc_ct_bits[2], 68);
    lut_fuellen(lut_ct3, 6, h264_cavlc_ct_len[3], h264_cavlc_ct_bits[3], 68);
    lut_fuellen(lut_cdc, 8, h264_cavlc_cdc_len, h264_cavlc_cdc_bits, 20);
    for (int i = 0; i < 15; i++) lut_fuellen(lut_tz[i], 9, h264_cavlc_tz_len[i], h264_cavlc_tz_bits[i], 16);
    for (int i = 0; i < 3; i++) lut_fuellen(lut_cdtz[i], 3, h264_cavlc_cdtz_len[i], h264_cavlc_cdtz_bits[i], 4);
    for (int i = 0; i < 7; i++) lut_fuellen(lut_run[i], 11, h264_cavlc_run_len[i], h264_cavlc_run_bits[i], 16);
    lut_ok = 1;
}
static inline uint32_t br_peek(struct br* r, int n) {   /* n <= 16 */
    int byte = r->pos >> 3; uint32_t v = 0;
    for (int i = 0; i < 4; i++) v = (v << 8) | ((byte + i < r->n) ? r->b[byte + i] : 0u);
    v <<= (r->pos & 7);
    return v >> (32 - n);
}
static inline int vlc_lesen(struct br* r, const uint8_t* lut, int maxlen, const uint8_t* len) {
    int e = lut[br_peek(r, maxlen)];
    if (!e) return -1;
    r->pos += len[e - 1];
    return e - 1;
}
/* Ein Residuumblock. nC = -1: Chroma-DC. Rueckgabe: Anzahl Koeffizienten, -1 bei Fehler. */
static int cavlc_block(struct mbs* h, int nC, int16_t* out, const uint8_t* scan, int maxn) {
    struct br* r = h->cv; int idx;
    lut_init();
    if (nC < 0) idx = vlc_lesen(r, lut_cdc, 8, h264_cavlc_cdc_len);
    else if (nC < 2) idx = vlc_lesen(r, lut_ct0, 16, h264_cavlc_ct_len[0]);
    else if (nC < 4) idx = vlc_lesen(r, lut_ct1, 14, h264_cavlc_ct_len[1]);
    else if (nC < 8) idx = vlc_lesen(r, lut_ct2, 10, h264_cavlc_ct_len[2]);
    else idx = vlc_lesen(r, lut_ct3, 6, h264_cavlc_ct_len[3]);
    if (idx < 0) return -1;
    int tc = idx >> 2, t1 = idx & 3;
    if (tc == 0) return 0;
    if (tc > maxn) return -1;
    int lev[16], sl = (tc > 10 && t1 < 3) ? 1 : 0;
    for (int i = 0; i < tc; i++) {
        if (i < t1) { lev[i] = br_bit(r) ? -1 : 1; continue; }
        int pre = 0;
        while (!br_bit(r)) { if (++pre > 25) return -1; }
        int code = MIN(15, pre) * (1 << sl);
        int ssz = (pre == 14 && sl == 0) ? 4 : (pre >= 15 ? pre - 3 : sl);
        if (ssz > 0) code += (int)br_u(r, ssz);
        if (pre >= 15 && sl == 0) code += 15;
        if (pre >= 16) code += (1 << (pre - 3)) - 4096;
        if (i == t1 && t1 < 3) code += 2;
        int v = (code & 1) ? (-code - 1) >> 1 : (code + 2) >> 1;
        lev[i] = v;
        if (sl == 0) sl = 1;
        if (iabs(v) > (3 << (sl - 1)) && sl < 6) sl++;
    }
    int zl = 0;
    if (tc < maxn) {
        int z = nC < 0 ? vlc_lesen(r, lut_cdtz[tc - 1], 3, h264_cavlc_cdtz_len[tc - 1])
                       : vlc_lesen(r, lut_tz[tc - 1], 9, h264_cavlc_tz_len[tc - 1]);
        if (z < 0) return -1;
        zl = z;
    }
    if (tc + zl > maxn) return -1;
    int run[16];
    for (int i = 0; i < tc - 1; i++) {
        if (zl > 0) {
            int t = MIN(zl, 7) - 1;
            int rb = vlc_lesen(r, lut_run[t], 11, h264_cavlc_run_len[t]);
            if (rb < 0 || rb > zl) return -1;
            run[i] = rb; zl -= rb;
        } else run[i] = 0;
    }
    run[tc - 1] = zl;
    int pos = -1;
    for (int i = tc - 1; i >= 0; i--) { pos += run[i] + 1; out[scan[pos]] = (int16_t)lev[i]; }
    return tc;
}
static int cavlc_nc(struct mbs* h, int comp, int bx, int by) {
    int w = comp ? 2 : 4, o = comp ? 16 + (comp - 1) * 4 : 0, a = -1, b = -1;
    if (bx > 0) a = NZ(h, h->mb, o + by * w + bx - 1); else if (h->mbA >= 0) a = NZ(h, h->mbA, o + by * w + w - 1);
    if (by > 0) b = NZ(h, h->mb, o + (by - 1) * w + bx); else if (h->mbB >= 0) b = NZ(h, h->mbB, o + (w - 1) * w + bx);
    if (a >= 0 && b >= 0) return (a + b + 1) >> 1;
    if (a >= 0) return a;
    if (b >= 0) return b;
    return 0;
}

/* ───────── Transformation (8.5) ───────── */
static inline int cls4(int i) { int x = i & 3, y = i >> 2; return (!(x & 1) && !(y & 1)) ? 0 : ((x & 1) && (y & 1)) ? 1 : 2; }
static inline int cls8(int i) {
    int x = i & 7, y = i >> 3;
    if (!(x & 3) && !(y & 3)) return 0;
    if ((x & 1) && (y & 1)) return 1;
    if ((x & 3) == 2 && (y & 3) == 2) return 2;
    if ((!(x & 3) && (y & 1)) || ((x & 1) && !(y & 3))) return 3;
    if ((!(x & 3) && (y & 3) == 2) || ((x & 3) == 2 && !(y & 3))) return 4;
    return 5;
}

/* c: rohe Pegel (Rasterreihenfolge), dc_fertig: c[0] ist schon skaliert */
static void idct4_add(uint8_t* dst, int stride, const int16_t* c, int qp, int dc_fertig) {
    int d[16], q6 = qp / 6, q = qp % 6;
    for (int i = 0; i < 16; i++) d[i] = c[i] ? ((i == 0 && dc_fertig) ? c[0] : (c[i] * norm4[q][cls4(i)]) * (1 << q6)) : 0;
    for (int i = 0; i < 4; i++) {   /* Zeilen */
        int *r = d + i * 4;
        int e0 = r[0] + r[2], e1 = r[0] - r[2], e2 = (r[1] >> 1) - r[3], e3 = r[1] + (r[3] >> 1);
        r[0] = e0 + e3; r[1] = e1 + e2; r[2] = e1 - e2; r[3] = e0 - e3;
    }
    for (int i = 0; i < 4; i++) {   /* Spalten */
        int e0 = d[i] + d[8 + i], e1 = d[i] - d[8 + i], e2 = (d[4 + i] >> 1) - d[12 + i], e3 = d[4 + i] + (d[12 + i] >> 1);
        int f0 = e0 + e3, f1 = e1 + e2, f2 = e1 - e2, f3 = e0 - e3;
        dst[i] = clip1(dst[i] + ((f0 + 32) >> 6));
        dst[stride + i] = clip1(dst[stride + i] + ((f1 + 32) >> 6));
        dst[2 * stride + i] = clip1(dst[2 * stride + i] + ((f2 + 32) >> 6));
        dst[3 * stride + i] = clip1(dst[3 * stride + i] + ((f3 + 32) >> 6));
    }
}

static void idct8_add(uint8_t* dst, int stride, const int16_t* c, int qp) {
    int d[64], q6 = qp / 6, q = qp % 6;
    for (int i = 0; i < 64; i++) {
        if (!c[i]) { d[i] = 0; continue; }
        int ls = 16 * norm8[q][cls8(i)];
        d[i] = qp >= 36 ? (c[i] * ls) * (1 << (q6 - 6)) : (c[i] * ls + (1 << (5 - q6))) >> (6 - q6);
    }
    for (int pass = 0; pass < 2; pass++) {
        for (int i = 0; i < 8; i++) {
            int* p; int st;
            if (pass == 0) { p = d + i * 8; st = 1; } else { p = d + i; st = 8; }
            int d0 = p[0], d1 = p[st], d2 = p[2 * st], d3 = p[3 * st], d4 = p[4 * st], d5 = p[5 * st], d6 = p[6 * st], d7 = p[7 * st];
            int a0 = d0 + d4, a4 = d0 - d4, a2 = (d2 >> 1) - d6, a6 = d2 + (d6 >> 1);
            int b0 = a0 + a6, b2 = a4 + a2, b4 = a4 - a2, b6 = a0 - a6;
            int a1 = -d3 + d5 - d7 - (d7 >> 1), a3 = d1 + d7 - d3 - (d3 >> 1), a5 = -d1 + d7 + d5 + (d5 >> 1), a7 = d3 + d5 + d1 + (d1 >> 1);
            int b1 = a1 + (a7 >> 2), b7 = a7 - (a1 >> 2), b3 = a3 + (a5 >> 2), b5 = (a3 >> 2) - a5;
            p[0] = b0 + b7; p[st] = b2 + b5; p[2 * st] = b4 + b3; p[3 * st] = b6 + b1;
            p[4 * st] = b6 - b1; p[5 * st] = b4 - b3; p[6 * st] = b2 - b5; p[7 * st] = b0 - b7;
        }
    }
    for (int y = 0; y < 8; y++) for (int x = 0; x < 8; x++) dst[y * stride + x] = clip1(dst[y * stride + x] + ((d[y * 8 + x] + 32) >> 6));
}

/* Intra16x16-DC: Hadamard + Skalierung (8.5.10) */
static void i16_dc(const int16_t* c, int qp, int16_t* out) {
    int f[16], t[16];
    for (int i = 0; i < 4; i++) {
        int a = c[i * 4], b = c[i * 4 + 1], cc = c[i * 4 + 2], d = c[i * 4 + 3];
        t[i * 4] = a + b + cc + d; t[i * 4 + 1] = a + b - cc - d; t[i * 4 + 2] = a - b - cc + d; t[i * 4 + 3] = a - b + cc - d;
    }
    for (int j = 0; j < 4; j++) {
        int a = t[j], b = t[4 + j], cc = t[8 + j], d = t[12 + j];
        f[j] = a + b + cc + d; f[4 + j] = a + b - cc - d; f[8 + j] = a - b - cc + d; f[12 + j] = a - b + cc - d;
    }
    int ls = 16 * norm4[qp % 6][0], q6 = qp / 6;
    for (int i = 0; i < 16; i++) out[i] = (int16_t)(qp >= 36 ? (f[i] * ls) * (1 << (q6 - 6)) : (f[i] * ls + (1 << (5 - q6))) >> (6 - q6));
}
static void c_dc(const int16_t* c, int qp, int16_t* out) {
    int a = c[0], b = c[1], cc = c[2], d = c[3];
    int f[4] = { a + b + cc + d, a - b + cc - d, a + b - cc - d, a - b - cc + d };
    int ls = 16 * norm4[qp % 6][0], q6 = qp / 6;
    for (int i = 0; i < 4; i++) out[i] = (int16_t)(((f[i] * ls) * (1 << q6)) >> 5);
}

/* ───────── Intra-Vorhersage (8.3) ───────── */
/* Allgemeine NxN-Richtungsvorhersage (N=4 oder 8). t[-1..2N-1] (t[-1]=Ecke), l[-1..N-1] (l[-1]=Ecke). */
static void intra_nxn(uint8_t* dst, int stride, int N, int mode, const uint8_t* t, const uint8_t* l, int has_t, int has_l) {
    int x, y;
    switch (mode) {
    case 0: for (y = 0; y < N; y++) for (x = 0; x < N; x++) dst[y * stride + x] = t[x]; break;
    case 1: for (y = 0; y < N; y++) for (x = 0; x < N; x++) dst[y * stride + x] = l[y]; break;
    case 2: {
        int s = 0, v;
        if (has_t && has_l) { for (x = 0; x < N; x++) s += t[x] + l[x]; v = (s + N) / (2 * N); }
        else if (has_t) { for (x = 0; x < N; x++) s += t[x]; v = (s + N / 2) / N; }
        else if (has_l) { for (x = 0; x < N; x++) s += l[x]; v = (s + N / 2) / N; }
        else v = 128;
        for (y = 0; y < N; y++) for (x = 0; x < N; x++) dst[y * stride + x] = (uint8_t)v;
        break; }
    case 3:
        for (y = 0; y < N; y++) for (x = 0; x < N; x++)
            dst[y * stride + x] = (x == N - 1 && y == N - 1) ? (uint8_t)((t[2 * N - 2] + 3 * t[2 * N - 1] + 2) >> 2)
                                                             : (uint8_t)((t[x + y] + 2 * t[x + y + 1] + t[x + y + 2] + 2) >> 2);
        break;
    case 4:
        for (y = 0; y < N; y++) for (x = 0; x < N; x++) {
            int v;
            if (x > y) v = (t[x - y - 2] + 2 * t[x - y - 1] + t[x - y] + 2) >> 2;
            else if (x < y) v = (l[y - x - 2] + 2 * l[y - x - 1] + l[y - x] + 2) >> 2;
            else v = (t[0] + 2 * t[-1] + l[0] + 2) >> 2;
            dst[y * stride + x] = (uint8_t)v;
        }
        break;
    case 5:
        for (y = 0; y < N; y++) for (x = 0; x < N; x++) {
            int z = 2 * x - y, v;
            if (z >= 0 && !(z & 1)) v = (t[x - (y >> 1) - 1] + t[x - (y >> 1)] + 1) >> 1;
            else if (z >= 0) v = (t[x - (y >> 1) - 2] + 2 * t[x - (y >> 1) - 1] + t[x - (y >> 1)] + 2) >> 2;
            else if (z == -1) v = (l[0] + 2 * l[-1] + t[0] + 2) >> 2;
            else v = (l[y - 2 * x - 1] + 2 * l[y - 2 * x - 2] + l[y - 2 * x - 3] + 2) >> 2;
            dst[y * stride + x] = (uint8_t)v;
        }
        break;
    case 6:
        for (y = 0; y < N; y++) for (x = 0; x < N; x++) {
            int z = 2 * y - x, v;
            if (z >= 0 && !(z & 1)) v = (l[y - (x >> 1) - 1] + l[y - (x >> 1)] + 1) >> 1;
            else if (z >= 0) v = (l[y - (x >> 1) - 2] + 2 * l[y - (x >> 1) - 1] + l[y - (x >> 1)] + 2) >> 2;
            else if (z == -1) v = (l[0] + 2 * l[-1] + t[0] + 2) >> 2;
            else v = (t[x - 2 * y - 1] + 2 * t[x - 2 * y - 2] + t[x - 2 * y - 3] + 2) >> 2;
            dst[y * stride + x] = (uint8_t)v;
        }
        break;
    case 7:
        for (y = 0; y < N; y++) for (x = 0; x < N; x++) {
            int i = x + (y >> 1), v;
            if (!(y & 1)) v = (t[i] + t[i + 1] + 1) >> 1; else v = (t[i] + 2 * t[i + 1] + t[i + 2] + 2) >> 2;
            dst[y * stride + x] = (uint8_t)v;
        }
        break;
    default:
        for (y = 0; y < N; y++) for (x = 0; x < N; x++) {
            int z = x + 2 * y, i = y + (x >> 1), v;
            if (z > 2 * N - 3) v = l[N - 1];
            else if (z == 2 * N - 3) v = (l[N - 2] + 3 * l[N - 1] + 2) >> 2;
            else if (!(z & 1)) v = (l[i] + l[i + 1] + 1) >> 1;
            else v = (l[i] + 2 * l[i + 1] + l[i + 2] + 2) >> 2;
            dst[y * stride + x] = (uint8_t)v;
        }
        break;
    }
}

/* Hilfsfunktion: Rand-Pixel holen. Ecke/oben/links/rechts oben je nach Verfuegbarkeit. */
static void intra_nxn_block(uint8_t* dst, int stride, int N, int mode, int a_l, int a_t, int a_tl, int a_tr) {
    uint8_t tb[1 + 16 + 2], lb[1 + 8 + 1];
    uint8_t* t = tb + 1; uint8_t* l = lb + 1;
    if (a_tl) t[-1] = l[-1] = dst[-stride - 1]; else t[-1] = l[-1] = 128;
    if (a_t) {
        for (int x = 0; x < N; x++) t[x] = dst[-stride + x];
        if (a_tr) for (int x = N; x < 2 * N; x++) t[x] = dst[-stride + x];
        else for (int x = N; x < 2 * N; x++) t[x] = t[N - 1];
    } else for (int x = 0; x < 2 * N; x++) t[x] = 128;
    if (a_l) for (int y = 0; y < N; y++) l[y] = dst[y * stride - 1]; else for (int y = 0; y < N; y++) l[y] = 128;
    if (N == 8) {   /* Referenzfilter 8.3.2.2.1 */
        uint8_t ft[17], fl[9]; uint8_t* T = ft + 1; uint8_t* L = fl + 1;
        if (a_t) {
            T[0] = a_tl ? (uint8_t)((t[-1] + 2 * t[0] + t[1] + 2) >> 2) : (uint8_t)((3 * t[0] + t[1] + 2) >> 2);
            for (int x = 1; x < 15; x++) T[x] = (uint8_t)((t[x - 1] + 2 * t[x] + t[x + 1] + 2) >> 2);
            T[15] = (uint8_t)((t[14] + 3 * t[15] + 2) >> 2);
        }
        if (a_tl) {
            if (a_t && a_l) T[-1] = (uint8_t)((t[0] + 2 * t[-1] + l[0] + 2) >> 2);
            else if (a_t) T[-1] = (uint8_t)((3 * t[-1] + t[0] + 2) >> 2);
            else if (a_l) T[-1] = (uint8_t)((3 * t[-1] + l[0] + 2) >> 2);
            else T[-1] = t[-1];
        } else T[-1] = 128;
        if (a_l) {
            L[0] = a_tl ? (uint8_t)((t[-1] + 2 * l[0] + l[1] + 2) >> 2) : (uint8_t)((3 * l[0] + l[1] + 2) >> 2);
            for (int y = 1; y < 7; y++) L[y] = (uint8_t)((l[y - 1] + 2 * l[y] + l[y + 1] + 2) >> 2);
            L[7] = (uint8_t)((l[6] + 3 * l[7] + 2) >> 2);
        }
        L[-1] = T[-1];
        if (a_t) for (int x = 0; x < 16; x++) t[x] = T[x];
        t[-1] = T[-1];
        if (a_l) for (int y = 0; y < 8; y++) l[y] = L[y];
        l[-1] = T[-1];
    }
    intra_nxn(dst, stride, N, mode, t, l, a_t, a_l);
}

static void intra16(uint8_t* dst, int stride, int mode, int a_l, int a_t, int a_tl) {
    int x, y;
    if (mode == 0) { for (y = 0; y < 16; y++) for (x = 0; x < 16; x++) dst[y * stride + x] = dst[-stride + x]; }
    else if (mode == 1) { for (y = 0; y < 16; y++) for (x = 0; x < 16; x++) dst[y * stride + x] = dst[y * stride - 1]; }
    else if (mode == 2) {
        int s = 0, v;
        if (a_t && a_l) { for (x = 0; x < 16; x++) s += dst[-stride + x] + dst[x * stride - 1]; v = (s + 16) >> 5; }
        else if (a_t) { for (x = 0; x < 16; x++) s += dst[-stride + x]; v = (s + 8) >> 4; }
        else if (a_l) { for (x = 0; x < 16; x++) s += dst[x * stride - 1]; v = (s + 8) >> 4; }
        else v = 128;
        for (y = 0; y < 16; y++) for (x = 0; x < 16; x++) dst[y * stride + x] = (uint8_t)v;
    } else {
        int H = 0, V = 0;
        for (x = 0; x < 8; x++) {
            int pa = dst[-stride + 8 + x], pb = (6 - x >= 0) ? dst[-stride + 6 - x] : (a_tl ? dst[-stride - 1] : 128);
            H += (x + 1) * (pa - pb);
            int qa = dst[(8 + x) * stride - 1], qb = (6 - x >= 0) ? dst[(6 - x) * stride - 1] : (a_tl ? dst[-stride - 1] : 128);
            V += (x + 1) * (qa - qb);
        }
        int a = 16 * (dst[15 * stride - 1] + dst[-stride + 15]), b = (5 * H + 32) >> 6, c = (5 * V + 32) >> 6;
        for (y = 0; y < 16; y++) for (x = 0; x < 16; x++) dst[y * stride + x] = clip1((a + b * (x - 7) + c * (y - 7) + 16) >> 5);
    }
}

static void intra_chroma(uint8_t* dst, int stride, int mode, int a_l, int a_t, int a_tl) {
    int x, y;
    if (mode == 0) {
        for (int by = 0; by < 2; by++) for (int bx = 0; bx < 2; bx++) {
            int xo = bx * 4, yo = by * 4, st = 0, sl = 0, v;
            if (a_t) for (x = 0; x < 4; x++) st += dst[-stride + xo + x];
            if (a_l) for (y = 0; y < 4; y++) sl += dst[(yo + y) * stride - 1];
            if ((bx == 0 && by == 0) || (bx == 1 && by == 1)) {
                if (a_t && a_l) v = (st + sl + 4) >> 3; else if (a_l) v = (sl + 2) >> 2; else if (a_t) v = (st + 2) >> 2; else v = 128;
            } else if (bx == 1 && by == 0) {
                if (a_t) v = (st + 2) >> 2; else if (a_l) v = (sl + 2) >> 2; else v = 128;
            } else {
                if (a_l) v = (sl + 2) >> 2; else if (a_t) v = (st + 2) >> 2; else v = 128;
            }
            for (y = 0; y < 4; y++) for (x = 0; x < 4; x++) dst[(yo + y) * stride + xo + x] = (uint8_t)v;
        }
    } else if (mode == 1) { for (y = 0; y < 8; y++) for (x = 0; x < 8; x++) dst[y * stride + x] = dst[y * stride - 1]; }
    else if (mode == 2) { for (y = 0; y < 8; y++) for (x = 0; x < 8; x++) dst[y * stride + x] = dst[-stride + x]; }
    else {
        int H = 0, V = 0;
        for (x = 0; x < 4; x++) {
            int pa = dst[-stride + 4 + x], pb = (2 - x >= 0) ? dst[-stride + 2 - x] : (a_tl ? dst[-stride - 1] : 128);
            H += (x + 1) * (pa - pb);
            int qa = dst[(4 + x) * stride - 1], qb = (2 - x >= 0) ? dst[(2 - x) * stride - 1] : (a_tl ? dst[-stride - 1] : 128);
            V += (x + 1) * (qa - qb);
        }
        int a = 16 * (dst[7 * stride - 1] + dst[-stride + 7]), b = (34 * H + 32) >> 6, c = (34 * V + 32) >> 6;
        for (y = 0; y < 8; y++) for (x = 0; x < 8; x++) dst[y * stride + x] = clip1((a + b * (x - 3) + c * (y - 3) + 16) >> 5);
    }
}

/* ───────── Bewegungskompensation (8.4.2) ───────── */
static void fenster_holen(const uint8_t* p, int stride, int W, int H, int x0, int y0, int ww, int hh, uint8_t* out) {
    if (x0 >= 0 && y0 >= 0 && x0 + ww <= W && y0 + hh <= H) {
        for (int y = 0; y < hh; y++) memcpy(out + y * ww, p + (y0 + y) * stride + x0, (size_t)ww);
        return;
    }
    for (int y = 0; y < hh; y++) {
        int yy = clip3(0, H - 1, y0 + y);
        for (int x = 0; x < ww; x++) out[y * ww + x] = p[yy * stride + clip3(0, W - 1, x0 + x)];
    }
}
static inline int tap6(int a, int b, int c, int d, int e, int f) { return a - 5 * b + 20 * c + 20 * d - 5 * e + f; }

static void mc_luma(const uint8_t* p, int stride, int W, int H, int px, int py, int mvx, int mvy, int w, int h, uint8_t* dst, int ds) {
    int xi = px + (mvx >> 2), yi = py + (mvy >> 2), fx = mvx & 3, fy = mvy & 3;
    uint8_t win[21 * 21]; int ws = w + 5;
    fenster_holen(p, stride, W, H, xi - 2, yi - 2, w + 5, h + 5, win);
#define S(i, j) ((int)win[((j) + 2) * ws + (i) + 2])
    if (!fx && !fy) { for (int y = 0; y < h; y++) for (int x = 0; x < w; x++) dst[y * ds + x] = (uint8_t)S(x, y); return; }
    int B1[21 * 16];   /* horizontale Zwischenwerte b1(x, y) fuer y = -2..h+2 */
    int need_j = (fx == 2 && fy != 0) || (fy == 2 && fx != 0);
    if (need_j) for (int y = -2; y < h + 3; y++) for (int x = 0; x < w; x++)
        B1[(y + 2) * w + x] = tap6(S(x - 2, y), S(x - 1, y), S(x, y), S(x + 1, y), S(x + 2, y), S(x + 3, y));
    for (int y = 0; y < h; y++) for (int x = 0; x < w; x++) {
        int v;
#define BH(xx, yy) clip1((tap6(S((xx) - 2, yy), S((xx) - 1, yy), S(xx, yy), S((xx) + 1, yy), S((xx) + 2, yy), S((xx) + 3, yy)) + 16) >> 5)
#define HV(xx, yy) clip1((tap6(S(xx, (yy) - 2), S(xx, (yy) - 1), S(xx, yy), S(xx, (yy) + 1), S(xx, (yy) + 2), S(xx, (yy) + 3)) + 16) >> 5)
#define JJ(xx, yy) clip1((tap6(B1[((yy) + 0) * w + (xx)], B1[((yy) + 1) * w + (xx)], B1[((yy) + 2) * w + (xx)], B1[((yy) + 3) * w + (xx)], B1[((yy) + 4) * w + (xx)], B1[((yy) + 5) * w + (xx)]) + 512) >> 10)
        switch (fy * 4 + fx) {
        case 1: v = (S(x, y) + BH(x, y) + 1) >> 1; break;
        case 2: v = BH(x, y); break;
        case 3: v = (S(x + 1, y) + BH(x, y) + 1) >> 1; break;
        case 4: v = (S(x, y) + HV(x, y) + 1) >> 1; break;
        case 5: v = (BH(x, y) + HV(x, y) + 1) >> 1; break;
        case 6: v = (BH(x, y) + JJ(x, y) + 1) >> 1; break;
        case 7: v = (BH(x, y) + HV(x + 1, y) + 1) >> 1; break;
        case 8: v = HV(x, y); break;
        case 9: v = (HV(x, y) + JJ(x, y) + 1) >> 1; break;
        case 10: v = JJ(x, y); break;
        case 11: v = (JJ(x, y) + HV(x + 1, y) + 1) >> 1; break;
        case 12: v = (S(x, y + 1) + HV(x, y) + 1) >> 1; break;
        case 13: v = (HV(x, y) + BH(x, y + 1) + 1) >> 1; break;
        case 14: v = (BH(x, y + 1) + JJ(x, y) + 1) >> 1; break;
        default: v = (HV(x + 1, y) + BH(x, y + 1) + 1) >> 1; break;
        }
        dst[y * ds + x] = (uint8_t)v;
    }
#undef BH
#undef HV
#undef JJ
#undef S
}

static void mc_chroma(const uint8_t* p, int stride, int W, int H, int px, int py, int mvx, int mvy, int w, int h, uint8_t* dst, int ds) {
    int xi = px + (mvx >> 3), yi = py + (mvy >> 3), fx = mvx & 7, fy = mvy & 7;
    uint8_t win[9 * 9]; int ws = w + 1;
    fenster_holen(p, stride, W, H, xi, yi, w + 1, h + 1, win);
    for (int y = 0; y < h; y++) for (int x = 0; x < w; x++) {
        int A = win[y * ws + x], B = win[y * ws + x + 1], C = win[(y + 1) * ws + x], D = win[(y + 1) * ws + x + 1];
        dst[y * ds + x] = (uint8_t)(((8 - fx) * (8 - fy) * A + fx * (8 - fy) * B + (8 - fx) * fy * C + fx * fy * D + 32) >> 6);
    }
}

/* ───────── Nachbarn, Bewegungsvorhersage ───────── */
#define CMV(mb, l, b, k) (h->c->cur->mv[((((size_t)(mb)) * 2 + (l)) * 16 + (b)) * 2 + (k)])
#define CREF(mb, l, b8)  (h->c->cur->ref[(((size_t)(mb)) * 2 + (l)) * 4 + (b8)])
#define MVDA(mb, l, b, k) (h->c->mvd[((((size_t)(mb)) * 2 + (l)) * 16 + (b)) * 2 + (k)])

struct nbv { int avail, ref, mx, my; };

/* Block (x4,y4) relativ zum aktuellen Makroblock (-1..4) -> Makroblock und Rasterblock */
static int nb_lage(struct mbs* h, int x4, int y4, int* bx, int* by, int cur_pruefen) {
    int mb;
    if (x4 >= 0 && x4 < 4 && y4 >= 0 && y4 < 4) {
        if (cur_pruefen && !((h->cur_done >> (y4 * 4 + x4)) & 1)) return -1;
        *bx = x4; *by = y4; return h->mb;
    }
    if (y4 < 0) {
        if (x4 < 0) { mb = h->mbD; *bx = 3; *by = 3; }
        else if (x4 < 4) { mb = h->mbB; *bx = x4; *by = 3; }
        else { mb = h->mbC; *bx = 0; *by = 3; }
        return mb;
    }
    if (x4 < 0 && y4 < 4) { *bx = 3; *by = y4; return h->mbA; }
    return -1;
}
static void nb_get(struct mbs* h, int l, int x4, int y4, struct nbv* o) {
    int bx = 0, by = 0;
    o->avail = 0; o->ref = -1; o->mx = o->my = 0;
    int mb = nb_lage(h, x4, y4, &bx, &by, 1);
    if (mb < 0) return;
    o->avail = 1;
    o->ref = CREF(mb, l, (by >> 1) * 2 + (bx >> 1));
    if (o->ref >= 0) { o->mx = CMV(mb, l, by * 4 + bx, 0); o->my = CMV(mb, l, by * 4 + bx, 1); }
}

/* shape: 0 normal, 1 16x8 oben, 2 16x8 unten, 3 8x16 links, 4 8x16 rechts */
static void mv_pred(struct mbs* h, int l, int x4, int y4, int w4, int ref, int shape, int* mvp) {
    struct nbv A, B, C;
    nb_get(h, l, x4 - 1, y4, &A); nb_get(h, l, x4, y4 - 1, &B); nb_get(h, l, x4 + w4, y4 - 1, &C);
    if (!C.avail) nb_get(h, l, x4 - 1, y4 - 1, &C);
    const struct nbv* pick = 0;
    if (shape == 1 && B.ref == ref) pick = &B;
    else if (shape == 2 && A.ref == ref) pick = &A;
    else if (shape == 3 && A.ref == ref) pick = &A;
    else if (shape == 4 && C.ref == ref) pick = &C;
    if (pick) { mvp[0] = pick->mx; mvp[1] = pick->my; return; }
    if (!B.avail && !C.avail && A.avail) { B = A; C = A; }
    int n = (A.ref == ref) + (B.ref == ref) + (C.ref == ref);
    if (n == 1) {
        pick = (A.ref == ref) ? &A : (B.ref == ref) ? &B : &C;
        mvp[0] = pick->mx; mvp[1] = pick->my;
    } else {
        mvp[0] = median3(A.mx, B.mx, C.mx); mvp[1] = median3(A.my, B.my, C.my);
    }
}

static void pskip_mv(struct mbs* h, int* mv) {
    struct nbv A, B;
    nb_get(h, 0, -1, 0, &A); nb_get(h, 0, 0, -1, &B);
    if (!A.avail || !B.avail || (A.ref == 0 && !A.mx && !A.my) || (B.ref == 0 && !B.mx && !B.my)) { mv[0] = mv[1] = 0; return; }
    mv_pred(h, 0, 0, 0, 4, 0, 0, mv);
}

static inline int minpos(int a, int b) { return (a >= 0 && b >= 0) ? MIN(a, b) : MAX(a, b); }

/* Raeumliche Direkt-Vorhersage (8.4.1.2.2): Referenzen/Vorhersagevektoren auf Makroblockebene */
static void direct_vorbereiten(struct mbs* h, int refs[2], int mvp[2][2]) {
    struct nbv A, B, C;
    for (int l = 0; l < 2; l++) {
        nb_get(h, l, -1, 0, &A); nb_get(h, l, 0, -1, &B); nb_get(h, l, 4, -1, &C);
        if (!C.avail) nb_get(h, l, -1, -1, &C);
        refs[l] = minpos(A.ref, minpos(B.ref, C.ref));
        mvp[l][0] = mvp[l][1] = 0;
    }
    if (refs[0] < 0 && refs[1] < 0) { refs[0] = refs[1] = 0; return; }
    for (int l = 0; l < 2; l++) if (refs[l] >= 0) mv_pred(h, l, 0, 0, 4, refs[l], 0, mvp[l]);
}
/* b8-Block per Direkt-Vorhersage belegen; Zero-Pred (beide <0 und noch nicht null) wird ueber refs=0,0 + mv 0 gebildet */
static void direct_8x8(struct mbs* h, int b8, const int refs[2], const int mvp[2][2], int nullpred) {
    struct h264_ctx* c = h->c; struct frame* col = c->rl[1][0];
    int inf = c->sp->direct8x8;
    for (int l = 0; l < 2; l++) CREF(h->mb, l, b8) = (int8_t)(nullpred ? 0 : refs[l]);
    for (int k = 0; k < 4; k++) {
        int bx = (b8 & 1) * 2 + (k & 1), by = (b8 >> 1) * 2 + (k >> 1);
        int cbx = inf ? (b8 & 1) * 3 : bx, cby = inf ? (b8 >> 1) * 3 : by;
        int colzero = 0;
        if (col && !col->longterm) {
            int cb8 = (cby >> 1) * 2 + (cbx >> 1);
            int r0 = col->ref[((size_t)h->mb * 2 + 0) * 4 + cb8], r1 = col->ref[((size_t)h->mb * 2 + 1) * 4 + cb8];
            int cl = r0 >= 0 ? 0 : 1, rr = r0 >= 0 ? r0 : r1;
            if (rr == 0) {
                int mx = col->mv[((((size_t)h->mb) * 2 + cl) * 16 + cby * 4 + cbx) * 2], my = col->mv[((((size_t)h->mb) * 2 + cl) * 16 + cby * 4 + cbx) * 2 + 1];
                colzero = (mx >= -1 && mx <= 1 && my >= -1 && my <= 1);
            }
        }
        for (int l = 0; l < 2; l++) {
            int r = nullpred ? 0 : refs[l];
            int mx = 0, my = 0;
            if (r >= 0 && !nullpred && !(r == 0 && colzero)) { mx = mvp[l][0]; my = mvp[l][1]; }
            CMV(h->mb, l, by * 4 + bx, 0) = (int16_t)mx; CMV(h->mb, l, by * 4 + bx, 1) = (int16_t)my;
        }
    }
}

/* ───────── Teilblock-Vorhersage mit Gewichtung (8.4.2.3) ───────── */
static void mc_teil(struct mbs* h, int x4, int y4, int w4, int h4) {
    struct h264_ctx* c = h->c; struct slice* s = h->s; struct frame* cur = c->cur;
    int b8 = (y4 >> 1) * 2 + (x4 >> 1), mb = h->mb;
    int r[2] = { CREF(mb, 0, b8), CREF(mb, 1, b8) };
    int w = w4 * 4, hh = h4 * 4, px = h->mbx * 16 + x4 * 4, py = h->mby * 16 + y4 * 4;
    uint8_t pl[2][256], pcb[2][64], pcr[2][64];
    int n = 0, used[2] = { 0, 0 };
    for (int l = 0; l < 2; l++) {
        if (r[l] < 0) continue;
        struct frame* rf = c->rl[l][r[l]]; if (!rf) rf = cur;
        int mx = CMV(mb, l, y4 * 4 + x4, 0), my = CMV(mb, l, y4 * 4 + x4, 1);
        mc_luma(rf->y, c->stride_y, c->w, c->h, px, py, mx, my, w, hh, pl[l], 16);
        mc_chroma(rf->u, c->stride_c, c->cw, c->ch, px / 2, py / 2, mx, my, w / 2, hh / 2, pcb[l], 8);
        mc_chroma(rf->v, c->stride_c, c->cw, c->ch, px / 2, py / 2, mx, my, w / 2, hh / 2, pcr[l], 8);
        used[l] = 1; n++;
    }
    uint8_t* dy = cur->y + py * c->stride_y + px;
    uint8_t* du = cur->u + (py / 2) * c->stride_c + px / 2;
    uint8_t* dv = cur->v + (py / 2) * c->stride_c + px / 2;
    int cw_ = w / 2, ch_ = hh / 2;
    int explicit_ = c->pp->weighted_pred && s->type == 0;
    if (s->type == 1 && c->pp->weighted_bipred == 1) explicit_ = 1;
    int implicit = (s->type == 1 && c->pp->weighted_bipred == 2 && n == 2);
    if (n == 1 || (n == 2 && !explicit_ && !implicit)) {
        int l = used[0] ? 0 : 1;
        if (n == 1 && explicit_) {
            int ri = r[l];
            int lw = s->lw[l][ri], lo = s->lo[l][ri], ld = s->luma_denom, cd = s->chroma_denom;
            for (int y = 0; y < hh; y++) for (int x = 0; x < w; x++) {
                int p = pl[l][y * 16 + x];
                dy[y * c->stride_y + x] = clip1(ld >= 1 ? ((p * lw + (1 << (ld - 1))) >> ld) + lo : p * lw + lo);
            }
            for (int k = 0; k < 2; k++) {
                int cwv = s->cw[l][ri][k], cov = s->co[l][ri][k];
                uint8_t* dd = k ? dv : du; const uint8_t* sp = k ? pcr[l] : pcb[l];
                for (int y = 0; y < ch_; y++) for (int x = 0; x < cw_; x++) {
                    int p = sp[y * 8 + x];
                    dd[y * c->stride_c + x] = clip1(cd >= 1 ? ((p * cwv + (1 << (cd - 1))) >> cd) + cov : p * cwv + cov);
                }
            }
        } else if (n == 1) {
            for (int y = 0; y < hh; y++) memcpy(dy + y * c->stride_y, pl[l] + y * 16, (size_t)w);
            for (int y = 0; y < ch_; y++) { memcpy(du + y * c->stride_c, pcb[l] + y * 8, (size_t)cw_); memcpy(dv + y * c->stride_c, pcr[l] + y * 8, (size_t)cw_); }
        } else {
            for (int y = 0; y < hh; y++) for (int x = 0; x < w; x++) dy[y * c->stride_y + x] = (uint8_t)((pl[0][y * 16 + x] + pl[1][y * 16 + x] + 1) >> 1);
            for (int y = 0; y < ch_; y++) for (int x = 0; x < cw_; x++) {
                du[y * c->stride_c + x] = (uint8_t)((pcb[0][y * 8 + x] + pcb[1][y * 8 + x] + 1) >> 1);
                dv[y * c->stride_c + x] = (uint8_t)((pcr[0][y * 8 + x] + pcr[1][y * 8 + x] + 1) >> 1);
            }
        }
        return;
    }
    /* Bi-Vorhersage mit Gewichten */
    int lw0, lw1, lo0 = 0, lo1 = 0, ld, cw0[2], cw1[2], co0[2] = { 0, 0 }, co1[2] = { 0, 0 }, cd;
    if (explicit_) {
        ld = s->luma_denom; cd = s->chroma_denom;
        lw0 = s->lw[0][r[0]]; lw1 = s->lw[1][r[1]]; lo0 = s->lo[0][r[0]]; lo1 = s->lo[1][r[1]];
        for (int k = 0; k < 2; k++) { cw0[k] = s->cw[0][r[0]][k]; cw1[k] = s->cw[1][r[1]][k]; co0[k] = s->co[0][r[0]][k]; co1[k] = s->co[1][r[1]][k]; }
    } else {
        ld = cd = 5;
        struct frame *f0 = c->rl[0][r[0]], *f1 = c->rl[1][r[1]];
        int w1 = 32;
        if (f0 && f1 && !f0->longterm && !f1->longterm) {
            int tb = clip3(-128, 127, cur->poc - f0->poc), td = clip3(-128, 127, f1->poc - f0->poc);
            if (td != 0) {
                int tx = (16384 + iabs(td / 2)) / td;
                int dsf = clip3(-1024, 1023, (tb * tx + 32) >> 6);
                if (!((dsf >> 2) < -64 || (dsf >> 2) > 128)) w1 = dsf >> 2;
            }
        }
        lw1 = w1; lw0 = 64 - w1;
        for (int k = 0; k < 2; k++) { cw0[k] = lw0; cw1[k] = lw1; }
    }
    for (int y = 0; y < hh; y++) for (int x = 0; x < w; x++)
        dy[y * c->stride_y + x] = clip1(((pl[0][y * 16 + x] * lw0 + pl[1][y * 16 + x] * lw1 + (1 << ld)) >> (ld + 1)) + ((lo0 + lo1 + 1) >> 1));
    for (int k = 0; k < 2; k++) {
        uint8_t* dd = k ? dv : du;
        for (int y = 0; y < ch_; y++) for (int x = 0; x < cw_; x++) {
            int p0 = k ? pcr[0][y * 8 + x] : pcb[0][y * 8 + x], p1 = k ? pcr[1][y * 8 + x] : pcb[1][y * 8 + x];
            dd[y * c->stride_c + x] = clip1(((p0 * cw0[k] + p1 * cw1[k] + (1 << cd)) >> (cd + 1)) + ((co0[k] + co1[k] + 1) >> 1));
        }
    }
}

/* ───────── Makroblock-Syntax (CABAC) ───────── */
static const uint8_t b_part_mask[13] = { 0, 1, 2, 3, 1, 1, 2, 2, 3, 3, 1, 2, 3 };
static const uint8_t b_part_shape[13] = { 0, 0, 0, 0, 1, 2, 1, 2, 1, 2, 3, 3, 3 };
static const uint8_t b_pair_modes[9][2] = { {1,1}, {2,2}, {1,2}, {2,1}, {1,3}, {2,3}, {3,1}, {3,2}, {3,3} };

static int mbtype_intra(struct mbs* h, int base, int intra_slice, int condctx) {
    struct cabac* k = &h->k;
    int st = base;
    if (intra_slice) {
        if (!cabac_dec(k, base + condctx)) return 0;
        st = base + 2;
    } else if (!cabac_dec(k, base)) return 0;
    if (cabac_term(k)) return 25;
    int t = 1;
    t += 12 * cabac_dec(k, st + 1);
    if (cabac_dec(k, st + 2)) t += 4 + 4 * cabac_dec(k, st + 2 + intra_slice);
    t += 2 * cabac_dec(k, st + 3 + intra_slice);
    t += cabac_dec(k, st + 3 + 2 * intra_slice);
    return t;
}

static int ref_idx_lesen(struct mbs* h, int l, int x4, int y4) {
    struct h264_ctx* c = h->c; int inc = 0;
    for (int n = 0; n < 2; n++) {
        int bx, by, mb = nb_lage(h, n ? x4 : x4 - 1, n ? y4 - 1 : y4, &bx, &by, 0);
        if (mb < 0) continue;
        int b8 = (by >> 1) * 2 + (bx >> 1);
        if (CREF(mb, l, b8) > 0 && !((c->d8[mb] >> b8) & 1)) inc += n ? 2 : 1;
    }
    if (h->cv) {
        if (h->s->nref[l] == 2) return !br_bit(h->cv);
        return (int)br_ue(h->cv);
    }
    struct cabac* k = &h->k;
    if (!cabac_dec(k, 54 + inc)) return 0;
    int v = 1, ctx = 58;
    while (cabac_dec(k, ctx)) { v++; ctx = 59; if (v > 32) break; }
    return v;
}

static int mvd_lesen(struct mbs* h, int l, int x4, int y4, int comp) {
    struct h264_ctx* c = h->c; int sum = 0;
    for (int n = 0; n < 2; n++) {
        int bx, by, mb = nb_lage(h, n ? x4 : x4 - 1, n ? y4 - 1 : y4, &bx, &by, 0);
        if (mb < 0) continue;
        sum += MVDA(mb, l, by * 4 + bx, comp);
    }
    (void)c;
    if (h->cv) return br_se(h->cv);
    struct cabac* k = &h->k;
    int base = comp ? 47 : 40;
    int inc = sum < 3 ? 0 : sum > 32 ? 2 : 1;
    if (!cabac_dec(k, base + inc)) return 0;
    int v = 1, ctx = 3;
    while (v < 9 && cabac_dec(k, base + ctx)) { v++; if (ctx < 6) ctx++; }
    if (v >= 9) {
        int kk = 3;
        while (cabac_byp(k)) { v += 1 << kk; kk++; if (kk > 24) break; }
        while (kk--) v += cabac_byp(k) << kk;
    }
    return cabac_byp(k) ? -v : v;
}

static int intra_ok(struct mbs* h, int mb) {
    return mb >= 0 && (!h->c->pp->constrained_intra || (h->c->mbf[mb] & MBI_INTRA));
}

static void cbp_lesen(struct mbs* h) {
    struct h264_ctx* c = h->c; struct cabac* k = &h->k;
    int cbp = 0;
    if (h->cv) {
        uint32_t u = br_ue(h->cv);
        if (u > 47) { h->bad = 1; u = 0; }
        h->cbp = (h->mbtype_flags & MBI_INTRA) ? h264_cavlc_cbp_intra[u] : h264_cavlc_cbp_inter[u];
        return;
    }
    for (int b8 = 0; b8 < 4; b8++) {
        int ca, cb;
        if (b8 & 1) ca = !((cbp >> (b8 - 1)) & 1);
        else ca = (h->mbA < 0) ? 0 : !((c->cbp[h->mbA] >> (b8 + 1)) & 1);
        if (b8 & 2) cb = !((cbp >> (b8 - 2)) & 1);
        else cb = (h->mbB < 0) ? 0 : !((c->cbp[h->mbB] >> (b8 + 2)) & 1);
        if (cabac_dec(k, 73 + ca + 2 * cb)) cbp |= 1 << b8;
    }
    int ca = (h->mbA >= 0) ? c->cbp[h->mbA] : 0, cb = (h->mbB >= 0) ? c->cbp[h->mbB] : 0;
    int ctx = 0;
    if (ca & 0x30) ctx++;
    if (cb & 0x30) ctx += 2;
    int ch = 0;
    if (cabac_dec(k, 77 + ctx)) {
        ctx = 4; if ((ca & 0x30) == 0x20) ctx++; if ((cb & 0x30) == 0x20) ctx += 2;
        ch = 1 + cabac_dec(k, 77 + ctx);
    }
    h->cbp = cbp | (ch << 4);
}

/* coded_block_flag-Kontext fuer Luma-Block (bx,by) */
static int cbf_luma(struct mbs* h, int bx, int by) {
    struct h264_ctx* c = h->c; int intra = (h->mbtype_flags & MBI_INTRA) ? 1 : 0, a, b;
    if (bx > 0) a = NZ(h, h->mb, by * 4 + bx - 1) != 0;
    else a = (h->mbA < 0) ? intra : NZ(h, h->mbA, by * 4 + 3) != 0;
    if (by > 0) b = NZ(h, h->mb, (by - 1) * 4 + bx) != 0;
    else b = (h->mbB < 0) ? intra : NZ(h, h->mbB, 12 + bx) != 0;
    (void)c;
    return a + 2 * b;
}
static int cbf_dc(struct mbs* h, int bit) {   /* bit: 0 Y, 1 Cb, 2 Cr */
    int intra = (h->mbtype_flags & MBI_INTRA) ? 1 : 0;
    int a = (h->mbA < 0) ? intra : (h->c->dcb[h->mbA] >> bit) & 1;
    int b = (h->mbB < 0) ? intra : (h->c->dcb[h->mbB] >> bit) & 1;
    return a + 2 * b;
}
static int cbf_cac(struct mbs* h, int comp, int bx, int by) {
    int intra = (h->mbtype_flags & MBI_INTRA) ? 1 : 0, a, b, o = 16 + comp * 4;
    if (bx > 0) a = NZ(h, h->mb, o + by * 2 + bx - 1) != 0;
    else a = (h->mbA < 0) ? intra : NZ(h, h->mbA, o + by * 2 + 1) != 0;
    if (by > 0) b = NZ(h, h->mb, o + (by - 1) * 2 + bx) != 0;
    else b = (h->mbB < 0) ? intra : NZ(h, h->mbB, o + 2 + bx) != 0;
    return a + 2 * b;
}

static void residuum_lesen(struct mbs* h) {
    struct h264_ctx* c = h->c; int mb = h->mb;
    int i16 = (h->mbtype_flags & MBI_I16) != 0;
    static const uint8_t ident[4] = { 0, 1, 2, 3 };
    memset(h->coef, 0, sizeof h->coef); memset(h->ccoef, 0, sizeof h->ccoef);
    memset(h->dcy, 0, sizeof h->dcy); memset(h->dcc, 0, sizeof h->dcc);
    if (i16) {
        if (cabac_residuum(h, 0, cbf_dc(h, 0), h->dcy, zz4, 16)) c->dcb[mb] |= 1;
    }
    for (int b8 = 0; b8 < 4; b8++) {
        if (!((h->cbp >> b8) & 1)) continue;
        if (h->t8) {
            int n = cabac_residuum(h, 5, -1, h->coef + b8 * 64, zz8, 64);
            int bx0 = (b8 & 1) * 2, by0 = (b8 >> 1) * 2;
            for (int k = 0; k < 4; k++) NZ(h, mb, (by0 + (k >> 1)) * 4 + bx0 + (k & 1)) = (uint8_t)MIN(n, 255);
            h->t8nz[b8] = (uint8_t)MIN(n, 255);
        } else {
            for (int k = 0; k < 4; k++) {
                int blk = b8 * 4 + k, bx = blkx[blk], by = blky[blk];
                int n = i16 ? cabac_residuum(h, 1, cbf_luma(h, bx, by), h->coef + blk * 16, zz4 + 1, 15)
                            : cabac_residuum(h, 2, cbf_luma(h, bx, by), h->coef + blk * 16, zz4, 16);
                NZ(h, mb, by * 4 + bx) = (uint8_t)n;
            }
        }
    }
    int chroma = h->cbp >> 4;
    if (chroma) {
        for (int comp = 0; comp < 2; comp++)
            if (cabac_residuum(h, 3, cbf_dc(h, 1 + comp), h->dcc[comp], ident, 4)) c->dcb[mb] |= (uint8_t)(2 << comp);
        if (chroma == 2) {
            for (int comp = 0; comp < 2; comp++) for (int blk = 0; blk < 4; blk++) {
                int bx = blk & 1, by = blk >> 1;
                int n = cabac_residuum(h, 4, cbf_cac(h, comp, bx, by), h->ccoef[comp] + blk * 16, zz4 + 1, 15);
                NZ(h, mb, 16 + comp * 4 + blk) = (uint8_t)n;
            }
        }
    }
}


static int residuum_lesen_cavlc(struct mbs* h) {
    int mb = h->mb;
    int i16 = (h->mbtype_flags & MBI_I16) != 0;
    static const uint8_t ident[4] = { 0, 1, 2, 3 };
    memset(h->coef, 0, sizeof h->coef); memset(h->ccoef, 0, sizeof h->ccoef);
    memset(h->dcy, 0, sizeof h->dcy); memset(h->dcc, 0, sizeof h->dcc);
    if (i16) { if (cavlc_block(h, cavlc_nc(h, 0, 0, 0), h->dcy, zz4, 16) < 0) return -1; }
    for (int b8 = 0; b8 < 4; b8++) {
        if (!((h->cbp >> b8) & 1)) continue;
        int sum = 0;
        for (int k = 0; k < 4; k++) {
            int blk = b8 * 4 + k, bx = blkx[blk], by = blky[blk], n;
            int nc = cavlc_nc(h, 0, bx, by);
            if (h->t8) {
                uint8_t sc[16];
                for (int i = 0; i < 16; i++) sc[i] = zz8[4 * i + k];
                n = cavlc_block(h, nc, h->coef + b8 * 64, sc, 16);
            } else n = i16 ? cavlc_block(h, nc, h->coef + blk * 16, zz4 + 1, 15)
                           : cavlc_block(h, nc, h->coef + blk * 16, zz4, 16);
            if (n < 0) return -1;
            NZ(h, mb, by * 4 + bx) = (uint8_t)n; sum += n;
        }
        h->t8nz[b8] = (uint8_t)MIN(sum, 255);
    }
    int chroma = h->cbp >> 4;
    if (chroma) {
        for (int comp = 0; comp < 2; comp++)
            if (cavlc_block(h, -1, h->dcc[comp], ident, 4) < 0) return -1;
        if (chroma == 2) {
            for (int comp = 0; comp < 2; comp++) for (int blk = 0; blk < 4; blk++) {
                int bx = blk & 1, by = blk >> 1;
                int n = cavlc_block(h, cavlc_nc(h, 1 + comp, bx, by), h->ccoef[comp] + blk * 16, zz4 + 1, 15);
                if (n < 0) return -1;
                NZ(h, mb, 16 + comp * 4 + blk) = (uint8_t)n;
            }
        }
    }
    return 0;
}

/* ───────── Rekonstruktion ───────── */
static int intra_modus_nachbar(struct mbs* h, int n, int bx, int by, int* flag) {
    /* n: 0 links, 1 oben */
    struct h264_ctx* c = h->c;
    int x = n ? bx : bx - 1, y = n ? by - 1 : by, mb, cx, cy;
    if (x >= 0 && y >= 0) { mb = h->mb; cx = x; cy = y; }
    else if (n == 0) { mb = h->mbA; cx = 3; cy = by; }
    else { mb = h->mbB; cx = bx; cy = 3; }
    if (mb < 0) { *flag = 1; return 2; }
    if (mb != h->mb && !(c->mbf[mb] & MBI_INTRA) && c->pp->constrained_intra) { *flag = 1; return 2; }
    return c->ipm[(size_t)mb * 16 + cy * 4 + cx];
}

static void luma_intra_nxn(struct mbs* h, uint8_t* dst0, int stride) {
    struct h264_ctx* c = h->c; int mb = h->mb;
    int aL = intra_ok(h, h->mbA), aT = intra_ok(h, h->mbB), aTL = intra_ok(h, h->mbD), aTR = intra_ok(h, h->mbC);
    if (!h->t8) {
        for (int blk = 0; blk < 16; blk++) {
            int bx = blkx[blk], by = blky[blk];
            int l = bx > 0 ? 1 : aL, t = by > 0 ? 1 : aT;
            int tl = (bx > 0 && by > 0) ? 1 : (bx > 0 ? aT : by > 0 ? aL : aTL);
            int tr;
            if (by == 0) tr = bx < 3 ? aT : aTR;
            else tr = (bx == 3) ? 0 : (blk_dec[(by - 1) * 4 + bx + 1] < blk);
            uint8_t* d = dst0 + by * 4 * stride + bx * 4;
            intra_nxn_block(d, stride, 4, c->ipm[(size_t)mb * 16 + by * 4 + bx], l, t, tl, tr);
            if (NZ(h, mb, by * 4 + bx)) idct4_add(d, stride, h->coef + blk * 16, h->qp, 0);
        }
    } else {
        for (int b8 = 0; b8 < 4; b8++) {
            int bx = b8 & 1, by = b8 >> 1;
            int l = bx > 0 ? 1 : aL, t = by > 0 ? 1 : aT;
            int tl = (bx > 0 && by > 0) ? 1 : (bx > 0 ? aT : by > 0 ? aL : aTL);
            int tr = (by == 0) ? (bx == 0 ? aT : aTR) : (bx == 0 ? 1 : 0);
            uint8_t* d = dst0 + by * 8 * stride + bx * 8;
            intra_nxn_block(d, stride, 8, c->ipm[(size_t)mb * 16 + by * 8 + bx * 2], l, t, tl, tr);
            if (h->t8nz[b8]) idct8_add(d, stride, h->coef + b8 * 64, h->qp);
        }
    }
}

static void luma_residuum_inter(struct mbs* h, uint8_t* dst0, int stride) {
    int mb = h->mb;
    if (h->t8) {
        for (int b8 = 0; b8 < 4; b8++) {
            int bx = b8 & 1, by = b8 >> 1;
            if (h->t8nz[b8]) idct8_add(dst0 + by * 8 * stride + bx * 8, stride, h->coef + b8 * 64, h->qp);
        }
    } else {
        for (int blk = 0; blk < 16; blk++) {
            int bx = blkx[blk], by = blky[blk];
            if (NZ(h, mb, by * 4 + bx)) idct4_add(dst0 + by * 4 * stride + bx * 4, stride, h->coef + blk * 16, h->qp, 0);
        }
    }
}

static void chroma_rekonstruieren(struct mbs* h, int intra) {
    struct h264_ctx* c = h->c; struct frame* cur = c->cur; int mb = h->mb;
    int stride = c->stride_c;
    for (int comp = 0; comp < 2; comp++) {
        uint8_t* dst = (comp ? cur->v : cur->u) + h->mby * 8 * stride + h->mbx * 8;
        if (intra) intra_chroma(dst, stride, h->cpmode, intra_ok(h, h->mbA), intra_ok(h, h->mbB), intra_ok(h, h->mbD));
        if (!(h->cbp >> 4)) continue;
        int qpc = qp_chroma(h->qp, c->pp->cqp[comp]);
        int16_t dcv[4];
        c_dc(h->dcc[comp], qpc, dcv);
        for (int blk = 0; blk < 4; blk++) {
            int16_t* cf = h->ccoef[comp] + blk * 16;
            cf[0] = dcv[blk];
            if (NZ(h, mb, 16 + comp * 4 + blk) || cf[0])
                idct4_add(dst + (blk >> 1) * 4 * stride + (blk & 1) * 4, stride, cf, qpc, 1);
        }
    }
}

static void mb_basis_zuruecksetzen(struct mbs* h) {
    struct h264_ctx* c = h->c; int mb = h->mb;
    memset(c->nz + (size_t)mb * 24, 0, 24);
    c->dcb[mb] = 0; c->d8[mb] = 0; c->cbp[mb] = 0; c->cpm[mb] = 0;
    memset(c->ipm + (size_t)mb * 16, 2, 16);
    memset(c->mvd + (size_t)mb * 64, 0, 64);
    memset(c->cur->mv + (size_t)mb * 64, 0, 64 * 2);
    memset(c->cur->ref + (size_t)mb * 8, -1, 8);
    for (int i = 0; i < 8; i++) c->refid[(size_t)mb * 8 + i] = -1;
    h->cur_done = 0; h->n_part = 0; h->t8 = 0; h->cbp = 0; h->cpmode = 0; h->ref0 = 0;
    memset(h->t8nz, 0, sizeof h->t8nz);
}

static void part_add(struct mbs* h, int x4, int y4, int w4, int h4) {
    int i = h->n_part++;
    h->p_part[i][0] = x4; h->p_part[i][1] = y4; h->p_part[i][2] = w4; h->p_part[i][3] = h4;
}
static void done_setzen(struct mbs* h, int x4, int y4, int w4, int h4) {
    for (int y = y4; y < y4 + h4; y++) for (int x = x4; x < x4 + w4; x++) h->cur_done |= (uint16_t)(1u << (y * 4 + x));
}

static void mv_setzen(struct mbs* h, int l, int x4, int y4, int w4, int h4, int mx, int my, int dx, int dy) {
    for (int y = y4; y < y4 + h4; y++) for (int x = x4; x < x4 + w4; x++) {
        CMV(h->mb, l, y * 4 + x, 0) = (int16_t)mx; CMV(h->mb, l, y * 4 + x, 1) = (int16_t)my;
        MVDA(h->mb, l, y * 4 + x, 0) = (uint8_t)MIN(iabs(dx), 64); MVDA(h->mb, l, y * 4 + x, 1) = (uint8_t)MIN(iabs(dy), 64);
    }
}

/* Referenz-Seriennummern fuers Deblocking */
static void refid_setzen(struct mbs* h) {
    struct h264_ctx* c = h->c;
    for (int l = 0; l < 2; l++) for (int b8 = 0; b8 < 4; b8++) {
        int r = CREF(h->mb, l, b8);
        struct frame* f = (r >= 0 && r < 34) ? c->rl[l][r] : 0;
        c->refid[((size_t)h->mb * 2 + l) * 4 + b8] = f ? (int32_t)f->serial : -1;
    }
}

/* Ein Makroblock. Rueckgabe: 0 ok, <0 Fehler */
static int mb_dekodieren(struct mbs* h) {
    struct h264_ctx* c = h->c; struct slice* s = h->s; struct cabac* k = &h->k; struct frame* cur = c->cur;
    int mb = h->mb, w4 = 4;
    (void)w4;
    mb_basis_zuruecksetzen(h);
    int islice = (s->type == 2);
    int skip = 0;
    if (!islice) {
        int cs = (s->type == 0 ? 11 : 24) + (h->mbA >= 0 && !(c->mbf[h->mbA] & MBI_SKIP)) + (h->mbB >= 0 && !(c->mbf[h->mbB] & MBI_SKIP));
        skip = h->cv ? h->skip_in : cabac_dec(k, cs);
    }
    int stride = c->stride_y;
    uint8_t* dy = cur->y + h->mby * 16 * stride + h->mbx * 16;
    int flags = 0;
    int kind = 0;      /* 0 inter, 1 NxN, 2 I16, 3 PCM */
    int mbt = 0;       /* mb_type fuer I16 */
    int btype = 0;
    if (skip) {
        flags = MBI_SKIP;
        h->mbtype_flags = 0;
        if (s->type == 0) {
            int mv[2]; pskip_mv(h, mv);
            for (int b8 = 0; b8 < 4; b8++) CREF(mb, 0, b8) = 0;
            mv_setzen(h, 0, 0, 0, 4, 4, mv[0], mv[1], 0, 0);
            part_add(h, 0, 0, 4, 4);
        } else {
            flags |= MBI_DIRECT; c->d8[mb] = 0xF;
            int refs[2], mvp[2][2]; direct_vorbereiten(h, refs, mvp);
            for (int b8 = 0; b8 < 4; b8++) direct_8x8(h, b8, refs, mvp, 0);
            if (c->sp->direct8x8) for (int b8 = 0; b8 < 4; b8++) part_add(h, (b8 & 1) * 2, (b8 >> 1) * 2, 2, 2);
            else for (int b = 0; b < 16; b++) part_add(h, b & 3, b >> 2, 1, 1);
        }
        h->cbp = 0; h->qp_delta_prev = 0;
        goto inter_fertig;
    }
    /* mb_type */
    if (h->cv) {
        uint32_t u = br_ue(h->cv);
        int mi = -1;
        if (islice) mi = (int)u;
        else if (s->type == 0) { if (u < 5) { btype = u > 3 ? 3 : (int)u; h->ref0 = (u == 4); } else mi = (int)u - 5; }
        else { if (u < 23) btype = (int)u; else mi = (int)u - 23; }
        if (mi > 25) return -1;
        if (mi >= 0) { mbt = mi; kind = mbt == 0 ? 1 : mbt == 25 ? 3 : 2; btype = -1; }
        else kind = 0;
    } else
    if (islice) {
        int cond = (h->mbA >= 0 && !(c->mbf[h->mbA] & MBI_INXN)) + (h->mbB >= 0 && !(c->mbf[h->mbB] & MBI_INXN));
        mbt = mbtype_intra(h, 3, 1, cond);
        kind = mbt == 0 ? 1 : mbt == 25 ? 3 : 2;
    } else if (s->type == 0) {
        if (!cabac_dec(k, 14)) {
            if (!cabac_dec(k, 15)) btype = 3 * cabac_dec(k, 16);
            else btype = 2 - cabac_dec(k, 17);
            kind = 0;
        } else { mbt = mbtype_intra(h, 17, 0, 0); kind = mbt == 0 ? 1 : mbt == 25 ? 3 : 2; }
    } else {
        int ctx = (h->mbA >= 0 && !(c->mbf[h->mbA] & MBI_DIRECT)) + (h->mbB >= 0 && !(c->mbf[h->mbB] & MBI_DIRECT));
        if (!cabac_dec(k, 27 + ctx)) btype = 0;
        else if (!cabac_dec(k, 27 + 3)) btype = 1 + cabac_dec(k, 27 + 5);
        else {
            int bits = cabac_dec(k, 27 + 4) << 3;
            bits |= cabac_dec(k, 27 + 5) << 2; bits |= cabac_dec(k, 27 + 5) << 1; bits |= cabac_dec(k, 27 + 5);
            if (bits < 8) btype = bits + 3;
            else if (bits == 13) { mbt = mbtype_intra(h, 32, 0, 0); kind = mbt == 0 ? 1 : mbt == 25 ? 3 : 2; btype = -1; }
            else if (bits == 14) btype = 11;
            else if (bits == 15) btype = 22;
            else { bits = (bits << 1) | cabac_dec(k, 27 + 5); btype = bits - 4; }
        }
        if (btype >= 0) kind = 0;
    }

    if (kind == 3) {   /* I_PCM */
        flags = MBI_INTRA | MBI_PCM;
        const uint8_t* pb = h->cv ? h->cv->b : k->b; int pn = h->cv ? h->cv->n : k->n;
        int pos = ((h->cv ? h->cv->pos : k->pos) + 7) & ~7;
        int need = pos / 8 + 384;
        if (need > pn) return -1;
        const uint8_t* p = pb + pos / 8;
        for (int y = 0; y < 16; y++) memcpy(dy + y * stride, p + y * 16, 16);
        p += 256;
        for (int y = 0; y < 8; y++) memcpy(cur->u + (h->mby * 8 + y) * c->stride_c + h->mbx * 8, p + y * 8, 8);
        p += 64;
        for (int y = 0; y < 8; y++) memcpy(cur->v + (h->mby * 8 + y) * c->stride_c + h->mbx * 8, p + y * 8, 8);
        int endbit = (pos / 8 + 384) * 8;
        if (h->cv) h->cv->pos = endbit; else cabac_start(k, k->b, k->n, endbit);
        memset(c->nz + (size_t)mb * 24, 16, 24); c->dcb[mb] = 7;
        h->cbp = 0x2F; h->qp_delta_prev = 0;
        c->mbf[mb] = (uint8_t)flags; c->cbp[mb] = 0x2F; c->qpy[mb] = 0;
        return 0;
    }

    h->mbtype_flags = (kind == 0) ? 0 : MBI_INTRA;
    if (kind == 1) {
        flags = MBI_INTRA | MBI_INXN;
        h->mbtype_flags = flags;
        if (c->pp->t8x8) {
            int cs = 399 + (h->mbA >= 0 && (c->mbf[h->mbA] & MBI_T8)) + (h->mbB >= 0 && (c->mbf[h->mbB] & MBI_T8));
            h->t8 = h->cv ? br_bit(h->cv) : cabac_dec(k, cs);
        }
        int nblk = h->t8 ? 4 : 16;
        for (int i = 0; i < nblk; i++) {
            int bx, by;
            if (h->t8) { bx = (i & 1) * 2; by = (i >> 1) * 2; } else { bx = blkx[i]; by = blky[i]; }
            int fa = 0, fb = 0;
            int ma = intra_modus_nachbar(h, 0, bx, by, &fa), mbm = intra_modus_nachbar(h, 1, bx, by, &fb);
            int pred = (fa || fb) ? 2 : MIN(ma, mbm);
            int mode;
            if (h->cv ? br_bit(h->cv) : cabac_dec(k, 68)) mode = pred;
            else {
                int rem;
                if (h->cv) rem = (int)br_u(h->cv, 3);
                else { rem = cabac_dec(k, 69); rem |= cabac_dec(k, 69) << 1; rem |= cabac_dec(k, 69) << 2; }
                mode = rem < pred ? rem : rem + 1;
            }
            if (h->t8) for (int yy = 0; yy < 2; yy++) for (int xx = 0; xx < 2; xx++) c->ipm[(size_t)mb * 16 + (by + yy) * 4 + bx + xx] = (int8_t)mode;
            else c->ipm[(size_t)mb * 16 + by * 4 + bx] = (int8_t)mode;
        }
    } else if (kind == 2) {
        flags = MBI_INTRA | MBI_I16;
        h->mbtype_flags = flags;
        h->i16mode = (mbt - 1) & 3;
        h->cbp = (((mbt - 1) >> 2) % 3) << 4 | (mbt >= 13 ? 15 : 0);
    }
    if (kind == 1 || kind == 2) {
        int ca = (h->mbA >= 0 && (c->mbf[h->mbA] & MBI_INTRA) && !(c->mbf[h->mbA] & MBI_PCM) && c->cpm[h->mbA]);
        int cb = (h->mbB >= 0 && (c->mbf[h->mbB] & MBI_INTRA) && !(c->mbf[h->mbB] & MBI_PCM) && c->cpm[h->mbB]);
        int v = 0;
        if (h->cv) { v = (int)br_ue(h->cv); if (v > 3) return -1; }
        else if (cabac_dec(k, 64 + ca + cb)) { v = 1; if (cabac_dec(k, 67)) { v = 2; if (cabac_dec(k, 67)) v = 3; } }
        h->cpmode = v; c->cpm[mb] = (uint8_t)v;
    }
    int no_sub_lt8 = 1;
    if (kind == 0) {
        /* Inter */
        int parts_mask[16]; int parts_shape[16];
        int nparts = 0;
        int sub_direct[4] = { 0, 0, 0, 0 };
        int is8x8 = 0;
        int dir16 = 0;
        if (s->type == 0) {
            if (btype == 0) { part_add(h, 0, 0, 4, 4); parts_mask[nparts] = 1; parts_shape[nparts++] = 0; }
            else if (btype == 1) { part_add(h, 0, 0, 4, 2); part_add(h, 0, 2, 4, 2); parts_mask[0] = parts_mask[1] = 1; parts_shape[0] = 1; parts_shape[1] = 2; nparts = 2; }
            else if (btype == 2) { part_add(h, 0, 0, 2, 4); part_add(h, 2, 0, 2, 4); parts_mask[0] = parts_mask[1] = 1; parts_shape[0] = 3; parts_shape[1] = 4; nparts = 2; }
            else is8x8 = 1;
        } else {
            if (btype == 0) dir16 = 1;
            else if (btype <= 3) { part_add(h, 0, 0, 4, 4); parts_mask[0] = btype; parts_shape[0] = 0; nparts = 1; }
            else if (btype == 22) is8x8 = 1;
            else {
                int t = btype - 4, p = t >> 1; int hor = !(t & 1);   /* hor: 16x8 */
                int m0 = b_pair_modes[p][0], m1 = b_pair_modes[p][1];
                if (hor) { part_add(h, 0, 0, 4, 2); part_add(h, 0, 2, 4, 2); parts_shape[0] = 1; parts_shape[1] = 2; }
                else { part_add(h, 0, 0, 2, 4); part_add(h, 2, 0, 2, 4); parts_shape[0] = 3; parts_shape[1] = 4; }
                parts_mask[0] = m0; parts_mask[1] = m1; nparts = 2;
            }
        }
        flags = 0;
        if (dir16) {
            flags |= MBI_DIRECT; c->d8[mb] = 0xF;
            int refs[2], mvp[2][2]; direct_vorbereiten(h, refs, mvp);
            for (int b8 = 0; b8 < 4; b8++) direct_8x8(h, b8, refs, mvp, 0);
            h->n_part = 0;
            if (c->sp->direct8x8) for (int b8 = 0; b8 < 4; b8++) part_add(h, (b8 & 1) * 2, (b8 >> 1) * 2, 2, 2);
            else for (int b = 0; b < 16; b++) part_add(h, b & 3, b >> 2, 1, 1);
            if (!c->sp->direct8x8) no_sub_lt8 = 0;
        } else if (!is8x8) {
            /* ref_idx, dann mvd */
            for (int l = 0; l < (s->type == 1 ? 2 : 1); l++) {
                for (int p = 0; p < nparts; p++) {
                    int x4 = h->p_part[p][0], y4 = h->p_part[p][1], pw = h->p_part[p][2], ph = h->p_part[p][3];
                    int r = -1;
                    if (parts_mask[p] & (1 << l)) r = (s->nref[l] > 1) ? ref_idx_lesen(h, l, x4, y4) : 0;
                    if (r >= s->nref[l]) return -1;
                    for (int yy = y4; yy < y4 + ph; yy += 2) for (int xx = x4; xx < x4 + pw; xx += 2) CREF(mb, l, (yy >> 1) * 2 + (xx >> 1)) = (int8_t)r;
                }
            }
            for (int l = 0; l < (s->type == 1 ? 2 : 1); l++) {
                h->cur_done = 0;
                for (int p = 0; p < nparts; p++) {
                    int x4 = h->p_part[p][0], y4 = h->p_part[p][1], pw = h->p_part[p][2], ph = h->p_part[p][3];
                    if (parts_mask[p] & (1 << l)) {
                        int r = CREF(mb, l, (y4 >> 1) * 2 + (x4 >> 1));
                        int mvp[2]; mv_pred(h, l, x4, y4, pw, r, parts_shape[p], mvp);
                        int dx = mvd_lesen(h, l, x4, y4, 0), dy_ = mvd_lesen(h, l, x4, y4, 1);
                        mv_setzen(h, l, x4, y4, pw, ph, mvp[0] + dx, mvp[1] + dy_, dx, dy_);
                    }
                    done_setzen(h, x4, y4, pw, ph);
                }
            }
        } else {
            for (int i = 0; i < 4; i++) {
                if (h->cv) {
                    int st = (int)br_ue(h->cv);
                    if (st > (s->type == 0 ? 3 : 12)) return -1;
                    h->sub_type[i] = st;
                    if (s->type == 0) { parts_shape[i] = st; parts_mask[i] = 1; if (st != 0) no_sub_lt8 = 0; }
                    else if (st == 0) { sub_direct[i] = 1; c->d8[mb] |= (uint8_t)(1 << i); parts_mask[i] = 0; parts_shape[i] = 0; if (!c->sp->direct8x8) no_sub_lt8 = 0; }
                    else { parts_mask[i] = b_part_mask[st]; parts_shape[i] = b_part_shape[st]; if (parts_shape[i] != 0) no_sub_lt8 = 0; }
                } else
                if (s->type == 0) {
                    int st = 0;
                    if (cabac_dec(k, 21)) st = 0; else if (!cabac_dec(k, 22)) st = 1; else st = cabac_dec(k, 23) ? 2 : 3;
                    h->sub_type[i] = st;
                    parts_shape[i] = st; parts_mask[i] = 1;
                    if (st != 0) no_sub_lt8 = 0;
                } else {
                    int st;
                    if (!cabac_dec(k, 36)) st = 0;
                    else if (!cabac_dec(k, 37)) st = 1 + cabac_dec(k, 39);
                    else {
                        st = 3;
                        if (cabac_dec(k, 38)) { if (cabac_dec(k, 39)) { st = 11 + cabac_dec(k, 39); goto st_fertig; } st += 4; }
                        st += 2 * cabac_dec(k, 39); st += cabac_dec(k, 39);
                    }
                st_fertig:
                    h->sub_type[i] = st;
                    if (st == 0) { sub_direct[i] = 1; c->d8[mb] |= (uint8_t)(1 << i); parts_mask[i] = 0; parts_shape[i] = 0; if (!c->sp->direct8x8) no_sub_lt8 = 0; }
                    else { parts_mask[i] = b_part_mask[st]; parts_shape[i] = b_part_shape[st]; if (parts_shape[i] != 0) no_sub_lt8 = 0; }
                }
            }
            /* Direkt-Teilbloecke zuerst belegen (benoetigen nur Makroblock-Nachbarn) */
            int refs[2] = { 0, 0 }, mvp0[2][2] = { { 0, 0 }, { 0, 0 } };
            int anydirect = sub_direct[0] | sub_direct[1] | sub_direct[2] | sub_direct[3];
            if (anydirect) { h->cur_done = 0; direct_vorbereiten(h, refs, mvp0); for (int i = 0; i < 4; i++) if (sub_direct[i]) direct_8x8(h, i, refs, mvp0, 0); }
            for (int l = 0; l < (s->type == 1 ? 2 : 1); l++) {
                for (int i = 0; i < 4; i++) {
                    if (sub_direct[i]) continue;
                    int r = -1;
                    if (parts_mask[i] & (1 << l)) r = (s->nref[l] > 1 && !h->ref0) ? ref_idx_lesen(h, l, (i & 1) * 2, (i >> 1) * 2) : 0;
                    if (r >= s->nref[l]) return -1;
                    CREF(mb, l, i) = (int8_t)r;
                }
            }
            for (int l = 0; l < (s->type == 1 ? 2 : 1); l++) {
                h->cur_done = 0;
                for (int i = 0; i < 4; i++) {
                    int x0 = (i & 1) * 2, y0 = (i >> 1) * 2;
                    if (sub_direct[i]) { done_setzen(h, x0, y0, 2, 2); continue; }
                    int sh = parts_shape[i];
                    int np = sh == 0 ? 1 : sh == 3 ? 4 : 2;
                    for (int q = 0; q < np; q++) {
                        int x4, y4, pw, ph;
                        if (sh == 0) { x4 = x0; y4 = y0; pw = 2; ph = 2; }
                        else if (sh == 1) { x4 = x0; y4 = y0 + q; pw = 2; ph = 1; }
                        else if (sh == 2) { x4 = x0 + q; y4 = y0; pw = 1; ph = 2; }
                        else { x4 = x0 + (q & 1); y4 = y0 + (q >> 1); pw = 1; ph = 1; }
                        if (parts_mask[i] & (1 << l)) {
                            int r = CREF(mb, l, i);
                            int mvp[2]; mv_pred(h, l, x4, y4, pw, r, 0, mvp);
                            int dx = mvd_lesen(h, l, x4, y4, 0), dy_ = mvd_lesen(h, l, x4, y4, 1);
                            mv_setzen(h, l, x4, y4, pw, ph, mvp[0] + dx, mvp[1] + dy_, dx, dy_);
                        }
                        done_setzen(h, x4, y4, pw, ph);
                    }
                }
            }
            /* Teilblockliste fuers MC */
            h->n_part = 0;
            for (int i = 0; i < 4; i++) {
                int x0 = (i & 1) * 2, y0 = (i >> 1) * 2;
                if (sub_direct[i]) {
                    if (c->sp->direct8x8) part_add(h, x0, y0, 2, 2); else for (int q = 0; q < 4; q++) part_add(h, x0 + (q & 1), y0 + (q >> 1), 1, 1);
                    continue;
                }
                int sh = parts_shape[i];
                if (sh == 0) part_add(h, x0, y0, 2, 2);
                else if (sh == 1) { part_add(h, x0, y0, 2, 1); part_add(h, x0, y0 + 1, 2, 1); }
                else if (sh == 2) { part_add(h, x0, y0, 1, 2); part_add(h, x0 + 1, y0, 1, 2); }
                else for (int q = 0; q < 4; q++) part_add(h, x0 + (q & 1), y0 + (q >> 1), 1, 1);
            }
        }
        if (dir16) { /* kein weiterer Aufbau */ }
    }
    /* cbp */
    if (kind != 2) {
        cbp_lesen(h);
    }
    if (kind == 0 && (h->cbp & 15) && c->pp->t8x8 && no_sub_lt8) {
        int cs = 399 + (h->mbA >= 0 && (c->mbf[h->mbA] & MBI_T8)) + (h->mbB >= 0 && (c->mbf[h->mbB] & MBI_T8));
        h->t8 = h->cv ? br_bit(h->cv) : cabac_dec(k, cs);
    }
    if (h->bad) return -1;
    if (kind == 0 && s->type == 1 && btype == 0) flags |= MBI_DIRECT;
inter_fertig:
    if (h->t8) flags |= MBI_T8;
    if (kind == 0) { /* Bewegungsdaten fertig: Referenz-Seriennummern, Vorhersage */
        refid_setzen(h);
        for (int p = 0; p < h->n_part; p++) mc_teil(h, h->p_part[p][0], h->p_part[p][1], h->p_part[p][2], h->p_part[p][3]);
    }
    c->mbf[mb] = (uint8_t)flags;
    c->cbp[mb] = (uint16_t)h->cbp;
    if (skip) { c->qpy[mb] = (int8_t)h->qp; c->mbf[mb] = (uint8_t)flags; return 0; }
    /* Quantisierung und Residuum */
    if ((h->cbp & 0x3F) || kind == 2) {
        int d;
        if (h->cv) {
            d = br_se(h->cv);
            if (d < -26 || d > 25) return -1;
        } else {
            int cs = 60 + (h->qp_delta_prev ? 1 : 0);
            int v = 0;
            if (cabac_dec(k, cs)) {
                v = 1; int ctx = 62;
                while (cabac_dec(k, ctx)) { v++; ctx = 63; if (v > 200) return -1; }
            }
            d = (v & 1) ? (v + 1) >> 1 : -(v >> 1);
        }
        h->qp_delta_prev = d != 0;
        h->qp = ((h->qp + d) % 52 + 52) % 52;
        c->qpy[mb] = (int8_t)h->qp;
        if (h->cv) { if (residuum_lesen_cavlc(h) < 0) return -1; }
        else residuum_lesen(h);
    } else {
        h->qp_delta_prev = 0;
        c->qpy[mb] = (int8_t)h->qp;
    }
    c->mbf[mb] = (uint8_t)flags;
    /* Rekonstruktion */
    if (kind == 1) {
        luma_intra_nxn(h, dy, stride);
        chroma_rekonstruieren(h, 1);
    } else if (kind == 2) {
        int aL = intra_ok(h, h->mbA), aT = intra_ok(h, h->mbB), aTL = intra_ok(h, h->mbD);
        intra16(dy, stride, h->i16mode, aL, aT, aTL);
        int16_t dcv[16]; i16_dc(h->dcy, h->qp, dcv);
        for (int blk = 0; blk < 16; blk++) {
            int bx = blkx[blk], by = blky[blk];
            int16_t* cf = h->coef + blk * 16;
            cf[0] = dcv[by * 4 + bx];
            if (NZ(h, mb, by * 4 + bx) || cf[0]) idct4_add(dy + by * 4 * stride + bx * 4, stride, cf, h->qp, 1);
        }
        chroma_rekonstruieren(h, 1);
    } else {
        if (h->cbp & 15) luma_residuum_inter(h, dy, stride);
        chroma_rekonstruieren(h, 0);
    }
    return 0;
}

/* ───────── Deblocking (8.7) ───────── */
static const uint8_t alpha_tab[52] = { 0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0, 4,4,5,6,7,8,9,10,12,13,15,17,20,22,25,28,32,36,40,45,50,56,63,71,80,90,101,113,127,144,162,182,203,226,255,255 };
static const uint8_t beta_tab[52] = { 0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0, 2,2,2,3,3,3,3,4,4,4,6,6,7,7,8,8,9,9,10,10,11,11,12,12,13,13,14,14,15,15,16,16,17,17,18,18 };
static const uint8_t tc0_tab[52][3] = {
    {0,0,0},{0,0,0},{0,0,0},{0,0,0},{0,0,0},{0,0,0},{0,0,0},{0,0,0},{0,0,0},{0,0,0},{0,0,0},{0,0,0},{0,0,0},{0,0,0},{0,0,0},{0,0,0},{0,0,0},
    {0,0,1},{0,0,1},{0,0,1},{0,0,1},{0,1,1},{0,1,1},{1,1,1},{1,1,1},{1,1,1},{1,1,1},{1,1,2},{1,1,2},{1,1,2},{1,1,2},{1,2,3},{1,2,3},
    {2,2,3},{2,2,4},{2,3,4},{2,3,4},{3,3,5},{3,4,6},{3,4,6},{4,5,7},{4,5,8},{4,6,9},{5,7,10},{6,8,11},{6,8,13},{7,10,14},{8,11,16},{9,12,18},
    {10,13,20},{11,15,23},{13,17,25} };

static void filt_luma(uint8_t* px, int across, int along, const uint8_t* bs, int alpha, int beta, int ia) {
    for (int i = 0; i < 16; i++) {
        int b = bs[i >> 2]; if (!b) continue;
        uint8_t* p = px + i * along;
        int p0 = p[-across], p1 = p[-2 * across], q0 = p[0], q1 = p[across];
        if (iabs(p0 - q0) >= alpha || iabs(p1 - p0) >= beta || iabs(q1 - q0) >= beta) continue;
        int p2 = p[-3 * across], q2 = p[2 * across];
        int ap = iabs(p2 - p0), aq = iabs(q2 - q0);
        if (b < 4) {
            int tc0 = tc0_tab[ia][b - 1], tc = tc0 + (ap < beta) + (aq < beta);
            int dl = clip3(-tc, tc, (((q0 - p0) * 4) + (p1 - q1) + 4) >> 3);
            p[-across] = clip1(p0 + dl); p[0] = clip1(q0 - dl);
            if (ap < beta) p[-2 * across] = (uint8_t)(p1 + clip3(-tc0, tc0, (p2 + ((p0 + q0 + 1) >> 1) - (p1 << 1)) >> 1));
            if (aq < beta) p[across] = (uint8_t)(q1 + clip3(-tc0, tc0, (q2 + ((p0 + q0 + 1) >> 1) - (q1 << 1)) >> 1));
        } else {
            int p3 = p[-4 * across], q3 = p[3 * across];
            if (ap < beta && iabs(p0 - q0) < ((alpha >> 2) + 2)) {
                p[-across] = (uint8_t)((p2 + 2 * p1 + 2 * p0 + 2 * q0 + q1 + 4) >> 3);
                p[-2 * across] = (uint8_t)((p2 + p1 + p0 + q0 + 2) >> 2);
                p[-3 * across] = (uint8_t)((2 * p3 + 3 * p2 + p1 + p0 + q0 + 4) >> 3);
            } else p[-across] = (uint8_t)((2 * p1 + p0 + q1 + 2) >> 2);
            if (aq < beta && iabs(p0 - q0) < ((alpha >> 2) + 2)) {
                p[0] = (uint8_t)((p1 + 2 * p0 + 2 * q0 + 2 * q1 + q2 + 4) >> 3);
                p[across] = (uint8_t)((p0 + q0 + q1 + q2 + 2) >> 2);
                p[2 * across] = (uint8_t)((2 * q3 + 3 * q2 + q1 + q0 + p0 + 4) >> 3);
            } else p[0] = (uint8_t)((2 * q1 + q0 + p1 + 2) >> 2);
        }
    }
}
static void filt_chroma(uint8_t* px, int across, int along, const uint8_t* bs, int alpha, int beta, int ia) {
    for (int i = 0; i < 8; i++) {
        int b = bs[i >> 1]; if (!b) continue;
        uint8_t* p = px + i * along;
        int p0 = p[-across], p1 = p[-2 * across], q0 = p[0], q1 = p[across];
        if (iabs(p0 - q0) >= alpha || iabs(p1 - p0) >= beta || iabs(q1 - q0) >= beta) continue;
        if (b < 4) {
            int tc = tc0_tab[ia][b - 1] + 1;
            int dl = clip3(-tc, tc, (((q0 - p0) * 4) + (p1 - q1) + 4) >> 3);
            p[-across] = clip1(p0 + dl); p[0] = clip1(q0 - dl);
        } else {
            p[-across] = (uint8_t)((2 * p1 + p0 + q1 + 2) >> 2);
            p[0] = (uint8_t)((2 * q1 + q0 + p1 + 2) >> 2);
        }
    }
}

static int bewegung_bs(struct h264_ctx* c, int mp, int bp, int mq, int bq) {
    struct frame* f = c->cur;
    int b8p = (bp >> 3) * 2 + ((bp & 3) >> 1), b8q = (bq >> 3) * 2 + ((bq & 3) >> 1);
    int pr[2] = { c->refid[((size_t)mp * 2 + 0) * 4 + b8p], c->refid[((size_t)mp * 2 + 1) * 4 + b8p] };
    int qr[2] = { c->refid[((size_t)mq * 2 + 0) * 4 + b8q], c->refid[((size_t)mq * 2 + 1) * 4 + b8q] };
    int np = (pr[0] >= 0) + (pr[1] >= 0), nq = (qr[0] >= 0) + (qr[1] >= 0);
    if (np != nq) return 1;
#define MVP(l, k) f->mv[((((size_t)mp) * 2 + (l)) * 16 + bp) * 2 + (k)]
#define MVQ(l, k) f->mv[((((size_t)mq) * 2 + (l)) * 16 + bq) * 2 + (k)]
#define DIFF(lp, lq) (iabs(MVP(lp, 0) - MVQ(lq, 0)) >= 4 || iabs(MVP(lp, 1) - MVQ(lq, 1)) >= 4)
    if (np == 1) {
        int lp = pr[0] >= 0 ? 0 : 1, lq = qr[0] >= 0 ? 0 : 1;
        if (pr[lp] != qr[lq]) return 1;
        return DIFF(lp, lq);
    }
    if (np == 0) return 0;
    if (!((pr[0] == qr[0] && pr[1] == qr[1]) || (pr[0] == qr[1] && pr[1] == qr[0]))) return 1;
    if (pr[0] != pr[1]) {
        if (pr[0] == qr[0]) return DIFF(0, 0) || DIFF(1, 1);
        return DIFF(0, 1) || DIFF(1, 0);
    }
    return (DIFF(0, 0) || DIFF(1, 1)) && (DIFF(0, 1) || DIFF(1, 0));
#undef MVP
#undef MVQ
#undef DIFF
}

static inline int nz_dbk(struct h264_ctx* c, int mb, int b) {
    const uint8_t* z = c->nz + (size_t)mb * 24;
    if (c->mbf[mb] & MBI_T8) { int q = b & ~5; return z[q] | z[q + 1] | z[q + 4] | z[q + 5]; }
    return z[b];
}
static void deblock_bild(struct h264_ctx* c) {
    struct frame* f = c->cur; int w = c->mbw;
    for (int mby = 0; mby < c->mbh; mby++) for (int mbx = 0; mbx < w; mbx++) {
        int mb = mby * w + mbx;
        if (c->sno[mb] < 0) continue;
        int idc = c->dbk[mb * 3], ao = c->dbk[mb * 3 + 1], bo = c->dbk[mb * 3 + 2];
        if (idc == 1) continue;
        int fl = mbx > 0 && !(idc == 2 && c->sno[mb - 1] != c->sno[mb]);
        int ft = mby > 0 && !(idc == 2 && c->sno[mb - w] != c->sno[mb]);
        int intra = (c->mbf[mb] & MBI_INTRA) != 0, t8 = (c->mbf[mb] & MBI_T8) != 0;
        uint8_t bsv[4][4], bsh[4][4];
        for (int dir = 0; dir < 2; dir++) {
            for (int e = 0; e < 4; e++) {
                for (int sgm = 0; sgm < 4; sgm++) {
                    int bq, bp, mp;
                    uint8_t* out = dir ? &bsh[e][sgm] : &bsv[e][sgm];
                    if (dir == 0) { bq = sgm * 4 + e; bp = e ? bq - 1 : sgm * 4 + 3; mp = e ? mb : mb - 1; }
                    else { bq = e * 4 + sgm; bp = e ? bq - 4 : 12 + sgm; mp = e ? mb : mb - w; }
                    if (e == 0 && !(dir ? ft : fl)) { *out = 0; continue; }
                    if (e && t8 && (e & 1)) { *out = 0; continue; }
                    int pintra = (c->mbf[mp] & MBI_INTRA) != 0;
                    int b;
                    if (intra || pintra) b = e ? 3 : 4;
                    else if (nz_dbk(c, mb, bq) || nz_dbk(c, mp, bp)) b = 2;
                    else b = bewegung_bs(c, mp, bp, mb, bq);
                    *out = (uint8_t)b;
                }
            }
        }
        /* Luma */
        uint8_t* yp = f->y + mby * 16 * c->stride_y + mbx * 16;
        for (int dir = 0; dir < 2; dir++) {
            for (int e = 0; e < 4; e++) {
                const uint8_t* bs = dir ? bsh[e] : bsv[e];
                if (!(bs[0] | bs[1] | bs[2] | bs[3])) continue;
                int mp = e ? mb : (dir ? mb - w : mb - 1);
                int qpav = (c->qpy[mb] + c->qpy[mp] + 1) >> 1;
                int ia = clip3(0, 51, qpav + ao), ib = clip3(0, 51, qpav + bo);
                int alpha = alpha_tab[ia], beta = beta_tab[ib];
                if (!alpha || !beta) continue;
                uint8_t* px = dir ? yp + e * 4 * c->stride_y : yp + e * 4;
                filt_luma(px, dir ? c->stride_y : 1, dir ? 1 : c->stride_y, bs, alpha, beta, ia);
            }
        }
        /* Chroma */
        for (int comp = 0; comp < 2; comp++) {
            uint8_t* cp = (comp ? f->v : f->u) + mby * 8 * c->stride_c + mbx * 8;
            for (int dir = 0; dir < 2; dir++) {
                for (int e = 0; e < 2; e++) {
                    const uint8_t* bs = dir ? bsh[e * 2] : bsv[e * 2];
                    if (!(bs[0] | bs[1] | bs[2] | bs[3])) continue;
                    int mp = e ? mb : (dir ? mb - w : mb - 1);
                    int qpp = qp_chroma(c->qpy[mp], c->pp->cqp[comp]), qpq = qp_chroma(c->qpy[mb], c->pp->cqp[comp]);
                    int qpav = (qpp + qpq + 1) >> 1;
                    int ia = clip3(0, 51, qpav + ao), ib = clip3(0, 51, qpav + bo);
                    int alpha = alpha_tab[ia], beta = beta_tab[ib];
                    if (!alpha || !beta) continue;
                    uint8_t* px = dir ? cp + e * 4 * c->stride_c : cp + e * 4;
                    filt_chroma(px, dir ? c->stride_c : 1, dir ? 1 : c->stride_c, bs, alpha, beta, ia);
                }
            }
        }
    }
}

/* ───────── Slice-Daten ───────── */
static void mb_vorbereiten(struct mbs* h, struct slice* s, int mb) {
    struct h264_ctx* c = h->c;
    h->mb = mb; h->mbx = mb % c->mbw; h->mby = mb / c->mbw;
    c->sno[mb] = (int16_t)c->slice_count;
    mb_nachbarn(h);
    c->dbk[mb * 3] = (int8_t)s->dbk_idc; c->dbk[mb * 3 + 1] = (int8_t)s->dbk_a; c->dbk[mb * 3 + 2] = (int8_t)s->dbk_b;
}
static int slice_daten(struct h264_ctx* c, struct slice* s, const uint8_t* rbsp, int n, struct br* r) {
    struct mbs* h = (struct mbs*)H_ALLOC(sizeof(struct mbs));
    if (!h) { fehler(c, H264_F_SPEICHER, "Zu wenig Arbeitsspeicher"); return -1; }
    h->c = c; h->s = s;
    h->qp = s->qp; h->qp_delta_prev = 0;
    c->slice_count++;
    int mb = s->first_mb, rc = 0;
    if (!c->pp->cabac) {
        h->brs.b = rbsp; h->brs.n = n; h->brs.pos = r->pos; h->cv = &h->brs;
        for (;;) {
            if (s->type != 2) {
                uint32_t run = br_ue(h->cv);
                for (uint32_t i = 0; i < run && mb < c->nmb; i++, mb++) {
                    mb_vorbereiten(h, s, mb); h->skip_in = 1;
                    if (mb_dekodieren(h) < 0) { rc = -1; break; }
                }
                if (rc) break;
                if (run > 0 && !br_mehr(h->cv)) break;
                if (mb >= c->nmb) break;
            }
            mb_vorbereiten(h, s, mb); h->skip_in = 0;
            if (mb_dekodieren(h) < 0) { rc = -1; break; }
            mb++;
            if (!br_mehr(h->cv) || mb >= c->nmb) break;
            if (h->cv->pos > n * 8 + 32) { rc = -1; break; }
        }
        if (rc) fehler(c, H264_F_SYNTAX, "Fehler im Videodatenstrom");
        H_FREE(h);
        return rc;
    }
    int pos = (r->pos + 7) & ~7;
    cabac_start(&h->k, rbsp, n, pos);
    cabac_ctx_init(&h->k, s->type, s->cabac_init_idc, s->qp);
    while (mb < c->nmb) {
        mb_vorbereiten(h, s, mb);
        if (mb_dekodieren(h) < 0) { rc = -1; fehler(c, H264_F_SYNTAX, "Fehler im Videodatenstrom"); break; }
        mb++;
        if (cabac_term(&h->k)) break;
        if (h->k.pos > n * 8 + 64) { rc = -1; break; }
    }
    H_FREE(h);
    return rc;
}

/* ───────── Bild abschliessen / beginnen ───────── */
static void bild_abschliessen(struct h264_ctx* c) {
    if (!c->have_pic || !c->cur) return;
    struct frame* cur = c->cur;
    deblock_bild(c);
    struct slice* s = &c->prev_sl;
    markieren(c, s);
    cur->need_out = 1;
    if (s->nal_ref_idc && !(s->mmco_n && c->flush && 0)) {
        if (c->sp->poc_type == 0) {
            int has5 = 0; for (int m = 0; m < s->mmco_n; m++) if (s->mmco_op[m] == 5) has5 = 1;
            if (has5) { c->prev_poc_msb = 0; c->prev_poc_lsb = 0; }
            else { c->prev_poc_msb = c->poc_msb; c->prev_poc_lsb = s->poc_lsb; }
        }
    }
    c->prev_fn = cur->frame_num;
    c->have_pic = 0; c->cur = 0;
}

static int frame_waehlen(struct h264_ctx* c) {
    for (int pass = 0; pass < 3; pass++) {
        for (int i = 0; i < c->nfr; i++) {
            struct frame* f = &c->fr[i];
            if (!f->is_ref && !f->need_out) { c->cur = f; return 1; }
        }
        /* Platz schaffen: aeltestes ausgabebereites Bild verwerfen, sonst aelteste Referenz */
        struct frame* k = 0;
        for (int i = 0; i < c->nfr; i++) { struct frame* f = &c->fr[i]; if (f->need_out && (!k || f->epoch < k->epoch || (f->epoch == k->epoch && f->poc < k->poc))) k = f; }
        if (k) { k->need_out = 0; continue; }
        for (int i = 0; i < c->nfr; i++) { struct frame* f = &c->fr[i]; if (f->is_ref && (!k || f->fnw < k->fnw)) k = f; }
        if (k) k->is_ref = 0;
    }
    return 0;
}

static int bild_beginnen(struct h264_ctx* c, struct slice* s) {
    struct pps* pp = &c->pps[s->pps_id]; struct sps* sp = &c->sps[pp->sps_id & 31];
    if (pp->unsupported || sp->unsupported) {
        int u = sp->unsupported ? sp->unsupported : pp->unsupported;
        fehler(c, H264_F_NICHT_UNTERSTUETZT, u_text[u]); return 0;
    }
    c->sp = sp; c->pp = pp; c->max_fn = 1 << sp->log2_max_fn;
    if (!speicher_vorbereiten(c, sp)) return 0;
    if (s->idr) {
        for (int i = 0; i < c->nfr; i++) c->fr[i].is_ref = 0;
        c->epoch++; c->flush = 1;
    }
    if (!frame_waehlen(c)) { fehler(c, H264_F_SPEICHER, "Kein freier Bildspeicher"); return 0; }
    struct frame* f = c->cur;
    int poc; poc_berechnen(c, s, &poc);
    f->poc = poc; f->frame_num = s->frame_num; f->is_ref = 0; f->longterm = 0; f->need_out = 0; f->epoch = c->epoch; f->serial = ++c->serial;
    c->have_pic = 1; c->slice_count = 0;
    memset(c->sno, 0xFF, (size_t)c->nmb * 2);
    c->prev_sl = *s;
    return 1;
}

static int neues_bild(struct h264_ctx* c, const struct slice* a, const struct slice* b) {
    if (a->frame_num != b->frame_num || a->pps_id != b->pps_id) return 1;
    if ((a->nal_ref_idc == 0) != (b->nal_ref_idc == 0)) return 1;
    if (a->idr != b->idr) return 1;
    if (a->idr && a->idr_id != b->idr_id) return 1;
    if (c->sp && c->sp->poc_type == 0 && (a->poc_lsb != b->poc_lsb || a->delta_bottom != b->delta_bottom)) return 1;
    return 0;
}

/* ───────── NAL-Verarbeitung ───────── */
static int entschuetzen(const uint8_t* d, int n, uint8_t* out) {
    int o = 0, z = 0;
    for (int i = 0; i < n; i++) {
        if (z >= 2 && d[i] == 3) { z = 0; continue; }
        out[o++] = d[i];
        z = d[i] == 0 ? z + 1 : 0;
    }
    return o;
}

int h264_nal(struct h264_ctx* c, const uint8_t* d, int n) {
    if (n < 2) return 0;
    int type = d[0] & 31, ref_idc = (d[0] >> 5) & 3;
    if (type == 7 || type == 8 || type == 1 || type == 5) {
        uint8_t* rb = (uint8_t*)H_ALLOC((size_t)n + 8);
        if (!rb) { fehler(c, H264_F_SPEICHER, "Zu wenig Arbeitsspeicher"); return 0; }
        int len = entschuetzen(d + 1, n - 1, rb);
        struct br r = { rb, len, 0 };
        if (type == 7) {
            struct sps* s = (struct sps*)H_ALLOC(sizeof *s); int id;
            if (s && sps_lesen(&r, s, &id) && id < 32) {
                /* Geaenderter SPS mitten im Strom: laufendes Bild abschliessen */
                if (c->sps[id].ok && (c->sps[id].mbw != s->mbw || c->sps[id].mbh != s->mbh)) { bild_abschliessen(c); }
                c->sps[id] = *s;
            }
            H_FREE(s);
        } else if (type == 8) {
            struct pps* p = (struct pps*)H_ALLOC(sizeof *p); int id;
            if (p && pps_lesen(&r, p, &id, c->sps) && id < 256) c->pps[id] = *p;
            H_FREE(p);
        } else {
            struct slice* s = (struct slice*)H_ALLOC(sizeof *s);
            if (!s) { H_FREE(rb); return 0; }
            int ok = slice_kopf(c, &r, type, ref_idc, s);
            if (ok) {
                if (c->have_pic && neues_bild(c, &c->prev_sl, s)) bild_abschliessen(c);
                if (!c->have_pic) { if (!bild_beginnen(c, s)) ok = 0; }
                if (ok) {
                    if (s->type != 2) referenzlisten(c, s);
                    slice_daten(c, s, rb, len, &r);
                }
            }
            H_FREE(s);
        }
        H_FREE(rb);
        return 1;
    }
    if (type == 11 || type == 10) { bild_abschliessen(c); c->flush = 1; }
    return 1;
}

int h264_avcc(struct h264_ctx* c, const uint8_t* d, int n) {
    if (n < 7 || d[0] != 1) return 0;
    c->lenfeld = (d[4] & 3) + 1;
    int p = 6, ns = d[5] & 31;
    for (int i = 0; i < ns && p + 2 <= n; i++) { int l = (d[p] << 8) | d[p + 1]; p += 2; if (p + l > n) return 0; h264_nal(c, d + p, l); p += l; }
    if (p >= n) return 1;
    int np = d[p++];
    for (int i = 0; i < np && p + 2 <= n; i++) { int l = (d[p] << 8) | d[p + 1]; p += 2; if (p + l > n) return 0; h264_nal(c, d + p, l); p += l; }
    return 1;
}

int h264_sample(struct h264_ctx* c, const uint8_t* d, int n) {
    if (c->lenfeld > 0) {
        int p = 0;
        while (p + c->lenfeld <= n) {
            uint32_t l = 0; for (int i = 0; i < c->lenfeld; i++) l = (l << 8) | d[p + i];
            p += c->lenfeld;
            if (l == 0 || p + (int)l > n) break;
            h264_nal(c, d + p, (int)l);
            p += (int)l;
        }
    } else {   /* Annex-B */
        int i = 0, start = -1;
        while (i + 3 <= n) {
            if (d[i] == 0 && d[i + 1] == 0 && d[i + 2] == 1) {
                if (start >= 0) { int e = i; while (e > start && d[e - 1] == 0) e--; h264_nal(c, d + start, e - start); }
                start = i + 3; i += 3;
            } else i++;
        }
        if (start >= 0 && start < n) h264_nal(c, d + start, n - start);
    }
    /* Bild abschliessen, sobald das Sample vollstaendig ist (ein Sample = eine Zugriffseinheit) */
    if (c->lenfeld > 0) bild_abschliessen(c);
    return 1;
}

void h264_leeren(struct h264_ctx* c) { bild_abschliessen(c); c->flush = 1; }

int h264_ausgabe(struct h264_ctx* c, struct h264_bild* out) {
    int cnt = 0, maxep = -1;
    struct frame* k = 0;
    for (int i = 0; i < c->nfr; i++) {
        struct frame* f = &c->fr[i];
        if (!f->need_out) continue;
        cnt++; if (f->epoch > maxep) maxep = f->epoch;
        if (!k || f->epoch < k->epoch || (f->epoch == k->epoch && f->poc < k->poc)) k = f;
    }
    if (!k || !c->sp) return 0;
    int depth = c->sp->has_reorder ? c->sp->reorder : (c->sp->poc_type == 2 || c->sp->profile == 66) ? 0 : MAX(c->sp->num_ref_frames, 1);
    if (!(cnt > depth || k->epoch < maxep || c->flush)) return 0;
    k->need_out = 0;
    struct sps* sp = c->sp;
    int cl = sp->crop_l * 2, cr = sp->crop_r * 2, ct = sp->crop_t * 2, cb = sp->crop_b * 2;
    out->breite = c->w - cl - cr; out->hoehe = c->h - ct - cb;
    out->y = k->y + ct * c->stride_y + cl; out->u = k->u + (ct / 2) * c->stride_c + cl / 2; out->v = k->v + (ct / 2) * c->stride_c + cl / 2;
    out->stride_y = c->stride_y; out->stride_c = c->stride_c; out->poc = k->poc; out->serial = k->serial;
    int left = 0; for (int i = 0; i < c->nfr; i++) if (c->fr[i].need_out) left++;
    if (!left) c->flush = 0;
    return 1;
}

uint32_t h264_serial(const struct h264_ctx* c) { return c->serial; }
