/* SPDX-License-Identifier: MPL-2.0
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
/* Dequantisierung, inverse Transformationen und Rekonstruktion (Spezifikation 7.12, 7.13) */

static inline int brev(int numBits, int x) {
    int t = 0;
    for (int i = 0; i < numBits; i++) t += ((x >> i) & 1) << (numBits - 1 - i);
    return t;
}

static inline int cos128(int angle) {
    int a = angle & 255;
    if (a <= 64) return Cos128_Lookup[a];
    if (a <= 128) return -Cos128_Lookup[128 - a];
    if (a <= 192) return -Cos128_Lookup[a - 128];
    return Cos128_Lookup[256 - a];
}
static inline int sin128(int angle) { return cos128(angle - 64); }

/* Schmetterling B und Hadamard H auf dem Feld T */
static inline void bfly(int32_t* T, int a, int b, int angle, int flip) {
    int cs = cos128(angle), sn = sin128(angle);
    int64_t x = (int64_t)T[a] * cs - (int64_t)T[b] * sn;
    int64_t y = (int64_t)T[a] * sn + (int64_t)T[b] * cs;
    int32_t xa = (int32_t)((x + 2048) >> 12), yb = (int32_t)((y + 2048) >> 12);
    if (flip) { T[a] = yb; T[b] = xa; } else { T[a] = xa; T[b] = yb; }
}
static inline void hada(int32_t* T, int a, int b, int flip, int r) {
    if (flip) { int t = a; a = b; b = t; }
    int32_t x = T[a], y = T[b];
    int32_t lo = -(1 << (r - 1)), hi = (1 << (r - 1)) - 1;
    int32_t s = x + y, d = x - y;
    T[a] = s < lo ? lo : s > hi ? hi : s;
    T[b] = d < lo ? lo : d > hi ? hi : d;
}

static void idct_1d(int32_t* T, int n, int r) {
    int32_t cp[64];
    int N = 1 << n;
    memcpy(cp, T, (size_t)N * sizeof(int32_t));
    for (int i = 0; i < N; i++) T[i] = cp[brev(n, i)];
    if (n == 6) for (int i = 0; i < 16; i++) bfly(T, 32 + i, 63 - i, 63 - 4 * brev(4, i), 0);
    if (n >= 5) for (int i = 0; i < 8; i++) bfly(T, 16 + i, 31 - i, 6 + (brev(3, 7 - i) << 3), 0);
    if (n == 6) for (int i = 0; i < 16; i++) hada(T, 32 + i * 2, 33 + i * 2, i & 1, r);
    if (n >= 4) for (int i = 0; i < 4; i++) bfly(T, 8 + i, 15 - i, 12 + (brev(2, 3 - i) << 4), 0);
    if (n >= 5) for (int i = 0; i < 8; i++) hada(T, 16 + 2 * i, 17 + 2 * i, i & 1, r);
    if (n == 6) for (int i = 0; i < 4; i++) for (int j = 0; j < 2; j++) bfly(T, 62 - i * 4 - j, 33 + i * 4 + j, 60 - 16 * brev(2, i) + 64 * j, 1);
    if (n >= 3) for (int i = 0; i < 2; i++) bfly(T, 4 + i, 7 - i, 56 - 32 * i, 0);
    if (n >= 4) for (int i = 0; i < 4; i++) hada(T, 8 + 2 * i, 9 + 2 * i, i & 1, r);
    if (n >= 5) for (int i = 0; i < 2; i++) for (int j = 0; j < 2; j++) bfly(T, 30 - 4 * i - j, 17 + 4 * i + j, 24 + (j << 6) + ((1 - i) << 5), 1);
    if (n == 6) for (int i = 0; i < 8; i++) for (int j = 0; j < 2; j++) hada(T, 32 + i * 4 + j, 35 + i * 4 - j, i & 1, r);
    for (int i = 0; i < 2; i++) bfly(T, 2 * i, 2 * i + 1, 32 + 16 * i, 1 - i);
    if (n >= 3) for (int i = 0; i < 2; i++) hada(T, 4 + 2 * i, 5 + 2 * i, i, r);
    if (n >= 4) for (int i = 0; i < 2; i++) bfly(T, 14 - i, 9 + i, 48 + 64 * i, 1);
    if (n >= 5) for (int i = 0; i < 4; i++) for (int j = 0; j < 2; j++) hada(T, 16 + 4 * i + j, 19 + 4 * i - j, i & 1, r);
    if (n == 6) for (int i = 0; i < 2; i++) for (int j = 0; j < 4; j++) bfly(T, 61 - i * 8 - j, 34 + i * 8 + j, 56 - i * 32 + (j >> 1) * 64, 1);
    for (int i = 0; i < 2; i++) hada(T, i, 3 - i, 0, r);
    if (n >= 3) bfly(T, 6, 5, 32, 1);
    if (n >= 4) for (int i = 0; i < 2; i++) for (int j = 0; j < 2; j++) hada(T, 8 + 4 * i + j, 11 + 4 * i - j, i, r);
    if (n >= 5) for (int i = 0; i < 4; i++) bfly(T, 29 - i, 18 + i, 48 + (i >> 1) * 64, 1);
    if (n == 6) for (int i = 0; i < 4; i++) for (int j = 0; j < 4; j++) hada(T, 32 + 8 * i + j, 39 + 8 * i - j, i & 1, r);
    if (n >= 3) for (int i = 0; i < 4; i++) hada(T, i, 7 - i, 0, r);
    if (n >= 4) for (int i = 0; i < 2; i++) bfly(T, 13 - i, 10 + i, 32, 1);
    if (n >= 5) for (int i = 0; i < 2; i++) for (int j = 0; j < 4; j++) hada(T, 16 + i * 8 + j, 23 + i * 8 - j, i, r);
    if (n == 6) for (int i = 0; i < 8; i++) bfly(T, 59 - i, 36 + i, i < 4 ? 48 : 112, 1);
    if (n >= 4) for (int i = 0; i < 8; i++) hada(T, i, 15 - i, 0, r);
    if (n >= 5) for (int i = 0; i < 4; i++) bfly(T, 27 - i, 20 + i, 32, 1);
    if (n == 6) for (int i = 0; i < 8; i++) { hada(T, 32 + i, 47 - i, 0, r); hada(T, 48 + i, 63 - i, 1, r); }
    if (n >= 5) for (int i = 0; i < 16; i++) hada(T, i, 31 - i, 0, r);
    if (n == 6) for (int i = 0; i < 8; i++) bfly(T, 55 - i, 40 + i, 32, 1);
    if (n == 6) for (int i = 0; i < 32; i++) hada(T, i, 63 - i, 0, r);
}

