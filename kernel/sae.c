/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
#define MBEDTLS_ALLOW_PRIVATE_ACCESS
#include "sae.h"
#include "string.h"
#include "psa/crypto.h"
#include "mbedtls/private/bignum.h"
#include "mbedtls/private/ecp.h"
#include "mbedtls/platform.h"

/* ─── Kleine Helfer: HMAC-SHA256, KDF, HKDF-Expand, Zufall ─── */

static int psa_ok_init(void) {
    static int init = 0;
    if (!init) { if (psa_crypto_init() != PSA_SUCCESS) return 0; init = 1; }
    return 1;
}

int sae_hmac_sha256(const uint8_t* key, size_t key_len, const uint8_t* msg, size_t msg_len, uint8_t out[32]) {
    if (!psa_ok_init() || key_len == 0) return -1;
    psa_key_attributes_t attr = PSA_KEY_ATTRIBUTES_INIT;
    psa_set_key_usage_flags(&attr, PSA_KEY_USAGE_SIGN_MESSAGE);
    psa_set_key_algorithm(&attr, PSA_ALG_HMAC(PSA_ALG_SHA_256));
    psa_set_key_type(&attr, PSA_KEY_TYPE_HMAC);
    mbedtls_svc_key_id_t id;
    if (psa_import_key(&attr, key, key_len, &id) != PSA_SUCCESS) return -1;
    size_t ml = 0;
    psa_status_t st = psa_mac_compute(id, PSA_ALG_HMAC(PSA_ALG_SHA_256), msg, msg_len, out, 32, &ml);
    psa_destroy_key(id);
    return (st == PSA_SUCCESS && ml == 32) ? 0 : -1;
}

/* sha256_prf_bits(): Block i = HMAC(key, LE16(i) || label || data || LE16(bits)), i ab 1; letztes Byte maskiert. */
int sae_kdf_sha256(const uint8_t* key, size_t key_len, const char* label, const uint8_t* data, size_t data_len,
                   uint8_t* out, size_t out_bits) {
    uint8_t msg[2 + 40 + 128 + 2];
    size_t ll = strlen(label);
    if (ll > 40 || data_len > 128) return -1;
    size_t nbytes = (out_bits + 7) / 8, pos = 0;
    uint16_t counter = 1;
    while (pos < nbytes) {
        size_t m = 0;
        msg[m++] = (uint8_t)(counter & 0xFF); msg[m++] = (uint8_t)(counter >> 8);
        memcpy(msg + m, label, ll); m += ll;
        memcpy(msg + m, data, data_len); m += data_len;
        msg[m++] = (uint8_t)(out_bits & 0xFF); msg[m++] = (uint8_t)((out_bits >> 8) & 0xFF);
        uint8_t h[32];
        if (sae_hmac_sha256(key, key_len, msg, m, h) < 0) return -1;
        size_t n = nbytes - pos < 32 ? nbytes - pos : 32;
        memcpy(out + pos, h, n);
        pos += n;
        counter++;
    }
    if (out_bits % 8) out[nbytes - 1] &= (uint8_t)(0xFF << (8 - out_bits % 8));
    return 0;
}

/* HKDF-Expand (RFC 5869) mit SHA-256: T(i) = HMAC(prk, T(i-1) || info || i) */
static int hkdf_expand_256(const uint8_t prk[32], const char* info, uint8_t* okm, size_t okm_len) {
    uint8_t t[32], msg[32 + 40 + 1];
    size_t tl = 0, pos = 0, il = strlen(info);
    if (il > 40) return -1;
    for (uint8_t i = 1; pos < okm_len; i++) {
        size_t m = 0;
        memcpy(msg, t, tl); m += tl;
        memcpy(msg + m, info, il); m += il;
        msg[m++] = i;
        if (sae_hmac_sha256(prk, 32, msg, m, t) < 0) return -1;
        tl = 32;
        size_t n = okm_len - pos < 32 ? okm_len - pos : 32;
        memcpy(okm + pos, t, n);
        pos += n;
    }
    return 0;
}

