/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
/* Hauptbildschirm speichern und beim Start anwenden (C:\WIN95OS\MONITORE.CFG, Schluessel HAUPT = Nummer des Bildschirms in der
 * Reihenfolge des Bootloaders, 0-basiert). Die Wahl wirkt beim naechsten Start. */
#include "monitore.h"
#include "framebuffer.h"
#include "config.h"
#include "vfs.h"
#include "cursor.h"
#include "mouse.h"
#include "console.h"
#include "desktop.h"
#include "wm.h"

#define MONITORE_PFAD "C:\\WIN95OS\\SYSTEM\\MONITORE.CFG"

int monitore_haupt_speichern(int phys) {
    if (phys < 0 || phys >= monitore_zahl()) return -1;
    struct config_datei cfg;
    config_laden(MONITORE_PFAD, &cfg);
    config_setzen_zahl(&cfg, "HAUPT", phys);
    vfs_mkdir("C:\\WIN95OS"); vfs_mkdir("C:\\WIN95OS\\SYSTEM");
    return config_speichern(MONITORE_PFAD, &cfg);
}

void monitore_haupt_laden(void) {
    if (!fb_mehrere_bildschirme()) return;
    struct config_datei cfg;
    if (config_laden(MONITORE_PFAD, &cfg) != 0) return;
    int64_t p = config_wert_zahl(&cfg, "HAUPT", 0);
    if (p <= 0 || p >= monitore_zahl() || p == monitore_haupt_lesen()) return;   /* 0 = Reihenfolge des Bootloaders: nichts zu tun */
    cursor_hide();
    if (fb_haupt_setzen((int)p) != 0) return;
    int32_t cx = (int32_t)fb_get_width() / 2, cy = (int32_t)fb_get_height() / 2;
    mouse_position_inject(cx, cy, 0);
    console_groesse_neu();
    desktop_icons_einpassen();
    wm_bildschirm_geaendert();
}
