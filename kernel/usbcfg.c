/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
#include "config.h"
#include "usbcfg.h"
#include "vfs.h"
#include "string.h"

int usb_einstellungen_laden(struct usb_einstellungen* out) {
    config_datei_verlegen(USBCFG_PFAD, USBCFG_PFAD_ALT);
    int fd = vfs_open(USBCFG_PFAD);
    if (fd < 0) {
        /* Kein Fehler — ganz normaler Zustand vor der ersten
         * Aenderung, siehe usbcfg.h. */
        memset(out, 0, sizeof(*out));
        return 0;
    }
    int n = vfs_read(fd, out, sizeof(*out));
    vfs_close(fd);
    if (n != (int)sizeof(*out)) {
        memset(out, 0, sizeof(*out));
    }
    return 0;
}

int usb_einstellungen_speichern(const struct usb_einstellungen* e) {
    vfs_mkdir("C:\\WIN95OS");
    vfs_delete(USBCFG_PFAD);
    if (vfs_create(USBCFG_PFAD) != 0) return -1;

    int fd = vfs_open(USBCFG_PFAD);
    if (fd < 0) return -1;
    int n = vfs_write(fd, e, sizeof(*e));
    vfs_close(fd);
    return (n == (int)sizeof(*e)) ? 0 : -1;
}
