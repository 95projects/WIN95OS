/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
#ifndef BT_CRYPTO_H
#define BT_CRYPTO_H

#include <stdint.h>

/*
 * Kryptografie fuer die LE-Kopplung (Security Manager Protocol). Alle Werte stehen in der Byte-Reihenfolge,
 * in der sie ueber die Luft gehen (niedrigstwertiges Byte zuerst); die Umkehrung in die Rechenreihenfolge
 * der Spezifikation geschieht hier drin.
 */
int  bt_zufall(void* out, int n);                                   /* 0 = ok */
void bt_e(const uint8_t* key, const uint8_t* in, uint8_t* out);     /* AES-128, Sicherheitsfunktion e */

/* Legacy Pairing */
void bt_c1(const uint8_t* k, const uint8_t* r, const uint8_t* preq, const uint8_t* pres,
           uint8_t iat, uint8_t rat, const uint8_t* ia, const uint8_t* ra, uint8_t* out);
void bt_s1(const uint8_t* k, const uint8_t* r1, const uint8_t* r2, uint8_t* out);

/* Secure Connections */
void bt_aes_cmac(const uint8_t* key_msb, const uint8_t* m, int n, uint8_t* out_msb);
void bt_f4(const uint8_t* u, const uint8_t* v, const uint8_t* x, uint8_t z, uint8_t* out);
void bt_f5(const uint8_t* w, const uint8_t* n1, const uint8_t* n2, const uint8_t* a1, const uint8_t* a2,
           uint8_t* mackey, uint8_t* ltk);
void bt_f6(const uint8_t* w, const uint8_t* n1, const uint8_t* n2, const uint8_t* r, const uint8_t* iocap3,
           const uint8_t* a1, const uint8_t* a2, uint8_t* out);

/* ECDH (P-256). Oeffentlicher Schluessel als X und Y (je 32 Byte, Luft-Reihenfolge). */
int  bt_ecdh_paar_neu(uint8_t* x, uint8_t* y);
int  bt_ecdh_geheimnis(const uint8_t* fern_x, const uint8_t* fern_y, uint8_t* dhkey);   /* 0 = ok, -1 = ungueltiger Punkt */
void bt_ecdh_vergessen(void);

#endif
