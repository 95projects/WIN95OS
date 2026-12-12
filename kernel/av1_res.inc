/* SPDX-License-Identifier: MPL-2.0
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
/* Vorhersage-Aufruf, Residuum, Transformbloecke, Koeffizienten, Schleifenrestauration (Spezifikation 5.11.34ff, 5.11.57ff) */

/* ---------------- Transformart ---------------- */
static int get_tx_set(const struct av1_ctx* c, int txSz) {
    int sqr = Tx_Size_Sqr[txSz], up = Tx_Size_Sqr_Up[txSz];
    if (up > TX_32X32) return TX_SET_DCTONLY;
    if (c->is_inter) {
        if (c->reduced_tx_set || up == TX_32X32) return TX_SET_INTER_3;
        if (sqr == TX_16X16) return TX_SET_INTER_2;
        return TX_SET_INTER_1;
    }
    if (up == TX_32X32) return TX_SET_DCTONLY;
    if (c->reduced_tx_set) return TX_SET_INTRA_2;
    if (sqr == TX_16X16) return TX_SET_INTRA_2;
    return TX_SET_INTRA_1;
}

static inline int is_tx_type_in_set(const struct av1_ctx* c, int txSet, int txType) {
    return c->is_inter ? Tx_Type_In_Set_Inter[txSet][txType] : Tx_Type_In_Set_Intra[txSet][txType];
}

static int compute_tx_type(const struct av1_ctx* c, int plane, int txSz, int blockX, int blockY) {
    int up = Tx_Size_Sqr_Up[txSz];
    if (c->Lossless || up > TX_32X32) return DCT_DCT;
    int txSet = get_tx_set(c, txSz);
    if (plane == 0) return c->tx_types[(size_t)blockY * c->mi_stride + blockX];
    int txType;
    if (c->is_inter) {
        int x4 = Max(c->MiCol, blockX << c->seq.subsampling_x);
        int y4 = Max(c->MiRow, blockY << c->seq.subsampling_y);
        txType = c->tx_types[(size_t)y4 * c->mi_stride + x4];
    } else txType = Mode_To_Txfm[c->UVMode];
    if (!is_tx_type_in_set(c, txSet, txType)) return DCT_DCT;
    return txType;
}

static inline int get_tx_class(int t) {
    if (t == V_DCT || t == V_ADST || t == V_FLIPADST) return TX_CLASS_VERT;
    if (t == H_DCT || t == H_ADST || t == H_FLIPADST) return TX_CLASS_HORIZ;
    return TX_CLASS_2D;
}

static void transform_type(struct av1_ctx* c, int x4, int y4, int txSz) {
    int set = get_tx_set(c, txSz);
    int txType = DCT_DCT;
    if (set > 0 && (c->segmentation_enabled ? get_qindex(c, 1, c->segment_id) : c->base_q_idx) > 0) {
        int sqr = Tx_Size_Sqr[txSz];
        if (c->is_inter) {
            if (set == TX_SET_INTER_1) txType = Tx_Type_Inter_Inv_Set1[SYM(T->inter_tx_type_set1[sqr])];
            else if (set == TX_SET_INTER_2) txType = Tx_Type_Inter_Inv_Set2[SYM(T->inter_tx_type_set2)];
            else txType = Tx_Type_Inter_Inv_Set3[SYM(T->inter_tx_type_set3[sqr])];
        } else {
            int dir = c->use_filter_intra ? Filter_Intra_Mode_To_Intra_Dir[c->filter_intra_mode] : c->YMode;
            if (set == TX_SET_INTRA_1) txType = Tx_Type_Intra_Inv_Set1[SYM(T->intra_tx_type_set1[sqr][dir])];
            else txType = Tx_Type_Intra_Inv_Set2[SYM(T->intra_tx_type_set2[sqr][dir])];
        }
    }
    int w4 = Tx_Width[txSz] >> 2, h4 = Tx_Height[txSz] >> 2;
    for (int j = 0; j < h4; j++)
        for (int i = 0; i < w4; i++) c->tx_types[(size_t)(y4 + j) * c->mi_stride + x4 + i] = (uint8_t)txType;
}

