/*
 * Win95OS - VP9-Decoder. Eigene Umsetzung des VP9-Bitstroms; die Logik folgt libvpx (BSD-Lizenz, Copyright The WebM Project
 * Authors), damit die Ausgabe bitgenau stimmt. Tabellen, Transformationen und Intra-Vorhersage liegen in den erzeugten
 * Dateien vp9_tab.inc / vp9_data.inc / vp9_itx.inc / vp9_ipred.inc (tools/vp9/tabellen_holen.py). Siehe vp9.h fuer den Umfang.
 */
#ifdef VP9_HOST
#include <stdlib.h>
#include <string.h>
#include <stdio.h>
#include <stddef.h>
#define V_ALLOC(n) calloc(1, (n))
#define V_FREE(p)  free(p)
#else
#include "heap.h"
#include "string.h"
#include <stddef.h>
static void* v_calloc(unsigned long n) { void* p = kmalloc(n); if (p) memset(p, 0, n); return p; }
#define V_ALLOC(n) v_calloc(n)
#define V_FREE(p)  kfree(p)
#endif
#include "vp9.h"
#pragma GCC diagnostic ignored "-Wunused-function"

#define INLINE inline
#define MIN(a, b) ((a) < (b) ? (a) : (b))
#define MAX(a, b) ((a) > (b) ? (a) : (b))
#define ROUND_POWER_OF_TWO(value, n) (((value) + (1 << ((n)-1))) >> (n))
static inline int iabs(int v) { return v < 0 ? -v : v; }
static inline int clampi(int v, int lo, int hi) { return v < lo ? lo : v > hi ? hi : v; }
static inline uint8_t clip_pixel(int v) { return (uint8_t)(v < 0 ? 0 : v > 255 ? 255 : v); }

/* ───────── Aufzaehlungen ───────── */
#define BLOCK_4X4 0
#define BLOCK_4X8 1
#define BLOCK_8X4 2
#define BLOCK_8X8 3
#define BLOCK_8X16 4
#define BLOCK_16X8 5
#define BLOCK_16X16 6
#define BLOCK_16X32 7
#define BLOCK_32X16 8
#define BLOCK_32X32 9
#define BLOCK_32X64 10
#define BLOCK_64X32 11
#define BLOCK_64X64 12
#define BLOCK_SIZES 13
#define BLOCK_INVALID BLOCK_SIZES
typedef uint8_t BLOCK_SIZE;
typedef enum { PARTITION_NONE, PARTITION_HORZ, PARTITION_VERT, PARTITION_SPLIT, PARTITION_TYPES, PARTITION_INVALID = PARTITION_TYPES } PARTITION_TYPE;
typedef uint8_t TX_SIZE;
#define TX_4X4 ((TX_SIZE)0)
#define TX_8X8 ((TX_SIZE)1)
#define TX_16X16 ((TX_SIZE)2)
#define TX_32X32 ((TX_SIZE)3)
#define TX_SIZES 4
typedef enum { ONLY_4X4 = 0, ALLOW_8X8 = 1, ALLOW_16X16 = 2, ALLOW_32X32 = 3, TX_MODE_SELECT = 4, TX_MODES = 5 } TX_MODE;
typedef enum { DCT_DCT = 0, ADST_DCT = 1, DCT_ADST = 2, ADST_ADST = 3, TX_TYPES = 4 } TX_TYPE;
#define DC_PRED 0
#define V_PRED 1
#define H_PRED 2
#define D45_PRED 3
#define D135_PRED 4
#define D117_PRED 5
#define D153_PRED 6
#define D207_PRED 7
#define D63_PRED 8
#define TM_PRED 9
#define NEARESTMV 10
#define NEARMV 11
#define ZEROMV 12
#define NEWMV 13
#define MB_MODE_COUNT 14
typedef uint8_t PREDICTION_MODE;
#define INTRA_MODES 10
#define INTER_MODES 4
#define INTRA_FRAME 0
#define LAST_FRAME 1
#define GOLDEN_FRAME 2
#define ALTREF_FRAME 3
#define NO_REF_FRAME (-1)
#define MI_BLOCK_SIZE 8
#define MVREF_NEIGHBOURS 8
#define MAX_SEGMENTS 8
#define EIGHTTAP 0
#define EIGHTTAP_SMOOTH 1
#define EIGHTTAP_SHARP 2
#define BILINEAR 3
#define SWITCHABLE_FILTERS 3
#define SWITCHABLE 4
#define SINGLE_REFERENCE 0
#define COMPOUND_REFERENCE 1
#define REFERENCE_MODE_SELECT 2
#define SEG_LVL_ALT_Q 0
#define SEG_LVL_ALT_LF 1
#define SEG_LVL_REF_FRAME 2
#define SEG_LVL_SKIP 3
#define MAX_LOOP_FILTER 63
#define MAXQ 255
typedef struct position { int row; int col; } POSITION;
typedef enum { BOTH_ZERO = 0, ZERO_PLUS_PREDICTED = 1, BOTH_PREDICTED = 2, NEW_PLUS_NON_INTRA = 3, BOTH_NEW = 4,
               INTRA_PLUS_NON_INTRA = 5, BOTH_INTRA = 6, INVALID_CASE = 9 } motion_vector_context;

/* ───────── Wandlungs-Grundtypen fuer vp9_itx.inc / vp9_ipred.inc ───────── */
typedef int32_t tran_low_t;
typedef int64_t tran_high_t;
typedef int32_t tran_coef_t;
#define UNIT_QUANT_SHIFT 2
#define WRAPLOW(x) ((int32_t)(int16_t)(x))
#define dct_const_round_shift(x) ROUND_POWER_OF_TWO((x), 14)
static inline uint8_t clip_pixel_add(uint8_t dest, tran_high_t trans) { return clip_pixel((int)(dest + trans)); }

#include "vp9_tab.inc"
#include "vp9_data.inc"
#include "vp9_itx.inc"
#include "vp9_ipred.inc"

static const uint8_t partition_ctx_above[BLOCK_SIZES] = { 15, 15, 14, 14, 14, 12, 12, 12, 8, 8, 8, 0, 0 };
static const uint8_t partition_ctx_left[BLOCK_SIZES]  = { 15, 14, 15, 14, 12, 14, 12, 8, 12, 8, 0, 8, 0 };
static const uint8_t vpx_norm[256] = {
  0, 7, 6, 6, 5, 5, 5, 5, 4, 4, 4, 4, 4, 4, 4, 4, 3, 3, 3, 3, 3, 3, 3, 3, 3, 3, 3, 3, 3, 3, 3, 3,
  2, 2, 2, 2, 2, 2, 2, 2, 2, 2, 2, 2, 2, 2, 2, 2, 2, 2, 2, 2, 2, 2, 2, 2, 2, 2, 2, 2, 2, 2, 2, 2,
  1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1,
  1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1,
  0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0,
  0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0,
  0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0,
  0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0
};

/* ───────── Baeume ───────── */
typedef int8_t vpx_tree_index;
static const vpx_tree_index intra_mode_tree[18] = {
  -DC_PRED, 2, -TM_PRED, 4, -V_PRED, 6, 8, 12, -H_PRED, 10, -D135_PRED, -D117_PRED, -D45_PRED, 14, -D63_PRED, 16, -D153_PRED, -D207_PRED };
static const vpx_tree_index inter_mode_tree[6] = { -(ZEROMV - NEARESTMV), 2, -(NEARESTMV - NEARESTMV), 4, -(NEARMV - NEARESTMV), -(NEWMV - NEARESTMV) };
static const vpx_tree_index partition_tree[6] = { -PARTITION_NONE, 2, -PARTITION_HORZ, 4, -PARTITION_VERT, -PARTITION_SPLIT };
static const vpx_tree_index switchable_interp_tree[4] = { -EIGHTTAP, 2, -EIGHTTAP_SMOOTH, -EIGHTTAP_SHARP };
static const vpx_tree_index segment_tree[14] = { 2, 4, 6, 8, 10, 12, 0, -1, -2, -3, -4, -5, -6, -7 };
static const vpx_tree_index mv_joint_tree[6] = { 0, 2, -1, 4, -2, -3 };
static const vpx_tree_index mv_class_tree[20] = { -0, 2, -1, 4, 6, 8, -2, -3, 10, 12, -4, -5, -6, 14, 16, 18, -7, -8, -9, -10 };
static const vpx_tree_index mv_class0_tree[2] = { -0, -1 };
static const vpx_tree_index mv_fp_tree[6] = { -0, 2, -1, 4, -2, -3 };

/* ───────── Wahrscheinlichkeiten und Zaehler ───────── */
typedef struct {
    uint8_t sign, classes[10], class0[1], bits[10], class0_fp[2][3], fp[3], class0_hp, hp;
} nmv_component;
typedef struct { uint8_t joints[3]; nmv_component comps[2]; } nmv_context;
static const nmv_context default_nmv_context = {
  { 32, 64, 96 },
  { { 128, { 224, 144, 192, 168, 192, 176, 192, 198, 198, 245 }, { 216 }, { 136, 140, 148, 160, 176, 192, 224, 234, 234, 240 },
      { { 128, 128, 64 }, { 96, 112, 64 } }, { 64, 96, 64 }, 160, 128 },
    { 128, { 216, 128, 176, 160, 176, 176, 192, 198, 198, 208 }, { 208 }, { 136, 140, 148, 160, 176, 192, 224, 234, 234, 240 },
      { { 128, 128, 64 }, { 96, 112, 64 } }, { 64, 96, 64 }, 160, 128 } },
};
typedef struct {
    uint8_t y_mode_prob[4][9], uv_mode_prob[10][9], partition_prob[16][3];
    uint8_t coef_probs[4][2][2][6][6][3];
    uint8_t switchable_interp_prob[4][2], inter_mode_probs[7][3], intra_inter_prob[4], comp_inter_prob[5], single_ref_prob[5][2], comp_ref_prob[5];
    struct { uint8_t p32x32[2][3], p16x16[2][2], p8x8[2][1]; } tx_probs;
    uint8_t skip_probs[3];
    nmv_context nmvc;
    int initialized;
} FRAME_CONTEXT;
typedef struct {
    unsigned sign[2], classes[11], class0[2], bits[10][2], class0_fp[2][4], fp[4], class0_hp[2], hp[2];
} nmv_component_counts;
typedef struct { unsigned joints[4]; nmv_component_counts comps[2]; } nmv_context_counts;
typedef struct {
    unsigned y_mode[4][10], uv_mode[10][10], partition[16][4];
    unsigned coef[4][2][2][6][6][4];
    unsigned eob_branch[4][2][2][6][6];
    unsigned switchable_interp[4][3], inter_mode[7][4], intra_inter[4][2], comp_inter[5][2], single_ref[5][2][2], comp_ref[5][2];
    struct { unsigned p32x32[2][4], p16x16[2][3], p8x8[2][2]; } tx;
    unsigned skip[3][2];
    nmv_context_counts mv;
} FRAME_COUNTS;
static const uint8_t default_tx32[2][3] = { { 3, 136, 37 }, { 5, 52, 13 } };
static const uint8_t default_tx16[2][2] = { { 20, 152 }, { 15, 101 } };
static const uint8_t default_tx8[2][1] = { { 100 }, { 66 } };

/* ───────── Bitleser: Kopf (rb) und Bool-Decoder (br) ───────── */
struct rb { const uint8_t* b; int n; int pos; int err; };
static int rb_bit(struct rb* r) {
    int by = r->pos >> 3;
    if (by >= r->n) { r->err = 1; return 0; }
    int v = (r->b[by] >> (7 - (r->pos & 7))) & 1; r->pos++; return v;
}
static int rb_lit(struct rb* r, int bits) { int v = 0; while (bits--) v = (v << 1) | rb_bit(r); return v; }
static int rb_slit(struct rb* r, int bits) { int v = rb_lit(r, bits); return rb_bit(r) ? -v : v; }

struct br { const uint8_t* buf; const uint8_t* end; uint64_t value; int count; unsigned range; };
static void br_fill(struct br* r) {
    int shift = 64 - 8 - (r->count + 8);
    while (shift >= 0) {
        if (r->buf >= r->end) { r->count += 0x40000000; break; }
        r->count += 8; r->value |= (uint64_t)*r->buf++ << shift; shift -= 8;
    }
}
static inline int br_read(struct br* r, int prob) {
    unsigned split = (r->range * (unsigned)prob + (256 - (unsigned)prob)) >> 8;
    if (r->count < 0) br_fill(r);
    uint64_t big = (uint64_t)split << 56;
    int bit;
    if (r->value >= big) { r->range -= split; r->value -= big; bit = 1; } else { r->range = split; bit = 0; }
    int sh = vpx_norm[r->range];
    r->range <<= sh; r->value <<= sh; r->count -= sh;
    return bit;
}
static int br_init(struct br* r, const uint8_t* p, int n) {
    r->buf = p; r->end = p + n; r->value = 0; r->count = -8; r->range = 255;
    br_fill(r);
    return br_read(r, 128) != 0;   /* Markerbit muss 0 sein */
}
static inline int br_bit(struct br* r) { return br_read(r, 128); }
static int br_lit(struct br* r, int bits) { int z = 0; for (int b = bits - 1; b >= 0; b--) z |= br_bit(r) << b; return z; }
static inline int br_tree(struct br* r, const vpx_tree_index* tree, const uint8_t* probs) {
    int i = 0;
    while ((i = tree[i + br_read(r, probs[i >> 1])]) > 0) {}
    return -i;
}

/* ───────── Datenstrukturen ───────── */
typedef struct { int16_t row, col; } MV;
typedef union { uint32_t as_int; MV as_mv; } int_mv;
typedef struct { uint8_t as_mode; int_mv as_mv[2]; } b_mode_info;
typedef struct MODE_INFO {
    uint8_t sb_type, mode, tx_size;
    int8_t skip, segment_id, seg_id_predicted;
    uint8_t uv_mode, interp_filter;
    int8_t ref_frame[2];
    int_mv mv[2];
    b_mode_info bmi[4];
} MODE_INFO;
typedef struct { int8_t ref_frame[2]; int_mv mv[2]; } MV_REF;

struct segmentation {
    uint8_t enabled, update_map, update_data, abs_delta, temporal_update;
    uint8_t tree_probs[7], pred_probs[3];
    int16_t feature_data[MAX_SEGMENTS][4];
    uint32_t feature_mask[MAX_SEGMENTS];
};
static inline int segfeature_active(const struct segmentation* s, int id, int f) { return s->enabled && (s->feature_mask[id] & (1u << f)); }

struct loopfilter {
    int filter_level, sharpness_level, last_sharpness_level;
    uint8_t mode_ref_delta_enabled, mode_ref_delta_update;
    int8_t ref_deltas[4], mode_deltas[2];
    uint8_t lfthr_lim[MAX_LOOP_FILTER + 1], lfthr_mblim[MAX_LOOP_FILTER + 1], lfthr_hev[MAX_LOOP_FILTER + 1];
    uint8_t lvl[MAX_SEGMENTS][4][2];
};

typedef struct {
    uint64_t left_y[TX_SIZES], above_y[TX_SIZES], int_4x4_y;
    uint16_t left_uv[TX_SIZES], above_uv[TX_SIZES], int_4x4_uv;
    uint8_t lfl_y[64];
} LOOP_FILTER_MASK;

#define VP9_NFB 12
struct fbuf {
    uint8_t* mem; uint8_t* p[3]; int stride[3];
    int w, h;                   /* sichtbare Groesse (Luma) */
    int ref;                    /* Zaehler: Referenzplaetze + Ausgabe */
    uint32_t serial;
};
#define VP9_OUTQ 4

struct vp9_ctx {
    int err; const char* errtext;
    int need_resync;
    /* Bildspeicher */
    struct fbuf fb[VP9_NFB];
    int ref_map[8];             /* Index in fb[] oder -1 */
    int new_fb;
    int frame_refs[3];          /* fb-Index fuer LAST/GOLDEN/ALTREF */
    int outq[VP9_OUTQ], outn; int out_held;
    uint32_t serial;
    /* Kopfdaten */
    int profile, show_existing_frame, frame_type, last_frame_type, show_frame, last_show_frame, error_res, intra_only, last_intra_only;
    int reset_frame_context, refresh_frame_flags, refresh_frame_context, frame_parallel, frame_context_idx;
    int width, height, last_width, last_height, mi_cols, mi_rows, sb_cols, sb_rows, mi_stride;
    int ref_frame_sign_bias[4], allow_hp, interp_filter;
    int base_qindex, y_dc_delta_q, uv_dc_delta_q, uv_ac_delta_q, lossless;
    int tx_mode, reference_mode, comp_fixed_ref, comp_var_ref[2];
    int log2_tile_cols, log2_tile_rows;
    int use_prev_frame_mvs;
    int16_t y_dequant[MAX_SEGMENTS][2], uv_dequant[MAX_SEGMENTS][2];
    struct segmentation seg;
    struct loopfilter lf;
    FRAME_CONTEXT fc, frame_contexts[4];
    FRAME_COUNTS counts;
    /* Modus-Info */
    MODE_INFO* mip; MODE_INFO** grid; int mi_alloc;
    MV_REF* mvs[2]; int mvcur;
    uint8_t* segmap[2]; int segcur;     /* segmap[segcur] = aktuelle, segmap[!segcur] = vorige */
    uint8_t* above_ctx[3]; int8_t* above_seg;
    /* Arbeitszustand eines Blocks (xd) */
    struct br br;
    MODE_INFO** xmi; MODE_INFO *left_mi, *above_mi;
    int mi_row, mi_col, tile_col_start, tile_col_end;
    int mb_to_left_edge, mb_to_right_edge, mb_to_top_edge, mb_to_bottom_edge;
    int max_blocks_wide, max_blocks_high;
    int n4_w[3], n4_h[3], n4_wl[3];
    uint8_t* a_ctx[3]; uint8_t* l_ctx_p[3];
    uint8_t left_ctx[3][16]; int8_t left_seg[8];
    int bmode_wl, bmode_hl;
    int counting;
    int corrupted;
    uint8_t* dst[3];
    tran_low_t dq[32 * 32], tmp[32 * 32];
    uint8_t mcbuf[72 * 72], predtmp[64 * 135];
    LOOP_FILTER_MASK* lfm;
};
#define SETERR(d, code, txt) do { if (!(d)->err) { (d)->err = (code); (d)->errtext = (txt); } } while (0)

static inline int is_inter_block(const MODE_INFO* m) { return m->ref_frame[0] > INTRA_FRAME; }
static inline int has_second_ref(const MODE_INFO* m) { return m->ref_frame[1] > INTRA_FRAME; }
static inline int use_mv_hp(const MV* ref) { return iabs(ref->row) < 64 && iabs(ref->col) < 64; }
static inline int get_unsigned_bits(unsigned n) { int b = 0; while (n) { b++; n >>= 1; } return b; }

