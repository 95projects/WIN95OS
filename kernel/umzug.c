/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
#include "umzug.h"
#include "vfs.h"
#include "string.h"

#define UMZUG_TIEFE 8

static void anhaengen(char* out, int max, const char* a, const char* b, const char* c) {
    int n = 0;
    for (; *a && n < max - 1; a++) out[n++] = *a;
    for (; *b && n < max - 1; b++) out[n++] = *b;
    for (; *c && n < max - 1; c++) out[n++] = *c;
    out[n] = 0;
}

/* Alles unter "alt" muss unter "neu" bytegleich vorhanden sein */
static int baum_gleich(const char* alt, const char* neu, int tiefe) {
    struct vfs_dirent info, e;
    if (vfs_stat(alt, &info) != 0) return 0;
    if (!(info.attributes & VFS_ATTR_DIRECTORY)) return vfs_dateien_vergleichen(alt, neu) == 0;
    if (tiefe >= UMZUG_TIEFE || vfs_stat(neu, &info) != 0 || !(info.attributes & VFS_ATTR_DIRECTORY)) return 0;
    int dh = vfs_opendir(alt);
    if (dh < 0) return 0;
    int gleich = 1;
    while (gleich && vfs_readdir(dh, &e) == 0) {
        if (strcmp(e.name, ".") == 0 || strcmp(e.name, "..") == 0) continue;
        char a[VFS_MAX_PATH], n[VFS_MAX_PATH];
        anhaengen(a, sizeof(a), alt, "\\", e.name);
        anhaengen(n, sizeof(n), neu, "\\", e.name);
        gleich = baum_gleich(a, n, tiefe + 1);
    }
    vfs_closedir(dh);
    return gleich;
}

static int anlegen(const char* pfad) {
    if (!vfs_exists(pfad)) vfs_create(pfad);
    return vfs_exists(pfad);
}

static int fehlschlag(const char* neu, const char* alt) {
    vfs_umleitung_setzen(neu, alt);
    return -1;
}

int umzug_eintrag(const char* neu, const char* alt, int alt_behalten) {
    char m_laeuft[VFS_MAX_PATH], m_ok[VFS_MAX_PATH];
    anhaengen(m_laeuft, sizeof(m_laeuft), neu, ".UMZ", "");
    anhaengen(m_ok, sizeof(m_ok), neu, ".OK", "");

    if (!vfs_exists(alt)) {   /* Reste eines unterbrochenen Aufraeumens */
        if (vfs_exists(m_laeuft)) vfs_delete(m_laeuft);
        if (vfs_exists(m_ok)) vfs_delete(m_ok);
        return 0;
    }

    if (!vfs_exists(m_ok)) {
        if (vfs_exists(neu) && !vfs_exists(m_laeuft)) {
            /* Am neuen Platz liegt ein gueltiger Stand. Die alte Datei geht nur, wenn sie bytegleich ist. */
            struct vfs_dirent info;
            if (!alt_behalten && vfs_stat(alt, &info) == 0 && !(info.attributes & VFS_ATTR_DIRECTORY) &&
                vfs_dateien_vergleichen(alt, neu) == 0) vfs_delete(alt);
            return 0;
        }
        if (!anlegen(m_laeuft)) return fehlschlag(neu, alt);
        if (vfs_exists(neu)) vfs_loeschen_baum(neu);   /* halbe Kopie von vorher */
        if (vfs_exists(neu)) return fehlschlag(neu, alt);
        if (vfs_kopieren_baum(alt, neu) != 0 || !baum_gleich(alt, neu, 0)) {
            if (vfs_exists(neu)) vfs_loeschen_baum(neu);
            return fehlschlag(neu, alt);
        }
        if (!anlegen(m_ok)) return fehlschlag(neu, alt);
    }

    if (!alt_behalten) vfs_loeschen_baum(alt);
    if (alt_behalten || !vfs_exists(alt)) {   /* sonst bleibt .OK: naechster Start raeumt fertig auf */
        vfs_delete(m_laeuft);
        vfs_delete(m_ok);
    }
    return 1;
}
