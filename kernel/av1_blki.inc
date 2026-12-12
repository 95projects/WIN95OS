/* SPDX-License-Identifier: MPL-2.0
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
/* Inter-Modus-Info (Spezifikation 5.11.23ff): Referenzbilder, Modi, Bewegungsvektoren, Bewegungsmodus, Verbundtyp */

static int count_refs(const struct av1_ctx* c, int ft) {
    int n = 0;
    if (c->AvailU) { n += c->AboveRefFrame[0] == ft; n += c->AboveRefFrame[1] == ft; }
    if (c->AvailL) { n += c->LeftRefFrame[0] == ft; n += c->LeftRefFrame[1] == ft; }
    return n;
}
static inline int ref_count_ctx(int a, int b) { return a < b ? 0 : a == b ? 1 : 2; }
static inline int check_backward(int r) { return r >= BWDREF_FRAME && r <= ALTREF_FRAME; }

static int ctx_cr(const struct av1_ctx* c) { return ref_count_ctx(count_refs(c, LAST_FRAME) + count_refs(c, LAST2_FRAME), count_refs(c, LAST3_FRAME) + count_refs(c, GOLDEN_FRAME)); }
static int ctx_cr1(const struct av1_ctx* c) { return ref_count_ctx(count_refs(c, LAST_FRAME), count_refs(c, LAST2_FRAME)); }
static int ctx_cr2(const struct av1_ctx* c) { return ref_count_ctx(count_refs(c, LAST3_FRAME), count_refs(c, GOLDEN_FRAME)); }
static int ctx_cb(const struct av1_ctx* c) { return ref_count_ctx(count_refs(c, BWDREF_FRAME) + count_refs(c, ALTREF2_FRAME), count_refs(c, ALTREF_FRAME)); }
static int ctx_cb1(const struct av1_ctx* c) { return ref_count_ctx(count_refs(c, BWDREF_FRAME), count_refs(c, ALTREF2_FRAME)); }
static int ctx_sr1(const struct av1_ctx* c) {
    int f = count_refs(c, LAST_FRAME) + count_refs(c, LAST2_FRAME) + count_refs(c, LAST3_FRAME) + count_refs(c, GOLDEN_FRAME);
    int b = count_refs(c, BWDREF_FRAME) + count_refs(c, ALTREF2_FRAME) + count_refs(c, ALTREF_FRAME);
    return ref_count_ctx(f, b);
}
static int ctx_uc1(const struct av1_ctx* c) { return ref_count_ctx(count_refs(c, LAST2_FRAME), count_refs(c, LAST3_FRAME) + count_refs(c, GOLDEN_FRAME)); }

static int ctx_comp_mode(const struct av1_ctx* c) {
    int ctx;
    if (c->AvailU && c->AvailL) {
        if (c->AboveSingle && c->LeftSingle) ctx = check_backward(c->AboveRefFrame[0]) ^ check_backward(c->LeftRefFrame[0]);
        else if (c->AboveSingle) ctx = 2 + (check_backward(c->AboveRefFrame[0]) || c->AboveIntra);
        else if (c->LeftSingle) ctx = 2 + (check_backward(c->LeftRefFrame[0]) || c->LeftIntra);
        else ctx = 4;
    } else if (c->AvailU) ctx = c->AboveSingle ? check_backward(c->AboveRefFrame[0]) : 3;
    else if (c->AvailL) ctx = c->LeftSingle ? check_backward(c->LeftRefFrame[0]) : 3;
    else ctx = 1;
    return ctx;
}

static inline int is_samedir_ref_pair(int a, int b) { return (a >= BWDREF_FRAME) == (b >= BWDREF_FRAME); }