#include "vp9_ctx.inc"

/* ───────── Wahrscheinlichkeiten: Vorgaben, Differenz-Aktualisierung, Anpassung ───────── */
static void default_coef_probs(FRAME_CONTEXT* fc) {
    memcpy(fc->coef_probs[0], vp9_coef_4x4, sizeof fc->coef_probs[0]);
    memcpy(fc->coef_probs[1], vp9_coef_8x8, sizeof fc->coef_probs[1]);
    memcpy(fc->coef_probs[2], vp9_coef_16x16, sizeof fc->coef_probs[2]);
    memcpy(fc->coef_probs[3], vp9_coef_32x32, sizeof fc->coef_probs[3]);
}
static void init_mode_probs(FRAME_CONTEXT* fc) {
    memcpy(fc->uv_mode_prob, vp9_if_uv, sizeof fc->uv_mode_prob);
    memcpy(fc->y_mode_prob, vp9_if_y, sizeof fc->y_mode_prob);
    memcpy(fc->switchable_interp_prob, vp9_interp, sizeof fc->switchable_interp_prob);
    memcpy(fc->partition_prob, vp9_partition, sizeof fc->partition_prob);
    memcpy(fc->intra_inter_prob, vp9_intra_inter, sizeof fc->intra_inter_prob);
    memcpy(fc->comp_inter_prob, vp9_comp_inter, sizeof fc->comp_inter_prob);
    memcpy(fc->comp_ref_prob, vp9_comp_ref, sizeof fc->comp_ref_prob);
    memcpy(fc->single_ref_prob, vp9_single_ref, sizeof fc->single_ref_prob);
    memcpy(fc->tx_probs.p32x32, default_tx32, sizeof default_tx32);
    memcpy(fc->tx_probs.p16x16, default_tx16, sizeof default_tx16);
    memcpy(fc->tx_probs.p8x8, default_tx8, sizeof default_tx8);
    memcpy(fc->skip_probs, vp9_skip, sizeof fc->skip_probs);
    memcpy(fc->inter_mode_probs, vp9_inter_mode, sizeof fc->inter_mode_probs);
}

static int inv_recenter_nonneg(int v, int m) {
    if (v > 2 * m) return v;
    return (v & 1) ? m - ((v + 1) >> 1) : m + (v >> 1);
}
static int decode_uniform(struct br* r) {
    const int l = 8, m = (1 << l) - 191;
    const int v = br_lit(r, l - 1);
    return v < m ? v : (v << 1) - m + br_bit(r);
}
static int inv_remap_prob(int v, int m) {
    if (v > 253) v = 253;
    v = inv_map_table[v];
    m--;
    if ((m << 1) <= 255) return 1 + inv_recenter_nonneg(v, m);
    return 255 - inv_recenter_nonneg(v, 255 - 1 - m);
}
static int decode_term_subexp(struct br* r) {
    if (!br_bit(r)) return br_lit(r, 4);
    if (!br_bit(r)) return br_lit(r, 4) + 16;
    if (!br_bit(r)) return br_lit(r, 5) + 32;
    return decode_uniform(r) + 64;
}
static void diff_update_prob(struct br* r, uint8_t* p) {
    if (br_read(r, 252)) { int delp = decode_term_subexp(r); *p = (uint8_t)inv_remap_prob(delp, *p); }
}

static inline uint8_t get_prob(unsigned num, unsigned den) {
    int p = (int)(((uint64_t)num * 256 + (den >> 1)) / den);
    int cl = p | ((255 - p) >> 23) | (p == 0);
    return (uint8_t)cl;
}
static inline uint8_t get_binary_prob(unsigned n0, unsigned n1) {
    unsigned den = n0 + n1;
    if (den == 0) return 128u;
    return get_prob(n0, den);
}
static inline uint8_t weighted_prob(int p1, int p2, int factor) { return (uint8_t)ROUND_POWER_OF_TWO(p1 * (256 - factor) + p2 * factor, 8); }
static inline uint8_t merge_probs(uint8_t pre, const unsigned ct[2], unsigned count_sat, unsigned max_update_factor) {
    const uint8_t prob = get_binary_prob(ct[0], ct[1]);
    const unsigned count = MIN(ct[0] + ct[1], count_sat);
    const unsigned factor = max_update_factor * count / count_sat;
    return weighted_prob(pre, prob, (int)factor);
}
static const int count_to_update_factor[21] = { 0, 6, 12, 19, 25, 32, 38, 44, 51, 57, 64, 70, 76, 83, 89, 96, 102, 108, 115, 121, 128 };
static inline uint8_t mode_mv_merge_probs(uint8_t pre, const unsigned ct[2]) {
    unsigned den = ct[0] + ct[1];
    if (den == 0) return pre;
    unsigned count = MIN(den, 20u);
    return weighted_prob(pre, get_prob(ct[0], den), count_to_update_factor[count]);
}
static unsigned tree_merge_impl(unsigned i, const vpx_tree_index* tree, const uint8_t* pre, const unsigned* counts, uint8_t* probs) {
    const int l = tree[i];
    const unsigned lc = (l <= 0) ? counts[-l] : tree_merge_impl((unsigned)l, tree, pre, counts, probs);
    const int r = tree[i + 1];
    const unsigned rc = (r <= 0) ? counts[-r] : tree_merge_impl((unsigned)r, tree, pre, counts, probs);
    const unsigned ct[2] = { lc, rc };
    probs[i >> 1] = mode_mv_merge_probs(pre[i >> 1], ct);
    return lc + rc;
}
static void tree_merge_probs(const vpx_tree_index* tree, const uint8_t* pre, const unsigned* counts, uint8_t* probs) { tree_merge_impl(0, tree, pre, counts, probs); }

static void adapt_coef_probs(struct vp9_ctx* d, int tx, unsigned count_sat, unsigned update_factor) {
    const FRAME_CONTEXT* pre_fc = &d->frame_contexts[d->frame_context_idx];
    for (int i = 0; i < 2; i++) for (int j = 0; j < 2; j++) for (int k = 0; k < 6; k++)
        for (int l = 0; l < (k == 0 ? 3 : 6); l++) {
            const unsigned* cnt = d->counts.coef[tx][i][j][k][l];
            const unsigned n0 = cnt[0], n1 = cnt[1], n2 = cnt[2], neob = cnt[3];
            const unsigned br2[3][2] = { { neob, d->counts.eob_branch[tx][i][j][k][l] - neob }, { n0, n1 + n2 }, { n1, n2 } };
            for (int m = 0; m < 3; m++)
                d->fc.coef_probs[tx][i][j][k][l][m] = merge_probs(pre_fc->coef_probs[tx][i][j][k][l][m], br2[m], count_sat, update_factor);
        }
}
static int frame_is_intra_only(const struct vp9_ctx* d) { return d->frame_type == 0 || d->intra_only; }
static void adapt_all_coef_probs(struct vp9_ctx* d) {
    unsigned count_sat, update_factor;
    if (frame_is_intra_only(d)) { update_factor = 112; count_sat = 24; }
    else if (d->last_frame_type == 0) { update_factor = 128; count_sat = 24; }
    else { update_factor = 112; count_sat = 24; }
    for (int t = 0; t < 4; t++) adapt_coef_probs(d, t, count_sat, update_factor);
}
static void adapt_mode_probs(struct vp9_ctx* d) {
    FRAME_CONTEXT* fc = &d->fc;
    const FRAME_CONTEXT* pre = &d->frame_contexts[d->frame_context_idx];
    const FRAME_COUNTS* c = &d->counts;
    for (int i = 0; i < 4; i++) fc->intra_inter_prob[i] = mode_mv_merge_probs(pre->intra_inter_prob[i], c->intra_inter[i]);
    for (int i = 0; i < 5; i++) fc->comp_inter_prob[i] = mode_mv_merge_probs(pre->comp_inter_prob[i], c->comp_inter[i]);
    for (int i = 0; i < 5; i++) fc->comp_ref_prob[i] = mode_mv_merge_probs(pre->comp_ref_prob[i], c->comp_ref[i]);
    for (int i = 0; i < 5; i++) for (int j = 0; j < 2; j++) fc->single_ref_prob[i][j] = mode_mv_merge_probs(pre->single_ref_prob[i][j], c->single_ref[i][j]);
    for (int i = 0; i < 7; i++) tree_merge_probs(inter_mode_tree, pre->inter_mode_probs[i], c->inter_mode[i], fc->inter_mode_probs[i]);
    for (int i = 0; i < 4; i++) tree_merge_probs(intra_mode_tree, pre->y_mode_prob[i], c->y_mode[i], fc->y_mode_prob[i]);
    for (int i = 0; i < 10; i++) tree_merge_probs(intra_mode_tree, pre->uv_mode_prob[i], c->uv_mode[i], fc->uv_mode_prob[i]);
    for (int i = 0; i < 16; i++) tree_merge_probs(partition_tree, pre->partition_prob[i], c->partition[i], fc->partition_prob[i]);
    if (d->interp_filter == SWITCHABLE)
        for (int i = 0; i < 4; i++) tree_merge_probs(switchable_interp_tree, pre->switchable_interp_prob[i], c->switchable_interp[i], fc->switchable_interp_prob[i]);
    if (d->tx_mode == TX_MODE_SELECT) {
        for (int i = 0; i < 2; i++) {
            unsigned b8[1][2], b16[2][2], b32[3][2];
            const unsigned* t8 = c->tx.p8x8[i]; const unsigned* t16 = c->tx.p16x16[i]; const unsigned* t32 = c->tx.p32x32[i];
            b8[0][0] = t8[0]; b8[0][1] = t8[1];
            fc->tx_probs.p8x8[i][0] = mode_mv_merge_probs(pre->tx_probs.p8x8[i][0], b8[0]);
            b16[0][0] = t16[0]; b16[0][1] = t16[1] + t16[2]; b16[1][0] = t16[1]; b16[1][1] = t16[2];
            for (int j = 0; j < 2; j++) fc->tx_probs.p16x16[i][j] = mode_mv_merge_probs(pre->tx_probs.p16x16[i][j], b16[j]);
            b32[0][0] = t32[0]; b32[0][1] = t32[1] + t32[2] + t32[3]; b32[1][0] = t32[1]; b32[1][1] = t32[2] + t32[3];
            b32[2][0] = t32[2]; b32[2][1] = t32[3];
            for (int j = 0; j < 3; j++) fc->tx_probs.p32x32[i][j] = mode_mv_merge_probs(pre->tx_probs.p32x32[i][j], b32[j]);
        }
    }
    for (int i = 0; i < 3; i++) fc->skip_probs[i] = mode_mv_merge_probs(pre->skip_probs[i], c->skip[i]);
}
static void adapt_mv_probs(struct vp9_ctx* d, int allow_hp) {
    nmv_context* fc = &d->fc.nmvc;
    const nmv_context* pre = &d->frame_contexts[d->frame_context_idx].nmvc;
    const nmv_context_counts* c = &d->counts.mv;
    tree_merge_probs(mv_joint_tree, pre->joints, c->joints, fc->joints);
    for (int i = 0; i < 2; i++) {
        nmv_component* comp = &fc->comps[i];
        const nmv_component* pc = &pre->comps[i];
        const nmv_component_counts* cc = &c->comps[i];
        comp->sign = mode_mv_merge_probs(pc->sign, cc->sign);
        tree_merge_probs(mv_class_tree, pc->classes, cc->classes, comp->classes);
        tree_merge_probs(mv_class0_tree, pc->class0, cc->class0, comp->class0);
        for (int j = 0; j < 10; j++) comp->bits[j] = mode_mv_merge_probs(pc->bits[j], cc->bits[j]);
        for (int j = 0; j < 2; j++) tree_merge_probs(mv_fp_tree, pc->class0_fp[j], cc->class0_fp[j], comp->class0_fp[j]);
        tree_merge_probs(mv_fp_tree, pc->fp, cc->fp, comp->fp);
        if (allow_hp) {
            comp->class0_hp = mode_mv_merge_probs(pc->class0_hp, cc->class0_hp);
            comp->hp = mode_mv_merge_probs(pc->hp, cc->hp);
        }
    }
}

/* ───────── Bildspeicher ───────── */
static void fb_free_mem(struct fbuf* f) { if (f->mem) V_FREE(f->mem); f->mem = 0; f->p[0] = f->p[1] = f->p[2] = 0; }
static int fb_alloc(struct fbuf* f, int w, int h) {
    int aw = (w + 63) & ~63, ah = (h + 63) & ~63;
    size_t ys = (size_t)aw * ah, cs = (size_t)(aw / 2) * (ah / 2);
    fb_free_mem(f);
    f->mem = (uint8_t*)V_ALLOC(ys + 2 * cs + 256);
    if (!f->mem) return 0;
    f->p[0] = f->mem; f->p[1] = f->mem + ys; f->p[2] = f->mem + ys + cs;
    f->stride[0] = aw; f->stride[1] = f->stride[2] = aw / 2;
    f->w = w; f->h = h;
    return 1;
}
static int fb_get_free(struct vp9_ctx* d) {
    for (int i = 0; i < VP9_NFB; i++) if (d->fb[i].ref == 0) return i;
    return -1;
}
static void fb_release(struct vp9_ctx* d, int i) { if (i >= 0 && d->fb[i].ref > 0) d->fb[i].ref--; }

static void free_context_buffers(struct vp9_ctx* d) {
    if (d->mip) { V_FREE(d->mip); d->mip = 0; }
    if (d->grid) { V_FREE(d->grid); d->grid = 0; }
    for (int i = 0; i < 2; i++) { if (d->mvs[i]) V_FREE(d->mvs[i]); d->mvs[i] = 0; if (d->segmap[i]) V_FREE(d->segmap[i]); d->segmap[i] = 0; }
    for (int i = 0; i < 3; i++) { if (d->above_ctx[i]) V_FREE(d->above_ctx[i]); d->above_ctx[i] = 0; }
    if (d->above_seg) { V_FREE(d->above_seg); d->above_seg = 0; }
}
static int alloc_context_buffers(struct vp9_ctx* d, int w, int h) {
    free_context_buffers(d);
    d->mi_cols = (w + 7) >> 3; d->mi_rows = (h + 7) >> 3;
    d->sb_cols = (d->mi_cols + 7) >> 3; d->sb_rows = (d->mi_rows + 7) >> 3;
    d->mi_stride = d->mi_cols + 8;
    size_t n = (size_t)d->mi_stride * (d->mi_rows + 1);
    d->mip = (MODE_INFO*)V_ALLOC(n * sizeof(MODE_INFO));
    d->grid = (MODE_INFO**)V_ALLOC(n * sizeof(MODE_INFO*));
    size_t nm = (size_t)d->mi_cols * d->mi_rows;
    for (int i = 0; i < 2; i++) { d->mvs[i] = (MV_REF*)V_ALLOC(nm * sizeof(MV_REF)); d->segmap[i] = (uint8_t*)V_ALLOC(nm); }
    size_t ac = (size_t)d->sb_cols * 8 * 2 + 16;
    for (int i = 0; i < 3; i++) d->above_ctx[i] = (uint8_t*)V_ALLOC(ac);
    d->above_seg = (int8_t*)V_ALLOC((size_t)d->sb_cols * 8 + 16);
    if (!d->mip || !d->grid || !d->mvs[0] || !d->mvs[1] || !d->segmap[0] || !d->segmap[1] || !d->above_ctx[0] || !d->above_ctx[1] || !d->above_ctx[2] || !d->above_seg) {
        free_context_buffers(d); return 0;
    }
    return 1;
}

/* ───────── Kopfdaten ───────── */
static void setup_past_independence(struct vp9_ctx* d) {
    struct loopfilter* lf = &d->lf;
    memset(d->seg.feature_data, 0, sizeof d->seg.feature_data);
    memset(d->seg.feature_mask, 0, sizeof d->seg.feature_mask);
    d->seg.abs_delta = 0;
    size_t nm = (size_t)d->mi_cols * d->mi_rows;
    if (d->segmap[0]) { memset(d->segmap[0], 0, nm); memset(d->segmap[1], 0, nm); }
    lf->mode_ref_delta_enabled = 1; lf->mode_ref_delta_update = 1;
    lf->ref_deltas[0] = 1; lf->ref_deltas[1] = 0; lf->ref_deltas[2] = -1; lf->ref_deltas[3] = -1;
    lf->mode_deltas[0] = lf->mode_deltas[1] = 0;
    lf->last_sharpness_level = -1;
    default_coef_probs(&d->fc);
    init_mode_probs(&d->fc);
    d->fc.nmvc = default_nmv_context;
    d->fc.initialized = 1;
    if (d->frame_type == 0 || d->error_res || d->reset_frame_context == 3) {
        for (int i = 0; i < 4; i++) d->frame_contexts[i] = d->fc;
    } else if (d->reset_frame_context == 2) {
        d->frame_contexts[d->frame_context_idx] = d->fc;
    }
    memset(d->ref_frame_sign_bias, 0, sizeof d->ref_frame_sign_bias);
    d->frame_context_idx = 0;
}

