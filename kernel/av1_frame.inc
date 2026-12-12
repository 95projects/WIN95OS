/* SPDX-License-Identifier: MPL-2.0
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
/* Frame-Rahmen: Arrays je Bild, Kachelgruppen, Abschluss (Nachfilter, Referenz-Update, Ausgabe), OBU-Schleife (Spezifikation 5.3, 7.4, 7.20, 7.21) */

static void frame_free_arrays(struct av1_ctx* c) {
    A_FREE(c->mi); c->mi = 0;
    A_FREE(c->tx_types); c->tx_types = 0;
    for (int i = 0; i < 3; i++) {
        A_FREE(c->lf_txsz[i]); c->lf_txsz[i] = 0;
        A_FREE(c->above_level[i]); c->above_level[i] = 0;
        A_FREE(c->above_dc[i]); c->above_dc[i] = 0;
        A_FREE(c->left_level[i]); c->left_level[i] = 0;
        A_FREE(c->left_dc[i]); c->left_dc[i] = 0;
        A_FREE(c->lr[i]); c->lr[i] = 0;
    }
    A_FREE(c->above_segpred); c->above_segpred = 0;
    A_FREE(c->left_segpred); c->left_segpred = 0;
    for (int i = 0; i < 2; i++) {
        A_FREE(c->above_pal[i]); c->above_pal[i] = 0;
        A_FREE(c->left_pal[i]); c->left_pal[i] = 0;
    }
    A_FREE(c->cdef_idx); c->cdef_idx = 0;
    for (int i = 0; i < 8; i++) { A_FREE(c->MotionFieldMvs[i]); c->MotionFieldMvs[i] = 0; }
    A_FREE(c->zeroseg); c->zeroseg = 0;
    c->alloc_w = c->alloc_h = 0; c->mf_alloc = 0;
}

static int frame_alloc_arrays(struct av1_ctx* c) {
    int cols_a = (c->MiCols + 31) & ~31, rows_a = (c->MiRows + 31) & ~31;
    if (c->mi && cols_a == c->mi_stride && rows_a == c->mi_rows_a) return 0;
    frame_free_arrays(c);
    c->mi_stride = cols_a; c->mi_rows_a = rows_a;
    size_t n = (size_t)cols_a * rows_a;
    c->mi = (struct av1_mi*)A_ALLOC(n * sizeof(struct av1_mi));
    c->tx_types = (uint8_t*)A_ALLOC(n);
    for (int i = 0; i < 3; i++) {
        c->lf_txsz[i] = (uint8_t*)A_ALLOC(n);
        c->above_level[i] = (uint8_t*)A_ALLOC(cols_a + 64);
        c->above_dc[i] = (uint8_t*)A_ALLOC(cols_a + 64);
        c->left_level[i] = (uint8_t*)A_ALLOC(rows_a + 64);
        c->left_dc[i] = (uint8_t*)A_ALLOC(rows_a + 64);
    }
    c->above_segpred = (uint8_t*)A_ALLOC(cols_a + 64);
    c->left_segpred = (uint8_t*)A_ALLOC(rows_a + 64);
    for (int i = 0; i < 2; i++) {
        c->above_pal[i] = (uint16_t*)A_ALLOC((size_t)(cols_a + 64) * 8 * sizeof(uint16_t));
        c->left_pal[i] = (uint16_t*)A_ALLOC((size_t)(rows_a + 64) * 8 * sizeof(uint16_t));
    }
    c->cdef_stride = cols_a >> 4;
    c->cdef_idx = (int8_t*)A_ALLOC((size_t)(cols_a >> 4) * (rows_a >> 4) + 4);
    c->zeroseg = (uint8_t*)A_ALLOC(n + 4);
    c->zeroseg_n = (int)n;
    c->ctx_alloc_cols = cols_a; c->ctx_alloc_rows = rows_a;
    c->alloc_w = c->MiCols; c->alloc_h = c->MiRows;
    if (!c->mi || !c->tx_types || !c->cdef_idx || !c->zeroseg || !c->above_pal[1] || !c->left_pal[1] || !c->left_dc[2]) {
        A1_ERR(c, AV1_F_SPEICHER, "Speicher (Bildfelder)");
        return -1;
    }
    return 0;
}

