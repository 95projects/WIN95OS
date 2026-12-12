/* SPDX-License-Identifier: MPL-2.0
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
/* AV1 Nachfilter: Deblocking (7.14), CDEF (7.15), Super-Aufloesung (7.16), Loop-Restoration (7.17). Integer-only. */

#define PF_MAX_LF 63
#define PF_FILTER_BITS 7
#define PF_SGR_RST 4
#define PF_SGR_PRJ 7
#define PF_SGR_MTABLE 20
#define PF_SGR_SGR 8
#define PF_SGR_RECIP 12

/* ---------------- Deblocking ---------------- */
static int pf_lf_level(const struct av1_ctx* c, const struct av1_mi* m, int plane, int pass) {
    int segment = m->segment_id, ref = m->ref[0], mode = m->YMode;
    int modeType = (mode >= NEARESTMV && mode != GLOBALMV && mode != GLOBAL_GLOBALMV) ? 1 : 0;
    int i = plane == 0 ? pass : plane + 1;
    int deltaLF = c->delta_lf_multi ? m->delta_lf[i] : m->delta_lf[0];
    int lvl = Clip3(0, PF_MAX_LF, deltaLF + c->loop_filter_level[i]);
    int feature = SEG_LVL_ALT_LF_Y_V + i;
    if (c->segmentation_enabled && c->FeatureEnabled[segment][feature]) lvl = Clip3(0, PF_MAX_LF, c->FeatureData[segment][feature] + lvl);
    if (c->loop_filter_delta_enabled) {
        int nShift = lvl >> 5;
        if (ref == INTRA_FRAME) lvl += c->loop_filter_ref_deltas[INTRA_FRAME] * (1 << nShift);
        else lvl += c->loop_filter_ref_deltas[ref] * (1 << nShift) + c->loop_filter_mode_deltas[modeType] * (1 << nShift);
        lvl = Clip3(0, PF_MAX_LF, lvl);
    }
    return lvl;
}

static void pf_lf_sample(pel* q, ptrdiff_t st, int plane, int limit, int blimit, int thresh, int filterSize, int bd) {
    int q0 = q[0], q1 = q[st], p0 = q[-st], p1 = q[-2 * st];
    int sh = bd - 8;
    int hev = (Abs(p1 - p0) > (thresh << sh)) | (Abs(q1 - q0) > (thresh << sh));
    int filterLen = filterSize == 4 ? 4 : plane ? 6 : filterSize == 8 ? 8 : 16;
    int limitBd = limit << sh, blimitBd = blimit << sh;
    int q2 = 0, q3 = 0, p2 = 0, p3 = 0;
    if (filterLen >= 6) { q2 = q[2 * st]; p2 = q[-3 * st]; }
    if (filterLen >= 8) { q3 = q[3 * st]; p3 = q[-4 * st]; }
    int mask = (Abs(p1 - p0) > limitBd) | (Abs(q1 - q0) > limitBd) | (Abs(p0 - q0) * 2 + Abs(p1 - q1) / 2 > blimitBd);
    if (filterLen >= 6) mask |= (Abs(p2 - p1) > limitBd) | (Abs(q2 - q1) > limitBd);
    if (filterLen >= 8) mask |= (Abs(p3 - p2) > limitBd) | (Abs(q3 - q2) > limitBd);
    if (mask) return;
    int one = 1 << sh, flat = 0, flat2 = 0;
    if (filterSize >= 8) {
        int m = (Abs(p1 - p0) > one) | (Abs(q1 - q0) > one) | (Abs(p2 - p0) > one) | (Abs(q2 - q0) > one);
        if (filterLen >= 8) m |= (Abs(p3 - p0) > one) | (Abs(q3 - q0) > one);
        flat = m == 0;
    }
    if (filterSize >= 16) {
        int q4 = q[4 * st], q5 = q[5 * st], q6 = q[6 * st], p4 = q[-5 * st], p5 = q[-6 * st], p6 = q[-7 * st];
        int m = (Abs(p6 - p0) > one) | (Abs(q6 - q0) > one) | (Abs(p5 - p0) > one) | (Abs(q5 - q0) > one) | (Abs(p4 - p0) > one) | (Abs(q4 - q0) > one);
        flat2 = m == 0;
    }
    if (filterSize == 4 || !flat) {
        int lo = -(1 << (bd - 1)), hi = (1 << (bd - 1)) - 1, off = 0x80 << sh;
        int ps1 = p1 - off, ps0 = p0 - off, qs0 = q0 - off, qs1 = q1 - off;
        int f = hev ? Clip3(lo, hi, ps1 - qs1) : 0;
        f = Clip3(lo, hi, f + 3 * (qs0 - ps0));
        int f1 = Clip3(lo, hi, f + 4) >> 3, f2 = Clip3(lo, hi, f + 3) >> 3;
        q[0] = (pel)(Clip3(lo, hi, qs0 - f1) + off);
        q[-st] = (pel)(Clip3(lo, hi, ps0 + f2) + off);
        if (!hev) {
            f = Round2(f1, 1);
            q[st] = (pel)(Clip3(lo, hi, qs1 - f) + off);
            q[-2 * st] = (pel)(Clip3(lo, hi, ps1 + f) + off);
        }
        return;
    }
    int log2Size = (filterSize == 8 || !flat2) ? 3 : 4;
    int n = log2Size == 4 ? 6 : plane == 0 ? 3 : 2;
    int n2 = (log2Size == 3 && plane == 0) ? 0 : 1;
    int v[16], F[12];
    for (int k = -(n + 1); k <= n; k++) v[k + 7] = q[k * st];
    for (int i = -n; i < n; i++) {
        int t = 0;
        for (int j = -n; j <= n; j++) {
            int p = Clip3(-(n + 1), n, i + j);
            int tap = Abs(j) <= n2 ? 2 : 1;
            t += v[p + 7] * tap;
        }
        F[i + n] = Round2(t, log2Size);
    }
    for (int i = -n; i < n; i++) q[i * st] = (pel)F[i + n];
}

