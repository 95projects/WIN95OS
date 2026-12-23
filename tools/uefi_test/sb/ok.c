/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
typedef unsigned short W; struct TO { unsigned long long r; unsigned long long (*out)(struct TO*, W*); };
struct ST { unsigned char h[24]; W* v; unsigned d[2]; unsigned long long a; void* b; unsigned long long c; struct TO* cout; };
unsigned long long efi_main(void* i, struct ST* st) { st->cout->out(st->cout, L"HALLO AUS GELADENEM PROGRAMM\r\n"); return 0; }