static void setup_segmentation(struct vp9_ctx* d, struct rb* rb) {
    struct segmentation* seg = &d->seg;
    seg->update_map = 0; seg->update_data = 0;
    seg->enabled = (uint8_t)rb_bit(rb);
    if (!seg->enabled) return;
    seg->update_map = (uint8_t)rb_bit(rb);
    if (seg->update_map) {
        for (int i = 0; i < 7; i++) seg->tree_probs[i] = rb_bit(rb) ? (uint8_t)rb_lit(rb, 8) : 255;
        seg->temporal_update = (uint8_t)rb_bit(rb);
        if (seg->temporal_update) { for (int i = 0; i < 3; i++) seg->pred_probs[i] = rb_bit(rb) ? (uint8_t)rb_lit(rb, 8) : 255; }
        else for (int i = 0; i < 3; i++) seg->pred_probs[i] = 255;
    }
    seg->update_data = (uint8_t)rb_bit(rb);
    if (seg->update_data) {
        static const int dmax[4] = { 255, 63, 3, 0 };
        static const int dsigned[4] = { 1, 1, 0, 0 };
        seg->abs_delta = (uint8_t)rb_bit(rb);
        memset(seg->feature_data, 0, sizeof seg->feature_data);
        memset(seg->feature_mask, 0, sizeof seg->feature_mask);
        for (int i = 0; i < MAX_SEGMENTS; i++)
            for (int j = 0; j < 4; j++) {
                int data = 0;
                if (rb_bit(rb)) {
                    seg->feature_mask[i] |= 1u << j;
                    data = rb_lit(rb, get_unsigned_bits((unsigned)dmax[j]));
                    if (data > dmax[j]) data = dmax[j];
                    if (dsigned[j]) data = rb_bit(rb) ? -data : data;
                }
                seg->feature_data[i][j] = (int16_t)data;
            }
    }
}
static void setup_loopfilter(struct vp9_ctx* d, struct rb* rb) {
    struct loopfilter* lf = &d->lf;
    lf->filter_level = rb_lit(rb, 6);
    lf->sharpness_level = rb_lit(rb, 3);
    lf->mode_ref_delta_update = 0;
    lf->mode_ref_delta_enabled = (uint8_t)rb_bit(rb);
    if (lf->mode_ref_delta_enabled) {
        lf->mode_ref_delta_update = (uint8_t)rb_bit(rb);
        if (lf->mode_ref_delta_update) {
            for (int i = 0; i < 4; i++) if (rb_bit(rb)) lf->ref_deltas[i] = (int8_t)rb_slit(rb, 6);
            for (int i = 0; i < 2; i++) if (rb_bit(rb)) lf->mode_deltas[i] = (int8_t)rb_slit(rb, 6);
        }
    }
}
static int read_delta_q(struct rb* rb) { return rb_bit(rb) ? rb_slit(rb, 4) : 0; }
static int get_qindex(const struct segmentation* seg, int id, int base) {
    if (segfeature_active(seg, id, SEG_LVL_ALT_Q)) {
        int data = seg->feature_data[id][SEG_LVL_ALT_Q];
        return clampi(seg->abs_delta ? data : base + data, 0, MAXQ);
    }
    return base;
}
static void setup_quantization(struct vp9_ctx* d, struct rb* rb) {
    d->base_qindex = rb_lit(rb, 8);
    d->y_dc_delta_q = read_delta_q(rb);
    d->uv_dc_delta_q = read_delta_q(rb);
    d->uv_ac_delta_q = read_delta_q(rb);
    d->lossless = d->base_qindex == 0 && d->y_dc_delta_q == 0 && d->uv_dc_delta_q == 0 && d->uv_ac_delta_q == 0;
}
static void setup_segmentation_dequant(struct vp9_ctx* d) {
    for (int i = 0; i < (d->seg.enabled ? MAX_SEGMENTS : 1); i++) {
        int q = d->seg.enabled ? get_qindex(&d->seg, i, d->base_qindex) : d->base_qindex;
        d->y_dequant[i][0] = vp9_dc_q[clampi(q + d->y_dc_delta_q, 0, MAXQ)];
        d->y_dequant[i][1] = vp9_ac_q[clampi(q, 0, MAXQ)];
        d->uv_dequant[i][0] = vp9_dc_q[clampi(q + d->uv_dc_delta_q, 0, MAXQ)];
        d->uv_dequant[i][1] = vp9_ac_q[clampi(q + d->uv_ac_delta_q, 0, MAXQ)];
    }
}
static void setup_tile_info(struct vp9_ctx* d, struct rb* rb) {
    int sb64 = (d->mi_cols + 7) >> 3, minl = 0, maxl = 1;
    while ((64 << minl) < sb64) minl++;
    while ((sb64 >> maxl) >= 4) maxl++;
    maxl--;
    int max_ones = maxl - minl;
    d->log2_tile_cols = minl;
    while (max_ones-- > 0 && rb_bit(rb)) d->log2_tile_cols++;
    d->log2_tile_rows = rb_bit(rb);
    if (d->log2_tile_rows) d->log2_tile_rows += rb_bit(rb);
}

/* Liest den unkomprimierten Kopf. Rueckgabe: Groesse der komprimierten Kopfdaten, 0 = show_existing_frame, -1 = Fehler. */
static int read_uncompressed_header(struct vp9_ctx* d, const uint8_t* data, int n, int* hdr_bytes) {
    struct rb rbv = { data, n, 0, 0 }, *rb = &rbv;
    d->last_frame_type = d->frame_type;
    d->last_intra_only = d->intra_only;
    if (rb_lit(rb, 2) != 2) { SETERR(d, VP9_F_SYNTAX, "VP9: ungueltige Bildkennung"); return -1; }
    int profile = rb_bit(rb); profile |= rb_bit(rb) << 1;
    if (profile > 2) profile += rb_bit(rb);
    if (profile != 0) { SETERR(d, VP9_F_NICHT_UNTERSTUETZT, "VP9: nur Profil 0 (8 Bit, 4:2:0) wird unterstuetzt"); return -1; }
    d->show_existing_frame = rb_bit(rb);
    if (d->show_existing_frame) {
        int idx = d->ref_map[rb_lit(rb, 3)];
        if (idx < 0 || d->fb[idx].ref < 1) { SETERR(d, VP9_F_SYNTAX, "VP9: show_existing_frame ohne Bild"); return -1; }
        d->new_fb = idx; d->fb[idx].ref++;
        d->refresh_frame_flags = 0; d->lf.filter_level = 0; d->show_frame = 1;
        *hdr_bytes = (rb->pos + 7) >> 3;
        return 0;
    }
    d->frame_type = rb_bit(rb);
    d->show_frame = rb_bit(rb);
    d->error_res = rb_bit(rb);
    int w = d->width, h = d->height;
    if (d->frame_type == 0) {
        if (rb_lit(rb, 8) != 0x49 || rb_lit(rb, 8) != 0x83 || rb_lit(rb, 8) != 0x42) { SETERR(d, VP9_F_SYNTAX, "VP9: ungueltiger Synchronisationscode"); return -1; }
        int cs = rb_lit(rb, 3);
        if (cs != 7) rb_bit(rb);      /* color_range */
        else { SETERR(d, VP9_F_NICHT_UNTERSTUETZT, "VP9: 4:4:4 wird nicht unterstuetzt"); return -1; }
        d->refresh_frame_flags = 0xFF; d->intra_only = 0;
        w = rb_lit(rb, 16) + 1; h = rb_lit(rb, 16) + 1;
        if (rb_bit(rb)) { rb_lit(rb, 16); rb_lit(rb, 16); }
        d->need_resync = 0;
    } else {
        d->intra_only = d->show_frame ? 0 : rb_bit(rb);
        d->reset_frame_context = d->error_res ? 0 : rb_lit(rb, 2);
        if (d->intra_only) {
            if (rb_lit(rb, 8) != 0x49 || rb_lit(rb, 8) != 0x83 || rb_lit(rb, 8) != 0x42) { SETERR(d, VP9_F_SYNTAX, "VP9: ungueltiger Synchronisationscode"); return -1; }
            d->refresh_frame_flags = rb_lit(rb, 8);
            w = rb_lit(rb, 16) + 1; h = rb_lit(rb, 16) + 1;
            if (rb_bit(rb)) { rb_lit(rb, 16); rb_lit(rb, 16); }
            d->need_resync = 0;
        } else if (!d->need_resync) {
            d->refresh_frame_flags = rb_lit(rb, 8);
            for (int i = 0; i < 3; i++) {
                int ref = rb_lit(rb, 3);
                int idx = d->ref_map[ref];
                if (idx < 0) { SETERR(d, VP9_F_SYNTAX, "VP9: ungueltiger Referenzbildindex"); return -1; }
                d->frame_refs[i] = idx;
                d->ref_frame_sign_bias[LAST_FRAME + i] = rb_bit(rb);
            }
            int found = 0;
            for (int i = 0; i < 3; i++) {
                if (rb_bit(rb)) { w = d->fb[d->frame_refs[i]].w; h = d->fb[d->frame_refs[i]].h; found = 1; break; }
            }
            if (!found) { w = rb_lit(rb, 16) + 1; h = rb_lit(rb, 16) + 1; }
            if (rb_bit(rb)) { rb_lit(rb, 16); rb_lit(rb, 16); }
            d->allow_hp = rb_bit(rb);
            if (rb_bit(rb)) d->interp_filter = SWITCHABLE;
            else { static const int lit2f[4] = { EIGHTTAP_SMOOTH, EIGHTTAP, EIGHTTAP_SHARP, BILINEAR }; d->interp_filter = lit2f[rb_lit(rb, 2)]; }
        }
    }
    if (d->need_resync) { SETERR(d, VP9_F_SYNTAX, "VP9: Schluesselbild erforderlich"); return -1; }
    if (rb->err) { SETERR(d, VP9_F_SYNTAX, "VP9: Kopf abgeschnitten"); return -1; }
    if (w <= 0 || h <= 0 || w > 8192 || h > 8192) { SETERR(d, VP9_F_NICHT_UNTERSTUETZT, "VP9: Bildgroesse nicht unterstuetzt"); return -1; }
    if (w != d->width || h != d->height || !d->mip) {
        if (!alloc_context_buffers(d, w, h)) { SETERR(d, VP9_F_SPEICHER, "VP9: zu wenig Speicher"); return -1; }
        d->width = w; d->height = h;
    }
    /* neues Bild */
    d->new_fb = fb_get_free(d);
    if (d->new_fb < 0) { SETERR(d, VP9_F_SPEICHER, "VP9: kein freier Bildspeicher"); return -1; }
    {
        struct fbuf* f = &d->fb[d->new_fb];
        if (!f->mem || f->w != w || f->h != h) { if (!fb_alloc(f, w, h)) { SETERR(d, VP9_F_SPEICHER, "VP9: zu wenig Speicher"); return -1; } }
        f->ref = 1;
    }
    if (!d->error_res) {
        d->refresh_frame_context = rb_bit(rb);
        d->frame_parallel = rb_bit(rb);
    } else { d->refresh_frame_context = 0; d->frame_parallel = 1; }
    memset(&d->counts, 0, sizeof d->counts);
    d->frame_context_idx = rb_lit(rb, 2);
    if (frame_is_intra_only(d) || d->error_res) setup_past_independence(d);
    setup_loopfilter(d, rb);
    setup_quantization(d, rb);
    setup_segmentation(d, rb);
    setup_segmentation_dequant(d);
    setup_tile_info(d, rb);
    int sz = rb_lit(rb, 16);
    if (rb->err || sz == 0) { SETERR(d, VP9_F_SYNTAX, "VP9: ungueltige Kopflaenge"); return -1; }
    *hdr_bytes = (rb->pos + 7) >> 3;
    return sz;
}

static void read_coef_probs_common(uint8_t (*cp)[2][6][6][3], struct br* r) {
    if (br_bit(r))
        for (int i = 0; i < 2; i++) for (int j = 0; j < 2; j++) for (int k = 0; k < 6; k++)
            for (int l = 0; l < (k == 0 ? 3 : 6); l++) for (int m = 0; m < 3; m++) diff_update_prob(r, &cp[i][j][k][l][m]);
}
static void update_mv_probs(uint8_t* p, int n, struct br* r) {
    for (int i = 0; i < n; i++) if (br_read(r, 252)) p[i] = (uint8_t)((br_lit(r, 7) << 1) | 1);
}
static int read_compressed_header(struct vp9_ctx* d, const uint8_t* data, int size) {
    struct br r;
    FRAME_CONTEXT* fc = &d->fc;
    if (br_init(&r, data, size)) return 1;
    if (d->lossless) d->tx_mode = ONLY_4X4;
    else { d->tx_mode = br_lit(&r, 2); if (d->tx_mode == ALLOW_32X32) d->tx_mode += br_bit(&r); }
    if (d->tx_mode == TX_MODE_SELECT) {
        for (int i = 0; i < 2; i++) for (int j = 0; j < 1; j++) diff_update_prob(&r, &fc->tx_probs.p8x8[i][j]);
        for (int i = 0; i < 2; i++) for (int j = 0; j < 2; j++) diff_update_prob(&r, &fc->tx_probs.p16x16[i][j]);
        for (int i = 0; i < 2; i++) for (int j = 0; j < 3; j++) diff_update_prob(&r, &fc->tx_probs.p32x32[i][j]);
    }
    {
        int maxtx = tx_mode_to_biggest_tx_size[d->tx_mode];
        for (int t = 0; t <= maxtx; t++) read_coef_probs_common(fc->coef_probs[t], &r);
    }
    for (int k = 0; k < 3; k++) diff_update_prob(&r, &fc->skip_probs[k]);
    if (!frame_is_intra_only(d)) {
        nmv_context* nmvc = &fc->nmvc;
        for (int i = 0; i < 7; i++) for (int j = 0; j < 3; j++) diff_update_prob(&r, &fc->inter_mode_probs[i][j]);
        if (d->interp_filter == SWITCHABLE)
            for (int j = 0; j < 4; j++) for (int i = 0; i < 2; i++) diff_update_prob(&r, &fc->switchable_interp_prob[j][i]);
        for (int i = 0; i < 4; i++) diff_update_prob(&r, &fc->intra_inter_prob[i]);
        if (vp9_compound_reference_allowed(d)) {
            d->reference_mode = br_bit(&r) ? (br_bit(&r) ? REFERENCE_MODE_SELECT : COMPOUND_REFERENCE) : SINGLE_REFERENCE;
        } else d->reference_mode = SINGLE_REFERENCE;
        if (d->reference_mode != SINGLE_REFERENCE) vp9_setup_compound_reference_mode(d);
        if (d->reference_mode == REFERENCE_MODE_SELECT) for (int i = 0; i < 5; i++) diff_update_prob(&r, &fc->comp_inter_prob[i]);
        if (d->reference_mode != COMPOUND_REFERENCE)
            for (int i = 0; i < 5; i++) { diff_update_prob(&r, &fc->single_ref_prob[i][0]); diff_update_prob(&r, &fc->single_ref_prob[i][1]); }
        if (d->reference_mode != SINGLE_REFERENCE) for (int i = 0; i < 5; i++) diff_update_prob(&r, &fc->comp_ref_prob[i]);
        for (int j = 0; j < 4; j++) for (int i = 0; i < 9; i++) diff_update_prob(&r, &fc->y_mode_prob[j][i]);
        for (int j = 0; j < 16; j++) for (int i = 0; i < 3; i++) diff_update_prob(&r, &fc->partition_prob[j][i]);
        update_mv_probs(nmvc->joints, 3, &r);
        for (int i = 0; i < 2; i++) {
            nmv_component* c = &nmvc->comps[i];
            update_mv_probs(&c->sign, 1, &r);
            update_mv_probs(c->classes, 10, &r);
            update_mv_probs(c->class0, 1, &r);
            update_mv_probs(c->bits, 10, &r);
        }
        for (int i = 0; i < 2; i++) {
            nmv_component* c = &nmvc->comps[i];
            for (int j = 0; j < 2; j++) update_mv_probs(c->class0_fp[j], 3, &r);
            update_mv_probs(c->fp, 3, &r);
        }
        if (d->allow_hp)
            for (int i = 0; i < 2; i++) { update_mv_probs(&nmvc->comps[i].class0_hp, 1, &r); update_mv_probs(&nmvc->comps[i].hp, 1, &r); }
    }
    return 0;
}

/* ───────── Rueck-Transformation ───────── */
typedef void (*tx1d_fn)(const tran_low_t*, tran_low_t*);
static void inv_transform_add(struct vp9_ctx* d, uint8_t* dst, int stride, int tx, int type, int eob) {
    tran_low_t* in = d->dq;
    int n = 4 << tx;
    if (d->lossless) { vp9_iwht4x4_add(in, dst, stride); }
    else if (type == DCT_DCT && eob == 1) {
        tran_low_t o = WRAPLOW(dct_const_round_shift((tran_high_t)in[0] * cospi_16_64));
        o = WRAPLOW(dct_const_round_shift((tran_high_t)o * cospi_16_64));
        int a = ROUND_POWER_OF_TWO(o, tx == 0 ? 4 : tx == 1 ? 5 : 6);
        for (int y = 0; y < n; y++, dst += stride) for (int x = 0; x < n; x++) dst[x] = clip_pixel_add(dst[x], a);
    } else {
        static const tx1d_fn idct_[4] = { idct4_c, idct8_c, idct16_c, idct32_c };
        static const tx1d_fn iadst_[3] = { iadst4_c, iadst8_c, iadst16_c };
        tx1d_fn rows = idct_[tx], cols = idct_[tx];
        if (tx < 3) {
            if (type == ADST_DCT) cols = iadst_[tx];
            else if (type == DCT_ADST) rows = iadst_[tx];
            else if (type == ADST_ADST) rows = cols = iadst_[tx];
        }
        tran_low_t* out = d->tmp;
        tran_low_t ti[32], to[32];
        for (int i = 0; i < n; i++) {
            const tran_low_t* r = in + i * n;
            tran_low_t any = 0;
            for (int j = 0; j < n; j++) any |= r[j];
            if (any) rows(r, out + i * n); else memset(out + i * n, 0, sizeof(tran_low_t) * n);
        }
        int sh = tx == 0 ? 4 : tx == 1 ? 5 : 6;
        for (int i = 0; i < n; i++) {
            for (int j = 0; j < n; j++) ti[j] = out[j * n + i];
            cols(ti, to);
            for (int j = 0; j < n; j++) dst[j * stride + i] = clip_pixel_add(dst[j * stride + i], ROUND_POWER_OF_TWO(to[j], sh));
        }
    }
    /* Koeffizienten wieder loeschen */
    if (eob == 1) in[0] = 0;
    else if (type == DCT_DCT && tx <= TX_16X16 && eob <= 10 && !d->lossless) memset(in, 0, 4 * (4 << tx) * sizeof(in[0]));
    else if (tx == TX_32X32 && eob <= 34) memset(in, 0, 256 * sizeof(in[0]));
    else memset(in, 0, (16 << (tx << 1)) * sizeof(in[0]));
}

/* ───────── Koeffizienten ───────── */
static const uint8_t cat1_prob[1] = { 159 }, cat2_prob[2] = { 165, 145 }, cat3_prob[3] = { 173, 148, 140 },
    cat4_prob[4] = { 176, 155, 140, 135 }, cat5_prob[5] = { 180, 157, 141, 134, 130 },
    cat6_prob[14] = { 254, 254, 254, 252, 249, 243, 230, 196, 177, 153, 140, 133, 130, 129 };