/* ---------------- Scan ---------------- */
struct av1_scan { const uint8_t* s8; const uint16_t* s16; };

static struct av1_scan get_scan(const struct av1_ctx* c, int txSz) {
    struct av1_scan r = { 0, 0 };
    if (txSz == TX_16X64) { r.s16 = Default_Scan_16x32; return r; }
    if (txSz == TX_64X16) { r.s16 = Default_Scan_32x16; return r; }
    if (Tx_Size_Sqr_Up[txSz] == TX_64X64) { r.s16 = Default_Scan_32x32; return r; }
    int t = c->PlaneTxType;
    int mode = 0;   /* 0 = Standard, 1 = Zeile, 2 = Spalte */
    if (t != IDTX) {
        if (t == V_DCT || t == V_ADST || t == V_FLIPADST) mode = 1;
        else if (t == H_DCT || t == H_ADST || t == H_FLIPADST) mode = 2;
    }
    switch (txSz) {
    case TX_4X4: r.s8 = mode == 1 ? Mrow_Scan_4x4 : mode == 2 ? Mcol_Scan_4x4 : Default_Scan_4x4; break;
    case TX_4X8: r.s8 = mode == 1 ? Mrow_Scan_4x8 : mode == 2 ? Mcol_Scan_4x8 : Default_Scan_4x8; break;
    case TX_8X4: r.s8 = mode == 1 ? Mrow_Scan_8x4 : mode == 2 ? Mcol_Scan_8x4 : Default_Scan_8x4; break;
    case TX_8X8: r.s8 = mode == 1 ? Mrow_Scan_8x8 : mode == 2 ? Mcol_Scan_8x8 : Default_Scan_8x8; break;
    case TX_8X16: r.s8 = mode == 1 ? Mrow_Scan_8x16 : mode == 2 ? Mcol_Scan_8x16 : Default_Scan_8x16; break;
    case TX_16X8: r.s8 = mode == 1 ? Mrow_Scan_16x8 : mode == 2 ? Mcol_Scan_16x8 : Default_Scan_16x8; break;
    case TX_16X16: r.s8 = mode == 1 ? Mrow_Scan_16x16 : mode == 2 ? Mcol_Scan_16x16 : Default_Scan_16x16; break;
    case TX_4X16: r.s8 = mode == 1 ? Mrow_Scan_4x16 : mode == 2 ? Mcol_Scan_4x16 : Default_Scan_4x16; break;
    case TX_16X4: r.s8 = mode == 1 ? Mrow_Scan_16x4 : mode == 2 ? Mcol_Scan_16x4 : Default_Scan_16x4; break;
    case TX_16X32: r.s16 = Default_Scan_16x32; break;
    case TX_32X16: r.s16 = Default_Scan_32x16; break;
    case TX_8X32: r.s8 = Default_Scan_8x32; break;
    case TX_32X8: r.s8 = Default_Scan_32x8; break;
    default: r.s16 = Default_Scan_32x32; break;
    }
    return r;
}

