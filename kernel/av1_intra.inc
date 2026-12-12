/* SPDX-License-Identifier: MPL-2.0
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
/* Intra-Vorhersage, Palette, Chroma-aus-Luma (Spezifikation 7.11.2, 7.11.4, 7.11.5) */

static inline const uint8_t* sm_weights(int log2) {
    switch (log2) {
    case 2: return Sm_Weights_Tx_4x4;
    case 3: return Sm_Weights_Tx_8x8;
    case 4: return Sm_Weights_Tx_16x16;
    case 5: return Sm_Weights_Tx_32x32;
    default: return Sm_Weights_Tx_64x64;
    }
}

static int is_smooth_mi(const struct av1_ctx* c, int row, int col, int plane) {
    const struct av1_mi* m = miat(c, row, col);
    int mode;
    if (plane == 0) mode = m->YMode;
    else {
        if (m->ref[0] > INTRA_FRAME) return 0;
        mode = m->uv_mode;
    }
    return mode == SMOOTH_PRED || mode == SMOOTH_V_PRED || mode == SMOOTH_H_PRED;
}

static int get_filter_type(const struct av1_ctx* c, int plane) {
    int aboveSmooth = 0, leftSmooth = 0;
    int sx = c->seq.subsampling_x, sy = c->seq.subsampling_y;
    if (plane == 0 ? c->AvailU : c->AvailUChroma) {
        int r = c->MiRow - 1, col = c->MiCol;
        if (plane > 0) {
            if (sx && !(c->MiCol & 1)) col++;
            if (sy && (c->MiRow & 1)) r--;
        }
        aboveSmooth = is_smooth_mi(c, r, col, plane);
    }
    if (plane == 0 ? c->AvailL : c->AvailLChroma) {
        int r = c->MiRow, col = c->MiCol - 1;
        if (plane > 0) {
            if (sx && (c->MiCol & 1)) col--;
            if (sy && !(c->MiRow & 1)) r++;
        }
        leftSmooth = is_smooth_mi(c, r, col, plane);
    }
    return aboveSmooth || leftSmooth;
}

static int edge_filter_strength(int w, int h, int filterType, int delta) {
    int d = Abs(delta), blkWh = w + h, strength = 0;
    if (filterType == 0) {
        if (blkWh <= 8) { if (d >= 56) strength = 1; }
        else if (blkWh <= 12) { if (d >= 40) strength = 1; }
        else if (blkWh <= 16) { if (d >= 40) strength = 1; }
        else if (blkWh <= 24) { if (d >= 8) strength = 1; if (d >= 16) strength = 2; if (d >= 32) strength = 3; }
        else if (blkWh <= 32) { strength = 1; if (d >= 4) strength = 2; if (d >= 32) strength = 3; }
        else strength = 3;
    } else {
        if (blkWh <= 8) { if (d >= 40) strength = 1; if (d >= 64) strength = 2; }
        else if (blkWh <= 16) { if (d >= 20) strength = 1; if (d >= 48) strength = 2; }
        else if (blkWh <= 24) { if (d >= 4) strength = 3; }
        else strength = 3;
    }
    return strength;
}

static int edge_use_upsample(int w, int h, int filterType, int delta) {
    int d = Abs(delta), blkWh = w + h;
    if (d <= 0 || d >= 40) return 0;
    return filterType == 0 ? blkWh <= 16 : blkWh <= 8;
}

/* buf zeigt auf Element 0; gueltig sind -1 .. sz-2 */
static void edge_filter(int* buf, int sz, int strength) {
    if (!strength) return;
    int edge[160];
    for (int i = 0; i < sz; i++) edge[i] = buf[i - 1];
    for (int i = 1; i < sz; i++) {
        int s = 0;
        for (int j = 0; j < 5; j++) {
            int k = Clip3(0, sz - 1, i - 2 + j);
            s += Intra_Edge_Kernel[strength - 1][j] * edge[k];
        }
        buf[i - 1] = (s + 8) >> 4;
    }
}

static void edge_upsample(int* buf, int numPx, int maxv) {
    int dup[40];
    dup[0] = buf[-1];
    for (int i = -1; i < numPx; i++) dup[i + 2] = buf[i];
    dup[numPx + 2] = buf[numPx - 1];
    buf[-2] = dup[0];
    for (int i = 0; i < numPx; i++) {
        int s = -dup[i] + 9 * dup[i + 1] + 9 * dup[i + 2] - dup[i + 3];
        s = Clip3(0, maxv, Round2(s, 4));
        buf[2 * i - 1] = s;
        buf[2 * i] = dup[i + 2];
    }
}