static int ctx_comp_ref_type(const struct av1_ctx* c) {
    int above0 = c->AboveRefFrame[0], above1 = c->AboveRefFrame[1], left0 = c->LeftRefFrame[0], left1 = c->LeftRefFrame[1];
    int aboveCompInter = c->AvailU && !c->AboveIntra && !c->AboveSingle;
    int leftCompInter = c->AvailL && !c->LeftIntra && !c->LeftSingle;
    int aboveUniComp = aboveCompInter && is_samedir_ref_pair(above0, above1);
    int leftUniComp = leftCompInter && is_samedir_ref_pair(left0, left1);
    int ctx;
    if (c->AvailU && !c->AboveIntra && c->AvailL && !c->LeftIntra) {
        int samedir = is_samedir_ref_pair(above0, left0);
        if (!aboveCompInter && !leftCompInter) ctx = 1 + 2 * samedir;
        else if (!aboveCompInter) ctx = !leftUniComp ? 1 : 3 + samedir;
        else if (!leftCompInter) ctx = !aboveUniComp ? 1 : 3 + samedir;
        else {
            if (!aboveUniComp && !leftUniComp) ctx = 0;
            else if (!aboveUniComp || !leftUniComp) ctx = 2;
            else ctx = 3 + ((above0 == BWDREF_FRAME) == (left0 == BWDREF_FRAME));
        }
    } else if (c->AvailU && c->AvailL) {
        if (aboveCompInter) ctx = 1 + 2 * aboveUniComp;
        else if (leftCompInter) ctx = 1 + 2 * leftUniComp;
        else ctx = 2;
    } else if (aboveCompInter) ctx = 4 * aboveUniComp;
    else if (leftCompInter) ctx = 4 * leftUniComp;
    else ctx = 2;
    return ctx;
}

static void read_ref_frames(struct av1_ctx* c) {
    if (c->skip_mode) {
        c->RefFrame[0] = c->SkipModeFrame[0]; c->RefFrame[1] = c->SkipModeFrame[1];
    } else if (seg_feature_active(c, SEG_LVL_REF_FRAME)) {
        c->RefFrame[0] = c->FeatureData[c->segment_id][SEG_LVL_REF_FRAME]; c->RefFrame[1] = NONE;
    } else if (seg_feature_active(c, SEG_LVL_SKIP) || seg_feature_active(c, SEG_LVL_GLOBALMV)) {
        c->RefFrame[0] = LAST_FRAME; c->RefFrame[1] = NONE;
    } else {
        int bw4 = BW4(c->MiSize), bh4 = BH4(c->MiSize);
        int compMode = SINGLE_REFERENCE;
        if (c->reference_select && Min(bw4, bh4) >= 2) compMode = SYM(T->comp_mode[ctx_comp_mode(c)]);
        if (compMode == COMPOUND_REFERENCE) {
            int crt = SYM(T->comp_ref_type[ctx_comp_ref_type(c)]);
            if (crt == UNIDIR_COMP_REFERENCE) {
                if (SYM(T->uni_comp_ref[ctx_sr1(c)][0])) { c->RefFrame[0] = BWDREF_FRAME; c->RefFrame[1] = ALTREF_FRAME; }
                else if (SYM(T->uni_comp_ref[ctx_uc1(c)][1])) {
                    if (SYM(T->uni_comp_ref[ctx_cr2(c)][2])) { c->RefFrame[0] = LAST_FRAME; c->RefFrame[1] = GOLDEN_FRAME; }
                    else { c->RefFrame[0] = LAST_FRAME; c->RefFrame[1] = LAST3_FRAME; }
                } else { c->RefFrame[0] = LAST_FRAME; c->RefFrame[1] = LAST2_FRAME; }
            } else {
                if (SYM(T->comp_ref[ctx_cr(c)][0]) == 0) c->RefFrame[0] = SYM(T->comp_ref[ctx_cr1(c)][1]) ? LAST2_FRAME : LAST_FRAME;
                else c->RefFrame[0] = SYM(T->comp_ref[ctx_cr2(c)][2]) ? GOLDEN_FRAME : LAST3_FRAME;
                if (SYM(T->comp_bwd_ref[ctx_cb(c)][0]) == 0) c->RefFrame[1] = SYM(T->comp_bwd_ref[ctx_cb1(c)][1]) ? ALTREF2_FRAME : BWDREF_FRAME;
                else c->RefFrame[1] = ALTREF_FRAME;
            }
        } else {
            if (SYM(T->single_ref[ctx_sr1(c)][0])) {
                if (SYM(T->single_ref[ctx_cb(c)][1]) == 0) c->RefFrame[0] = SYM(T->single_ref[ctx_cb1(c)][5]) ? ALTREF2_FRAME : BWDREF_FRAME;
                else c->RefFrame[0] = ALTREF_FRAME;
            } else {
                if (SYM(T->single_ref[ctx_cr(c)][2])) c->RefFrame[0] = SYM(T->single_ref[ctx_cr2(c)][4]) ? GOLDEN_FRAME : LAST3_FRAME;
                else c->RefFrame[0] = SYM(T->single_ref[ctx_cr1(c)][3]) ? LAST2_FRAME : LAST_FRAME;
            }
            c->RefFrame[1] = NONE;
        }
    }
}

