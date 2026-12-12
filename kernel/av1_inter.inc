/* SPDX-License-Identifier: MPL-2.0
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
/* AV1 Inter-Praediktion (Spezifikation 7.11.3), integer-only. */

#define IP_REF_SCALE_SHIFT 14
#define IP_SUBPEL_BITS 4
#define IP_SCALE_SUBPEL_BITS 10
#define IP_WARPEDMODEL_PREC_BITS 16
#define IP_WARP_PARAM_REDUCE_BITS 6
#define IP_WARPEDDIFF_PREC_BITS 10
#define IP_WARPEDPIXEL_PREC_SHIFTS 64
#define IP_DIV_LUT_BITS 8
#define IP_DIV_LUT_PREC_BITS 14
#define IP_LS_MV_MAX 256
#define IP_TRANS_CLAMP (1 << 23)
#define IP_NONDIAG_CLAMP (1 << 13)

static int32_t ip_preds[2][128 * 128];
static int32_t ip_mid[264 * 128];
static int32_t ip_obmc[128 * 64];
static uint8_t ip_mask[128 * 128];
static int ip_round0, ip_round1, ip_post, ip_fwd, ip_bck;

/* ---------- Wedge-Masken (7.11.3.11), einmal erzeugt ---------- */
static uint8_t ip_master[6][64][64];
static uint8_t ip_wedge[3136 * 32];
static int ip_wedge_off[BLOCK_SIZES];
static int ip_wedge_ready;

static void ip_wedge_init(void) {
    if (ip_wedge_ready) return;
    const int N = 64;
    for (int j = 0; j < N; j++) {
        int shift = N / 4;
        for (int i = 0; i < N; i += 2) {
            ip_master[3][i][j] = Wedge_Master_Oblique_Even[Clip3(0, N - 1, j - shift)];
            shift -= 1;
            ip_master[3][i + 1][j] = Wedge_Master_Oblique_Odd[Clip3(0, N - 1, j - shift)];
            ip_master[1][i][j] = Wedge_Master_Vertical[j];
            ip_master[1][i + 1][j] = Wedge_Master_Vertical[j];
        }
    }
    for (int i = 0; i < N; i++)
        for (int j = 0; j < N; j++) {
            int msk = ip_master[3][i][j];
            ip_master[2][j][i] = (uint8_t)msk;
            ip_master[4][i][N - 1 - j] = (uint8_t)(64 - msk);
            ip_master[5][N - 1 - j][i] = (uint8_t)(64 - msk);
            ip_master[0][j][i] = ip_master[1][i][j];
        }
    int off = 0;
    for (int b = 0; b < BLOCK_SIZES; b++) ip_wedge_off[b] = -1;
    for (int bsize = BLOCK_8X8; bsize < BLOCK_SIZES; bsize++) {
        if (Wedge_Bits[bsize] == 0) continue;
        int w = BLKW(bsize), h = BLKH(bsize);
        ip_wedge_off[bsize] = off;
        int shape = BH4(bsize) > BW4(bsize) ? 0 : BH4(bsize) < BW4(bsize) ? 1 : 2;
        for (int wedge = 0; wedge < 16; wedge++) {
            int dir = Wedge_Codebook[shape][wedge][0];
            int xoff = N / 2 - ((Wedge_Codebook[shape][wedge][1] * w) >> 3);
            int yoff = N / 2 - ((Wedge_Codebook[shape][wedge][2] * h) >> 3);
            int sum = 0;
            for (int i = 0; i < w; i++) sum += ip_master[dir][yoff][xoff + i];
            for (int i = 1; i < h; i++) sum += ip_master[dir][yoff + i][xoff];
            int avg = (sum + (w + h - 1) / 2) / (w + h - 1);
            int flipSign = avg < 32;
            uint8_t* m0 = ip_wedge + off + ((flipSign ? 1 : 0) * 16 + wedge) * w * h;
            uint8_t* m1 = ip_wedge + off + ((flipSign ? 0 : 1) * 16 + wedge) * w * h;
            for (int i = 0; i < h; i++)
                for (int j = 0; j < w; j++) {
                    int v = ip_master[dir][yoff + i][xoff + j];
                    m0[i * w + j] = (uint8_t)v; m1[i * w + j] = (uint8_t)(64 - v);
                }
        }
        off += 32 * w * h;
    }
    ip_wedge_ready = 1;
}

