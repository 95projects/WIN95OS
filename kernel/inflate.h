/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
#ifndef INFLATE_H
#define INFLATE_H
#include <stdint.h>
/* Entpackt gzip (RFC 1952), zlib (RFC 1950) oder rohes Deflate (RFC 1951) in einem Zug. modus: 0 = gzip, 1 = zlib/"deflate" (HTTP: zlib-Kopf, notfalls roh),
 * 2 = automatisch. Rueckgabe: 0 = vollstaendig entpackt, 1 = Ausgabe voll (abgeschnitten), -1 = Datenfehler (bis dahin Entpacktes steht in out). *out_len = Bytes. */
int inflate_entpacken(const uint8_t* ein, uint32_t ein_len, uint8_t* aus, uint32_t aus_cap, uint32_t* aus_len, int modus);
#endif