static void pf_loop_filter(struct av1_ctx* c) {
    const struct av1_seq* S = &c->seq;
    int bd = S->BitDepth;
    for (int plane = 0; plane < S->NumPlanes; plane++) {
        if (plane && !c->loop_filter_level[1 + plane]) continue;
        int subX = plane ? S->subsampling_x : 0, subY = plane ? S->subsampling_y : 0;
        pel* base = c->CurrFrame.p[plane]; ptrdiff_t stride = c->CurrFrame.stride[plane];
        const uint8_t* lf = c->lf_txsz[plane];
        for (int pass = 0; pass < 2; pass++) {
            int rowStep = plane == 0 ? 1 : (1 << subY), colStep = plane == 0 ? 1 : (1 << subX);
            int dx = pass == 0 ? 1 : 0, dy = 1 - dx;
            for (int row0 = 0; row0 < c->MiRows; row0 += rowStep)
                for (int col0 = 0; col0 < c->MiCols; col0 += colStep) {
                    int x = col0 * MI_SIZE, y = row0 * MI_SIZE;
                    if (x >= c->FrameWidth || y >= c->FrameHeight) continue;
                    if (pass == 0 && x == 0) continue;
                    if (pass == 1 && y == 0) continue;
                    int row = row0 | subY, col = col0 | subX;
                    int xP = x >> subX, yP = y >> subY;
                    int prevRow = row - (dy << subY), prevCol = col - (dx << subX);
                    const struct av1_mi* m = miat(c, row, col);
                    int txSz = lf[(size_t)(row >> subY) * c->mi_stride + (col >> subX)];
                    int planeSize = get_plane_residual_size(c, m->MiSize, plane);
                    int isIntra = m->ref[0] <= INTRA_FRAME;
                    int prevTxSz = lf[(size_t)(prevRow >> subY) * c->mi_stride + (prevCol >> subX)];
                    int isBlockEdge = pass == 0 ? (xP % BLKW(planeSize)) == 0 : (yP % BLKH(planeSize)) == 0;
                    int isTxEdge = pass == 0 ? (xP % Tx_Width[txSz]) == 0 : (yP % Tx_Height[txSz]) == 0;
                    if (!isTxEdge) continue;
                    if (!(isBlockEdge || !m->skip || isIntra)) continue;
                    int baseSize = pass == 0 ? Min(Tx_Width[prevTxSz], Tx_Width[txSz]) : Min(Tx_Height[prevTxSz], Tx_Height[txSz]);
                    int filterSize = plane == 0 ? Min(16, baseSize) : Min(8, baseSize);
                    int lvl = pf_lf_level(c, m, plane, pass);
                    if (lvl == 0) lvl = pf_lf_level(c, miat(c, prevRow, prevCol), plane, pass);
                    if (lvl == 0) continue;
                    int shift = c->loop_filter_sharpness > 4 ? 2 : c->loop_filter_sharpness > 0 ? 1 : 0;
                    int limit = c->loop_filter_sharpness > 0 ? Clip3(1, 9 - c->loop_filter_sharpness, lvl >> shift) : Max(1, lvl >> shift);
                    int blimit = 2 * (lvl + 2) + limit, thresh = lvl >> 4;
                    ptrdiff_t st = pass == 0 ? 1 : stride;
                    ptrdiff_t along = pass == 0 ? stride : 1;
                    pel* q = base + (size_t)yP * stride + xP;
                    for (int i = 0; i < MI_SIZE; i++) pf_lf_sample(q + i * along, st, plane, limit, blimit, thresh, filterSize, bd);
                }
        }
    }
}

