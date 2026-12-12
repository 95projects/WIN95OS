/* SPDX-License-Identifier: MPL-2.0
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
/* AV1 Filmkorn-Synthese (Spezifikation 7.18.3), integer-only. Arbeitet streifenweise (32 Luma-Zeilen). */

struct fg_state {
    unsigned rnd;
    int bd, grainMin, grainMax;
    int16_t luma[73][82], cb[73][82], cr[73][82];
    uint8_t lut[3][256];
};

static int fg_rand(struct fg_state* s, int bits) {
    unsigned r = s->rnd;
    unsigned bit = ((r >> 0) ^ (r >> 1) ^ (r >> 3) ^ (r >> 12)) & 1;
    r = (r >> 1) | (bit << 15);
    s->rnd = r;
    return (int)((r >> (16 - bits)) & ((1 << bits) - 1));
}

static void fg_generate(struct fg_state* s, const struct av1_fg* fg, const struct av1_seq* S) {
    int bd = s->bd;
    int shift = 12 - bd + fg->grain_scale_shift;
    s->rnd = (unsigned)fg->grain_seed;
    for (int y = 0; y < 73; y++)
        for (int x = 0; x < 82; x++) {
            int g = fg->num_y_points > 0 ? Gaussian_Sequence[fg_rand(s, 11)] : 0;
            s->luma[y][x] = (int16_t)Round2(g, shift);
        }
    int ash = fg->ar_coeff_shift_minus_6 + 6, lag = fg->ar_coeff_lag;
    for (int y = 3; y < 73; y++)
        for (int x = 3; x < 82 - 3; x++) {
            int sum = 0, pos = 0;
            for (int dr = -lag; dr <= 0; dr++)
                for (int dc = -lag; dc <= lag; dc++) {
                    if (dr == 0 && dc == 0) break;
                    sum += s->luma[y + dr][x + dc] * (fg->ar_coeffs_y_plus_128[pos] - 128);
                    pos++;
                }
            s->luma[y][x] = (int16_t)Clip3(s->grainMin, s->grainMax, s->luma[y][x] + Round2(sum, ash));
        }
    if (S->mono_chrome) return;
    int subX = S->subsampling_x, subY = S->subsampling_y;
    int chromaW = subX ? 44 : 82, chromaH = subY ? 38 : 73;
    s->rnd = (unsigned)(fg->grain_seed ^ 0xb524);
    for (int y = 0; y < chromaH; y++)
        for (int x = 0; x < chromaW; x++) {
            int g = (fg->num_cb_points > 0 || fg->chroma_scaling_from_luma) ? Gaussian_Sequence[fg_rand(s, 11)] : 0;
            s->cb[y][x] = (int16_t)Round2(g, shift);
        }
    s->rnd = (unsigned)(fg->grain_seed ^ 0x49d8);
    for (int y = 0; y < chromaH; y++)
        for (int x = 0; x < chromaW; x++) {
            int g = (fg->num_cr_points > 0 || fg->chroma_scaling_from_luma) ? Gaussian_Sequence[fg_rand(s, 11)] : 0;
            s->cr[y][x] = (int16_t)Round2(g, shift);
        }
    for (int y = 3; y < chromaH; y++)
        for (int x = 3; x < chromaW - 3; x++) {
            int s0 = 0, s1 = 0, pos = 0;
            for (int dr = -lag; dr <= 0; dr++)
                for (int dc = -lag; dc <= lag; dc++) {
                    int c0 = fg->ar_coeffs_cb_plus_128[pos] - 128, c1 = fg->ar_coeffs_cr_plus_128[pos] - 128;
                    if (dr == 0 && dc == 0) {
                        if (fg->num_y_points > 0) {
                            int luma = 0, lumaX = ((x - 3) << subX) + 3, lumaY = ((y - 3) << subY) + 3;
                            for (int i = 0; i <= subY; i++) for (int j = 0; j <= subX; j++) luma += s->luma[lumaY + i][lumaX + j];
                            luma = Round2(luma, subX + subY);
                            s0 += luma * c0; s1 += luma * c1;
                        }
                        break;
                    }
                    s0 += s->cb[y + dr][x + dc] * c0;
                    s1 += s->cr[y + dr][x + dc] * c1;
                    pos++;
                }
            s->cb[y][x] = (int16_t)Clip3(s->grainMin, s->grainMax, s->cb[y][x] + Round2(s0, ash));
            s->cr[y][x] = (int16_t)Clip3(s->grainMin, s->grainMax, s->cr[y][x] + Round2(s1, ash));
        }
}

