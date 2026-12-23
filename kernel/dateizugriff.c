/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
#include "dateizugriff.h"
#include "dialog.h"
#include "vfs.h"
#include "heap.h"
#include "string.h"

static void kopie(char* z, const char* q, size_t max) { size_t k = 0; while (q[k] && k + 1 < max) { z[k] = q[k]; k++; } z[k] = 0; }
#define FSA_MAX 24
#define FSA_LESEN_MAX (64u * 1024u * 1024u)
struct fsa_wurzel { int benutzt; int ordner; char pfad[VFS_MAX_PATH]; char name[VFS_MAX_NAME]; };
static struct fsa_wurzel fw[FSA_MAX];
static volatile int fd_stand;                  /* 0 frei, 1 Dialog offen, 2 gewaehlt, 3 abgebrochen */
static int fd_modus, fd_gen, fd_start_gen;
static int fd_id;
static char fd_name[VFS_MAX_NAME];

static const char* nach_namen(const char* pfad) { const char* n = pfad; for (const char* p = pfad; *p; p++) if (*p == '\\') n = p + 1; return n; }

static void fd_fertig(int ok, const char* pfad) {
    if (fd_start_gen != fd_gen) { fd_stand = 0; return; }          /* Seite schon beendet */
    if (!ok || !pfad || !pfad[0]) { fd_stand = 3; return; }
    int ordner = fd_modus == 2;
    if (fd_modus == 1 && !vfs_exists(pfad) && vfs_create(pfad) != 0) { fd_stand = 3; return; }   /* wie Chromium: Datei entsteht beim Auswaehlen */
    for (int i = 0; i < FSA_MAX; i++) if (!fw[i].benutzt) {
        fw[i].benutzt = 1; fw[i].ordner = ordner;
        { size_t k = 0; while (pfad[k] && k < sizeof fw[i].pfad - 1) { fw[i].pfad[k] = pfad[k]; k++; } fw[i].pfad[k] = 0; }
        int l = (int)strlen(fw[i].pfad); if (ordner && l > 3 && fw[i].pfad[l - 1] == '\\') fw[i].pfad[l - 1] = 0;
        const char* nm = nach_namen(fw[i].pfad); if (!nm[0]) { nm = fw[i].pfad; }          /* Laufwerkswurzel "C:\" -> Name "C:\" */
        kopie(fw[i].name, nm, sizeof fw[i].name);
        fd_id = i + 1; kopie(fd_name, fw[i].name, sizeof fd_name); fd_stand = 2;
        return;
    }
    fd_stand = 3;
}
static void fd_cb(int ok, const char* pfad) { fd_fertig(ok, pfad); }

int dn_fsa_dialog(int modus, const char* ext, const char* vorschlag) {
    if (fd_stand == 1) return -1;
    fd_stand = 1; fd_modus = modus; fd_start_gen = fd_gen;
    char filter[24]; filter[0] = 0;
    if (ext && ext[0] == '.' && strlen(ext) < 12) { size_t k = 0; filter[k++] = '*'; for (size_t j = 0; ext[j]; j++) filter[k++] = ext[j]; filter[k] = 0; }
    if (modus == 2) dialog_ordner_waehlen(fd_cb);
    else if (modus == 1) dialog_datei_speichern(filter[0] ? filter : 0, vorschlag, fd_cb);
    else dialog_datei_oeffnen(filter[0] ? filter : 0, fd_cb);
    return 0;
}
int dn_fsa_stand(int* id, char* name, int max) {
    int s = fd_stand;
    if (s == 1 || s == 0) return -1;
    if (s == 3) { fd_stand = 0; return 0; }
    *id = fd_id; kopie(name, fd_name, (size_t)max); fd_stand = 0; return 1;
}
void dn_fsa_frei(void) { memset(fw, 0, sizeof fw); fd_gen++; if (fd_stand != 1) fd_stand = 0; }

/* rel pruefen und mit der Wurzel zu einem echten Pfad verbinden */
static int pfad_bauen(int id, const char* rel, char* out, int max) {
    if (id < 1 || id > FSA_MAX || !fw[id - 1].benutzt) return -1;
    struct fsa_wurzel* w = &fw[id - 1];
    int n = (int)strlen(w->pfad); if (n + 2 >= max) return -1;
    memcpy(out, w->pfad, (size_t)n + 1);
    if (!rel || !rel[0]) return 0;
    if (!w->ordner) return -1;                       /* Datei-Wurzel hat keine Unterelemente */
    if (out[n - 1] != '\\') { out[n++] = '\\'; out[n] = 0; }
    const char* p = rel;
    while (*p) {
        const char* e = p; while (*e && *e != '/') e++;
        int l = (int)(e - p);
        if (l < 1 || l > 200) return -1;
        if ((l == 1 && p[0] == '.') || (l == 2 && p[0] == '.' && p[1] == '.')) return -1;
        for (int i = 0; i < l; i++) { unsigned char c = (unsigned char)p[i]; if (c < 32 || c == '\\' || c == ':' || c == '*' || c == '?' || c == '"' || c == '<' || c == '>' || c == '|') return -1; }
        if (p[l - 1] == ' ' || p[l - 1] == '.') return -1;
        if (n + l + 2 >= max) return -1;
        memcpy(out + n, p, (size_t)l); n += l; out[n] = 0;
        if (*e == '/') { out[n++] = '\\'; out[n] = 0; e++; if (!*e) return -1; }
        p = e;
    }
    return 0;
}

