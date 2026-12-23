/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
#include "installer.h"
#include "blockdev.h"
#include "gpt.h"
#include "vfs.h"

void installer_platten_ermitteln(struct installer_uebersicht* out) {
    out->anzahl = 0;

    int boot_ata_drive = vfs_laufwerk_ata_drive('C');

    int n = blockdev_anzahl();
    for (int i = 0; i < n && out->anzahl < INSTALLER_MAX_PLATTEN; i++) {
        const struct blockdev* bd = blockdev_get(i);
        if (!bd) continue;

        struct installer_platte* p = &out->platten[out->anzahl];

        int j = 0;
        for (; j < 15 && bd->name[j]; j++) p->name[j] = bd->name[j];
        p->name[j] = '\0';

        p->sektoren      = bd->sectors;
        p->sektorgroesse = bd->sector_size;
        p->ata_drive     = bd->ata_drive;

        /* Bootmedium: dieselbe ata_drive-Nummer wie C:. -1 (kein C:
         * gemountet, sollte in der Praxis nie vorkommen) trifft nie
         * auf eine echte Platte zu, ist also automatisch sicher. */
        p->ist_bootmedium = (bd->ata_drive == boot_ata_drive);

        gpt_lesen(bd->ata_drive, &p->gpt);

        out->anzahl++;
    }
}
