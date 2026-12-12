/* SPDX-License-Identifier: MPL-2.0
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
/* Block-Parsing (Spezifikation 5.11): Kachel, Partition, Block, Modus-Info (intra), Segment-IDs, CDEF, Delta-Q/LF, Transformgroesse, Paletten */

#define SYM(arr) ec_sym(c, (arr), (int)(sizeof(arr) / sizeof((arr)[0])) - 1)
#define T (c->tcdf)

#include "av1_mvp.inc"

/* Vorwaertsdeklarationen (Vorhersage/Rekonstruktion in eigenen Dateien) */
static void predict_intra(struct av1_ctx* c, int plane, int x, int y, int haveLeft, int haveAbove, int haveAboveRt, int haveBelowLt, int mode, int log2W, int log2H);
static void predict_inter(struct av1_ctx* c, int plane, int baseX, int baseY, int w, int h, int candRow, int candCol);
static void predict_palette(struct av1_ctx* c, int plane, int startX, int startY, int x, int y, int txSz);
static void predict_chroma_from_luma(struct av1_ctx* c, int plane, int startX, int startY, int txSz);
static void reconstruct(struct av1_ctx* c, int plane, int startX, int startY, int txSz);

#ifdef AV1_TILECHECK
static long g_stat[40];
static const char* g_statname[40] = { "Bloecke", "intra", "inter", "intrabc", "palette Y", "palette UV", "filterintra", "cfl", "skip", "skip_mode", "compound", "interintra", "wedge/diffwtd", "obmc", "localwarp", "globalmv", "switchable interp", "var-tx", "segmentation", "deltaq", "deltalf", "lr wiener", "lr sgr", "tx 64", "idtx", "lossless", "angle", "dual filter", "distance", "diffwtd" };
#define STAT(n) (g_stat[n]++)
static void stat_print(void) { fprintf(stderr, "Statistik:"); for (int i = 0; i < 30; i++) if (g_stat[i]) fprintf(stderr, " %s=%ld", g_statname[i], g_stat[i]); fprintf(stderr, "\n"); }
#else
#define STAT(n) ((void)0)
#endif

static inline int ec_ns(struct av1_ctx* c, int n) {
    int w = FloorLog2(n) + 1;
    int m = (1 << w) - n;
    int v = ec_lit(c, w - 1);
    if (v < m) return v;
    int extra = ec_lit(c, 1);
    return (v << 1) - m + extra;
}

static inline int get_plane_residual_size(const struct av1_ctx* c, int subsize, int plane) {
    int sx = plane > 0 ? c->seq.subsampling_x : 0, sy = plane > 0 ? c->seq.subsampling_y : 0;
    return Subsampled_Size[subsize][sx][sy];
}

#define BD(pl, y, x) (c->BlockDecoded[pl][(y) + 1][(x) + 1])

static inline int seg_feature_active(const struct av1_ctx* c, int feature) {
    return c->segmentation_enabled && c->FeatureEnabled[c->segment_id][feature];
}

/* ---------------- Kontexte loeschen ---------------- */
static void clear_above_context(struct av1_ctx* c) {
    size_t n = (size_t)c->ctx_alloc_cols + 64;
    for (int p = 0; p < 3; p++) { memset(c->above_level[p], 0, n); memset(c->above_dc[p], 0, n); }
    memset(c->above_segpred, 0, n);
}
static void clear_left_context(struct av1_ctx* c) {
    size_t n = (size_t)c->ctx_alloc_rows + 64;
    for (int p = 0; p < 3; p++) { memset(c->left_level[p], 0, n); memset(c->left_dc[p], 0, n); }
    memset(c->left_segpred, 0, n);
}

static void clear_block_decoded_flags(struct av1_ctx* c, int r, int col, int sbSize4) {
    for (int plane = 0; plane < c->seq.NumPlanes; plane++) {
        int subX = plane > 0 ? c->seq.subsampling_x : 0, subY = plane > 0 ? c->seq.subsampling_y : 0;
        int sbWidth4 = (c->MiColEnd - col) >> subX, sbHeight4 = (c->MiRowEnd - r) >> subY;
        for (int y = -1; y <= (sbSize4 >> subY); y++)
            for (int x = -1; x <= (sbSize4 >> subX); x++) {
                if (y < 0 && x < sbWidth4) BD(plane, y, x) = 1;
                else if (x < 0 && y < sbHeight4) BD(plane, y, x) = 1;
                else BD(plane, y, x) = 0;
            }
        BD(plane, sbSize4 >> subY, -1) = 0;
    }
}

static void clear_cdef(struct av1_ctx* c, int r, int col) {
    c->cdef_idx[(r >> 4) * c->cdef_stride + (col >> 4)] = -1;
    if (c->seq.use_128x128_superblock) {
        c->cdef_idx[(r >> 4) * c->cdef_stride + (col >> 4) + 1] = -1;
        c->cdef_idx[((r >> 4) + 1) * c->cdef_stride + (col >> 4)] = -1;
        c->cdef_idx[((r >> 4) + 1) * c->cdef_stride + (col >> 4) + 1] = -1;
    }
}

static void read_cdef(struct av1_ctx* c) {
    if (c->skip || c->CodedLossless || !c->seq.enable_cdef || c->allow_intrabc) return;
    int r = c->MiRow & ~15, col = c->MiCol & ~15;
    int8_t* p = &c->cdef_idx[(r >> 4) * c->cdef_stride + (col >> 4)];
    if (*p == -1) {
        int v = ec_lit(c, c->cdef_bits);
        int w4 = BW4(c->MiSize), h4 = BH4(c->MiSize);
        for (int i = r; i < r + h4; i += 16)
            for (int j = col; j < col + w4; j += 16) c->cdef_idx[(i >> 4) * c->cdef_stride + (j >> 4)] = (int8_t)v;
    }
}

static void read_delta_qindex(struct av1_ctx* c) {
    int sbSize = c->seq.use_128x128_superblock ? BLOCK_128X128 : BLOCK_64X64;
    if (c->MiSize == sbSize && c->skip) return;
    if (c->ReadDeltas) {
        int a = SYM(T->delta_q);
        if (a == 3) {
            int rem = ec_lit(c, 3) + 1;
            int bits = ec_lit(c, rem);
            a = bits + (1 << rem) + 1;
        }
        if (a) {
            int sign = ec_lit(c, 1);
            int red = sign ? -a : a;
            c->CurrentQIndex = Clip3(1, 255, c->CurrentQIndex + (red * (1 << c->delta_q_res)));
        }
    }
}