/* ---------------- CDEF ---------------- */
static inline int pf_constrain(int diff, int threshold, int adj) {
    if (!threshold) return 0;
    int ad = Abs(diff);
    int v = Clip3(0, ad, threshold - (ad >> adj));
    return diff < 0 ? -v : v;
}

static void pf_cdef_dir(const struct av1_ctx* c, int r, int cc, int* yDir, int* var) {
    int cost[8] = {0}, partial[8][15];
    memset(partial, 0, sizeof partial);
    int bd = c->seq.BitDepth, x0 = cc << 2, y0 = r << 2;
    const pel* s = c->CurrFrame.p[0]; int st = c->CurrFrame.stride[0];
    for (int i = 0; i < 8; i++)
        for (int j = 0; j < 8; j++) {
            int x = (s[(size_t)(y0 + i) * st + x0 + j] >> (bd - 8)) - 128;
            partial[0][i + j] += x; partial[1][i + j / 2] += x; partial[2][i] += x; partial[3][3 + i - j / 2] += x;
            partial[4][7 + i - j] += x; partial[5][3 - i / 2 + j] += x; partial[6][j] += x; partial[7][i / 2 + j] += x;
        }
    for (int i = 0; i < 8; i++) { cost[2] += partial[2][i] * partial[2][i]; cost[6] += partial[6][i] * partial[6][i]; }
    cost[2] *= Div_Table[8]; cost[6] *= Div_Table[8];
    for (int i = 0; i < 7; i++) {
        cost[0] += (partial[0][i] * partial[0][i] + partial[0][14 - i] * partial[0][14 - i]) * Div_Table[i + 1];
        cost[4] += (partial[4][i] * partial[4][i] + partial[4][14 - i] * partial[4][14 - i]) * Div_Table[i + 1];
    }
    cost[0] += partial[0][7] * partial[0][7] * Div_Table[8];
    cost[4] += partial[4][7] * partial[4][7] * Div_Table[8];
    for (int i = 1; i < 8; i += 2) {
        for (int j = 0; j < 5; j++) cost[i] += partial[i][3 + j] * partial[i][3 + j];
        cost[i] *= Div_Table[8];
        for (int j = 0; j < 3; j++) cost[i] += (partial[i][j] * partial[i][j] + partial[i][10 - j] * partial[i][10 - j]) * Div_Table[2 * j + 2];
    }
    int best = 0, d = 0;
    for (int i = 0; i < 8; i++) if (cost[i] > best) { best = cost[i]; d = i; }
    *yDir = d; *var = (best - cost[(d + 4) & 7]) >> 10;
}