static void fg_scaling_init(struct fg_state* s, const struct av1_fg* fg, int np) {
    for (int plane = 0; plane < np; plane++) {
        int n; const uint8_t *vx, *vy;
        if (plane == 0 || fg->chroma_scaling_from_luma) { n = fg->num_y_points; vx = fg->point_y_value; vy = fg->point_y_scaling; }
        else if (plane == 1) { n = fg->num_cb_points; vx = fg->point_cb_value; vy = fg->point_cb_scaling; }
        else { n = fg->num_cr_points; vx = fg->point_cr_value; vy = fg->point_cr_scaling; }
        uint8_t* L = s->lut[plane];
        if (n == 0) { memset(L, 0, 256); continue; }
        for (int x = 0; x < vx[0]; x++) L[x] = vy[0];
        for (int i = 0; i < n - 1; i++) {
            int dY = vy[i + 1] - vy[i], dX = vx[i + 1] - vx[i];
            int delta = dY * ((65536 + (dX >> 1)) / dX);
            for (int x = 0; x < dX; x++) L[vx[i] + x] = (uint8_t)(vy[i] + ((x * delta + 32768) >> 16));
        }
        for (int x = vx[n - 1]; x < 256; x++) L[x] = vy[n - 1];
    }
}

static inline int fg_scale(const struct fg_state* s, int plane, int index) {
    int shift = s->bd - 8, x = index >> shift, rem = index - (x << shift);
    if (s->bd == 8 || x == 255) return s->lut[plane][x];
    int start = s->lut[plane][x], end = s->lut[plane][x + 1];
    return start + Round2((end - start) * rem, shift);
}

