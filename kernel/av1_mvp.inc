/* SPDX-License-Identifier: MPL-2.0
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
/* Bewegungsvektor-Vorhersage (Spezifikation 7.10): find_mv_stack, Warp-Stuetzpunkte, ueberlappende Kandidaten */

#define BW4(sz) ((int)Num_4x4_Blocks_Wide[sz])
#define BH4(sz) ((int)Num_4x4_Blocks_High[sz])
#define BLKW(sz) (BW4(sz) * 4)
#define BLKH(sz) (BH4(sz) * 4)

static inline struct av1_mi* miat(const struct av1_ctx* c, int r, int col) { return &c->mi[(size_t)r * c->mi_stride + col]; }

static inline int is_inside(const struct av1_ctx* c, int r, int col) {
    return col >= c->MiColStart && col < c->MiColEnd && r >= c->MiRowStart && r < c->MiRowEnd;
}

static void lower_mv_precision(const struct av1_ctx* c, int* mv) {
    if (c->allow_high_precision_mv) return;
    for (int i = 0; i < 2; i++) {
        if (c->force_integer_mv) {
            int a = Abs(mv[i]);
            int aInt = (a + 3) >> 3;
            mv[i] = mv[i] > 0 ? (aInt << 3) : -(aInt << 3);
        } else if (mv[i] & 1) {
            mv[i] += mv[i] > 0 ? -1 : 1;
        }
    }
}

static void setup_global_mv(const struct av1_ctx* c, int refList, int* mv) {
    int ref = c->RefFrame[refList];
    int typ = ref > INTRA_FRAME ? c->GmType[ref] : IDENTITY;
    int bw = BLKW(c->MiSize), bh = BLKH(c->MiSize);
    if (ref == INTRA_FRAME || typ == IDENTITY) {
        mv[0] = mv[1] = 0;
    } else if (typ == TRANSLATION) {
        mv[0] = c->gm_params[ref][0] >> (WARPEDMODEL_PREC_BITS - 3);
        mv[1] = c->gm_params[ref][1] >> (WARPEDMODEL_PREC_BITS - 3);
    } else {
        int x = c->MiCol * MI_SIZE + bw / 2 - 1;
        int y = c->MiRow * MI_SIZE + bh / 2 - 1;
        const int32_t* g = c->gm_params[ref];
        int xc = (g[2] - (1 << WARPEDMODEL_PREC_BITS)) * x + g[3] * y + g[0];
        int yc = g[4] * x + (g[5] - (1 << WARPEDMODEL_PREC_BITS)) * y + g[1];
        if (c->allow_high_precision_mv) {
            mv[0] = Round2Signed(yc, WARPEDMODEL_PREC_BITS - 3);
            mv[1] = Round2Signed(xc, WARPEDMODEL_PREC_BITS - 3);
        } else {
            mv[0] = Round2Signed(yc, WARPEDMODEL_PREC_BITS - 2) * 2;
            mv[1] = Round2Signed(xc, WARPEDMODEL_PREC_BITS - 2) * 2;
        }
    }
    lower_mv_precision(c, mv);
}

static inline int has_newmv(int mode) {
    return mode == NEWMV || mode == NEW_NEWMV || mode == NEAR_NEWMV || mode == NEW_NEARMV || mode == NEAREST_NEWMV || mode == NEW_NEARESTMV;
}

static void search_stack(struct av1_ctx* c, int mvRow, int mvCol, int candList, int weight) {
    const struct av1_mi* m = miat(c, mvRow, mvCol);
    int candMode = m->YMode, candSize = m->MiSize;
    int large = Min(BLKW(candSize), BLKH(candSize)) >= 8;
    int cand[2];
    if ((candMode == GLOBALMV || candMode == GLOBAL_GLOBALMV) && c->GmType[c->RefFrame[0]] > TRANSLATION && large) {
        cand[0] = c->GlobalMvs[0][0]; cand[1] = c->GlobalMvs[0][1];
    } else {
        cand[0] = m->mv[candList][0]; cand[1] = m->mv[candList][1];
    }
    lower_mv_precision(c, cand);
    if (has_newmv(candMode)) c->NewMvCount++;
    c->FoundMatch = 1;
    int idx;
    for (idx = 0; idx < c->NumMvFound; idx++)
        if (cand[0] == c->RefStackMv[idx][0][0] && cand[1] == c->RefStackMv[idx][0][1]) break;
    if (idx < c->NumMvFound) c->WeightStack[idx] += weight;
    else if (c->NumMvFound < MAX_REF_MV_STACK_SIZE) {
        c->RefStackMv[c->NumMvFound][0][0] = cand[0];
        c->RefStackMv[c->NumMvFound][0][1] = cand[1];
        c->WeightStack[c->NumMvFound] = weight;
        c->NumMvFound++;
    }
}

