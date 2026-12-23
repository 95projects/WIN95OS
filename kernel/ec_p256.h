/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
#ifndef EC_P256_H
#define EC_P256_H
#include <stdint.h>
/* NIST P-256 (secp256r1) ueber PSA/mbedTLS fuer WebAuthn und Web Crypto. Alle Rueckgaben: 0 = ok, -1 = Fehler. */
int ec_p256_neu(uint8_t priv[32], uint8_t pub[65]);                                   /* Schluesselpaar; pub unkomprimiert (04 || X || Y) */
int ec_p256_signieren(const uint8_t priv[32], const uint8_t hash[32], uint8_t sig[64]);   /* ECDSA, Ergebnis r || s */
int ec_p256_pruefen(const uint8_t pub[65], const uint8_t hash[32], const uint8_t sig[64]);   /* 0 = Unterschrift gueltig */
int ec_p256_ecdh(const uint8_t priv[32], const uint8_t pub[65], uint8_t out[32]);
int ec_p256_zufall(void* out, int n);
#endif