static int lr_units(int unitSize, int frameSize) {
    int n = (frameSize + (unitSize >> 1)) / unitSize;
    return n < 1 ? 1 : n;
}

static void frame_abort(struct av1_ctx* c) {
    if (c->cur) { ref_unref(c, c->cur); c->cur = 0; }
    pic_free(c, &c->CurrFrame);
    c->SeenFrameHeader = 0;
}

static int frame_begin(struct av1_ctx* c) {
    const struct av1_seq* S = &c->seq;
    if (c->FrameWidth > 65536 || c->FrameHeight > 65536) { A1_ERR(c, AV1_F_NICHT_UNTERSTUETZT, "Bildgroesse"); return -1; }
    if (frame_alloc_arrays(c)) return -1;
    if (!c->cdf) {
        c->cdf = (struct av1_cdfs*)A_ALLOC(sizeof(struct av1_cdfs));
        c->tcdf = (struct av1_cdfs*)A_ALLOC(sizeof(struct av1_cdfs));
        c->scdf = (struct av1_cdfs*)A_ALLOC(sizeof(struct av1_cdfs));
        if (!c->cdf || !c->tcdf || !c->scdf) { A1_ERR(c, AV1_F_SPEICHER, "Speicher (CDFs)"); return -1; }
    }
    struct av1_ref* r = (struct av1_ref*)A_ALLOC(sizeof(struct av1_ref));
    if (!r) { A1_ERR(c, AV1_F_SPEICHER, "Speicher"); return -1; }
    r->refcnt = 1;
    r->UpscaledWidth = c->UpscaledWidth; r->FrameWidth = c->FrameWidth; r->FrameHeight = c->FrameHeight;
    r->RenderWidth = c->RenderWidth; r->RenderHeight = c->RenderHeight; r->MiCols = c->MiCols; r->MiRows = c->MiRows;
    r->FrameType = c->frame_type; r->SubX = S->subsampling_x; r->SubY = S->subsampling_y; r->BitDepth = S->BitDepth;
    r->NumPlanes = S->NumPlanes; r->OrderHint = c->OrderHint; r->FrameId = c->current_frame_id; r->showable = c->showable_frame;
    for (int i = 0; i < 8; i++) r->SavedOrderHints[i] = (uint8_t)c->OrderHints[i];
    c->cur = r;
    if (pic_alloc(c, &c->CurrFrame, c->FrameWidth, c->FrameHeight, S->subsampling_x, S->subsampling_y, S->NumPlanes)) {
        A1_ERR(c, AV1_F_SPEICHER, "Speicher (Bild)");
        return -1;
    }
    /* CDFs */
    if (c->primary_ref_frame == PRIMARY_REF_NONE) {
        cdf_init_nc(c->cdf);
        int q = c->base_q_idx;
        cdf_init_coef(c->cdf, q <= 20 ? 0 : q <= 60 ? 1 : q <= 120 ? 2 : 3);
    } else {
        struct av1_ref* pr = c->ref[c->ref_frame_idx[c->primary_ref_frame]];
        if (!pr->cdfs) { A1_ERR(c, AV1_F_SYNTAX, "Referenz ohne CDFs"); return -1; }
        memcpy(c->cdf, pr->cdfs, sizeof(struct av1_cdfs));
        cdf_zaehler_null(c->cdf);
    }
    c->have_scdf = 0;
    /* vorherige Segment-IDs */
    c->PrevSegmentIds = c->zeroseg;
    memset(c->zeroseg, 0, (size_t)c->MiCols * c->MiRows);
    if (c->primary_ref_frame != PRIMARY_REF_NONE && c->segmentation_enabled) {
        struct av1_ref* pr = c->ref[c->ref_frame_idx[c->primary_ref_frame]];
        if (pr->MiCols == c->MiCols && pr->MiRows == c->MiRows && pr->SavedSegmentIds) c->PrevSegmentIds = pr->SavedSegmentIds;
    }
    memset(c->mi, 0, (size_t)c->mi_stride * c->mi_rows_a * sizeof(struct av1_mi));
    memset(c->tx_types, 0, (size_t)c->mi_stride * c->mi_rows_a);
    /* Bewegungsfeld */
    if (c->use_ref_frame_mvs) {
        int w8 = c->MiCols >> 1, h8 = c->MiRows >> 1;
        for (int i = LAST_FRAME; i <= ALTREF_FRAME; i++) {
            if (c->mf_alloc < w8 * h8) { A_FREE(c->MotionFieldMvs[i]); c->MotionFieldMvs[i] = 0; }
            if (!c->MotionFieldMvs[i]) c->MotionFieldMvs[i] = (int16_t*)A_ALLOC((size_t)w8 * h8 * 2 * sizeof(int16_t) + 8);
            if (!c->MotionFieldMvs[i]) { A1_ERR(c, AV1_F_SPEICHER, "Speicher (Bewegungsfeld)"); return -1; }
        }
        c->mf_alloc = w8 * h8;
        motion_field_estimation(c);
    }
    /* Schleifenrestauration: Einheiten */
    for (int pl = 0; pl < S->NumPlanes; pl++) {
        A_FREE(c->lr[pl]); c->lr[pl] = 0; c->lr_cols[pl] = c->lr_rows[pl] = 0;
        if (c->FrameRestorationType[pl] != RESTORE_NONE) {
            int sx = pl ? S->subsampling_x : 0, sy = pl ? S->subsampling_y : 0;
            int us = c->LoopRestorationSize[pl];
            c->lr_cols[pl] = lr_units(us, Round2(c->UpscaledWidth, sx));
            c->lr_rows[pl] = lr_units(us, Round2(c->FrameHeight, sy));
            c->lr[pl] = (struct av1_lrunit*)A_ALLOC((size_t)c->lr_cols[pl] * c->lr_rows[pl] * sizeof(struct av1_lrunit));
            if (!c->lr[pl]) { A1_ERR(c, AV1_F_SPEICHER, "Speicher (LR)"); return -1; }
        }
    }
    c->TileNum = 0;
    return 0;
}

