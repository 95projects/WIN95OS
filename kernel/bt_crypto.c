/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
#include "bt_crypto.h"
#include <string.h>

#ifdef BT_CRYPTO_HOST
#include <openssl/evp.h>
#include <openssl/rand.h>
int bt_zufall(void* out, int n) { return RAND_bytes(out, n) == 1 ? 0 : -1; }
static void aes_msb(const uint8_t* key, const uint8_t* in, uint8_t* out) {
    EVP_CIPHER_CTX* c = EVP_CIPHER_CTX_new(); int l;
    EVP_EncryptInit_ex(c, EVP_aes_128_ecb(), 0, key, 0); EVP_CIPHER_CTX_set_padding(c, 0);
    EVP_EncryptUpdate(c, out, &l, in, 16); EVP_CIPHER_CTX_free(c);
}
int bt_ecdh_paar_neu(uint8_t* x, uint8_t* y) { (void)x; (void)y; return -1; }
int bt_ecdh_geheimnis(const uint8_t* a, const uint8_t* b, uint8_t* c) { (void)a; (void)b; (void)c; return -1; }
void bt_ecdh_vergessen(void) {}
#else
#include "psa/crypto.h"

static int psa_bereit;
static void psa_sicher(void) { if (!psa_bereit) { if (psa_crypto_init() == PSA_SUCCESS) psa_bereit = 1; } }

int bt_zufall(void* out, int n) {
    psa_sicher();
    return psa_generate_random(out, (size_t)n) == PSA_SUCCESS ? 0 : -1;
}

static void aes_msb(const uint8_t* key, const uint8_t* in, uint8_t* out) {
    psa_sicher();
    psa_key_attributes_t a = PSA_KEY_ATTRIBUTES_INIT;
    psa_set_key_type(&a, PSA_KEY_TYPE_AES);
    psa_set_key_bits(&a, 128);
    psa_set_key_usage_flags(&a, PSA_KEY_USAGE_ENCRYPT);
    psa_set_key_algorithm(&a, PSA_ALG_ECB_NO_PADDING);
    psa_key_id_t id = 0; size_t l = 0;
    memset(out, 0, 16);
    if (psa_import_key(&a, key, 16, &id) != PSA_SUCCESS) return;
    psa_cipher_encrypt(id, PSA_ALG_ECB_NO_PADDING, in, 16, out, 16, &l);
    psa_destroy_key(id);
}

static psa_key_id_t ecdh_schluessel;

static void umkehren(const uint8_t* in, uint8_t* out, int n) { for (int i = 0; i < n; i++) out[i] = in[n - 1 - i]; }

int bt_ecdh_paar_neu(uint8_t* x, uint8_t* y) {
    psa_sicher();
    bt_ecdh_vergessen();
    psa_key_attributes_t a = PSA_KEY_ATTRIBUTES_INIT;
    psa_set_key_type(&a, PSA_KEY_TYPE_ECC_KEY_PAIR(PSA_ECC_FAMILY_SECP_R1));
    psa_set_key_bits(&a, 256);
    psa_set_key_usage_flags(&a, PSA_KEY_USAGE_DERIVE);
    psa_set_key_algorithm(&a, PSA_ALG_ECDH);
    if (psa_generate_key(&a, &ecdh_schluessel) != PSA_SUCCESS) { ecdh_schluessel = 0; return -1; }
    uint8_t pub[65]; size_t l = 0;
    if (psa_export_public_key(ecdh_schluessel, pub, sizeof(pub), &l) != PSA_SUCCESS || l != 65) return -1;
    umkehren(pub + 1, x, 32); umkehren(pub + 33, y, 32);
    return 0;
}

int bt_ecdh_geheimnis(const uint8_t* fx, const uint8_t* fy, uint8_t* dhkey) {
    if (!ecdh_schluessel) return -1;
    uint8_t pub[65]; pub[0] = 4;
    umkehren(fx, pub + 1, 32); umkehren(fy, pub + 33, 32);
    uint8_t g[32]; size_t l = 0;
    if (psa_raw_key_agreement(PSA_ALG_ECDH, ecdh_schluessel, pub, 65, g, sizeof(g), &l) != PSA_SUCCESS || l != 32) return -1;
    umkehren(g, dhkey, 32);
    return 0;
}

void bt_ecdh_vergessen(void) {
    if (ecdh_schluessel) { psa_destroy_key(ecdh_schluessel); ecdh_schluessel = 0; }
}
#endif

#ifdef BT_CRYPTO_HOST
static void umkehren(const uint8_t* in, uint8_t* out, int n) { for (int i = 0; i < n; i++) out[i] = in[n - 1 - i]; }
#endif

void bt_e(const uint8_t* key, const uint8_t* in, uint8_t* out) {
    uint8_t k[16], p[16], o[16];
    umkehren(key, k, 16); umkehren(in, p, 16);
    aes_msb(k, p, o);
    umkehren(o, out, 16);
}