static void iadst_in_perm(int32_t* T, int n) {
    int32_t cp[16];
    int n0 = 1 << n;
    memcpy(cp, T, (size_t)n0 * sizeof(int32_t));
    for (int i = 0; i < n0; i++) T[i] = cp[(i & 1) ? (i - 1) : (n0 - i - 1)];
}
static void iadst_out_perm(int32_t* T, int n) {
    int32_t cp[16];
    int n0 = 1 << n;
    memcpy(cp, T, (size_t)n0 * sizeof(int32_t));
    for (int i = 0; i < n0; i++) {
        int a = (i >> 3) & 1;
        int b = ((i >> 2) & 1) ^ ((i >> 3) & 1);
        int c = ((i >> 1) & 1) ^ ((i >> 2) & 1);
        int d = (i & 1) ^ ((i >> 1) & 1);
        int idx = ((d << 3) | (c << 2) | (b << 1) | a) >> (4 - n);
        T[i] = (i & 1) ? -cp[idx] : cp[idx];
    }
}

static void iadst4_1d(int32_t* T) {
    const int64_t S1 = 1321, S2 = 2482, S3 = 3344, S4 = 3803;
    int64_t s[7], x[4];
    s[0] = S1 * T[0]; s[1] = S2 * T[0]; s[2] = S3 * T[1]; s[3] = S4 * T[2];
    s[4] = S1 * T[2]; s[5] = S2 * T[3]; s[6] = S4 * T[3];
    int64_t a7 = (int64_t)T[0] - T[2];
    int64_t b7 = a7 + T[3];
    s[0] = s[0] + s[3];
    s[1] = s[1] - s[4];
    s[3] = s[2];
    s[2] = S3 * b7;
    s[0] = s[0] + s[5];
    s[1] = s[1] - s[6];
    x[0] = s[0] + s[3];
    x[1] = s[1] + s[3];
    x[2] = s[2];
    x[3] = s[0] + s[1];
    x[3] = x[3] - s[3];
    for (int i = 0; i < 4; i++) T[i] = (int32_t)((x[i] + 2048) >> 12);
}