/* ---------------- Kachel ---------------- */
static void decode_tile(struct av1_ctx* c);       /* av1_blk.inc */
static void postfilter(struct av1_ctx* c);        /* av1_post.inc: Ergebnis in c->final_pic */
static void film_grain_apply(struct av1_ctx* c, const struct av1_ref* r, const struct av1_fg* fg, struct av1_pic* out);

static int decode_tile_data(struct av1_ctx* c, const uint8_t* d, int n) {
    ec_init(c, d, n);
    c->ec_update = !c->disable_cdf_update;
    memcpy(c->tcdf, c->cdf, sizeof(struct av1_cdfs));
    decode_tile(c);
    if (!c->disable_frame_end_update_cdf && c->TileNum == c->context_update_tile_id) {
        memcpy(c->scdf, c->tcdf, sizeof(struct av1_cdfs));
        c->have_scdf = 1;
    }
    return c->fehler ? -1 : 0;
}

/* ---------------- Abschluss ---------------- */
static void out_push(struct av1_ctx* c, struct av1_ref* r) {
    if (c->outq_n >= 8) {      /* aelteste verwerfen */
        ref_unref(c, c->outq[0]);
        memmove(&c->outq[0], &c->outq[1], 7 * sizeof(c->outq[0]));
        memmove(&c->outq_fg[0], &c->outq_fg[1], 7 * sizeof(c->outq_fg[0]));
        c->outq_n--;
    }
    c->outq[c->outq_n] = ref_addref(r);
    c->outq_fg[c->outq_n] = c->fg;
    c->outq_n++;
}

static void ref_put(struct av1_ctx* c, int slot, struct av1_ref* r) {
    struct av1_ref* old = c->ref[slot];
    c->ref[slot] = ref_addref(r);
    ref_unref(c, old);
    c->RefValid[slot] = 1;
    c->RefOrderHint[slot] = r->OrderHint;
}