static void read_delta_lf(struct av1_ctx* c) {
    int sbSize = c->seq.use_128x128_superblock ? BLOCK_128X128 : BLOCK_64X64;
    if (c->MiSize == sbSize && c->skip) return;
    if (c->ReadDeltas && c->delta_lf_present) {
        int cnt = 1;
        if (c->delta_lf_multi) cnt = c->seq.NumPlanes > 1 ? FRAME_LF_COUNT : FRAME_LF_COUNT - 2;
        for (int i = 0; i < cnt; i++) {
            int a = c->delta_lf_multi ? SYM(T->delta_lf_multi[i]) : SYM(T->delta_lf);
            int d;
            if (a == 3) {
                int n = ec_lit(c, 3) + 1;
                int bits = ec_lit(c, n);
                d = bits + (1 << n) + 1;
            } else d = a;
            if (d) {
                int sign = ec_lit(c, 1);
                int red = sign ? -d : d;
                c->DeltaLF[i] = Clip3(-MAX_LOOP_FILTER, MAX_LOOP_FILTER, c->DeltaLF[i] + (red * (1 << c->delta_lf_res)));
            }
        }
    }
}

/* ---------------- Segment-IDs ---------------- */
static int neg_deinterleave(int diff, int ref, int max) {
    if (!ref) return diff;
    if (ref >= max - 1) return max - diff - 1;
    if (2 * ref < max) {
        if (diff <= 2 * ref) return (diff & 1) ? ref + ((diff + 1) >> 1) : ref - (diff >> 1);
        return diff;
    }
    if (diff <= 2 * (max - ref - 1)) return (diff & 1) ? ref + ((diff + 1) >> 1) : ref - (diff >> 1);
    return max - (diff + 1);
}

static void read_segment_id(struct av1_ctx* c) {
    int prevUL = -1, prevU = -1, prevL = -1;
    if (c->AvailU && c->AvailL) prevUL = miat(c, c->MiRow - 1, c->MiCol - 1)->segment_id;
    if (c->AvailU) prevU = miat(c, c->MiRow - 1, c->MiCol)->segment_id;
    if (c->AvailL) prevL = miat(c, c->MiRow, c->MiCol - 1)->segment_id;
    int pred;
    if (prevU == -1) pred = prevL == -1 ? 0 : prevL;
    else if (prevL == -1) pred = prevU;
    else pred = prevUL == prevU ? prevU : prevL;
    if (c->skip) { c->segment_id = pred; return; }
    int ctx;
    if (prevUL < 0) ctx = 0;
    else if (prevUL == prevU && prevUL == prevL) ctx = 2;
    else if (prevUL == prevU || prevUL == prevL || prevU == prevL) ctx = 1;
    else ctx = 0;
    int v = SYM(T->segment_id[ctx]);
    int s = neg_deinterleave(v, pred, c->LastActiveSegId + 1);
    c->segment_id = Clip3(0, c->LastActiveSegId, s);
}

static void intra_segment_id(struct av1_ctx* c) {
    if (c->segmentation_enabled) read_segment_id(c);
    else c->segment_id = 0;
    c->Lossless = c->LosslessArray[c->segment_id];
}

static int get_segment_id(const struct av1_ctx* c) {
    int bw4 = BW4(c->MiSize), bh4 = BH4(c->MiSize);
    int xMis = Min(c->MiCols - c->MiCol, bw4), yMis = Min(c->MiRows - c->MiRow, bh4);
    int seg = 7;
    for (int y = 0; y < yMis; y++)
        for (int x = 0; x < xMis; x++) seg = Min(seg, c->PrevSegmentIds[(size_t)(c->MiRow + y) * c->MiCols + c->MiCol + x]);
    return seg;
}

static void inter_segment_id(struct av1_ctx* c, int preSkip) {
    if (c->segmentation_enabled) {
        int predictedSegmentId = get_segment_id(c);
        if (c->segmentation_update_map) {
            if (preSkip && !c->SegIdPreSkip) { c->segment_id = 0; return; }
            int bw4 = BW4(c->MiSize), bh4 = BH4(c->MiSize);
            if (!preSkip) {
                if (c->skip) {
                    for (int i = 0; i < bw4; i++) c->above_segpred[c->MiCol + i] = 0;
                    for (int i = 0; i < bh4; i++) c->left_segpred[c->MiRow + i] = 0;
                    read_segment_id(c);
                    return;
                }
            }
            if (c->segmentation_temporal_update == 1) {
                int ctx = c->left_segpred[c->MiRow] + c->above_segpred[c->MiCol];
                int pr = SYM(T->segment_id_predicted[ctx]);
                if (pr) c->segment_id = predictedSegmentId;
                else read_segment_id(c);
                for (int i = 0; i < bw4; i++) c->above_segpred[c->MiCol + i] = (uint8_t)pr;
                for (int i = 0; i < bh4; i++) c->left_segpred[c->MiRow + i] = (uint8_t)pr;
            } else read_segment_id(c);
        } else c->segment_id = predictedSegmentId;
    } else c->segment_id = 0;
}

/* ---------------- Skip ---------------- */
static void read_skip_mode(struct av1_ctx* c) {
    if (seg_feature_active(c, SEG_LVL_SKIP) || seg_feature_active(c, SEG_LVL_REF_FRAME) || seg_feature_active(c, SEG_LVL_GLOBALMV) ||
        !c->skip_mode_present || BLKW(c->MiSize) < 8 || BLKH(c->MiSize) < 8) {
        c->skip_mode = 0;
    } else {
        int ctx = 0;
        if (c->AvailU) ctx += miat(c, c->MiRow - 1, c->MiCol)->skip_mode;
        if (c->AvailL) ctx += miat(c, c->MiRow, c->MiCol - 1)->skip_mode;
        c->skip_mode = SYM(T->skip_mode[ctx]);
    }
}