/* ---------- Hilfen fuer Warp ---------- */
static int ip_floorlog2_64(uint64_t x) { int s = 0; while (x > 1) { x >>= 1; s++; } return s; }

static void ip_resolve_divisor(int64_t d, int* divShift, int* divFactor) {
    uint64_t ad = d < 0 ? (uint64_t)(-d) : (uint64_t)d;
    int n = ip_floorlog2_64(ad);
    int64_t e = (int64_t)ad - ((int64_t)1 << n);
    int f = n > IP_DIV_LUT_BITS ? (int)Round2_64(e, n - IP_DIV_LUT_BITS) : (int)(e << (IP_DIV_LUT_BITS - n));
    *divShift = n + IP_DIV_LUT_PREC_BITS;
    *divFactor = d < 0 ? -Div_Lut[f] : Div_Lut[f];
}

static int ip_setup_shear(const int32_t* wp, int* alpha, int* beta, int* gamma, int* delta) {
    int alpha0 = Clip3(-32768, 32767, wp[2] - (1 << IP_WARPEDMODEL_PREC_BITS));
    int beta0 = Clip3(-32768, 32767, wp[3]);
    int divShift, divFactor;
    ip_resolve_divisor(wp[2], &divShift, &divFactor);
    int64_t v = (int64_t)wp[4] * (1 << IP_WARPEDMODEL_PREC_BITS);
    int gamma0 = (int)Clip3_64(-32768, 32767, Round2Signed64(v * divFactor, divShift));
    int64_t w = (int64_t)wp[3] * wp[4];
    int delta0 = (int)Clip3_64(-32768, 32767, (int64_t)wp[5] - Round2Signed64(w * divFactor, divShift) - (1 << IP_WARPEDMODEL_PREC_BITS));
    *alpha = Round2Signed(alpha0, IP_WARP_PARAM_REDUCE_BITS) * (1 << IP_WARP_PARAM_REDUCE_BITS);
    *beta = Round2Signed(beta0, IP_WARP_PARAM_REDUCE_BITS) * (1 << IP_WARP_PARAM_REDUCE_BITS);
    *gamma = Round2Signed(gamma0, IP_WARP_PARAM_REDUCE_BITS) * (1 << IP_WARP_PARAM_REDUCE_BITS);
    *delta = Round2Signed(delta0, IP_WARP_PARAM_REDUCE_BITS) * (1 << IP_WARP_PARAM_REDUCE_BITS);
    if (4 * Abs(*alpha) + 7 * Abs(*beta) >= (1 << IP_WARPEDMODEL_PREC_BITS)) return 0;
    if (4 * Abs(*gamma) + 4 * Abs(*delta) >= (1 << IP_WARPEDMODEL_PREC_BITS)) return 0;
    return 1;
}

static inline int ip_ls_product(int a, int b) { return ((a * b) >> 2) + (a + b); }

static int64_t ip_nondiag(int64_t v, int divFactor, int divShift) {
    return Clip3_64(-IP_NONDIAG_CLAMP + 1, IP_NONDIAG_CLAMP - 1, Round2Signed64(v * divFactor, divShift));
}
static int64_t ip_diag(int64_t v, int divFactor, int divShift) {
    return Clip3_64((1 << IP_WARPEDMODEL_PREC_BITS) - IP_NONDIAG_CLAMP + 1, (1 << IP_WARPEDMODEL_PREC_BITS) + IP_NONDIAG_CLAMP - 1,
                    Round2Signed64(v * divFactor, divShift));
}

