/* SPDX-License-Identifier: MPL-2.0
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
/* Bitleser, OBU-Rahmen, Sequenz- und Frame-Header, Referenzverwaltung (Spezifikation 5.3-5.9, 7.8, 7.9, 7.20, 7.21) */

#define SELECT_SCREEN_CONTENT_TOOLS 2
#define SELECT_INTEGER_MV 2
#define REFMVS_LIMIT ((1 << 12) - 1)

/* ---------------- Bitleser ---------------- */
static uint32_t br_f(struct av1_ctx* c, int n) {
    uint32_t x = 0;
    for (int i = 0; i < n; i++) {
        int pos = c->bd_pos++;
        int bit = 0;
        if ((pos >> 3) < c->bd_n) bit = (c->bd[pos >> 3] >> (7 - (pos & 7))) & 1;
        else if (!c->fehler) A1_ERR(c, AV1_F_SYNTAX, "Header: Daten zu kurz");
        x = (x << 1) | (uint32_t)bit;
    }
    return x;
}
static int br_su(struct av1_ctx* c, int n) {
    int v = (int)br_f(c, n);
    int m = 1 << (n - 1);
    if (v & m) v -= 2 * m;
    return v;
}
static int br_ns(struct av1_ctx* c, int n) {
    int w = FloorLog2((uint32_t)n) + 1;
    int m = (1 << w) - n;
    int v = (int)br_f(c, w - 1);
    if (v < m) return v;
    int extra = (int)br_f(c, 1);
    return (v << 1) - m + extra;
}
static uint32_t br_uvlc(struct av1_ctx* c) {
    int lz = 0;
    while (1) {
        if (c->fehler) return 0;
        if (br_f(c, 1)) break;
        lz++;
    }
    if (lz >= 32) return 0xFFFFFFFFu;
    return br_f(c, lz) + ((uint32_t)1 << lz) - 1;
}
static uint64_t br_leb128(struct av1_ctx* c) {
    uint64_t v = 0;
    for (int i = 0; i < 8; i++) {
        uint32_t b = br_f(c, 8);
        v |= (uint64_t)(b & 0x7f) << (i * 7);
        if (!(b & 0x80)) break;
    }
    return v;
}

static int get_relative_dist(const struct av1_ctx* c, int a, int b) {
    if (!c->seq.enable_order_hint) return 0;
    int diff = a - b;
    int m = 1 << (c->seq.OrderHintBits - 1);
    return (diff & (m - 1)) - (diff & m);
}

/* ---------------- Speicher: Bilder und Referenzen ---------------- */
#define POOL_N 8
static void pic_free(struct av1_ctx* c, struct av1_pic* p) {
    if (p->mem) {
        int done = 0;
        for (int i = 0; i < POOL_N && !done; i++) if (!c->pool_mem[i]) { c->pool_mem[i] = p->mem; c->pool_sz[i] = p->memsz; done = 1; }
        if (!done) A_FREE(p->mem);
    }
    memset(p, 0, sizeof(*p));
}

/* Bild fuer w x h Luma-Pixel; belegt auf 128 aufgerundet (Bloecke duerfen ueber den Rand hinaus vorhersagen) plus Rand */
static int pic_alloc(struct av1_ctx* c, struct av1_pic* p, int w, int h, int sx, int sy, int np) {
    memset(p, 0, sizeof(*p));
    int aw = ((w + 127) & ~127) + 32, ah = ((h + 127) & ~127) + 32;
    size_t tot = 0;
    size_t off[3];
    for (int pl = 0; pl < np; pl++) {
        int pw = pl ? (aw >> sx) : aw, ph = pl ? (ah >> sy) : ah;
        p->stride[pl] = (pw + 15) & ~15;
        p->w[pl] = pl ? ((w + sx) >> sx) : w;
        p->h[pl] = pl ? ((h + sy) >> sy) : h;
        off[pl] = tot;
        tot += (size_t)p->stride[pl] * (size_t)ph;
    }
    size_t bytes = tot * sizeof(pel) + 64;
    int pick = -1;
    for (int i = 0; i < POOL_N; i++) if (c->pool_mem[i] && c->pool_sz[i] >= bytes && c->pool_sz[i] <= bytes + bytes / 4 && (pick < 0 || c->pool_sz[i] < c->pool_sz[pick])) pick = i;
    if (pick >= 0) { p->mem = c->pool_mem[pick]; p->memsz = c->pool_sz[pick]; c->pool_mem[pick] = 0; }
    else {
        p->mem = A_ALLOC(bytes);
        p->memsz = bytes;
        if (!p->mem) return -1;
    }
    p->nplanes = np;
    for (int pl = 0; pl < np; pl++) p->p[pl] = (pel*)p->mem + off[pl];
    return 0;
}

static void ref_free(struct av1_ctx* c, struct av1_ref* r) {
    if (!r) return;
    pic_free(c, &r->pic);
    A_FREE(r->SavedRefFrames);
    A_FREE(r->SavedMvs);
    A_FREE(r->SavedSegmentIds);
    A_FREE(r->cdfs);
    A_FREE(r);
}
static void ref_unref(struct av1_ctx* c, struct av1_ref* r) {
    if (!r) return;
    if (--r->refcnt <= 0) ref_free(c, r);
}
static struct av1_ref* ref_addref(struct av1_ref* r) {
    if (r) r->refcnt++;
    return r;
}

/* ---------------- Sequenz-Header ---------------- */
static void seq_color_config(struct av1_ctx* c, struct av1_seq* s) {
    int high_bitdepth = (int)br_f(c, 1);
    if (s->seq_profile == 2 && high_bitdepth) {
        int twelve = (int)br_f(c, 1);
        s->BitDepth = twelve ? 12 : 10;
    } else {
        s->BitDepth = high_bitdepth ? 10 : 8;
    }
    s->mono_chrome = (s->seq_profile == 1) ? 0 : (int)br_f(c, 1);
    s->NumPlanes = s->mono_chrome ? 1 : 3;
    int cdp = (int)br_f(c, 1);
    if (cdp) {
        s->color_primaries = (int)br_f(c, 8);
        s->transfer_characteristics = (int)br_f(c, 8);
        s->matrix_coefficients = (int)br_f(c, 8);
    } else {
        s->color_primaries = CP_UNSPECIFIED;
        s->transfer_characteristics = TC_UNSPECIFIED;
        s->matrix_coefficients = MC_UNSPECIFIED;
    }
    if (s->mono_chrome) {
        s->color_range = (int)br_f(c, 1);
        s->subsampling_x = s->subsampling_y = 1;
        s->chroma_sample_position = 0;
        s->separate_uv_delta_q = 0;
        return;
    } else if (s->color_primaries == CP_BT_709 && s->transfer_characteristics == TC_SRGB && s->matrix_coefficients == MC_IDENTITY) {
        s->color_range = 1;
        s->subsampling_x = s->subsampling_y = 0;
    } else {
        s->color_range = (int)br_f(c, 1);
        if (s->seq_profile == 0) { s->subsampling_x = s->subsampling_y = 1; }
        else if (s->seq_profile == 1) { s->subsampling_x = s->subsampling_y = 0; }
        else {
            if (s->BitDepth == 12) {
                s->subsampling_x = (int)br_f(c, 1);
                s->subsampling_y = s->subsampling_x ? (int)br_f(c, 1) : 0;
            } else { s->subsampling_x = 1; s->subsampling_y = 0; }
        }
        if (s->subsampling_x && s->subsampling_y) s->chroma_sample_position = (int)br_f(c, 2);
    }
    s->separate_uv_delta_q = (int)br_f(c, 1);
}

