/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
#ifndef SPRACHE_TAB_H
#define SPRACHE_TAB_H
struct sprache_eintrag { const char* de; const char* en; };
extern const struct sprache_eintrag sprache_tab[];
extern const int sprache_tab_anzahl;
#endif