static const uint8_t* g_test_rand = 0;
static const uint8_t* g_test_mask = 0;
static int g_test_zaehler = 0;
void sae_test_zufall_setzen(const uint8_t* r, const uint8_t* m) { g_test_rand = r; g_test_mask = m; g_test_zaehler = 0; }

static int sae_rng(void* ctx, unsigned char* buf, size_t len) {
    (void)ctx;
    if (!psa_ok_init()) return -1;
    return psa_generate_random(buf, len) == PSA_SUCCESS ? 0 : -1;
}

/* ─── SAE-Zustand ─── */

struct sae_ctx {
    mbedtls_ecp_group grp;
    mbedtls_mpi a;                         /* Kurvenparameter a = p - 3 (mbedTLS speichert a bei P-256 nicht) */
    mbedtls_ecp_point pwe, own_elem, peer_elem;
    mbedtls_mpi rnd, own_scalar, peer_scalar;
    uint8_t own_mac[6], peer_mac[6];
    int h2e;
    uint8_t kck[32], pmk[32], pmkid[16];
    uint16_t send_confirm;
    int hat_commit, hat_peer;
};

#define TRY(x) do { if ((x) != 0) { rc = -1; goto ende; } } while (0)

struct sae_ctx* sae_neu(void) {
    struct sae_ctx* c = (struct sae_ctx*)mbedtls_calloc(1, sizeof(*c));
    if (!c) return 0;
    mbedtls_ecp_group_init(&c->grp);
    mbedtls_mpi_init(&c->a); mbedtls_mpi_init(&c->rnd); mbedtls_mpi_init(&c->own_scalar); mbedtls_mpi_init(&c->peer_scalar);
    mbedtls_ecp_point_init(&c->pwe); mbedtls_ecp_point_init(&c->own_elem); mbedtls_ecp_point_init(&c->peer_elem);
    if (mbedtls_ecp_group_load(&c->grp, MBEDTLS_ECP_DP_SECP256R1) != 0 ||
        mbedtls_mpi_copy(&c->a, &c->grp.P) != 0 || mbedtls_mpi_sub_int(&c->a, &c->a, 3) != 0) { sae_frei(c); return 0; }
    return c;
}

void sae_frei(struct sae_ctx* c) {
    if (!c) return;
    mbedtls_ecp_group_free(&c->grp);
    mbedtls_mpi_free(&c->a); mbedtls_mpi_free(&c->rnd); mbedtls_mpi_free(&c->own_scalar); mbedtls_mpi_free(&c->peer_scalar);
    mbedtls_ecp_point_free(&c->pwe); mbedtls_ecp_point_free(&c->own_elem); mbedtls_ecp_point_free(&c->peer_elem);
    memset(c, 0, sizeof(*c));   /* Schluessel loeschen */
    mbedtls_free(c);
}

/* ── mpi-Hilfen ── */

