/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
#include "rofs.h"

int rofs_mounten(int drive, uint64_t lba, struct rofs_vol** out) {
    if (ntfs_ro_mounten(drive, lba, out) == 0) return 0;
    if (ext_ro_mounten(drive, lba, out) == 0) return 0;
    return -1;
}

static char klein(char c) { return (c >= 'A' && c <= 'Z') ? (char)(c + 32) : c; }

/* Wie beim restlichen VFS: Gross-/Kleinschreibung egal; '_' in einem der Namen steht auch fuer ein Zeichen ab 256 (das wir als '_' zeigen). */
int rofs_namen_gleich(const char* a, const char* b) {
    for (;; a++, b++) {
        if (!*a || !*b) return *a == *b;
        if (klein(*a) == klein(*b)) continue;
        if (*a == '_' || *b == '_') continue;
        return 0;
    }
}