static void ip_warp_estimation(struct av1_ctx* c) {
    int64_t A[2][2] = {{0, 0}, {0, 0}}, Bx[2] = {0, 0}, By[2] = {0, 0};
    int w4 = BW4(c->MiSize), h4 = BH4(c->MiSize);
    int midY = c->MiRow * 4 + h4 * 2 - 1, midX = c->MiCol * 4 + w4 * 2 - 1;
    int suy = midY * 8, sux = midX * 8;
    int duy = suy + c->Mv[0][0], dux = sux + c->Mv[0][1];
    for (int i = 0; i < c->NumSamples; i++) {
        int sy = c->CandList[i][0] - suy, sx = c->CandList[i][1] - sux;
        int dy = c->CandList[i][2] - duy, dx = c->CandList[i][3] - dux;
        if (Abs(sx - dx) < IP_LS_MV_MAX && Abs(sy - dy) < IP_LS_MV_MAX) {
            A[0][0] += ip_ls_product(sx, sx) + 8;
            A[0][1] += ip_ls_product(sx, sy) + 4;
            A[1][1] += ip_ls_product(sy, sy) + 8;
            Bx[0] += ip_ls_product(sx, dx) + 8;
            Bx[1] += ip_ls_product(sy, dx) + 4;
            By[0] += ip_ls_product(sx, dy) + 4;
            By[1] += ip_ls_product(sy, dy) + 8;
        }
    }
    int64_t det = A[0][0] * A[1][1] - A[0][1] * A[0][1];
    c->LocalValid = det != 0;
    if (det == 0) return;
    int divShift, divFactor;
    ip_resolve_divisor(det, &divShift, &divFactor);
    divShift -= IP_WARPEDMODEL_PREC_BITS;
    int64_t df = divFactor;
    if (divShift < 0) { df = df * (1 << (-divShift)); divShift = 0; }
    int32_t* P = (int32_t*)c->LocalWarpParams;
    P[2] = (int32_t)ip_diag(A[1][1] * Bx[0] - A[0][1] * Bx[1], (int)df, divShift);
    P[3] = (int32_t)ip_nondiag(-A[0][1] * Bx[0] + A[0][0] * Bx[1], (int)df, divShift);
    P[4] = (int32_t)ip_nondiag(A[1][1] * By[0] - A[0][1] * By[1], (int)df, divShift);
    P[5] = (int32_t)ip_diag(-A[0][1] * By[0] + A[0][0] * By[1], (int)df, divShift);
    int mvx = c->Mv[0][1], mvy = c->Mv[0][0];
    int64_t vx = (int64_t)mvx * (1 << (IP_WARPEDMODEL_PREC_BITS - 3)) - ((int64_t)midX * (P[2] - (1 << IP_WARPEDMODEL_PREC_BITS)) + (int64_t)midY * P[3]);
    int64_t vy = (int64_t)mvy * (1 << (IP_WARPEDMODEL_PREC_BITS - 3)) - ((int64_t)midX * P[4] + (int64_t)midY * (P[5] - (1 << IP_WARPEDMODEL_PREC_BITS)));
    P[0] = (int32_t)Clip3_64(-IP_TRANS_CLAMP, IP_TRANS_CLAMP - 1, vx);
    P[1] = (int32_t)Clip3_64(-IP_TRANS_CLAMP, IP_TRANS_CLAMP - 1, vy);
}

/* ---------- Bewegungsvektor-Skalierung (7.11.3.3) ---------- */
struct ip_dim { int refW, refH, upW; };