static void read_skip(struct av1_ctx* c) {
    if (c->SegIdPreSkip && seg_feature_active(c, SEG_LVL_SKIP)) c->skip = 1;
    else {
        int ctx = 0;
        if (c->AvailU) ctx += miat(c, c->MiRow - 1, c->MiCol)->skip;
        if (c->AvailL) ctx += miat(c, c->MiRow, c->MiCol - 1)->skip;
        c->skip = SYM(T->skip[ctx]);
    }
}

/* ---------------- Transformgroesse ---------------- */
static int get_above_tx_width(const struct av1_ctx* c, int row, int col) {
    if (row == c->MiRow) {
        if (!c->AvailU) return 64;
        const struct av1_mi* m = miat(c, row - 1, col);
        if (m->skip && m->is_inter) return BLKW(m->MiSize);
    }
    return Tx_Width[miat(c, row - 1, col)->inter_tx_size];
}
static int get_left_tx_height(const struct av1_ctx* c, int row, int col) {
    if (col == c->MiCol) {
        if (!c->AvailL) return 64;
        const struct av1_mi* m = miat(c, row, col - 1);
        if (m->skip && m->is_inter) return BLKH(m->MiSize);
    }
    return Tx_Height[miat(c, row, col - 1)->inter_tx_size];
}

static int find_tx_size(int w, int h) {
    int t;
    for (t = 0; t < TX_SIZES_ALL; t++) if (Tx_Width[t] == w && Tx_Height[t] == h) break;
    return t;
}

static void read_tx_size(struct av1_ctx* c, int allowSelect) {
    if (c->Lossless) { c->TxSize = TX_4X4; return; }
    int maxRect = Max_Tx_Size_Rect[c->MiSize];
    int maxDepth = Max_Tx_Depth[c->MiSize];
    c->TxSize = maxRect;
    if (c->MiSize > BLOCK_4X4 && allowSelect && c->TxMode == TX_MODE_SELECT) {
        int aboveW, leftH;
        if (c->AvailU && miat(c, c->MiRow - 1, c->MiCol)->is_inter) aboveW = BLKW(miat(c, c->MiRow - 1, c->MiCol)->MiSize);
        else if (c->AvailU) aboveW = get_above_tx_width(c, c->MiRow, c->MiCol);
        else aboveW = 0;
        if (c->AvailL && miat(c, c->MiRow, c->MiCol - 1)->is_inter) leftH = BLKH(miat(c, c->MiRow, c->MiCol - 1)->MiSize);
        else if (c->AvailL) leftH = get_left_tx_height(c, c->MiRow, c->MiCol);
        else leftH = 0;
        int ctx = (aboveW >= Tx_Width[maxRect]) + (leftH >= Tx_Height[maxRect]);
        int d;
        if (maxDepth == 4) d = SYM(T->tx_64x64[ctx]);
        else if (maxDepth == 3) d = SYM(T->tx_32x32[ctx]);
        else if (maxDepth == 2) d = SYM(T->tx_16x16[ctx]);
        else d = SYM(T->tx_8x8[ctx]);
        for (int i = 0; i < d; i++) c->TxSize = Split_Tx_Size[c->TxSize];
    }
}

static void read_var_tx_size(struct av1_ctx* c, int row, int col, int txSz, int depth) {
    if (row >= c->MiRows || col >= c->MiCols) return;
    int split;
    if (txSz == TX_4X4 || depth == 2) split = 0;
    else {
        int above = get_above_tx_width(c, row, col) < Tx_Width[txSz];
        int left = get_left_tx_height(c, row, col) < Tx_Height[txSz];
        int size = Min(64, Max(BLKW(c->MiSize), BLKH(c->MiSize)));
        int maxTxSz = find_tx_size(size, size);
        int sqrUp = Tx_Size_Sqr_Up[txSz];
        int ctx = (sqrUp != maxTxSz) * 3 + (TX_SIZES - 1 - maxTxSz) * 6 + above + left;
        split = SYM(T->txfm_split[ctx]);
    }
    int w4 = Tx_Width[txSz] / MI_SIZE, h4 = Tx_Height[txSz] / MI_SIZE;
    if (split) {
        int sub = Split_Tx_Size[txSz];
        int sw = Tx_Width[sub] / MI_SIZE, sh = Tx_Height[sub] / MI_SIZE;
        for (int i = 0; i < h4; i += sh)
            for (int j = 0; j < w4; j += sw) read_var_tx_size(c, row + i, col + j, sub, depth + 1);
    } else {
        for (int i = 0; i < h4 && row + i < c->MiRows; i++)
            for (int j = 0; j < w4 && col + j < c->MiCols; j++) miat(c, row + i, col + j)->inter_tx_size = (uint8_t)txSz;
        c->TxSize = txSz;
    }
}

static void read_block_tx_size(struct av1_ctx* c) {
    int bw4 = BW4(c->MiSize), bh4 = BH4(c->MiSize);
    if (c->TxMode == TX_MODE_SELECT && c->MiSize > BLOCK_4X4 && c->is_inter && !c->skip && !c->Lossless) {
        int maxTx = Max_Tx_Size_Rect[c->MiSize];
        int txW4 = Tx_Width[maxTx] / MI_SIZE, txH4 = Tx_Height[maxTx] / MI_SIZE;
        for (int row = c->MiRow; row < c->MiRow + bh4; row += txH4)
            for (int col = c->MiCol; col < c->MiCol + bw4; col += txW4) read_var_tx_size(c, row, col, maxTx, 0);
    } else {
        read_tx_size(c, !c->skip || !c->is_inter);
        for (int row = c->MiRow; row < Min(c->MiRows, c->MiRow + bh4); row++)
            for (int col = c->MiCol; col < Min(c->MiCols, c->MiCol + bw4); col++) miat(c, row, col)->inter_tx_size = (uint8_t)c->TxSize;
    }
}

/* ---------------- Intra-Modus-Info ---------------- */
static inline int is_directional_mode(int m) { return m >= V_PRED && m <= D67_PRED; }

static void intra_angle_info_y(struct av1_ctx* c) {
    c->AngleDeltaY = 0;
    if (c->MiSize >= BLOCK_8X8 && is_directional_mode(c->YMode)) c->AngleDeltaY = SYM(T->angle_delta[c->YMode - V_PRED]) - 3;
}
static void intra_angle_info_uv(struct av1_ctx* c) {
    c->AngleDeltaUV = 0;
    if (c->MiSize >= BLOCK_8X8 && is_directional_mode(c->UVMode)) c->AngleDeltaUV = SYM(T->angle_delta[c->UVMode - V_PRED]) - 3;
}

