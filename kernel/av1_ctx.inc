/* SPDX-License-Identifier: MPL-2.0
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
/* Zustand des Decoders (Namen der Spezifikation, damit Abschnitt fuer Abschnitt vergleichbar bleibt) */

struct av1_ctx {
    int fehler; const char* fehlertext;
    struct av1_seq seq;
    int have_seq;

    /* Bitleser fuer Header */
    const uint8_t* bd; int bd_n; int bd_pos;    /* Daten, Laenge in Bytes, Position in Bits */

    /* OBU-Zustand */
    int SeenFrameHeader, TileNum, got_keyframe;
    int obu_temporal_id, obu_spatial_id;
    uint32_t serial;
    int PrevFrameID, temporal_unit_started, op_idc_set;
    struct av1_ref* outq[8]; struct av1_fg outq_fg[8]; int outq_n; /* gezeigte Bilder, noch nicht abgeholt */
    struct av1_ref* out_cur;                                         /* zuletzt abgeholtes Bild (bleibt bis zum naechsten Aufruf gueltig) */
    uint8_t* zeroseg; int zeroseg_n;
    struct av1_pic fgpic;
    int skip_frame; pel* gray; int gray_n;
    void* pool_mem[8]; size_t pool_sz[8];

    /* ---- Frame-Header ---- */
    int show_existing_frame, frame_to_show_map_idx, frame_type, FrameIsIntra, show_frame, showable_frame, error_resilient_mode;
    int disable_cdf_update, allow_screen_content_tools, force_integer_mv, current_frame_id, frame_size_override_flag;
    int order_hint, OrderHint, primary_ref_frame, refresh_frame_flags, allow_intrabc, allow_high_precision_mv, use_ref_frame_mvs;
    int ref_frame_idx[REFS_PER_FRAME], OrderHints[8], RefFrameSignBias[8];
    int interpolation_filter, is_motion_mode_switchable, disable_frame_end_update_cdf;
    int FrameWidth, FrameHeight, UpscaledWidth, RenderWidth, RenderHeight, MiCols, MiRows, use_superres, SuperresDenom;
    int TileColsLog2, TileRowsLog2, TileCols, TileRows, MiColStarts[MAX_TILE_COLS + 1], MiRowStarts[MAX_TILE_ROWS + 1];
    int context_update_tile_id, TileSizeBytes;
    int base_q_idx, DeltaQYDc, DeltaQUDc, DeltaQUAc, DeltaQVDc, DeltaQVAc, using_qmatrix, qm_y, qm_u, qm_v;
    int segmentation_enabled, segmentation_update_map, segmentation_temporal_update, segmentation_update_data;
    uint8_t FeatureEnabled[8][8]; int16_t FeatureData[8][8];
    int SegIdPreSkip, LastActiveSegId;
    int delta_q_present, delta_q_res, delta_lf_present, delta_lf_res, delta_lf_multi;
    int CodedLossless, AllLossless, LosslessArray[8], SegQMLevel[3][8];
    int loop_filter_level[4], loop_filter_sharpness, loop_filter_delta_enabled; int8_t loop_filter_ref_deltas[8], loop_filter_mode_deltas[2];
    int cdef_on, cdef_damping, cdef_bits, cdef_y_pri_strength[8], cdef_y_sec_strength[8], cdef_uv_pri_strength[8], cdef_uv_sec_strength[8];
    int FrameRestorationType[3], UsesLr, LoopRestorationSize[3];
    int TxMode, reference_select, skip_mode_present, SkipModeFrame[2], allow_warped_motion, reduced_tx_set;
    int GmType[8]; int32_t gm_params[8][6], PrevGmParams[8][6];
    struct av1_fg fg;
    int TgStart, TgEnd;

    /* ---- Referenzbilder ---- */
    struct av1_ref* ref[NUM_REF_FRAMES];
    int RefValid[NUM_REF_FRAMES], RefOrderHint[NUM_REF_FRAMES];
    struct av1_ref* cur;                /* Bild, das gerade dekodiert wird */
    struct av1_cdfs* cdf;               /* Frame-CDFs */
    struct av1_cdfs* tcdf;              /* CDFs der laufenden Kachel */
    struct av1_cdfs* scdf;              /* gesicherte CDFs (context_update_tile_id) */
    int have_scdf;