static void iadst8_1d(int32_t* T, int r) {
    iadst_in_perm(T, 3);
    for (int i = 0; i < 4; i++) bfly(T, 2 * i, 2 * i + 1, 60 - 16 * i, 1);
    for (int i = 0; i < 4; i++) hada(T, i, 4 + i, 0, r);
    for (int i = 0; i < 2; i++) bfly(T, 4 + 3 * i, 5 + i, 48 - 32 * i, 1);
    for (int i = 0; i < 2; i++) for (int j = 0; j < 2; j++) hada(T, 4 * j + i, 2 + 4 * j + i, 0, r);
    for (int i = 0; i < 2; i++) bfly(T, 2 + 4 * i, 3 + 4 * i, 32, 1);
    iadst_out_perm(T, 3);
}

static void iadst16_1d(int32_t* T, int r) {
    iadst_in_perm(T, 4);
    for (int i = 0; i < 8; i++) bfly(T, 2 * i, 2 * i + 1, 62 - 8 * i, 1);
    for (int i = 0; i < 8; i++) hada(T, i, 8 + i, 0, r);
    for (int i = 0; i < 2; i++) { bfly(T, 8 + 2 * i, 9 + 2 * i, 56 - 32 * i, 1); bfly(T, 13 + 2 * i, 12 + 2 * i, 8 + 32 * i, 1); }
    for (int i = 0; i < 4; i++) for (int j = 0; j < 2; j++) hada(T, 8 * j + i, 4 + 8 * j + i, 0, r);
    for (int i = 0; i < 2; i++) for (int j = 0; j < 2; j++) bfly(T, 4 + 8 * j + 3 * i, 5 + 8 * j + i, 48 - 32 * i, 1);
    for (int i = 0; i < 2; i++) for (int j = 0; j < 4; j++) hada(T, 4 * j + i, 2 + 4 * j + i, 0, r);
    for (int i = 0; i < 4; i++) bfly(T, 2 + 4 * i, 3 + 4 * i, 32, 1);
    iadst_out_perm(T, 4);
}

static void iadst_1d(int32_t* T, int n, int r) {
    if (n == 2) iadst4_1d(T);
    else if (n == 3) iadst8_1d(T, r);
    else iadst16_1d(T, r);
}

static void iwht_1d(int32_t* T, int shift) {
    int32_t a = T[0] >> shift, c = T[1] >> shift, d = T[2] >> shift, b = T[3] >> shift;
    a += c; d -= b;
    int32_t e = (a - d) >> 1;
    b = e - b; c = e - c;
    a -= b; d += c;
    T[0] = a; T[1] = b; T[2] = c; T[3] = d;
}

static void iidentity_1d(int32_t* T, int n) {
    int N = 1 << n;
    if (n == 2) for (int i = 0; i < N; i++) T[i] = (int32_t)(((int64_t)T[i] * 5793 + 2048) >> 12);
    else if (n == 3) for (int i = 0; i < N; i++) T[i] = T[i] * 2;
    else if (n == 4) for (int i = 0; i < N; i++) T[i] = (int32_t)(((int64_t)T[i] * 11586 + 2048) >> 12);
    else for (int i = 0; i < N; i++) T[i] = T[i] * 4;
}

/* Zeilen-/Spaltenart je Transformtyp: 0 = DCT, 1 = ADST, 2 = Identitaet */
static const uint8_t tx_row_kind[16] = { 0, 0, 1, 1, 0, 1, 1, 1, 1, 2, 2, 0, 2, 1, 2, 1 };
static const uint8_t tx_col_kind[16] = { 0, 1, 0, 1, 1, 0, 1, 1, 1, 2, 0, 2, 1, 2, 1, 2 };

static inline int get_dc_q(const struct av1_ctx* c, int b) { return Dc_Qlookup[(c->seq.BitDepth - 8) >> 1][Clip3(0, 255, b)]; }
static inline int get_ac_q(const struct av1_ctx* c, int b) { return Ac_Qlookup[(c->seq.BitDepth - 8) >> 1][Clip3(0, 255, b)]; }

