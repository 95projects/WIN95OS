/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
#pragma once
#include <stdlib.h>
#include <stdint.h>
#define PAGE_SIZE 4096
static inline void* pmm_alloc_pages(uint64_t n) { return calloc(1, (size_t)n * PAGE_SIZE); }
static inline void pmm_free_pages_range(void* p, uint64_t n) { (void)n; free(p); }
