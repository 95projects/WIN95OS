/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
#pragma once
#include <stdint.h>
#include "netdev.h"
struct http_antwort { int status_code; uint32_t body_len; int body_abgeschnitten; };
int http_get(struct netdev* dev, const char* url, uint8_t* p, uint32_t n, struct http_antwort* a);
void http_zusatz_setzen(const char* z);
int http_antwort_kopf(char* out, int max);
const char* http_letzte_url(void);
