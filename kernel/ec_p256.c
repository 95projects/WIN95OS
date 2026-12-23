/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
#include "ec_p256.h"
#include "psa/crypto.h"
#include <string.h>
#include "serial.h"
static void dbg(const char* w, long st) { char z[64]; int k = 0; while (*w) z[k++] = *w++; z[k++] = ' '; if (st < 0) { z[k++] = '-'; st = -st; } char t[12]; int n = 0; do { t[n++] = (char)('0' + st % 10); st /= 10; } while (st); while (n) z[k++] = t[--n]; z[k++] = '\n'; z[k] = 0; serial_debug_print(z); }

static int bereit;
static int init(void) { if (!bereit) { if (psa_crypto_init() != PSA_SUCCESS) return -1; bereit = 1; } return 0; }

int ec_p256_zufall(void* out, int n) { if (init()) return -1; return psa_generate_random(out, (size_t)n) == PSA_SUCCESS ? 0 : -1; }

int ec_p256_neu(uint8_t priv[32], uint8_t pub[65]) {
    if (init()) return -1;
    /* Der private Skalar wird selbst gewuerfelt (Export privater Schluessel ist in dieser PSA-Konfiguration nicht verfuegbar) und importiert; ungueltige Werte werden neu gezogen. */
    for (int versuch = 0; versuch < 8; versuch++) {
        if (psa_generate_random(priv, 32) != PSA_SUCCESS) return -1;
        psa_key_attributes_t a = PSA_KEY_ATTRIBUTES_INIT; psa_key_id_t id = 0; size_t l = 0;
        psa_set_key_type(&a, PSA_KEY_TYPE_ECC_KEY_PAIR(PSA_ECC_FAMILY_SECP_R1)); psa_set_key_bits(&a, 256);
        psa_set_key_usage_flags(&a, PSA_KEY_USAGE_SIGN_HASH); psa_set_key_algorithm(&a, PSA_ALG_ECDSA(PSA_ALG_SHA_256));
        psa_status_t st = psa_import_key(&a, priv, 32, &id);
        if (st != PSA_SUCCESS) { if (st == PSA_ERROR_INVALID_ARGUMENT) continue; dbg("[ec] import", st); return -1; }
        st = psa_export_public_key(id, pub, 65, &l); psa_destroy_key(id);
        if (st == PSA_SUCCESS && l == 65) return 0;
        dbg("[ec] pubexport", st); return -1;
    }
    return -1;
}

static int laden(const uint8_t priv[32], psa_algorithm_t alg, psa_key_usage_t use, psa_key_id_t* id) {
    psa_key_attributes_t a = PSA_KEY_ATTRIBUTES_INIT;
    psa_set_key_type(&a, PSA_KEY_TYPE_ECC_KEY_PAIR(PSA_ECC_FAMILY_SECP_R1)); psa_set_key_bits(&a, 256);
    psa_set_key_usage_flags(&a, use); psa_set_key_algorithm(&a, alg);
    return psa_import_key(&a, priv, 32, id) == PSA_SUCCESS ? 0 : -1;
}

int ec_p256_signieren(const uint8_t priv[32], const uint8_t hash[32], uint8_t sig[64]) {
    if (init()) return -1;
    psa_key_id_t id = 0; size_t l = 0; int r = -1;
    if (laden(priv, PSA_ALG_ECDSA(PSA_ALG_SHA_256), PSA_KEY_USAGE_SIGN_HASH, &id)) return -1;
    if (psa_sign_hash(id, PSA_ALG_ECDSA(PSA_ALG_SHA_256), hash, 32, sig, 64, &l) == PSA_SUCCESS && l == 64) r = 0;
    psa_destroy_key(id); return r;
}

int ec_p256_pruefen(const uint8_t pub[65], const uint8_t hash[32], const uint8_t sig[64]) {
    if (init()) return -1;
    psa_key_attributes_t a = PSA_KEY_ATTRIBUTES_INIT; psa_key_id_t id = 0; int r = -1;
    psa_set_key_type(&a, PSA_KEY_TYPE_ECC_PUBLIC_KEY(PSA_ECC_FAMILY_SECP_R1)); psa_set_key_bits(&a, 256);
    psa_set_key_usage_flags(&a, PSA_KEY_USAGE_VERIFY_HASH); psa_set_key_algorithm(&a, PSA_ALG_ECDSA(PSA_ALG_SHA_256));
    if (psa_import_key(&a, pub, 65, &id) != PSA_SUCCESS) return -1;
    if (psa_verify_hash(id, PSA_ALG_ECDSA(PSA_ALG_SHA_256), hash, 32, sig, 64) == PSA_SUCCESS) r = 0;
    psa_destroy_key(id); return r;
}

int ec_p256_ecdh(const uint8_t priv[32], const uint8_t pub[65], uint8_t out[32]) {
    if (init()) return -1;
    psa_key_id_t id = 0; size_t l = 0; int r = -1;
    if (laden(priv, PSA_ALG_ECDH, PSA_KEY_USAGE_DERIVE, &id)) return -1;
    if (psa_raw_key_agreement(PSA_ALG_ECDH, id, pub, 65, out, 32, &l) == PSA_SUCCESS && l == 32) r = 0;
    psa_destroy_key(id); return r;
}