static void compound_search_stack(struct av1_ctx* c, int mvRow, int mvCol, int weight) {
    const struct av1_mi* m = miat(c, mvRow, mvCol);
    int cand[2][2];
    for (int l = 0; l < 2; l++) { cand[l][0] = m->mv[l][0]; cand[l][1] = m->mv[l][1]; }
    int candMode = m->YMode, candSize = m->MiSize;
    (void)candSize;
    if (candMode == GLOBAL_GLOBALMV) {
        for (int l = 0; l < 2; l++)
            if (c->GmType[c->RefFrame[l]] > TRANSLATION) { cand[l][0] = c->GlobalMvs[l][0]; cand[l][1] = c->GlobalMvs[l][1]; }
    }
    for (int l = 0; l < 2; l++) lower_mv_precision(c, cand[l]);
    c->FoundMatch = 1;
    int idx;
    for (idx = 0; idx < c->NumMvFound; idx++)
        if (cand[0][0] == c->RefStackMv[idx][0][0] && cand[0][1] == c->RefStackMv[idx][0][1] &&
            cand[1][0] == c->RefStackMv[idx][1][0] && cand[1][1] == c->RefStackMv[idx][1][1]) break;
    if (idx < c->NumMvFound) c->WeightStack[idx] += weight;
    else if (c->NumMvFound < MAX_REF_MV_STACK_SIZE) {
        for (int l = 0; l < 2; l++) { c->RefStackMv[c->NumMvFound][l][0] = cand[l][0]; c->RefStackMv[c->NumMvFound][l][1] = cand[l][1]; }
        c->WeightStack[c->NumMvFound] = weight;
        c->NumMvFound++;
    }
    if (has_newmv(candMode)) c->NewMvCount++;
}

static void add_ref_mv_candidate(struct av1_ctx* c, int mvRow, int mvCol, int isCompound, int weight) {
    const struct av1_mi* m = miat(c, mvRow, mvCol);
    if (!m->is_inter) return;
    if (!isCompound) {
        for (int l = 0; l < 2; l++)
            if (m->ref[l] == c->RefFrame[0]) search_stack(c, mvRow, mvCol, l, weight);
    } else {
        if (m->ref[0] == c->RefFrame[0] && m->ref[1] == c->RefFrame[1]) compound_search_stack(c, mvRow, mvCol, weight);
    }
}

static void scan_row(struct av1_ctx* c, int deltaRow, int isCompound) {
    int bw4 = BW4(c->MiSize);
    int end4 = Min(Min(bw4, c->MiCols - c->MiCol), 16);
    int deltaCol = 0;
    int useStep16 = bw4 >= 16;
    if (Abs(deltaRow) > 1) {
        deltaRow += c->MiRow & 1;
        deltaCol = 1 - (c->MiCol & 1);
    }
    int i = 0;
    while (i < end4) {
        int mvRow = c->MiRow + deltaRow, mvCol = c->MiCol + deltaCol + i;
        if (!is_inside(c, mvRow, mvCol)) break;
        int len = Min(bw4, BW4(miat(c, mvRow, mvCol)->MiSize));
        if (Abs(deltaRow) > 1) len = Max(2, len);
        if (useStep16) len = Max(4, len);
        add_ref_mv_candidate(c, mvRow, mvCol, isCompound, len * 2);
        i += len;
    }
}