static void pf_cdef_filter(const struct av1_ctx* c, struct av1_pic* dst, int plane, int r, int cc, int priStr, int secStr, int damping, int dir) {
    int cs = c->seq.BitDepth - 8;
    int subX = plane ? c->seq.subsampling_x : 0, subY = plane ? c->seq.subsampling_y : 0;
    int x0 = (cc * MI_SIZE) >> subX, y0 = (r * MI_SIZE) >> subY, w = 8 >> subX, h = 8 >> subY;
    const pel* s = c->CurrFrame.p[plane]; int st = c->CurrFrame.stride[plane];
    pel* d = dst->p[plane]; int dst_st = dst->stride[plane];
    int maxX = (c->MiCols * MI_SIZE) >> subX, maxY = (c->MiRows * MI_SIZE) >> subY;
    int priTap = (priStr >> cs) & 1;
    int priAdj = priStr ? Max(0, damping - FloorLog2((uint32_t)priStr)) : 0, secAdj = secStr ? Max(0, damping - FloorLog2((uint32_t)secStr)) : 0;
    for (int i = 0; i < h; i++)
        for (int j = 0; j < w; j++) {
            int sum = 0, x = s[(size_t)(y0 + i) * st + x0 + j], mx = x, mn = x;
            for (int k = 0; k < 2; k++)
                for (int sign = -1; sign <= 1; sign += 2) {
                    int yy = y0 + i + sign * Cdef_Directions[dir][k][0], xx = x0 + j + sign * Cdef_Directions[dir][k][1];
                    if (yy >= 0 && yy < maxY && xx >= 0 && xx < maxX) {
                        int p = s[(size_t)yy * st + xx];
                        sum += Cdef_Pri_Taps[priTap][k] * pf_constrain(p - x, priStr, priAdj);
                        mx = Max(p, mx); mn = Min(p, mn);
                    }
                    for (int dirOff = -2; dirOff <= 2; dirOff += 4) {
                        int d2 = (dir + dirOff) & 7;
                        yy = y0 + i + sign * Cdef_Directions[d2][k][0]; xx = x0 + j + sign * Cdef_Directions[d2][k][1];
                        if (yy >= 0 && yy < maxY && xx >= 0 && xx < maxX) {
                            int p = s[(size_t)yy * st + xx];
                            sum += Cdef_Sec_Taps[priTap][k] * pf_constrain(p - x, secStr, secAdj);
                            mx = Max(p, mx); mn = Min(p, mn);
                        }
                    }
                }
            d[(size_t)(y0 + i) * dst_st + x0 + j] = (pel)Clip3(mn, mx, x + ((8 + sum - (sum < 0)) >> 4));
        }
}

static int pf_cdef_needed(const struct av1_ctx* c) {
    if (!c->seq.enable_cdef || c->CodedLossless || c->allow_intrabc) return 0;
    for (int i = 0; i < (1 << c->cdef_bits); i++)
        if (c->cdef_y_pri_strength[i] || c->cdef_y_sec_strength[i] || c->cdef_uv_pri_strength[i] || c->cdef_uv_sec_strength[i]) return 1;
    return 0;
}

/* Kopie des Bereichs MiCols*4 x MiRows*4 */
static void pf_copy_mi_area(const struct av1_ctx* c, struct av1_pic* dst, const struct av1_pic* src) {
    for (int pl = 0; pl < src->nplanes; pl++) {
        int sx = pl ? c->seq.subsampling_x : 0, sy = pl ? c->seq.subsampling_y : 0;
        int cw = (c->MiCols * MI_SIZE) >> sx, ch = (c->MiRows * MI_SIZE) >> sy;
        for (int y = 0; y < ch; y++) memcpy(dst->p[pl] + (size_t)y * dst->stride[pl], src->p[pl] + (size_t)y * src->stride[pl], (size_t)cw * sizeof(pel));
    }
}