static void predict_intra(struct av1_ctx* c, int plane, int x, int y, int haveLeft, int haveAbove, int haveAboveRt, int haveBelowLt, int mode, int log2W, int log2H) {
    const int bd = c->seq.BitDepth, maxv = (1 << bd) - 1;
    int w = 1 << log2W, h = 1 << log2H;
    int sx = plane > 0 ? c->seq.subsampling_x : 0, sy = plane > 0 ? c->seq.subsampling_y : 0;
    int maxX = ((c->MiCols * MI_SIZE) >> sx) - 1, maxY = ((c->MiRows * MI_SIZE) >> sy) - 1;
    pel* cf = c->CurrFrame.p[plane];
    int stride = c->CurrFrame.stride[plane];
    int aboveBuf[16 + 300], leftBuf[16 + 300];
    int* A = aboveBuf + 16;
    int* L = leftBuf + 16;
    int n = w + h;
    if (!haveAbove && haveLeft) { int v = cf[(size_t)y * stride + x - 1]; for (int i = 0; i < n; i++) A[i] = v; }
    else if (!haveAbove && !haveLeft) { int v = (1 << (bd - 1)) - 1; for (int i = 0; i < n; i++) A[i] = v; }
    else {
        int aboveLimit = Min(maxX, x + (haveAboveRt ? 2 * w : w) - 1);
        const pel* row = &cf[(size_t)(y - 1) * stride];
        for (int i = 0; i < n; i++) A[i] = row[Min(aboveLimit, x + i)];
    }
    if (!haveLeft && haveAbove) { int v = cf[(size_t)(y - 1) * stride + x]; for (int i = 0; i < n; i++) L[i] = v; }
    else if (!haveLeft && !haveAbove) { int v = (1 << (bd - 1)) + 1; for (int i = 0; i < n; i++) L[i] = v; }
    else {
        int leftLimit = Min(maxY, y + (haveBelowLt ? 2 * h : h) - 1);
        for (int i = 0; i < n; i++) L[i] = cf[(size_t)Min(leftLimit, y + i) * stride + x - 1];
    }
    if (haveAbove && haveLeft) A[-1] = cf[(size_t)(y - 1) * stride + x - 1];
    else if (haveAbove) A[-1] = cf[(size_t)(y - 1) * stride + x];
    else if (haveLeft) A[-1] = cf[(size_t)y * stride + x - 1];
    else A[-1] = 1 << (bd - 1);
    L[-1] = A[-1];

    pel* dst = &cf[(size_t)y * stride + x];
    if (plane == 0 && c->use_filter_intra) {
        int w4 = w >> 2, h2 = h >> 1;
        for (int i2 = 0; i2 < h2; i2++)
            for (int j4 = 0; j4 < w4; j4++) {
                int p[7];
                for (int i = 0; i < 7; i++) {
                    if (i < 5) {
                        if (i2 == 0) p[i] = A[(j4 << 2) + i - 1];
                        else if (j4 == 0 && i == 0) p[i] = L[(i2 << 1) - 1];
                        else p[i] = dst[(size_t)((i2 << 1) - 1) * stride + (j4 << 2) + i - 1];
                    } else {
                        if (j4 == 0) p[i] = L[(i2 << 1) + i - 5];
                        else p[i] = dst[(size_t)((i2 << 1) + i - 5) * stride + (j4 << 2) - 1];
                    }
                }
                for (int i1 = 0; i1 < 2; i1++)
                    for (int j1 = 0; j1 < 4; j1++) {
                        int pr = 0;
                        for (int i = 0; i < 7; i++) pr += Intra_Filter_Taps[c->filter_intra_mode][(i1 << 2) + j1][i] * p[i];
                        dst[(size_t)((i2 << 1) + i1) * stride + (j4 << 2) + j1] = (pel)Clip3(0, maxv, Round2Signed(pr, 4));
                    }
            }
    } else if (is_directional_mode(mode)) {
        int angleDelta = plane == 0 ? c->AngleDeltaY : c->AngleDeltaUV;
        int pAngle = Mode_To_Angle[mode] + angleDelta * 3;
        int upA = 0, upL = 0;
        if (c->seq.enable_intra_edge_filter) {
            int filterType = 0;
            if (pAngle != 90 && pAngle != 180) {
                if (pAngle > 90 && pAngle < 180 && (w + h) >= 24) {
                    int s = L[0] * 5 + A[-1] * 6 + A[0] * 5;
                    A[-1] = L[-1] = Round2(s, 4);
                }
                filterType = get_filter_type(c, plane);
                if (haveAbove) {
                    int strength = edge_filter_strength(w, h, filterType, pAngle - 90);
                    int numPx = Min(w, maxX - x + 1) + (pAngle < 90 ? h : 0) + 1;
                    edge_filter(A, numPx, strength);
                }
                if (haveLeft) {
                    int strength = edge_filter_strength(w, h, filterType, pAngle - 180);
                    int numPx = Min(h, maxY - y + 1) + (pAngle > 180 ? w : 0) + 1;
                    edge_filter(L, numPx, strength);
                }
            }
            upA = edge_use_upsample(w, h, filterType, pAngle - 90);
            if (upA) edge_upsample(A, w + (pAngle < 90 ? h : 0), maxv);
            upL = edge_use_upsample(w, h, filterType, pAngle - 180);
            if (upL) edge_upsample(L, h + (pAngle > 180 ? w : 0), maxv);
        }
        int dx = 0, dy = 0;
        if (pAngle < 90) dx = Dr_Intra_Derivative[pAngle];
        else if (pAngle > 90 && pAngle < 180) dx = Dr_Intra_Derivative[180 - pAngle];
        if (pAngle > 90 && pAngle < 180) dy = Dr_Intra_Derivative[pAngle - 90];
        else if (pAngle > 180) dy = Dr_Intra_Derivative[270 - pAngle];
        if (pAngle < 90) {
            int maxBaseX = (w + h - 1) << upA;
            for (int i = 0; i < h; i++) {
                int idx = (i + 1) * dx;
                int shift = ((idx << upA) >> 1) & 0x1F;
                for (int j = 0; j < w; j++) {
                    int base = (idx >> (6 - upA)) + (j << upA);
                    pel v;
                    if (base < maxBaseX) v = (pel)Round2(A[base] * (32 - shift) + A[base + 1] * shift, 5);
                    else v = (pel)A[maxBaseX];
                    dst[(size_t)i * stride + j] = v;
                }
            }
        } else if (pAngle > 90 && pAngle < 180) {
            for (int i = 0; i < h; i++)
                for (int j = 0; j < w; j++) {
                    int idx = (j << 6) - (i + 1) * dx;
                    int base = idx >> (6 - upA);
                    pel v;
                    if (base >= -(1 << upA)) {
                        int shift = ((idx * (1 << upA)) >> 1) & 0x1F;
                        v = (pel)Round2(A[base] * (32 - shift) + A[base + 1] * shift, 5);
                    } else {
                        idx = (i << 6) - (j + 1) * dy;
                        base = idx >> (6 - upL);
                        int shift = ((idx * (1 << upL)) >> 1) & 0x1F;
                        v = (pel)Round2(L[base] * (32 - shift) + L[base + 1] * shift, 5);
                    }
                    dst[(size_t)i * stride + j] = v;
                }
        } else if (pAngle > 180) {
            for (int j = 0; j < w; j++) {
                int idx = (j + 1) * dy;
                int shift = ((idx << upL) >> 1) & 0x1F;
                for (int i = 0; i < h; i++) {
                    int base = (idx >> (6 - upL)) + (i << upL);
                    dst[(size_t)i * stride + j] = (pel)Round2(L[base] * (32 - shift) + L[base + 1] * shift, 5);
                }
            }
        } else if (pAngle == 90) {
            for (int i = 0; i < h; i++) for (int j = 0; j < w; j++) dst[(size_t)i * stride + j] = (pel)A[j];
        } else {
            for (int i = 0; i < h; i++) for (int j = 0; j < w; j++) dst[(size_t)i * stride + j] = (pel)L[i];
        }
    } else if (mode == SMOOTH_PRED) {
        const uint8_t* wx = sm_weights(log2W);
        const uint8_t* wy = sm_weights(log2H);
        for (int i = 0; i < h; i++)
            for (int j = 0; j < w; j++) {
                int s = wy[i] * A[j] + (256 - wy[i]) * L[h - 1] + wx[j] * L[i] + (256 - wx[j]) * A[w - 1];
                dst[(size_t)i * stride + j] = (pel)Round2(s, 9);
            }
    } else if (mode == SMOOTH_V_PRED) {
        const uint8_t* wy = sm_weights(log2H);
        for (int i = 0; i < h; i++)
            for (int j = 0; j < w; j++) {
                int s = wy[i] * A[j] + (256 - wy[i]) * L[h - 1];
                dst[(size_t)i * stride + j] = (pel)Round2(s, 8);
            }
    } else if (mode == SMOOTH_H_PRED) {
        const uint8_t* wx = sm_weights(log2W);
        for (int i = 0; i < h; i++)
            for (int j = 0; j < w; j++) {
                int s = wx[j] * L[i] + (256 - wx[j]) * A[w - 1];
                dst[(size_t)i * stride + j] = (pel)Round2(s, 8);
            }
    } else if (mode == DC_PRED) {
        int v;
        if (haveLeft && haveAbove) {
            int sum = 0;
            for (int k = 0; k < h; k++) sum += L[k];
            for (int k = 0; k < w; k++) sum += A[k];
            sum += (w + h) >> 1;
            v = sum / (w + h);
        } else if (haveLeft) {
            int sum = 0;
            for (int k = 0; k < h; k++) sum += L[k];
            v = Clip3(0, maxv, (sum + (h >> 1)) >> log2H);
        } else if (haveAbove) {
            int sum = 0;
            for (int k = 0; k < w; k++) sum += A[k];
            v = Clip3(0, maxv, (sum + (w >> 1)) >> log2W);
        } else v = 1 << (bd - 1);
        for (int i = 0; i < h; i++) for (int j = 0; j < w; j++) dst[(size_t)i * stride + j] = (pel)v;
    } else {   /* PAETH_PRED */
        for (int i = 0; i < h; i++)
            for (int j = 0; j < w; j++) {
                int base = A[j] + L[i] - A[-1];
                int pLeft = Abs(base - L[i]), pTop = Abs(base - A[j]), pTL = Abs(base - A[-1]);
                int v;
                if (pLeft <= pTop && pLeft <= pTL) v = L[i];
                else if (pTop <= pTL) v = A[j];
                else v = A[-1];
                dst[(size_t)i * stride + j] = (pel)v;
            }
    }
}