static int hdr_sequence(struct av1_ctx* c) {
    struct av1_seq s;
    memset(&s, 0, sizeof(s));
    s.seq_profile = (int)br_f(c, 3);
    s.still_picture = (int)br_f(c, 1);
    s.reduced_still_picture_header = (int)br_f(c, 1);
    int buffer_delay_length_minus_1 = 0;
    if (s.reduced_still_picture_header) {
        s.operating_point_idc[0] = 0;
        br_f(c, 5);
    } else {
        s.timing_info_present_flag = (int)br_f(c, 1);
        if (s.timing_info_present_flag) {
            br_f(c, 32); br_f(c, 32);
            s.equal_picture_interval = (int)br_f(c, 1);
            if (s.equal_picture_interval) br_uvlc(c);
            s.decoder_model_info_present_flag = (int)br_f(c, 1);
            if (s.decoder_model_info_present_flag) {
                buffer_delay_length_minus_1 = (int)br_f(c, 5);
                br_f(c, 32);
                s.buffer_removal_time_length_minus_1 = (int)br_f(c, 5);
                s.frame_presentation_time_length_minus_1 = (int)br_f(c, 5);
            }
        }
        int idd = (int)br_f(c, 1);
        s.operating_points_cnt_minus_1 = (int)br_f(c, 5);
        for (int i = 0; i <= s.operating_points_cnt_minus_1; i++) {
            s.operating_point_idc[i] = (int)br_f(c, 12);
            int lvl = (int)br_f(c, 5);
            if (lvl > 7) br_f(c, 1);
            if (s.decoder_model_info_present_flag) {
                s.decoder_model_present_for_this_op[i] = (int)br_f(c, 1);
                if (s.decoder_model_present_for_this_op[i]) {
                    int n = buffer_delay_length_minus_1 + 1;
                    br_f(c, n); br_f(c, n); br_f(c, 1);
                }
            }
            if (idd) {
                if (br_f(c, 1)) br_f(c, 4);
            }
        }
    }
    s.OperatingPointIdc = s.operating_point_idc[0];
    s.frame_width_bits_minus_1 = (int)br_f(c, 4);
    s.frame_height_bits_minus_1 = (int)br_f(c, 4);
    s.max_frame_width_minus_1 = (int)br_f(c, s.frame_width_bits_minus_1 + 1);
    s.max_frame_height_minus_1 = (int)br_f(c, s.frame_height_bits_minus_1 + 1);
    if (!s.reduced_still_picture_header) s.frame_id_numbers_present_flag = (int)br_f(c, 1);
    if (s.frame_id_numbers_present_flag) {
        s.delta_frame_id_length_minus_2 = (int)br_f(c, 4);
        s.additional_frame_id_length_minus_1 = (int)br_f(c, 3);
    }
    s.use_128x128_superblock = (int)br_f(c, 1);
    s.enable_filter_intra = (int)br_f(c, 1);
    s.enable_intra_edge_filter = (int)br_f(c, 1);
    if (s.reduced_still_picture_header) {
        s.seq_force_screen_content_tools = SELECT_SCREEN_CONTENT_TOOLS;
        s.seq_force_integer_mv = SELECT_INTEGER_MV;
        s.OrderHintBits = 0;
    } else {
        s.enable_interintra_compound = (int)br_f(c, 1);
        s.enable_masked_compound = (int)br_f(c, 1);
        s.enable_warped_motion = (int)br_f(c, 1);
        s.enable_dual_filter = (int)br_f(c, 1);
        s.enable_order_hint = (int)br_f(c, 1);
        if (s.enable_order_hint) {
            s.enable_jnt_comp = (int)br_f(c, 1);
            s.enable_ref_frame_mvs = (int)br_f(c, 1);
        }
        int choose = (int)br_f(c, 1);
        s.seq_force_screen_content_tools = choose ? SELECT_SCREEN_CONTENT_TOOLS : (int)br_f(c, 1);
        if (s.seq_force_screen_content_tools > 0) {
            int ci = (int)br_f(c, 1);
            s.seq_force_integer_mv = ci ? SELECT_INTEGER_MV : (int)br_f(c, 1);
        } else {
            s.seq_force_integer_mv = SELECT_INTEGER_MV;
        }
        s.OrderHintBits = s.enable_order_hint ? (int)br_f(c, 3) + 1 : 0;
    }
    s.enable_superres = (int)br_f(c, 1);
    s.enable_cdef = (int)br_f(c, 1);
    s.enable_restoration = (int)br_f(c, 1);
    seq_color_config(c, &s);
    s.film_grain_params_present = (int)br_f(c, 1);
    if (c->fehler) return -1;
    s.valid = 1;
    c->seq = s;
    c->have_seq = 1;
    return 0;
}

/* ---------------- Frame-Header ---------------- */
static int tile_log2(int blk, int target) {
    int k = 0;
    while ((blk << k) < target) k++;
    return k;
}

static void hdr_superres(struct av1_ctx* c) {
    c->use_superres = c->seq.enable_superres ? (int)br_f(c, 1) : 0;
    if (c->use_superres) c->SuperresDenom = (int)br_f(c, SUPERRES_DENOM_BITS) + SUPERRES_DENOM_MIN;
    else c->SuperresDenom = SUPERRES_NUM;
    c->UpscaledWidth = c->FrameWidth;
    c->FrameWidth = (c->UpscaledWidth * SUPERRES_NUM + (c->SuperresDenom / 2)) / c->SuperresDenom;
}
static void hdr_compute_size(struct av1_ctx* c) {
    c->MiCols = 2 * ((c->FrameWidth + 7) >> 3);
    c->MiRows = 2 * ((c->FrameHeight + 7) >> 3);
}
static void hdr_render_size(struct av1_ctx* c) {
    if (br_f(c, 1)) {
        c->RenderWidth = (int)br_f(c, 16) + 1;
        c->RenderHeight = (int)br_f(c, 16) + 1;
    } else {
        c->RenderWidth = c->UpscaledWidth;
        c->RenderHeight = c->FrameHeight;
    }
}
static void hdr_frame_size(struct av1_ctx* c) {
    if (c->frame_size_override_flag) {
        c->FrameWidth = (int)br_f(c, c->seq.frame_width_bits_minus_1 + 1) + 1;
        c->FrameHeight = (int)br_f(c, c->seq.frame_height_bits_minus_1 + 1) + 1;
    } else {
        c->FrameWidth = c->seq.max_frame_width_minus_1 + 1;
        c->FrameHeight = c->seq.max_frame_height_minus_1 + 1;
    }
    hdr_superres(c);
    hdr_compute_size(c);
}

