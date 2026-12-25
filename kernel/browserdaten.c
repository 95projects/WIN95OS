/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
#include <stdint.h>
#include <string.h>
#include "browserdaten.h"
#include "browserdaten_seiten.h"
#include "vfs.h"
#include "heap.h"
#include "rtc.h"
#include "explorer.h"
#include "webspeicher.h"

#define VERL_MAX 300
#define VERL_DATEI "C:\\WIN95OS\\SYSTEM\\VERLAUF.DAT"
#define DL_MAX 100
#define DL_DATEI "C:\\WIN95OS\\SYSTEM\\DOWNLOADS.DAT"
#define URL_MAX 300

struct verl { char zeit[17]; char titel[100]; char url[URL_MAX]; };
struct dlg { char zeit[17]; int ok; uint64_t bytes; char name[100]; char pfad[260]; char url[URL_MAX]; };
static struct verl* V; static int vn, vgeladen;
static struct dlg* DG; static int dn, dgeladen;

static int beginnt(const char* s, const char* p) { while (*p) { if (*s++ != *p++) return 0; } return 1; }
static void zeit_jetzt(char* z) {
    struct rtc_time t; rtc_read(&t);
    int v[5] = { t.year, t.month, t.day, t.hours, t.minutes }; int w[5] = { 4, 2, 2, 2, 2 }; int p = 0;
    for (int i = 0; i < 5; i++) {
        if (i == 1 || i == 2) z[p++] = '-'; else if (i == 3) z[p++] = ' '; else if (i == 4) z[p++] = ':';
        for (int d = w[i] - 1, x = v[i]; d >= 0; d--) { z[p + d] = (char)('0' + x % 10); x /= 10; } p += w[i];
    }
    z[p] = 0;
}
static void kopie(char* d, int max, const char* s) { int i = 0; while (s && s[i] && i < max - 1) { char c = s[i]; if (c == '|' || c == '\n' || c == '\r') c = ' '; d[i++] = c; } d[i] = 0; }
static int zahl_text(char* d, uint64_t v) { char t[24]; int n = 0; do { t[n++] = (char)('0' + v % 10); v /= 10; } while (v); int p = 0; while (n) d[p++] = t[--n]; return p; }

static char* datei_lesen(const char* pfad, int* len) {
    struct vfs_dirent info; if (vfs_stat(pfad, &info) != 0 || info.size == 0 || info.size > 4 * 1024 * 1024) return 0;
    char* b = (char*)kmalloc(info.size + 1); if (!b) return 0;
    int fd = vfs_open(pfad); if (fd < 0) { kfree(b); return 0; }
    int g = vfs_read(fd, b, info.size); vfs_close(fd); if (g <= 0) { kfree(b); return 0; } b[g] = 0; *len = g; return b;
}
static int datei_schreiben(const char* pfad, const char* d, int n) {
    vfs_mkdir("C:\\WIN95OS"); vfs_mkdir("C:\\WIN95OS\\SYSTEM"); vfs_delete(pfad);
    if (n <= 0) return 1;
    if (vfs_create(pfad) != 0) return 0;
    int fd = vfs_open(pfad); if (fd < 0) return 0;
    int ok = vfs_write(fd, d, (size_t)n) == n; vfs_close(fd); return ok;
}