static void ip_mv_scale(const struct av1_ctx* c, int plane, const struct ip_dim* d, int x, int y, const int* mv,
                        int* startX, int* startY, int* stepX, int* stepY) {
    int xScale = (int)((((int64_t)d->upW << IP_REF_SCALE_SHIFT) + (c->FrameWidth / 2)) / c->FrameWidth);
    int yScale = (int)((((int64_t)d->refH << IP_REF_SCALE_SHIFT) + (c->FrameHeight / 2)) / c->FrameHeight);
    int subX = plane ? c->seq.subsampling_x : 0, subY = plane ? c->seq.subsampling_y : 0;
    int half = 1 << (IP_SUBPEL_BITS - 1);
    int origX = (x << IP_SUBPEL_BITS) + ((2 * mv[1]) >> subX) + half;
    int origY = (y << IP_SUBPEL_BITS) + ((2 * mv[0]) >> subY) + half;
    int64_t baseX = (int64_t)origX * xScale - ((int64_t)half << IP_REF_SCALE_SHIFT);
    int64_t baseY = (int64_t)origY * yScale - ((int64_t)half << IP_REF_SCALE_SHIFT);
    int off = (1 << (IP_SCALE_SUBPEL_BITS - IP_SUBPEL_BITS)) / 2;
    *startX = (int)(Round2Signed64(baseX, IP_REF_SCALE_SHIFT + IP_SUBPEL_BITS - IP_SCALE_SUBPEL_BITS) + off);
    *startY = (int)(Round2Signed64(baseY, IP_REF_SCALE_SHIFT + IP_SUBPEL_BITS - IP_SCALE_SUBPEL_BITS) + off);
    *stepX = Round2Signed(xScale, IP_REF_SCALE_SHIFT - IP_SCALE_SUBPEL_BITS);
    *stepY = Round2Signed(yScale, IP_REF_SCALE_SHIFT - IP_SCALE_SUBPEL_BITS);
}

/* ---------- Block-Interpolation (7.11.3.4) ---------- */
static void ip_block_inter(const struct av1_ctx* c, int plane, const struct av1_pic* ref, int lastX, int lastY,
                           int x, int y, int xStep, int yStep, int w, int h, int fv, int fh, int32_t* pred) {
    const pel* src = ref->p[plane]; int stride = ref->stride[plane];
    int interH = (((h - 1) * yStep + (1 << IP_SCALE_SUBPEL_BITS) - 1) >> IP_SCALE_SUBPEL_BITS) + 8;
    if (w <= 4) { if (fh == EIGHTTAP || fh == EIGHTTAP_SHARP) fh = 4; else if (fh == EIGHTTAP_SMOOTH) fh = 5; }
    if (h <= 4) { if (fv == EIGHTTAP || fv == EIGHTTAP_SHARP) fv = 4; else if (fv == EIGHTTAP_SMOOTH) fv = 5; }
    int y0 = (y >> IP_SCALE_SUBPEL_BITS) - 3;
    for (int r = 0; r < interH; r++) {
        const pel* row = src + (size_t)Clip3(0, lastY, y0 + r) * stride;
        int32_t* o = ip_mid + r * 128;
        for (int cc = 0; cc < w; cc++) {
            int p = x + xStep * cc;
            const int16_t* f = Subpel_Filters[fh][(p >> 6) & 15];
            int px = (p >> IP_SCALE_SUBPEL_BITS) - 3;
            int s = 0;
            if (px >= 0 && px + 7 <= lastX) {
                for (int t = 0; t < 8; t++) s += f[t] * row[px + t];
            } else {
                for (int t = 0; t < 8; t++) s += f[t] * row[Clip3(0, lastX, px + t)];
            }
            o[cc] = Round2(s, ip_round0);
        }
    }
    for (int r = 0; r < h; r++) {
        int p = (y & 1023) + yStep * r;
        const int16_t* f = Subpel_Filters[fv][(p >> 6) & 15];
        const int32_t* m = ip_mid + (p >> IP_SCALE_SUBPEL_BITS) * 128;
        for (int cc = 0; cc < w; cc++) {
            int s = 0;
            for (int t = 0; t < 8; t++) s += f[t] * m[t * 128 + cc];
            pred[r * w + cc] = Round2(s, ip_round1);
        }
    }
}