static int frame_wrapup(struct av1_ctx* c) {
    if (c->show_existing_frame) {
        struct av1_ref* r = c->ref[c->frame_to_show_map_idx];
        if (!r) { A1_ERR(c, AV1_F_SYNTAX, "show_existing_frame"); return -1; }
        out_push(c, r);
        if (c->frame_type == KEY_FRAME) {
            /* Referenzbild laden und in allen Plaetzen ablegen (7.21, 7.20) */
            c->current_frame_id = r->FrameId;
            c->OrderHint = r->OrderHint;
            for (int j = 0; j < 8; j++) c->OrderHints[j] = r->SavedOrderHints[j];
            memcpy(c->gm_params, r->SavedGmParams, sizeof(c->gm_params));
            for (int i = 0; i < NUM_REF_FRAMES; i++) {
                if ((c->refresh_frame_flags >> i) & 1) ref_put(c, i, r);
            }
        }
        return 0;
    }
    struct av1_ref* r = c->cur;
    const struct av1_seq* S = &c->seq;
    if (!c->disable_frame_end_update_cdf && c->have_scdf) memcpy(c->cdf, c->scdf, sizeof(struct av1_cdfs));
    postfilter(c);                                 /* setzt r->pic */
    /* Bewegungsvektoren fuer spaetere Bilder (7.19), je 8x8 die ungerade Zeile/Spalte */
    {
        int w8 = c->MiCols >> 1, h8 = c->MiRows >> 1;
        r->SavedRefFrames = (int8_t*)A_ALLOC((size_t)w8 * h8 + 4);
        r->SavedMvs = (int16_t*)A_ALLOC((size_t)w8 * h8 * 2 * sizeof(int16_t) + 4);
        r->SavedSegmentIds = (uint8_t*)A_ALLOC((size_t)c->MiCols * c->MiRows + 4);
        r->cdfs = (struct av1_cdfs*)A_ALLOC(sizeof(struct av1_cdfs));
        if (!r->SavedRefFrames || !r->SavedMvs || !r->SavedSegmentIds || !r->cdfs) { A1_ERR(c, AV1_F_SPEICHER, "Speicher"); return -1; }
        for (int y8 = 0; y8 < h8; y8++) for (int x8 = 0; x8 < w8; x8++) {
            const struct av1_mi* m = &c->mi[(2 * y8 + 1) * c->mi_stride + 2 * x8 + 1];
            int rf = NONE, mv0 = 0, mv1 = 0;
            for (int list = 0; list < 2; list++) {
                int rr = m->ref[list];
                if (rr > INTRA_FRAME) {
                    int dist = get_relative_dist(c, c->RefOrderHint[c->ref_frame_idx[rr - LAST_FRAME]], c->OrderHint);
                    if (dist < 0) {
                        int a = m->mv[list][0], b = m->mv[list][1];
                        if (Abs(a) <= REFMVS_LIMIT && Abs(b) <= REFMVS_LIMIT) { rf = rr; mv0 = a; mv1 = b; }
                    }
                }
            }
            r->SavedRefFrames[y8 * w8 + x8] = (int8_t)rf;
            r->SavedMvs[(y8 * w8 + x8) * 2] = (int16_t)mv0;
            r->SavedMvs[(y8 * w8 + x8) * 2 + 1] = (int16_t)mv1;
        }
        if (c->segmentation_enabled && !c->segmentation_update_map) {
            memcpy(r->SavedSegmentIds, c->PrevSegmentIds, (size_t)c->MiCols * c->MiRows);
        } else {
            for (int y = 0; y < c->MiRows; y++) for (int x = 0; x < c->MiCols; x++)
                r->SavedSegmentIds[y * c->MiCols + x] = c->mi[y * c->mi_stride + x].segment_id;
        }
    }
    memcpy(r->cdfs, c->cdf, sizeof(struct av1_cdfs));
    memcpy(r->SavedGmParams, c->gm_params, sizeof(r->SavedGmParams));
    memcpy(r->lf_ref_deltas, c->loop_filter_ref_deltas, 8);
    memcpy(r->lf_mode_deltas, c->loop_filter_mode_deltas, 2);
    memcpy(r->FeatureEnabled, c->FeatureEnabled, sizeof(r->FeatureEnabled));
    memcpy(r->FeatureData, c->FeatureData, sizeof(r->FeatureData));
    r->fg = c->fg;
    (void)S;
    for (int i = 0; i < NUM_REF_FRAMES; i++) if ((c->refresh_frame_flags >> i) & 1) ref_put(c, i, r);
    if (c->show_frame) out_push(c, r);
    ref_unref(c, r);
    c->cur = 0;
    pic_free(c, &c->CurrFrame);
    if (c->frame_type == KEY_FRAME && c->show_frame) c->got_keyframe = 1;
    return 0;
}