/* ---------------- Koeffizienten ---------------- */
static int coeffs(struct av1_ctx* c, int plane, int startX, int startY, int txSz) {
    int x4 = startX >> 2, y4 = startY >> 2;
    int w4 = Tx_Width[txSz] >> 2, h4 = Tx_Height[txSz] >> 2;
    int txSzCtx = (Tx_Size_Sqr[txSz] + Tx_Size_Sqr_Up[txSz] + 1) >> 1;
    int ptype = plane > 0;
    int segEob = (txSz == TX_16X64 || txSz == TX_64X16) ? 512 : Min(1024, Tx_Width[txSz] * Tx_Height[txSz]);
    int32_t* Q = c->Quant;
    memset(Q, 0, (size_t)segEob * sizeof(int32_t));
    int eob = 0, culLevel = 0, dcCategory = 0;
    int maxX4 = c->MiCols, maxY4 = c->MiRows;
    if (plane > 0) { maxX4 >>= c->seq.subsampling_x; maxY4 >>= c->seq.subsampling_y; }
    uint8_t* aL = c->above_level[plane]; uint8_t* aD = c->above_dc[plane];
    uint8_t* lL = c->left_level[plane]; uint8_t* lD = c->left_dc[plane];

    int ctx;
    {
        int w = Tx_Width[txSz], h = Tx_Height[txSz];
        int bsize = get_plane_residual_size(c, c->MiSize, plane);
        int bw = BLKW(bsize), bh = BLKH(bsize);
        if (plane == 0) {
            int top = 0, left = 0;
            for (int k = 0; k < w4; k++) if (x4 + k < maxX4) top = Max(top, aL[x4 + k]);
            for (int k = 0; k < h4; k++) if (y4 + k < maxY4) left = Max(left, lL[y4 + k]);
            top = Min(top, 255); left = Min(left, 255);
            if (bw == w && bh == h) ctx = 0;
            else if (top == 0 && left == 0) ctx = 1;
            else if (top == 0 || left == 0) ctx = 2 + (Max(top, left) > 3);
            else if (Max(top, left) <= 3) ctx = 4;
            else if (Min(top, left) <= 3) ctx = 5;
            else ctx = 6;
        } else {
            int above = 0, left = 0;
            for (int i = 0; i < w4; i++) if (x4 + i < maxX4) { above |= aL[x4 + i]; above |= aD[x4 + i]; }
            for (int i = 0; i < h4; i++) if (y4 + i < maxY4) { left |= lL[y4 + i]; left |= lD[y4 + i]; }
            ctx = (above != 0) + (left != 0);
            ctx += 7;
            if (bw * bh > w * h) ctx += 3;
        }
    }
    int allZero = SYM(T->txb_skip[txSzCtx][ctx]);
    if (allZero) {
        if (plane == 0)
            for (int j = 0; j < h4; j++)
                for (int i = 0; i < w4; i++) c->tx_types[(size_t)(y4 + j) * c->mi_stride + x4 + i] = DCT_DCT;
    } else {
        if (plane == 0) transform_type(c, x4, y4, txSz);
        c->PlaneTxType = compute_tx_type(c, plane, txSz, x4, y4);
        if (c->PlaneTxType == IDTX) STAT(24);
        if (Tx_Size_Sqr_Up[txSz] == TX_64X64) STAT(23);
        struct av1_scan sc = get_scan(c, txSz);
        int txClass = get_tx_class(c->PlaneTxType);
        int eobMulti = Min(Tx_Width_Log2[txSz], 5) + Min(Tx_Height_Log2[txSz], 5) - 4;
        int ectx = txClass == TX_CLASS_2D ? 0 : 1;
        int eobPt;
        switch (eobMulti) {
        case 0: eobPt = SYM(T->eob_pt_16[ptype][ectx]) + 1; break;
        case 1: eobPt = SYM(T->eob_pt_32[ptype][ectx]) + 1; break;
        case 2: eobPt = SYM(T->eob_pt_64[ptype][ectx]) + 1; break;
        case 3: eobPt = SYM(T->eob_pt_128[ptype][ectx]) + 1; break;
        case 4: eobPt = SYM(T->eob_pt_256[ptype][ectx]) + 1; break;
        case 5: eobPt = SYM(T->eob_pt_512[ptype]) + 1; break;
        default: eobPt = SYM(T->eob_pt_1024[ptype]) + 1; break;
        }
        eob = eobPt < 2 ? eobPt : ((1 << (eobPt - 2)) + 1);
        int eobShift = Max(-1, eobPt - 3);
        if (eobShift >= 0) {
            if (SYM(T->eob_extra[txSzCtx][ptype][eobPt - 3])) eob += 1 << eobShift;
            for (int i = 1; i < Max(0, eobPt - 2); i++) {
                eobShift = Max(0, eobPt - 2) - 1 - i;
                if (ec_lit(c, 1)) eob += 1 << eobShift;
            }
        }
        if (eob > segEob) { A1_ERR(c, AV1_F_SYNTAX, "eob zu gross"); return 0; }
        int adj = Adjusted_Tx_Size[txSz];
        int bwl = Tx_Width_Log2[adj], width = 1 << bwl, height = Tx_Height[adj];
        const uint8_t (*sro)[2] = Sig_Ref_Diff_Offset[txClass];
        const uint8_t (*mro)[2] = Mag_Ref_Offset_With_Tx_Class[txClass];
        for (int ci = eob - 1; ci >= 0; ci--) {
            int pos = sc.s8 ? sc.s8[ci] : sc.s16[ci];
            int row = pos >> bwl, col = pos - (row << bwl);
            int level;
            if (ci == eob - 1) {
                int cx;
                if (ci == 0) cx = 0;
                else if (ci <= (height << bwl) / 8) cx = 1;
                else if (ci <= (height << bwl) / 4) cx = 2;
                else cx = 3;
                level = SYM(T->coeff_base_eob[txSzCtx][ptype][cx]) + 1;
            } else {
                int mag = 0;
                for (int idx = 0; idx < 5; idx++) {
                    int rr = row + (int8_t)sro[idx][0], rc = col + (int8_t)sro[idx][1];
                    if (rr >= 0 && rc >= 0 && rr < height && rc < width) mag += Min(Abs(Q[(rr << bwl) + rc]), 3);
                }
                int cx = Min((mag + 1) >> 1, 4);
                if (txClass == TX_CLASS_2D) {
                    if (row == 0 && col == 0) cx = 0;
                    else cx += Coeff_Base_Ctx_Offset[txSz][Min(row, 4)][Min(col, 4)];
                } else {
                    int id = txClass == TX_CLASS_VERT ? row : col;
                    cx += Coeff_Base_Pos_Ctx_Offset[Min(id, 2)];
                }
                level = SYM(T->coeff_base[txSzCtx][ptype][cx]);
            }
            if (level > 2) {
                int mag = 0;
                for (int idx = 0; idx < 3; idx++) {
                    int rr = row + (int8_t)mro[idx][0], rc = col + (int8_t)mro[idx][1];
                    if (rr >= 0 && rc >= 0 && rr < height && rc < width) mag += Min(Q[rr * width + rc], 15);
                }
                mag = Min((mag + 1) >> 1, 6);
                int cx;
                if (pos == 0) cx = mag;
                else if (txClass == 0) cx = (row < 2 && col < 2) ? mag + 7 : mag + 14;
                else if (txClass == 1) cx = col == 0 ? mag + 7 : mag + 14;
                else cx = row == 0 ? mag + 7 : mag + 14;
                for (int idx = 0; idx < 4; idx++) {
                    int br = SYM(T->coeff_br[Min(txSzCtx, 3)][ptype][cx]);
                    level += br;
                    if (br < 3) break;
                }
            }
            Q[pos] = level;
        }
        for (int ci = 0; ci < eob; ci++) {
            int pos = sc.s8 ? sc.s8[ci] : sc.s16[ci];
            int sign = 0;
            if (Q[pos] != 0) {
                if (ci == 0) {
                    int dcs = 0;
                    for (int k = 0; k < w4; k++) if (x4 + k < maxX4) { int s = aD[x4 + k]; if (s == 1) dcs--; else if (s == 2) dcs++; }
                    for (int k = 0; k < h4; k++) if (y4 + k < maxY4) { int s = lD[y4 + k]; if (s == 1) dcs--; else if (s == 2) dcs++; }
                    int cx = dcs < 0 ? 1 : dcs > 0 ? 2 : 0;
                    sign = SYM(T->dc_sign[ptype][cx]);
                } else sign = ec_lit(c, 1);
            }
            if (Q[pos] > 14) {
                int length = 0;
                int bit;
                do {
                    length++;
                    bit = ec_lit(c, 1);
                    if (length > 32) { A1_ERR(c, AV1_F_SYNTAX, "Golomb zu lang"); return 0; }
                } while (!bit);
                uint32_t x = 1;
                for (int i = length - 2; i >= 0; i--) x = (x << 1) | (uint32_t)ec_lit(c, 1);
                Q[pos] = (int32_t)(x + 14);
            }
            if (pos == 0 && Q[pos] > 0) dcCategory = sign ? 1 : 2;
            Q[pos] &= 0xFFFFF;
            culLevel += Q[pos];
            if (sign) Q[pos] = -Q[pos];
        }
        culLevel = Min(63, culLevel);
    }
    for (int i = 0; i < w4; i++) { aL[x4 + i] = (uint8_t)culLevel; aD[x4 + i] = (uint8_t)dcCategory; }
    for (int i = 0; i < h4; i++) { lL[y4 + i] = (uint8_t)culLevel; lD[y4 + i] = (uint8_t)dcCategory; }
    return eob;
}