static int get_mode(const struct av1_ctx* c, int refList) {
    int m = c->YMode;
    if (refList == 0) {
        if (m < NEAREST_NEARESTMV) return m;
        if (m == NEW_NEWMV || m == NEW_NEARESTMV || m == NEW_NEARMV) return NEWMV;
        if (m == NEAREST_NEARESTMV || m == NEAREST_NEWMV) return NEARESTMV;
        if (m == NEAR_NEARMV || m == NEAR_NEWMV) return NEARMV;
        return GLOBALMV;
    }
    if (m == NEW_NEWMV || m == NEAREST_NEWMV || m == NEAR_NEWMV) return NEWMV;
    if (m == NEAREST_NEARESTMV || m == NEW_NEARESTMV) return NEARESTMV;
    if (m == NEAR_NEARMV || m == NEW_NEARMV) return NEARMV;
    return GLOBALMV;
}

static int read_mv_component(struct av1_ctx* c, int mvCtx, int comp) {
    int sign = SYM(T->mv_sign[mvCtx][comp]);
    int cls = SYM(T->mv_class[mvCtx][comp]);
    int mag;
    if (cls == 0) {
        int bit = SYM(T->mv_class0_bit[mvCtx][comp]);
        int fr = c->force_integer_mv ? 3 : SYM(T->mv_class0_fr[mvCtx][comp][bit]);
        int hp = c->allow_high_precision_mv ? SYM(T->mv_class0_hp[mvCtx][comp]) : 1;
        mag = ((bit << 3) | (fr << 1) | hp) + 1;
    } else {
        int d = 0;
        for (int i = 0; i < cls; i++) d |= SYM(T->mv_bit[mvCtx][comp][i]) << i;
        mag = 2 << (cls + 2);
        int fr = c->force_integer_mv ? 3 : SYM(T->mv_fr[mvCtx][comp]);
        int hp = c->allow_high_precision_mv ? SYM(T->mv_hp[mvCtx][comp]) : 1;
        mag += ((d << 3) | (fr << 1) | hp) + 1;
    }
    return sign ? -mag : mag;
}

static void read_mv(struct av1_ctx* c, int ref) {
    int diff[2] = { 0, 0 };
    int mvCtx = c->use_intrabc ? 1 : 0;
    int joint = SYM(T->mv_joint[mvCtx]);
    if (joint == MV_JOINT_HZVNZ || joint == MV_JOINT_HNZVNZ) diff[0] = read_mv_component(c, mvCtx, 0);
    if (joint == MV_JOINT_HNZVZ || joint == MV_JOINT_HNZVNZ) diff[1] = read_mv_component(c, mvCtx, 1);
    c->Mv[ref][0] = c->PredMv[ref][0] + diff[0];
    c->Mv[ref][1] = c->PredMv[ref][1] + diff[1];
}

