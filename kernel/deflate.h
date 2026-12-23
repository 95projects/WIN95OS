/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
#ifndef DEFLATE_H
#define DEFLATE_H
#include <stdint.h>
/* Packt ein..n als zlib-Datenstrom (RFC 1950) nach aus (cap Byte). Laenge oder -1 (Puffer zu klein / kein Speicher). */
int zlib_packen(const uint8_t* ein, uint32_t n, uint8_t* aus, uint32_t cap);
/* Genug Platz fuer jeden Fall (feste Codes: hoechstens 9 Bit je Byte) */
#define ZLIB_PACKEN_MAX(n) ((n) + (n) / 8 + 64)
#endif
