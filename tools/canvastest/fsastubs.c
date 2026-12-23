/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
/* Host-Ersatz fuer vfs_* und die Dateidialoge: Pfade mit '\' werden zu '/'. Dialogantworten stehen zeilenweise in $FSA_QUEUE
 * (Pfad im Format "\tmp\x\datei", oder CANCEL). */
#define _GNU_SOURCE
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <dirent.h>
#include <sys/stat.h>
#include <unistd.h>
#include <time.h>
#include "vfs.h"
#include "dialog.h"
static void hp(const char* p, char* o) { size_t i = 0; for (; p[i] && i < 500; i++) o[i] = p[i] == '\\' ? '/' : p[i]; o[i] = 0; }
int vfs_exists(const char* p) { char h[512]; hp(p, h); return access(h, F_OK) == 0; }
int vfs_create(const char* p) { char h[512]; hp(p, h); FILE* f = fopen(h, "wb"); if (!f) return -1; fclose(f); return 0; }
int vfs_delete(const char* p) { char h[512]; hp(p, h); struct stat s; if (stat(h, &s)) return -1; if (S_ISDIR(s.st_mode)) return rmdir(h) ? -2 : 0; return unlink(h); }
int vfs_mkdir(const char* p) { char h[512]; hp(p, h); return mkdir(h, 0755); }
int vfs_loeschen_baum(const char* p) { char h[600]; hp(p, h); char c[700]; snprintf(c, sizeof c, "rm -rf '%s'", h); return system(c) ? -1 : 0; }
int vfs_stat(const char* p, struct vfs_dirent* e) {
    char h[512]; hp(p, h); struct stat s; if (stat(h, &s)) return -1; memset(e, 0, sizeof *e);
    const char* n = strrchr(h, '/'); strncpy(e->name, n ? n + 1 : h, sizeof e->name - 1); e->size = (uint32_t)s.st_size; e->attributes = S_ISDIR(s.st_mode) ? VFS_ATTR_DIRECTORY : 0;
    struct tm t; time_t m = s.st_mtime; gmtime_r(&m, &t); e->date = (uint16_t)(((t.tm_year - 80) << 9) | ((t.tm_mon + 1) << 5) | t.tm_mday); e->time = (uint16_t)((t.tm_hour << 11) | (t.tm_min << 5) | (t.tm_sec / 2)); return 0;
}
static DIR* dirs[8]; static char dirp[8][512];
int vfs_opendir(const char* p) { char h[512]; hp(p, h); for (int i = 0; i < 8; i++) if (!dirs[i]) { dirs[i] = opendir(h); if (!dirs[i]) return -1; strcpy(dirp[i], h); return i; } return -1; }
int vfs_readdir(int d, struct vfs_dirent* e) {
    struct dirent* de = readdir(dirs[d]); if (!de) return -1; char f[1100]; snprintf(f, sizeof f, "%s/%s", dirp[d], de->d_name);
    char w[1100]; size_t i = 0; for (; f[i]; i++) w[i] = f[i] == '/' ? '\\' : f[i]; w[i] = 0;
    if (vfs_stat(w, e)) return -1; memset(e->name, 0, sizeof e->name); strncpy(e->name, de->d_name, sizeof e->name - 1); return 0;
}
void vfs_closedir(int d) { if (dirs[d]) closedir(dirs[d]); dirs[d] = 0; }
static FILE* fds[16];
int vfs_open(const char* p) { char h[512]; hp(p, h); for (int i = 0; i < 16; i++) if (!fds[i]) { fds[i] = fopen(h, "r+b"); if (!fds[i]) return -1; return i; } return -1; }
int vfs_read(int fd, void* b, size_t n) { return (int)fread(b, 1, n, fds[fd]); }
int vfs_write(int fd, const void* b, size_t n) { return (int)fwrite(b, 1, n, fds[fd]); }
void vfs_close(int fd) { if (fds[fd]) fclose(fds[fd]); fds[fd] = 0; }
static void antwort(void (*cb)(int, const char*)) {
    const char* q = getenv("FSA_QUEUE"); FILE* f = q ? fopen(q, "r") : 0; char z[512][1]; (void)z; char buf[600]; static int pos;
    if (!f) { cb(0, ""); return; }
    int i = 0; char line[600]; line[0] = 0; while (fgets(line, sizeof line, f)) { if (i++ == pos) break; line[0] = 0; } fclose(f);
    pos++; size_t l = strlen(line); while (l && (line[l - 1] == '\n' || line[l - 1] == '\r')) line[--l] = 0;
    (void)buf; if (!line[0] || !strcmp(line, "CANCEL")) cb(0, ""); else cb(1, line);
}
void dialog_datei_oeffnen(const char* f, void (*cb)(int, const char*)) { fprintf(stderr, "[dialog oeffnen filter=%s]\n", f ? f : "-"); antwort(cb); }
void dialog_datei_speichern(const char* f, const char* v, void (*cb)(int, const char*)) { fprintf(stderr, "[dialog speichern filter=%s vorschlag=%s]\n", f ? f : "-", v ? v : "-"); antwort(cb); }
void dialog_ordner_waehlen(void (*cb)(int, const char*)) { fprintf(stderr, "[dialog ordner]\n"); antwort(cb); }