static long long tage_seit_1970(int y, int m, int d) {
    y -= m <= 2; long long era = (y >= 0 ? y : y - 399) / 400; long long yoe = y - era * 400;
    long long doy = (153 * (m + (m > 2 ? -3 : 9)) + 2) / 5 + d - 1; long long doe = yoe * 365 + yoe / 4 - yoe / 100 + doy;
    return era * 146097 + doe - 719468;
}
static unsigned long long fat_zeit(uint16_t date, uint16_t time) {
    int y = 1980 + (date >> 9), m = (date >> 5) & 15, d = date & 31; if (m < 1) m = 1; if (d < 1) d = 1;
    return (unsigned long long)((tage_seit_1970(y, m, d) * 86400LL + (time >> 11) * 3600 + ((time >> 5) & 63) * 60 + (time & 31) * 2) * 1000LL);
}

int dn_fsa_stat(int id, const char* rel, uint32_t* groesse, int* ordner, unsigned long long* mtime_ms) {
    char p[VFS_MAX_PATH]; if (pfad_bauen(id, rel, p, sizeof p) != 0) return -1;
    struct fsa_wurzel* w = &fw[id - 1];
    if (!rel[0] && w->ordner) { *groesse = 0; *ordner = 1; *mtime_ms = 0; return vfs_exists(p) ? 0 : -2; }
    struct vfs_dirent de;
    if (vfs_stat(p, &de) != 0) return -2;
    *groesse = de.size; *ordner = (de.attributes & VFS_ATTR_DIRECTORY) ? 1 : 0; *mtime_ms = fat_zeit(de.date, de.time);
    return 0;
}

char* dn_fsa_liste(int id, const char* rel) {
    char p[VFS_MAX_PATH]; if (pfad_bauen(id, rel, p, sizeof p) != 0) return 0;
    int d = vfs_opendir(p); if (d < 0) return 0;
    int cap = 4096, n = 0; char* o = (char*)kmalloc((size_t)cap); if (!o) { vfs_closedir(d); return 0; }
    struct vfs_dirent de;
    while (vfs_readdir(d, &de) == 0) {
        if (de.attributes & VFS_ATTR_VOLUME) continue;
        if (de.name[0] == '.' && (!de.name[1] || (de.name[1] == '.' && !de.name[2]))) continue;
        int l = (int)strlen(de.name);
        if (n + l + 40 > cap) { int nc = cap * 2; char* t = (char*)kmalloc((size_t)nc); if (!t) break; memcpy(t, o, (size_t)n); kfree(o); o = t; cap = nc; }
        memcpy(o + n, de.name, (size_t)l); n += l;
        o[n++] = '\t'; o[n++] = (de.attributes & VFS_ATTR_DIRECTORY) ? 'D' : 'F'; o[n++] = '\t';
        { char z[12]; int zl = 0; uint32_t v = de.size; if (!v) z[zl++] = '0'; while (v) { z[zl++] = (char)('0' + v % 10); v /= 10; } while (zl) o[n++] = z[--zl]; }
        o[n++] = '\n';
    }
    o[n] = 0; vfs_closedir(d); return o;
}

int dn_fsa_lesen(int id, const char* rel, uint8_t** daten, uint32_t* n) {
    char p[VFS_MAX_PATH]; if (pfad_bauen(id, rel, p, sizeof p) != 0) return -1;
    struct vfs_dirent de; if (vfs_stat(p, &de) != 0) return -2;
    if (de.attributes & VFS_ATTR_DIRECTORY) return -1;
    if (de.size > FSA_LESEN_MAX) return -6;
    uint8_t* b = (uint8_t*)kmalloc(de.size ? de.size : 1); if (!b) return -5;
    int fd = vfs_open(p); if (fd < 0) { kfree(b); return -2; }
    uint32_t got = 0;
    while (got < de.size) { int r = vfs_read(fd, b + got, de.size - got > 65536 ? 65536 : de.size - got); if (r <= 0) break; got += (uint32_t)r; }
    vfs_close(fd);
    if (got != de.size) { kfree(b); return -5; }
    *daten = b; *n = got; return 0;
}

int dn_fsa_schreiben(int id, const char* rel, const uint8_t* daten, uint32_t n) {
    char p[VFS_MAX_PATH]; if (pfad_bauen(id, rel, p, sizeof p) != 0) return -1;
    struct vfs_dirent de;
    if (vfs_stat(p, &de) == 0) { if (de.attributes & VFS_ATTR_DIRECTORY) return -1; if (vfs_delete(p) != 0) return -5; }
    if (vfs_create(p) != 0) return -5;
    int fd = vfs_open(p); if (fd < 0) return -5;
    uint32_t put = 0;
    while (put < n) { int r = vfs_write(fd, daten + put, n - put > 65536 ? 65536 : n - put); if (r <= 0) break; put += (uint32_t)r; }
    vfs_close(fd);
    return put == n ? 0 : -5;
}

int dn_fsa_neu(int id, const char* rel, int ordner) {
    if (!rel || !rel[0]) return -1;
    char p[VFS_MAX_PATH]; if (pfad_bauen(id, rel, p, sizeof p) != 0) return -1;
    struct vfs_dirent de;
    if (vfs_stat(p, &de) == 0) { int istd = (de.attributes & VFS_ATTR_DIRECTORY) != 0; return istd == ordner ? 0 : -3; }
    return (ordner ? vfs_mkdir(p) : vfs_create(p)) == 0 ? 0 : -5;
}

int dn_fsa_loeschen(int id, const char* rel, int rekursiv) {
    if (!rel || !rel[0]) return -1;
    char p[VFS_MAX_PATH]; if (pfad_bauen(id, rel, p, sizeof p) != 0) return -1;
    if (!vfs_exists(p)) return -2;
    if (rekursiv) return vfs_loeschen_baum(p) == 0 ? 0 : -5;
    int r = vfs_delete(p); return r == 0 ? 0 : r == -2 ? -4 : -5;
}
