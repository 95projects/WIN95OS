/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
#include "webspeicher.h"
#include "vfs.h"
#include "heap.h"
#include "string.h"

#define WS_DATEI "C:\\WIN95OS\\SYSTEM\\LSTORE.DAT"
#define WS_DATEI_MAX (2 * 1024 * 1024)
struct eintrag { char herkunft[100]; char* json; int len; };
static struct eintrag L[WS_MAX_HERKUNFT], Sz[WS_MAX_HERKUNFT];
static int geladen = 0;

static struct eintrag* finde(struct eintrag* t, const char* h, int anlegen) {
    for (int i = 0; i < WS_MAX_HERKUNFT; i++) if (t[i].herkunft[0] && !strcmp(t[i].herkunft, h)) return &t[i];
    if (!anlegen) return 0;
    for (int i = 0; i < WS_MAX_HERKUNFT; i++) if (!t[i].herkunft[0]) {
        int n = 0; while (h[n] && n < 99) { t[i].herkunft[n] = h[n]; n++; } t[i].herkunft[n] = 0; t[i].json = 0; t[i].len = 0; return &t[i];
    }
    return 0;
}
static int setze(struct eintrag* e, const char* json) {
    int n = (int)strlen(json); char* c = (char*)kmalloc((size_t)n + 1); if (!c) return 0;
    memcpy(c, json, (size_t)n + 1);
    if (e->json) kfree(e->json);
    e->json = c; e->len = n; return 1;
}
static void laden(void) {
    if (geladen) return; geladen = 1;
    struct vfs_dirent info; if (vfs_stat(WS_DATEI, &info) != 0 || info.size == 0 || info.size > WS_DATEI_MAX) return;
    char* buf = (char*)kmalloc(info.size + 1); if (!buf) return;
    int fd = vfs_open(WS_DATEI); if (fd < 0) { kfree(buf); return; }
    int g = vfs_read(fd, buf, info.size); vfs_close(fd); if (g <= 0) { kfree(buf); return; } buf[g] = 0;
    for (char* p = buf; *p;) {
        char* e = p; while (*e && *e != '\n') e++;
        char* tab = p; while (tab < e && *tab != '\t') tab++;
        if (tab < e) {
            char sv = *e; *tab = 0; *e = 0;
            if (strlen(p) < 100 && (e - tab - 1) <= WS_MAX_BYTES) { struct eintrag* x = finde(L, p, 1); if (x) setze(x, tab + 1); }
            if (sv) *e = sv; 
        }
        p = *e ? e + 1 : e;
    }
    kfree(buf);
}
static int speichern(void) {
    int n = 0;
    for (int i = 0; i < WS_MAX_HERKUNFT; i++) if (L[i].herkunft[0] && L[i].json && L[i].len > 2) n += (int)strlen(L[i].herkunft) + L[i].len + 2;
    vfs_mkdir("C:\\WIN95OS"); vfs_mkdir("C:\\WIN95OS\\SYSTEM"); vfs_delete(WS_DATEI);
    if (!n) return 1;
    if (n > WS_DATEI_MAX) return 0;
    char* buf = (char*)kmalloc((size_t)n + 1); if (!buf) return 0;
    int p = 0;
    for (int i = 0; i < WS_MAX_HERKUNFT; i++) if (L[i].herkunft[0] && L[i].json && L[i].len > 2) {
        int hl = (int)strlen(L[i].herkunft); memcpy(buf + p, L[i].herkunft, (size_t)hl); p += hl; buf[p++] = '\t';
        memcpy(buf + p, L[i].json, (size_t)L[i].len); p += L[i].len; buf[p++] = '\n';
    }
    int ok = 0;
    if (vfs_create(WS_DATEI) == 0) { int fd = vfs_open(WS_DATEI); if (fd >= 0) { ok = vfs_write(fd, buf, (size_t)p) == p; vfs_close(fd); } }
    kfree(buf); return ok;
}
int ws_lesen(int dauerhaft, const char* herkunft, char* out, int max) {
    if (dauerhaft) laden();
    struct eintrag* e = finde(dauerhaft ? L : Sz, herkunft, 0); if (!e || !e->json) return -1;
    if (e->len >= max) return -1;
    memcpy(out, e->json, (size_t)e->len + 1); return e->len;
}
int ws_laenge(int dauerhaft, const char* herkunft) {
    if (dauerhaft) laden();
    struct eintrag* e = finde(dauerhaft ? L : Sz, herkunft, 0); return e && e->json ? e->len : -1;
}
int ws_schreiben(int dauerhaft, const char* herkunft, const char* json) {
    if (dauerhaft) laden();
    if ((int)strlen(json) > WS_MAX_BYTES) return 0;
    struct eintrag* e = finde(dauerhaft ? L : Sz, herkunft, 1); if (!e) return 0;
    if (!setze(e, json)) return 0;
    return dauerhaft ? speichern() : 1;
}
void ws_alle_loeschen(void) {
    geladen = 1;
    for (int i = 0; i < WS_MAX_HERKUNFT; i++) {
        if (L[i].json) kfree(L[i].json); if (Sz[i].json) kfree(Sz[i].json);
        memset(&L[i], 0, sizeof L[i]); memset(&Sz[i], 0, sizeof Sz[i]);
    }
    vfs_delete(WS_DATEI);
}

/* Aufzaehlen fuer die interne Seite "Gespeicherte Daten": i-ter belegter Eintrag; 0 = keiner mehr */
int ws_aufzaehlen(int dauerhaft, int i, char* herkunft, int max, int* bytes) {
    if (dauerhaft) laden();
    struct eintrag* t = dauerhaft ? L : Sz; int k = 0;
    for (int j = 0; j < WS_MAX_HERKUNFT; j++) if (t[j].herkunft[0] && t[j].json && t[j].len > 2) {
        if (k++ != i) continue;
        int n = 0; while (t[j].herkunft[n] && n < max - 1) { herkunft[n] = t[j].herkunft[n]; n++; } herkunft[n] = 0; *bytes = t[j].len; return 1;
    }
    return 0;
}
int ws_loeschen(int dauerhaft, const char* herkunft) {
    if (dauerhaft) laden();
    struct eintrag* e = finde(dauerhaft ? L : Sz, herkunft, 0); if (!e) return 0;
    if (e->json) kfree(e->json);
    memset(e, 0, sizeof *e);
    if (dauerhaft) speichern();
    return 1;
}