static void reconstruct(struct av1_ctx* c, int plane, int x, int y, int txSz) {
    const int bd = c->seq.BitDepth;
    int dqDenom = 1;
    if (txSz == TX_32X32 || txSz == TX_16X32 || txSz == TX_32X16 || txSz == TX_16X64 || txSz == TX_64X16) dqDenom = 2;
    else if (txSz == TX_64X64 || txSz == TX_32X64 || txSz == TX_64X32) dqDenom = 4;
    int log2W = Tx_Width_Log2[txSz], log2H = Tx_Height_Log2[txSz];
    int w = 1 << log2W, h = 1 << log2H;
    int tw = Min(32, w);
    int tt = c->PlaneTxType;
#ifdef AV1_BLKDBG
    fprintf(stderr, "TX pl=%d x=%d y=%d sz=%d type=%d\n", plane, x, y, txSz, tt);
#endif
    int flipUD = tt == FLIPADST_DCT || tt == FLIPADST_ADST || tt == V_FLIPADST || tt == FLIPADST_FLIPADST;
    int flipLR = tt == DCT_FLIPADST || tt == ADST_FLIPADST || tt == H_FLIPADST || tt == FLIPADST_FLIPADST;
    int qidx = get_qindex(c, 0, c->segment_id);
    int dcq, acq;
    if (plane == 0) { dcq = get_dc_q(c, qidx + c->DeltaQYDc); acq = get_ac_q(c, qidx); }
    else if (plane == 1) { dcq = get_dc_q(c, qidx + c->DeltaQUDc); acq = get_ac_q(c, qidx + c->DeltaQUAc); }
    else { dcq = get_dc_q(c, qidx + c->DeltaQVDc); acq = get_ac_q(c, qidx + c->DeltaQVAc); }
    int useQm = c->using_qmatrix && tt < IDTX && c->SegQMLevel[plane][c->segment_id] < 15;
    const uint8_t* qm = useQm ? &Quantizer_Matrix[c->SegQMLevel[plane][c->segment_id]][plane > 0][Qm_Offset[txSz]] : 0;
    int32_t lo = -(1 << (7 + bd)), hi = (1 << (7 + bd)) - 1;
    static int32_t Res[64 * 64];
    int lossless = c->Lossless;
    int rowShift = lossless ? 0 : Transform_Row_Shift[txSz];
    int colShift = lossless ? 0 : 4;
    int rowClamp = bd + 8, colClamp = Max(bd + 6, 16);
    int32_t clo = -(1 << (colClamp - 1)), chi = (1 << (colClamp - 1)) - 1;
    int rk = tx_row_kind[tt], ck = tx_col_kind[tt];
    int32_t T[64];
    /* Zeilen */
    for (int i = 0; i < h; i++) {
        int32_t* res = &Res[i * w];
        if (i >= 32) { memset(res, 0, (size_t)w * sizeof(int32_t)); continue; }
        int any = 0;
        for (int j = 0; j < w; j++) {
            if (j < 32) {
                int32_t qv = c->Quant[i * tw + j];
                if (qv) {
                    int q = (i == 0 && j == 0) ? dcq : acq;
                    int64_t q2 = useQm ? Round2((int)(q * (int)qm[i * tw + j]), 5) : q;
                    int64_t dq = (int64_t)qv * q2;
                    int64_t a = dq < 0 ? -dq : dq;
                    a = (a & 0xFFFFFF) / dqDenom;
                    int64_t d2 = dq < 0 ? -a : a;
                    T[j] = (int32_t)(d2 < lo ? lo : d2 > hi ? hi : d2);
                    any = 1;
                } else T[j] = 0;
            } else T[j] = 0;
        }
        if (!any) { memset(res, 0, (size_t)w * sizeof(int32_t)); continue; }
        if (Abs(log2W - log2H) == 1) for (int j = 0; j < w; j++) T[j] = (int32_t)(((int64_t)T[j] * 2896 + 2048) >> 12);
        if (lossless) iwht_1d(T, 2);
        else if (rk == 0) idct_1d(T, log2W, rowClamp);
        else if (rk == 1) iadst_1d(T, log2W, rowClamp);
        else iidentity_1d(T, log2W);
        for (int j = 0; j < w; j++) {
            int32_t v = rowShift ? (T[j] + (1 << (rowShift - 1))) >> rowShift : T[j];
            res[j] = v < clo ? clo : v > chi ? chi : v;
        }
    }
    /* Spalten */
    pel* dst = c->CurrFrame.p[plane];
    int stride = c->CurrFrame.stride[plane];
    int maxv = (1 << bd) - 1;
    for (int j = 0; j < w; j++) {
        for (int i = 0; i < h; i++) T[i] = Res[i * w + j];
        if (lossless) iwht_1d(T, 0);
        else if (ck == 0) idct_1d(T, log2H, colClamp);
        else if (ck == 1) iadst_1d(T, log2H, colClamp);
        else iidentity_1d(T, log2H);
        int xx = flipLR ? (w - j - 1) : j;
        for (int i = 0; i < h; i++) {
            int32_t v = colShift ? (T[i] + (1 << (colShift - 1))) >> colShift : T[i];
            int yy = flipUD ? (h - i - 1) : i;
            pel* p = &dst[(size_t)(y + yy) * stride + x + xx];
            int s = (int)*p + v;
            *p = (pel)(s < 0 ? 0 : s > maxv ? maxv : s);
        }
    }
}