static void read_cfl_alphas(struct av1_ctx* c) {
    int signs = SYM(T->cfl_sign);
    int signU = (signs + 1) / 3, signV = (signs + 1) % 3;
    if (signU != 0) {
        int ctx = (signU - 1) * 3 + signV;
        c->CflAlphaU = 1 + SYM(T->cfl_alpha[ctx]);
        if (signU == 1) c->CflAlphaU = -c->CflAlphaU;
    } else c->CflAlphaU = 0;
    if (signV != 0) {
        int ctx = (signV - 1) * 3 + signU;
        c->CflAlphaV = 1 + SYM(T->cfl_alpha[ctx]);
        if (signV == 1) c->CflAlphaV = -c->CflAlphaV;
    } else c->CflAlphaV = 0;
}

static void read_uv_mode(struct av1_ctx* c) {
    int cflAllowed;
    if (c->Lossless && get_plane_residual_size(c, c->MiSize, 1) == BLOCK_4X4) cflAllowed = 1;
    else if (!c->Lossless && Max(BLKW(c->MiSize), BLKH(c->MiSize)) <= 32) cflAllowed = 1;
    else cflAllowed = 0;
    c->UVMode = cflAllowed ? SYM(T->uv_mode_cfl_allowed[c->YMode]) : SYM(T->uv_mode_cfl_not_allowed[c->YMode]);
    if (c->UVMode == UV_CFL_PRED) read_cfl_alphas(c);
    intra_angle_info_uv(c);
}

static void filter_intra_mode_info(struct av1_ctx* c) {
    c->use_filter_intra = 0;
    if (c->seq.enable_filter_intra && c->YMode == DC_PRED && c->PaletteSizeY == 0 && Max(BLKW(c->MiSize), BLKH(c->MiSize)) <= 32) {
        c->use_filter_intra = SYM(T->filter_intra[c->MiSize]);
        if (c->use_filter_intra) c->filter_intra_mode = SYM(T->filter_intra_mode);
    }
}

/* ---------------- Paletten ---------------- */
static int get_palette_cache(struct av1_ctx* c, int plane, uint16_t* cache) {
    int aboveN = 0, leftN = 0;
    if ((c->MiRow * MI_SIZE) % 64) aboveN = miat(c, c->MiRow - 1, c->MiCol)->pal[plane];
    if (c->AvailL) leftN = miat(c, c->MiRow, c->MiCol - 1)->pal[plane];
    const uint16_t* ab = &c->above_pal[plane][c->MiCol * 8];
    const uint16_t* lf = &c->left_pal[plane][c->MiRow * 8];
    int ai = 0, li = 0, n = 0;
    while (ai < aboveN && li < leftN) {
        int aboveC = ab[ai], leftC = lf[li];
        if (leftC < aboveC) {
            if (n == 0 || leftC != cache[n - 1]) cache[n++] = (uint16_t)leftC;
            li++;
        } else {
            if (n == 0 || aboveC != cache[n - 1]) cache[n++] = (uint16_t)aboveC;
            ai++;
            if (leftC == aboveC) li++;
        }
    }
    while (ai < aboveN) { int v = ab[ai++]; if (n == 0 || v != cache[n - 1]) cache[n++] = (uint16_t)v; }
    while (li < leftN) { int v = lf[li++]; if (n == 0 || v != cache[n - 1]) cache[n++] = (uint16_t)v; }
    return n;
}

static void sort_u16(uint16_t* a, int n) {
    for (int i = 1; i < n; i++) {
        uint16_t v = a[i];
        int j = i - 1;
        while (j >= 0 && a[j] > v) { a[j + 1] = a[j]; j--; }
        a[j + 1] = v;
    }
}

static void read_palette_colors(struct av1_ctx* c, int plane, int size, uint16_t* colors) {
    int bd = c->seq.BitDepth;
    int maxv = (1 << bd) - 1;
    uint16_t cache[16];
    int cacheN = get_palette_cache(c, plane, cache);
    int idx = 0;
    for (int i = 0; i < cacheN && idx < size; i++)
        if (ec_lit(c, 1)) colors[idx++] = cache[i];
    int paletteBits = 0;
    if (idx < size) { colors[idx++] = (uint16_t)ec_lit(c, bd); }
    if (idx < size) { paletteBits = bd - 3 + ec_lit(c, 2); }
    while (idx < size) {
        int delta = ec_lit(c, paletteBits);
        if (plane == 0) delta++;
        colors[idx] = (uint16_t)Clip3(0, maxv, colors[idx - 1] + delta);
        int range = (1 << bd) - colors[idx] - (plane == 0 ? 1 : 0);
        paletteBits = Min(paletteBits, CeilLog2(range));
        idx++;
    }
    sort_u16(colors, size);
}

static void palette_mode_info(struct av1_ctx* c) {
    int bsizeCtx = Mi_Width_Log2[c->MiSize] + Mi_Height_Log2[c->MiSize] - 2;
    int bd = c->seq.BitDepth;
    if (c->YMode == DC_PRED) {
        int ctx = 0;
        if (c->AvailU && miat(c, c->MiRow - 1, c->MiCol)->pal[0] > 0) ctx++;
        if (c->AvailL && miat(c, c->MiRow, c->MiCol - 1)->pal[0] > 0) ctx++;
        if (SYM(T->palette_y_mode[bsizeCtx][ctx])) {
            c->PaletteSizeY = SYM(T->palette_y_size[bsizeCtx]) + 2;
            read_palette_colors(c, 0, c->PaletteSizeY, c->palette_colors_y);
        }
    }
    if (c->HasChroma && c->UVMode == DC_PRED) {
        int ctx = c->PaletteSizeY > 0;
        if (SYM(T->palette_uv_mode[ctx])) {
            c->PaletteSizeUV = SYM(T->palette_uv_size[bsizeCtx]) + 2;
            read_palette_colors(c, 1, c->PaletteSizeUV, c->palette_colors_u);
            if (ec_lit(c, 1)) {
                int minBits = bd - 4, maxVal = 1 << bd;
                int paletteBits = minBits + ec_lit(c, 2);
                c->palette_colors_v[0] = (uint16_t)ec_lit(c, bd);
                for (int idx = 1; idx < c->PaletteSizeUV; idx++) {
                    int d = ec_lit(c, paletteBits);
                    if (d && ec_lit(c, 1)) d = -d;
                    int val = c->palette_colors_v[idx - 1] + d;
                    if (val < 0) val += maxVal;
                    if (val >= maxVal) val -= maxVal;
                    c->palette_colors_v[idx] = (uint16_t)Clip3(0, maxVal - 1, val);
                }
            } else {
                for (int idx = 0; idx < c->PaletteSizeUV; idx++) c->palette_colors_v[idx] = (uint16_t)ec_lit(c, bd);
            }
        }
    }
}