static void predict_palette(struct av1_ctx* c, int plane, int startX, int startY, int x, int y, int txSz) {
    int w = Tx_Width[txSz], h = Tx_Height[txSz];
    const uint16_t* pal = plane == 0 ? c->palette_colors_y : plane == 1 ? c->palette_colors_u : c->palette_colors_v;
    uint8_t (*map)[64] = plane == 0 ? c->ColorMapY : c->ColorMapUV;
    pel* cf = c->CurrFrame.p[plane];
    int stride = c->CurrFrame.stride[plane];
    for (int i = 0; i < h; i++)
        for (int j = 0; j < w; j++) cf[(size_t)(startY + i) * stride + startX + j] = pal[map[y * 4 + i][x * 4 + j]];
}

static void predict_chroma_from_luma(struct av1_ctx* c, int plane, int startX, int startY, int txSz) {
    int w = Tx_Width[txSz], h = Tx_Height[txSz];
    int subX = c->seq.subsampling_x, subY = c->seq.subsampling_y;
    int alpha = plane == 1 ? c->CflAlphaU : c->CflAlphaV;
    int maxv = (1 << c->seq.BitDepth) - 1;
    int L[32 * 32];
    const pel* lum = c->CurrFrame.p[0];
    int ls = c->CurrFrame.stride[0];
    int lumaAvg = 0;
    for (int i = 0; i < h; i++) {
        int lumaY = Min((startY + i) << subY, c->MaxLumaH - (1 << subY));
        for (int j = 0; j < w; j++) {
            int lumaX = Min((startX + j) << subX, c->MaxLumaW - (1 << subX));
            int t = 0;
            for (int dy = 0; dy <= subY; dy++)
                for (int dx = 0; dx <= subX; dx++) t += lum[(size_t)(lumaY + dy) * ls + lumaX + dx];
            int v = t << (3 - subX - subY);
            L[i * w + j] = v;
            lumaAvg += v;
        }
    }
    lumaAvg = Round2(lumaAvg, Tx_Width_Log2[txSz] + Tx_Height_Log2[txSz]);
    pel* cf = c->CurrFrame.p[plane];
    int stride = c->CurrFrame.stride[plane];
    for (int i = 0; i < h; i++)
        for (int j = 0; j < w; j++) {
            pel* p = &cf[(size_t)(startY + i) * stride + startX + j];
            int scaled = Round2Signed(alpha * (L[i * w + j] - lumaAvg), 6);
            *p = (pel)Clip3(0, maxv, *p + scaled);
        }
}