    /* ---- Bild-/Frame-weite Felder ---- */
    struct av1_pic CurrFrame;           /* Rekonstruktion */
    struct av1_pic CdefFrame, UpCdef, UpCurr, LrFrame;  /* Nachfilter-Stufen (Zwischenspeicher, wiederverwendet) */
    int mi_stride, mi_rows_a;           /* Zeilenabstand/-zahl der Mi-Felder (aufgerundet auf 32) */
    struct av1_mi* mi;
    uint8_t* tx_types;                  /* je 4x4 Luma */
    uint8_t* lf_txsz[3];                /* je 4x4 der Ebene */
    uint8_t* PrevSegmentIds;
    int8_t* cdef_idx;                   /* je 64x64 */
    int cdef_stride;
    struct av1_lrunit* lr[3]; int lr_cols[3], lr_rows[3];
    int16_t* MotionFieldMvs[8];         /* [ref][(y8*w8+x8)*2+comp] */
    int mf_alloc;
    int alloc_w, alloc_h;               /* belegte Mi-Masse */
    uint8_t* above_level[3]; uint8_t* above_dc[3]; uint8_t* above_segpred;
    uint8_t* left_level[3]; uint8_t* left_dc[3]; uint8_t* left_segpred;
    uint16_t* above_pal[2]; uint16_t* left_pal[2];   /* [plane][pos*8+i] */
    int ctx_alloc_cols, ctx_alloc_rows;

    /* ---- Kachel ---- */
    int MiRowStart, MiRowEnd, MiColStart, MiColEnd, CurrentQIndex, DeltaLF[4], ReadDeltas;
    int RefSgrXqd[3][2], RefLrWiener[3][2][3];
    uint8_t BlockDecoded[3][35][35];    /* [plane][y+1][x+1] */
    /* Symbol-Decoder */
    const uint8_t* ec_start; const uint8_t* ec_pos; const uint8_t* ec_end; int dbg_tile_bad; uint64_t ec_dif; unsigned ec_rng; int ec_cnt; int ec_update;

    /* ---- Block ---- */
    int MiRow, MiCol, MiSize, HasChroma, AvailU, AvailL, AvailUChroma, AvailLChroma;
    int skip, skip_mode, segment_id, Lossless, is_inter, use_intrabc, YMode, UVMode, AngleDeltaY, AngleDeltaUV;
    int use_filter_intra, filter_intra_mode, CflAlphaU, CflAlphaV, PaletteSizeY, PaletteSizeUV;
    uint16_t palette_colors_y[8], palette_colors_u[8], palette_colors_v[8];
    uint8_t ColorMapY[64][64], ColorMapUV[64][64];
    int TxSize, RefFrame[2], Mv[2][2], PredMv[2][2], RefMvIdx, interp_filter[2], motion_mode, interintra, interintra_mode;
    int wedge_interintra, wedge_index, wedge_sign, mask_type, compound_type, comp_group_idx, compound_idx;
    int LeftRefFrame[2], AboveRefFrame[2], LeftIntra, AboveIntra, LeftSingle, AboveSingle;
    int NumMvFound, NewMvCount, RefStackMv[MAX_REF_MV_STACK_SIZE + 2][2][2], WeightStack[MAX_REF_MV_STACK_SIZE + 2], GlobalMvs[2][2];
    int DrlCtxStack[MAX_REF_MV_STACK_SIZE + 2], NewMvContext, RefMvContext, ZeroMvContext, FoundMatch, CloseMatches, TotalMatches;
    int RefIdCount[2], RefDiffCount[2], RefIdMvs[2][2][2], RefDiffMvs[2][2][2];
    int NumSamples, NumSamplesScanned, CandList[LEAST_SQUARES_SAMPLES_MAX][4];
    int LocalValid, LocalWarpParams[6];
    int MaxLumaW, MaxLumaH;
    int PlaneTxType;
    int32_t Quant[1024];
    int ColorOrder[8], ColorContextHash;
    int IsInterIntra;
};