static void pf_cdef(struct av1_ctx* c, struct av1_pic* dst) {
    const struct av1_seq* S = &c->seq;
    int cs = S->BitDepth - 8;
    for (int r = 0; r < c->MiRows; r += 2)
        for (int cc = 0; cc < c->MiCols; cc += 2) {
            int idx = c->cdef_idx[(r >> 4) * c->cdef_stride + (cc >> 4)];
            if (idx == -1) continue;
            int skip = miat(c, r, cc)->skip && miat(c, r + 1, cc)->skip && miat(c, r, cc + 1)->skip && miat(c, r + 1, cc + 1)->skip;
            if (skip) continue;
            int yDir, var;
            pf_cdef_dir(c, r, cc, &yDir, &var);
            int priStr = c->cdef_y_pri_strength[idx] << cs, secStr = c->cdef_y_sec_strength[idx] << cs;
            int dir = priStr == 0 ? 0 : yDir;
            int varStr = (var >> 6) ? Min(FloorLog2((uint32_t)(var >> 6)), 12) : 0;
            priStr = var ? (priStr * (4 + varStr) + 8) >> 4 : 0;
            int damping = c->cdef_damping + cs;
            pf_cdef_filter(c, dst, 0, r, cc, priStr, secStr, damping, dir);
            if (S->NumPlanes == 1) continue;
            priStr = c->cdef_uv_pri_strength[idx] << cs; secStr = c->cdef_uv_sec_strength[idx] << cs;
            dir = priStr == 0 ? 0 : Cdef_Uv_Dir[S->subsampling_x][S->subsampling_y][yDir];
            damping = c->cdef_damping + cs - 1;
            pf_cdef_filter(c, dst, 1, r, cc, priStr, secStr, damping, dir);
            pf_cdef_filter(c, dst, 2, r, cc, priStr, secStr, damping, dir);
        }
}

/* ---------------- Super-Aufloesung ---------------- */
static void pf_upscale(const struct av1_ctx* c, const struct av1_pic* src, struct av1_pic* dst) {
    const struct av1_seq* S = &c->seq;
    int mx = (1 << S->BitDepth) - 1;
    for (int plane = 0; plane < S->NumPlanes; plane++) {
        int subX = plane ? S->subsampling_x : 0, subY = plane ? S->subsampling_y : 0;
        int downW = Round2(c->FrameWidth, subX), upW = Round2(c->UpscaledWidth, subX), planeH = Round2(c->FrameHeight, subY);
        int stepX = ((downW << 14) + (upW / 2)) / upW;
        int err = upW * stepX - (downW << 14);
        int initial = (-((upW - downW) << 13) + upW / 2) / upW + (1 << 7) - err / 2;
        initial &= (1 << 14) - 1;
        int miW = c->MiCols >> subX, maxX = miW * MI_SIZE - 1;
        for (int y = 0; y < planeH; y++) {
            const pel* s = src->p[plane] + (size_t)y * src->stride[plane];
            pel* d = dst->p[plane] + (size_t)y * dst->stride[plane];
            for (int x = 0; x < upW; x++) {
                int srcX = -(1 << 14) + initial + x * stepX;
                int px = srcX >> 14, sub = (srcX & ((1 << 14) - 1)) >> 8;
                int sum = 0;
                for (int k = 0; k < 8; k++) sum += s[Clip3(0, maxX, px + k - 3)] * Upscale_Filter[sub][k];
                d[x] = (pel)Clip3(0, mx, Round2(sum, PF_FILTER_BITS));
            }
        }
    }
}

/* ---------------- Loop-Restoration ---------------- */
static pel pf_src[(64 + 6) * (64 + 6)];
static int32_t pf_mid[(64 + 6) * 64];
static int32_t pf_A[(64 + 2) * (64 + 2)], pf_B[(64 + 2) * (64 + 2)];
static int32_t pf_flt[2][64 * 64];