/* ---------------- Kachelgruppen-OBU ---------------- */
static int tile_group_obu(struct av1_ctx* c, const uint8_t* d, int sz) {
    if (!c->cur) { A1_ERR(c, AV1_F_SYNTAX, "Kachelgruppe ohne Frame-Header"); return -1; }
    int numTiles = c->TileCols * c->TileRows;
    c->bd = d; c->bd_n = sz; c->bd_pos = 0;
    int present = 0;
    if (numTiles > 1) present = (int)br_f(c, 1);
    int tg_start = 0, tg_end = numTiles - 1;
    if (numTiles > 1 && present) {
        int bits = c->TileColsLog2 + c->TileRowsLog2;
        tg_start = (int)br_f(c, bits);
        tg_end = (int)br_f(c, bits);
    }
    c->bd_pos = (c->bd_pos + 7) & ~7;
    if (c->fehler) return -1;
    if (tg_end < tg_start || tg_end >= numTiles || tg_start != c->TileNum) { A1_ERR(c, AV1_F_SYNTAX, "Kachelgruppe: Reihenfolge"); return -1; }
    int pos = c->bd_pos >> 3;
    for (c->TileNum = tg_start; c->TileNum <= tg_end; c->TileNum++) {
        int tileRow = c->TileNum / c->TileCols, tileCol = c->TileNum % c->TileCols;
        int last = c->TileNum == tg_end;
        int tsz;
        if (last) tsz = sz - pos;
        else {
            if (pos + c->TileSizeBytes > sz) { A1_ERR(c, AV1_F_SYNTAX, "Kachelgroesse"); return -1; }
            tsz = 0;
            for (int i = 0; i < c->TileSizeBytes; i++) tsz |= d[pos + i] << (8 * i);
            tsz += 1;
            pos += c->TileSizeBytes;
        }
        if (tsz <= 0 || pos + tsz > sz) { A1_ERR(c, AV1_F_SYNTAX, "Kachelgroesse"); return -1; }
        c->MiRowStart = c->MiRowStarts[tileRow]; c->MiRowEnd = c->MiRowStarts[tileRow + 1];
        c->MiColStart = c->MiColStarts[tileCol]; c->MiColEnd = c->MiColStarts[tileCol + 1];
        c->CurrentQIndex = c->base_q_idx;
        if (decode_tile_data(c, d + pos, tsz)) return -1;
        pos += tsz;
    }
    if (tg_end == numTiles - 1) {
        c->SeenFrameHeader = 0;
        if (frame_wrapup(c)) return -1;
    }
    return 0;
}

/* ---------------- OBU-Schleife ---------------- */
static void out_release(struct av1_ctx* c) {
    if (c->out_cur) { ref_unref(c, c->out_cur); c->out_cur = 0; }
}

static int obu_frame_header(struct av1_ctx* c, const uint8_t* d, int sz, int* hdr_bytes) {
    c->bd = d; c->bd_n = sz; c->bd_pos = 0;
    c->fehler = 0;
    if (!c->have_seq) { A1_ERR(c, AV1_F_SYNTAX, "kein Sequenz-Header"); return -1; }
    if (hdr_uncompressed(c)) return -1;
    if (c->show_existing_frame) {
        if (c->got_keyframe || c->frame_type == KEY_FRAME) {
            if (frame_wrapup(c)) return -1;
            if (c->frame_type == KEY_FRAME) c->got_keyframe = 1;
        }
        c->SeenFrameHeader = 0;
        *hdr_bytes = (c->bd_pos + 7) >> 3;
        return 0;
    }
    /* Bilder vor dem ersten Schluesselbild werden uebersprungen */
    if (!c->got_keyframe && c->frame_type != KEY_FRAME) {
        c->skip_frame = 1;
    } else c->skip_frame = 0;
    if (!c->skip_frame) {
        if (frame_begin(c)) { frame_abort(c); return -1; }
    }
    c->SeenFrameHeader = 1;
    *hdr_bytes = (c->bd_pos + 7) >> 3;
    return 0;
}

