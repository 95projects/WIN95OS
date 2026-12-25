/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
#include "tastcfg.h"
#include "config.h"
#include "keyboard.h"
#include "vfs.h"
#include "osk.h"

#define TASTCFG_PFAD "C:\\WIN95OS\\SYSTEM\\TASTATUR.CFG"
#define TASTCFG_PFAD_ALT "C:\\SYSTEM\\TASTATUR.CFG"   /* bis 23.10.2026 */

void tastcfg_laden(void) {
    struct config_datei cfg;
    config_datei_verlegen(TASTCFG_PFAD, TASTCFG_PFAD_ALT);
    if (config_laden(TASTCFG_PFAD, &cfg) != 0) return;
    const char* o = config_wert(&cfg, "BILDSCHIRMTASTATUR");
    osk_deaktiviert_setzen(o && o[0] == 'A' && o[1] == 'U' && o[2] == 'S');
    const char* w = config_wert(&cfg, "LAYOUT");
    if (!w) return;
    int i = keyboard_layout_suchen(w);
    if (i >= 0) keyboard_layout_setzen(i);
}

int tastcfg_speichern(int layout_index) {
    struct config_datei cfg;
    config_datei_verlegen(TASTCFG_PFAD, TASTCFG_PFAD_ALT);
    config_laden(TASTCFG_PFAD, &cfg);
    const char* k = keyboard_layout_kurz(layout_index);
    if (!k) return -1;
    config_setzen(&cfg, "LAYOUT", k);
    vfs_mkdir("C:\\WIN95OS"); vfs_mkdir("C:\\WIN95OS\\SYSTEM");
    return config_speichern(TASTCFG_PFAD, &cfg);
}

int tastcfg_osk_speichern(int deaktiviert) {
    struct config_datei cfg;
    config_datei_verlegen(TASTCFG_PFAD, TASTCFG_PFAD_ALT);
    config_laden(TASTCFG_PFAD, &cfg);
    config_setzen(&cfg, "BILDSCHIRMTASTATUR", deaktiviert ? "AUS" : "AUTO");
    vfs_mkdir("C:\\WIN95OS"); vfs_mkdir("C:\\WIN95OS\\SYSTEM");
    return config_speichern(TASTCFG_PFAD, &cfg);
}