static void get_palette_color_context(struct av1_ctx* c, uint8_t (*map)[64], int r, int col, int n) {
    int scores[PALETTE_COLORS];
    for (int i = 0; i < PALETTE_COLORS; i++) { scores[i] = 0; c->ColorOrder[i] = i; }
    if (col > 0) scores[map[r][col - 1]] += 2;
    if (r > 0 && col > 0) scores[map[r - 1][col - 1]] += 1;
    if (r > 0) scores[map[r - 1][col]] += 2;
    for (int i = 0; i < 3; i++) {
        int maxScore = scores[i], maxIdx = i;
        for (int j = i + 1; j < n; j++) if (scores[j] > maxScore) { maxScore = scores[j]; maxIdx = j; }
        if (maxIdx != i) {
            maxScore = scores[maxIdx];
            int mco = c->ColorOrder[maxIdx];
            for (int k = maxIdx; k > i; k--) { scores[k] = scores[k - 1]; c->ColorOrder[k] = c->ColorOrder[k - 1]; }
            scores[i] = maxScore;
            c->ColorOrder[i] = mco;
        }
    }
    c->ColorContextHash = 0;
    for (int i = 0; i < 3; i++) c->ColorContextHash += scores[i] * Palette_Color_Hash_Multipliers[i];
}

static int read_palette_color_idx(struct av1_ctx* c, int uv, int n, int ctx) {
    uint16_t* cdf;
    switch (n) {
    case 2: cdf = uv ? T->palette_size_2_uv_color[ctx] : T->palette_size_2_y_color[ctx]; break;
    case 3: cdf = uv ? T->palette_size_3_uv_color[ctx] : T->palette_size_3_y_color[ctx]; break;
    case 4: cdf = uv ? T->palette_size_4_uv_color[ctx] : T->palette_size_4_y_color[ctx]; break;
    case 5: cdf = uv ? T->palette_size_5_uv_color[ctx] : T->palette_size_5_y_color[ctx]; break;
    case 6: cdf = uv ? T->palette_size_6_uv_color[ctx] : T->palette_size_6_y_color[ctx]; break;
    case 7: cdf = uv ? T->palette_size_7_uv_color[ctx] : T->palette_size_7_y_color[ctx]; break;
    default: cdf = uv ? T->palette_size_8_uv_color[ctx] : T->palette_size_8_y_color[ctx]; break;
    }
    return ec_sym(c, cdf, n);
}

static void read_color_map(struct av1_ctx* c, uint8_t (*map)[64], int n, int uv, int blockW, int blockH, int onW, int onH) {
    map[0][0] = (uint8_t)ec_ns(c, n);
    for (int i = 1; i < onH + onW - 1; i++) {
        for (int j = Min(i, onW - 1); j >= Max(0, i - onH + 1); j--) {
            get_palette_color_context(c, map, i - j, j, n);
            int idx = read_palette_color_idx(c, uv, n, Palette_Color_Context[c->ColorContextHash]);
            map[i - j][j] = (uint8_t)c->ColorOrder[idx];
        }
    }
    for (int i = 0; i < onH; i++) for (int j = onW; j < blockW; j++) map[i][j] = map[i][onW - 1];
    for (int i = onH; i < blockH; i++) for (int j = 0; j < blockW; j++) map[i][j] = map[onH - 1][j];
}

static void palette_tokens(struct av1_ctx* c) {
    int bh = BLKH(c->MiSize), bw = BLKW(c->MiSize);
    int onH = Min(bh, (c->MiRows - c->MiRow) * MI_SIZE), onW = Min(bw, (c->MiCols - c->MiCol) * MI_SIZE);
    if (c->PaletteSizeY) read_color_map(c, c->ColorMapY, c->PaletteSizeY, 0, bw, bh, onW, onH);
    if (c->PaletteSizeUV) {
        bh >>= c->seq.subsampling_y; bw >>= c->seq.subsampling_x;
        onH >>= c->seq.subsampling_y; onW >>= c->seq.subsampling_x;
        if (bw < 4) { bw += 2; onW += 2; }
        if (bh < 4) { bh += 2; onH += 2; }
        read_color_map(c, c->ColorMapUV, c->PaletteSizeUV, 1, bw, bh, onW, onH);
    }
}

/* ---------------- Intra-Frame-Modus-Info ---------------- */
#include "av1_blki.inc"

static void intra_frame_mode_info(struct av1_ctx* c) {
    c->skip = 0;
    if (c->SegIdPreSkip) intra_segment_id(c);
    c->skip_mode = 0;
    read_skip(c);
    if (!c->SegIdPreSkip) intra_segment_id(c);
    read_cdef(c);
    read_delta_qindex(c);
    read_delta_lf(c);
    c->ReadDeltas = 0;
    c->RefFrame[0] = INTRA_FRAME;
    c->RefFrame[1] = NONE;
    c->use_intrabc = c->allow_intrabc ? SYM(T->intrabc) : 0;
    if (c->use_intrabc) {
        c->is_inter = 1;
        c->YMode = DC_PRED; c->UVMode = DC_PRED;
        c->motion_mode = SIMPLE;
        c->compound_type = COMPOUND_AVERAGE;
        c->PaletteSizeY = c->PaletteSizeUV = 0;
        c->interp_filter[0] = c->interp_filter[1] = BILINEAR;
        find_mv_stack(c, 0);
        assign_mv(c, 0);
    } else {
        c->is_inter = 0;
        int am = Intra_Mode_Context[c->AvailU ? miat(c, c->MiRow - 1, c->MiCol)->YMode : DC_PRED];
        int lm = Intra_Mode_Context[c->AvailL ? miat(c, c->MiRow, c->MiCol - 1)->YMode : DC_PRED];
        c->YMode = SYM(T->intra_frame_y_mode[am][lm]);
        intra_angle_info_y(c);
        if (c->HasChroma) read_uv_mode(c);
        c->PaletteSizeY = c->PaletteSizeUV = 0;
        if (c->MiSize >= BLOCK_8X8 && BLKW(c->MiSize) <= 64 && BLKH(c->MiSize) <= 64 && c->allow_screen_content_tools) palette_mode_info(c);
        filter_intra_mode_info(c);
    }
}