/* ---------------- Transformbloecke ---------------- */
static int get_tx_size(const struct av1_ctx* c, int plane, int txSz) {
    if (plane == 0) return txSz;
    int uvTx = Max_Tx_Size_Rect[get_plane_residual_size(c, c->MiSize, plane)];
    if (Tx_Width[uvTx] == 64 || Tx_Height[uvTx] == 64) {
        if (Tx_Width[uvTx] == 16) return TX_16X32;
        if (Tx_Height[uvTx] == 16) return TX_32X16;
        return TX_32X32;
    }
    return uvTx;
}

static void transform_block(struct av1_ctx* c, int plane, int baseX, int baseY, int txSz, int x, int y) {
    int startX = baseX + 4 * x, startY = baseY + 4 * y;
    int subX = plane > 0 ? c->seq.subsampling_x : 0, subY = plane > 0 ? c->seq.subsampling_y : 0;
    int row = (startY << subY) >> MI_SIZE_LOG2, col = (startX << subX) >> MI_SIZE_LOG2;
    int sbMask = c->seq.use_128x128_superblock ? 31 : 15;
    int sbRow = row & sbMask, sbCol = col & sbMask;
    int stepX = Tx_Width[txSz] >> MI_SIZE_LOG2, stepY = Tx_Height[txSz] >> MI_SIZE_LOG2;
    int maxX = (c->MiCols * MI_SIZE) >> subX, maxY = (c->MiRows * MI_SIZE) >> subY;
    if (startX >= maxX || startY >= maxY) return;
    if (!c->is_inter) {
        if ((plane == 0 && c->PaletteSizeY) || (plane != 0 && c->PaletteSizeUV)) {
            predict_palette(c, plane, startX, startY, x, y, txSz);
        } else {
            int isCfl = plane > 0 && c->UVMode == UV_CFL_PRED;
            int mode = plane == 0 ? c->YMode : (isCfl ? DC_PRED : c->UVMode);
            predict_intra(c, plane, startX, startY,
                          (plane == 0 ? c->AvailL : c->AvailLChroma) || x > 0,
                          (plane == 0 ? c->AvailU : c->AvailUChroma) || y > 0,
                          BD(plane, (sbRow >> subY) - 1, (sbCol >> subX) + stepX),
                          BD(plane, (sbRow >> subY) + stepY, (sbCol >> subX) - 1),
                          mode, Tx_Width_Log2[txSz], Tx_Height_Log2[txSz]);
            if (isCfl) predict_chroma_from_luma(c, plane, startX, startY, txSz);
        }
        if (plane == 0) {
            c->MaxLumaW = startX + stepX * 4;
            c->MaxLumaH = startY + stepY * 4;
        }
    }
    if (!c->skip) {
        int eob = coeffs(c, plane, startX, startY, txSz);
        if (c->fehler) return;
        if (eob > 0) reconstruct(c, plane, startX, startY, txSz);
    }
    uint8_t* lf = c->lf_txsz[plane];
    for (int i = 0; i < stepY; i++)
        for (int j = 0; j < stepX; j++) {
            lf[(size_t)((row >> subY) + i) * c->mi_stride + (col >> subX) + j] = (uint8_t)txSz;
            BD(plane, (sbRow >> subY) + i, (sbCol >> subX) + j) = 1;
        }
}