static int obu_process(struct av1_ctx* c, int type, const uint8_t* d, int sz) {
    if (type == OBU_SEQUENCE_HEADER) {
        c->bd = d; c->bd_n = sz; c->bd_pos = 0;
        c->fehler = 0;
        return hdr_sequence(c);
    }
    if (type == OBU_TEMPORAL_DELIMITER) { c->SeenFrameHeader = 0; return 0; }
    if (type == OBU_FRAME_HEADER || type == OBU_REDUNDANT_FRAME_HEADER) {
        if (c->SeenFrameHeader) return 0;      /* frame_header_copy */
        int hb;
        return obu_frame_header(c, d, sz, &hb);
    }
    if (type == OBU_FRAME) {
        int hb;
        if (c->SeenFrameHeader) { A1_ERR(c, AV1_F_SYNTAX, "OBU_FRAME nach Frame-Header"); return -1; }
        if (obu_frame_header(c, d, sz, &hb)) return -1;
        if (c->show_existing_frame) { A1_ERR(c, AV1_F_SYNTAX, "show_existing_frame in OBU_FRAME"); return -1; }
        if (c->skip_frame) { c->SeenFrameHeader = 0; return 0; }
        return tile_group_obu(c, d + hb, sz - hb);
    }
    if (type == OBU_TILE_GROUP) {
        if (c->skip_frame) { return 0; }
        return tile_group_obu(c, d, sz);
    }
    return 0;     /* Metadaten, Padding, Tile-Liste, Reserviertes: ignoriert */
}

static int obu_stream(struct av1_ctx* c, const uint8_t* d, int n) {
    int pos = 0;
    int rc = 0;
    while (pos < n) {
        int hdr = d[pos++];
        int type = (hdr >> 3) & 15, ext = (hdr >> 2) & 1, has_size = (hdr >> 1) & 1;
        int tid = 0, sid = 0;
        if (hdr & 0x80) { A1_ERR(c, AV1_F_SYNTAX, "OBU: verbotenes Bit"); return -1; }
        if (ext) {
            if (pos >= n) { A1_ERR(c, AV1_F_SYNTAX, "OBU: Daten zu kurz"); return -1; }
            tid = d[pos] >> 5; sid = (d[pos] >> 3) & 3; pos++;
        }
        int sz;
        if (has_size) {
            uint64_t v = 0;
            int i;
            for (i = 0; i < 8; i++) {
                if (pos >= n) { A1_ERR(c, AV1_F_SYNTAX, "OBU: Daten zu kurz"); return -1; }
                int b = d[pos++];
                v |= (uint64_t)(b & 0x7f) << (i * 7);
                if (!(b & 0x80)) break;
            }
            if (v > (uint64_t)(n - pos)) { A1_ERR(c, AV1_F_SYNTAX, "OBU: Groesse"); return -1; }
            sz = (int)v;
        } else sz = n - pos;
        c->obu_temporal_id = tid; c->obu_spatial_id = sid;
        int drop = 0;
        if (type != OBU_SEQUENCE_HEADER && type != OBU_TEMPORAL_DELIMITER && c->seq.OperatingPointIdc != 0 && ext) {
            int inT = (c->seq.OperatingPointIdc >> tid) & 1, inS = (c->seq.OperatingPointIdc >> (sid + 8)) & 1;
            if (!inT || !inS) drop = 1;
        }
        if (!drop) {
            if (obu_process(c, type, d + pos, sz)) { rc = -1; break; }
        }
        pos += sz;
    }
    return rc;
}

/* ---------------- Oeffentliche Schnittstelle ---------------- */
struct av1_ctx* av1_neu(void) {
    struct av1_ctx* c = (struct av1_ctx*)A_ALLOC(sizeof(struct av1_ctx));
    return c;
}