static void scan_col(struct av1_ctx* c, int deltaCol, int isCompound) {
    int bh4 = BH4(c->MiSize);
    int end4 = Min(Min(bh4, c->MiRows - c->MiRow), 16);
    int deltaRow = 0;
    int useStep16 = bh4 >= 16;
    if (Abs(deltaCol) > 1) {
        deltaRow = 1 - (c->MiRow & 1);
        deltaCol += c->MiCol & 1;
    }
    int i = 0;
    while (i < end4) {
        int mvRow = c->MiRow + deltaRow + i, mvCol = c->MiCol + deltaCol;
        if (!is_inside(c, mvRow, mvCol)) break;
        int len = Min(bh4, BH4(miat(c, mvRow, mvCol)->MiSize));
        if (Abs(deltaCol) > 1) len = Max(2, len);
        if (useStep16) len = Max(4, len);
        add_ref_mv_candidate(c, mvRow, mvCol, isCompound, len * 2);
        i += len;
    }
}

static void scan_point(struct av1_ctx* c, int deltaRow, int deltaCol, int isCompound) {
    int mvRow = c->MiRow + deltaRow, mvCol = c->MiCol + deltaCol;
    if (is_inside(c, mvRow, mvCol) && miat(c, mvRow, mvCol)->written) add_ref_mv_candidate(c, mvRow, mvCol, isCompound, 4);
}

static void add_tpl_ref_mv(struct av1_ctx* c, int deltaRow, int deltaCol, int isCompound) {
    int mvRow = (c->MiRow + deltaRow) | 1, mvCol = (c->MiCol + deltaCol) | 1;
    if (!is_inside(c, mvRow, mvCol)) return;
    int x8 = mvCol >> 1, y8 = mvRow >> 1, w8 = c->MiCols >> 1;
    if (deltaRow == 0 && deltaCol == 0) c->ZeroMvContext = 1;
    if (!isCompound) {
        const int16_t* p = &c->MotionFieldMvs[c->RefFrame[0]][(y8 * w8 + x8) * 2];
        if (p[0] == -32768) return;
        int cand[2] = { p[0], p[1] };
        lower_mv_precision(c, cand);
        if (deltaRow == 0 && deltaCol == 0) {
            if (Abs(cand[0] - c->GlobalMvs[0][0]) >= 16 || Abs(cand[1] - c->GlobalMvs[0][1]) >= 16) c->ZeroMvContext = 1;
            else c->ZeroMvContext = 0;
        }
        int idx;
        for (idx = 0; idx < c->NumMvFound; idx++)
            if (cand[0] == c->RefStackMv[idx][0][0] && cand[1] == c->RefStackMv[idx][0][1]) break;
        if (idx < c->NumMvFound) c->WeightStack[idx] += 2;
        else if (c->NumMvFound < MAX_REF_MV_STACK_SIZE) {
            c->RefStackMv[c->NumMvFound][0][0] = cand[0];
            c->RefStackMv[c->NumMvFound][0][1] = cand[1];
            c->WeightStack[c->NumMvFound] = 2;
            c->NumMvFound++;
        }
    } else {
        const int16_t* p0 = &c->MotionFieldMvs[c->RefFrame[0]][(y8 * w8 + x8) * 2];
        if (p0[0] == -32768) return;
        const int16_t* p1 = &c->MotionFieldMvs[c->RefFrame[1]][(y8 * w8 + x8) * 2];
        if (p1[0] == -32768) return;
        int c0[2] = { p0[0], p0[1] }, c1[2] = { p1[0], p1[1] };
        lower_mv_precision(c, c0);
        lower_mv_precision(c, c1);
        if (deltaRow == 0 && deltaCol == 0) {
            if (Abs(c0[0] - c->GlobalMvs[0][0]) >= 16 || Abs(c0[1] - c->GlobalMvs[0][1]) >= 16 ||
                Abs(c1[0] - c->GlobalMvs[1][0]) >= 16 || Abs(c1[1] - c->GlobalMvs[1][1]) >= 16) c->ZeroMvContext = 1;
            else c->ZeroMvContext = 0;
        }
        int idx;
        for (idx = 0; idx < c->NumMvFound; idx++)
            if (c0[0] == c->RefStackMv[idx][0][0] && c0[1] == c->RefStackMv[idx][0][1] &&
                c1[0] == c->RefStackMv[idx][1][0] && c1[1] == c->RefStackMv[idx][1][1]) break;
        if (idx < c->NumMvFound) c->WeightStack[idx] += 2;
        else if (c->NumMvFound < MAX_REF_MV_STACK_SIZE) {
            c->RefStackMv[c->NumMvFound][0][0] = c0[0]; c->RefStackMv[c->NumMvFound][0][1] = c0[1];
            c->RefStackMv[c->NumMvFound][1][0] = c1[0]; c->RefStackMv[c->NumMvFound][1][1] = c1[1];
            c->WeightStack[c->NumMvFound] = 2;
            c->NumMvFound++;
        }
    }
}