static void assign_mv(struct av1_ctx* c, int isCompound) {
    for (int i = 0; i < 1 + isCompound; i++) {
        int compMode = c->use_intrabc ? NEWMV : get_mode(c, i);
        if (c->use_intrabc) {
            c->PredMv[0][0] = c->RefStackMv[0][0][0]; c->PredMv[0][1] = c->RefStackMv[0][0][1];
            if (c->PredMv[0][0] == 0 && c->PredMv[0][1] == 0) { c->PredMv[0][0] = c->RefStackMv[1][0][0]; c->PredMv[0][1] = c->RefStackMv[1][0][1]; }
            if (c->PredMv[0][0] == 0 && c->PredMv[0][1] == 0) {
                int sbSize4 = c->seq.use_128x128_superblock ? 32 : 16;
                if (c->MiRow - sbSize4 < c->MiRowStart) {
                    c->PredMv[0][0] = 0;
                    c->PredMv[0][1] = -(sbSize4 * MI_SIZE + 256) * 8;
                } else {
                    c->PredMv[0][0] = -(sbSize4 * MI_SIZE * 8);
                    c->PredMv[0][1] = 0;
                }
            }
        } else if (compMode == GLOBALMV) {
            c->PredMv[i][0] = c->GlobalMvs[i][0]; c->PredMv[i][1] = c->GlobalMvs[i][1];
        } else {
            int pos = compMode == NEARESTMV ? 0 : c->RefMvIdx;
            if (compMode == NEWMV && c->NumMvFound <= 1) pos = 0;
            c->PredMv[i][0] = c->RefStackMv[pos][i][0]; c->PredMv[i][1] = c->RefStackMv[pos][i][1];
        }
        if (compMode == NEWMV) read_mv(c, i);
        else { c->Mv[i][0] = c->PredMv[i][0]; c->Mv[i][1] = c->PredMv[i][1]; }
    }
}

static int is_scaled(const struct av1_ctx* c, int refFrame) {
    const struct av1_ref* r = c->ref[c->ref_frame_idx[refFrame - LAST_FRAME]];
    int xs = ((r->UpscaledWidth << 14) + (c->FrameWidth / 2)) / c->FrameWidth;
    int ys = ((r->FrameHeight << 14) + (c->FrameHeight / 2)) / c->FrameHeight;
    return xs != (1 << 14) || ys != (1 << 14);
}

static void read_interintra_mode(struct av1_ctx* c, int isCompound) {
    if (!c->skip_mode && c->seq.enable_interintra_compound && !isCompound && c->MiSize >= BLOCK_8X8 && c->MiSize <= BLOCK_32X32) {
        int ctx = Size_Group[c->MiSize] - 1;
        c->interintra = SYM(T->inter_intra[ctx]);
        if (c->interintra) {
            c->interintra_mode = SYM(T->inter_intra_mode[ctx]);
            c->RefFrame[1] = INTRA_FRAME;
            c->AngleDeltaY = c->AngleDeltaUV = 0;
            c->use_filter_intra = 0;
            c->wedge_interintra = SYM(T->wedge_inter_intra[c->MiSize]);
            if (c->wedge_interintra) { c->wedge_index = SYM(T->wedge_index[c->MiSize]); c->wedge_sign = 0; }
        }
    } else c->interintra = 0;
}