static void xor16(const uint8_t* a, const uint8_t* b, uint8_t* o) { for (int i = 0; i < 16; i++) o[i] = a[i] ^ b[i]; }

void bt_c1(const uint8_t* k, const uint8_t* r, const uint8_t* preq, const uint8_t* pres,
           uint8_t iat, uint8_t rat, const uint8_t* ia, const uint8_t* ra, uint8_t* out) {
    uint8_t p1[16], p2[16], t[16];
    p1[0] = iat; p1[1] = rat; memcpy(p1 + 2, preq, 7); memcpy(p1 + 9, pres, 7);
    memcpy(p2, ra, 6); memcpy(p2 + 6, ia, 6); memset(p2 + 12, 0, 4);
    xor16(r, p1, t); bt_e(k, t, t);
    xor16(t, p2, t); bt_e(k, t, out);
}

void bt_s1(const uint8_t* k, const uint8_t* r1, const uint8_t* r2, uint8_t* out) {
    uint8_t r[16];
    memcpy(r, r2, 8); memcpy(r + 8, r1, 8);
    bt_e(k, r, out);
}

/* AES-CMAC (RFC 4493), Schluessel und Ergebnis in Rechenreihenfolge (MSB zuerst) */
static void lsh1(const uint8_t* in, uint8_t* out) {
    uint8_t ueber = 0;
    for (int i = 15; i >= 0; i--) { uint8_t n = (uint8_t)((in[i] << 1) | ueber); ueber = in[i] >> 7; out[i] = n; }
}

void bt_aes_cmac(const uint8_t* key, const uint8_t* m, int n, uint8_t* out) {
    uint8_t L[16], K1[16], K2[16], zero[16] = {0};
    aes_msb(key, zero, L);
    lsh1(L, K1); if (L[0] & 0x80) K1[15] ^= 0x87;
    lsh1(K1, K2); if (K1[0] & 0x80) K2[15] ^= 0x87;
    int blocks = (n + 15) / 16, vollstaendig = (n > 0 && n % 16 == 0);
    if (blocks == 0) { blocks = 1; vollstaendig = 0; }
    uint8_t x[16] = {0}, y[16], last[16];
    for (int i = 0; i < blocks - 1; i++) { xor16(x, m + i * 16, y); aes_msb(key, y, x); }
    int rest = n - (blocks - 1) * 16;
    if (vollstaendig) { for (int i = 0; i < 16; i++) last[i] = m[(blocks - 1) * 16 + i] ^ K1[i]; }
    else {
        uint8_t pad[16]; memset(pad, 0, 16);
        if (rest > 0) memcpy(pad, m + (blocks - 1) * 16, (size_t)rest);
        pad[rest] = 0x80;
        xor16(pad, K2, last);
    }
    xor16(x, last, y);
    aes_msb(key, y, out);
}

void bt_f4(const uint8_t* u, const uint8_t* v, const uint8_t* x, uint8_t z, uint8_t* out) {
    uint8_t m[65], k[16], o[16];
    umkehren(u, m, 32); umkehren(v, m + 32, 32); m[64] = z;
    umkehren(x, k, 16);
    bt_aes_cmac(k, m, 65, o);
    umkehren(o, out, 16);
}

void bt_f5(const uint8_t* w, const uint8_t* n1, const uint8_t* n2, const uint8_t* a1, const uint8_t* a2,
           uint8_t* mackey, uint8_t* ltk) {
    static const uint8_t salt[16] = { 0x6C,0x88,0x83,0x91,0xAA,0xF5,0xA5,0x38,0x60,0x37,0x0B,0xDB,0x5A,0x60,0x83,0xBE };
    uint8_t wm[32], t[16], m[53], o[16];
    umkehren(w, wm, 32);
    bt_aes_cmac(salt, wm, 32, t);
    m[0] = 0; m[1] = 'b'; m[2] = 't'; m[3] = 'l'; m[4] = 'e';
    umkehren(n1, m + 5, 16); umkehren(n2, m + 21, 16);
    umkehren(a1, m + 37, 7); umkehren(a2, m + 44, 7);
    m[51] = 1; m[52] = 0;
    bt_aes_cmac(t, m, 53, o); umkehren(o, mackey, 16);
    m[0] = 1;
    bt_aes_cmac(t, m, 53, o); umkehren(o, ltk, 16);
}

void bt_f6(const uint8_t* w, const uint8_t* n1, const uint8_t* n2, const uint8_t* r, const uint8_t* iocap3,
           const uint8_t* a1, const uint8_t* a2, uint8_t* out) {
    uint8_t m[65], k[16], o[16];
    umkehren(n1, m, 16); umkehren(n2, m + 16, 16); umkehren(r, m + 32, 16);
    umkehren(iocap3, m + 48, 3); umkehren(a1, m + 51, 7); umkehren(a2, m + 58, 7);
    umkehren(w, k, 16);
    bt_aes_cmac(k, m, 65, o);
    umkehren(o, out, 16);
}