static inline int read_coeff(struct br* r, const uint8_t* probs, int n) {
    int v = 0;
    for (int i = 0; i < n; i++) v = (v << 1) | br_read(r, probs[i]);
    return v;
}
static int decode_coefs(struct vp9_ctx* d, const MODE_INFO* mi, int type, int tx, const int16_t* dq, int ctx,
                        const int16_t* scan, const int16_t* nb) {
    struct br* r = &d->br;
    const int max_eob = 16 << (tx << 1);
    const int ref = is_inter_block(mi);
    const uint8_t(*coef_probs)[6][3] = d->fc.coef_probs[tx][type][ref];
    unsigned(*coef_counts)[6][4] = d->counts.coef[tx][type][ref];
    unsigned(*eob_branch)[6] = d->counts.eob_branch[tx][type][ref];
    const int counting = d->counting;
    uint8_t token_cache[32 * 32];
    const uint8_t* band_translate = tx == TX_4X4 ? vp9_band_4x4 : vp9_band_8x8plus;
    const int dq_shift = tx == TX_32X32;
    tran_low_t* dqcoeff = d->dq;
    int c = 0, band, v;
    int dqv = dq[0];
    const uint8_t* prob;
    while (c < max_eob) {
        int val = -1;
        band = *band_translate++;
        prob = coef_probs[band][ctx];
        if (counting) ++eob_branch[band][ctx];
        if (!br_read(r, prob[0])) { if (counting) ++coef_counts[band][ctx][3]; break; }
        while (!br_read(r, prob[1])) {
            if (counting) ++coef_counts[band][ctx][0];
            dqv = dq[1];
            token_cache[scan[c]] = 0;
            ++c;
            if (c >= max_eob) return c;
            ctx = (1 + token_cache[nb[2 * c]] + token_cache[nb[2 * c + 1]]) >> 1;
            band = *band_translate++;
            prob = coef_probs[band][ctx];
        }
        if (br_read(r, prob[2])) {
            const uint8_t* p = vp9_pareto8[prob[2] - 1];
            if (counting) ++coef_counts[band][ctx][2];
            if (br_read(r, p[0])) {
                if (br_read(r, p[3])) {
                    token_cache[scan[c]] = 5;
                    if (br_read(r, p[5])) {
                        if (br_read(r, p[7])) val = 67 + read_coeff(r, cat6_prob, 14);
                        else val = 35 + read_coeff(r, cat5_prob, 5);
                    } else if (br_read(r, p[6])) val = 19 + read_coeff(r, cat4_prob, 4);
                    else val = 11 + read_coeff(r, cat3_prob, 3);
                } else {
                    token_cache[scan[c]] = 4;
                    if (br_read(r, p[4])) val = 7 + read_coeff(r, cat2_prob, 2);
                    else val = 5 + read_coeff(r, cat1_prob, 1);
                }
                v = (int)(((int64_t)val * dqv) >> dq_shift);
            } else {
                if (br_read(r, p[1])) {
                    token_cache[scan[c]] = 3;
                    v = ((3 + br_read(r, p[2])) * dqv) >> dq_shift;
                } else {
                    token_cache[scan[c]] = 2;
                    v = (2 * dqv) >> dq_shift;
                }
            }
        } else {
            if (counting) ++coef_counts[band][ctx][1];
            token_cache[scan[c]] = 1;
            v = dqv >> dq_shift;
        }
        dqcoeff[scan[c]] = br_read(r, 128) ? -v : v;
        ++c;
        ctx = (1 + token_cache[nb[2 * c]] + token_cache[nb[2 * c + 1]]) >> 1;
        dqv = dq[1];
    }
    return c;
}

struct scan_order { const int16_t *scan, *nb; };
static struct scan_order get_scan(int tx, int type) {
    struct scan_order s;
    switch (tx) {
    case 0:
        if (type == ADST_DCT) { s.scan = vp9_row_scan_4x4; s.nb = vp9_row_scan_4x4_nb; }
        else if (type == DCT_ADST) { s.scan = vp9_col_scan_4x4; s.nb = vp9_col_scan_4x4_nb; }
        else { s.scan = vp9_default_scan_4x4; s.nb = vp9_default_scan_4x4_nb; }
        break;
    case 1:
        if (type == ADST_DCT) { s.scan = vp9_row_scan_8x8; s.nb = vp9_row_scan_8x8_nb; }
        else if (type == DCT_ADST) { s.scan = vp9_col_scan_8x8; s.nb = vp9_col_scan_8x8_nb; }
        else { s.scan = vp9_default_scan_8x8; s.nb = vp9_default_scan_8x8_nb; }
        break;
    case 2:
        if (type == ADST_DCT) { s.scan = vp9_row_scan_16x16; s.nb = vp9_row_scan_16x16_nb; }
        else if (type == DCT_ADST) { s.scan = vp9_col_scan_16x16; s.nb = vp9_col_scan_16x16_nb; }
        else { s.scan = vp9_default_scan_16x16; s.nb = vp9_default_scan_16x16_nb; }
        break;
    default: s.scan = vp9_default_scan_32x32; s.nb = vp9_default_scan_32x32_nb; break;
    }
    return s;
}
/* x, y in 4er-Einheiten innerhalb des Blocks der Ebene */
static int decode_block_tokens(struct vp9_ctx* d, const MODE_INFO* mi, int plane, struct scan_order sc, int x, int y, int tx) {
    uint8_t* a = d->a_ctx[plane] + x;
    uint8_t* l = d->l_ctx_p[plane] + y;
    int n = 1 << tx, ctx = 0, na = n, nl = n;
    const int16_t* dq = plane ? d->uv_dequant[mi->segment_id] : d->y_dequant[mi->segment_id];
    int any_a = 0, any_l = 0;
    for (int i = 0; i < n; i++) { any_a |= a[i]; any_l |= l[i]; }
    ctx = (any_a != 0) + (any_l != 0);
    if (d->max_blocks_wide && x + n > d->max_blocks_wide) na = d->max_blocks_wide - x;
    if (d->max_blocks_high && y + n > d->max_blocks_high) nl = d->max_blocks_high - y;
    int eob = decode_coefs(d, mi, plane > 0, tx, dq, ctx, sc.scan, sc.nb);
    for (int i = 0; i < n; i++) { a[i] = (uint8_t)(i < na && eob > 0); l[i] = (uint8_t)(i < nl && eob > 0); }
    return eob;
}

/* ───────── Modus-Info ───────── */
static inline int segdata(const struct vp9_ctx* d, int id, int f) { return d->seg.feature_data[id][f]; }

static int left_block_mode(const MODE_INFO* cur, const MODE_INFO* left, int b) {
    if (b == 0 || b == 2) {
        if (!left || is_inter_block(left)) return DC_PRED;
        return left->sb_type < BLOCK_8X8 ? left->bmi[b + 1].as_mode : left->mode;
    }
    return cur->bmi[b - 1].as_mode;
}
static int above_block_mode(const MODE_INFO* cur, const MODE_INFO* above, int b) {
    if (b == 0 || b == 1) {
        if (!above || is_inter_block(above)) return DC_PRED;
        return above->sb_type < BLOCK_8X8 ? above->bmi[b + 2].as_mode : above->mode;
    }
    return cur->bmi[b - 2].as_mode;
}
static const uint8_t* kf_y_probs(const MODE_INFO* mi, const MODE_INFO* above, const MODE_INFO* left, int b) {
    return vp9_kf_y_mode[above_block_mode(mi, above, b)][left_block_mode(mi, left, b)];
}

static int read_selected_tx_size(struct vp9_ctx* d, const MODE_INFO* mi, int max_tx) {
    struct br* r = &d->br;
    int max_tx_size = max_tx, has_above = d->above_mi != 0, has_left = d->left_mi != 0;
    int above_ctx = (has_above && !d->above_mi->skip) ? (int)d->above_mi->tx_size : max_tx_size;
    int left_ctx = (has_left && !d->left_mi->skip) ? (int)d->left_mi->tx_size : max_tx_size;
    if (!has_left) left_ctx = above_ctx;
    if (!has_above) above_ctx = left_ctx;
    int ctx = (above_ctx + left_ctx) > max_tx_size;
    const uint8_t* p;
    unsigned* cnt;
    switch (max_tx) {
    case TX_8X8: p = d->fc.tx_probs.p8x8[ctx]; cnt = d->counts.tx.p8x8[ctx]; break;
    case TX_16X16: p = d->fc.tx_probs.p16x16[ctx]; cnt = d->counts.tx.p16x16[ctx]; break;
    default: p = d->fc.tx_probs.p32x32[ctx]; cnt = d->counts.tx.p32x32[ctx]; break;
    }
    int tx = br_read(r, p[0]);
    if (tx != TX_4X4 && max_tx >= TX_16X16) {
        tx += br_read(r, p[1]);
        if (tx != TX_8X8 && max_tx >= TX_32X32) tx += br_read(r, p[2]);
    }
    if (d->counting) ++cnt[tx];
    (void)mi;
    return tx;
}
static int read_tx_size(struct vp9_ctx* d, const MODE_INFO* mi, int allow_select) {
    int bsize = mi->sb_type, max_tx = max_txsize_lookup[bsize];
    if (allow_select && d->tx_mode == TX_MODE_SELECT && bsize >= BLOCK_8X8) return read_selected_tx_size(d, mi, max_tx);
    return MIN(max_tx, tx_mode_to_biggest_tx_size[d->tx_mode]);
}

static int read_skip(struct vp9_ctx* d, int segment_id) {
    if (segfeature_active(&d->seg, segment_id, SEG_LVL_SKIP)) return 1;
    int ctx = (d->above_mi ? d->above_mi->skip : 0) + (d->left_mi ? d->left_mi->skip : 0);
    int skip = br_read(&d->br, d->fc.skip_probs[ctx]);
    if (d->counting) ++d->counts.skip[ctx][skip];
    return skip;
}

static int dec_get_segment_id(const struct vp9_ctx* d, const uint8_t* ids, int off, int x_mis, int y_mis) {
    int s = 255;
    for (int y = 0; y < y_mis; y++) for (int x = 0; x < x_mis; x++) s = MIN(s, ids[off + y * d->mi_cols + x]);
    return s;
}
static void set_segment_id(struct vp9_ctx* d, int off, int x_mis, int y_mis, int id) {
    uint8_t* cur = d->segmap[d->segcur];
    for (int y = 0; y < y_mis; y++) for (int x = 0; x < x_mis; x++) cur[off + y * d->mi_cols + x] = (uint8_t)id;
}
static void copy_segment_id(const struct vp9_ctx* d, int off, int x_mis, int y_mis) {
    const uint8_t* last = d->segmap[!d->segcur];
    uint8_t* cur = d->segmap[d->segcur];
    for (int y = 0; y < y_mis; y++) for (int x = 0; x < x_mis; x++) cur[off + y * d->mi_cols + x] = last[off + y * d->mi_cols + x];
}
static int read_intra_segment_id(struct vp9_ctx* d, int off, int x_mis, int y_mis) {
    if (!d->seg.enabled) return 0;
    if (!d->seg.update_map) { copy_segment_id(d, off, x_mis, y_mis); return 0; }
    int id = br_tree(&d->br, segment_tree, d->seg.tree_probs);
    set_segment_id(d, off, x_mis, y_mis, id);
    return id;
}
static int read_inter_segment_id(struct vp9_ctx* d, MODE_INFO* mi, int mi_row, int mi_col, int x_mis, int y_mis) {
    struct segmentation* seg = &d->seg;
    int off = mi_row * d->mi_cols + mi_col, pred, id;
    if (!seg->enabled) return 0;
    pred = dec_get_segment_id(d, d->segmap[!d->segcur], off, x_mis, y_mis);
    if (!seg->update_map) { copy_segment_id(d, off, x_mis, y_mis); return pred; }
    if (seg->temporal_update) {
        int ctx = (d->above_mi ? d->above_mi->seg_id_predicted : 0) + (d->left_mi ? d->left_mi->seg_id_predicted : 0);
        mi->seg_id_predicted = (int8_t)br_read(&d->br, seg->pred_probs[ctx]);
        id = mi->seg_id_predicted ? pred : br_tree(&d->br, segment_tree, seg->tree_probs);
    } else id = br_tree(&d->br, segment_tree, seg->tree_probs);
    set_segment_id(d, off, x_mis, y_mis, id);
    return id;
}

static void read_intra_frame_mode_info(struct vp9_ctx* d, MODE_INFO* mi, int mi_row, int mi_col, int x_mis, int y_mis) {
    struct br* r = &d->br;
    const MODE_INFO *above = d->above_mi, *left = d->left_mi;
    int bsize = mi->sb_type;
    mi->segment_id = (int8_t)read_intra_segment_id(d, mi_row * d->mi_cols + mi_col, x_mis, y_mis);
    mi->skip = (int8_t)read_skip(d, mi->segment_id);
    mi->tx_size = (uint8_t)read_tx_size(d, mi, 1);
    mi->ref_frame[0] = INTRA_FRAME; mi->ref_frame[1] = NO_REF_FRAME;
    switch (bsize) {
    case BLOCK_4X4:
        for (int i = 0; i < 4; i++) mi->bmi[i].as_mode = (uint8_t)br_tree(r, intra_mode_tree, kf_y_probs(mi, above, left, i));
        mi->mode = mi->bmi[3].as_mode;
        break;
    case BLOCK_4X8:
        mi->bmi[0].as_mode = mi->bmi[2].as_mode = (uint8_t)br_tree(r, intra_mode_tree, kf_y_probs(mi, above, left, 0));
        mi->bmi[1].as_mode = mi->bmi[3].as_mode = mi->mode = (uint8_t)br_tree(r, intra_mode_tree, kf_y_probs(mi, above, left, 1));
        break;
    case BLOCK_8X4:
        mi->bmi[0].as_mode = mi->bmi[1].as_mode = (uint8_t)br_tree(r, intra_mode_tree, kf_y_probs(mi, above, left, 0));
        mi->bmi[2].as_mode = mi->bmi[3].as_mode = mi->mode = (uint8_t)br_tree(r, intra_mode_tree, kf_y_probs(mi, above, left, 2));
        break;
    default:
        mi->mode = (uint8_t)br_tree(r, intra_mode_tree, kf_y_probs(mi, above, left, 0));
    }
    mi->uv_mode = (uint8_t)br_tree(r, intra_mode_tree, vp9_kf_uv_mode[mi->mode]);
}

/* Bewegungsvektoren */
static int mv_class_of(int z, int* offset) {
    int c;
    if (z >= 2 * 4096) c = 10;
    else { int t = z >> 3; c = 0; while (t > 1) { t >>= 1; c++; } }
    *offset = z - (c ? 2 << (c + 2) : 0);
    return c;
}
static void inc_mv_component(int v, nmv_component_counts* cc) {
    int s = v < 0, z = (s ? -v : v) - 1, o;
    cc->sign[s]++;
    int c = mv_class_of(z, &o);
    cc->classes[c]++;
    int dd = o >> 3, f = (o >> 1) & 3, e = o & 1;
    if (c == 0) { cc->class0[dd]++; cc->class0_fp[dd][f]++; cc->class0_hp[e]++; }
    else {
        int b = c;   /* c + CLASS0_BITS - 1 */
        for (int i = 0; i < b; i++) cc->bits[i][(dd >> i) & 1]++;
        cc->fp[f]++; cc->hp[e]++;
    }
}
static int read_mv_component(struct br* r, const nmv_component* mc, int usehp) {
    int mag, dd, fr, hp;
    int sign = br_read(r, mc->sign);
    int mv_class = br_tree(r, mv_class_tree, mc->classes);
    int class0 = mv_class == 0;
    if (class0) { dd = br_read(r, mc->class0[0]); mag = 0; }
    else {
        int n = mv_class;
        dd = 0;
        for (int i = 0; i < n; i++) dd |= br_read(r, mc->bits[i]) << i;
        mag = 2 << (mv_class + 2);
    }
    fr = br_tree(r, mv_fp_tree, class0 ? mc->class0_fp[dd] : mc->fp);
    hp = usehp ? br_read(r, class0 ? mc->class0_hp : mc->hp) : 1;
    mag += ((dd << 3) | (fr << 1) | hp) + 1;
    return sign ? -mag : mag;
}
static void read_mv(struct vp9_ctx* d, MV* mv, const MV* ref) {
    struct br* r = &d->br;
    int joint = br_tree(r, mv_joint_tree, d->fc.nmvc.joints);
    int use_hp = d->allow_hp && use_mv_hp(ref);
    MV diff = { 0, 0 };
    if (joint == 2 || joint == 3) diff.row = (int16_t)read_mv_component(r, &d->fc.nmvc.comps[0], use_hp);
    if (joint == 1 || joint == 3) diff.col = (int16_t)read_mv_component(r, &d->fc.nmvc.comps[1], use_hp);
    if (d->counting) {
        int j = diff.row == 0 ? (diff.col == 0 ? 0 : 1) : (diff.col == 0 ? 2 : 3);
        d->counts.mv.joints[j]++;
        if (j == 2 || j == 3) inc_mv_component(diff.row, &d->counts.mv.comps[0]);
        if (j == 1 || j == 3) inc_mv_component(diff.col, &d->counts.mv.comps[1]);
    }
    mv->row = (int16_t)(ref->row + diff.row);
    mv->col = (int16_t)(ref->col + diff.col);
}

static void read_ref_frames(struct vp9_ctx* d, int segment_id, int8_t ref_frame[2]) {
    struct br* r = &d->br;
    FRAME_CONTEXT* fc = &d->fc;
    if (segfeature_active(&d->seg, segment_id, SEG_LVL_REF_FRAME)) {
        ref_frame[0] = (int8_t)segdata(d, segment_id, SEG_LVL_REF_FRAME);
        ref_frame[1] = NO_REF_FRAME;
        return;
    }
    int mode;
    if (d->reference_mode == REFERENCE_MODE_SELECT) {
        int ctx = vp9_get_reference_mode_context(d, d);
        mode = br_read(r, fc->comp_inter_prob[ctx]);
        if (d->counting) ++d->counts.comp_inter[ctx][mode];
    } else mode = d->reference_mode;
    if (mode == COMPOUND_REFERENCE) {
        int idx = d->ref_frame_sign_bias[d->comp_fixed_ref];
        int ctx = vp9_get_pred_context_comp_ref_p(d, d);
        int bit = br_read(r, fc->comp_ref_prob[ctx]);
        if (d->counting) ++d->counts.comp_ref[ctx][bit];
        ref_frame[idx] = (int8_t)d->comp_fixed_ref;
        ref_frame[!idx] = (int8_t)d->comp_var_ref[bit];
    } else {
        int ctx0 = vp9_get_pred_context_single_ref_p1(d);
        int bit0 = br_read(r, fc->single_ref_prob[ctx0][0]);
        if (d->counting) ++d->counts.single_ref[ctx0][0][bit0];
        if (bit0) {
            int ctx1 = vp9_get_pred_context_single_ref_p2(d);
            int bit1 = br_read(r, fc->single_ref_prob[ctx1][1]);
            if (d->counting) ++d->counts.single_ref[ctx1][1][bit1];
            ref_frame[0] = bit1 ? ALTREF_FRAME : GOLDEN_FRAME;
        } else ref_frame[0] = LAST_FRAME;
        ref_frame[1] = NO_REF_FRAME;
    }
}