/* ───── Verlauf ───── */
static void verl_laden(void) {
    if (vgeladen) return; vgeladen = 1;
    if (!V) V = (struct verl*)kmalloc(sizeof(struct verl) * VERL_MAX); if (!V) return;
    int len = 0; char* b = datei_lesen(VERL_DATEI, &len); if (!b) return;
    for (char* p = b; *p && vn < VERL_MAX;) {
        char* e = p; while (*e && *e != '\n') e++;
        char sv = *e; *e = 0;
        char* a = p; char* t = a; while (*t && *t != '|') t++;
        if (*t) { *t = 0; char* u = t + 1; char* ti = u; while (*ti && *ti != '|') ti++; if (*ti) { *ti++ = 0; }
            struct verl* x = &V[vn++]; kopie(x->zeit, sizeof x->zeit, a); kopie(x->url, URL_MAX, u); kopie(x->titel, sizeof x->titel, ti); }
        *e = sv; p = *e ? e + 1 : e;
    }
    kfree(b);
}
static void verl_speichern(void) {
    char* b = (char*)kmalloc((size_t)vn * (17 + URL_MAX + 100 + 4) + 1); if (!b) return; int p = 0;
    for (int i = 0; i < vn; i++) { p += (int)strlen(strcpy(b + p, V[i].zeit)); b[p++] = '|'; p += (int)strlen(strcpy(b + p, V[i].url)); b[p++] = '|'; p += (int)strlen(strcpy(b + p, V[i].titel)); b[p++] = '\n'; }
    datei_schreiben(VERL_DATEI, b, p); kfree(b);
}
void bd_verlauf_eintragen(const char* url, const char* titel) {
    if (!url || !url[0]) return;
    if (beginnt(url, "about:") || beginnt(url, "data:") || beginnt(url, "javascript:") || beginnt(url, "player:")) return;
    verl_laden(); if (!V) return;
    if (vn > 0 && !strcmp(V[vn - 1].url, url)) { if (titel && titel[0]) { kopie(V[vn - 1].titel, sizeof V[vn - 1].titel, titel); verl_speichern(); } return; }
    if (vn >= VERL_MAX) { memmove(V, V + 1, sizeof(struct verl) * (VERL_MAX - 1)); vn = VERL_MAX - 1; }
    struct verl* x = &V[vn++]; zeit_jetzt(x->zeit); kopie(x->url, URL_MAX, url); kopie(x->titel, sizeof x->titel, titel ? titel : "");
    verl_speichern();
}

/* ───── Download-Protokoll ───── */
static void dl_laden(void) {
    if (dgeladen) return; dgeladen = 1;
    if (!DG) DG = (struct dlg*)kmalloc(sizeof(struct dlg) * DL_MAX); if (!DG) return;
    int len = 0; char* b = datei_lesen(DL_DATEI, &len); if (!b) return;
    for (char* p = b; *p && dn < DL_MAX;) {
        char* e = p; while (*e && *e != '\n') e++;
        char sv = *e; *e = 0;
        char* f[6]; int k = 0; f[k++] = p; for (char* q = p; *q && k < 6; q++) if (*q == '|') { *q = 0; f[k++] = q + 1; }
        if (k == 6) { struct dlg* x = &DG[dn++]; kopie(x->zeit, sizeof x->zeit, f[0]); x->ok = f[1][0] == '1'; x->bytes = 0; for (const char* q = f[2]; *q >= '0' && *q <= '9'; q++) x->bytes = x->bytes * 10 + (uint64_t)(*q - '0');
            kopie(x->name, sizeof x->name, f[3]); kopie(x->pfad, sizeof x->pfad, f[4]); kopie(x->url, URL_MAX, f[5]); }
        *e = sv; p = *e ? e + 1 : e;
    }
    kfree(b);
}
static void dl_speichern(void) {
    char* b = (char*)kmalloc((size_t)dn * (17 + 24 + 100 + 260 + URL_MAX + 8) + 1); if (!b) return; int p = 0;
    for (int i = 0; i < dn; i++) {
        p += (int)strlen(strcpy(b + p, DG[i].zeit)); b[p++] = '|'; b[p++] = DG[i].ok ? '1' : '0'; b[p++] = '|'; p += zahl_text(b + p, DG[i].bytes); b[p++] = '|';
        p += (int)strlen(strcpy(b + p, DG[i].name)); b[p++] = '|'; p += (int)strlen(strcpy(b + p, DG[i].pfad)); b[p++] = '|'; p += (int)strlen(strcpy(b + p, DG[i].url)); b[p++] = '\n';
    }
    datei_schreiben(DL_DATEI, b, p); kfree(b);
}
void bd_download_eintragen(int ok, uint64_t bytes, const char* name, const char* pfad, const char* url) {
    dl_laden(); if (!DG) return;
    if (dn >= DL_MAX) { memmove(DG, DG + 1, sizeof(struct dlg) * (DL_MAX - 1)); dn = DL_MAX - 1; }
    struct dlg* x = &DG[dn++]; zeit_jetzt(x->zeit); x->ok = ok; x->bytes = bytes; kopie(x->name, sizeof x->name, name); kopie(x->pfad, sizeof x->pfad, pfad); kopie(x->url, URL_MAX, url);
    dl_speichern();
}

