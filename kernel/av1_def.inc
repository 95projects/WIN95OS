/* SPDX-License-Identifier: MPL-2.0
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
/* Aufzaehlungen, Konstanten und Datenstrukturen des AV1-Decoders (Namen wie in der AV1-Spezifikation). */

/* Blockgroessen */
enum { BLOCK_4X4, BLOCK_4X8, BLOCK_8X4, BLOCK_8X8, BLOCK_8X16, BLOCK_16X8, BLOCK_16X16, BLOCK_16X32, BLOCK_32X16, BLOCK_32X32,
       BLOCK_32X64, BLOCK_64X32, BLOCK_64X64, BLOCK_64X128, BLOCK_128X64, BLOCK_128X128, BLOCK_4X16, BLOCK_16X4, BLOCK_8X32,
       BLOCK_32X8, BLOCK_16X64, BLOCK_64X16, BLOCK_SIZES, BLOCK_INVALID = BLOCK_SIZES };
enum { PARTITION_NONE, PARTITION_HORZ, PARTITION_VERT, PARTITION_SPLIT, PARTITION_HORZ_A, PARTITION_HORZ_B, PARTITION_VERT_A,
       PARTITION_VERT_B, PARTITION_HORZ_4, PARTITION_VERT_4 };
/* Transformgroessen */
enum { TX_4X4, TX_8X8, TX_16X16, TX_32X32, TX_64X64, TX_4X8, TX_8X4, TX_8X16, TX_16X8, TX_16X32, TX_32X16, TX_32X64, TX_64X32,
       TX_4X16, TX_16X4, TX_8X32, TX_32X8, TX_16X64, TX_64X16, TX_SIZES_ALL };
#define TX_SIZES 5
enum { ONLY_4X4, TX_MODE_LARGEST, TX_MODE_SELECT };
/* Transformarten */
enum { DCT_DCT, ADST_DCT, DCT_ADST, ADST_ADST, FLIPADST_DCT, DCT_FLIPADST, FLIPADST_FLIPADST, ADST_FLIPADST, FLIPADST_ADST, IDTX,
       V_DCT, H_DCT, V_ADST, H_ADST, V_FLIPADST, H_FLIPADST };
enum { TX_SET_DCTONLY, TX_SET_INTRA_1, TX_SET_INTRA_2 };
#define TX_SET_INTER_1 1
#define TX_SET_INTER_2 2
#define TX_SET_INTER_3 3
enum { TX_CLASS_2D, TX_CLASS_HORIZ, TX_CLASS_VERT };
/* Modi */
enum { DC_PRED, V_PRED, H_PRED, D45_PRED, D135_PRED, D113_PRED, D157_PRED, D203_PRED, D67_PRED, SMOOTH_PRED, SMOOTH_V_PRED,
       SMOOTH_H_PRED, PAETH_PRED, UV_CFL_PRED, NEARESTMV = 14, NEARMV, GLOBALMV, NEWMV, NEAREST_NEARESTMV, NEAR_NEARMV,
       NEAREST_NEWMV, NEW_NEARESTMV, NEAR_NEWMV, NEW_NEARMV, GLOBAL_GLOBALMV, NEW_NEWMV };