/* r = x^e mod p */
static int expmod(struct sae_ctx* c, mbedtls_mpi* r, const mbedtls_mpi* x, const mbedtls_mpi* e) {
    return mbedtls_mpi_exp_mod(r, x, e, &c->grp.P, NULL);
}
static int mulmod(struct sae_ctx* c, mbedtls_mpi* r, const mbedtls_mpi* x, const mbedtls_mpi* y) {
    int rc = 0;
    TRY(mbedtls_mpi_mul_mpi(r, x, y));
    TRY(mbedtls_mpi_mod_mpi(r, r, &c->grp.P));
ende:
    return rc;
}
static int addmod(struct sae_ctx* c, mbedtls_mpi* r, const mbedtls_mpi* x, const mbedtls_mpi* y) {
    int rc = 0;
    TRY(mbedtls_mpi_add_mpi(r, x, y));
    TRY(mbedtls_mpi_mod_mpi(r, r, &c->grp.P));
ende:
    return rc;
}
/* 1 = x ist quadratischer Rest (oder 0) mod p, 0 = nicht, <0 Fehler */
static int ist_qr(struct sae_ctx* c, const mbedtls_mpi* x) {
    mbedtls_mpi e, t; int rc = 0, res;
    mbedtls_mpi_init(&e); mbedtls_mpi_init(&t);
    TRY(mbedtls_mpi_sub_int(&e, &c->grp.P, 1));
    TRY(mbedtls_mpi_shift_r(&e, 1));
    TRY(expmod(c, &t, x, &e));
    res = (mbedtls_mpi_cmp_int(&t, 0) == 0 || mbedtls_mpi_cmp_int(&t, 1) == 0);
    mbedtls_mpi_free(&e); mbedtls_mpi_free(&t);
    return res;
ende:
    mbedtls_mpi_free(&e); mbedtls_mpi_free(&t);
    return -1;
}
/* y = sqrt(x) mod p; fuer p = 3 (mod 4): x^((p+1)/4) */
static int wurzel(struct sae_ctx* c, mbedtls_mpi* y, const mbedtls_mpi* x) {
    mbedtls_mpi e; int rc = 0;
    mbedtls_mpi_init(&e);
    TRY(mbedtls_mpi_add_int(&e, &c->grp.P, 1));
    TRY(mbedtls_mpi_shift_r(&e, 2));
    TRY(expmod(c, y, x, &e));
ende:
    mbedtls_mpi_free(&e);
    return rc;
}
/* y2 = x^3 + a*x + b mod p */
static int kurve_y2(struct sae_ctx* c, mbedtls_mpi* y2, const mbedtls_mpi* x) {
    mbedtls_mpi t1, t2, three; int rc = 0;
    mbedtls_mpi_init(&t1); mbedtls_mpi_init(&t2); mbedtls_mpi_init(&three);
    TRY(mbedtls_mpi_lset(&three, 3));
    TRY(expmod(c, &t1, x, &three));
    TRY(mulmod(c, &t2, &c->a, x));
    TRY(addmod(c, &t1, &t1, &t2));
    TRY(addmod(c, y2, &t1, &c->grp.B));
ende:
    mbedtls_mpi_free(&t1); mbedtls_mpi_free(&t2); mbedtls_mpi_free(&three);
    return rc;
}
static int punkt_aus_xy(struct sae_ctx* c, mbedtls_ecp_point* P, const mbedtls_mpi* x, const mbedtls_mpi* y) {
    (void)c; int rc = 0;
    TRY(mbedtls_mpi_copy(&P->X, x));
    TRY(mbedtls_mpi_copy(&P->Y, y));
    TRY(mbedtls_mpi_lset(&P->Z, 1));
ende:
    return rc;
}
static int punkt_summe(struct sae_ctx* c, mbedtls_ecp_point* R, const mbedtls_ecp_point* P, const mbedtls_ecp_point* Q) {
    mbedtls_mpi one; int rc = 0;
    mbedtls_mpi_init(&one);
    TRY(mbedtls_mpi_lset(&one, 1));
    TRY(mbedtls_ecp_muladd(&c->grp, R, &one, P, &one, Q));
ende:
    mbedtls_mpi_free(&one);
    return rc;
}

/* ── PWE: Hunting and Pecking ── */