static void read_motion_mode(struct av1_ctx* c, int isCompound) {
    c->motion_mode = SIMPLE;
    if (c->skip_mode) return;
    if (!c->is_motion_mode_switchable) return;
    if (Min(BLKW(c->MiSize), BLKH(c->MiSize)) < 8) return;
    if (!c->force_integer_mv && (c->YMode == GLOBALMV || c->YMode == GLOBAL_GLOBALMV))
        if (c->GmType[c->RefFrame[0]] > TRANSLATION) return;
    if (isCompound || c->RefFrame[1] == INTRA_FRAME || !has_overlappable_candidates(c)) return;
    find_warp_samples(c);
    if (c->force_integer_mv || c->NumSamples == 0 || !c->allow_warped_motion || is_scaled(c, c->RefFrame[0])) {
        c->motion_mode = SYM(T->use_obmc[c->MiSize]) ? OBMC : SIMPLE;
    } else {
        c->motion_mode = SYM(T->motion_mode[c->MiSize]);
    }
}

static void read_compound_type(struct av1_ctx* c, int isCompound) {
    c->comp_group_idx = 0;
    c->compound_idx = 1;
    if (c->skip_mode) { c->compound_type = COMPOUND_AVERAGE; return; }
    if (isCompound) {
        int n = Wedge_Bits[c->MiSize];
        if (c->seq.enable_masked_compound) {
            int ctx = 0;
            if (c->AvailU) {
                if (!c->AboveSingle) ctx += miat(c, c->MiRow - 1, c->MiCol)->comp_group_idx;
                else if (c->AboveRefFrame[0] == ALTREF_FRAME) ctx += 3;
            }
            if (c->AvailL) {
                if (!c->LeftSingle) ctx += miat(c, c->MiRow, c->MiCol - 1)->comp_group_idx;
                else if (c->LeftRefFrame[0] == ALTREF_FRAME) ctx += 3;
            }
            c->comp_group_idx = SYM(T->comp_group_idx[Min(5, ctx)]);
        }
        if (c->comp_group_idx == 0) {
            if (c->seq.enable_jnt_comp) {
                int fwd = Abs(get_relative_dist(c, c->OrderHints[c->RefFrame[0]], c->OrderHint));
                int bck = Abs(get_relative_dist(c, c->OrderHints[c->RefFrame[1]], c->OrderHint));
                int ctx = fwd == bck ? 3 : 0;
                if (c->AvailU) {
                    if (!c->AboveSingle) ctx += miat(c, c->MiRow - 1, c->MiCol)->compound_idx;
                    else if (c->AboveRefFrame[0] == ALTREF_FRAME) ctx++;
                }
                if (c->AvailL) {
                    if (!c->LeftSingle) ctx += miat(c, c->MiRow, c->MiCol - 1)->compound_idx;
                    else if (c->LeftRefFrame[0] == ALTREF_FRAME) ctx++;
                }
                c->compound_idx = SYM(T->compound_idx[ctx]);
                c->compound_type = c->compound_idx ? COMPOUND_AVERAGE : COMPOUND_DISTANCE;
            } else c->compound_type = COMPOUND_AVERAGE;
        } else {
            if (n == 0) c->compound_type = COMPOUND_DIFFWTD;
            else c->compound_type = SYM(T->compound_type[c->MiSize]);
        }
        if (c->compound_type == COMPOUND_WEDGE) {
            c->wedge_index = SYM(T->wedge_index[c->MiSize]);
            c->wedge_sign = ec_lit(c, 1);
        } else if (c->compound_type == COMPOUND_DIFFWTD) {
            c->mask_type = ec_lit(c, 1);
        }
    } else {
        if (c->interintra) c->compound_type = c->wedge_interintra ? COMPOUND_WEDGE : COMPOUND_INTRA;
        else c->compound_type = COMPOUND_AVERAGE;
    }
}

static int needs_interp_filter(const struct av1_ctx* c) {
    int large = Min(BLKW(c->MiSize), BLKH(c->MiSize)) >= 8;
    if (c->skip_mode || c->motion_mode == LOCALWARP) return 0;
    if (large && c->YMode == GLOBALMV) return c->GmType[c->RefFrame[0]] == TRANSLATION;
    if (large && c->YMode == GLOBAL_GLOBALMV) return c->GmType[c->RefFrame[0]] == TRANSLATION || c->GmType[c->RefFrame[1]] == TRANSLATION;
    return 1;
}