static void transform_tree(struct av1_ctx* c, int startX, int startY, int w, int h) {
    int maxX = c->MiCols * MI_SIZE, maxY = c->MiRows * MI_SIZE;
    if (startX >= maxX || startY >= maxY) return;
    int row = startY >> MI_SIZE_LOG2, col = startX >> MI_SIZE_LOG2;
    int lumaTx = miat(c, row, col)->inter_tx_size;
    int lumaW = Tx_Width[lumaTx], lumaH = Tx_Height[lumaTx];
    if (w <= lumaW && h <= lumaH) {
        transform_block(c, 0, startX, startY, find_tx_size(w, h), 0, 0);
    } else if (w > h) {
        transform_tree(c, startX, startY, w / 2, h);
        transform_tree(c, startX + w / 2, startY, w / 2, h);
    } else if (w < h) {
        transform_tree(c, startX, startY, w, h / 2);
        transform_tree(c, startX, startY + h / 2, w, h / 2);
    } else {
        transform_tree(c, startX, startY, w / 2, h / 2);
        transform_tree(c, startX + w / 2, startY, w / 2, h / 2);
        transform_tree(c, startX, startY + h / 2, w / 2, h / 2);
        transform_tree(c, startX + w / 2, startY + h / 2, w / 2, h / 2);
    }
}