static void temporal_scan(struct av1_ctx* c, int isCompound) {
    int bw4 = BW4(c->MiSize), bh4 = BH4(c->MiSize);
    int stepW4 = bw4 >= 16 ? 4 : 2, stepH4 = bh4 >= 16 ? 4 : 2;
    for (int dr = 0; dr < Min(bh4, 16); dr += stepH4)
        for (int dc = 0; dc < Min(bw4, 16); dc += stepW4) add_tpl_ref_mv(c, dr, dc, isCompound);
    int allowExt = bh4 >= 2 && bh4 < 16 && bw4 >= 2 && bw4 < 16;
    if (allowExt) {
        int pos[3][2] = { { bh4, -2 }, { bh4, bw4 }, { bh4 - 2, bw4 } };
        for (int i = 0; i < 3; i++) {
            int dr = pos[i][0], dc = pos[i][1];
            int row = (c->MiRow & 15) + dr, col = (c->MiCol & 15) + dc;
            if (row >= 0 && row < 16 && col >= 0 && col < 16) add_tpl_ref_mv(c, dr, dc, isCompound);
        }
    }
}

static void mv_sort(struct av1_ctx* c, int start, int end, int isCompound) {
    while (end > start) {
        int newEnd = start;
        for (int idx = start + 1; idx < end; idx++) {
            if (c->WeightStack[idx - 1] < c->WeightStack[idx]) {
                int t = c->WeightStack[idx - 1]; c->WeightStack[idx - 1] = c->WeightStack[idx]; c->WeightStack[idx] = t;
                for (int l = 0; l < 1 + isCompound; l++) for (int k = 0; k < 2; k++) {
                    t = c->RefStackMv[idx - 1][l][k]; c->RefStackMv[idx - 1][l][k] = c->RefStackMv[idx][l][k]; c->RefStackMv[idx][l][k] = t;
                }
                newEnd = idx;
            }
        }
        end = newEnd;
    }
}

static void add_extra_mv_candidate(struct av1_ctx* c, int mvRow, int mvCol, int isCompound) {
    const struct av1_mi* m = miat(c, mvRow, mvCol);
    if (isCompound) {
        for (int cl = 0; cl < 2; cl++) {
            int candRef = m->ref[cl];
            if (candRef > INTRA_FRAME) {
                for (int list = 0; list < 2; list++) {
                    int cand[2] = { m->mv[cl][0], m->mv[cl][1] };
                    if (candRef == c->RefFrame[list] && c->RefIdCount[list] < 2) {
                        c->RefIdMvs[list][c->RefIdCount[list]][0] = cand[0];
                        c->RefIdMvs[list][c->RefIdCount[list]][1] = cand[1];
                        c->RefIdCount[list]++;
                    } else if (c->RefDiffCount[list] < 2) {
                        if (c->RefFrameSignBias[candRef] != c->RefFrameSignBias[c->RefFrame[list]]) { cand[0] = -cand[0]; cand[1] = -cand[1]; }
                        c->RefDiffMvs[list][c->RefDiffCount[list]][0] = cand[0];
                        c->RefDiffMvs[list][c->RefDiffCount[list]][1] = cand[1];
                        c->RefDiffCount[list]++;
                    }
                }
            }
        }
    } else {
        for (int cl = 0; cl < 2; cl++) {
            int candRef = m->ref[cl];
            if (candRef > INTRA_FRAME) {
                int cand[2] = { m->mv[cl][0], m->mv[cl][1] };
                if (c->RefFrameSignBias[candRef] != c->RefFrameSignBias[c->RefFrame[0]]) { cand[0] = -cand[0]; cand[1] = -cand[1]; }
                int idx;
                for (idx = 0; idx < c->NumMvFound; idx++)
                    if (cand[0] == c->RefStackMv[idx][0][0] && cand[1] == c->RefStackMv[idx][0][1]) break;
                if (idx == c->NumMvFound) {
                    c->RefStackMv[idx][0][0] = cand[0]; c->RefStackMv[idx][0][1] = cand[1];
                    c->WeightStack[idx] = 2;
                    c->NumMvFound++;
                }
            }
        }
    }
}