/* ---------- Block-Warp (7.11.3.5) ---------- */
static void ip_block_warp(const struct av1_ctx* c, const int32_t* wp, int plane, const struct av1_pic* ref, int lastX, int lastY,
                          int x, int y, int i8, int j8, int w, int h, int32_t* pred) {
    int subX = plane ? c->seq.subsampling_x : 0, subY = plane ? c->seq.subsampling_y : 0;
    const pel* src = ref->p[plane]; int stride = ref->stride[plane];
    int srcX = (x + j8 * 8 + 4) << subX, srcY = (y + i8 * 8 + 4) << subY;
    int64_t dstX = (int64_t)wp[2] * srcX + (int64_t)wp[3] * srcY + wp[0];
    int64_t dstY = (int64_t)wp[4] * srcX + (int64_t)wp[5] * srcY + wp[1];
    int alpha, beta, gamma, delta;
    ip_setup_shear(wp, &alpha, &beta, &gamma, &delta);
    int64_t x4 = dstX >> subX, y4 = dstY >> subY;
    int ix4 = (int)(x4 >> IP_WARPEDMODEL_PREC_BITS), sx4 = (int)(x4 & ((1 << IP_WARPEDMODEL_PREC_BITS) - 1));
    int iy4 = (int)(y4 >> IP_WARPEDMODEL_PREC_BITS), sy4 = (int)(y4 & ((1 << IP_WARPEDMODEL_PREC_BITS) - 1));
    int32_t mid[15][8];
    for (int i1 = -7; i1 < 8; i1++) {
        const pel* row = src + (size_t)Clip3(0, lastY, iy4 + i1) * stride;
        for (int i2 = -4; i2 < 4; i2++) {
            int sx = sx4 + alpha * i2 + beta * i1;
            int offs = Round2(sx, IP_WARPEDDIFF_PREC_BITS) + IP_WARPEDPIXEL_PREC_SHIFTS;
            int s = 0;
            for (int i3 = 0; i3 < 8; i3++) s += Warped_Filters[offs][i3] * row[Clip3(0, lastX, ix4 + i2 - 3 + i3)];
            mid[i1 + 7][i2 + 4] = Round2(s, ip_round0);
        }
    }
    int lim1 = Min(4, h - i8 * 8 - 4), lim2 = Min(4, w - j8 * 8 - 4);
    for (int i1 = -4; i1 < lim1; i1++)
        for (int i2 = -4; i2 < lim2; i2++) {
            int sy = sy4 + gamma * i2 + delta * i1;
            int offs = Round2(sy, IP_WARPEDDIFF_PREC_BITS) + IP_WARPEDPIXEL_PREC_SHIFTS;
            int s = 0;
            for (int i3 = 0; i3 < 8; i3++) s += Warped_Filters[offs][i3] * mid[i1 + i3 + 4][i2 + 4];
            pred[(i8 * 8 + i1 + 4) * w + j8 * 8 + i2 + 4] = Round2(s, ip_round1);
        }
}

/* ---------- Distanzgewichte (7.11.3.15) ---------- */
static void ip_distance_weights(struct av1_ctx* c, const struct av1_mi* mi) {
    int dist[2];
    for (int l = 0; l < 2; l++) {
        int h = c->OrderHints[mi->ref[l]];
        dist[l] = Clip3(0, MAX_FRAME_DISTANCE, Abs(get_relative_dist(c, h, c->OrderHint)));
    }
    int d0 = dist[1], d1 = dist[0];
    int order = d0 <= d1;
    if (d0 == 0 || d1 == 0) {
        ip_fwd = Quant_Dist_Lookup[3][order]; ip_bck = Quant_Dist_Lookup[3][1 - order];
    } else {
        int i;
        for (i = 0; i < 3; i++) {
            int c0 = Quant_Dist_Weight[i][order], c1 = Quant_Dist_Weight[i][1 - order];
            if (order) { if (d0 * c0 > d1 * c1) break; }
            else { if (d0 * c0 < d1 * c1) break; }
        }
        ip_fwd = Quant_Dist_Lookup[i][order]; ip_bck = Quant_Dist_Lookup[i][1 - order];
    }
}

/* ---------- OBMC (7.11.3.9/10) ---------- */
static const uint8_t* ip_obmc_mask(int len) {
    return len == 2 ? Obmc_Mask_2 : len == 4 ? Obmc_Mask_4 : len == 8 ? Obmc_Mask_8 : len == 16 ? Obmc_Mask_16 : Obmc_Mask_32;
}