static int pwe_hnp(struct sae_ctx* c, const uint8_t* pw, size_t pw_len) {
    uint8_t key[12], prime[32];
    int rc = 0;
    mbedtls_mpi x, y, y2;
    mbedtls_mpi_init(&x); mbedtls_mpi_init(&y); mbedtls_mpi_init(&y2);
    TRY(mbedtls_mpi_write_binary(&c->grp.P, prime, 32));
    /* key = MAX(MAC) || MIN(MAC) */
    if (memcmp(c->own_mac, c->peer_mac, 6) > 0) { memcpy(key, c->own_mac, 6); memcpy(key + 6, c->peer_mac, 6); }
    else { memcpy(key, c->peer_mac, 6); memcpy(key + 6, c->own_mac, 6); }
    if (pw_len > 128) { rc = -1; goto ende; }
    uint8_t msg[129];
    memcpy(msg, pw, pw_len);
    int gefunden = 0, ungerade = 0;
    for (int counter = 1; counter <= 200 && !gefunden; counter++) {
        uint8_t seed[32], val[32];
        msg[pw_len] = (uint8_t)counter;
        if (sae_hmac_sha256(key, 12, msg, pw_len + 1, seed) < 0) { rc = -1; goto ende; }
        if (sae_kdf_sha256(seed, 32, "SAE Hunting and Pecking", prime, 32, val, 256) < 0) { rc = -1; goto ende; }
        if (memcmp(val, prime, 32) >= 0) continue;
        TRY(mbedtls_mpi_read_binary(&x, val, 32));
        TRY(kurve_y2(c, &y2, &x));
        int qr = ist_qr(c, &y2);
        if (qr < 0) { rc = -1; goto ende; }
        if (qr) { gefunden = 1; ungerade = seed[31] & 1; }
    }
    if (!gefunden) { rc = -1; goto ende; }
    TRY(wurzel(c, &y, &y2));
    if ((mbedtls_mpi_get_bit(&y, 0) != 0) != (ungerade != 0)) TRY(mbedtls_mpi_sub_mpi(&y, &c->grp.P, &y));
    TRY(punkt_aus_xy(c, &c->pwe, &x, &y));
ende:
    mbedtls_mpi_free(&x); mbedtls_mpi_free(&y); mbedtls_mpi_free(&y2);
    return rc;
}

/* ── PWE: Hash to Element (SSWU, Gruppe 19: z = -10) ── */

static int sswu(struct sae_ctx* c, const mbedtls_mpi* u, mbedtls_ecp_point* out) {
    mbedtls_mpi u2, t1, t2, z, t, x1, x2, gx1, gx2, v, x, y, e, mm, tmp;
    int rc = 0;
    mbedtls_mpi_init(&u2); mbedtls_mpi_init(&t1); mbedtls_mpi_init(&t2); mbedtls_mpi_init(&z); mbedtls_mpi_init(&t);
    mbedtls_mpi_init(&x1); mbedtls_mpi_init(&x2); mbedtls_mpi_init(&gx1); mbedtls_mpi_init(&gx2); mbedtls_mpi_init(&v);
    mbedtls_mpi_init(&x); mbedtls_mpi_init(&y); mbedtls_mpi_init(&e); mbedtls_mpi_init(&mm); mbedtls_mpi_init(&tmp);
    const mbedtls_mpi* p = &c->grp.P;

    TRY(mbedtls_mpi_lset(&z, 10));
    TRY(mbedtls_mpi_sub_mpi(&z, p, &z));            /* z = -10 mod p */
    TRY(mulmod(c, &u2, u, u));                       /* u2 = u^2 */
    TRY(mulmod(c, &t1, &z, &u2));                    /* t1 = z*u^2 */
    TRY(mulmod(c, &t2, &t1, &t1));
    TRY(addmod(c, &mm, &t1, &t2));                   /* m = z u^2 + z^2 u^4 */
    int m_null = (mbedtls_mpi_cmp_int(&mm, 0) == 0);
    TRY(mbedtls_mpi_sub_int(&e, p, 2));
    TRY(expmod(c, &t, &mm, &e));                     /* t = m^(p-2) (0 bei m = 0) */
    /* x1a = b / (z*a) ; x1b = (-b/a) * (1 + t) */
    TRY(mulmod(c, &t1, &z, &c->a));
    TRY(mbedtls_mpi_inv_mod(&t1, &t1, p));
    TRY(mulmod(c, &tmp, &c->grp.B, &t1));            /* tmp = x1a */
    TRY(mbedtls_mpi_sub_mpi(&t1, p, &c->grp.B));     /* -b */
    TRY(mbedtls_mpi_inv_mod(&t2, &c->a, p));
    TRY(mulmod(c, &t1, &t1, &t2));                   /* -b/a */
    TRY(mbedtls_mpi_lset(&t2, 1));
    TRY(addmod(c, &t2, &t2, &t));                    /* 1 + t */
    TRY(mulmod(c, &t1, &t1, &t2));                   /* x1b */
    TRY(mbedtls_mpi_copy(&x1, m_null ? &tmp : &t1));
    TRY(kurve_y2(c, &gx1, &x1));
    TRY(mulmod(c, &t1, &z, &u2));
    TRY(mulmod(c, &x2, &t1, &x1));                   /* x2 = z u^2 x1 */
    TRY(kurve_y2(c, &gx2, &x2));
    int l = ist_qr(c, &gx1);
    if (l < 0) { rc = -1; goto ende; }
    TRY(mbedtls_mpi_copy(&v, l ? &gx1 : &gx2));
    TRY(mbedtls_mpi_copy(&x, l ? &x1 : &x2));
    TRY(wurzel(c, &y, &v));
    if ((mbedtls_mpi_get_bit(u, 0) != 0) != (mbedtls_mpi_get_bit(&y, 0) != 0)) TRY(mbedtls_mpi_sub_mpi(&y, p, &y));
    TRY(punkt_aus_xy(c, out, &x, &y));
ende:
    mbedtls_mpi_free(&u2); mbedtls_mpi_free(&t1); mbedtls_mpi_free(&t2); mbedtls_mpi_free(&z); mbedtls_mpi_free(&t);
    mbedtls_mpi_free(&x1); mbedtls_mpi_free(&x2); mbedtls_mpi_free(&gx1); mbedtls_mpi_free(&gx2); mbedtls_mpi_free(&v);
    mbedtls_mpi_free(&x); mbedtls_mpi_free(&y); mbedtls_mpi_free(&e); mbedtls_mpi_free(&mm); mbedtls_mpi_free(&tmp);
    return rc;
}