#define INTRA_MODES 13
/* Referenzbilder */
enum { NONE = -1, INTRA_FRAME = 0, LAST_FRAME, LAST2_FRAME, LAST3_FRAME, GOLDEN_FRAME, BWDREF_FRAME, ALTREF2_FRAME, ALTREF_FRAME };
#define REFS_PER_FRAME 7
#define TOTAL_REFS_PER_FRAME 8
#define NUM_REF_FRAMES 8
#define PRIMARY_REF_NONE 7
enum { KEY_FRAME, INTER_FRAME, INTRA_ONLY_FRAME, SWITCH_FRAME };
enum { EIGHTTAP, EIGHTTAP_SMOOTH, EIGHTTAP_SHARP, BILINEAR, SWITCHABLE };
enum { SIMPLE, OBMC, LOCALWARP };
enum { COMPOUND_WEDGE, COMPOUND_DIFFWTD, COMPOUND_AVERAGE, COMPOUND_INTRA, COMPOUND_DISTANCE };
enum { II_DC_PRED, II_V_PRED, II_H_PRED, II_SMOOTH_PRED };
enum { IDENTITY, TRANSLATION, ROTZOOM, AFFINE };
enum { WEDGE_HORIZONTAL, WEDGE_VERTICAL, WEDGE_OBLIQUE27, WEDGE_OBLIQUE63, WEDGE_OBLIQUE117, WEDGE_OBLIQUE153 };
enum { RESTORE_NONE, RESTORE_WIENER, RESTORE_SGRPROJ, RESTORE_SWITCHABLE };
enum { SINGLE_REFERENCE, COMPOUND_REFERENCE };
enum { UNIDIR_COMP_REFERENCE, BIDIR_COMP_REFERENCE };
enum { MV_JOINT_ZERO, MV_JOINT_HNZVZ, MV_JOINT_HZVNZ, MV_JOINT_HNZVNZ };
enum { SEG_LVL_ALT_Q, SEG_LVL_ALT_LF_Y_V, SEG_LVL_REF_FRAME = 5, SEG_LVL_SKIP, SEG_LVL_GLOBALMV, SEG_LVL_MAX };
enum { OBU_SEQUENCE_HEADER = 1, OBU_TEMPORAL_DELIMITER, OBU_FRAME_HEADER, OBU_TILE_GROUP, OBU_METADATA, OBU_FRAME, OBU_REDUNDANT_FRAME_HEADER,
       OBU_TILE_LIST, OBU_PADDING = 15 };
enum { CP_BT_709 = 1, CP_UNSPECIFIED = 2 };
enum { TC_UNSPECIFIED = 2, TC_SRGB = 13 };
enum { MC_IDENTITY = 0, MC_UNSPECIFIED = 2 };

#define MAX_FRAME_DISTANCE 31
#define MAX_LOOP_FILTER 63
#define SIG_COEF_CONTEXTS_2D 26
#define MAX_SEGMENTS 8
#define MAX_TILE_WIDTH 4096
#define MAX_TILE_AREA (4096 * 2304)
#define MAX_TILE_ROWS 64
#define MAX_TILE_COLS 64
#define WARPEDMODEL_PREC_BITS 16
#define SUPERRES_NUM 8
#define SUPERRES_DENOM_MIN 9
#define SUPERRES_DENOM_BITS 3
#define MV_BORDER 128
#define REF_CAT_LEVEL 640
#define MAX_REF_MV_STACK_SIZE 8
#define LEAST_SQUARES_SAMPLES_MAX 8
#define PALETTE_COLORS 8
#define FRAME_LF_COUNT 4
#define MI_SIZE 4
#define MI_SIZE_LOG2 2

#ifdef AV1_HOST
#define A1_ERR(c, code, txt) do { (c)->fehler = (code); (c)->fehlertext = (txt); } while (0)
#else
#define A1_ERR(c, code, txt) do { (c)->fehler = (code); (c)->fehlertext = (txt); } while (0)
#endif

typedef uint16_t pel;

static inline int Min(int a, int b) { return a < b ? a : b; }
static inline int Max(int a, int b) { return a > b ? a : b; }
static inline int Clip3(int lo, int hi, int x) { return x < lo ? lo : x > hi ? hi : x; }
static inline int Abs(int x) { return x < 0 ? -x : x; }
static inline int64_t Clip3_64(int64_t lo, int64_t hi, int64_t x) { return x < lo ? lo : x > hi ? hi : x; }
static inline int Round2(int x, int n) { return n == 0 ? x : (x + (1 << (n - 1))) >> n; }
static inline int64_t Round2_64(int64_t x, int n) { return n == 0 ? x : (x + ((int64_t)1 << (n - 1))) >> n; }
static inline int Round2Signed(int x, int n) { return x >= 0 ? Round2(x, n) : -Round2(-x, n); }
static inline int64_t Round2Signed64(int64_t x, int n) { return x >= 0 ? Round2_64(x, n) : -Round2_64(-x, n); }
static inline int FloorLog2(uint32_t x) { int s = 0; while (x > 1) { x >>= 1; s++; } return s; }
static inline int CeilLog2(uint32_t x) { if (x < 2) return 0; int i = 1; uint32_t p = 2; while (p < x) { i++; p <<= 1; } return i; }