/* ───── Favoriten (browser.c) ───── */
int browser_fav_extern(int op, int idx, int arg, char* out, int max);   /* 0 Anzahl, 1 Adresse nach out, 2 loeschen, 3 bewegen */


/* ───── Dauerhafte Web-Daten (IndexedDB, OPFS): je Herkunft und Art eine Datei C:\WIN95OS\WEBDATEN\<art>_<hash>.DAT = "<Herkunft>\n" + Daten ───── */
static int anh(uint8_t* out, int p, int max, const char* s);
#define WD_DIR "C:\\WIN95OS\\SYSTEM\\WEBDATEN"
#define WD_MAX (32u * 1024 * 1024)
static void wd_pfad(char art, const char* herkunft, char* pfad) {
    uint32_t h = 2166136261u; for (const char* q = herkunft; *q; q++) { h ^= (uint8_t)*q; h *= 16777619u; }
    static const char hx[] = "0123456789ABCDEF"; strcpy(pfad, WD_DIR "\\"); int n = (int)strlen(pfad);
    pfad[n++] = (char)(art == 'o' ? 'O' : 'I'); pfad[n++] = '_'; for (int i = 7; i >= 0; i--) pfad[n++] = hx[(h >> (i * 4)) & 15];
    strcpy(pfad + n, ".DAT");
}
static int wd_lesen(char art, const char* herkunft, uint8_t* out, uint32_t max) {
    char pfad[64]; wd_pfad(art, herkunft, pfad);
    struct vfs_dirent info; if (vfs_stat(pfad, &info) != 0 || info.size == 0 || info.size > WD_MAX) return -1;
    uint8_t* b = (uint8_t*)kmalloc(info.size); if (!b) return -1;
    int fd = vfs_open(pfad); if (fd < 0) { kfree(b); return -1; }
    int g = vfs_read(fd, b, info.size); vfs_close(fd); if (g <= 0) { kfree(b); return -1; }
    int i = 0; while (i < g && b[i] != '\n') i++;
    if (i >= g || (int)strlen(herkunft) != i || memcmp(b, herkunft, (size_t)i) != 0) { kfree(b); return -1; }   /* Namenskollision: andere Herkunft */
    i++; int n = g - i; if ((uint32_t)n > max) n = -1; else memcpy(out, b + i, (size_t)n);
    kfree(b); return n;
}
static int wd_schreiben(char art, const char* herkunft, const uint8_t* d, uint32_t n) {
    char pfad[64]; wd_pfad(art, herkunft, pfad);
    vfs_mkdir("C:\\WIN95OS"); vfs_mkdir("C:\\WIN95OS\\SYSTEM"); vfs_mkdir(WD_DIR); vfs_delete(pfad);
    if (n == 0) return 1;
    if (vfs_create(pfad) != 0) return 0;
    int fd = vfs_open(pfad); if (fd < 0) return 0;
    int hl = (int)strlen(herkunft); int ok = vfs_write(fd, herkunft, (size_t)hl) == hl && vfs_write(fd, "\n", 1) == 1 && vfs_write(fd, d, n) == (int)n;
    vfs_close(fd); if (!ok) vfs_delete(pfad); return ok;
}
static int wd_liste(uint8_t* out, int max) {
    int dh = vfs_opendir(WD_DIR); if (dh < 0) return 0; int p = 0; struct vfs_dirent e;
    while (vfs_readdir(dh, &e) == 0) {
        if (e.name[0] != 'I' && e.name[0] != 'O' && e.name[0] != 'i' && e.name[0] != 'o') continue;
        if (e.name[1] != '_') continue;
        char pfad[80]; strcpy(pfad, WD_DIR "\\"); strcpy(pfad + strlen(pfad), e.name);
        int fd = vfs_open(pfad); if (fd < 0) continue; char k[140]; int g = vfs_read(fd, k, sizeof k - 1); vfs_close(fd); if (g <= 0) continue;
        int i = 0; while (i < g && k[i] != '\n') i++; if (i >= g) continue; k[i] = 0;
        char z[24]; int zn = zahl_text(z, (uint64_t)(e.size > (uint32_t)i + 1 ? e.size - (uint32_t)i - 1 : 0)); z[zn] = 0;
        if (p + 4 + i + zn + 3 > max) break;
        out[p++] = (uint8_t)((e.name[0] == 'O' || e.name[0] == 'o') ? 'o' : 'i'); out[p++] = '|'; p = anh(out, p, max, k); out[p++] = '|'; p = anh(out, p, max, z); out[p++] = '\n';
    }
    vfs_closedir(dh); return p;
}
static void wd_loeschen_alle(const char* nur_herkunft, int art_filter) {
    int dh = vfs_opendir(WD_DIR); if (dh < 0) return; struct vfs_dirent e; char namen[64][24]; int nn = 0;
    while (vfs_readdir(dh, &e) == 0 && nn < 64) {
        if (e.name[1] != '_') continue;
        char pfad[80]; strcpy(pfad, WD_DIR "\\"); strcpy(pfad + strlen(pfad), e.name);
        if (nur_herkunft) { int fd = vfs_open(pfad); if (fd < 0) continue; char k[140]; int g = vfs_read(fd, k, sizeof k - 1); vfs_close(fd); if (g <= 0) continue; int i = 0; while (i < g && k[i] != '\n') i++; if (i >= g) continue; k[i] = 0; if (strcmp(k, nur_herkunft) != 0) continue; }
        if (art_filter && (char)(e.name[0] | 32) != (char)art_filter) continue;
        { int q = 0; while (e.name[q] && q < 23) { namen[nn][q] = e.name[q]; q++; } namen[nn][q] = 0; nn++; }
    }
    vfs_closedir(dh);
    for (int i = 0; i < nn; i++) { char pfad[80]; strcpy(pfad, WD_DIR "\\"); strcpy(pfad + strlen(pfad), namen[i]); vfs_delete(pfad); }
}