static void intra_block_mode_info(struct av1_ctx* c) {
    c->RefFrame[0] = INTRA_FRAME;
    c->RefFrame[1] = NONE;
    c->YMode = SYM(T->y_mode[Size_Group[c->MiSize]]);
    intra_angle_info_y(c);
    if (c->HasChroma) read_uv_mode(c);
    c->PaletteSizeY = c->PaletteSizeUV = 0;
    if (c->MiSize >= BLOCK_8X8 && BLKW(c->MiSize) <= 64 && BLKH(c->MiSize) <= 64 && c->allow_screen_content_tools) palette_mode_info(c);
    filter_intra_mode_info(c);
}

static void read_is_inter(struct av1_ctx* c) {
    if (c->skip_mode) c->is_inter = 1;
    else if (seg_feature_active(c, SEG_LVL_REF_FRAME)) c->is_inter = c->FeatureData[c->segment_id][SEG_LVL_REF_FRAME] != INTRA_FRAME;
    else if (seg_feature_active(c, SEG_LVL_GLOBALMV)) c->is_inter = 1;
    else {
        int ctx;
        if (c->AvailU && c->AvailL) ctx = (c->LeftIntra && c->AboveIntra) ? 3 : (c->LeftIntra || c->AboveIntra);
        else if (c->AvailU || c->AvailL) ctx = 2 * (c->AvailU ? c->AboveIntra : c->LeftIntra);
        else ctx = 0;
        c->is_inter = SYM(T->is_inter[ctx]);
    }
}

static void inter_frame_mode_info(struct av1_ctx* c) {
    c->use_intrabc = 0;
    c->LeftRefFrame[0] = c->AvailL ? miat(c, c->MiRow, c->MiCol - 1)->ref[0] : INTRA_FRAME;
    c->AboveRefFrame[0] = c->AvailU ? miat(c, c->MiRow - 1, c->MiCol)->ref[0] : INTRA_FRAME;
    c->LeftRefFrame[1] = c->AvailL ? miat(c, c->MiRow, c->MiCol - 1)->ref[1] : NONE;
    c->AboveRefFrame[1] = c->AvailU ? miat(c, c->MiRow - 1, c->MiCol)->ref[1] : NONE;
    c->LeftIntra = c->LeftRefFrame[0] <= INTRA_FRAME;
    c->AboveIntra = c->AboveRefFrame[0] <= INTRA_FRAME;
    c->LeftSingle = c->LeftRefFrame[1] <= INTRA_FRAME;
    c->AboveSingle = c->AboveRefFrame[1] <= INTRA_FRAME;
    c->skip = 0;
    inter_segment_id(c, 1);
    read_skip_mode(c);
    if (c->skip_mode) c->skip = 1;
    else read_skip(c);
    if (!c->SegIdPreSkip) inter_segment_id(c, 0);
    c->Lossless = c->LosslessArray[c->segment_id];
    read_cdef(c);
    read_delta_qindex(c);
    read_delta_lf(c);
    c->ReadDeltas = 0;
    read_is_inter(c);
    if (c->is_inter) inter_block_mode_info(c);
    else intra_block_mode_info(c);
}

/* ---------------- Block ---------------- */
#include "av1_res.inc"

