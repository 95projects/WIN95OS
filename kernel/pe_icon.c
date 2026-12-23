/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
#include "pe_icon.h"
#include "vfs.h"
#include "heap.h"
#include "string.h"
#include "framebuffer.h"
#include "paket.h"
#include "browserbild.h"

/* ─── Datei lesen ─── */
static int g_fd = -1;
static int rd(uint32_t off, void* buf, uint32_t n) {
    if (vfs_seek(g_fd, (int32_t)off, 0) < 0) return 0;
    return vfs_read(g_fd, buf, n) == (int)n;
}
static uint32_t u16(const uint8_t* p) { return (uint32_t)p[0] | ((uint32_t)p[1] << 8); }
static uint32_t u32(const uint8_t* p) { return u16(p) | (u16(p + 2) << 16); }

/* ─── PE-Kopf ─── */
struct pe_info {
    uint32_t res_rva, res_size;
    uint32_t nsect;
    struct { uint32_t va, vsize, raw, rawsize; } sect[24];
};

static int pe_kopf(struct pe_info* pi) {
    uint8_t b[64];
    if (!rd(0, b, 64) || b[0] != 'M' || b[1] != 'Z') return 0;
    uint32_t nt = u32(b + 60);
    if (nt < 64 || nt > 4096) return 0;
    uint8_t h[24 + 240];
    if (!rd(nt, h, sizeof h)) return 0;
    if (h[0] != 'P' || h[1] != 'E' || h[2] || h[3]) return 0;
    uint32_t ns = u16(h + 6), osz = u16(h + 20);
    if (ns == 0 || ns > 24 || u16(h + 24) != 0x20B) return 0;       /* nur PE32+ */
    pi->res_rva = u32(h + 24 + 112 + 2 * 8);                          /* Datenverzeichnis 2 = Ressourcen */
    pi->res_size = u32(h + 24 + 112 + 2 * 8 + 4);
    if (!pi->res_rva) return 0;
    pi->nsect = ns;
    uint8_t s[40];
    for (uint32_t i = 0; i < ns; i++) {
        if (!rd(nt + 24 + osz + i * 40, s, 40)) return 0;
        pi->sect[i].vsize = u32(s + 8); pi->sect[i].va = u32(s + 12);
        pi->sect[i].rawsize = u32(s + 16); pi->sect[i].raw = u32(s + 20);
    }
    return 1;
}

static int rva_off(const struct pe_info* pi, uint32_t rva, uint32_t* off) {
    for (uint32_t i = 0; i < pi->nsect; i++) {
        uint32_t sz = pi->sect[i].vsize > pi->sect[i].rawsize ? pi->sect[i].vsize : pi->sect[i].rawsize;
        if (rva >= pi->sect[i].va && rva < pi->sect[i].va + sz) { *off = pi->sect[i].raw + (rva - pi->sect[i].va); return 1; }
    }
    return 0;
}

/* ─── Ressourcenverzeichnis ─── */
/* Eintrag in einem Verzeichnis suchen: id (>=0) oder erster Eintrag (id < 0). Rueckgabe: Offset-Feld (Bit 31 = Unterverzeichnis). */
static int res_eintrag(const struct pe_info* pi, uint32_t dir_off, int64_t id, uint32_t* ziel) {
    uint32_t base; if (!rva_off(pi, pi->res_rva, &base)) return 0;
    uint8_t d[16];
    if (!rd(base + dir_off, d, 16)) return 0;
    uint32_t n = u16(d + 12) + u16(d + 14);
    if (n > 512) n = 512;
    for (uint32_t i = 0; i < n; i++) {
        uint8_t e[8];
        if (!rd(base + dir_off + 16 + i * 8, e, 8)) return 0;
        uint32_t name = u32(e);
        if (id < 0 || (!(name & 0x80000000u) && (int64_t)name == id)) { *ziel = u32(e + 4); return 1; }
    }
    return 0;
}