static int pwe_h2e(struct sae_ctx* c, const uint8_t* ssid, size_t ssid_len, const uint8_t* pw, size_t pw_len) {
    uint8_t seed[32], pv[48];
    int rc = 0;
    mbedtls_mpi u; mbedtls_ecp_point p1, p2, pt;
    mbedtls_mpi_init(&u); mbedtls_ecp_point_init(&p1); mbedtls_ecp_point_init(&p2); mbedtls_ecp_point_init(&pt);
    if (ssid_len == 0) { rc = -1; goto ende; }
    if (sae_hmac_sha256(ssid, ssid_len, pw, pw_len, seed) < 0) { rc = -1; goto ende; }   /* pwd-seed = HKDF-Extract(ssid, password) */
    if (hkdf_expand_256(seed, "SAE Hash to Element u1 P1", pv, 48) < 0) { rc = -1; goto ende; }
    TRY(mbedtls_mpi_read_binary(&u, pv, 48));
    TRY(mbedtls_mpi_mod_mpi(&u, &u, &c->grp.P));
    TRY(sswu(c, &u, &p1));
    if (hkdf_expand_256(seed, "SAE Hash to Element u2 P2", pv, 48) < 0) { rc = -1; goto ende; }
    TRY(mbedtls_mpi_read_binary(&u, pv, 48));
    TRY(mbedtls_mpi_mod_mpi(&u, &u, &c->grp.P));
    TRY(sswu(c, &u, &p2));
    TRY(punkt_summe(c, &pt, &p1, &p2));              /* PT = P1 + P2 */
    {
        /* val = HMAC(0^32, MAX(MAC) || MIN(MAC)) mod (q-1) + 1 ;  PWE = val * PT */
        uint8_t zero[32] = {0}, macs[12], h[32];
        if (memcmp(c->own_mac, c->peer_mac, 6) > 0) { memcpy(macs, c->own_mac, 6); memcpy(macs + 6, c->peer_mac, 6); }
        else { memcpy(macs, c->peer_mac, 6); memcpy(macs + 6, c->own_mac, 6); }
        if (sae_hmac_sha256(zero, 32, macs, 12, h) < 0) { rc = -1; goto ende; }
        mbedtls_mpi val, qm1;
        mbedtls_mpi_init(&val); mbedtls_mpi_init(&qm1);
        int r2 = mbedtls_mpi_read_binary(&val, h, 32) | mbedtls_mpi_sub_int(&qm1, &c->grp.N, 1) |
                 mbedtls_mpi_mod_mpi(&val, &val, &qm1) | mbedtls_mpi_add_int(&val, &val, 1) |
                 mbedtls_ecp_mul(&c->grp, &c->pwe, &val, &pt, sae_rng, 0);
        mbedtls_mpi_free(&val); mbedtls_mpi_free(&qm1);
        if (r2 != 0) { rc = -1; goto ende; }
    }
ende:
    mbedtls_mpi_free(&u); mbedtls_ecp_point_free(&p1); mbedtls_ecp_point_free(&p2); mbedtls_ecp_point_free(&pt);
    return rc;
}