static void residual(struct av1_ctx* c) {
    int widthChunks = Max(1, BLKW(c->MiSize) >> 6), heightChunks = Max(1, BLKH(c->MiSize) >> 6);
    int miSizeChunk = (widthChunks > 1 || heightChunks > 1) ? BLOCK_64X64 : c->MiSize;
    for (int chunkY = 0; chunkY < heightChunks; chunkY++)
        for (int chunkX = 0; chunkX < widthChunks; chunkX++) {
            int miRowChunk = c->MiRow + (chunkY << 4), miColChunk = c->MiCol + (chunkX << 4);
            for (int plane = 0; plane < 1 + c->HasChroma * 2; plane++) {
                int txSz = c->Lossless ? TX_4X4 : get_tx_size(c, plane, c->TxSize);
                int stepX = Tx_Width[txSz] >> 2, stepY = Tx_Height[txSz] >> 2;
                int planeSz = get_plane_residual_size(c, miSizeChunk, plane);
                int num4x4W = BW4(planeSz), num4x4H = BH4(planeSz);
                int subX = plane > 0 ? c->seq.subsampling_x : 0, subY = plane > 0 ? c->seq.subsampling_y : 0;
                int baseX = (miColChunk >> subX) * MI_SIZE, baseY = (miRowChunk >> subY) * MI_SIZE;
                if (c->is_inter && !c->Lossless && !plane) {
                    transform_tree(c, baseX, baseY, num4x4W * 4, num4x4H * 4);
                } else {
                    int baseXBlock = (c->MiCol >> subX) * MI_SIZE, baseYBlock = (c->MiRow >> subY) * MI_SIZE;
                    for (int y = 0; y < num4x4H; y += stepY)
                        for (int x = 0; x < num4x4W; x += stepX)
                            transform_block(c, plane, baseXBlock, baseYBlock, txSz, x + ((chunkX << 4) >> subX), y + ((chunkY << 4) >> subY));
                }
                if (c->fehler) return;
            }
        }
}