static void extra_search(struct av1_ctx* c, int isCompound) {
    for (int l = 0; l < 2; l++) c->RefIdCount[l] = c->RefDiffCount[l] = 0;
    int w4 = Min(16, BW4(c->MiSize)), h4 = Min(16, BH4(c->MiSize));
    w4 = Min(w4, c->MiCols - c->MiCol);
    h4 = Min(h4, c->MiRows - c->MiRow);
    int num4x4 = Min(w4, h4);
    for (int pass = 0; pass < 2; pass++) {
        int idx = 0;
        while (idx < num4x4 && c->NumMvFound < 2) {
            int mvRow, mvCol;
            if (pass == 0) { mvRow = c->MiRow - 1; mvCol = c->MiCol + idx; }
            else { mvRow = c->MiRow + idx; mvCol = c->MiCol - 1; }
            if (!is_inside(c, mvRow, mvCol)) break;
            add_extra_mv_candidate(c, mvRow, mvCol, isCompound);
            if (pass == 0) idx += BW4(miat(c, mvRow, mvCol)->MiSize);
            else idx += BH4(miat(c, mvRow, mvCol)->MiSize);
        }
    }
    if (isCompound) {
        int comb[2][2][2];
        for (int list = 0; list < 2; list++) {
            int cc = 0;
            for (int idx = 0; idx < c->RefIdCount[list]; idx++) { comb[cc][list][0] = c->RefIdMvs[list][idx][0]; comb[cc][list][1] = c->RefIdMvs[list][idx][1]; cc++; }
            for (int idx = 0; idx < c->RefDiffCount[list] && cc < 2; idx++) { comb[cc][list][0] = c->RefDiffMvs[list][idx][0]; comb[cc][list][1] = c->RefDiffMvs[list][idx][1]; cc++; }
            while (cc < 2) { comb[cc][list][0] = c->GlobalMvs[list][0]; comb[cc][list][1] = c->GlobalMvs[list][1]; cc++; }
        }
        if (c->NumMvFound == 1) {
            int n = c->NumMvFound;
            int same = comb[0][0][0] == c->RefStackMv[0][0][0] && comb[0][0][1] == c->RefStackMv[0][0][1] &&
                       comb[0][1][0] == c->RefStackMv[0][1][0] && comb[0][1][1] == c->RefStackMv[0][1][1];
            int k = same ? 1 : 0;
            for (int l = 0; l < 2; l++) { c->RefStackMv[n][l][0] = comb[k][l][0]; c->RefStackMv[n][l][1] = comb[k][l][1]; }
            c->WeightStack[n] = 2;
            c->NumMvFound++;
        } else {
            for (int idx = 0; idx < 2; idx++) {
                int n = c->NumMvFound;
                for (int l = 0; l < 2; l++) { c->RefStackMv[n][l][0] = comb[idx][l][0]; c->RefStackMv[n][l][1] = comb[idx][l][1]; }
                c->WeightStack[n] = 2;
                c->NumMvFound++;
            }
        }
    } else {
        for (int idx = c->NumMvFound; idx < 2; idx++) { c->RefStackMv[idx][0][0] = c->GlobalMvs[0][0]; c->RefStackMv[idx][0][1] = c->GlobalMvs[0][1]; }
    }
}

static inline int clamp_mv_row(const struct av1_ctx* c, int mvec, int border) {
    int bh4 = BH4(c->MiSize);
    int top = -((c->MiRow * MI_SIZE) * 8);
    int bot = ((c->MiRows - bh4 - c->MiRow) * MI_SIZE) * 8;
    return Clip3(top - border, bot + border, mvec);
}
static inline int clamp_mv_col(const struct av1_ctx* c, int mvec, int border) {
    int bw4 = BW4(c->MiSize);
    int left = -((c->MiCol * MI_SIZE) * 8);
    int right = ((c->MiCols - bw4 - c->MiCol) * MI_SIZE) * 8;
    return Clip3(left - border, right + border, mvec);
}