static int ctx_interp_filter(const struct av1_ctx* c, int dir) {
    int ctx = ((dir & 1) * 2 + (c->RefFrame[1] > INTRA_FRAME)) * 4;
    int leftType = 3, aboveType = 3;
    if (c->AvailL) {
        const struct av1_mi* m = miat(c, c->MiRow, c->MiCol - 1);
        if (m->ref[0] == c->RefFrame[0] || m->ref[1] == c->RefFrame[0]) leftType = m->interp[dir];
    }
    if (c->AvailU) {
        const struct av1_mi* m = miat(c, c->MiRow - 1, c->MiCol);
        if (m->ref[0] == c->RefFrame[0] || m->ref[1] == c->RefFrame[0]) aboveType = m->interp[dir];
    }
    if (leftType == aboveType) ctx += leftType;
    else if (leftType == 3) ctx += aboveType;
    else if (aboveType == 3) ctx += leftType;
    else ctx += 3;
    return ctx;
}

static void inter_block_mode_info(struct av1_ctx* c) {
    c->PaletteSizeY = c->PaletteSizeUV = 0;
    read_ref_frames(c);
    int isCompound = c->RefFrame[1] > INTRA_FRAME;
    find_mv_stack(c, isCompound);
    if (c->skip_mode) c->YMode = NEAREST_NEARESTMV;
    else if (seg_feature_active(c, SEG_LVL_SKIP) || seg_feature_active(c, SEG_LVL_GLOBALMV)) c->YMode = GLOBALMV;
    else if (isCompound) {
        int ctx = Compound_Mode_Ctx_Map[c->RefMvContext >> 1][Min(c->NewMvContext, 4)];
        c->YMode = NEAREST_NEARESTMV + SYM(T->compound_mode[ctx]);
    } else {
        if (SYM(T->new_mv[c->NewMvContext]) == 0) c->YMode = NEWMV;
        else if (SYM(T->zero_mv[c->ZeroMvContext]) == 0) c->YMode = GLOBALMV;
        else c->YMode = SYM(T->ref_mv[c->RefMvContext]) == 0 ? NEARESTMV : NEARMV;
    }
    c->RefMvIdx = 0;
    int m = c->YMode;
    if (m == NEWMV || m == NEW_NEWMV) {
        for (int idx = 0; idx < 2; idx++) {
            if (c->NumMvFound > idx + 1) {
                if (SYM(T->drl_mode[c->DrlCtxStack[idx]]) == 0) { c->RefMvIdx = idx; break; }
                c->RefMvIdx = idx + 1;
            }
        }
    } else if (m == NEARMV || m == NEAR_NEARMV || m == NEAR_NEWMV || m == NEW_NEARMV) {
        c->RefMvIdx = 1;
        for (int idx = 1; idx < 3; idx++) {
            if (c->NumMvFound > idx + 1) {
                if (SYM(T->drl_mode[c->DrlCtxStack[idx]]) == 0) { c->RefMvIdx = idx; break; }
                c->RefMvIdx = idx + 1;
            }
        }
    }
    assign_mv(c, isCompound);
    read_interintra_mode(c, isCompound);
    read_motion_mode(c, isCompound);
    read_compound_type(c, isCompound);
    if (c->interpolation_filter == SWITCHABLE) {
        for (int dir = 0; dir < (c->seq.enable_dual_filter ? 2 : 1); dir++) {
            if (needs_interp_filter(c)) c->interp_filter[dir] = SYM(T->interp_filter[ctx_interp_filter(c, dir)]);
            else c->interp_filter[dir] = EIGHTTAP;
        }
        if (!c->seq.enable_dual_filter) c->interp_filter[1] = c->interp_filter[0];
    } else {
        c->interp_filter[0] = c->interp_filter[1] = c->interpolation_filter;
    }
}