static void read_intra_block_mode_info(struct vp9_ctx* d, MODE_INFO* mi) {
    struct br* r = &d->br;
    FRAME_CONTEXT* fc = &d->fc;
    int bsize = mi->sb_type, m;
#define RD_Y(g) (m = br_tree(r, intra_mode_tree, fc->y_mode_prob[g]), (d->counting ? (void)++d->counts.y_mode[g][m] : (void)0), m)
    switch (bsize) {
    case BLOCK_4X4:
        for (int i = 0; i < 4; i++) mi->bmi[i].as_mode = (uint8_t)RD_Y(0);
        mi->mode = mi->bmi[3].as_mode;
        break;
    case BLOCK_4X8:
        mi->bmi[0].as_mode = mi->bmi[2].as_mode = (uint8_t)RD_Y(0);
        mi->bmi[1].as_mode = mi->bmi[3].as_mode = mi->mode = (uint8_t)RD_Y(0);
        break;
    case BLOCK_8X4:
        mi->bmi[0].as_mode = mi->bmi[1].as_mode = (uint8_t)RD_Y(0);
        mi->bmi[2].as_mode = mi->bmi[3].as_mode = mi->mode = (uint8_t)RD_Y(0);
        break;
    default: mi->mode = (uint8_t)RD_Y(size_group_lookup[bsize]);
    }
#undef RD_Y
    m = br_tree(r, intra_mode_tree, fc->uv_mode_prob[mi->mode]);
    if (d->counting) ++d->counts.uv_mode[mi->mode][m];
    mi->uv_mode = (uint8_t)m;
    mi->interp_filter = SWITCHABLE_FILTERS;
    mi->ref_frame[0] = INTRA_FRAME; mi->ref_frame[1] = NO_REF_FRAME;
}

static inline int is_mv_valid(const MV* mv) { return mv->row > -(1 << 14) && mv->row < (1 << 14) - 1 && mv->col > -(1 << 14) && mv->col < (1 << 14) - 1; }
static void lower_mv_precision(MV* mv, int allow_hp) {
    int use_hp = allow_hp && use_mv_hp(mv);
    if (!use_hp) {
        if (mv->row & 1) mv->row += (mv->row > 0 ? -1 : 1);
        if (mv->col & 1) mv->col += (mv->col > 0 ? -1 : 1);
    }
}
static inline void clamp_mv_ref(MV* mv, const struct vp9_ctx* d) {
    const int B = 16 << 3;
    mv->col = (int16_t)clampi(mv->col, d->mb_to_left_edge - B, d->mb_to_right_edge + B);
    mv->row = (int16_t)clampi(mv->row, d->mb_to_top_edge - B, d->mb_to_bottom_edge + B);
}
static inline int is_inside(const struct vp9_ctx* d, int mi_col, int mi_row, const POSITION* p) {
    return !(mi_row + p->row < 0 || mi_col + p->col < d->tile_col_start || mi_row + p->row >= d->mi_rows || mi_col + p->col >= d->tile_col_end);
}
static inline int_mv scale_mv(const MODE_INFO* mi, int ref, int this_ref, const int* sign_bias) {
    int_mv mv = mi->mv[ref];
    if (sign_bias[mi->ref_frame[ref]] != sign_bias[this_ref]) { mv.as_mv.row = (int16_t)-mv.as_mv.row; mv.as_mv.col = (int16_t)-mv.as_mv.col; }
    return mv;
}
static inline int_mv sub_block_mv(const MODE_INFO* cand, int which, int search_col, int block) {
    return (block >= 0 && cand->sb_type < BLOCK_8X8) ? cand->bmi[idx_n_column_to_subblock[block][search_col == 0]].as_mv[which] : cand->mv[which];
}

#define ADD_MV(mvv) do { \
        int_mv m_ = (mvv); \
        if (cnt) { if (m_.as_int != list[0].as_int) { list[cnt] = m_; cnt++; goto Done; } } \
        else { list[cnt++] = m_; if (early_break) goto Done; } \
    } while (0)

static int dec_find_mv_refs(struct vp9_ctx* d, int mode, int ref_frame, const POSITION* search, int_mv* list, int mi_row, int mi_col, int block) {
    const int* sb = d->ref_frame_sign_bias;
    int i, cnt = 0, different_ref_found = 0;
    const MV_REF* prev = d->use_prev_frame_mvs ? d->mvs[!d->mvcur] + mi_row * d->mi_cols + mi_col : 0;
    const int early_break = mode != NEARMV;
    list[0].as_int = 0; list[1].as_int = 0;
    i = 0;
    if (block >= 0) {
        for (i = 0; i < 2; i++) {
            const POSITION* p = &search[i];
            if (is_inside(d, mi_col, mi_row, p)) {
                const MODE_INFO* cand = d->grid[(mi_row + p->row) * d->mi_stride + mi_col + p->col];
                different_ref_found = 1;
                if (cand->ref_frame[0] == ref_frame) ADD_MV(sub_block_mv(cand, 0, p->col, block));
                else if (cand->ref_frame[1] == ref_frame) ADD_MV(sub_block_mv(cand, 1, p->col, block));
            }
        }
    }
    for (; i < MVREF_NEIGHBOURS; i++) {
        const POSITION* p = &search[i];
        if (is_inside(d, mi_col, mi_row, p)) {
            const MODE_INFO* cand = d->grid[(mi_row + p->row) * d->mi_stride + mi_col + p->col];
            different_ref_found = 1;
            if (cand->ref_frame[0] == ref_frame) ADD_MV(cand->mv[0]);
            else if (cand->ref_frame[1] == ref_frame) ADD_MV(cand->mv[1]);
        }
    }
    if (prev) {
        if (prev->ref_frame[0] == ref_frame) ADD_MV(prev->mv[0]);
        else if (prev->ref_frame[1] == ref_frame) ADD_MV(prev->mv[1]);
    }
    if (different_ref_found) {
        for (i = 0; i < MVREF_NEIGHBOURS; i++) {
            const POSITION* p = &search[i];
            if (is_inside(d, mi_col, mi_row, p)) {
                const MODE_INFO* cand = d->grid[(mi_row + p->row) * d->mi_stride + mi_col + p->col];
                if (is_inter_block(cand)) {
                    if (cand->ref_frame[0] != ref_frame) ADD_MV(scale_mv(cand, 0, ref_frame, sb));
                    if (has_second_ref(cand) && cand->ref_frame[1] != ref_frame && cand->mv[1].as_int != cand->mv[0].as_int)
                        ADD_MV(scale_mv(cand, 1, ref_frame, sb));
                }
            }
        }
    }
    if (prev) {
        if (prev->ref_frame[0] != ref_frame && prev->ref_frame[0] > INTRA_FRAME) {
            int_mv mv = prev->mv[0];
            if (sb[prev->ref_frame[0]] != sb[ref_frame]) { mv.as_mv.row = (int16_t)-mv.as_mv.row; mv.as_mv.col = (int16_t)-mv.as_mv.col; }
            ADD_MV(mv);
        }
        if (prev->ref_frame[1] > INTRA_FRAME && prev->ref_frame[1] != ref_frame && prev->mv[1].as_int != prev->mv[0].as_int) {
            int_mv mv = prev->mv[1];
            if (sb[prev->ref_frame[1]] != sb[ref_frame]) { mv.as_mv.row = (int16_t)-mv.as_mv.row; mv.as_mv.col = (int16_t)-mv.as_mv.col; }
            ADD_MV(mv);
        }
    }
    cnt = (mode == NEARMV) ? 2 : 1;
Done:
    for (i = 0; i < cnt; i++) clamp_mv_ref(&list[i].as_mv, d);
    return cnt;
}

static void append_sub8x8_mvs_for_idx(struct vp9_ctx* d, MODE_INFO* mi, const POSITION* search, int b_mode, int block, int ref,
                                      int mi_row, int mi_col, int_mv* best) {
    int_mv list[2];
    b_mode_info* bmi = mi->bmi;
    int cnt, n;
    switch (block) {
    case 0:
        cnt = dec_find_mv_refs(d, b_mode, mi->ref_frame[ref], search, list, mi_row, mi_col, block);
        best->as_int = list[cnt - 1].as_int;
        break;
    case 1:
    case 2:
        if (b_mode == NEARESTMV) best->as_int = bmi[0].as_mv[ref].as_int;
        else {
            dec_find_mv_refs(d, b_mode, mi->ref_frame[ref], search, list, mi_row, mi_col, block);
            best->as_int = 0;
            for (n = 0; n < 2; n++) if (bmi[0].as_mv[ref].as_int != list[n].as_int) { best->as_int = list[n].as_int; break; }
        }
        break;
    default:
        if (b_mode == NEARESTMV) best->as_int = bmi[2].as_mv[ref].as_int;
        else {
            best->as_int = 0;
            if (bmi[2].as_mv[ref].as_int != bmi[1].as_mv[ref].as_int) { best->as_int = bmi[1].as_mv[ref].as_int; break; }
            if (bmi[2].as_mv[ref].as_int != bmi[0].as_mv[ref].as_int) { best->as_int = bmi[0].as_mv[ref].as_int; break; }
            dec_find_mv_refs(d, b_mode, mi->ref_frame[ref], search, list, mi_row, mi_col, block);
            for (n = 0; n < 2; n++) if (bmi[2].as_mv[ref].as_int != list[n].as_int) { best->as_int = list[n].as_int; break; }
        }
        break;
    }
}

static int read_inter_mode(struct vp9_ctx* d, int ctx) {
    int mode = br_tree(&d->br, inter_mode_tree, d->fc.inter_mode_probs[ctx]);
    if (d->counting) ++d->counts.inter_mode[ctx][mode];
    return NEARESTMV + mode;
}
static int assign_mv(struct vp9_ctx* d, int mode, int_mv mv[2], int_mv ref_mv[2], int_mv nn[2], int is_compound) {
    int ret = 1;
    switch (mode) {
    case NEWMV:
        for (int i = 0; i < 1 + is_compound; i++) { read_mv(d, &mv[i].as_mv, &ref_mv[i].as_mv); ret = ret && is_mv_valid(&mv[i].as_mv); }
        break;
    case NEARMV:
    case NEARESTMV: mv[0] = nn[0]; mv[1] = nn[1]; break;
    case ZEROMV: mv[0].as_int = 0; mv[1].as_int = 0; break;
    default: return 0;
    }
    return ret;
}

static void read_inter_block_mode_info(struct vp9_ctx* d, MODE_INFO* mi, int mi_row, int mi_col) {
    struct br* r = &d->br;
    int bsize = mi->sb_type, allow_hp = d->allow_hp, ref, is_compound;
    int_mv best_ref_mvs[2];
    best_ref_mvs[0].as_int = 0; best_ref_mvs[1].as_int = 0;
    const POSITION* search = mv_ref_blocks[bsize];
    read_ref_frames(d, mi->segment_id, mi->ref_frame);
    is_compound = has_second_ref(mi);
    int ctx_counter = 0;
    for (int i = 0; i < 2; i++) {
        const POSITION* p = &search[i];
        if (is_inside(d, mi_col, mi_row, p)) ctx_counter += mode_2_counter[d->grid[(mi_row + p->row) * d->mi_stride + mi_col + p->col]->mode];
    }
    int inter_mode_ctx = counter_to_context[ctx_counter];
    if (segfeature_active(&d->seg, mi->segment_id, SEG_LVL_SKIP)) {
        mi->mode = ZEROMV;
        if (bsize < BLOCK_8X8) { SETERR(d, VP9_F_SYNTAX, "VP9: Segmentmerkmal Ueberspringen bei kleinen Bloecken"); d->corrupted = 1; return; }
    } else if (bsize >= BLOCK_8X8) mi->mode = (uint8_t)read_inter_mode(d, inter_mode_ctx);
    if (d->interp_filter == SWITCHABLE) {
        int lt = d->left_mi ? d->left_mi->interp_filter : SWITCHABLE_FILTERS;
        int at = d->above_mi ? d->above_mi->interp_filter : SWITCHABLE_FILTERS;
        int ctx = lt == at ? lt : lt == SWITCHABLE_FILTERS ? at : at == SWITCHABLE_FILTERS ? lt : SWITCHABLE_FILTERS;
        int type = br_tree(r, switchable_interp_tree, d->fc.switchable_interp_prob[ctx]);
        if (d->counting) ++d->counts.switchable_interp[ctx][type];
        mi->interp_filter = (uint8_t)type;
    } else mi->interp_filter = (uint8_t)d->interp_filter;

    if (bsize < BLOCK_8X8) {
        int num_w = 1 << d->bmode_wl, num_h = 1 << d->bmode_hl;
        int got_mv_refs_for_new = 0, b_mode = 0;
        int_mv best_sub8x8[2];
        best_sub8x8[0].as_int = 0; best_sub8x8[1].as_int = 0x80008000u;
        for (int idy = 0; idy < 2; idy += num_h)
            for (int idx = 0; idx < 2; idx += num_w) {
                int j = idy * 2 + idx;
                b_mode = read_inter_mode(d, inter_mode_ctx);
                if (b_mode == NEARESTMV || b_mode == NEARMV) {
                    for (ref = 0; ref < 1 + is_compound; ref++)
                        append_sub8x8_mvs_for_idx(d, mi, search, b_mode, j, ref, mi_row, mi_col, &best_sub8x8[ref]);
                } else if (b_mode == NEWMV && !got_mv_refs_for_new) {
                    for (ref = 0; ref < 1 + is_compound; ref++) {
                        int_mv tmp[2];
                        dec_find_mv_refs(d, NEWMV, mi->ref_frame[ref], search, tmp, mi_row, mi_col, -1);
                        lower_mv_precision(&tmp[0].as_mv, allow_hp);
                        best_ref_mvs[ref] = tmp[0];
                        got_mv_refs_for_new = 1;
                    }
                }
                if (!assign_mv(d, b_mode, mi->bmi[j].as_mv, best_ref_mvs, best_sub8x8, is_compound)) { d->corrupted = 1; return; }
                if (num_h == 2) mi->bmi[j + 2] = mi->bmi[j];
                if (num_w == 2) mi->bmi[j + 1] = mi->bmi[j];
            }
        mi->mode = (uint8_t)b_mode;
        mi->mv[0] = mi->bmi[3].as_mv[0]; mi->mv[1] = mi->bmi[3].as_mv[1];
    } else {
        if (mi->mode != ZEROMV) {
            for (ref = 0; ref < 1 + is_compound; ref++) {
                int_mv tmp[2];
                int cnt = dec_find_mv_refs(d, mi->mode, mi->ref_frame[ref], search, tmp, mi_row, mi_col, -1);
                lower_mv_precision(&tmp[cnt - 1].as_mv, allow_hp);
                best_ref_mvs[ref] = tmp[cnt - 1];
            }
        }
        if (!assign_mv(d, mi->mode, mi->mv, best_ref_mvs, best_ref_mvs, is_compound)) d->corrupted = 1;
    }
}

static void read_inter_frame_mode_info(struct vp9_ctx* d, MODE_INFO* mi, int mi_row, int mi_col, int x_mis, int y_mis) {
    int inter_block;
    mi->segment_id = (int8_t)read_inter_segment_id(d, mi, mi_row, mi_col, x_mis, y_mis);
    mi->skip = (int8_t)read_skip(d, mi->segment_id);
    if (segfeature_active(&d->seg, mi->segment_id, SEG_LVL_REF_FRAME)) inter_block = segdata(d, mi->segment_id, SEG_LVL_REF_FRAME) != INTRA_FRAME;
    else {
        int ctx;
        const MODE_INFO *a = d->above_mi, *l = d->left_mi;
        if (a && l) { int ai = !is_inter_block(a), li = !is_inter_block(l); ctx = li && ai ? 3 : (li || ai); }
        else if (a || l) ctx = 2 * !is_inter_block(a ? a : l);
        else ctx = 0;
        inter_block = br_read(&d->br, d->fc.intra_inter_prob[ctx]);
        if (d->counting) ++d->counts.intra_inter[ctx][inter_block];
    }
    mi->tx_size = (uint8_t)read_tx_size(d, mi, !mi->skip || !inter_block);
    if (inter_block) read_inter_block_mode_info(d, mi, mi_row, mi_col);
    else read_intra_block_mode_info(d, mi);
}

static void read_mode_info(struct vp9_ctx* d, MODE_INFO* mi, int mi_row, int mi_col, int x_mis, int y_mis) {
    if (frame_is_intra_only(d)) read_intra_frame_mode_info(d, mi, mi_row, mi_col, x_mis, y_mis);
    else {
        read_inter_frame_mode_info(d, mi, mi_row, mi_col, x_mis, y_mis);
        MV_REF* fm = d->mvs[d->mvcur] + mi_row * d->mi_cols + mi_col;
        for (int h = 0; h < y_mis; h++, fm += d->mi_cols)
            for (int w = 0; w < x_mis; w++) {
                fm[w].ref_frame[0] = mi->ref_frame[0]; fm[w].ref_frame[1] = mi->ref_frame[1];
                fm[w].mv[0] = mi->mv[0]; fm[w].mv[1] = mi->mv[1];
            }
    }
}

/* ───────── Intra-Vorhersage ───────── */
#define NEED_LEFT 2
#define NEED_ABOVE 4
#define NEED_ABOVERIGHT 8
static const uint8_t extend_modes[INTRA_MODES] = {
    NEED_ABOVE | NEED_LEFT, NEED_ABOVE, NEED_LEFT, NEED_ABOVERIGHT, NEED_LEFT | NEED_ABOVE, NEED_LEFT | NEED_ABOVE,
    NEED_LEFT | NEED_ABOVE, NEED_LEFT, NEED_ABOVERIGHT, NEED_LEFT | NEED_ABOVE };

static void intra_dispatch(uint8_t* dst, ptrdiff_t stride, int mode, int tx, int have_left, int have_top, const uint8_t* above, const uint8_t* left) {
    int bs = 4 << tx;
    switch (mode) {
    case DC_PRED:
        if (have_left && have_top) dc_predictor(dst, stride, bs, above, left);
        else if (have_left) dc_left_predictor(dst, stride, bs, above, left);
        else if (have_top) dc_top_predictor(dst, stride, bs, above, left);
        else dc_128_predictor(dst, stride, bs, above, left);
        break;
    case V_PRED: v_predictor(dst, stride, bs, above, left); break;
    case H_PRED: h_predictor(dst, stride, bs, above, left); break;
    case TM_PRED: tm_predictor(dst, stride, bs, above, left); break;
    case D45_PRED: if (bs == 4) vpx_d45_predictor_4x4_c(dst, stride, above, left); else d45_predictor(dst, stride, bs, above, left); break;
    case D63_PRED: if (bs == 4) vpx_d63_predictor_4x4_c(dst, stride, above, left); else d63_predictor(dst, stride, bs, above, left); break;
    case D117_PRED: if (bs == 4) vpx_d117_predictor_4x4_c(dst, stride, above, left); else d117_predictor(dst, stride, bs, above, left); break;
    case D135_PRED: if (bs == 4) vpx_d135_predictor_4x4_c(dst, stride, above, left); else d135_predictor(dst, stride, bs, above, left); break;
    case D153_PRED: if (bs == 4) vpx_d153_predictor_4x4_c(dst, stride, above, left); else d153_predictor(dst, stride, bs, above, left); break;
    default: if (bs == 4) vpx_d207_predictor_4x4_c(dst, stride, above, left); else d207_predictor(dst, stride, bs, above, left); break;
    }
}

