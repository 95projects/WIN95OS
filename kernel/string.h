/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
#ifndef STRING_H
#define STRING_H

#include <stdint.h>
#include <stddef.h>

void*  memset(void* dest, int val, size_t count);
void*  memcpy(void* dest, const void* src, size_t count);
void*  memmove(void* dest, const void* src, size_t count);
int    memcmp(const void* a, const void* b, size_t count);
size_t strlen(const char* str);
char*  strcpy(char* dest, const char* src);
int    strcmp(const char* a, const char* b);
char*  strstr(const char* heuhaufen, const char* nadel);
char*  strchr(const char* text, int gesucht);

#endif /* STRING_H */