static void set_frame_refs(struct av1_ctx* c, int last_frame_idx, int gold_frame_idx) {
    int used[NUM_REF_FRAMES], shifted[NUM_REF_FRAMES];
    for (int i = 0; i < REFS_PER_FRAME; i++) c->ref_frame_idx[i] = -1;
    c->ref_frame_idx[0] = last_frame_idx;
    c->ref_frame_idx[GOLDEN_FRAME - LAST_FRAME] = gold_frame_idx;
    memset(used, 0, sizeof(used));
    used[last_frame_idx] = 1;
    used[gold_frame_idx] = 1;
    int cur = 1 << (c->seq.OrderHintBits - 1);
    for (int i = 0; i < NUM_REF_FRAMES; i++) shifted[i] = cur + get_relative_dist(c, c->RefOrderHint[i], c->OrderHint);
    /* ALTREF: spaetestes rueckwaertiges */
    int ref = -1, best = 0;
    for (int i = 0; i < NUM_REF_FRAMES; i++) {
        int h = shifted[i];
        if (!used[i] && h >= cur && (ref < 0 || h >= best)) { ref = i; best = h; }
    }
    if (ref >= 0) { c->ref_frame_idx[ALTREF_FRAME - LAST_FRAME] = ref; used[ref] = 1; }
    /* BWDREF, ALTREF2: fruehestes rueckwaertiges */
    for (int k = 0; k < 2; k++) {
        ref = -1;
        for (int i = 0; i < NUM_REF_FRAMES; i++) {
            int h = shifted[i];
            if (!used[i] && h >= cur && (ref < 0 || h < best)) { ref = i; best = h; }
        }
        if (ref >= 0) { c->ref_frame_idx[(k == 0 ? BWDREF_FRAME : ALTREF2_FRAME) - LAST_FRAME] = ref; used[ref] = 1; }
    }
    for (int i = 0; i < REFS_PER_FRAME - 2; i++) {
        int rf = Ref_Frame_List[i];
        if (c->ref_frame_idx[rf - LAST_FRAME] < 0) {
            ref = -1;
            for (int j = 0; j < NUM_REF_FRAMES; j++) {
                int h = shifted[j];
                if (!used[j] && h < cur && (ref < 0 || h >= best)) { ref = j; best = h; }
            }
            if (ref >= 0) { c->ref_frame_idx[rf - LAST_FRAME] = ref; used[ref] = 1; }
        }
    }
    ref = -1;
    for (int i = 0; i < NUM_REF_FRAMES; i++) {
        int h = shifted[i];
        if (ref < 0 || h < best) { ref = i; best = h; }
    }
    for (int i = 0; i < REFS_PER_FRAME; i++) if (c->ref_frame_idx[i] < 0) c->ref_frame_idx[i] = ref;
}

static int get_qindex(const struct av1_ctx* c, int ignoreDeltaQ, int segmentId) {
    if (c->segmentation_enabled && c->FeatureEnabled[segmentId][SEG_LVL_ALT_Q]) {
        int data = c->FeatureData[segmentId][SEG_LVL_ALT_Q];
        int q = c->base_q_idx + data;
        if (!ignoreDeltaQ && c->delta_q_present) q = c->CurrentQIndex + data;
        return Clip3(0, 255, q);
    }
    if (!ignoreDeltaQ && c->delta_q_present) return c->CurrentQIndex;
    return c->base_q_idx;
}

static int read_delta_q(struct av1_ctx* c) {
    return br_f(c, 1) ? br_su(c, 7) : 0;
}

static int inv_recenter(int r, int v) {
    if (v > 2 * r) return v;
    if (v & 1) return r - ((v + 1) >> 1);
    return r + (v >> 1);
}
static int dec_subexp(struct av1_ctx* c, int numSyms) {
    int i = 0, mk = 0, k = 3;
    while (1) {
        if (c->fehler) return 0;
        int b2 = i ? k + i - 1 : k;
        int a = 1 << b2;
        if (numSyms <= mk + 3 * a) return br_ns(c, numSyms - mk) + mk;
        if (br_f(c, 1)) { i++; mk += a; }
        else return (int)br_f(c, b2) + mk;
    }
}
static int dec_unsigned_subexp_with_ref(struct av1_ctx* c, int mx, int r) {
    int v = dec_subexp(c, mx);
    if ((r << 1) <= mx) return inv_recenter(r, v);
    return mx - 1 - inv_recenter(mx - 1 - r, v);
}
static int dec_signed_subexp_with_ref(struct av1_ctx* c, int low, int high, int r) {
    return dec_unsigned_subexp_with_ref(c, high - low, r - low) + low;
}
static void read_global_param(struct av1_ctx* c, int type, int ref, int idx) {
    int absBits = 12, precBits = 15;
    if (idx < 2) {
        if (type == TRANSLATION) {
            absBits = 9 - !c->allow_high_precision_mv;
            precBits = 3 - !c->allow_high_precision_mv;
        } else { absBits = 12; precBits = 6; }
    }
    int precDiff = WARPEDMODEL_PREC_BITS - precBits;
    int round = (idx % 3) == 2 ? (1 << WARPEDMODEL_PREC_BITS) : 0;
    int sub = (idx % 3) == 2 ? (1 << precBits) : 0;
    int mx = 1 << absBits;
    int r = (c->PrevGmParams[ref][idx] >> precDiff) - sub;
    c->gm_params[ref][idx] = dec_signed_subexp_with_ref(c, -mx, mx + 1, r) * (1 << precDiff) + round;
}

static void hdr_global_motion(struct av1_ctx* c) {
    for (int ref = LAST_FRAME; ref <= ALTREF_FRAME; ref++) {
        c->GmType[ref] = IDENTITY;
        for (int i = 0; i < 6; i++) c->gm_params[ref][i] = (i % 3 == 2) ? 1 << WARPEDMODEL_PREC_BITS : 0;
    }
    if (c->FrameIsIntra) return;
    for (int ref = LAST_FRAME; ref <= ALTREF_FRAME; ref++) {
        int type;
        if (br_f(c, 1)) {
            if (br_f(c, 1)) type = ROTZOOM;
            else type = br_f(c, 1) ? TRANSLATION : AFFINE;
        } else type = IDENTITY;
        c->GmType[ref] = type;
        if (type >= ROTZOOM) {
            read_global_param(c, type, ref, 2);
            read_global_param(c, type, ref, 3);
            if (type == AFFINE) {
                read_global_param(c, type, ref, 4);
                read_global_param(c, type, ref, 5);
            } else {
                c->gm_params[ref][4] = -c->gm_params[ref][3];
                c->gm_params[ref][5] = c->gm_params[ref][2];
            }
        }
        if (type >= TRANSLATION) {
            read_global_param(c, type, ref, 0);
            read_global_param(c, type, ref, 1);
        }
    }
}

