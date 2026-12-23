/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
#include "display.h"
#include "vfs.h"
#include "string.h"

/*
 * Verwaltung der Bildschirmauflösungen.
 *
 * Die Liste kommt vom Bootloader — er hat UEFI GOP gefragt, was
 * die Grafikkarte kann. Nach ExitBootServices lässt sich der Modus
 * nicht mehr ändern, deshalb geht ein Wechsel nur über eine
 * Konfigurationsdatei und einen Neustart.
 */

static struct video_mode modes[MAX_VIDEO_MODES];
static uint32_t mode_count  = 0;
static uint32_t mode_active = 0;

void display_init(struct boot_info* binfo) {
    if (!binfo) return;

    mode_count = binfo->video_mode_count;
    if (mode_count > MAX_VIDEO_MODES) mode_count = MAX_VIDEO_MODES;

    for (uint32_t i = 0; i < mode_count; i++) {
        modes[i] = binfo->video_modes[i];
    }

    mode_active = binfo->video_mode_active;
    if (mode_active >= mode_count) mode_active = 0;
}

uint32_t display_mode_count(void)  { return mode_count; }
uint32_t display_active_mode(void) { return mode_active; }

int display_get_mode(uint32_t index, uint32_t* width, uint32_t* height) {
    if (index >= mode_count) return 0;
    if (width)  *width  = modes[index].width;
    if (height) *height = modes[index].height;
    return 1;
}

/* Zahl als Text anhängen. Gibt die neue Position zurück. */
static int zahl_anhaengen(char* out, int pos, uint32_t wert, int max_len) {
    char ziffern[12];
    int n = 0;

    if (wert == 0) {
        ziffern[n++] = '0';
    } else {
        while (wert > 0 && n < 11) {
            ziffern[n++] = (char)('0' + (wert % 10));
            wert /= 10;
        }
    }

    for (int i = n - 1; i >= 0 && pos < max_len - 1; i--) {
        out[pos++] = ziffern[i];
    }
    return pos;
}

void display_current_text(char* out, int max_len) {
    if (!out || max_len < 4) return;

    uint32_t w = 0, h = 0;
    if (!display_get_mode(mode_active, &w, &h)) {
        out[0] = '?';
        out[1] = 0;
        return;
    }

    int pos = zahl_anhaengen(out, 0, w, max_len);
    if (pos < max_len - 1) out[pos++] = 'x';
    pos = zahl_anhaengen(out, pos, h, max_len);
    out[pos] = 0;
}

int display_set_mode(uint32_t index) {
    if (index >= mode_count) return -1;

    char text[16];
    uint32_t w = modes[index].width;
    uint32_t h = modes[index].height;

    int pos = zahl_anhaengen(text, 0, w, sizeof(text));
    if (pos < (int)sizeof(text) - 1) text[pos++] = 'x';
    pos = zahl_anhaengen(text, pos, h, sizeof(text));
    text[pos++] = '\n';
    text[pos]   = 0;

    /* Verzeichnis anlegen, falls es fehlt — Fehler dabei sind
     * kein Problem, es könnte ja schon existieren. */
    vfs_mkdir("\\EFI");
    vfs_mkdir("\\EFI\\WIN95OS");

    const char* pfad = "\\EFI\\WIN95OS\\ANZEIGE.CFG";

    if (!vfs_exists(pfad)) {
        if (vfs_create(pfad) != 0) return -1;
    }

    int fd = vfs_open(pfad);
    if (fd < 0) return -1;

    int geschrieben = vfs_write(fd, text, pos);
    vfs_close(fd);

    return (geschrieben == pos) ? 0 : -1;
}