int sae_pwe_ableiten(struct sae_ctx* c, const uint8_t own_mac[6], const uint8_t peer_mac[6],
                     const uint8_t* ssid, size_t ssid_len, const uint8_t* passwort, size_t pw_len, int h2e) {
    if (!c || !psa_ok_init()) return -1;
    memcpy(c->own_mac, own_mac, 6); memcpy(c->peer_mac, peer_mac, 6);
    c->h2e = h2e ? 1 : 0;
    return h2e ? pwe_h2e(c, ssid, ssid_len, passwort, pw_len) : pwe_hnp(c, passwort, pw_len);
}

int sae_test_pwe(const struct sae_ctx* c, uint8_t out[64]) {
    if (mbedtls_mpi_write_binary(&c->pwe.X, out, 32) || mbedtls_mpi_write_binary(&c->pwe.Y, out + 32, 32)) return -1;
    return 0;
}

/* ── Commit ── */

/* Zufallszahl in [2, r-1] */
static int zufall_2_bis_r1(struct sae_ctx* c, mbedtls_mpi* out, const uint8_t* fest) {
    uint8_t b[32];
    for (int i = 0; i < 100; i++) {
        if (fest) memcpy(b, fest, 32); else if (sae_rng(0, b, 32) != 0) return -1;
        if (mbedtls_mpi_read_binary(out, b, 32) != 0) return -1;
        if (mbedtls_mpi_cmp_int(out, 1) > 0 && mbedtls_mpi_cmp_mpi(out, &c->grp.N) < 0) return 0;
        if (fest) return -1;
    }
    return -1;
}

int sae_commit_erzeugen(struct sae_ctx* c) {
    mbedtls_mpi mask;
    int rc = 0;
    mbedtls_mpi_init(&mask);
    for (int versuch = 0; versuch < 100; versuch++) {
        TRY(zufall_2_bis_r1(c, &c->rnd, g_test_rand));
        TRY(zufall_2_bis_r1(c, &mask, g_test_mask));
        TRY(mbedtls_mpi_add_mpi(&c->own_scalar, &c->rnd, &mask));
        TRY(mbedtls_mpi_mod_mpi(&c->own_scalar, &c->own_scalar, &c->grp.N));
        if (mbedtls_mpi_cmp_int(&c->own_scalar, 1) > 0) break;
        if (g_test_rand) { rc = -1; goto ende; }
        if (versuch == 99) { rc = -1; goto ende; }
    }
    /* COMMIT-ELEMENT = inverse(mask * PWE) = (x, p - y) */
    TRY(mbedtls_ecp_mul(&c->grp, &c->own_elem, &mask, &c->pwe, sae_rng, 0));
    TRY(mbedtls_mpi_sub_mpi(&c->own_elem.Y, &c->grp.P, &c->own_elem.Y));
    c->hat_commit = 1;
ende:
    mbedtls_mpi_free(&mask);
    return rc;
}