static void hdr_film_grain(struct av1_ctx* c) {
    struct av1_fg* g = &c->fg;
    if (!c->seq.film_grain_params_present || (!c->show_frame && !c->showable_frame)) { memset(g, 0, sizeof(*g)); return; }
    g->apply_grain = (int)br_f(c, 1);
    if (!g->apply_grain) { memset(g, 0, sizeof(*g)); return; }
    g->grain_seed = (int)br_f(c, 16);
    g->update_grain = (c->frame_type == INTER_FRAME) ? (int)br_f(c, 1) : 1;
    if (!g->update_grain) {
        int idx = (int)br_f(c, 3);
        int seed = g->grain_seed;
        if (!c->ref[idx]) { A1_ERR(c, AV1_F_SYNTAX, "Filmkorn: Referenz fehlt"); return; }
        *g = c->ref[idx]->fg;
        g->grain_seed = seed;
        return;
    }
    g->num_y_points = (int)br_f(c, 4);
    if (g->num_y_points > 14) { A1_ERR(c, AV1_F_SYNTAX, "Filmkorn: zu viele Punkte"); return; }
    for (int i = 0; i < g->num_y_points; i++) { g->point_y_value[i] = (uint8_t)br_f(c, 8); g->point_y_scaling[i] = (uint8_t)br_f(c, 8); }
    g->chroma_scaling_from_luma = c->seq.mono_chrome ? 0 : (int)br_f(c, 1);
    if (c->seq.mono_chrome || g->chroma_scaling_from_luma || (c->seq.subsampling_x == 1 && c->seq.subsampling_y == 1 && g->num_y_points == 0)) {
        g->num_cb_points = g->num_cr_points = 0;
    } else {
        g->num_cb_points = (int)br_f(c, 4);
        if (g->num_cb_points > 10) { A1_ERR(c, AV1_F_SYNTAX, "Filmkorn: zu viele Punkte"); return; }
        for (int i = 0; i < g->num_cb_points; i++) { g->point_cb_value[i] = (uint8_t)br_f(c, 8); g->point_cb_scaling[i] = (uint8_t)br_f(c, 8); }
        g->num_cr_points = (int)br_f(c, 4);
        if (g->num_cr_points > 10) { A1_ERR(c, AV1_F_SYNTAX, "Filmkorn: zu viele Punkte"); return; }
        for (int i = 0; i < g->num_cr_points; i++) { g->point_cr_value[i] = (uint8_t)br_f(c, 8); g->point_cr_scaling[i] = (uint8_t)br_f(c, 8); }
    }
    g->grain_scaling_minus_8 = (int)br_f(c, 2);
    g->ar_coeff_lag = (int)br_f(c, 2);
    int numPosLuma = 2 * g->ar_coeff_lag * (g->ar_coeff_lag + 1);
    int numPosChroma;
    if (g->num_y_points) {
        numPosChroma = numPosLuma + 1;
        for (int i = 0; i < numPosLuma; i++) g->ar_coeffs_y_plus_128[i] = (int)br_f(c, 8);
    } else numPosChroma = numPosLuma;
    if (g->chroma_scaling_from_luma || g->num_cb_points) for (int i = 0; i < numPosChroma; i++) g->ar_coeffs_cb_plus_128[i] = (int)br_f(c, 8);
    if (g->chroma_scaling_from_luma || g->num_cr_points) for (int i = 0; i < numPosChroma; i++) g->ar_coeffs_cr_plus_128[i] = (int)br_f(c, 8);
    g->ar_coeff_shift_minus_6 = (int)br_f(c, 2);
    g->grain_scale_shift = (int)br_f(c, 2);
    if (g->num_cb_points) { g->cb_mult = (int)br_f(c, 8); g->cb_luma_mult = (int)br_f(c, 8); g->cb_offset = (int)br_f(c, 9); }
    if (g->num_cr_points) { g->cr_mult = (int)br_f(c, 8); g->cr_luma_mult = (int)br_f(c, 8); g->cr_offset = (int)br_f(c, 9); }
    g->overlap_flag = (int)br_f(c, 1);
    g->clip_to_restricted_range = (int)br_f(c, 1);
}

static void setup_past_independence(struct av1_ctx* c) {
    memset(c->FeatureData, 0, sizeof(c->FeatureData));
    memset(c->FeatureEnabled, 0, sizeof(c->FeatureEnabled));
    for (int r = LAST_FRAME; r <= ALTREF_FRAME; r++)
        for (int i = 0; i < 6; i++) c->PrevGmParams[r][i] = (i % 3 == 2) ? 1 << WARPEDMODEL_PREC_BITS : 0;
    c->loop_filter_delta_enabled = 1;
    c->loop_filter_ref_deltas[INTRA_FRAME] = 1;
    c->loop_filter_ref_deltas[LAST_FRAME] = 0;
    c->loop_filter_ref_deltas[LAST2_FRAME] = 0;
    c->loop_filter_ref_deltas[LAST3_FRAME] = 0;
    c->loop_filter_ref_deltas[BWDREF_FRAME] = 0;
    c->loop_filter_ref_deltas[GOLDEN_FRAME] = -1;
    c->loop_filter_ref_deltas[ALTREF_FRAME] = -1;
    c->loop_filter_ref_deltas[ALTREF2_FRAME] = -1;
    c->loop_filter_mode_deltas[0] = c->loop_filter_mode_deltas[1] = 0;
}