static void film_grain_apply(struct av1_ctx* c, const struct av1_ref* r, const struct av1_fg* fg, struct av1_pic* out) {
    const struct av1_seq* S = &c->seq;
    int w = r->UpscaledWidth, h = r->FrameHeight, subX = r->SubX, subY = r->SubY, np = r->NumPlanes, bd = r->BitDepth;
    pic_free(c, out);
    if (pic_alloc(c, out, w, h, subX, subY, np)) { A1_ERR(c, AV1_F_SPEICHER, "Speicher (Filmkorn)"); return; }
    for (int pl = 0; pl < np; pl++)
        for (int y = 0; y < out->h[pl]; y++)
            memcpy(out->p[pl] + (size_t)y * out->stride[pl], r->pic.p[pl] + (size_t)y * r->pic.stride[pl], (size_t)out->w[pl] * sizeof(pel));
    struct fg_state* s = (struct fg_state*)A_ALLOC(sizeof(*s));
    int sw = w + 96;
    int16_t* buf = (int16_t*)A_ALLOC((size_t)2 * 3 * 34 * sw * sizeof(int16_t));
    if (!s || !buf) { A_FREE(s); A_FREE(buf); A1_ERR(c, AV1_F_SPEICHER, "Speicher (Filmkorn)"); return; }
    s->bd = bd;
    int center = 128 << (bd - 8);
    s->grainMin = -center; s->grainMax = (256 << (bd - 8)) - 1 - center;
    fg_generate(s, fg, S);
    fg_scaling_init(s, fg, np);
    /* ns[parity][plane][34][sw] */
#define NS(par, pl, row) (buf + ((size_t)((par) * 3 + (pl)) * 34 + (row)) * sw)
    int minValue, maxLuma, maxChroma;
    if (fg->clip_to_restricted_range) {
        minValue = 16 << (bd - 8); maxLuma = 235 << (bd - 8);
        maxChroma = S->matrix_coefficients == 0 ? maxLuma : 240 << (bd - 8);
    } else { minValue = 0; maxLuma = (256 << (bd - 8)) - 1; maxChroma = maxLuma; }
    int scalingShift = fg->grain_scaling_minus_8 + 8, pmax = (1 << bd) - 1;
    int lumaNum = 0;
    for (int y0 = 0; y0 < (h + 1) / 2; y0 += 16, lumaNum++) {
        int par = lumaNum & 1;
        s->rnd = (unsigned)fg->grain_seed;
        s->rnd ^= (unsigned)(((lumaNum * 37 + 178) & 255) << 8);
        s->rnd ^= (unsigned)((lumaNum * 173 + 105) & 255);
        for (int x = 0; x < (w + 1) / 2; x += 16) {
            int rnd = fg_rand(s, 8), offsetX = rnd >> 4, offsetY = rnd & 15;
            for (int plane = 0; plane < np; plane++) {
                int psx = plane ? subX : 0, psy = plane ? subY : 0;
                int pox = psx ? 6 + offsetX : 9 + offsetX * 2, poy = psy ? 6 + offsetY : 9 + offsetY * 2;
                for (int i = 0; i < (34 >> psy); i++) {
                    int16_t* row = NS(par, plane, i);
                    for (int j = 0; j < (34 >> psx); j++) {
                        int g = plane == 0 ? s->luma[poy + i][pox + j] : plane == 1 ? s->cb[poy + i][pox + j] : s->cr[poy + i][pox + j];
                        if (psx == 0) {
                            if (j < 2 && fg->overlap_flag && x > 0) {
                                int old = row[x * 2 + j];
                                g = j == 0 ? old * 27 + g * 17 : old * 17 + g * 27;
                                g = Clip3(s->grainMin, s->grainMax, Round2(g, 5));
                            }
                            row[x * 2 + j] = (int16_t)g;
                        } else {
                            if (j == 0 && fg->overlap_flag && x > 0) {
                                int old = row[x + j];
                                g = old * 23 + g * 22;
                                g = Clip3(s->grainMin, s->grainMax, Round2(g, 5));
                            }
                            row[x + j] = (int16_t)g;
                        }
                    }
                }
            }
        }
        /* Zeilen dieses Streifens verarbeiten: Chroma zuerst (benutzt Original-Luma), dann Luma */
        for (int plane = np - 1; plane >= 0; plane--) {
            int psx = plane ? subX : 0, psy = plane ? subY : 0;
            int pw = (w + psx) >> psx, ph = (h + psy) >> psy;
            int ys = (lumaNum << (5 - psy)), ye = Min(ph, ys + (32 >> psy));
            if (plane > 0 && !(plane == 1 ? (fg->num_cb_points > 0 || fg->chroma_scaling_from_luma) : (fg->num_cr_points > 0 || fg->chroma_scaling_from_luma))) continue;
            if (plane == 0 && fg->num_y_points == 0) continue;
            for (int y = ys; y < ye; y++) {
                int i = y - ys;
                const int16_t* nrow = NS(par, plane, i);
                const int16_t* orow = lumaNum > 0 ? NS(par ^ 1, plane, i + (psy ? 16 : 32)) : 0;
                pel* dst = out->p[plane] + (size_t)y * out->stride[plane];
                const pel* src = r->pic.p[plane] + (size_t)y * r->pic.stride[plane];
                for (int x = 0; x < pw; x++) {
                    int g = nrow[x];
                    if (psy == 0) {
                        if (i < 2 && lumaNum > 0 && fg->overlap_flag) {
                            int old = orow[x];
                            g = i == 0 ? old * 27 + g * 17 : old * 17 + g * 27;
                            g = Clip3(s->grainMin, s->grainMax, Round2(g, 5));
                        }
                    } else if (i < 1 && lumaNum > 0 && fg->overlap_flag) {
                        int old = orow[x];
                        g = old * 23 + g * 22;
                        g = Clip3(s->grainMin, s->grainMax, Round2(g, 5));
                    }
                    int orig = src[x];
                    if (plane == 0) {
                        int noise = Round2(fg_scale(s, 0, orig) * g, scalingShift);
                        dst[x] = (pel)Clip3(minValue, maxLuma, orig + noise);
                    } else {
                        int lumaX = x << subX, lumaY = y << subY, lumaNextX = Min(lumaX + 1, w - 1);
                        const pel* ly = r->pic.p[0] + (size_t)lumaY * r->pic.stride[0];
                        int avg = subX ? Round2(ly[lumaX] + ly[lumaNextX], 1) : ly[lumaX];
                        int merged;
                        if (fg->chroma_scaling_from_luma) merged = avg;
                        else {
                            int lm = plane == 1 ? fg->cb_luma_mult : fg->cr_luma_mult, m = plane == 1 ? fg->cb_mult : fg->cr_mult, off = plane == 1 ? fg->cb_offset : fg->cr_offset;
                            int combined = avg * (lm - 128) + orig * (m - 128);
                            merged = Clip3(0, pmax, (combined >> 6) + ((off - 256) * (1 << (bd - 8))));
                        }
                        int noise = Round2(fg_scale(s, plane, merged) * g, scalingShift);
                        dst[x] = (pel)Clip3(minValue, maxChroma, orig + noise);
                    }
                }
            }
        }
    }
#undef NS
    A_FREE(s); A_FREE(buf);
}