/* Bildspeicher (eine Farbebene = ein pel-Feld mit eigenem Zeilenabstand) */
struct av1_pic {
    pel* p[3];
    int stride[3];
    int w[3], h[3];             /* nutzbare (sichtbare) Groesse je Ebene */
    int nplanes;
    void* mem; size_t memsz;
};

struct av1_fg {                 /* Filmkorn-Parameter (Spezifikation 5.9.30) */
    int apply_grain, grain_seed, update_grain;
    int num_y_points; uint8_t point_y_value[16], point_y_scaling[16];
    int chroma_scaling_from_luma;
    int num_cb_points; uint8_t point_cb_value[16], point_cb_scaling[16];
    int num_cr_points; uint8_t point_cr_value[16], point_cr_scaling[16];
    int grain_scaling_minus_8, ar_coeff_lag;
    int ar_coeffs_y_plus_128[24], ar_coeffs_cb_plus_128[25], ar_coeffs_cr_plus_128[25];
    int ar_coeff_shift_minus_6, grain_scale_shift;
    int cb_mult, cb_luma_mult, cb_offset, cr_mult, cr_luma_mult, cr_offset;
    int overlap_flag, clip_to_restricted_range;
};

/* Ein gespeichertes Bild samt allem, was spaetere Bilder davon erben (Referenzbild-Platz; zaehlt Verweise) */
struct av1_ref {
    int refcnt;
    struct av1_pic pic;         /* LrFrame, nach Super-Aufloesung */
    int UpscaledWidth, FrameWidth, FrameHeight, RenderWidth, RenderHeight, MiCols, MiRows;
    int FrameType, SubX, SubY, BitDepth, NumPlanes, OrderHint, FrameId, showable;
    uint8_t SavedOrderHints[8];
    int8_t* SavedRefFrames;     /* je 8x8-Block (Zeile/Spalte ungerade) */
    int16_t* SavedMvs;          /* [(y8*w8+x8)*2+comp] */
    uint8_t* SavedSegmentIds;   /* je 4x4, Zeilenabstand MiCols */
    int32_t SavedGmParams[8][6];
    int8_t lf_ref_deltas[8], lf_mode_deltas[2];
    uint8_t FeatureEnabled[8][8]; int16_t FeatureData[8][8];
    struct av1_fg fg;
    struct av1_cdfs* cdfs;
};

/* Pro 4x4-Block gespeicherte Modusinformation */
struct av1_mi {
    uint8_t MiSize, YMode, uv_mode, skip, skip_mode, is_inter, segment_id, tx_size, inter_tx_size;
    uint8_t interp[2], comp_group_idx, compound_idx, pal[2], written, mode_flags;
    int8_t ref[2];
    int8_t delta_lf[4];
    int16_t mv[2][2];
};

struct av1_lrunit { uint8_t type, sgr_set; int8_t wiener[2][3]; int8_t xqd[2]; };

struct av1_seq {
    int valid;
    int seq_profile, still_picture, reduced_still_picture_header;
    int timing_info_present_flag, decoder_model_info_present_flag, equal_picture_interval;
    int buffer_removal_time_length_minus_1, frame_presentation_time_length_minus_1;
    int operating_points_cnt_minus_1, operating_point_idc[32], decoder_model_present_for_this_op[32];
    int OperatingPointIdc;
    int frame_width_bits_minus_1, frame_height_bits_minus_1, max_frame_width_minus_1, max_frame_height_minus_1;
    int frame_id_numbers_present_flag, delta_frame_id_length_minus_2, additional_frame_id_length_minus_1;
    int use_128x128_superblock, enable_filter_intra, enable_intra_edge_filter, enable_interintra_compound, enable_masked_compound;
    int enable_warped_motion, enable_dual_filter, enable_order_hint, enable_jnt_comp, enable_ref_frame_mvs;
    int seq_force_screen_content_tools, seq_force_integer_mv, OrderHintBits;
    int enable_superres, enable_cdef, enable_restoration, film_grain_params_present;
    int BitDepth, mono_chrome, NumPlanes, subsampling_x, subsampling_y, color_primaries, transfer_characteristics, matrix_coefficients;
    int color_range, separate_uv_delta_q, chroma_sample_position;
};