void av1_zuruecksetzen(struct av1_ctx* c) {
    if (!c) return;
    frame_abort(c);
    out_release(c);
    for (int i = 0; i < c->outq_n; i++) ref_unref(c, c->outq[i]);
    c->outq_n = 0;
    for (int i = 0; i < NUM_REF_FRAMES; i++) { ref_unref(c, c->ref[i]); c->ref[i] = 0; c->RefValid[i] = 0; c->RefOrderHint[i] = 0; }
    c->got_keyframe = 0;
    c->SeenFrameHeader = 0;
    c->fehler = 0;
}

void av1_frei(struct av1_ctx* c) {
    if (!c) return;
#ifdef AV1_TILECHECK
    stat_print();
#endif
    av1_zuruecksetzen(c);
    frame_free_arrays(c);
    for (int i = 0; i < 3; i++) { A_FREE(c->lr[i]); }
    A_FREE(c->cdf); A_FREE(c->tcdf); A_FREE(c->scdf);
    pic_free(c, &c->CurrFrame);
    pic_free(c, &c->fgpic);
    for (int i = 0; i < POOL_N; i++) A_FREE(c->pool_mem[i]);
    A_FREE(c->gray);
    A_FREE(c);
}

int av1_konfig(struct av1_ctx* c, const uint8_t* d, int n) {
    if (n <= 0) return 0;
    c->fehler = 0;
    return obu_stream(c, d, n);
}

int av1_sample(struct av1_ctx* c, const uint8_t* d, int n) {
    out_release(c);
    c->fehler = 0;
    int rc = obu_stream(c, d, n);
    if (rc) {
        frame_abort(c);
        c->got_keyframe = 0;         /* nach einem Fehler auf das naechste Schluesselbild warten */
    }
    return rc ? (c->fehler ? c->fehler : AV1_F_SYNTAX) : 0;
}

int av1_ausgabe(struct av1_ctx* c, struct av1_bild* out) {
    if (c->outq_n <= 0) return 0;
    out_release(c);
    struct av1_ref* r = c->outq[0];
    struct av1_fg fg = c->outq_fg[0];
    memmove(&c->outq[0], &c->outq[1], 7 * sizeof(c->outq[0]));
    memmove(&c->outq_fg[0], &c->outq_fg[1], 7 * sizeof(c->outq_fg[0]));
    c->outq_n--;
    c->out_cur = r;                       /* Verweis weitergereicht */
    const struct av1_pic* pic = &r->pic;
    struct av1_pic gp;
    if (c->seq.film_grain_params_present && fg.apply_grain) {
        film_grain_apply(c, r, &fg, &c->fgpic);
        pic = &c->fgpic;
    }
    (void)gp;
    out->breite = r->UpscaledWidth;
    out->hoehe = r->FrameHeight;
    out->bits = r->BitDepth;
    out->sub_x = r->SubX; out->sub_y = r->SubY;
    out->serial = ++c->serial;
    for (int p = 0; p < 3; p++) {
        if (p < pic->nplanes) { out->plane[p] = pic->p[p]; out->stride[p] = pic->stride[p]; }
    }
    if (pic->nplanes < 3) {
        int cw = (r->UpscaledWidth + r->SubX) >> r->SubX;
        if (c->gray_n < cw) {
            A_FREE(c->gray);
            c->gray = (pel*)A_ALLOC((size_t)(cw + 16) * sizeof(pel));
            c->gray_n = cw;
            if (c->gray) for (int i = 0; i < cw + 16; i++) c->gray[i] = (pel)(1 << (r->BitDepth - 1));
        }
        out->plane[1] = out->plane[2] = c->gray;
        out->stride[1] = out->stride[2] = 0;
    }
    return 1;
}

int av1_breite(const struct av1_ctx* c) { return c->have_seq ? c->seq.max_frame_width_minus_1 + 1 : 0; }
int av1_hoehe(const struct av1_ctx* c) { return c->have_seq ? c->seq.max_frame_height_minus_1 + 1 : 0; }
int av1_bits(const struct av1_ctx* c) { return c->have_seq ? c->seq.BitDepth : 0; }
int av1_letzter_fehler(const struct av1_ctx* c) { return c->fehler; }
const char* av1_fehlertext(const struct av1_ctx* c) { return c->fehlertext ? c->fehlertext : ""; }
