/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
#include "skalierung.h"
#include "framebuffer.h"
#include "cursor.h"
#include "mouse.h"
#include "console.h"
#include "desktop.h"
#include "wm.h"
#include "config.h"
#include "vfs.h"

#define SKALIERUNG_PFAD "C:\\WIN95OS\\SYSTEM\\SKALIERUNG.CFG"
#define SKALIERUNG_PFAD_ALT "C:\\SYSTEM\\SKALIERUNG.CFG"   /* bis 23.10.2026 */

const uint16_t skalierung_stufen[] = { 100, 125, 150, 175, 200, 250, 300, 400 };
const int skalierung_stufen_anzahl = 8;

static void neu_uebernehmen(uint32_t alt_w, uint32_t alt_h) {
    mouse_skalierung_geaendert(alt_w, alt_h);
    console_groesse_neu();
    desktop_icons_einpassen();
    wm_bildschirm_geaendert();
}

int skalierung_anwenden(uint32_t prozent) {
    uint32_t alt_w = fb_get_width(), alt_h = fb_get_height();
    cursor_hide();                                   /* gesicherten Hintergrund noch in den alten Puffer zurueck */
    if (fb_skalierung_setzen(prozent) != 0) return -1;
    neu_uebernehmen(alt_w, alt_h);
    return 0;
}

/* Drehung 0..3 (0/90/180/270 Grad im Uhrzeigersinn); kuerzt die Skalierung bei Bedarf auf das Maximum der neuen Ausrichtung. */
int skalierung_drehung_anwenden(uint32_t drehung) {
    uint32_t alt_w = fb_get_width(), alt_h = fb_get_height();
    cursor_hide();
    if (fb_drehung_setzen(drehung) != 0) return -1;
    neu_uebernehmen(alt_w, alt_h);
    return 0;
}

/* Speichert die aktuelle Stufe und Drehung. */
int skalierung_speichern(void) {
    struct config_datei cfg;
    config_datei_verlegen(SKALIERUNG_PFAD, SKALIERUNG_PFAD_ALT);
    config_laden(SKALIERUNG_PFAD, &cfg);
    config_setzen_zahl(&cfg, "PROZENT", (int64_t)fb_skalierung_lesen());
    config_setzen_zahl(&cfg, "DREHUNG", (int64_t)fb_drehung_lesen() * 90);
    vfs_mkdir("C:\\WIN95OS"); vfs_mkdir("C:\\WIN95OS\\SYSTEM");
    return config_speichern(SKALIERUNG_PFAD, &cfg);
}

void skalierung_laden(void) {
    struct config_datei cfg;
    config_datei_verlegen(SKALIERUNG_PFAD, SKALIERUNG_PFAD_ALT);
    if (config_laden(SKALIERUNG_PFAD, &cfg) != 0) return;
    int64_t p = config_wert_zahl(&cfg, "PROZENT", 100);
    int64_t d = config_wert_zahl(&cfg, "DREHUNG", 0);
    if (d == 90 || d == 180 || d == 270) skalierung_drehung_anwenden((uint32_t)(d / 90));
    if (p <= 100) return;
    uint32_t max = fb_skalierung_max();
    if (p > (int64_t)max) p = max;                   /* anderer/kleinerer Bildschirm als beim Speichern */
    skalierung_anwenden((uint32_t)p);
}
