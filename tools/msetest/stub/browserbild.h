/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
#pragma once
#include <stdint.h>
#include <stdlib.h>
static inline void* browserbild_puffer(uint64_t b, uint64_t* s) { *s = (b + 4095) / 4096; return malloc(b); }
static inline void browserbild_puffer_frei(void* p, uint64_t s) { (void)s; free(p); }