static void ip_predict_overlap(struct av1_ctx* c, int plane, int candRow, int candCol, int x4, int y4, int predW, int predH,
                               int pass, const uint8_t* mask) {
    const struct av1_mi* mi = miat(c, candRow, candCol);
    int subX = plane ? c->seq.subsampling_x : 0, subY = plane ? c->seq.subsampling_y : 0;
    const struct av1_ref* rf = c->ref[c->ref_frame_idx[mi->ref[0] - LAST_FRAME]];
    int mv[2] = { mi->mv[0][0], mi->mv[0][1] };
    int predX = (x4 * 4) >> subX, predY = (y4 * 4) >> subY;
    struct ip_dim d = { rf->FrameWidth, rf->FrameHeight, rf->UpscaledWidth };
    int sx, sy, stx, sty;
    ip_mv_scale(c, plane, &d, predX, predY, mv, &sx, &sy, &stx, &sty);
    int lastX = ((rf->UpscaledWidth + subX) >> subX) - 1, lastY = ((rf->FrameHeight + subY) >> subY) - 1;
    ip_block_inter(c, plane, &rf->pic, lastX, lastY, sx, sy, stx, sty, predW, predH, mi->interp[0], mi->interp[1], ip_obmc);
    int mx = (1 << c->seq.BitDepth) - 1;
    pel* dst = c->CurrFrame.p[plane]; int ds = c->CurrFrame.stride[plane];
    for (int i = 0; i < predH; i++)
        for (int j = 0; j < predW; j++) {
            int o = Clip3(0, mx, ip_obmc[i * predW + j]);
            int m = pass == 0 ? mask[i] : mask[j];
            pel* q = dst + (size_t)(predY + i) * ds + predX + j;
            *q = (pel)Round2(m * *q + (64 - m) * o, 6);
        }
}

static void ip_overlapped_mc(struct av1_ctx* c, int plane, int w, int h) {
    int subX = plane ? c->seq.subsampling_x : 0, subY = plane ? c->seq.subsampling_y : 0;
    if (c->AvailU) {
        if (get_plane_residual_size(c, c->MiSize, plane) >= BLOCK_8X8) {
            int w4 = BW4(c->MiSize), x4 = c->MiCol, y4 = c->MiRow, nCount = 0;
            int nLimit = Min(4, Mi_Width_Log2[c->MiSize]);
            while (nCount < nLimit && x4 < Min(c->MiCols, c->MiCol + w4)) {
                int candRow = c->MiRow - 1, candCol = x4 | 1;
                const struct av1_mi* cm = miat(c, candRow, candCol);
                int step4 = Clip3(2, 16, BW4(cm->MiSize));
                if (cm->ref[0] > INTRA_FRAME) {
                    nCount++;
                    int predW = Min(w, (step4 * MI_SIZE) >> subX);
                    int predH = Min(h >> 1, 32 >> subY);
                    ip_predict_overlap(c, plane, candRow, candCol, x4, y4, predW, predH, 0, ip_obmc_mask(predH));
                }
                x4 += step4;
            }
        }
    }
    if (c->AvailL) {
        int h4 = BH4(c->MiSize), x4 = c->MiCol, y4 = c->MiRow, nCount = 0;
        int nLimit = Min(4, Mi_Height_Log2[c->MiSize]);
        while (nCount < nLimit && y4 < Min(c->MiRows, c->MiRow + h4)) {
            int candCol = c->MiCol - 1, candRow = y4 | 1;
            const struct av1_mi* cm = miat(c, candRow, candCol);
            int step4 = Clip3(2, 16, BH4(cm->MiSize));
            if (cm->ref[0] > INTRA_FRAME) {
                nCount++;
                int predW = Min(w >> 1, 32 >> subX);
                int predH = Min(h, (step4 * MI_SIZE) >> subY);
                ip_predict_overlap(c, plane, candRow, candCol, x4, y4, predW, predH, 1, ip_obmc_mask(predW));
            }
            y4 += step4;
        }
    }
}