static void predict_intra_block(struct vp9_ctx* d, int plane, int bwl_in, int tx, int mode, uint8_t* ref, int ref_stride, int aoff, int loff) {
    int bw = 1 << bwl_in, txw = 1 << tx;
    int up_available = loff || d->above_mi != 0;
    int left_available = aoff || d->left_mi != 0;
    int right_available = (aoff + txw) < bw;
    int x = aoff * 4, y = loff * 4;
    int ss = plane > 0;
    int bs = 4 << tx, i;
    uint8_t left_col[32];
    uint8_t above_data[64 + 16];
    uint8_t* above_row = above_data + 16;
    const uint8_t* const_above_row = above_row;
    int aw = (d->width + 7) & ~7, ah = (d->height + 7) & ~7;
    int frame_width = ss ? aw >> 1 : aw, frame_height = ss ? ah >> 1 : ah;
    int x0 = (-d->mb_to_left_edge >> (3 + ss)) + x;
    int y0 = (-d->mb_to_top_edge >> (3 + ss)) + y;
    uint8_t* dst = ref;
    int em = extend_modes[mode];

    if (em & NEED_LEFT) {
        if (left_available) {
            if (d->mb_to_bottom_edge < 0) {
                if (y0 + bs <= frame_height) { for (i = 0; i < bs; i++) left_col[i] = ref[i * ref_stride - 1]; }
                else {
                    int eb = frame_height - y0;
                    for (i = 0; i < eb; i++) left_col[i] = ref[i * ref_stride - 1];
                    for (; i < bs; i++) left_col[i] = ref[(eb - 1) * ref_stride - 1];
                }
            } else for (i = 0; i < bs; i++) left_col[i] = ref[i * ref_stride - 1];
        } else memset(left_col, 129, bs);
    }
    if (em & NEED_ABOVE) {
        if (up_available) {
            const uint8_t* above_ref = ref - ref_stride;
            if (d->mb_to_right_edge < 0) {
                if (x0 + bs <= frame_width) memcpy(above_row, above_ref, bs);
                else if (x0 <= frame_width) {
                    int r = frame_width - x0;
                    memcpy(above_row, above_ref, r);
                    memset(above_row + r, above_row[r - 1], x0 + bs - frame_width);
                }
            } else {
                if (bs == 4 && right_available && left_available) const_above_row = above_ref;
                else memcpy(above_row, above_ref, bs);
            }
            above_row[-1] = left_available ? above_ref[-1] : 129;
        } else { memset(above_row, 127, bs); above_row[-1] = 127; }
    }
    if (em & NEED_ABOVERIGHT) {
        if (up_available) {
            const uint8_t* above_ref = ref - ref_stride;
            if (d->mb_to_right_edge < 0) {
                if (x0 + 2 * bs <= frame_width) {
                    if (right_available && bs == 4) memcpy(above_row, above_ref, 2 * bs);
                    else { memcpy(above_row, above_ref, bs); memset(above_row + bs, above_row[bs - 1], bs); }
                } else if (x0 + bs <= frame_width) {
                    int r = frame_width - x0;
                    if (right_available && bs == 4) {
                        memcpy(above_row, above_ref, r);
                        memset(above_row + r, above_row[r - 1], x0 + 2 * bs - frame_width);
                    } else { memcpy(above_row, above_ref, bs); memset(above_row + bs, above_row[bs - 1], bs); }
                } else if (x0 <= frame_width) {
                    int r = frame_width - x0;
                    memcpy(above_row, above_ref, r);
                    memset(above_row + r, above_row[r - 1], x0 + 2 * bs - frame_width);
                }
                above_row[-1] = left_available ? above_ref[-1] : 129;
            } else {
                if (bs == 4 && right_available && left_available) const_above_row = above_ref;
                else {
                    memcpy(above_row, above_ref, bs);
                    if (bs == 4 && right_available) memcpy(above_row + bs, above_ref + bs, bs);
                    else memset(above_row + bs, above_row[bs - 1], bs);
                    above_row[-1] = left_available ? above_ref[-1] : 129;
                }
            }
        } else { memset(above_row, 127, bs * 2); above_row[-1] = 127; }
    }
    intra_dispatch(dst, ref_stride, mode, tx, left_available, up_available, const_above_row, left_col);
}

/* ───────── Inter-Vorhersage (ohne Skalierung) ───────── */
static const int16_t (*const filter_kernels[4])[8] = { vp9_f_regular, vp9_f_smooth, vp9_f_sharp, vp9_f_bilinear };

static void convolve_block(const uint8_t* src, int sstride, uint8_t* dst, int dstride, int w, int h, int sx, int sy,
                           const int16_t (*kern)[8], int avg, uint8_t* tmp) {
    /* tmp: mindestens 64 * (64 + 7) */
    uint8_t* out = avg ? tmp + 64 * 71 : dst;      /* Platz fuer Ergebnis, falls gemittelt wird */
    int ostride = avg ? 64 : dstride;
    if (!sx && !sy) {
        for (int y = 0; y < h; y++) memcpy(out + y * ostride, src + y * sstride, w);
    } else if (sx && !sy) {
        const int16_t* f = kern[sx];
        for (int y = 0; y < h; y++) {
            const uint8_t* s = src + y * sstride - 3;
            for (int x = 0; x < w; x++, s++) {
                int sum = 0;
                for (int k = 0; k < 8; k++) sum += s[k] * f[k];
                out[y * ostride + x] = clip_pixel(ROUND_POWER_OF_TWO(sum, 7));
            }
        }
    } else if (!sx && sy) {
        const int16_t* f = kern[sy];
        for (int y = 0; y < h; y++) {
            const uint8_t* s = src + (y - 3) * sstride;
            for (int x = 0; x < w; x++) {
                int sum = 0;
                for (int k = 0; k < 8; k++) sum += s[x + k * sstride] * f[k];
                out[y * ostride + x] = clip_pixel(ROUND_POWER_OF_TWO(sum, 7));
            }
        }
    } else {
        const int16_t* fx = kern[sx];
        const int16_t* fy = kern[sy];
        int ih = h + 7;
        for (int y = 0; y < ih; y++) {
            const uint8_t* s = src + (y - 3) * sstride - 3;
            for (int x = 0; x < w; x++, s++) {
                int sum = 0;
                for (int k = 0; k < 8; k++) sum += s[k] * fx[k];
                tmp[y * 64 + x] = clip_pixel(ROUND_POWER_OF_TWO(sum, 7));
            }
        }
        for (int y = 0; y < h; y++)
            for (int x = 0; x < w; x++) {
                int sum = 0;
                for (int k = 0; k < 8; k++) sum += tmp[(y + k) * 64 + x] * fy[k];
                out[y * ostride + x] = clip_pixel(ROUND_POWER_OF_TWO(sum, 7));
            }
    }
    if (avg) for (int y = 0; y < h; y++) for (int x = 0; x < w; x++) dst[y * dstride + x] = (uint8_t)ROUND_POWER_OF_TWO(dst[y * dstride + x] + out[y * 64 + x], 1);
}

static void build_inter_predictor(struct vp9_ctx* d, int plane, int x, int y, int w, int h, const MV* mv, const struct fbuf* ref,
                                  int filt, int avg, uint8_t* dst, int dst_stride) {
    int ss = plane > 0;
    int x0 = (-d->mb_to_left_edge >> (3 + ss)) + x;
    int y0 = (-d->mb_to_top_edge >> (3 + ss)) + y;
    int smc = mv->col * (1 << (1 - ss)), smr = mv->row * (1 << (1 - ss));
    int sx = smc & 15, sy = smr & 15;
    x0 += smc >> 4; y0 += smr >> 4;
    int fw = ss ? (ref->w + 1) >> 1 : ref->w, fh = ss ? (ref->h + 1) >> 1 : ref->h;
    const uint8_t* rp = ref->p[plane];
    int rs = ref->stride[plane];
    int xl = x0 - (sx ? 3 : 0), xh = x0 + w - 1 + (sx ? 4 : 0);
    int yl = y0 - (sy ? 3 : 0), yh = y0 + h - 1 + (sy ? 4 : 0);
    const uint8_t* src;
    int sstride;
    if (xl < 0 || xh > fw - 1 || yl < 0 || yh > fh - 1) {
        int bw = xh - xl + 1, bh = yh - yl + 1;
        uint8_t* mc = d->mcbuf;
        for (int j = 0; j < bh; j++) {
            int yy = clampi(yl + j, 0, fh - 1);
            const uint8_t* row = rp + yy * rs;
            for (int i = 0; i < bw; i++) mc[j * bw + i] = row[clampi(xl + i, 0, fw - 1)];
        }
        src = mc + (sy ? 3 : 0) * bw + (sx ? 3 : 0);
        sstride = bw;
    } else {
        src = rp + y0 * rs + x0;
        sstride = rs;
    }
    convolve_block(src, sstride, dst, dst_stride, w, h, sx, sy, filter_kernels[filt], avg, d->predtmp);
}

static inline int round_mv_comp_q4(int v) { return (v < 0 ? v - 2 : v + 2) / 4; }

static void build_inter_predictors_sb(struct vp9_ctx* d, const MODE_INFO* mi, int mi_row, int mi_col) {
    int is_compound = has_second_ref(mi);
    for (int ref = 0; ref < 1 + is_compound; ref++) {
        const struct fbuf* rf = &d->fb[d->frame_refs[mi->ref_frame[ref] - LAST_FRAME]];
        for (int plane = 0; plane < 3; plane++) {
            int ss = plane > 0;
            int n4w = d->n4_w[plane], n4h = d->n4_h[plane];
            int bwp = 4 * n4w, bhp = 4 * n4h;
            uint8_t* base = d->dst[plane];
            int stride = d->fb[d->new_fb].stride[plane];
            if (mi->sb_type < BLOCK_8X8) {
                int i = 0;
                for (int y = 0; y < n4h; y++)
                    for (int x = 0; x < n4w; x++, i++) {
                        MV mv;
                        if (!ss) mv = mi->bmi[i].as_mv[ref].as_mv;
                        else {
                            int rs = mi->bmi[0].as_mv[ref].as_mv.row + mi->bmi[1].as_mv[ref].as_mv.row + mi->bmi[2].as_mv[ref].as_mv.row + mi->bmi[3].as_mv[ref].as_mv.row;
                            int cs = mi->bmi[0].as_mv[ref].as_mv.col + mi->bmi[1].as_mv[ref].as_mv.col + mi->bmi[2].as_mv[ref].as_mv.col + mi->bmi[3].as_mv[ref].as_mv.col;
                            mv.row = (int16_t)round_mv_comp_q4(rs); mv.col = (int16_t)round_mv_comp_q4(cs);
                        }
                        build_inter_predictor(d, plane, 4 * x, 4 * y, 4, 4, &mv, rf, mi->interp_filter, ref, base + 4 * y * stride + 4 * x, stride);
                    }
            } else {
                MV mv = mi->mv[ref].as_mv;
                build_inter_predictor(d, plane, 0, 0, bwp, bhp, &mv, rf, mi->interp_filter, ref, base, stride);
            }
        }
    }
    (void)mi_row; (void)mi_col;
}

/* ───────── Block-Dekodierung ───────── */
static void set_offsets(struct vp9_ctx* d, MODE_INFO* mi, int mi_row, int mi_col, int bw, int bh, int bwl, int bhl) {
    int off = mi_row * d->mi_stride + mi_col;
    struct fbuf* nf = &d->fb[d->new_fb];
    for (int p = 0; p < 3; p++) {
        int ss = p > 0;
        d->n4_w[p] = (bw << 1) >> ss; d->n4_h[p] = (bh << 1) >> ss;
        d->n4_wl[p] = bwl - ss;
        d->a_ctx[p] = d->above_ctx[p] + ((mi_col * 2) >> ss);
        d->l_ctx_p[p] = d->left_ctx[p] + ((((mi_row & 7) * 2) >> ss));
        d->dst[p] = nf->p[p] + (size_t)(((mi_row * 8) >> ss)) * nf->stride[p] + ((mi_col * 8) >> ss);
    }
    d->mb_to_top_edge = -((mi_row * 8) * 8);
    d->mb_to_bottom_edge = ((d->mi_rows - bh - mi_row) * 8) * 8;
    d->mb_to_left_edge = -((mi_col * 8) * 8);
    d->mb_to_right_edge = ((d->mi_cols - bw - mi_col) * 8) * 8;
    d->above_mi = mi_row != 0 ? d->grid[off - d->mi_stride] : 0;
    d->left_mi = mi_col > d->tile_col_start ? d->grid[off - 1] : 0;
    (void)mi;
}

static void decode_block(struct vp9_ctx* d, int mi_row, int mi_col, int bsize, int bwl, int bhl) {
    int less8x8 = bsize < BLOCK_8X8;
    int bw = 1 << (bwl - 1), bh = 1 << (bhl - 1);
    int x_mis = MIN(bw, d->mi_cols - mi_col), y_mis = MIN(bh, d->mi_rows - mi_row);
    int off = mi_row * d->mi_stride + mi_col;
    MODE_INFO* mi = &d->mip[off];
    d->grid[off] = mi;
    mi->sb_type = (uint8_t)bsize;
    for (int y = 0; y < y_mis; y++)
        for (int x = !y; x < x_mis; x++) d->grid[off + y * d->mi_stride + x] = mi;
    set_offsets(d, mi, mi_row, mi_col, bw, bh, bwl, bhl);
    read_mode_info(d, mi, mi_row, mi_col, x_mis, y_mis);
    if (d->corrupted) return;
    if (mi->skip) {
        for (int p = 0; p < 3; p++) { memset(d->a_ctx[p], 0, d->n4_w[p]); memset(d->l_ctx_p[p], 0, d->n4_h[p]); }
    }
    struct fbuf* nf = &d->fb[d->new_fb];
    if (!is_inter_block(mi)) {
        for (int plane = 0; plane < 3; plane++) {
            int ss = plane > 0;
            int tx = plane ? uv_txsize_lookup[mi->sb_type][mi->tx_size][1][1] : mi->tx_size;
            int n4w = d->n4_w[plane], n4h = d->n4_h[plane], step = 1 << tx;
            int mbw = n4w + (d->mb_to_right_edge >= 0 ? 0 : d->mb_to_right_edge >> (5 + ss));
            int mbh = n4h + (d->mb_to_bottom_edge >= 0 ? 0 : d->mb_to_bottom_edge >> (5 + ss));
            int stride = nf->stride[plane];
            d->max_blocks_wide = d->mb_to_right_edge >= 0 ? 0 : mbw;
            d->max_blocks_high = d->mb_to_bottom_edge >= 0 ? 0 : mbh;
            for (int row = 0; row < mbh; row += step)
                for (int col = 0; col < mbw; col += step) {
                    int mode = plane == 0 ? mi->mode : mi->uv_mode;
                    uint8_t* dst = d->dst[plane] + 4 * row * stride + 4 * col;
                    if (mi->sb_type < BLOCK_8X8 && plane == 0) mode = mi->bmi[(row << 1) + col].as_mode;
                    predict_intra_block(d, plane, d->n4_wl[plane], tx, mode, dst, stride, col, row);
                    if (!mi->skip) {
                        int type = (plane || d->lossless) ? DCT_DCT : intra_mode_to_tx_type_lookup[mode];
                        struct scan_order sc = get_scan(tx, type);
                        int eob = decode_block_tokens(d, mi, plane, sc, col, row, tx);
                        if (eob > 0) inv_transform_add(d, dst, stride, tx, type, eob);
                    }
                }
        }
    } else {
        build_inter_predictors_sb(d, mi, mi_row, mi_col);
        if (!mi->skip) {
            int eobtotal = 0;
            for (int plane = 0; plane < 3; plane++) {
                int ss = plane > 0;
                int tx = plane ? uv_txsize_lookup[mi->sb_type][mi->tx_size][1][1] : mi->tx_size;
                int n4w = d->n4_w[plane], n4h = d->n4_h[plane], step = 1 << tx;
                int mbw = n4w + (d->mb_to_right_edge >= 0 ? 0 : d->mb_to_right_edge >> (5 + ss));
                int mbh = n4h + (d->mb_to_bottom_edge >= 0 ? 0 : d->mb_to_bottom_edge >> (5 + ss));
                int stride = nf->stride[plane];
                d->max_blocks_wide = d->mb_to_right_edge >= 0 ? 0 : mbw;
                d->max_blocks_high = d->mb_to_bottom_edge >= 0 ? 0 : mbh;
                struct scan_order sc = get_scan(tx, DCT_DCT);
                for (int row = 0; row < mbh; row += step)
                    for (int col = 0; col < mbw; col += step) {
                        uint8_t* dst = d->dst[plane] + 4 * row * stride + 4 * col;
                        int eob = decode_block_tokens(d, mi, plane, sc, col, row, tx);
                        if (eob > 0) inv_transform_add(d, dst, stride, tx, DCT_DCT, eob);
                        eobtotal += eob;
                    }
            }
            if (!less8x8 && eobtotal == 0) mi->skip = 1;
        }
    }
}

static void decode_partition(struct vp9_ctx* d, int mi_row, int mi_col, int bsize, int n4x4_l2) {
    int n8x8_l2 = n4x4_l2 - 1, num_8x8_wh = 1 << n8x8_l2, hbs = num_8x8_wh >> 1;
    int has_rows = (mi_row + hbs) < d->mi_rows, has_cols = (mi_col + hbs) < d->mi_cols;
    int partition, subsize;
    if (mi_row >= d->mi_rows || mi_col >= d->mi_cols) return;
    {
        int bsl = n8x8_l2;
        int above = (d->above_seg[mi_col] >> bsl) & 1, left = (d->left_seg[mi_row & 7] >> bsl) & 1;
        int ctx = (left * 2 + above) + bsl * 4;
        const uint8_t* probs = frame_is_intra_only(d) ? vp9_kf_partition[ctx] : d->fc.partition_prob[ctx];
        struct br* r = &d->br;
        if (has_rows && has_cols) partition = br_tree(r, partition_tree, probs);
        else if (!has_rows && has_cols) partition = br_read(r, probs[1]) ? PARTITION_SPLIT : PARTITION_HORZ;
        else if (has_rows && !has_cols) partition = br_read(r, probs[2]) ? PARTITION_SPLIT : PARTITION_VERT;
        else partition = PARTITION_SPLIT;
        if (d->counting) ++d->counts.partition[ctx][partition];
    }
    subsize = subsize_lookup[partition][bsize];
    if (!hbs) {
        d->bmode_wl = 1 >> !!(partition & PARTITION_VERT);
        d->bmode_hl = 1 >> !!(partition & PARTITION_HORZ);
        decode_block(d, mi_row, mi_col, subsize, 1, 1);
    } else {
        switch (partition) {
        case PARTITION_NONE: decode_block(d, mi_row, mi_col, subsize, n4x4_l2, n4x4_l2); break;
        case PARTITION_HORZ:
            decode_block(d, mi_row, mi_col, subsize, n4x4_l2, n8x8_l2);
            if (has_rows) decode_block(d, mi_row + hbs, mi_col, subsize, n4x4_l2, n8x8_l2);
            break;
        case PARTITION_VERT:
            decode_block(d, mi_row, mi_col, subsize, n8x8_l2, n4x4_l2);
            if (has_cols) decode_block(d, mi_row, mi_col + hbs, subsize, n8x8_l2, n4x4_l2);
            break;
        default:
            decode_partition(d, mi_row, mi_col, subsize, n8x8_l2);
            decode_partition(d, mi_row, mi_col + hbs, subsize, n8x8_l2);
            decode_partition(d, mi_row + hbs, mi_col, subsize, n8x8_l2);
            decode_partition(d, mi_row + hbs, mi_col + hbs, subsize, n8x8_l2);
            break;
        }
    }
    if (d->corrupted) return;
    if (bsize >= BLOCK_8X8 && (bsize == BLOCK_8X8 || partition != PARTITION_SPLIT)) {
        memset(d->above_seg + mi_col, partition_ctx_above[subsize], num_8x8_wh);
        memset(d->left_seg + (mi_row & 7), partition_ctx_left[subsize], num_8x8_wh);
    }
}