static void compute_prediction(struct av1_ctx* c) {
    int sbMask = c->seq.use_128x128_superblock ? 31 : 15;
    int sbRow = c->MiRow & sbMask, sbCol = c->MiCol & sbMask;
    for (int plane = 0; plane < 1 + c->HasChroma * 2; plane++) {
        int planeSz = get_plane_residual_size(c, c->MiSize, plane);
        int num4x4W = BW4(planeSz), num4x4H = BH4(planeSz);
        int log2W = MI_SIZE_LOG2 + Mi_Width_Log2[planeSz], log2H = MI_SIZE_LOG2 + Mi_Height_Log2[planeSz];
        int subX = plane > 0 ? c->seq.subsampling_x : 0, subY = plane > 0 ? c->seq.subsampling_y : 0;
        int baseX = (c->MiCol >> subX) * MI_SIZE, baseY = (c->MiRow >> subY) * MI_SIZE;
        int candRow = (c->MiRow >> subY) << subY, candCol = (c->MiCol >> subX) << subX;
        c->IsInterIntra = c->is_inter && c->RefFrame[1] == INTRA_FRAME;
        if (c->IsInterIntra) {
            int mode = c->interintra_mode == II_DC_PRED ? DC_PRED : c->interintra_mode == II_V_PRED ? V_PRED :
                       c->interintra_mode == II_H_PRED ? H_PRED : SMOOTH_PRED;
            predict_intra(c, plane, baseX, baseY, plane == 0 ? c->AvailL : c->AvailLChroma, plane == 0 ? c->AvailU : c->AvailUChroma,
                          BD(plane, (sbRow >> subY) - 1, (sbCol >> subX) + num4x4W),
                          BD(plane, (sbRow >> subY) + num4x4H, (sbCol >> subX) - 1),
                          mode, log2W, log2H);
        }
        if (c->is_inter) {
            int predW = BLKW(c->MiSize) >> subX, predH = BLKH(c->MiSize) >> subY;
            int someUseIntra = 0;
            for (int r = 0; r < (num4x4H << subY); r++)
                for (int cc = 0; cc < (num4x4W << subX); cc++)
                    if (miat(c, candRow + r, candCol + cc)->ref[0] == INTRA_FRAME) someUseIntra = 1;
            if (someUseIntra) {
                predW = num4x4W * 4; predH = num4x4H * 4;
                candRow = c->MiRow; candCol = c->MiCol;
            }
            int r = 0;
            for (int y = 0; y < num4x4H * 4; y += predH) {
                int cc = 0;
                for (int x = 0; x < num4x4W * 4; x += predW) {
                    predict_inter(c, plane, baseX + x, baseY + y, predW, predH, candRow + r, candCol + cc);
                    cc++;
                }
                r++;
            }
        }
    }
}

/* ---------------- Schleifenrestauration ---------------- */
static int decode_subexp_bool(struct av1_ctx* c, int numSyms, int k) {
    int i = 0, mk = 0;
    while (1) {
        int b2 = i ? k + i - 1 : k;
        int a = 1 << b2;
        if (numSyms <= mk + 3 * a) return ec_ns(c, numSyms - mk) + mk;
        if (ec_lit(c, 1)) { i++; mk += a; }
        else return ec_lit(c, b2) + mk;
        if (i > 20) { A1_ERR(c, AV1_F_SYNTAX, "subexp"); return 0; }
    }
}
static int decode_signed_subexp_with_ref_bool(struct av1_ctx* c, int low, int high, int k, int r) {
    int mx = high - low;
    r -= low;
    int v = decode_subexp_bool(c, mx, k);
    int x = (r << 1) <= mx ? inv_recenter(r, v) : mx - 1 - inv_recenter(mx - 1 - r, v);
    return x + low;
}