size_t sae_commit_schreiben(struct sae_ctx* c, uint8_t* out, size_t kap, const uint8_t* token, size_t token_len) {
    if (!c->hat_commit) return 0;
    size_t need = 2 + 32 + 64 + token_len + (token_len ? 3 : 0);
    if (kap < need) return 0;
    size_t pos = 0;
    out[pos++] = 19; out[pos++] = 0;                          /* Gruppe 19, little-endian */
    if (token && token_len && !c->h2e) { memcpy(out + pos, token, token_len); pos += token_len; }
    if (mbedtls_mpi_write_binary(&c->own_scalar, out + pos, 32)) return 0; pos += 32;
    if (mbedtls_mpi_write_binary(&c->own_elem.X, out + pos, 32)) return 0; pos += 32;
    if (mbedtls_mpi_write_binary(&c->own_elem.Y, out + pos, 32)) return 0; pos += 32;
    if (token && token_len && c->h2e) {                       /* Anti-Clogging-Token-Element (Erweiterungs-ID 93) */
        out[pos++] = 255; out[pos++] = (uint8_t)(1 + token_len); out[pos++] = 93;
        memcpy(out + pos, token, token_len); pos += token_len;
    }
    return pos;
}

static int schluessel_ableiten(struct sae_ctx* c, const uint8_t k[32]) {
    uint8_t zero[32] = {0}, keyseed[32], val[32], keys[64];
    mbedtls_mpi sum; int rc = 0;
    mbedtls_mpi_init(&sum);
    if (sae_hmac_sha256(zero, 32, k, 32, keyseed) < 0) { rc = -1; goto ende; }          /* keyseed = H(0^32, k) */
    TRY(mbedtls_mpi_add_mpi(&sum, &c->own_scalar, &c->peer_scalar));
    TRY(mbedtls_mpi_mod_mpi(&sum, &sum, &c->grp.N));
    TRY(mbedtls_mpi_write_binary(&sum, val, 32));
    if (sae_kdf_sha256(keyseed, 32, "SAE KCK and PMK", val, 32, keys, 512) < 0) { rc = -1; goto ende; }
    memcpy(c->kck, keys, 32); memcpy(c->pmk, keys + 32, 32); memcpy(c->pmkid, val, 16);
ende:
    mbedtls_mpi_free(&sum);
    memset(keyseed, 0, sizeof keyseed); memset(keys, 0, sizeof keys);
    return rc;
}

int sae_commit_lesen(struct sae_ctx* c, const uint8_t* b, size_t len) {
    if (!c->hat_commit) return -1;
    /* Rumpf: Gruppe(2) Scalar(32) Element(64) [weitere Elemente] -- bei HnP mit Token kommt der Token NACH der Gruppe nur beim
     * Senden an den AP; vom AP erhalten wir keinen. */
    if (len < 2 + 32 + 64) return -1;
    if (b[0] != 19 || b[1] != 0) return -1;
    const uint8_t* sc = b + 2; const uint8_t* el = b + 2 + 32;
    int rc = 0;
    mbedtls_mpi px, py; mbedtls_ecp_point K;
    uint8_t kbin[32];
    mbedtls_mpi_init(&px); mbedtls_mpi_init(&py); mbedtls_ecp_point_init(&K);
    TRY(mbedtls_mpi_read_binary(&c->peer_scalar, sc, 32));
    if (mbedtls_mpi_cmp_int(&c->peer_scalar, 1) <= 0 || mbedtls_mpi_cmp_mpi(&c->peer_scalar, &c->grp.N) >= 0) { rc = -1; goto ende; }
    TRY(mbedtls_mpi_read_binary(&px, el, 32));
    TRY(mbedtls_mpi_read_binary(&py, el + 32, 32));
    if (mbedtls_mpi_cmp_mpi(&px, &c->grp.P) >= 0 || mbedtls_mpi_cmp_mpi(&py, &c->grp.P) >= 0) { rc = -1; goto ende; }
    TRY(punkt_aus_xy(c, &c->peer_elem, &px, &py));
    if (mbedtls_ecp_check_pubkey(&c->grp, &c->peer_elem) != 0) { rc = -1; goto ende; }
    /* Spiegelungsangriff: der AP schickt unseren eigenen Commit zurueck */
    if (mbedtls_mpi_cmp_mpi(&c->peer_scalar, &c->own_scalar) == 0 &&
        mbedtls_mpi_cmp_mpi(&c->peer_elem.X, &c->own_elem.X) == 0 && mbedtls_mpi_cmp_mpi(&c->peer_elem.Y, &c->own_elem.Y) == 0) { rc = -1; goto ende; }
    /* K = rand * (peer_scalar * PWE + peer_element) */
    {
        mbedtls_ecp_point t;
        mbedtls_ecp_point_init(&t);
        int r2 = mbedtls_ecp_mul(&c->grp, &t, &c->peer_scalar, &c->pwe, sae_rng, 0);
        if (r2 == 0) r2 = punkt_summe(c, &K, &t, &c->peer_elem);
        mbedtls_ecp_point_free(&t);
        if (r2 != 0) { rc = -1; goto ende; }
    }
    if (mbedtls_ecp_is_zero(&K)) { rc = -1; goto ende; }
    {
        mbedtls_ecp_point k2;
        mbedtls_ecp_point_init(&k2);
        int r2 = mbedtls_ecp_mul(&c->grp, &k2, &c->rnd, &K, sae_rng, 0);
        if (r2 == 0 && mbedtls_ecp_is_zero(&k2)) r2 = -1;
        if (r2 == 0) r2 = mbedtls_mpi_write_binary(&k2.X, kbin, 32);
        mbedtls_ecp_point_free(&k2);
        if (r2 != 0) { rc = -1; goto ende; }
    }
    TRY(schluessel_ableiten(c, kbin));
    c->hat_peer = 1;
ende:
    mbedtls_mpi_free(&px); mbedtls_mpi_free(&py); mbedtls_ecp_point_free(&K);
    memset(kbin, 0, sizeof kbin);
    return rc;
}