static int tile_offset(int idx, int mis, int log2) {
    int sb_cols = (mis + 7) >> 3;
    int offset = ((idx * sb_cols) >> log2) << 3;
    return MIN(offset, mis);
}

static int decode_tiles(struct vp9_ctx* d, const uint8_t* data, const uint8_t* end) {
    int tile_cols = 1 << d->log2_tile_cols, tile_rows = 1 << d->log2_tile_rows;
    int aligned_cols = d->sb_cols * 8;
    for (int i = 0; i < 3; i++) memset(d->above_ctx[i], 0, (size_t)aligned_cols * 2);
    memset(d->above_seg, 0, aligned_cols);
    memset(d->dq, 0, sizeof d->dq);
    d->corrupted = 0;
    for (int tr = 0; tr < tile_rows; tr++)
        for (int tc = 0; tc < tile_cols; tc++) {
            int last = tr == tile_rows - 1 && tc == tile_cols - 1;
            size_t size;
            if (!last) {
                if (end - data < 4) { SETERR(d, VP9_F_SYNTAX, "VP9: Kachelgroesse abgeschnitten"); return -1; }
                size = ((size_t)data[0] << 24) | ((size_t)data[1] << 16) | ((size_t)data[2] << 8) | data[3];
                data += 4;
                if (size > (size_t)(end - data)) { SETERR(d, VP9_F_SYNTAX, "VP9: Kachelgroesse ungueltig"); return -1; }
            } else size = (size_t)(end - data);
            int row_start = tile_offset(tr, d->mi_rows, d->log2_tile_rows), row_end = tile_offset(tr + 1, d->mi_rows, d->log2_tile_rows);
            d->tile_col_start = tile_offset(tc, d->mi_cols, d->log2_tile_cols);
            d->tile_col_end = tile_offset(tc + 1, d->mi_cols, d->log2_tile_cols);
            if (size == 0 || br_init(&d->br, data, (int)size)) { SETERR(d, VP9_F_SYNTAX, "VP9: Kachel-Bitstrom ungueltig"); return -1; }
            for (int mi_row = row_start; mi_row < row_end; mi_row += 8) {
                memset(d->left_ctx, 0, sizeof d->left_ctx);
                memset(d->left_seg, 0, sizeof d->left_seg);
                for (int mi_col = d->tile_col_start; mi_col < d->tile_col_end; mi_col += 8) {
                    decode_partition(d, mi_row, mi_col, BLOCK_64X64, 4);
                    if (d->corrupted || d->err) { SETERR(d, VP9_F_SYNTAX, "VP9: Kachel beschaedigt"); return -1; }
                }
            }
            data += size;
        }
    return 0;
}

/* ───────── Schleifenfilter ───────── */
static void lf_update_sharpness(struct loopfilter* lf, int sharp) {
    for (int lvl = 0; lvl <= MAX_LOOP_FILTER; lvl++) {
        int lim = lvl >> ((sharp > 0) + (sharp > 4));
        if (sharp > 0 && lim > 9 - sharp) lim = 9 - sharp;
        if (lim < 1) lim = 1;
        lf->lfthr_lim[lvl] = (uint8_t)lim;
        lf->lfthr_mblim[lvl] = (uint8_t)(2 * (lvl + 2) + lim);
    }
}
static void lf_frame_init(struct vp9_ctx* d, int default_lvl) {
    struct loopfilter* lf = &d->lf;
    int scale = 1 << (default_lvl >> 5);
    if (lf->last_sharpness_level != lf->sharpness_level) {
        lf_update_sharpness(lf, lf->sharpness_level);
        lf->last_sharpness_level = lf->sharpness_level;
    }
    for (int l = 0; l <= MAX_LOOP_FILTER; l++) lf->lfthr_hev[l] = (uint8_t)(l >> 4);
    for (int seg = 0; seg < MAX_SEGMENTS; seg++) {
        int lvl_seg = default_lvl;
        if (segfeature_active(&d->seg, seg, SEG_LVL_ALT_LF)) {
            int data = segdata(d, seg, SEG_LVL_ALT_LF);
            lvl_seg = clampi(d->seg.abs_delta ? data : default_lvl + data, 0, MAX_LOOP_FILTER);
        }
        if (!lf->mode_ref_delta_enabled) {
            memset(lf->lvl[seg], lvl_seg, sizeof lf->lvl[seg]);
        } else {
            lf->lvl[seg][INTRA_FRAME][0] = (uint8_t)clampi(lvl_seg + lf->ref_deltas[INTRA_FRAME] * scale, 0, MAX_LOOP_FILTER);
            for (int ref = LAST_FRAME; ref < 4; ref++)
                for (int mode = 0; mode < 2; mode++)
                    lf->lvl[seg][ref][mode] = (uint8_t)clampi(lvl_seg + lf->ref_deltas[ref] * scale + lf->mode_deltas[mode] * scale, 0, MAX_LOOP_FILTER);
        }
    }
}
static inline int get_filter_level(const struct vp9_ctx* d, const MODE_INFO* mi) {
    return d->lf.lvl[mi->segment_id][mi->ref_frame[0]][mode_lf_lut[mi->mode]];
}

/* Kantenfilter: s zeigt auf das erste Pixel hinter der Kante; ac = Schritt quer zur Kante, al = Schritt entlang der Kante */
static inline int sclamp(int t) { return t < -128 ? -128 : t > 127 ? 127 : t; }
static void lpf_edge(uint8_t* s, int ac, int al, int n, int kind, int blimit, int limit, int thresh) {
    for (int i = 0; i < n; i++, s += al) {
        int p3 = s[-4 * ac], p2 = s[-3 * ac], p1 = s[-2 * ac], p0 = s[-ac];
        int q0 = s[0], q1 = s[ac], q2 = s[2 * ac], q3 = s[3 * ac];
        if (iabs(p3 - p2) > limit || iabs(p2 - p1) > limit || iabs(p1 - p0) > limit || iabs(q1 - q0) > limit ||
            iabs(q2 - q1) > limit || iabs(q3 - q2) > limit || iabs(p0 - q0) * 2 + iabs(p1 - q1) / 2 > blimit)
            continue;
        int flat = kind >= 8 && iabs(p1 - p0) <= 1 && iabs(q1 - q0) <= 1 && iabs(p2 - p0) <= 1 && iabs(q2 - q0) <= 1 &&
                   iabs(p3 - p0) <= 1 && iabs(q3 - q0) <= 1;
        if (kind == 16 && flat) {
            int p7 = s[-8 * ac], p6 = s[-7 * ac], p5 = s[-6 * ac], p4 = s[-5 * ac];
            int q4 = s[4 * ac], q5 = s[5 * ac], q6 = s[6 * ac], q7 = s[7 * ac];
            if (iabs(p4 - p0) <= 1 && iabs(q4 - q0) <= 1 && iabs(p5 - p0) <= 1 && iabs(q5 - q0) <= 1 &&
                iabs(p6 - p0) <= 1 && iabs(q6 - q0) <= 1 && iabs(p7 - p0) <= 1 && iabs(q7 - q0) <= 1) {
                s[-7 * ac] = (uint8_t)ROUND_POWER_OF_TWO(p7 * 7 + p6 * 2 + p5 + p4 + p3 + p2 + p1 + p0 + q0, 4);
                s[-6 * ac] = (uint8_t)ROUND_POWER_OF_TWO(p7 * 6 + p6 + p5 * 2 + p4 + p3 + p2 + p1 + p0 + q0 + q1, 4);
                s[-5 * ac] = (uint8_t)ROUND_POWER_OF_TWO(p7 * 5 + p6 + p5 + p4 * 2 + p3 + p2 + p1 + p0 + q0 + q1 + q2, 4);
                s[-4 * ac] = (uint8_t)ROUND_POWER_OF_TWO(p7 * 4 + p6 + p5 + p4 + p3 * 2 + p2 + p1 + p0 + q0 + q1 + q2 + q3, 4);
                s[-3 * ac] = (uint8_t)ROUND_POWER_OF_TWO(p7 * 3 + p6 + p5 + p4 + p3 + p2 * 2 + p1 + p0 + q0 + q1 + q2 + q3 + q4, 4);
                s[-2 * ac] = (uint8_t)ROUND_POWER_OF_TWO(p7 * 2 + p6 + p5 + p4 + p3 + p2 + p1 * 2 + p0 + q0 + q1 + q2 + q3 + q4 + q5, 4);
                s[-ac] = (uint8_t)ROUND_POWER_OF_TWO(p7 + p6 + p5 + p4 + p3 + p2 + p1 + p0 * 2 + q0 + q1 + q2 + q3 + q4 + q5 + q6, 4);
                s[0] = (uint8_t)ROUND_POWER_OF_TWO(p6 + p5 + p4 + p3 + p2 + p1 + p0 + q0 * 2 + q1 + q2 + q3 + q4 + q5 + q6 + q7, 4);
                s[ac] = (uint8_t)ROUND_POWER_OF_TWO(p5 + p4 + p3 + p2 + p1 + p0 + q0 + q1 * 2 + q2 + q3 + q4 + q5 + q6 + q7 * 2, 4);
                s[2 * ac] = (uint8_t)ROUND_POWER_OF_TWO(p4 + p3 + p2 + p1 + p0 + q0 + q1 + q2 * 2 + q3 + q4 + q5 + q6 + q7 * 3, 4);
                s[3 * ac] = (uint8_t)ROUND_POWER_OF_TWO(p3 + p2 + p1 + p0 + q0 + q1 + q2 + q3 * 2 + q4 + q5 + q6 + q7 * 4, 4);
                s[4 * ac] = (uint8_t)ROUND_POWER_OF_TWO(p2 + p1 + p0 + q0 + q1 + q2 + q3 + q4 * 2 + q5 + q6 + q7 * 5, 4);
                s[5 * ac] = (uint8_t)ROUND_POWER_OF_TWO(p1 + p0 + q0 + q1 + q2 + q3 + q4 + q5 * 2 + q6 + q7 * 6, 4);
                s[6 * ac] = (uint8_t)ROUND_POWER_OF_TWO(p0 + q0 + q1 + q2 + q3 + q4 + q5 + q6 * 2 + q7 * 7, 4);
                continue;
            }
        }
        if (flat) {
            s[-3 * ac] = (uint8_t)ROUND_POWER_OF_TWO(p3 + p3 + p3 + 2 * p2 + p1 + p0 + q0, 3);
            s[-2 * ac] = (uint8_t)ROUND_POWER_OF_TWO(p3 + p3 + p2 + 2 * p1 + p0 + q0 + q1, 3);
            s[-ac] = (uint8_t)ROUND_POWER_OF_TWO(p3 + p2 + p1 + 2 * p0 + q0 + q1 + q2, 3);
            s[0] = (uint8_t)ROUND_POWER_OF_TWO(p2 + p1 + p0 + 2 * q0 + q1 + q2 + q3, 3);
            s[ac] = (uint8_t)ROUND_POWER_OF_TWO(p1 + p0 + q0 + 2 * q1 + q2 + q3 + q3, 3);
            s[2 * ac] = (uint8_t)ROUND_POWER_OF_TWO(p0 + q0 + q1 + 2 * q2 + q3 + q3 + q3, 3);
            continue;
        }
        {
            int ps1 = (int8_t)(p1 ^ 0x80), ps0 = (int8_t)(p0 ^ 0x80), qs0 = (int8_t)(q0 ^ 0x80), qs1 = (int8_t)(q1 ^ 0x80);
            int hev = iabs(p1 - p0) > thresh || iabs(q1 - q0) > thresh;
            int filter = hev ? sclamp(ps1 - qs1) : 0;
            filter = sclamp(filter + 3 * (qs0 - ps0));
            int f1 = sclamp(filter + 4) >> 3, f2 = sclamp(filter + 3) >> 3;
            s[0] = (uint8_t)(sclamp(qs0 - f1) ^ 0x80);
            s[-ac] = (uint8_t)(sclamp(ps0 + f2) ^ 0x80);
            if (!hev) {
                filter = ROUND_POWER_OF_TWO(f1, 1);
                s[ac] = (uint8_t)(sclamp(qs1 - filter) ^ 0x80);
                s[-2 * ac] = (uint8_t)(sclamp(ps1 + filter) ^ 0x80);
            }
        }
    }
}

static void lf_build_masks(const struct vp9_ctx* d, const MODE_INFO* mi, int shift_y, int shift_uv, LOOP_FILTER_MASK* lfm) {
    int bs = mi->sb_type, txy = mi->tx_size, txuv = uv_txsize_lookup[bs][txy][1][1];
    int level = get_filter_level(d, mi);
    uint64_t *left_y = &lfm->left_y[txy], *above_y = &lfm->above_y[txy], *int4y = &lfm->int_4x4_y;
    uint16_t *left_uv = &lfm->left_uv[txuv], *above_uv = &lfm->above_uv[txuv], *int4uv = &lfm->int_4x4_uv;
    if (!level) return;
    {
        int w = num_8x8_blocks_wide_lookup[bs], h = num_8x8_blocks_high_lookup[bs], index = shift_y;
        for (int i = 0; i < h; i++) { memset(&lfm->lfl_y[index], level, w); index += 8; }
    }
    *above_y |= above_prediction_mask[bs] << shift_y;
    *above_uv |= (uint16_t)(above_prediction_mask_uv[bs] << shift_uv);
    *left_y |= left_prediction_mask[bs] << shift_y;
    *left_uv |= (uint16_t)(left_prediction_mask_uv[bs] << shift_uv);
    if (mi->skip && is_inter_block(mi)) return;
    *above_y |= (size_mask[bs] & above_64x64_txform_mask[txy]) << shift_y;
    *above_uv |= (uint16_t)((size_mask_uv[bs] & above_64x64_txform_mask_uv[txuv]) << shift_uv);
    *left_y |= (size_mask[bs] & left_64x64_txform_mask[txy]) << shift_y;
    *left_uv |= (uint16_t)((size_mask_uv[bs] & left_64x64_txform_mask_uv[txuv]) << shift_uv);
    if (txy == TX_4X4) *int4y |= size_mask[bs] << shift_y;
    if (txuv == TX_4X4) *int4uv |= (uint16_t)((size_mask_uv[bs] & 0xffff) << shift_uv);
}
static void lf_build_y_mask(const struct vp9_ctx* d, const MODE_INFO* mi, int shift_y, LOOP_FILTER_MASK* lfm) {
    int bs = mi->sb_type, txy = mi->tx_size;
    int level = get_filter_level(d, mi);
    uint64_t *left_y = &lfm->left_y[txy], *above_y = &lfm->above_y[txy], *int4y = &lfm->int_4x4_y;
    if (!level) return;
    {
        int w = num_8x8_blocks_wide_lookup[bs], h = num_8x8_blocks_high_lookup[bs], index = shift_y;
        for (int i = 0; i < h; i++) { memset(&lfm->lfl_y[index], level, w); index += 8; }
    }
    *above_y |= above_prediction_mask[bs] << shift_y;
    *left_y |= left_prediction_mask[bs] << shift_y;
    if (mi->skip && is_inter_block(mi)) return;
    *above_y |= (size_mask[bs] & above_64x64_txform_mask[txy]) << shift_y;
    *left_y |= (size_mask[bs] & left_64x64_txform_mask[txy]) << shift_y;
    if (txy == TX_4X4) *int4y |= size_mask[bs] << shift_y;
}