static void pf_wiener(const struct av1_ctx* c, const struct av1_lrunit* u, int w, int h, pel* out, int ostride) {
    int bd = c->seq.BitDepth;
    int r0 = bd == 12 ? 5 : 3, r1 = bd == 12 ? 9 : 11;
    int vf[7], hf[7];
    vf[3] = hf[3] = 128;
    for (int i = 0; i < 3; i++) {
        vf[i] = vf[6 - i] = u->wiener[0][i]; vf[3] -= 2 * u->wiener[0][i];
        hf[i] = hf[6 - i] = u->wiener[1][i]; hf[3] -= 2 * u->wiener[1][i];
    }
    int offset = 1 << (bd + PF_FILTER_BITS - r0 - 1), limit = (1 << (bd + 1 + PF_FILTER_BITS - r0)) - 1;
    int sw = w + 6, mx = (1 << bd) - 1;
    for (int r = 0; r < h + 6; r++)
        for (int cc = 0; cc < w; cc++) {
            int s = 0;
            const pel* p = pf_src + r * sw + cc;
            for (int t = 0; t < 7; t++) s += hf[t] * p[t];
            pf_mid[r * 64 + cc] = Clip3(-offset, limit - offset, Round2(s, r0));
        }
    for (int r = 0; r < h; r++)
        for (int cc = 0; cc < w; cc++) {
            int s = 0;
            for (int t = 0; t < 7; t++) s += vf[t] * pf_mid[(r + t) * 64 + cc];
            out[(size_t)r * ostride + cc] = (pel)Clip3(0, mx, Round2(s, r1));
        }
}

static void pf_box(const struct av1_ctx* c, int w, int h, int set, int pass, int32_t* F, const pel* cdefp, int cstride) {
    int bd = c->seq.BitDepth;
    int r = Sgr_Params[set][pass * 2], eps = Sgr_Params[set][pass * 2 + 1];
    int sw = w + 6;
    int n = (2 * r + 1) * (2 * r + 1);
    int n2e = n * n * eps;
    int s = ((1 << PF_SGR_MTABLE) + n2e / 2) / n2e;
    int oneOverN = ((1 << PF_SGR_RECIP) + (n / 2)) / n;
    int aw = w + 2;
    for (int i = -1; i < h + 1; i++) {
        if (pass == 0 && !(i & 1)) continue;
        for (int j = -1; j < w + 1; j++) {
            int64_t a = 0; int b = 0;
            for (int dy = -r; dy <= r; dy++) {
                const pel* p = pf_src + (i + dy + 3) * sw + (j + 3);
                for (int dx = -r; dx <= r; dx++) { int v = p[dx]; a += (int64_t)v * v; b += v; }
            }
            a = Round2_64(a, 2 * (bd - 8));
            int d = Round2(b, bd - 8);
            int64_t pp = a * n - (int64_t)d * d; if (pp < 0) pp = 0;
            int64_t z = Round2_64(pp * s, PF_SGR_MTABLE);
            int a2;
            if (z >= 255) a2 = 256; else if (z == 0) a2 = 1; else a2 = (int)(((z << PF_SGR_SGR) + (z / 2)) / (z + 1));
            int64_t b2 = (int64_t)((1 << PF_SGR_SGR) - a2) * b * oneOverN;
            pf_A[(i + 1) * aw + j + 1] = a2;
            pf_B[(i + 1) * aw + j + 1] = (int32_t)Round2_64(b2, PF_SGR_RECIP);
        }
    }
    for (int i = 0; i < h; i++) {
        int shift = (pass == 0 && (i & 1)) ? 4 : 5;
        for (int j = 0; j < w; j++) {
            int64_t a = 0, b = 0;
            for (int dy = -1; dy <= 1; dy++)
                for (int dx = -1; dx <= 1; dx++) {
                    int weight;
                    if (pass == 0) weight = ((i + dy) & 1) ? (dx == 0 ? 6 : 5) : 0;
                    else weight = (dx == 0 || dy == 0) ? 4 : 3;
                    if (!weight) continue;
                    a += weight * pf_A[(i + dy + 1) * aw + j + dx + 1];
                    b += weight * pf_B[(i + dy + 1) * aw + j + dx + 1];
                }
            int64_t v = a * cdefp[(size_t)i * cstride + j] + b;
            F[i * 64 + j] = (int32_t)Round2_64(v, PF_SGR_SGR + shift - PF_SGR_RST);
        }
    }
}