static void decode_block(struct av1_ctx* c, int r, int col, int subSize) {
    c->MiRow = r; c->MiCol = col; c->MiSize = subSize;
    int bw4 = BW4(subSize), bh4 = BH4(subSize);
    const struct av1_seq* S = &c->seq;
    if (bh4 == 1 && S->subsampling_y && (r & 1) == 0) c->HasChroma = 0;
    else if (bw4 == 1 && S->subsampling_x && (col & 1) == 0) c->HasChroma = 0;
    else c->HasChroma = S->NumPlanes > 1;
    c->AvailU = is_inside(c, r - 1, col);
    c->AvailL = is_inside(c, r, col - 1);
    c->AvailUChroma = c->AvailU; c->AvailLChroma = c->AvailL;
    if (c->HasChroma) {
        if (S->subsampling_y && bh4 == 1) c->AvailUChroma = is_inside(c, r - 2, col);
        if (S->subsampling_x && bw4 == 1) c->AvailLChroma = is_inside(c, r, col - 2);
    } else { c->AvailUChroma = 0; c->AvailLChroma = 0; }
    /* Voreinstellungen */
    c->use_filter_intra = 0; c->AngleDeltaY = c->AngleDeltaUV = 0; c->interintra = 0; c->motion_mode = SIMPLE;
    c->compound_type = COMPOUND_AVERAGE; c->PaletteSizeY = c->PaletteSizeUV = 0; c->use_intrabc = 0;
    c->comp_group_idx = 0; c->compound_idx = 1; c->UVMode = DC_PRED; c->interp_filter[0] = c->interp_filter[1] = 0;
    c->Mv[0][0] = c->Mv[0][1] = c->Mv[1][0] = c->Mv[1][1] = 0;
    c->CflAlphaU = c->CflAlphaV = 0;

    if (c->FrameIsIntra) intra_frame_mode_info(c);
    else inter_frame_mode_info(c);
    palette_tokens(c);
    read_block_tx_size(c);
#ifdef AV1_BLKDBG
    fprintf(stderr, "BLK r=%d c=%d sz=%d inter=%d y=%d uv=%d ad=%d fi=%d pal=%d/%d skip=%d tx=%d cfl=%d,%d mv=%d,%d ref=%d,%d filt=%d,%d mm=%d\n", r, col, subSize, c->is_inter, c->YMode, c->UVMode, c->AngleDeltaY, c->use_filter_intra, c->PaletteSizeY, c->PaletteSizeUV, c->skip, c->TxSize, c->CflAlphaU, c->CflAlphaV, c->Mv[0][0], c->Mv[0][1], c->RefFrame[0], c->RefFrame[1], c->interp_filter[0], c->interp_filter[1], c->motion_mode);
#endif
    STAT(0); STAT(c->is_inter ? 2 : 1);
    if (c->use_intrabc) STAT(3);
    if (c->PaletteSizeY) STAT(4);
    if (c->PaletteSizeUV) STAT(5);
    if (c->use_filter_intra) STAT(6);
    if (!c->is_inter && c->HasChroma && c->UVMode == UV_CFL_PRED) STAT(7);
    if (c->skip) STAT(8);
    if (c->skip_mode) STAT(9);
    if (c->RefFrame[1] > INTRA_FRAME) { STAT(10); if (c->compound_type == COMPOUND_WEDGE || c->compound_type == COMPOUND_DIFFWTD) STAT(12); if (c->compound_type == COMPOUND_DISTANCE) STAT(28); }
    if (c->interintra) STAT(11);
    if (c->motion_mode == OBMC) STAT(13);
    if (c->motion_mode == LOCALWARP) STAT(14);
    if (c->is_inter && (c->YMode == GLOBALMV || c->YMode == GLOBAL_GLOBALMV)) STAT(15);
    if (c->is_inter && c->interp_filter[0] != c->interp_filter[1]) STAT(27);
    if (c->segmentation_enabled && c->segment_id) STAT(18);
    if (c->Lossless) STAT(25);
    if (!c->is_inter && is_directional_mode(c->YMode) && c->AngleDeltaY) STAT(26);
    if (c->skip) {
        for (int plane = 0; plane < 1 + 2 * c->HasChroma; plane++) {
            int subX = plane > 0 ? S->subsampling_x : 0, subY = plane > 0 ? S->subsampling_y : 0;
            for (int i = col >> subX; i < ((col + bw4) >> subX); i++) { c->above_level[plane][i] = 0; c->above_dc[plane][i] = 0; }
            for (int i = r >> subY; i < ((r + bh4) >> subY); i++) { c->left_level[plane][i] = 0; c->left_dc[plane][i] = 0; }
        }
    }
    int isCompound = c->RefFrame[1] > INTRA_FRAME;
    int ye = Min(bh4, c->MiRows - r), xe = Min(bw4, c->MiCols - col);
    for (int y = 0; y < ye; y++) {
        struct av1_mi* m = miat(c, r + y, col);
        for (int x = 0; x < xe; x++, m++) {
            m->YMode = (uint8_t)c->YMode;
            if (c->RefFrame[0] == INTRA_FRAME && c->HasChroma) m->uv_mode = (uint8_t)c->UVMode;
            m->ref[0] = (int8_t)c->RefFrame[0]; m->ref[1] = (int8_t)c->RefFrame[1];
            if (c->is_inter) {
                if (!c->use_intrabc) { m->comp_group_idx = (uint8_t)c->comp_group_idx; m->compound_idx = (uint8_t)c->compound_idx; }
                m->interp[0] = (uint8_t)c->interp_filter[0]; m->interp[1] = (uint8_t)c->interp_filter[1];
                for (int l = 0; l < 1 + isCompound; l++) { m->mv[l][0] = (int16_t)c->Mv[l][0]; m->mv[l][1] = (int16_t)c->Mv[l][1]; }
            }
            m->written = 1;
        }
    }
    compute_prediction(c);
    residual(c);
    for (int y = 0; y < ye; y++) {
        struct av1_mi* m = miat(c, r + y, col);
        for (int x = 0; x < xe; x++, m++) {
            m->is_inter = (uint8_t)c->is_inter; m->skip_mode = (uint8_t)c->skip_mode; m->skip = (uint8_t)c->skip;
            m->tx_size = (uint8_t)c->TxSize; m->MiSize = (uint8_t)c->MiSize; m->segment_id = (uint8_t)c->segment_id;
            m->pal[0] = (uint8_t)c->PaletteSizeY; m->pal[1] = (uint8_t)c->PaletteSizeUV;
            for (int i = 0; i < FRAME_LF_COUNT; i++) m->delta_lf[i] = (int8_t)c->DeltaLF[i];
        }
    }
    if (c->PaletteSizeY) {
        for (int x = 0; x < xe; x++) memcpy(&c->above_pal[0][(col + x) * 8], c->palette_colors_y, 8 * sizeof(uint16_t));
        for (int y = 0; y < ye; y++) memcpy(&c->left_pal[0][(r + y) * 8], c->palette_colors_y, 8 * sizeof(uint16_t));
    }
    if (c->PaletteSizeUV) {
        for (int x = 0; x < xe; x++) memcpy(&c->above_pal[1][(col + x) * 8], c->palette_colors_u, 8 * sizeof(uint16_t));
        for (int y = 0; y < ye; y++) memcpy(&c->left_pal[1][(r + y) * 8], c->palette_colors_u, 8 * sizeof(uint16_t));
    }
}