static void find_mv_stack(struct av1_ctx* c, int isCompound) {
    int bw4 = BW4(c->MiSize), bh4 = BH4(c->MiSize);
    c->NumMvFound = 0;
    c->NewMvCount = 0;
    setup_global_mv(c, 0, c->GlobalMvs[0]);
    if (isCompound) setup_global_mv(c, 1, c->GlobalMvs[1]);
    c->FoundMatch = 0;
    scan_row(c, -1, isCompound);
    int foundAbove = c->FoundMatch;
    c->FoundMatch = 0;
    scan_col(c, -1, isCompound);
    int foundLeft = c->FoundMatch;
    c->FoundMatch = 0;
    if (Max(bw4, bh4) <= 16) scan_point(c, -1, bw4, isCompound);
    if (c->FoundMatch) foundAbove = 1;
    c->CloseMatches = foundAbove + foundLeft;
    int numNearest = c->NumMvFound, numNew = c->NewMvCount;
    for (int i = 0; i < numNearest; i++) c->WeightStack[i] += REF_CAT_LEVEL;
    c->ZeroMvContext = 0;
    if (c->use_ref_frame_mvs) temporal_scan(c, isCompound);
    scan_point(c, -1, -1, isCompound);
    if (c->FoundMatch) foundAbove = 1;
    c->FoundMatch = 0;
    scan_row(c, -3, isCompound);
    if (c->FoundMatch) foundAbove = 1;
    c->FoundMatch = 0;
    scan_col(c, -3, isCompound);
    if (c->FoundMatch) foundLeft = 1;
    c->FoundMatch = 0;
    if (bh4 > 1) scan_row(c, -5, isCompound);
    if (c->FoundMatch) foundAbove = 1;
    c->FoundMatch = 0;
    if (bw4 > 1) scan_col(c, -5, isCompound);
    if (c->FoundMatch) foundLeft = 1;
    c->TotalMatches = foundAbove + foundLeft;
    mv_sort(c, 0, numNearest, isCompound);
    mv_sort(c, numNearest, c->NumMvFound, isCompound);
    if (c->NumMvFound < 2) extra_search(c, isCompound);
    /* Kontexte und Begrenzung */
    for (int idx = 0; idx < c->NumMvFound; idx++) {
        int z = 0;
        if (idx + 1 < c->NumMvFound) {
            int w0 = c->WeightStack[idx], w1 = c->WeightStack[idx + 1];
            if (w0 >= REF_CAT_LEVEL) { if (w1 < REF_CAT_LEVEL) z = 1; }
            else z = 2;
        }
        c->DrlCtxStack[idx] = z;
    }
    int bw = BLKW(c->MiSize), bh = BLKH(c->MiSize);
    for (int l = 0; l < 1 + isCompound; l++)
        for (int idx = 0; idx < c->NumMvFound; idx++) {
            c->RefStackMv[idx][l][0] = clamp_mv_row(c, c->RefStackMv[idx][l][0], MV_BORDER + bh * 8);
            c->RefStackMv[idx][l][1] = clamp_mv_col(c, c->RefStackMv[idx][l][1], MV_BORDER + bw * 8);
        }
    if (c->CloseMatches == 0) {
        c->NewMvContext = Min(c->TotalMatches, 1);
        c->RefMvContext = c->TotalMatches;
    } else if (c->CloseMatches == 1) {
        c->NewMvContext = 3 - Min(numNew, 1);
        c->RefMvContext = 2 + c->TotalMatches;
    } else {
        c->NewMvContext = 5 - Min(numNew, 1);
        c->RefMvContext = 5;
    }
}