static void pf_sgr(const struct av1_ctx* c, const struct av1_lrunit* u, int w, int h, const pel* cdefp, int cstride, pel* out, int ostride) {
    int set = u->sgr_set, mx = (1 << c->seq.BitDepth) - 1;
    int r0 = Sgr_Params[set][0], r1 = Sgr_Params[set][2];
    if (r0) pf_box(c, w, h, set, 0, pf_flt[0], cdefp, cstride);
    if (r1) pf_box(c, w, h, set, 1, pf_flt[1], cdefp, cstride);
    int w0 = u->xqd[0], w1 = u->xqd[1], w2 = (1 << PF_SGR_PRJ) - w0 - w1;
    for (int i = 0; i < h; i++)
        for (int j = 0; j < w; j++) {
            int64_t uu = (int64_t)cdefp[(size_t)i * cstride + j] << PF_SGR_RST;
            int64_t v = w1 * uu;
            v += r0 ? (int64_t)w0 * pf_flt[0][i * 64 + j] : w0 * uu;
            v += r1 ? (int64_t)w2 * pf_flt[1][i * 64 + j] : w2 * uu;
            out[(size_t)i * ostride + j] = (pel)Clip3(0, mx, (int)Round2_64(v, PF_SGR_RST + PF_SGR_PRJ));
        }
}

/* up = UpscaledCurrFrame (entblockt, ohne CDEF), cdef = UpscaledCdefFrame, dst = LrFrame (bereits Kopie von cdef) */
static void pf_lr(struct av1_ctx* c, const struct av1_pic* up, const struct av1_pic* cdef, struct av1_pic* dst) {
    const struct av1_seq* S = &c->seq;
    for (int plane = 0; plane < S->NumPlanes; plane++) {
        if (c->FrameRestorationType[plane] == RESTORE_NONE) continue;
        int subX = plane ? S->subsampling_x : 0, subY = plane ? S->subsampling_y : 0;
        int unitSize = c->LoopRestorationSize[plane];
        int unitRows = c->lr_rows[plane], unitCols = c->lr_cols[plane];
        int planeEndX = Round2(c->UpscaledWidth, subX) - 1, planeEndY = Round2(c->FrameHeight, subY) - 1;
        for (int stripeNum = 0; ; stripeNum++) {
            int stripeStart = (-8 + stripeNum * 64) >> subY, stripeEnd = stripeStart + (64 >> subY) - 1;
            int y0 = Max(0, stripeStart), y1 = Min(planeEndY, stripeEnd);
            if (y0 > planeEndY) break;
            int h = y1 - y0 + 1;
            int lumaRow = Max(0, stripeNum * 64 - 8);
            int unitRow = Min(unitRows - 1, ((lumaRow + 8) >> subY) / unitSize);
            for (int x0 = 0; x0 <= planeEndX; x0 += 64) {
                int unitCol = Min(unitCols - 1, x0 / unitSize);
                const struct av1_lrunit* u = &c->lr[plane][unitRow * unitCols + unitCol];
                if (u->type == RESTORE_NONE) continue;
                /* Einheiten wechseln bei Vielfachen von unitSize (64 teilt unitSize) */
                int w = Min(64, planeEndX - x0 + 1);
                int sw = w + 6;
                for (int r = -3; r < h + 3; r++) {
                    int y = Clip3(0, planeEndY, y0 + r);
                    const struct av1_pic* sp;
                    if (y < stripeStart) { y = Max(stripeStart - 2, y); sp = up; }
                    else if (y > stripeEnd) { y = Min(stripeEnd + 2, y); sp = up; }
                    else sp = cdef;
                    const pel* row = sp->p[plane] + (size_t)y * sp->stride[plane];
                    for (int cc = -3; cc < w + 3; cc++) pf_src[(r + 3) * sw + cc + 3] = row[Clip3(0, planeEndX, x0 + cc)];
                }
                pel* out = dst->p[plane] + (size_t)y0 * dst->stride[plane] + x0;
                if (u->type == RESTORE_WIENER) pf_wiener(c, u, w, h, out, dst->stride[plane]);
                else pf_sgr(c, u, w, h, cdef->p[plane] + (size_t)y0 * cdef->stride[plane] + x0, cdef->stride[plane], out, dst->stride[plane]);
            }
        }
    }
}