/* ───── Operationen ───── */
static int anh(uint8_t* out, int p, int max, const char* s) { while (*s && p < max - 1) out[p++] = (uint8_t)*s++; return p; }

int bd_aufruf(int op, int a, int b, const uint8_t* in, uint32_t in_len, uint8_t* out, uint32_t out_max) {
    int p = 0; int max = (int)out_max;
    switch (op) {
    case BD_WD_LESEN: {
        if (in_len < 2) return -1; char h[140]; uint32_t n = in_len - 1; if (n > 130) n = 130; memcpy(h, in + 1, n); h[n] = 0;
        return wd_lesen((char)in[0], h, out, out_max);
    }
    case BD_WD_SCHREIBEN: {
        if (in_len < 3) return 0; uint32_t i = 1; while (i < in_len && in[i] != '\n') i++; if (i >= in_len || i > 130) return 0;
        char h[140]; memcpy(h, in + 1, i - 1); h[i - 1] = 0;
        return wd_schreiben((char)in[0], h, in + i + 1, in_len - i - 1);
    }
    case BD_WD_LISTE: return wd_liste(out, max);
    case BD_WD_LOESCHEN: {
        char h[140]; uint32_t n = in_len; if (a == 1 && n) { n--; } if (n > 130) n = 130;
        if (a == 3) { wd_loeschen_alle(0, 0); return 1; }
        if (a == 1) { if (in_len < 2) return 0; memcpy(h, in + 1, n); h[n] = 0; wd_loeschen_alle(h, in[0] | 32); return 1; }
        memcpy(h, in, n); h[n] = 0; wd_loeschen_alle(h, 0); return 1;
    }
    case BD_VERL_LISTE: {
        verl_laden(); if (!V) return 0;
        for (int i = vn - 1; i >= 0; i--) {
            char z[24]; int zn = zahl_text(z, (uint64_t)i); z[zn] = 0;
            if (p + 17 + URL_MAX + 100 + 12 > max) break;
            p = anh(out, p, max, z); out[p++] = '|'; p = anh(out, p, max, V[i].zeit); out[p++] = '|'; p = anh(out, p, max, V[i].titel); out[p++] = '|'; p = anh(out, p, max, V[i].url); out[p++] = '\n';
        }
        return p;
    }
    case BD_VERL_LOESCHEN: {
        verl_laden(); if (!V) return 0;
        if (a < 0) vn = 0; else if (a < vn) { memmove(V + a, V + a + 1, sizeof(struct verl) * (size_t)(vn - a - 1)); vn--; } else return 0;
        verl_speichern(); return 1;
    }
    case BD_DL_LISTE: {
        dl_laden(); if (!DG) return 0;
        for (int i = dn - 1; i >= 0; i--) {
            char z[24]; int zn = zahl_text(z, (uint64_t)i); z[zn] = 0; char by[24]; zn = zahl_text(by, DG[i].bytes); by[zn] = 0;
            if (p + 17 + 24 + 100 + 260 + URL_MAX + 16 > max) break;
            p = anh(out, p, max, z); out[p++] = '|'; out[p++] = DG[i].ok ? '1' : '0'; out[p++] = '|'; p = anh(out, p, max, by); out[p++] = '|';
            p = anh(out, p, max, DG[i].name); out[p++] = '|'; p = anh(out, p, max, DG[i].pfad); out[p++] = '|'; p = anh(out, p, max, DG[i].url); out[p++] = '|'; p = anh(out, p, max, DG[i].zeit); out[p++] = '\n';
        }
        return p;
    }
    case BD_DL_LOESCHEN: {
        dl_laden(); if (!DG) return 0;
        if (a < 0) dn = 0; else if (a < dn) { memmove(DG + a, DG + a + 1, sizeof(struct dlg) * (size_t)(dn - a - 1)); dn--; } else return 0;
        dl_speichern(); return 1;
    }
    case BD_DL_OEFFNEN: {
        dl_laden(); if (!DG || a < 0 || a >= dn || !DG[a].ok) return 0;
        struct vfs_dirent info; if (vfs_stat(DG[a].pfad, &info) != 0) return -1;   /* Datei ist weg */
        explorer_datei_oeffnen(DG[a].pfad, DG[a].name); return 1;
    }
    case BD_FAV_LISTE: {
        int n = browser_fav_extern(0, 0, 0, 0, 0);
        for (int i = 0; i < n; i++) {
            char u[270]; browser_fav_extern(1, i, 0, u, sizeof u); char z[24]; int zn = zahl_text(z, (uint64_t)i); z[zn] = 0;
            if (p + 300 > max) break;
            p = anh(out, p, max, z); out[p++] = '|'; p = anh(out, p, max, u); out[p++] = '\n';
        }
        return p;
    }
    case BD_FAV_LOESCHEN: return browser_fav_extern(2, a, 0, 0, 0);
    case BD_FAV_BEWEGEN: return browser_fav_extern(3, a, b, 0, 0);
    case BD_SP_LISTE: {
        char o[100]; int bytes;
        for (int d = 1; d >= 0; d--) for (int i = 0; ws_aufzaehlen(d, i, o, sizeof o, &bytes); i++) {
            char by[24]; int zn = zahl_text(by, (uint64_t)bytes); by[zn] = 0;
            if (p + 140 > max) break;
            out[p++] = d ? '1' : '0'; out[p++] = '|'; p = anh(out, p, max, o); out[p++] = '|'; p = anh(out, p, max, by); out[p++] = '\n';
        }
        return p;
    }
    case BD_SP_LOESCHEN: {
        char o[100]; if (in_len == 0 || in_len >= sizeof o) return 0; memcpy(o, in, in_len); o[in_len] = 0;
        return ws_loeschen(a ? 1 : 0, o);
    }
    }
    (void)b; (void)in; (void)in_len;
    return -1;
}

unsigned bd_seite_erzeugen(const char* name, char* out, unsigned max) {
    for (int i = 0; bd_seiten[i].name; i++) if (!strcmp(bd_seiten[i].name, name)) {
        unsigned n = bd_seiten[i].laenge; if (n + 1 > max) return 0;
        memcpy(out, bd_seiten[i].html, n); out[n] = 0; return n;
    }
    return 0;
}