static void read_lr_unit(struct av1_ctx* c, int plane, int unitRow, int unitCol) {
    int frt = c->FrameRestorationType[plane];
    int type;
    if (frt == RESTORE_WIENER) type = SYM(T->use_wiener) ? RESTORE_WIENER : RESTORE_NONE;
    else if (frt == RESTORE_SGRPROJ) type = SYM(T->use_sgrproj) ? RESTORE_SGRPROJ : RESTORE_NONE;
    else type = SYM(T->restoration_type);
    struct av1_lrunit* u = &c->lr[plane][unitRow * c->lr_cols[plane] + unitCol];
    u->type = (uint8_t)type;
    STAT(type == RESTORE_WIENER ? 21 : type == RESTORE_SGRPROJ ? 22 : 29);
    if (type == RESTORE_WIENER) {
        for (int pass = 0; pass < 2; pass++) {
            int first = 0;
            if (plane) { first = 1; u->wiener[pass][0] = 0; }
            for (int j = first; j < 3; j++) {
                int mn = Wiener_Taps_Min[j], mx = Wiener_Taps_Max[j], k = Wiener_Taps_K[j];
                int v = decode_signed_subexp_with_ref_bool(c, mn, mx + 1, k, c->RefLrWiener[plane][pass][j]);
                u->wiener[pass][j] = (int8_t)v;
                c->RefLrWiener[plane][pass][j] = v;
            }
        }
    } else if (type == RESTORE_SGRPROJ) {
        int set = ec_lit(c, 4);
        u->sgr_set = (uint8_t)set;
        for (int i = 0; i < 2; i++) {
            int radius = Sgr_Params[set][i * 2];
            int mn = Sgrproj_Xqd_Min[i], mx = Sgrproj_Xqd_Max[i];
            int v;
            if (radius) v = decode_signed_subexp_with_ref_bool(c, mn, mx + 1, 4, c->RefSgrXqd[plane][i]);
            else {
                v = 0;
                if (i == 1) v = Clip3(mn, mx, (1 << 7) - c->RefSgrXqd[plane][0]);
            }
            u->xqd[i] = (int8_t)v;
            c->RefSgrXqd[plane][i] = v;
        }
    }
}

static void read_lr(struct av1_ctx* c, int r, int col, int bSize) {
    if (c->allow_intrabc) return;
    int w = BW4(bSize), h = BH4(bSize);
    for (int plane = 0; plane < c->seq.NumPlanes; plane++) {
        if (c->FrameRestorationType[plane] == RESTORE_NONE) continue;
        int subX = plane == 0 ? 0 : c->seq.subsampling_x, subY = plane == 0 ? 0 : c->seq.subsampling_y;
        int unitSize = c->LoopRestorationSize[plane];
        int unitRows = c->lr_rows[plane], unitCols = c->lr_cols[plane];
        int unitRowStart = (r * (MI_SIZE >> subY) + unitSize - 1) / unitSize;
        int unitRowEnd = Min(unitRows, ((r + h) * (MI_SIZE >> subY) + unitSize - 1) / unitSize);
        int numerator, denominator;
        if (c->use_superres) { numerator = (MI_SIZE >> subX) * c->SuperresDenom; denominator = unitSize * SUPERRES_NUM; }
        else { numerator = MI_SIZE >> subX; denominator = unitSize; }
        int unitColStart = (col * numerator + denominator - 1) / denominator;
        int unitColEnd = Min(unitCols, ((col + w) * numerator + denominator - 1) / denominator);
        for (int ur = unitRowStart; ur < unitRowEnd; ur++)
            for (int uc = unitColStart; uc < unitColEnd; uc++) read_lr_unit(c, plane, ur, uc);
    }
}