/* ---------------- Ablauf (decode_frame_wrapup, Schritte 1-5) ---------------- */
#ifdef AV1_HOST
#include <stdlib.h>
static int pf_mask(void) { const char* e = getenv("AV1_MASK"); return e ? atoi(e) : 7; }
#else
#define pf_mask() 7
#endif
static void postfilter(struct av1_ctx* c) {
    const struct av1_seq* S = &c->seq;
    int fmask = pf_mask();
#ifdef AV1_BLKDBG
    fprintf(stderr, "FRAME type=%d show=%d fw=%d up=%d sr=%d denom=%d intra=%d refresh=%x\n", c->frame_type, c->show_frame, c->FrameWidth, c->UpscaledWidth, c->use_superres, c->SuperresDenom, c->FrameIsIntra, c->refresh_frame_flags);
#endif
    int np = S->NumPlanes, sx = S->subsampling_x, sy = S->subsampling_y;
    if ((fmask & 1) && (c->loop_filter_level[0] || c->loop_filter_level[1])) pf_loop_filter(c);
    struct av1_pic *A = &c->CurrFrame, *B = A, *UB, *UA, *fin;
    if ((fmask & 2) && pf_cdef_needed(c)) {
        if (pic_alloc(c, &c->CdefFrame, c->FrameWidth, c->FrameHeight, sx, sy, np)) { A1_ERR(c, AV1_F_SPEICHER, "Speicher (CDEF)"); goto fertig; }
        pf_copy_mi_area(c, &c->CdefFrame, A);
        pf_cdef(c, &c->CdefFrame);
        B = &c->CdefFrame;
    }
    UB = B; UA = A;
    if (c->use_superres) {
        if (pic_alloc(c, &c->UpCdef, c->UpscaledWidth, c->FrameHeight, sx, sy, np)) { A1_ERR(c, AV1_F_SPEICHER, "Speicher (Superres)"); goto fertig; }
        pf_upscale(c, B, &c->UpCdef); UB = &c->UpCdef;
        if ((fmask & 4) && c->UsesLr) {
            if (B == A) UA = UB;
            else {
                if (pic_alloc(c, &c->UpCurr, c->UpscaledWidth, c->FrameHeight, sx, sy, np)) { A1_ERR(c, AV1_F_SPEICHER, "Speicher (Superres)"); goto fertig; }
                pf_upscale(c, A, &c->UpCurr); UA = &c->UpCurr;
            }
        }
    }
    fin = UB;
    if ((fmask & 4) && c->UsesLr) {
        if (pic_alloc(c, &c->LrFrame, c->UpscaledWidth, c->FrameHeight, sx, sy, np)) { A1_ERR(c, AV1_F_SPEICHER, "Speicher (LR)"); goto fertig; }
        for (int pl = 0; pl < np; pl++)
            for (int y = 0; y < UB->h[pl]; y++)
                memcpy(c->LrFrame.p[pl] + (size_t)y * c->LrFrame.stride[pl], UB->p[pl] + (size_t)y * UB->stride[pl], (size_t)UB->w[pl] * sizeof(pel));
        pf_lr(c, UA, UB, &c->LrFrame);
        fin = &c->LrFrame;
    }
    c->cur->pic = *fin;
    memset(fin, 0, sizeof(*fin));
fertig:
    pic_free(c, &c->CurrFrame); pic_free(c, &c->CdefFrame); pic_free(c, &c->UpCdef); pic_free(c, &c->UpCurr); pic_free(c, &c->LrFrame);
}
