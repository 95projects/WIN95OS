/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
#ifndef BROWSERDATEN_SEITEN_H
#define BROWSERDATEN_SEITEN_H
struct bd_seite { const char* name; const char* html; unsigned laenge; };
extern const struct bd_seite bd_seiten[];
#endif