/* confirm = HMAC(KCK, sc(2 LE) || scalar1 || elem1(x||y) || scalar2 || elem2(x||y)) */
static int confirm_rechnen(struct sae_ctx* c, uint16_t sc, const mbedtls_mpi* s1, const mbedtls_ecp_point* e1,
                           const mbedtls_mpi* s2, const mbedtls_ecp_point* e2, uint8_t out[32]) {
    uint8_t m[2 + 32 + 64 + 32 + 64];
    size_t p = 0;
    m[p++] = (uint8_t)(sc & 0xFF); m[p++] = (uint8_t)(sc >> 8);
    if (mbedtls_mpi_write_binary(s1, m + p, 32)) return -1; p += 32;
    if (mbedtls_mpi_write_binary(&e1->X, m + p, 32) || mbedtls_mpi_write_binary(&e1->Y, m + p + 32, 32)) return -1; p += 64;
    if (mbedtls_mpi_write_binary(s2, m + p, 32)) return -1; p += 32;
    if (mbedtls_mpi_write_binary(&e2->X, m + p, 32) || mbedtls_mpi_write_binary(&e2->Y, m + p + 32, 32)) return -1; p += 64;
    return sae_hmac_sha256(c->kck, 32, m, p, out);
}

size_t sae_confirm_schreiben(struct sae_ctx* c, uint8_t* out) {
    if (!c->hat_peer) return 0;
    if (c->send_confirm < 0xFFFF) c->send_confirm++;
    out[0] = (uint8_t)(c->send_confirm & 0xFF); out[1] = (uint8_t)(c->send_confirm >> 8);
    if (confirm_rechnen(c, c->send_confirm, &c->own_scalar, &c->own_elem, &c->peer_scalar, &c->peer_elem, out + 2) < 0) return 0;
    return 34;
}

int sae_confirm_pruefen(struct sae_ctx* c, const uint8_t* b, size_t len) {
    if (!c->hat_peer || len < 34) return -1;
    uint8_t v[32];
    uint16_t sc = (uint16_t)(b[0] | (b[1] << 8));
    if (confirm_rechnen(c, sc, &c->peer_scalar, &c->peer_elem, &c->own_scalar, &c->own_elem, v) < 0) return -1;
    uint8_t diff = 0;
    for (int i = 0; i < 32; i++) diff |= (uint8_t)(v[i] ^ b[2 + i]);
    return diff == 0 ? 0 : -1;
}

const uint8_t* sae_pmk(const struct sae_ctx* c) { return c->pmk; }
const uint8_t* sae_pmkid(const struct sae_ctx* c) { return c->pmkid; }