static int hdr_uncompressed(struct av1_ctx* c) {
    const struct av1_seq* S = &c->seq;
    int idLen = 0;
    if (S->frame_id_numbers_present_flag) idLen = S->additional_frame_id_length_minus_1 + S->delta_frame_id_length_minus_2 + 3;
    int allFrames = (1 << NUM_REF_FRAMES) - 1;
    c->show_existing_frame = 0;
    if (S->reduced_still_picture_header) {
        c->frame_type = KEY_FRAME;
        c->FrameIsIntra = 1;
        c->show_frame = 1;
        c->showable_frame = 0;
        c->error_resilient_mode = 1;
    } else {
        c->show_existing_frame = (int)br_f(c, 1);
        if (c->show_existing_frame) {
            c->frame_to_show_map_idx = (int)br_f(c, 3);
            if (S->decoder_model_info_present_flag && !S->equal_picture_interval) br_f(c, S->frame_presentation_time_length_minus_1 + 1);
            c->refresh_frame_flags = 0;
            if (S->frame_id_numbers_present_flag) br_f(c, idLen);
            struct av1_ref* r = c->ref[c->frame_to_show_map_idx];
            if (!r) { A1_ERR(c, AV1_F_SYNTAX, "show_existing_frame: leerer Referenzplatz"); return -1; }
            c->frame_type = r->FrameType;
            if (c->frame_type == KEY_FRAME) c->refresh_frame_flags = allFrames;
            if (S->film_grain_params_present) c->fg = r->fg;
            return c->fehler ? -1 : 0;
        }
        c->frame_type = (int)br_f(c, 2);
        c->FrameIsIntra = (c->frame_type == INTRA_ONLY_FRAME || c->frame_type == KEY_FRAME);
        c->show_frame = (int)br_f(c, 1);
        if (c->show_frame && S->decoder_model_info_present_flag && !S->equal_picture_interval) br_f(c, S->frame_presentation_time_length_minus_1 + 1);
        if (c->show_frame) c->showable_frame = c->frame_type != KEY_FRAME;
        else c->showable_frame = (int)br_f(c, 1);
        if (c->frame_type == SWITCH_FRAME || (c->frame_type == KEY_FRAME && c->show_frame)) c->error_resilient_mode = 1;
        else c->error_resilient_mode = (int)br_f(c, 1);
    }
    if (c->frame_type == KEY_FRAME && c->show_frame) {
        for (int i = 0; i < NUM_REF_FRAMES; i++) { c->RefValid[i] = 0; c->RefOrderHint[i] = 0; }
        for (int i = 0; i < REFS_PER_FRAME; i++) c->OrderHints[LAST_FRAME + i] = 0;
    }
    c->disable_cdf_update = (int)br_f(c, 1);
    if (S->seq_force_screen_content_tools == SELECT_SCREEN_CONTENT_TOOLS) c->allow_screen_content_tools = (int)br_f(c, 1);
    else c->allow_screen_content_tools = S->seq_force_screen_content_tools;
    if (c->allow_screen_content_tools) {
        if (S->seq_force_integer_mv == SELECT_INTEGER_MV) c->force_integer_mv = (int)br_f(c, 1);
        else c->force_integer_mv = S->seq_force_integer_mv;
    } else c->force_integer_mv = 0;
    if (c->FrameIsIntra) c->force_integer_mv = 1;
    if (S->frame_id_numbers_present_flag) {
        c->PrevFrameID = c->current_frame_id;
        c->current_frame_id = (int)br_f(c, idLen);
        int diffLen = S->delta_frame_id_length_minus_2 + 2;
        for (int i = 0; i < NUM_REF_FRAMES; i++) {
            int rid = c->ref[i] ? c->ref[i]->FrameId : 0;
            if (c->current_frame_id > (1 << diffLen)) {
                if (rid > c->current_frame_id || rid < (c->current_frame_id - (1 << diffLen))) c->RefValid[i] = 0;
            } else {
                if (rid > c->current_frame_id && rid < ((1 << idLen) + c->current_frame_id - (1 << diffLen))) c->RefValid[i] = 0;
            }
        }
    } else c->current_frame_id = 0;
    if (c->frame_type == SWITCH_FRAME) c->frame_size_override_flag = 1;
    else if (S->reduced_still_picture_header) c->frame_size_override_flag = 0;
    else c->frame_size_override_flag = (int)br_f(c, 1);
    c->order_hint = (int)br_f(c, S->OrderHintBits);
    c->OrderHint = c->order_hint;
    if (c->FrameIsIntra || c->error_resilient_mode) c->primary_ref_frame = PRIMARY_REF_NONE;
    else c->primary_ref_frame = (int)br_f(c, 3);
    if (S->decoder_model_info_present_flag) {
        if (br_f(c, 1)) {
            for (int op = 0; op <= S->operating_points_cnt_minus_1; op++) {
                if (S->decoder_model_present_for_this_op[op]) {
                    int idc = S->operating_point_idc[op];
                    int inT = (idc >> c->obu_temporal_id) & 1, inS = (idc >> (c->obu_spatial_id + 8)) & 1;
                    if (idc == 0 || (inT && inS)) br_f(c, S->buffer_removal_time_length_minus_1 + 1);
                }
            }
        }
    }
    c->allow_high_precision_mv = 0;
    c->use_ref_frame_mvs = 0;
    c->allow_intrabc = 0;
    if (c->frame_type == SWITCH_FRAME || (c->frame_type == KEY_FRAME && c->show_frame)) c->refresh_frame_flags = allFrames;
    else c->refresh_frame_flags = (int)br_f(c, 8);
    if (!c->FrameIsIntra || c->refresh_frame_flags != allFrames) {
        if (c->error_resilient_mode && S->enable_order_hint) {
            for (int i = 0; i < NUM_REF_FRAMES; i++) {
                int roh = (int)br_f(c, S->OrderHintBits);
                if (roh != c->RefOrderHint[i] || !c->ref[i]) {
                    c->RefValid[i] = 0;
                    c->RefOrderHint[i] = roh;
                }
            }
        }
    }
    if (c->FrameIsIntra) {
        hdr_frame_size(c);
        hdr_render_size(c);
        if (c->allow_screen_content_tools && c->UpscaledWidth == c->FrameWidth) c->allow_intrabc = (int)br_f(c, 1);
    } else {
        int short_sig = 0;
        if (S->enable_order_hint) {
            short_sig = (int)br_f(c, 1);
            if (short_sig) {
                int last = (int)br_f(c, 3), gold = (int)br_f(c, 3);
                set_frame_refs(c, last, gold);
            }
        }
        for (int i = 0; i < REFS_PER_FRAME; i++) {
            if (!short_sig) c->ref_frame_idx[i] = (int)br_f(c, 3);
            if (S->frame_id_numbers_present_flag) br_f(c, S->delta_frame_id_length_minus_2 + 2);
        }
        for (int i = 0; i < REFS_PER_FRAME; i++) {
            struct av1_ref* r = c->ref[c->ref_frame_idx[i]];
            if (!r || !c->RefValid[c->ref_frame_idx[i]]) { A1_ERR(c, AV1_F_SYNTAX, "Referenzbild fehlt"); return -1; }
            if (r->SubX != S->subsampling_x || r->SubY != S->subsampling_y || r->BitDepth != S->BitDepth) { A1_ERR(c, AV1_F_SYNTAX, "Referenzbild passt nicht zur Sequenz"); return -1; }
        }
        if (c->frame_size_override_flag && !c->error_resilient_mode) {
            int found = 0;
            for (int i = 0; i < REFS_PER_FRAME; i++) {
                found = (int)br_f(c, 1);
                if (found) {
                    struct av1_ref* r = c->ref[c->ref_frame_idx[i]];
                    c->UpscaledWidth = r->UpscaledWidth;
                    c->FrameWidth = c->UpscaledWidth;
                    c->FrameHeight = r->FrameHeight;
                    c->RenderWidth = r->RenderWidth;
                    c->RenderHeight = r->RenderHeight;
                    break;
                }
            }
            if (!found) { hdr_frame_size(c); hdr_render_size(c); }
            else { hdr_superres(c); hdr_compute_size(c); }
        } else {
            hdr_frame_size(c);
            hdr_render_size(c);
        }
        c->allow_high_precision_mv = c->force_integer_mv ? 0 : (int)br_f(c, 1);
        if (br_f(c, 1)) c->interpolation_filter = SWITCHABLE;
        else c->interpolation_filter = (int)br_f(c, 2);
        c->is_motion_mode_switchable = (int)br_f(c, 1);
        if (c->error_resilient_mode || !S->enable_ref_frame_mvs) c->use_ref_frame_mvs = 0;
        else c->use_ref_frame_mvs = (int)br_f(c, 1);
        for (int i = 0; i < REFS_PER_FRAME; i++) {
            int rf = LAST_FRAME + i;
            int hint = c->RefOrderHint[c->ref_frame_idx[i]];
            c->OrderHints[rf] = hint;
            c->RefFrameSignBias[rf] = S->enable_order_hint ? get_relative_dist(c, hint, c->OrderHint) > 0 : 0;
        }
    }
    if (c->fehler) return -1;
    if (S->reduced_still_picture_header || c->disable_cdf_update) c->disable_frame_end_update_cdf = 1;
    else c->disable_frame_end_update_cdf = (int)br_f(c, 1);

    if (c->primary_ref_frame == PRIMARY_REF_NONE) {
        setup_past_independence(c);
    } else {
        struct av1_ref* pr = c->ref[c->ref_frame_idx[c->primary_ref_frame]];
        memcpy(c->PrevGmParams, pr->SavedGmParams, sizeof(c->PrevGmParams));
        memcpy(c->loop_filter_ref_deltas, pr->lf_ref_deltas, 8);
        memcpy(c->loop_filter_mode_deltas, pr->lf_mode_deltas, 2);
        memcpy(c->FeatureEnabled, pr->FeatureEnabled, sizeof(c->FeatureEnabled));
        memcpy(c->FeatureData, pr->FeatureData, sizeof(c->FeatureData));
    }

    /* tile_info */
    {
        int sb128 = S->use_128x128_superblock;
        int sbCols = sb128 ? ((c->MiCols + 31) >> 5) : ((c->MiCols + 15) >> 4);
        int sbRows = sb128 ? ((c->MiRows + 31) >> 5) : ((c->MiRows + 15) >> 4);
        int sbShift = sb128 ? 5 : 4, sbSize = sbShift + 2;
        int maxTileWidthSb = MAX_TILE_WIDTH >> sbSize;
        int maxTileAreaSb = MAX_TILE_AREA >> (2 * sbSize);
        int minLog2TileCols = tile_log2(maxTileWidthSb, sbCols);
        int maxLog2TileCols = tile_log2(1, Min(sbCols, MAX_TILE_COLS));
        int maxLog2TileRows = tile_log2(1, Min(sbRows, MAX_TILE_ROWS));
        int minLog2Tiles = Max(minLog2TileCols, tile_log2(maxTileAreaSb, sbRows * sbCols));
        if (br_f(c, 1)) {
            c->TileColsLog2 = minLog2TileCols;
            while (c->TileColsLog2 < maxLog2TileCols) { if (br_f(c, 1)) c->TileColsLog2++; else break; }
            int tileWidthSb = (sbCols + (1 << c->TileColsLog2) - 1) >> c->TileColsLog2;
            int i = 0;
            for (int s = 0; s < sbCols; s += tileWidthSb) c->MiColStarts[i++] = s << sbShift;
            c->MiColStarts[i] = c->MiCols;
            c->TileCols = i;
            int minLog2TileRows = Max(minLog2Tiles - c->TileColsLog2, 0);
            c->TileRowsLog2 = minLog2TileRows;
            while (c->TileRowsLog2 < maxLog2TileRows) { if (br_f(c, 1)) c->TileRowsLog2++; else break; }
            int tileHeightSb = (sbRows + (1 << c->TileRowsLog2) - 1) >> c->TileRowsLog2;
            i = 0;
            for (int s = 0; s < sbRows; s += tileHeightSb) c->MiRowStarts[i++] = s << sbShift;
            c->MiRowStarts[i] = c->MiRows;
            c->TileRows = i;
        } else {
            int widest = 0, startSb = 0, i;
            for (i = 0; startSb < sbCols; i++) {
                if (i >= MAX_TILE_COLS) { A1_ERR(c, AV1_F_SYNTAX, "zu viele Kacheln"); return -1; }
                c->MiColStarts[i] = startSb << sbShift;
                int maxWidth = Min(sbCols - startSb, maxTileWidthSb);
                int sz = br_ns(c, maxWidth) + 1;
                widest = Max(sz, widest);
                startSb += sz;
            }
            c->MiColStarts[i] = c->MiCols;
            c->TileCols = i;
            c->TileColsLog2 = tile_log2(1, c->TileCols);
            if (minLog2Tiles > 0) maxTileAreaSb = (sbRows * sbCols) >> (minLog2Tiles + 1);
            else maxTileAreaSb = sbRows * sbCols;
            int maxTileHeightSb = Max(maxTileAreaSb / widest, 1);
            startSb = 0;
            for (i = 0; startSb < sbRows; i++) {
                if (i >= MAX_TILE_ROWS) { A1_ERR(c, AV1_F_SYNTAX, "zu viele Kacheln"); return -1; }
                c->MiRowStarts[i] = startSb << sbShift;
                int maxHeight = Min(sbRows - startSb, maxTileHeightSb);
                int sz = br_ns(c, maxHeight) + 1;
                startSb += sz;
            }
            c->MiRowStarts[i] = c->MiRows;
            c->TileRows = i;
            c->TileRowsLog2 = tile_log2(1, c->TileRows);
        }
        if (c->TileColsLog2 > 0 || c->TileRowsLog2 > 0) {
            c->context_update_tile_id = (int)br_f(c, c->TileRowsLog2 + c->TileColsLog2);
            c->TileSizeBytes = (int)br_f(c, 2) + 1;
            if (c->context_update_tile_id >= c->TileCols * c->TileRows) { A1_ERR(c, AV1_F_SYNTAX, "context_update_tile_id"); return -1; }
        } else c->context_update_tile_id = 0;
    }

    /* quantization_params */
    c->base_q_idx = (int)br_f(c, 8);
    c->DeltaQYDc = read_delta_q(c);
    if (S->NumPlanes > 1) {
        int diff_uv = S->separate_uv_delta_q ? (int)br_f(c, 1) : 0;
        c->DeltaQUDc = read_delta_q(c);
        c->DeltaQUAc = read_delta_q(c);
        if (diff_uv) { c->DeltaQVDc = read_delta_q(c); c->DeltaQVAc = read_delta_q(c); }
        else { c->DeltaQVDc = c->DeltaQUDc; c->DeltaQVAc = c->DeltaQUAc; }
    } else c->DeltaQUDc = c->DeltaQUAc = c->DeltaQVDc = c->DeltaQVAc = 0;
    c->using_qmatrix = (int)br_f(c, 1);
    if (c->using_qmatrix) {
        c->qm_y = (int)br_f(c, 4);
        c->qm_u = (int)br_f(c, 4);
        c->qm_v = S->separate_uv_delta_q ? (int)br_f(c, 4) : c->qm_u;
    }

    /* segmentation_params */
    c->segmentation_enabled = (int)br_f(c, 1);
    c->segmentation_update_map = c->segmentation_temporal_update = c->segmentation_update_data = 0;
    if (c->segmentation_enabled) {
        if (c->primary_ref_frame == PRIMARY_REF_NONE) {
            c->segmentation_update_map = 1; c->segmentation_temporal_update = 0; c->segmentation_update_data = 1;
        } else {
            c->segmentation_update_map = (int)br_f(c, 1);
            if (c->segmentation_update_map) c->segmentation_temporal_update = (int)br_f(c, 1);
            c->segmentation_update_data = (int)br_f(c, 1);
        }
        if (c->segmentation_update_data) {
            for (int i = 0; i < MAX_SEGMENTS; i++) for (int j = 0; j < SEG_LVL_MAX; j++) {
                int en = (int)br_f(c, 1);
                c->FeatureEnabled[i][j] = (uint8_t)en;
                int cv = 0;
                if (en) {
                    int bits = Segmentation_Feature_Bits[j], lim = Segmentation_Feature_Max[j];
                    if (Segmentation_Feature_Signed[j]) cv = Clip3(-lim, lim, br_su(c, 1 + bits));
                    else cv = Clip3(0, lim, (int)br_f(c, bits));
                }
                c->FeatureData[i][j] = (int16_t)cv;
            }
        }
    } else {
        memset(c->FeatureEnabled, 0, sizeof(c->FeatureEnabled));
        memset(c->FeatureData, 0, sizeof(c->FeatureData));
    }
    c->SegIdPreSkip = 0; c->LastActiveSegId = 0;
    for (int i = 0; i < MAX_SEGMENTS; i++) for (int j = 0; j < SEG_LVL_MAX; j++) if (c->FeatureEnabled[i][j]) {
        c->LastActiveSegId = i;
        if (j >= SEG_LVL_REF_FRAME) c->SegIdPreSkip = 1;
    }

    /* delta_q / delta_lf */
    c->delta_q_res = 0; c->delta_q_present = 0;
    if (c->base_q_idx > 0) c->delta_q_present = (int)br_f(c, 1);
    if (c->delta_q_present) c->delta_q_res = (int)br_f(c, 2);
    c->delta_lf_present = c->delta_lf_res = c->delta_lf_multi = 0;
    if (c->delta_q_present) {
        if (!c->allow_intrabc) c->delta_lf_present = (int)br_f(c, 1);
        if (c->delta_lf_present) { c->delta_lf_res = (int)br_f(c, 2); c->delta_lf_multi = (int)br_f(c, 1); }
    }
    if (c->fehler) return -1;

    c->CodedLossless = 1;
    for (int sid = 0; sid < MAX_SEGMENTS; sid++) {
        int q = get_qindex(c, 1, sid);
        c->LosslessArray[sid] = q == 0 && c->DeltaQYDc == 0 && c->DeltaQUAc == 0 && c->DeltaQUDc == 0 && c->DeltaQVAc == 0 && c->DeltaQVDc == 0;
        if (!c->LosslessArray[sid]) c->CodedLossless = 0;
        if (c->using_qmatrix) {
            if (c->LosslessArray[sid]) { c->SegQMLevel[0][sid] = c->SegQMLevel[1][sid] = c->SegQMLevel[2][sid] = 15; }
            else { c->SegQMLevel[0][sid] = c->qm_y; c->SegQMLevel[1][sid] = c->qm_u; c->SegQMLevel[2][sid] = c->qm_v; }
        }
    }
    c->AllLossless = c->CodedLossless && (c->FrameWidth == c->UpscaledWidth);

    /* loop_filter_params */
    if (c->CodedLossless || c->allow_intrabc) {
        c->loop_filter_level[0] = c->loop_filter_level[1] = 0;
        c->loop_filter_level[2] = c->loop_filter_level[3] = 0;
        c->loop_filter_ref_deltas[INTRA_FRAME] = 1;
        c->loop_filter_ref_deltas[LAST_FRAME] = 0;
        c->loop_filter_ref_deltas[LAST2_FRAME] = 0;
        c->loop_filter_ref_deltas[LAST3_FRAME] = 0;
        c->loop_filter_ref_deltas[BWDREF_FRAME] = 0;
        c->loop_filter_ref_deltas[GOLDEN_FRAME] = -1;
        c->loop_filter_ref_deltas[ALTREF_FRAME] = -1;
        c->loop_filter_ref_deltas[ALTREF2_FRAME] = -1;
        c->loop_filter_mode_deltas[0] = c->loop_filter_mode_deltas[1] = 0;
    } else {
        c->loop_filter_level[0] = (int)br_f(c, 6);
        c->loop_filter_level[1] = (int)br_f(c, 6);
        c->loop_filter_level[2] = c->loop_filter_level[3] = 0;
        if (S->NumPlanes > 1 && (c->loop_filter_level[0] || c->loop_filter_level[1])) {
            c->loop_filter_level[2] = (int)br_f(c, 6);
            c->loop_filter_level[3] = (int)br_f(c, 6);
        }
        c->loop_filter_sharpness = (int)br_f(c, 3);
        c->loop_filter_delta_enabled = (int)br_f(c, 1);
        if (c->loop_filter_delta_enabled) {
            if (br_f(c, 1)) {
                for (int i = 0; i < TOTAL_REFS_PER_FRAME; i++) if (br_f(c, 1)) c->loop_filter_ref_deltas[i] = (int8_t)br_su(c, 7);
                for (int i = 0; i < 2; i++) if (br_f(c, 1)) c->loop_filter_mode_deltas[i] = (int8_t)br_su(c, 7);
            }
        }
    }

    /* cdef_params */
    if (c->CodedLossless || c->allow_intrabc || !S->enable_cdef) {
        c->cdef_bits = 0;
        c->cdef_y_pri_strength[0] = c->cdef_y_sec_strength[0] = c->cdef_uv_pri_strength[0] = c->cdef_uv_sec_strength[0] = 0;
        c->cdef_damping = 3;
        c->cdef_on = 0;
    } else {
        c->cdef_on = 1;
        c->cdef_damping = (int)br_f(c, 2) + 3;
        c->cdef_bits = (int)br_f(c, 2);
        for (int i = 0; i < (1 << c->cdef_bits); i++) {
            c->cdef_y_pri_strength[i] = (int)br_f(c, 4);
            c->cdef_y_sec_strength[i] = (int)br_f(c, 2);
            if (c->cdef_y_sec_strength[i] == 3) c->cdef_y_sec_strength[i]++;
            if (S->NumPlanes > 1) {
                c->cdef_uv_pri_strength[i] = (int)br_f(c, 4);
                c->cdef_uv_sec_strength[i] = (int)br_f(c, 2);
                if (c->cdef_uv_sec_strength[i] == 3) c->cdef_uv_sec_strength[i]++;
            }
        }
    }

    /* lr_params */
    c->UsesLr = 0;
    c->FrameRestorationType[0] = c->FrameRestorationType[1] = c->FrameRestorationType[2] = RESTORE_NONE;
    if (!(c->AllLossless || c->allow_intrabc || !S->enable_restoration)) {
        int usesChromaLr = 0;
        for (int i = 0; i < S->NumPlanes; i++) {
            int t = (int)br_f(c, 2);
            c->FrameRestorationType[i] = Remap_Lr_Type[t];
            if (c->FrameRestorationType[i] != RESTORE_NONE) { c->UsesLr = 1; if (i > 0) usesChromaLr = 1; }
        }
        if (c->UsesLr) {
            int shift;
            if (S->use_128x128_superblock) shift = (int)br_f(c, 1) + 1;
            else { shift = (int)br_f(c, 1); if (shift) shift += (int)br_f(c, 1); }
            c->LoopRestorationSize[0] = 256 >> (2 - shift);
            int uvs = (S->subsampling_x && S->subsampling_y && usesChromaLr) ? (int)br_f(c, 1) : 0;
            c->LoopRestorationSize[1] = c->LoopRestorationSize[2] = c->LoopRestorationSize[0] >> uvs;
        }
    }

    /* read_tx_mode */
    if (c->CodedLossless) c->TxMode = ONLY_4X4;
    else c->TxMode = br_f(c, 1) ? TX_MODE_SELECT : TX_MODE_LARGEST;

    /* frame_reference_mode */
    c->reference_select = c->FrameIsIntra ? 0 : (int)br_f(c, 1);

    /* skip_mode_params */
    {
        int allowed = 0;
        if (!(c->FrameIsIntra || !c->reference_select || !S->enable_order_hint)) {
            int fwdIdx = -1, bwdIdx = -1, fwdHint = 0, bwdHint = 0;
            for (int i = 0; i < REFS_PER_FRAME; i++) {
                int rh = c->RefOrderHint[c->ref_frame_idx[i]];
                if (get_relative_dist(c, rh, c->OrderHint) < 0) {
                    if (fwdIdx < 0 || get_relative_dist(c, rh, fwdHint) > 0) { fwdIdx = i; fwdHint = rh; }
                } else if (get_relative_dist(c, rh, c->OrderHint) > 0) {
                    if (bwdIdx < 0 || get_relative_dist(c, rh, bwdHint) < 0) { bwdIdx = i; bwdHint = rh; }
                }
            }
            if (fwdIdx < 0) allowed = 0;
            else if (bwdIdx >= 0) {
                allowed = 1;
                c->SkipModeFrame[0] = LAST_FRAME + Min(fwdIdx, bwdIdx);
                c->SkipModeFrame[1] = LAST_FRAME + Max(fwdIdx, bwdIdx);
            } else {
                int sfIdx = -1, sfHint = 0;
                for (int i = 0; i < REFS_PER_FRAME; i++) {
                    int rh = c->RefOrderHint[c->ref_frame_idx[i]];
                    if (get_relative_dist(c, rh, fwdHint) < 0) {
                        if (sfIdx < 0 || get_relative_dist(c, rh, sfHint) > 0) { sfIdx = i; sfHint = rh; }
                    }
                }
                if (sfIdx >= 0) {
                    allowed = 1;
                    c->SkipModeFrame[0] = LAST_FRAME + Min(fwdIdx, sfIdx);
                    c->SkipModeFrame[1] = LAST_FRAME + Max(fwdIdx, sfIdx);
                }
            }
        }
        c->skip_mode_present = allowed ? (int)br_f(c, 1) : 0;
    }

    if (c->FrameIsIntra || c->error_resilient_mode || !S->enable_warped_motion) c->allow_warped_motion = 0;
    else c->allow_warped_motion = (int)br_f(c, 1);
    c->reduced_tx_set = (int)br_f(c, 1);
    hdr_global_motion(c);
    hdr_film_grain(c);
    if (c->fehler) return -1;
    return 0;
}