/* ---------------- Partition ---------------- */
static void decode_partition(struct av1_ctx* c, int r, int col, int bSize) {
    if (r >= c->MiRows || col >= c->MiCols) return;
    if (c->fehler) return;
    c->AvailU = is_inside(c, r - 1, col);
    c->AvailL = is_inside(c, r, col - 1);
    int num4x4 = BW4(bSize), half = num4x4 >> 1, quarter = half >> 1;
    int hasRows = (r + half) < c->MiRows, hasCols = (col + half) < c->MiCols;
    int partition;
    if (bSize < BLOCK_8X8) partition = PARTITION_NONE;
    else if (!hasRows && !hasCols) partition = PARTITION_SPLIT;
    else {
        int bsl = Mi_Width_Log2[bSize];
        int above = c->AvailU && Mi_Width_Log2[miat(c, r - 1, col)->MiSize] < bsl;
        int left = c->AvailL && Mi_Height_Log2[miat(c, r, col - 1)->MiSize] < bsl;
        int ctx = left * 2 + above;
        uint16_t* pc; int nsym;
        switch (bsl) {
        case 1: pc = T->partition_w8[ctx]; nsym = 4; break;
        case 2: pc = T->partition_w16[ctx]; nsym = 10; break;
        case 3: pc = T->partition_w32[ctx]; nsym = 10; break;
        case 4: pc = T->partition_w64[ctx]; nsym = 10; break;
        default: pc = T->partition_w128[ctx]; nsym = 8; break;
        }
        if (hasRows && hasCols) partition = ec_sym(c, pc, nsym);
        else {
#define PD(x) ((int)pc[x] - ((x) ? (int)pc[(x) - 1] : 0))
            int psum;
            uint16_t tmp[3];
            if (hasCols) {   /* split_or_horz */
                psum = PD(PARTITION_VERT) + PD(PARTITION_SPLIT) + PD(PARTITION_HORZ_A) + PD(PARTITION_VERT_A) + PD(PARTITION_VERT_B);
                if (bSize != BLOCK_128X128) psum += PD(PARTITION_VERT_4);
                tmp[0] = (uint16_t)(32768 - psum); tmp[1] = 32768; tmp[2] = 0;
                partition = ec_sym_noadapt(c, tmp, 2) ? PARTITION_SPLIT : PARTITION_HORZ;
            } else {         /* split_or_vert */
                psum = PD(PARTITION_HORZ) + PD(PARTITION_SPLIT) + PD(PARTITION_HORZ_A) + PD(PARTITION_HORZ_B) + PD(PARTITION_VERT_A);
                if (bSize != BLOCK_128X128) psum += PD(PARTITION_HORZ_4);
                tmp[0] = (uint16_t)(32768 - psum); tmp[1] = 32768; tmp[2] = 0;
                partition = ec_sym_noadapt(c, tmp, 2) ? PARTITION_SPLIT : PARTITION_VERT;
            }
#undef PD
        }
    }
    int subSize = Partition_Subsize[partition][bSize];
    int splitSize = Partition_Subsize[PARTITION_SPLIT][bSize];
    if (subSize == BLOCK_INVALID) { A1_ERR(c, AV1_F_SYNTAX, "Partition ungueltig"); return; }
    switch (partition) {
    case PARTITION_NONE: decode_block(c, r, col, subSize); break;
    case PARTITION_HORZ:
        decode_block(c, r, col, subSize);
        if (hasRows) decode_block(c, r + half, col, subSize);
        break;
    case PARTITION_VERT:
        decode_block(c, r, col, subSize);
        if (hasCols) decode_block(c, r, col + half, subSize);
        break;
    case PARTITION_SPLIT:
        decode_partition(c, r, col, subSize);
        decode_partition(c, r, col + half, subSize);
        decode_partition(c, r + half, col, subSize);
        decode_partition(c, r + half, col + half, subSize);
        break;
    case PARTITION_HORZ_A:
        decode_block(c, r, col, splitSize);
        decode_block(c, r, col + half, splitSize);
        decode_block(c, r + half, col, subSize);
        break;
    case PARTITION_HORZ_B:
        decode_block(c, r, col, subSize);
        decode_block(c, r + half, col, splitSize);
        decode_block(c, r + half, col + half, splitSize);
        break;
    case PARTITION_VERT_A:
        decode_block(c, r, col, splitSize);
        decode_block(c, r + half, col, splitSize);
        decode_block(c, r, col + half, subSize);
        break;
    case PARTITION_VERT_B:
        decode_block(c, r, col, subSize);
        decode_block(c, r, col + half, splitSize);
        decode_block(c, r + half, col + half, splitSize);
        break;
    case PARTITION_HORZ_4:
        decode_block(c, r, col, subSize);
        decode_block(c, r + quarter, col, subSize);
        decode_block(c, r + quarter * 2, col, subSize);
        if (r + quarter * 3 < c->MiRows) decode_block(c, r + quarter * 3, col, subSize);
        break;
    default:
        decode_block(c, r, col, subSize);
        decode_block(c, r, col + quarter, subSize);
        decode_block(c, r, col + quarter * 2, subSize);
        if (col + quarter * 3 < c->MiCols) decode_block(c, r, col + quarter * 3, subSize);
        break;
    }
}

/* ---------------- Kachel ---------------- */
static void decode_tile(struct av1_ctx* c) {
    clear_above_context(c);
    for (int i = 0; i < FRAME_LF_COUNT; i++) c->DeltaLF[i] = 0;
    for (int plane = 0; plane < c->seq.NumPlanes; plane++)
        for (int pass = 0; pass < 2; pass++) {
            c->RefSgrXqd[plane][pass] = Sgrproj_Xqd_Mid[pass];
            for (int i = 0; i < 3; i++) c->RefLrWiener[plane][pass][i] = Wiener_Taps_Mid[i];
        }
    int sbSize = c->seq.use_128x128_superblock ? BLOCK_128X128 : BLOCK_64X64;
    int sbSize4 = BW4(sbSize);
    c->CurrentQIndex = c->base_q_idx;
    for (int r = c->MiRowStart; r < c->MiRowEnd; r += sbSize4) {
        clear_left_context(c);
        for (int col = c->MiColStart; col < c->MiColEnd; col += sbSize4) {
            c->ReadDeltas = c->delta_q_present;
            clear_cdef(c, r, col);
            clear_block_decoded_flags(c, r, col, sbSize4);
            read_lr(c, r, col, sbSize);
            decode_partition(c, r, col, sbSize);
            if (c->fehler) return;
        }
    }
#ifdef AV1_TILECHECK
    {   /* Pruefung: Endbit und Auffuellung (Spezifikation 8.2.4) */
        long loaded = (long)(c->ec_pos - c->ec_start);
        long P = 8 * loaded - c->ec_cnt;
        long total = 8L * (c->ec_end - c->ec_start);
        if (P - total <= 14) {
            long tp = P - 15;
            int bad = 0;
            if (tp < 0 || !((c->ec_start[tp >> 3] >> (7 - (tp & 7))) & 1)) bad = 1;
            for (long b = tp + 1; !bad && b < total; b++) if ((c->ec_start[b >> 3] >> (7 - (b & 7))) & 1) bad = 1;
            if (bad) { c->dbg_tile_bad++; fprintf(stderr, "  Kachel %d: Endbit/Auffuellung falsch (P=%ld von %ld)\n", c->TileNum, P, total); }
            else fprintf(stderr, "  Kachel %d: ok\n", c->TileNum);
        }
    }
#endif
}

#undef T