/* Typ/Name/Sprache -> Datenbereich (Datei-Offset + Groesse) */
static int res_suche(const struct pe_info* pi, uint32_t typ, int64_t name, uint32_t* off, uint32_t* size, uint32_t* name_out) {
    uint32_t t;
    if (!res_eintrag(pi, 0, typ, &t) || !(t & 0x80000000u)) return 0;
    uint32_t nm;
    if (name >= 0) {
        if (!res_eintrag(pi, t & 0x7FFFFFFFu, name, &nm)) return 0;
    } else {
        /* erster Eintrag mit Zahlen-Namen */
        uint32_t base; if (!rva_off(pi, pi->res_rva, &base)) return 0;
        uint8_t d[16]; if (!rd(base + (t & 0x7FFFFFFFu), d, 16)) return 0;
        uint32_t n = u16(d + 12) + u16(d + 14), k;
        int gefunden = 0;
        for (k = 0; k < n && k < 64; k++) {
            uint8_t e[8]; if (!rd(base + (t & 0x7FFFFFFFu) + 16 + k * 8, e, 8)) return 0;
            if (!(u32(e) & 0x80000000u)) { nm = u32(e + 4); if (name_out) *name_out = u32(e); gefunden = 1; break; }
        }
        if (!gefunden) return 0;
    }
    if (!(nm & 0x80000000u)) return 0;
    uint32_t lang;
    if (!res_eintrag(pi, nm & 0x7FFFFFFFu, -1, &lang) || (lang & 0x80000000u)) return 0;
    uint32_t base; if (!rva_off(pi, pi->res_rva, &base)) return 0;
    uint8_t de[16]; if (!rd(base + lang, de, 16)) return 0;
    uint32_t rva = u32(de), sz = u32(de + 4), o;
    if (!rva_off(pi, rva, &o)) return 0;
    *off = o; *size = sz;
    return 1;
}

/* ─── Bild decodieren (DIB im Symbol: Hoehe = 2 * Bildhoehe, danach UND-Maske) ─── */
static int dib_zu_argb(const uint8_t* d, uint32_t n, uint32_t* aus, int* w_out, int* h_out) {
    if (n < 40 || u32(d) < 40) return 0;
    int w = (int)u32(d + 4), h2 = (int)u32(d + 8), bpp = (int)u16(d + 14);
    uint32_t comp = u32(d + 16), clr = u32(d + 32), hs = u32(d);
    if (comp != 0 || w <= 0 || w > 256 || h2 < 2 || h2 > 512) return 0;
    int h = h2 / 2;
    if (bpp != 1 && bpp != 4 && bpp != 8 && bpp != 24 && bpp != 32) return 0;
    uint32_t pal_n = bpp <= 8 ? (clr ? clr : (1u << bpp)) : 0;
    if (pal_n > 256) return 0;
    const uint8_t* pal = d + hs;
    const uint8_t* xor_ = pal + pal_n * 4;
    uint32_t stride = (((uint32_t)w * (uint32_t)bpp + 31) / 32) * 4;
    const uint8_t* mask = xor_ + stride * (uint32_t)h;
    uint32_t mstride = (((uint32_t)w + 31) / 32) * 4;
    if ((uint32_t)(mask - d) + mstride * (uint32_t)h > n && bpp != 32) return 0;
    if ((uint32_t)(xor_ - d) + stride * (uint32_t)h > n) return 0;
    int mask_ok = (uint32_t)(mask - d) + mstride * (uint32_t)h <= n;
    int hat_alpha = 0;
    if (bpp == 32) for (int y = 0; y < h && !hat_alpha; y++) for (int x = 0; x < w; x++) if (xor_[(uint32_t)y * stride + (uint32_t)x * 4 + 3]) { hat_alpha = 1; break; }
    for (int y = 0; y < h; y++) {
        const uint8_t* row = xor_ + stride * (uint32_t)(h - 1 - y);
        const uint8_t* mrow = mask + mstride * (uint32_t)(h - 1 - y);
        for (int x = 0; x < w; x++) {
            uint32_t r, g, b, a = 255;
            if (bpp == 32) { b = row[x * 4]; g = row[x * 4 + 1]; r = row[x * 4 + 2]; a = hat_alpha ? row[x * 4 + 3] : 255; }
            else if (bpp == 24) { b = row[x * 3]; g = row[x * 3 + 1]; r = row[x * 3 + 2]; }
            else {
                uint32_t idx;
                if (bpp == 8) idx = row[x];
                else if (bpp == 4) idx = (x & 1) ? (row[x / 2] & 15) : (row[x / 2] >> 4);
                else idx = (row[x / 8] >> (7 - (x & 7))) & 1;
                if (idx >= pal_n) idx = 0;
                b = pal[idx * 4]; g = pal[idx * 4 + 1]; r = pal[idx * 4 + 2];
            }
            if ((bpp != 32 || !hat_alpha) && mask_ok && ((mrow[x / 8] >> (7 - (x & 7))) & 1)) a = 0;
            aus[y * w + x] = (a << 24) | (r << 16) | (g << 8) | b;
        }
    }
    *w_out = w; *h_out = h;
    return 1;
}