static int has_overlappable_candidates(const struct av1_ctx* c) {
    if (c->AvailU) {
        int w4 = BW4(c->MiSize);
        for (int x4 = c->MiCol; x4 < Min(c->MiCols, c->MiCol + w4); x4 += 2)
            if (miat(c, c->MiRow - 1, x4 | 1)->ref[0] > INTRA_FRAME) return 1;
    }
    if (c->AvailL) {
        int h4 = BH4(c->MiSize);
        for (int y4 = c->MiRow; y4 < Min(c->MiRows, c->MiRow + h4); y4 += 2)
            if (miat(c, y4 | 1, c->MiCol - 1)->ref[0] > INTRA_FRAME) return 1;
    }
    return 0;
}

static void add_sample(struct av1_ctx* c, int deltaRow, int deltaCol) {
    if (c->NumSamplesScanned >= LEAST_SQUARES_SAMPLES_MAX) return;
    int mvRow = c->MiRow + deltaRow, mvCol = c->MiCol + deltaCol;
    if (!is_inside(c, mvRow, mvCol)) return;
    const struct av1_mi* m = miat(c, mvRow, mvCol);
    if (!m->written) return;
    if (m->ref[0] != c->RefFrame[0]) return;
    if (m->ref[1] != NONE) return;
    int candSz = m->MiSize;
    int candW4 = BW4(candSz), candH4 = BH4(candSz);
    int candRow = mvRow & ~(candH4 - 1), candCol = mvCol & ~(candW4 - 1);
    int midY = candRow * 4 + candH4 * 2 - 1, midX = candCol * 4 + candW4 * 2 - 1;
    int threshold = Clip3(16, 112, Max(BLKW(c->MiSize), BLKH(c->MiSize)));
    const struct av1_mi* cm = miat(c, candRow, candCol);
    int mvDiffRow = Abs(cm->mv[0][0] - c->Mv[0][0]);
    int mvDiffCol = Abs(cm->mv[0][1] - c->Mv[0][1]);
    int valid = (mvDiffRow + mvDiffCol) <= threshold;
    c->NumSamplesScanned++;
    if (!valid && c->NumSamplesScanned > 1) return;
    int* cl = c->CandList[c->NumSamples];
    cl[0] = midY * 8; cl[1] = midX * 8;
    cl[2] = midY * 8 + cm->mv[0][0]; cl[3] = midX * 8 + cm->mv[0][1];
    if (valid) c->NumSamples++;
}

static void find_warp_samples(struct av1_ctx* c) {
    c->NumSamples = c->NumSamplesScanned = 0;
    int w4 = BW4(c->MiSize), h4 = BH4(c->MiSize);
    int doTopLeft = 1, doTopRight = 1;
    if (c->AvailU) {
        int srcSize = miat(c, c->MiRow - 1, c->MiCol)->MiSize;
        int srcW = BW4(srcSize);
        if (w4 <= srcW) {
            int colOffset = -(c->MiCol & (srcW - 1));
            if (colOffset < 0) doTopLeft = 0;
            if (colOffset + srcW > w4) doTopRight = 0;
            add_sample(c, -1, 0);
        } else {
            int miStep;
            for (int i = 0; i < Min(w4, c->MiCols - c->MiCol); i += miStep) {
                srcSize = miat(c, c->MiRow - 1, c->MiCol + i)->MiSize;
                srcW = BW4(srcSize);
                miStep = Min(w4, srcW);
                add_sample(c, -1, i);
            }
        }
    }
    if (c->AvailL) {
        int srcSize = miat(c, c->MiRow, c->MiCol - 1)->MiSize;
        int srcH = BH4(srcSize);
        if (h4 <= srcH) {
            int rowOffset = -(c->MiRow & (srcH - 1));
            if (rowOffset < 0) doTopLeft = 0;
            add_sample(c, 0, -1);
        } else {
            int miStep;
            for (int i = 0; i < Min(h4, c->MiRows - c->MiRow); i += miStep) {
                srcSize = miat(c, c->MiRow + i, c->MiCol - 1)->MiSize;
                srcH = BH4(srcSize);
                miStep = Min(h4, srcH);
                add_sample(c, i, -1);
            }
        }
    }
    if (doTopLeft) add_sample(c, -1, -1);
    if (doTopRight && Max(w4, h4) <= 16) add_sample(c, -1, w4);
    if (c->NumSamples == 0 && c->NumSamplesScanned > 0) c->NumSamples = 1;
}