/* ---------- Hauptfunktion (7.11.3.1) ---------- */
static void predict_inter(struct av1_ctx* c, int plane, int baseX, int baseY, int w, int h, int candRow, int candCol) {
    const struct av1_mi* mi = miat(c, candRow, candCol);
    int isCompound = mi->ref[1] > INTRA_FRAME;
    int bd = c->seq.BitDepth;
    ip_round0 = 3; ip_round1 = isCompound ? 7 : 11;
    if (bd == 12) ip_round0 += 2;
    if (bd == 12 && !isCompound) ip_round1 -= 2;
    ip_post = 2 * 7 - (ip_round0 + ip_round1);
    int subX = plane ? c->seq.subsampling_x : 0, subY = plane ? c->seq.subsampling_y : 0;

    if (plane == 0 && c->motion_mode == LOCALWARP) {
        ip_warp_estimation(c);
        if (c->LocalValid) { int a, b, g, d; c->LocalValid = ip_setup_shear((const int32_t*)c->LocalWarpParams, &a, &b, &g, &d); }
    }
    for (int refList = 0; refList < 1 + isCompound; refList++) {
        int refFrame = mi->ref[refList];
        int globalValid = 0;
        int isGlobalMode = c->YMode == GLOBALMV || c->YMode == GLOBAL_GLOBALMV;
        if (!c->use_intrabc && isGlobalMode && c->GmType[refFrame] > TRANSLATION) {
            int a, b, g, d;
            globalValid = ip_setup_shear(c->gm_params[refFrame], &a, &b, &g, &d);
        }
        int useWarp = 0;
        if (w < 8 || h < 8) useWarp = 0;
        else if (c->force_integer_mv) useWarp = 0;
        else if (c->motion_mode == LOCALWARP && c->LocalValid) useWarp = 1;
        else if (!c->use_intrabc && isGlobalMode && c->GmType[refFrame] > TRANSLATION && !is_scaled(c, refFrame) && globalValid) useWarp = 2;
        int mv[2] = { mi->mv[refList][0], mi->mv[refList][1] };
        struct ip_dim d;
        const struct av1_pic* refpic; int lastX, lastY;
        if (!c->use_intrabc) {
            const struct av1_ref* rf = c->ref[c->ref_frame_idx[refFrame - LAST_FRAME]];
            d.refW = rf->FrameWidth; d.refH = rf->FrameHeight; d.upW = rf->UpscaledWidth;
            refpic = &rf->pic;
            lastX = ((rf->UpscaledWidth + subX) >> subX) - 1; lastY = ((rf->FrameHeight + subY) >> subY) - 1;
        } else {
            d.refW = c->FrameWidth; d.refH = c->FrameHeight; d.upW = c->UpscaledWidth;
            refpic = &c->CurrFrame;
            lastX = ((c->MiCols * MI_SIZE + subX) >> subX) - 1; lastY = ((c->MiRows * MI_SIZE + subY) >> subY) - 1;
        }
        int sx, sy, stx, sty;
        ip_mv_scale(c, plane, &d, baseX, baseY, mv, &sx, &sy, &stx, &sty);
        if (useWarp) {
            const int32_t* wp = useWarp == 1 ? (const int32_t*)c->LocalWarpParams : c->gm_params[refFrame];
            for (int i8 = 0; i8 <= ((h - 1) >> 3); i8++)
                for (int j8 = 0; j8 <= ((w - 1) >> 3); j8++)
                    ip_block_warp(c, wp, plane, refpic, lastX, lastY, baseX, baseY, i8, j8, w, h, ip_preds[refList]);
        } else {
            ip_block_inter(c, plane, refpic, lastX, lastY, sx, sy, stx, sty, w, h, mi->interp[0], mi->interp[1], ip_preds[refList]);
        }
    }

    /* Maske */
    if (c->compound_type == COMPOUND_WEDGE && plane == 0) {
        ip_wedge_init();
        const uint8_t* wm = ip_wedge + ip_wedge_off[c->MiSize] + (c->wedge_sign * 16 + c->wedge_index) * w * h;
        for (int i = 0; i < h; i++) for (int j = 0; j < w; j++) ip_mask[i * 128 + j] = wm[i * w + j];
    } else if (c->compound_type == COMPOUND_INTRA) {
        int sizeScale = 128 / Max(h, w);
        for (int i = 0; i < h; i++)
            for (int j = 0; j < w; j++) {
                int v;
                if (c->interintra_mode == II_V_PRED) v = Ii_Weights_1d[i * sizeScale];
                else if (c->interintra_mode == II_H_PRED) v = Ii_Weights_1d[j * sizeScale];
                else if (c->interintra_mode == II_SMOOTH_PRED) v = Ii_Weights_1d[Min(i, j) * sizeScale];
                else v = 32;
                ip_mask[i * 128 + j] = (uint8_t)v;
            }
    } else if (c->compound_type == COMPOUND_DIFFWTD && plane == 0) {
        for (int i = 0; i < h; i++)
            for (int j = 0; j < w; j++) {
                int diff = Abs(ip_preds[0][i * w + j] - ip_preds[1][i * w + j]);
                diff = Round2(diff, (bd - 8) + ip_post);
                int m = Clip3(0, 64, 38 + diff / 16);
                ip_mask[i * 128 + j] = (uint8_t)(c->mask_type ? 64 - m : m);
            }
    }
    if (c->compound_type == COMPOUND_DISTANCE) ip_distance_weights(c, mi);

    pel* dst = c->CurrFrame.p[plane] + (size_t)baseY * c->CurrFrame.stride[plane] + baseX;
    int ds = c->CurrFrame.stride[plane];
    int mx = (1 << bd) - 1;
    if (!isCompound && !c->IsInterIntra) {
        for (int i = 0; i < h; i++)
            for (int j = 0; j < w; j++) dst[(size_t)i * ds + j] = (pel)Clip3(0, mx, ip_preds[0][i * w + j]);
    } else if (c->compound_type == COMPOUND_AVERAGE) {
        for (int i = 0; i < h; i++)
            for (int j = 0; j < w; j++)
                dst[(size_t)i * ds + j] = (pel)Clip3(0, mx, Round2(ip_preds[0][i * w + j] + ip_preds[1][i * w + j], 1 + ip_post));
    } else if (c->compound_type == COMPOUND_DISTANCE) {
        for (int i = 0; i < h; i++)
            for (int j = 0; j < w; j++)
                dst[(size_t)i * ds + j] = (pel)Clip3(0, mx, Round2(ip_fwd * ip_preds[0][i * w + j] + ip_bck * ip_preds[1][i * w + j], 4 + ip_post));
    } else {
        /* Maskenmischung (7.11.3.14) */
        int ii = c->interintra;
        for (int y = 0; y < h; y++)
            for (int x = 0; x < w; x++) {
                int m;
                if ((!subX && !subY) || (ii && !c->wedge_interintra)) m = ip_mask[y * 128 + x];
                else if (subX && !subY) m = Round2(ip_mask[y * 128 + 2 * x] + ip_mask[y * 128 + 2 * x + 1], 1);
                else m = Round2(ip_mask[2 * y * 128 + 2 * x] + ip_mask[2 * y * 128 + 2 * x + 1] +
                                ip_mask[(2 * y + 1) * 128 + 2 * x] + ip_mask[(2 * y + 1) * 128 + 2 * x + 1], 2);
                pel* q = dst + (size_t)y * ds + x;
                if (ii) {
                    int p0 = Clip3(0, mx, Round2(ip_preds[0][y * w + x], ip_post));
                    *q = (pel)Round2(m * *q + (64 - m) * p0, 6);
                } else {
                    *q = (pel)Clip3(0, mx, Round2(m * ip_preds[0][y * w + x] + (64 - m) * ip_preds[1][y * w + x], 6 + ip_post));
                }
            }
    }
    if (c->motion_mode == OBMC) ip_overlapped_mc(c, plane, w, h);
#ifdef AV1_BLKDBG
    if (plane == 0 && baseX == 0 && baseY == 0) { fprintf(stderr, "PRED w=%d h=%d:", w, h); for (int j = 0; j < 8; j++) fprintf(stderr, " %d", dst[2 * ds + j]); fprintf(stderr, "\n"); }
#endif
}