/* ---------------- Bewegungsfeld-Schaetzung (7.9) ---------------- */
static void mv_projection(int mv0, int mv1, int num, int den, int* o0, int* o1) {
    int cd = Min(MAX_FRAME_DISTANCE, den);
    int cn = Clip3(-MAX_FRAME_DISTANCE, MAX_FRAME_DISTANCE, num);
    int s0 = Round2Signed(mv0 * cn * Div_Mult[cd], 14);
    int s1 = Round2Signed(mv1 * cn * Div_Mult[cd], 14);
    *o0 = Clip3(-(1 << 14) + 1, (1 << 14) - 1, s0);
    *o1 = Clip3(-(1 << 14) + 1, (1 << 14) - 1, s1);
}
static int mf_project(int v8, int delta, int dstSign, int max8, int maxOff8, int* valid) {
    int base8 = (v8 >> 3) << 3;
    int off8 = delta >= 0 ? delta >> (3 + 1 + MI_SIZE_LOG2) : -((-delta) >> (3 + 1 + MI_SIZE_LOG2));
    v8 += dstSign * off8;
    if (v8 < 0 || v8 >= max8 || v8 < base8 - maxOff8 || v8 >= base8 + 8 + maxOff8) *valid = 0;
    return v8;
}
static int mf_projection(struct av1_ctx* c, int src, int dstSign) {
    int srcIdx = c->ref_frame_idx[src - LAST_FRAME];
    struct av1_ref* r = c->ref[srcIdx];
    int w8 = c->MiCols >> 1, h8 = c->MiRows >> 1;
    if (!r || r->MiRows != c->MiRows || r->MiCols != c->MiCols || r->FrameType == INTRA_ONLY_FRAME || r->FrameType == KEY_FRAME) return 0;
    for (int y8 = 0; y8 < h8; y8++) for (int x8 = 0; x8 < w8; x8++) {
        int srcRef = r->SavedRefFrames[y8 * w8 + x8];
        if (srcRef > INTRA_FRAME) {
            int refToCur = get_relative_dist(c, c->OrderHints[src], c->OrderHint);
            int refOffset = get_relative_dist(c, c->OrderHints[src], r->SavedOrderHints[srcRef]);
            int pv = Abs(refToCur) <= MAX_FRAME_DISTANCE && Abs(refOffset) <= MAX_FRAME_DISTANCE && refOffset > 0;
            if (pv) {
                int mv0 = r->SavedMvs[(y8 * w8 + x8) * 2], mv1 = r->SavedMvs[(y8 * w8 + x8) * 2 + 1];
                int p0, p1;
                mv_projection(mv0, mv1, refToCur * dstSign, refOffset, &p0, &p1);
                int valid = 1;
                int posY8 = mf_project(y8, p0, dstSign, c->MiRows >> 1, 0, &valid);
                int posX8 = mf_project(x8, p1, dstSign, c->MiCols >> 1, 8, &valid);
                if (valid) {
                    for (int dst = LAST_FRAME; dst <= ALTREF_FRAME; dst++) {
                        int refToDst = get_relative_dist(c, c->OrderHint, c->OrderHints[dst]);
                        mv_projection(mv0, mv1, refToDst, refOffset, &p0, &p1);
                        c->MotionFieldMvs[dst][(posY8 * w8 + posX8) * 2] = (int16_t)p0;
                        c->MotionFieldMvs[dst][(posY8 * w8 + posX8) * 2 + 1] = (int16_t)p1;
                    }
                }
            }
        }
    }
    return 1;
}
static void motion_field_estimation(struct av1_ctx* c) {
    int w8 = c->MiCols >> 1, h8 = c->MiRows >> 1;
    for (int ref = LAST_FRAME; ref <= ALTREF_FRAME; ref++)
        for (int i = 0; i < w8 * h8 * 2; i++) c->MotionFieldMvs[ref][i] = -32768;
    int lastIdx = c->ref_frame_idx[0];
    int curGold = c->OrderHints[GOLDEN_FRAME];
    int lastAlt = c->ref[lastIdx]->SavedOrderHints[ALTREF_FRAME];
    if (lastAlt != curGold) mf_projection(c, LAST_FRAME, -1);
    int refStamp = 3 - 2;
    if (get_relative_dist(c, c->OrderHints[BWDREF_FRAME], c->OrderHint) > 0) { if (mf_projection(c, BWDREF_FRAME, 1)) refStamp--; }
    if (get_relative_dist(c, c->OrderHints[ALTREF2_FRAME], c->OrderHint) > 0) { if (mf_projection(c, ALTREF2_FRAME, 1)) refStamp--; }
    if (get_relative_dist(c, c->OrderHints[ALTREF_FRAME], c->OrderHint) > 0 && refStamp >= 0) { if (mf_projection(c, ALTREF_FRAME, 1)) refStamp--; }
    if (refStamp >= 0) mf_projection(c, LAST2_FRAME, -1);
}