static void lf_setup_mask(struct vp9_ctx* d, int mi_row, int mi_col, LOOP_FILTER_MASK* lfm) {
    const int stride = d->mi_stride;
    MODE_INFO** mi8 = d->grid + mi_row * stride + mi_col;
    MODE_INFO **mip = mi8, **mip2;
    const int offset_32[] = { 4, (stride << 2) - 4, 4, -(stride << 2) - 4 };
    const int offset_16[] = { 2, (stride << 1) - 2, 2, -(stride << 1) - 2 };
    const int offset[] = { 1, stride - 1, 1, -stride - 1 };
    const int shift_32_y[] = { 0, 4, 32, 36 }, shift_16_y[] = { 0, 2, 16, 18 }, shift_8_y[] = { 0, 1, 8, 9 };
    const int shift_32_uv[] = { 0, 2, 8, 10 }, shift_16_uv[] = { 0, 1, 4, 5 };
    const int max_rows = mi_row + 8 > d->mi_rows ? d->mi_rows - mi_row : 8;
    const int max_cols = mi_col + 8 > d->mi_cols ? d->mi_cols - mi_col : 8;
    memset(lfm, 0, sizeof *lfm);
    switch (mip[0]->sb_type) {
    case BLOCK_64X64: lf_build_masks(d, mip[0], 0, 0, lfm); break;
    case BLOCK_64X32:
        lf_build_masks(d, mip[0], 0, 0, lfm);
        mip2 = mip + stride * 4;
        if (4 >= max_rows) break;
        lf_build_masks(d, mip2[0], 32, 8, lfm);
        break;
    case BLOCK_32X64:
        lf_build_masks(d, mip[0], 0, 0, lfm);
        mip2 = mip + 4;
        if (4 >= max_cols) break;
        lf_build_masks(d, mip2[0], 4, 2, lfm);
        break;
    default:
        for (int idx_32 = 0; idx_32 < 4; mip += offset_32[idx_32], ++idx_32) {
            int shift_y_32 = shift_32_y[idx_32], shift_uv_32 = shift_32_uv[idx_32];
            int c32 = (idx_32 & 1) << 2, r32 = (idx_32 >> 1) << 2;
            if (c32 >= max_cols || r32 >= max_rows) continue;
            switch (mip[0]->sb_type) {
            case BLOCK_32X32: lf_build_masks(d, mip[0], shift_y_32, shift_uv_32, lfm); break;
            case BLOCK_32X16:
                lf_build_masks(d, mip[0], shift_y_32, shift_uv_32, lfm);
                if (r32 + 2 >= max_rows) continue;
                mip2 = mip + stride * 2;
                lf_build_masks(d, mip2[0], shift_y_32 + 16, shift_uv_32 + 4, lfm);
                break;
            case BLOCK_16X32:
                lf_build_masks(d, mip[0], shift_y_32, shift_uv_32, lfm);
                if (c32 + 2 >= max_cols) continue;
                mip2 = mip + 2;
                lf_build_masks(d, mip2[0], shift_y_32 + 2, shift_uv_32 + 1, lfm);
                break;
            default:
                for (int idx_16 = 0; idx_16 < 4; mip += offset_16[idx_16], ++idx_16) {
                    int shift_y_16 = shift_y_32 + shift_16_y[idx_16], shift_uv_16 = shift_uv_32 + shift_16_uv[idx_16];
                    int c16 = c32 + ((idx_16 & 1) << 1), r16 = r32 + ((idx_16 >> 1) << 1);
                    if (c16 >= max_cols || r16 >= max_rows) continue;
                    switch (mip[0]->sb_type) {
                    case BLOCK_16X16: lf_build_masks(d, mip[0], shift_y_16, shift_uv_16, lfm); break;
                    case BLOCK_16X8:
                        lf_build_masks(d, mip[0], shift_y_16, shift_uv_16, lfm);
                        if (r16 + 1 >= max_rows) continue;
                        mip2 = mip + stride;
                        lf_build_y_mask(d, mip2[0], shift_y_16 + 8, lfm);
                        break;
                    case BLOCK_8X16:
                        lf_build_masks(d, mip[0], shift_y_16, shift_uv_16, lfm);
                        if (c16 + 1 >= max_cols) continue;
                        mip2 = mip + 1;
                        lf_build_y_mask(d, mip2[0], shift_y_16 + 1, lfm);
                        break;
                    default: {
                        int shift_y_8_0 = shift_y_16 + shift_8_y[0];
                        lf_build_masks(d, mip[0], shift_y_8_0, shift_uv_16, lfm);
                        mip += offset[0];
                        for (int idx_8 = 1; idx_8 < 4; mip += offset[idx_8], ++idx_8) {
                            int shift_y_8 = shift_y_16 + shift_8_y[idx_8];
                            int c8 = c16 + (idx_8 & 1), r8 = r16 + (idx_8 >> 1);
                            if (c8 >= max_cols || r8 >= max_rows) continue;
                            lf_build_y_mask(d, mip[0], shift_y_8, lfm);
                        }
                        break;
                    }
                    }
                }
                break;
            }
        }
        break;
    }
}

static void lf_adjust_mask(struct vp9_ctx* d, int mi_row, int mi_col, LOOP_FILTER_MASK* lfm) {
    lfm->left_y[TX_16X16] |= lfm->left_y[TX_32X32];
    lfm->above_y[TX_16X16] |= lfm->above_y[TX_32X32];
    lfm->left_uv[TX_16X16] |= lfm->left_uv[TX_32X32];
    lfm->above_uv[TX_16X16] |= lfm->above_uv[TX_32X32];
    lfm->left_y[TX_8X8] |= lfm->left_y[TX_4X4] & left_border;
    lfm->left_y[TX_4X4] &= ~left_border;
    lfm->above_y[TX_8X8] |= lfm->above_y[TX_4X4] & above_border;
    lfm->above_y[TX_4X4] &= ~above_border;
    lfm->left_uv[TX_8X8] |= lfm->left_uv[TX_4X4] & left_border_uv;
    lfm->left_uv[TX_4X4] &= (uint16_t)~left_border_uv;
    lfm->above_uv[TX_8X8] |= lfm->above_uv[TX_4X4] & above_border_uv;
    lfm->above_uv[TX_4X4] &= (uint16_t)~above_border_uv;
    if (mi_row + 8 > d->mi_rows) {
        const uint64_t rows = (uint64_t)(d->mi_rows - mi_row);
        const uint64_t mask_y = (((uint64_t)1 << (rows << 3)) - 1);
        const uint16_t mask_uv = (uint16_t)(((uint16_t)1 << (((rows + 1) >> 1) << 2)) - 1);
        for (int i = 0; i < TX_32X32; i++) {
            lfm->left_y[i] &= mask_y; lfm->above_y[i] &= mask_y;
            lfm->left_uv[i] &= mask_uv; lfm->above_uv[i] &= mask_uv;
        }
        lfm->int_4x4_y &= mask_y; lfm->int_4x4_uv &= mask_uv;
        if (rows == 1) { lfm->above_uv[TX_8X8] |= lfm->above_uv[TX_16X16]; lfm->above_uv[TX_16X16] = 0; }
        if (rows == 5) {
            lfm->above_uv[TX_8X8] |= lfm->above_uv[TX_16X16] & 0xff00;
            lfm->above_uv[TX_16X16] &= (uint16_t)~(lfm->above_uv[TX_16X16] & 0xff00);
        }
    }
    if (mi_col + 8 > d->mi_cols) {
        const uint64_t columns = (uint64_t)(d->mi_cols - mi_col);
        const uint64_t mask_y = (((1 << columns) - 1)) * 0x0101010101010101ULL;
        const uint16_t mask_uv = (uint16_t)(((1 << ((columns + 1) >> 1)) - 1) * 0x1111);
        const uint16_t mask_uv_int = (uint16_t)(((1 << (columns >> 1)) - 1) * 0x1111);
        for (int i = 0; i < TX_32X32; i++) {
            lfm->left_y[i] &= mask_y; lfm->above_y[i] &= mask_y;
            lfm->left_uv[i] &= mask_uv; lfm->above_uv[i] &= mask_uv;
        }
        lfm->int_4x4_y &= mask_y; lfm->int_4x4_uv &= mask_uv_int;
        if (columns == 1) { lfm->left_uv[TX_8X8] |= lfm->left_uv[TX_16X16]; lfm->left_uv[TX_16X16] = 0; }
        if (columns == 5) {
            lfm->left_uv[TX_8X8] |= (lfm->left_uv[TX_16X16] & 0xcccc);
            lfm->left_uv[TX_16X16] &= (uint16_t)~(lfm->left_uv[TX_16X16] & 0xcccc);
        }
    }
    if (mi_col == 0) {
        for (int i = 0; i < TX_32X32; i++) { lfm->left_y[i] &= 0xfefefefefefefefeULL; lfm->left_uv[i] &= 0xeeee; }
    }
}

/* Eine Ebene eines 64x64-Blocks filtern. nc = Spalten pro Zeile (8 oder 4), nr = Zeilen */
static void lf_plane(struct vp9_ctx* d, uint8_t* base, int stride, int mi_row, int uv, const LOOP_FILTER_MASK* lfm) {
    const struct loopfilter* lf = &d->lf;
    int nc = uv ? 4 : 8, nr = uv ? 4 : 8, lfl[64];
    uint64_t m16, m8, m4, mi4;
    if (uv) {
        for (int r = 0; r < 4; r++) for (int c = 0; c < 4; c++) lfl[r * 4 + c] = lfm->lfl_y[(2 * r) * 8 + 2 * c];
        m16 = lfm->left_uv[TX_16X16]; m8 = lfm->left_uv[TX_8X8]; m4 = lfm->left_uv[TX_4X4]; mi4 = lfm->int_4x4_uv;
    } else {
        for (int i = 0; i < 64; i++) lfl[i] = lfm->lfl_y[i];
        m16 = lfm->left_y[TX_16X16]; m8 = lfm->left_y[TX_8X8]; m4 = lfm->left_y[TX_4X4]; mi4 = lfm->int_4x4_y;
    }
    int unit = uv ? 2 : 1;    /* mi-Zeilen pro Ebenenzeile */
    /* Senkrechte Kanten */
    for (int r = 0; r < nr && mi_row + r * unit < d->mi_rows; r++) {
        uint8_t* row = base + (size_t)r * 8 * stride;
        for (int c = 0; c < nc; c++) {
            int bit = r * nc + c;
            int l = lfl[bit];
            int bl = lf->lfthr_mblim[l], li = lf->lfthr_lim[l], th = lf->lfthr_hev[l];
            uint8_t* s = row + c * 8;
            if ((m16 >> bit) & 1) lpf_edge(s, 1, stride, 8, 16, bl, li, th);
            else if ((m8 >> bit) & 1) lpf_edge(s, 1, stride, 8, 8, bl, li, th);
            else if ((m4 >> bit) & 1) lpf_edge(s, 1, stride, 8, 4, bl, li, th);
            if ((mi4 >> bit) & 1) lpf_edge(s + 4, 1, stride, 8, 4, bl, li, th);
        }
    }
    /* Waagerechte Kanten */
    if (uv) { m16 = lfm->above_uv[TX_16X16]; m8 = lfm->above_uv[TX_8X8]; m4 = lfm->above_uv[TX_4X4]; }
    else { m16 = lfm->above_y[TX_16X16]; m8 = lfm->above_y[TX_8X8]; m4 = lfm->above_y[TX_4X4]; }
    for (int r = 0; r < nr && mi_row + r * unit < d->mi_rows; r++) {
        uint8_t* row = base + (size_t)r * 8 * stride;
        int skip_int = uv && (mi_row + r * unit == d->mi_rows - 1);
        int top = (mi_row + r * unit == 0);
        for (int c = 0; c < nc; c++) {
            int bit = r * nc + c;
            int l = lfl[bit];
            int bl = lf->lfthr_mblim[l], li = lf->lfthr_lim[l], th = lf->lfthr_hev[l];
            uint8_t* s = row + c * 8;
            if (!top) {
                if ((m16 >> bit) & 1) lpf_edge(s, stride, 1, 8, 16, bl, li, th);
                else if ((m8 >> bit) & 1) lpf_edge(s, stride, 1, 8, 8, bl, li, th);
                else if ((m4 >> bit) & 1) lpf_edge(s, stride, 1, 8, 4, bl, li, th);
            }
            if (!skip_int && ((mi4 >> bit) & 1)) lpf_edge(s + 4 * stride, stride, 1, 8, 4, bl, li, th);
        }
    }
}

static void loop_filter_frame(struct vp9_ctx* d) {
    struct fbuf* nf = &d->fb[d->new_fb];
    LOOP_FILTER_MASK lfm;
    lf_frame_init(d, d->lf.filter_level);
    for (int mi_row = 0; mi_row < d->mi_rows; mi_row += 8)
        for (int mi_col = 0; mi_col < d->mi_cols; mi_col += 8) {
            lf_setup_mask(d, mi_row, mi_col, &lfm);
            lf_adjust_mask(d, mi_row, mi_col, &lfm);
            lf_plane(d, nf->p[0] + (size_t)mi_row * 8 * nf->stride[0] + mi_col * 8, nf->stride[0], mi_row, 0, &lfm);
            for (int p = 1; p < 3; p++)
                lf_plane(d, nf->p[p] + (size_t)mi_row * 4 * nf->stride[p] + mi_col * 4, nf->stride[p], mi_row, 1, &lfm);
        }
}

/* ───────── Bild-Ebene: Ausgabe, Referenzen, API ───────── */
static void out_release_held(struct vp9_ctx* d) {
    if (d->out_held >= 0) { fb_release(d, d->out_held); d->out_held = -1; }
}
static void out_push(struct vp9_ctx* d, int fbi) {
    /* uebernimmt eine Referenz des Aufrufers */
    if (d->outn == VP9_OUTQ) {
        fb_release(d, d->outq[0]);
        for (int i = 1; i < VP9_OUTQ; i++) d->outq[i - 1] = d->outq[i];
        d->outn--;
    }
    d->fb[fbi].serial = ++d->serial;
    d->outq[d->outn++] = fbi;
}

static int decode_frame(struct vp9_ctx* d, const uint8_t* data, int n) {
    int hb = 0;
    d->new_fb = -1;
    int sz = read_uncompressed_header(d, data, n, &hb);
    if (sz < 0) goto fail;
    if (sz == 0) {
        /* show_existing_frame: die Referenz aus dem Kopf geht an die Ausgabe */
        out_push(d, d->new_fb);
        d->new_fb = -1;
        return 0;
    }
    if (hb + sz > n) { SETERR(d, VP9_F_SYNTAX, "VP9: komprimierter Kopf ueberschreitet das Paket"); goto fail; }
    if (!frame_is_intra_only(d)) {
        for (int i = 0; i < 3; i++) {
            const struct fbuf* rf = &d->fb[d->frame_refs[i]];
            if (rf->w != d->width || rf->h != d->height) {
                SETERR(d, VP9_F_NICHT_UNTERSTUETZT, "VP9: Referenzbilder mit anderer Groesse (skalierte Vorhersage) werden nicht unterstuetzt");
                goto fail;
            }
        }
    }
    d->use_prev_frame_mvs = !d->error_res && d->width == d->last_width && d->height == d->last_height && !d->last_intra_only &&
                            d->last_show_frame && d->last_frame_type != 0;
    d->fc = d->frame_contexts[d->frame_context_idx];
    if (!d->fc.initialized) { SETERR(d, VP9_F_SYNTAX, "VP9: nicht initialisierter Entropiekontext"); goto fail; }
    if (read_compressed_header(d, data + hb, sz)) { SETERR(d, VP9_F_SYNTAX, "VP9: komprimierter Kopf beschaedigt"); goto fail; }
    if (d->err) goto fail;
    d->counting = !d->frame_parallel;
    memset(d->mip, 0, (size_t)d->mi_stride * (d->mi_rows + 1) * sizeof(MODE_INFO));
    memset(d->grid, 0, (size_t)d->mi_stride * (d->mi_rows + 1) * sizeof(MODE_INFO*));
    if (decode_tiles(d, data + hb + sz, data + n) < 0) goto fail;
    if (d->lf.filter_level) loop_filter_frame(d);
    if (!d->error_res && !d->frame_parallel) {
        adapt_all_coef_probs(d);
        if (!frame_is_intra_only(d)) { adapt_mode_probs(d); adapt_mv_probs(d, d->allow_hp); }
    }
    if (d->refresh_frame_context) d->frame_contexts[d->frame_context_idx] = d->fc;

    /* Referenzen aktualisieren */
    for (int i = 0; i < 8; i++)
        if (d->refresh_frame_flags & (1 << i)) {
            if (d->ref_map[i] >= 0) fb_release(d, d->ref_map[i]);
            d->ref_map[i] = d->new_fb;
            d->fb[d->new_fb].ref++;
        }
    if (d->show_frame) { d->fb[d->new_fb].ref++; out_push(d, d->new_fb); }
    fb_release(d, d->new_fb);
    d->new_fb = -1;
    d->last_width = d->width; d->last_height = d->height;
    d->last_show_frame = d->show_frame;
    d->mvcur ^= 1;
    if (d->seg.enabled) d->segcur ^= 1;
    return 0;
fail:
    if (d->new_fb >= 0) { fb_release(d, d->new_fb); d->new_fb = -1; }
    d->need_resync = 1;
    return -1;
}

struct vp9_ctx* vp9_neu(void) {
    struct vp9_ctx* d = (struct vp9_ctx*)V_ALLOC(sizeof *d);
    if (!d) return 0;
    vp9_zuruecksetzen(d);
    return d;
}
void vp9_zuruecksetzen(struct vp9_ctx* d) {
    out_release_held(d);
    for (int i = 0; i < d->outn; i++) fb_release(d, d->outq[i]);
    d->outn = 0;
    for (int i = 0; i < 8; i++) { if (d->ref_map[i] >= 0 && d->ref_map[i] < VP9_NFB && d->mip) fb_release(d, d->ref_map[i]); d->ref_map[i] = -1; }
    d->need_resync = 1; d->out_held = -1; d->new_fb = -1;
    d->last_width = d->last_height = 0; d->last_show_frame = 0; d->last_intra_only = 0; d->last_frame_type = 0;
    d->frame_type = 0; d->intra_only = 0; d->err = 0; d->errtext = 0;
    for (int i = 0; i < 4; i++) d->frame_contexts[i].initialized = 0;
}
void vp9_frei(struct vp9_ctx* d) {
    if (!d) return;
    for (int i = 0; i < VP9_NFB; i++) fb_free_mem(&d->fb[i]);
    free_context_buffers(d);
    V_FREE(d);
}

int vp9_sample(struct vp9_ctx* d, const uint8_t* data, int n) {
    int sizes[8], nf = 1, off = 0;
    out_release_held(d);
    d->err = 0; d->errtext = 0;
    if (n <= 0) return VP9_OK;
    sizes[0] = n;
    {   /* Superframe-Index */
        uint8_t last = data[n - 1];
        if ((last & 0xe0) == 0xc0) {
            int frames = (last & 7) + 1, mag = ((last >> 3) & 3) + 1, isz = 2 + mag * frames;
            if (n >= isz && data[n - isz] == last) {
                const uint8_t* x = data + n - isz + 1;
                nf = frames;
                int total = 0;
                for (int i = 0; i < frames; i++) {
                    int s = 0;
                    for (int j = 0; j < mag; j++) s |= *x++ << (8 * j);
                    sizes[i] = s; total += s;
                }
                if (total > n - isz) { SETERR(d, VP9_F_SYNTAX, "VP9: Superframe-Index ungueltig"); return d->err; }
            }
        }
    }
    for (int i = 0; i < nf; i++) {
        if (sizes[i] > 0 && decode_frame(d, data + off, sizes[i]) < 0) return d->err ? d->err : VP9_F_SYNTAX;
        off += sizes[i];
    }
    return VP9_OK;
}
int vp9_ausgabe(struct vp9_ctx* d, struct vp9_bild* out) {
    out_release_held(d);
    if (!d->outn) return 0;
    int fbi = d->outq[0];
    for (int i = 1; i < d->outn; i++) d->outq[i - 1] = d->outq[i];
    d->outn--;
    d->out_held = fbi;
    const struct fbuf* f = &d->fb[fbi];
    out->y = f->p[0]; out->u = f->p[1]; out->v = f->p[2];
    out->breite = f->w; out->hoehe = f->h;
    out->stride_y = f->stride[0]; out->stride_c = f->stride[1];
    out->serial = f->serial;
    return 1;
}
int vp9_breite(const struct vp9_ctx* d) { return d->width; }
int vp9_hoehe(const struct vp9_ctx* d) { return d->height; }
int vp9_letzter_fehler(const struct vp9_ctx* d) { return d->err; }
const char* vp9_fehlertext(const struct vp9_ctx* d) { return d->errtext ? d->errtext : (d->err ? "VP9: Fehler" : "VP9: kein Fehler"); }