/* beliebige Groesse -> Zielgroesse, Mittelwert ueber die Quellflaeche (bei Verkleinerung) bzw. naechster Nachbar */
static void skalieren(const uint32_t* q, int qw, int qh, uint32_t* z, int zs) {
    for (int y = 0; y < zs; y++) {
        int y0 = y * qh / zs, y1 = (y + 1) * qh / zs; if (y1 <= y0) y1 = y0 + 1;
        for (int x = 0; x < zs; x++) {
            int x0 = x * qw / zs, x1 = (x + 1) * qw / zs; if (x1 <= x0) x1 = x0 + 1;
            uint32_t sa = 0, sr = 0, sg = 0, sb = 0, c = 0;
            for (int yy = y0; yy < y1 && yy < qh; yy++) for (int xx = x0; xx < x1 && xx < qw; xx++) {
                uint32_t p = q[yy * qw + xx], a = p >> 24;
                sa += a; sr += ((p >> 16) & 255) * a; sg += ((p >> 8) & 255) * a; sb += (p & 255) * a; c++;
            }
            if (!c || !sa) { z[y * zs + x] = 0; continue; }
            z[y * zs + x] = ((sa / c) << 24) | ((sr / sa) << 16) | ((sg / sa) << 8) | (sb / sa);
        }
    }
}

/* ─── Zwischenspeicher ─── */
#define PI_CACHE 64   /* Dez 2026: 24 -> 64, der Explorer zeigt jetzt je .EXE-Zeile das Symbol (sonst staendiges Neuladen beim Blaettern) */
struct pi_eintrag { char pfad[160]; int zustand; /* 0 frei, 1 ok, -1 keins */ uint32_t p32[1024]; uint32_t p16[256]; };
static struct pi_eintrag* cache[PI_CACHE];
static int cache_n, cache_next;

static int gleich(const char* a, const char* b) {
    while (*a && *b) {
        char x = *a, y = *b;
        if (x >= 'a' && x <= 'z') x -= 32;
        if (y >= 'a' && y <= 'z') y -= 32;
        if (x != y) return 0;
        a++; b++;
    }
    return *a == *b;
}

/* Kann dieses Programm ein eigenes Symbol haben? Billige Pruefung ohne Dateizugriff: .EXE oder Programm eines installierten Pakets. */
int pe_icon_ist_exe(const char* p) {
    if (!p) return 0;
    int n = (int)strlen(p);
    if (n >= 5 && p[n - 4] == '.') {
        char a = p[n - 3], b = p[n - 2], c = p[n - 1];
        if (a >= 'a') a -= 32;
        if (b >= 'a') b -= 32;
        if (c >= 'a') c -= 32;
        if (a == 'E' && b == 'X' && c == 'E') return 1;
    }
    if ((p[0] == 'C' || p[0] == 'c') && p[1] == ':') p += 2;
    {   /* Programm eines Pakets? Unter C:\PROGRAMME(Ix64)\ oder C:\BENUTZER\<Name>\I_Bx64\ */
        extern int paket_programmpfad_ist(const char* pfad);
        return paket_programmpfad_ist(p);
    }
}

/* Bilddatei (PNG/BMP/JPEG/GIF) oder Bild-Bytes -> 32x32 und 16x16 */
static int bild_bytes(const uint8_t* d, uint32_t n, struct pi_eintrag* e) {
    int w = 0, h = 0; uint64_t seiten = 0; const char* fe = 0;
    uint32_t* px = browserbild_argb(d, n, &w, &h, &seiten, &fe);
    if (!px) return 0;
    skalieren(px, w, h, e->p32, 32);
    skalieren(px, w, h, e->p16, 16);
    browserbild_puffer_frei(px, seiten);
    return 1;
}

static int bild_datei(const char* pfad, struct pi_eintrag* e) {
    int fd = vfs_open(pfad);
    if (fd < 0) return 0;
    int ok = 0;
    int len = (vfs_seek(fd, 0, VFS_SEEK_END) == 0) ? vfs_tell(fd) : -1;
    if (len > 8 && len <= (int)BROWSERBILD_MAX_DATEI && vfs_seek(fd, 0, 0) == 0) {
        uint8_t* d = kmalloc((uint32_t)len);
        if (d) {
            if (vfs_read(fd, d, (size_t)len) == len) ok = bild_bytes(d, (uint32_t)len, e);
            kfree(d);
        }
    }
    vfs_close(fd);
    return ok;
}

static int laden(const char* pfad, struct pi_eintrag* e) {
    char sym[160];
    int ps = paket_symbol_fuer_pfad(pfad, sym, sizeof sym);
    if (ps == 1) return bild_datei(sym, e);                          /* Symbol= im Paket */
    struct pe_info* pi = kmalloc(sizeof *pi);
    if (!pi) return 0;
    int ok = 0;
    g_fd = vfs_open(pfad);
    if (g_fd >= 0) {
        uint32_t goff, gsz;
        if (pe_kopf(pi) && res_suche(pi, 14, -1, &goff, &gsz, 0) && gsz >= 6 && gsz <= 2048) {
            uint8_t* g = kmalloc(gsz);
            if (g && rd(goff, g, gsz)) {
                int cnt = (int)u16(g + 4); if (cnt > 40) cnt = 40;
                int best = -1, bscore = -1000000;
                for (int i = 0; i < cnt && 6 + (i + 1) * 14 <= (int)gsz; i++) {
                    const uint8_t* en = g + 6 + i * 14;
                    int w = en[0] ? en[0] : 256, bpp = (int)u16(en + 6);
                    if (w > 128 || bpp == 0) continue;                       /* 256er sind meist PNG */
                    int score = -(w > 32 ? (w - 32) * 4 : (32 - w) * 8) + (bpp >= 24 ? 6 : bpp == 8 ? 3 : 0);
                    if (score > bscore) { bscore = score; best = i; }
                }
                if (best >= 0) {
                    uint32_t id = u16(g + 6 + best * 14 + 12), ioff, isz;
                    if (res_suche(pi, 3, id, &ioff, &isz, 0) && isz >= 40 && isz <= 300000) {
                        uint8_t* d = kmalloc(isz);
                        uint32_t* px = kmalloc(256 * 256 * 4);
                        if (d && px && rd(ioff, d, isz)) {
                            int w, h;
                            if (dib_zu_argb(d, isz, px, &w, &h)) {
                                skalieren(px, w, h, e->p32, 32);
                                skalieren(px, w, h, e->p16, 16);
                                ok = 1;
                            }
                        }
                        if (d) kfree(d);
                        if (px) kfree(px);
                    }
                }
            }
            if (g && !ok) {                                                    /* kein Bitmap-Symbol: PNG-Symbol (meist 256x256) versuchen */
                int cnt = (int)u16(g + 4); if (cnt > 40) cnt = 40;
                for (int i = 0; i < cnt && !ok && 6 + (i + 1) * 14 <= (int)gsz; i++) {
                    const uint8_t* en = g + 6 + i * 14;
                    uint32_t isz = u32(en + 8), ioff, id = u16(en + 12);
                    if (isz < 40 || isz > 600000) continue;
                    uint32_t rsz;
                    if (!res_suche(pi, 3, id, &ioff, &rsz, 0) || rsz != isz) continue;
                    uint8_t* d = kmalloc(isz);
                    if (d && rd(ioff, d, isz) && d[0] == 0x89 && d[1] == 'P' && d[2] == 'N' && d[3] == 'G') ok = bild_bytes(d, isz, e);
                    if (d) kfree(d);
                }
            }
            if (g) kfree(g);
        }
        vfs_close(g_fd);
        g_fd = -1;
    }
    kfree(pi);
    return ok;
}

static struct pi_eintrag* finden(const char* pfad) {
    if (!pfad || !pfad[0] || strlen(pfad) >= sizeof(((struct pi_eintrag*)0)->pfad)) return 0;
    for (int i = 0; i < cache_n; i++) if (gleich(cache[i]->pfad, pfad)) return cache[i];
    struct pi_eintrag* e;
    if (cache_n < PI_CACHE) {
        e = kmalloc(sizeof *e);
        if (!e) return 0;
        cache[cache_n++] = e;
    } else {
        e = cache[cache_next]; cache_next = (cache_next + 1) % PI_CACHE;
    }
    memset(e, 0, sizeof *e);
    memcpy(e->pfad, pfad, strlen(pfad) + 1);
    e->zustand = laden(pfad, e) ? 1 : -1;
    return e;
}

const uint32_t* pe_icon_32(const char* pfad) { struct pi_eintrag* e = finden(pfad); return (e && e->zustand > 0) ? e->p32 : 0; }
const uint32_t* pe_icon_16(const char* pfad) { struct pi_eintrag* e = finden(pfad); return (e && e->zustand > 0) ? e->p16 : 0; }

void pe_icon_zeichnen(const uint32_t* px, int gr, int32_t x, int32_t y) {
    for (int j = 0; j < gr; j++)
        for (int i = 0; i < gr; i++) {
            uint32_t p = px[j * gr + i], a = p >> 24;
            if (a < 128) continue;                                   /* Alpha nur an/aus (Rohpixel-Format des Bildschirms ist nicht fest) */
            uint32_t c = p & 0x00FFFFFF;
            fb_put_pixel((uint32_t)(x + i), (uint32_t)(y + j), c);
        }
}
