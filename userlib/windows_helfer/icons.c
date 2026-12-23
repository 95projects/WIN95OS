/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
/* w95crt.dll, Symbole (Stufe 5b): echte Symbole aus .ico-Dateien und Ressourcen (BMP- und PNG-Bilder mit Alphakanal) */
#include <windows.h>
#include <stdint.h>
#include <string.h>
#include <stdlib.h>
#include <wchar.h>

#define W WINAPI
__declspec(dllimport) uint64_t w95k_BlitARGB(HDC dc, int x, int y, int dw, int dh, const void* px, uint64_t pack);

#define MAGIC 0x4F434957u
typedef struct { uint32_t magic; int cx, cy, hx, hy, cursor; uint32_t* px; } WICON;   /* px: BGRA, oben nach unten */
static WICON* ic(HICON h) { if ((uintptr_t)h < 0x100000) return 0; WICON* i = (WICON*)h; return i->magic == MAGIC ? i : 0; }
static WICON* neu(int cx, int cy, uint32_t* px) { WICON* i = (WICON*)calloc(1, sizeof *i); if (!i) { free(px); return 0; } i->magic = MAGIC; i->cx = cx; i->cy = cy; i->px = px; return i; }

/* ───── Entpacken (deflate, nach dem Prinzip von puff) ───── */
typedef struct { const uint8_t* s; size_t n, pos; uint32_t bit; int cnt; uint8_t* d; size_t dn, dp; int err; } INF;
typedef struct { uint16_t cnt[16]; uint16_t sym[288]; } HT;
static int getb(INF* z) { if (z->cnt == 0) { if (z->pos >= z->n) { z->err = 1; return 0; } z->bit = z->s[z->pos++]; z->cnt = 8; } int b = (int)(z->bit & 1); z->bit >>= 1; z->cnt--; return b; }
static uint32_t bits(INF* z, int n) { uint32_t v = 0; for (int i = 0; i < n; i++) v |= (uint32_t)getb(z) << i; return v; }
static void baue(HT* t, const uint8_t* len, int n) {
    memset(t->cnt, 0, sizeof t->cnt); for (int i = 0; i < n; i++) t->cnt[len[i]]++; t->cnt[0] = 0;
    uint16_t offs[16]; offs[1] = 0; for (int i = 1; i < 15; i++) offs[i + 1] = (uint16_t)(offs[i] + t->cnt[i]);
    for (int i = 0; i < n; i++) if (len[i]) t->sym[offs[len[i]]++] = (uint16_t)i;
}
static int dekod(INF* z, const HT* t) {
    int code = 0, first = 0, index = 0;
    for (int l = 1; l < 16; l++) { code |= getb(z); int c = t->cnt[l]; if (code - c < first) return t->sym[index + (code - first)]; index += c; first += c; first <<= 1; code <<= 1; if (z->err) return -1; }
    z->err = 1; return -1;
}
static const uint16_t LB[29] = { 3,4,5,6,7,8,9,10,11,13,15,17,19,23,27,31,35,43,51,59,67,83,99,115,131,163,195,227,258 };
static const uint16_t LE[29] = { 0,0,0,0,0,0,0,0,1,1,1,1,2,2,2,2,3,3,3,3,4,4,4,4,5,5,5,5,0 };
static const uint16_t DB[30] = { 1,2,3,4,5,7,9,13,17,25,33,49,65,97,129,193,257,385,513,769,1025,1537,2049,3073,4097,6145,8193,12289,16385,24577 };
static const uint16_t DE[30] = { 0,0,0,0,1,1,2,2,3,3,4,4,5,5,6,6,7,7,8,8,9,9,10,10,11,11,12,12,13,13 };
static int codes(INF* z, const HT* lc, const HT* dc) {
    for (;;) {
        int s = dekod(z, lc); if (s < 0 || z->err) return -1;
        if (s < 256) { if (z->dp >= z->dn) return -1; z->d[z->dp++] = (uint8_t)s; }
        else if (s == 256) return 0;
        else {
            s -= 257; if (s >= 29) return -1; int len = LB[s] + (int)bits(z, LE[s]);
            int ds = dekod(z, dc); if (ds < 0 || ds >= 30) return -1; size_t dist = DB[ds] + bits(z, DE[ds]);
            if (dist > z->dp || z->dp + (size_t)len > z->dn) return -1;
            for (int i = 0; i < len; i++) { z->d[z->dp] = z->d[z->dp - dist]; z->dp++; }
        }
    }
}
static int entpacken(const uint8_t* s, size_t n, uint8_t* d, size_t dn) {
    INF z; memset(&z, 0, sizeof z); z.s = s; z.n = n; z.d = d; z.dn = dn; int last;
    do {
        last = getb(&z); int typ = (int)bits(&z, 2); if (z.err) return -1;
        if (typ == 0) {
            z.cnt = 0; if (z.pos + 4 > z.n) return -1; unsigned len = s[z.pos] | (s[z.pos + 1] << 8); z.pos += 4;
            if (z.pos + len > z.n || z.dp + len > z.dn) return -1; memcpy(z.d + z.dp, s + z.pos, len); z.pos += len; z.dp += len;
        } else if (typ == 1) {
            uint8_t l[288]; for (int i = 0; i < 144; i++) l[i] = 8; for (int i = 144; i < 256; i++) l[i] = 9; for (int i = 256; i < 280; i++) l[i] = 7; for (int i = 280; i < 288; i++) l[i] = 8;
            HT lc, dc; baue(&lc, l, 288); uint8_t dl[30]; for (int i = 0; i < 30; i++) dl[i] = 5; baue(&dc, dl, 30);
            if (codes(&z, &lc, &dc)) return -1;
        } else if (typ == 2) {
            static const uint8_t ord[19] = { 16,17,18,0,8,7,9,6,10,5,11,4,12,3,13,2,14,1,15 };
            int nl = (int)bits(&z, 5) + 257, nd = (int)bits(&z, 5) + 1, nc = (int)bits(&z, 4) + 4; if (nl > 286 || nd > 30) return -1;
            uint8_t len[320]; memset(len, 0, sizeof len); for (int i = 0; i < nc; i++) len[ord[i]] = (uint8_t)bits(&z, 3);
            HT hc; baue(&hc, len, 19); int idx = 0; uint8_t ll[320]; memset(ll, 0, sizeof ll);
            while (idx < nl + nd) {
                int sy = dekod(&z, &hc); if (sy < 0) return -1;
                if (sy < 16) ll[idx++] = (uint8_t)sy;
                else { int rep, v = 0; if (sy == 16) { if (!idx) return -1; v = ll[idx - 1]; rep = 3 + (int)bits(&z, 2); } else if (sy == 17) rep = 3 + (int)bits(&z, 3); else rep = 11 + (int)bits(&z, 7);
                    if (idx + rep > nl + nd) return -1; while (rep--) ll[idx++] = (uint8_t)v; }
            }
            HT lc, dc; baue(&lc, ll, nl); baue(&dc, ll + nl, nd); if (codes(&z, &lc, &dc)) return -1;
        } else return -1;
    } while (!last);
    return (int)z.dp;
}

/* ───── PNG ───── */
static uint32_t be32(const uint8_t* p) { return ((uint32_t)p[0] << 24) | (p[1] << 16) | (p[2] << 8) | p[3]; }
static WICON* png_dekod(const uint8_t* d, size_t n) {
    if (n < 33 || memcmp(d, "\x89PNG\r\n\x1a\n", 8)) return 0;
    uint32_t w = 0, h = 0; int tiefe = 0, typ = 0, il = 0; uint8_t pal[256][4]; int npal = 0; uint8_t* z = 0; size_t zn = 0, zc = 0; size_t p = 8; int ok = 1;
    for (int i = 0; i < 256; i++) { pal[i][0] = pal[i][1] = pal[i][2] = 0; pal[i][3] = 255; }
    while (p + 12 <= n) {
        uint32_t l = be32(d + p); const uint8_t* t = d + p + 4; const uint8_t* b = d + p + 8; if (p + 12 + l > n) break;
        if (!memcmp(t, "IHDR", 4) && l >= 13) { w = be32(b); h = be32(b + 4); tiefe = b[8]; typ = b[9]; il = b[12]; }
        else if (!memcmp(t, "PLTE", 4)) { npal = (int)(l / 3); if (npal > 256) npal = 256; for (int i = 0; i < npal; i++) { pal[i][0] = b[i * 3 + 2]; pal[i][1] = b[i * 3 + 1]; pal[i][2] = b[i * 3]; } }
        else if (!memcmp(t, "tRNS", 4) && typ == 3) { for (uint32_t i = 0; i < l && i < 256; i++) pal[i][3] = b[i]; }
        else if (!memcmp(t, "IDAT", 4)) { if (zn + l > zc) { zc = (zn + l) * 2; uint8_t* nz = (uint8_t*)realloc(z, zc); if (!nz) { ok = 0; break; } z = nz; } memcpy(z + zn, b, l); zn += l; }
        else if (!memcmp(t, "IEND", 4)) break;
        p += 12 + l;
    }
    WICON* r = 0;
    /* Farbtiefen: 8 und 16 Bit je Kanal, bei Palette/Grau auch 1, 2 und 4 Bit (Rufus-Symbole sind 4-Bit-Palette) */
    int tiefe_ok = tiefe == 8 || tiefe == 16 || ((typ == 3 || typ == 0) && (tiefe == 1 || tiefe == 2 || tiefe == 4));
    if (ok && z && w && h && w <= 1024 && h <= 1024 && tiefe_ok && !il && (typ == 6 || typ == 2 || typ == 3 || typ == 0 || typ == 4)) {
        int kan = typ == 6 ? 4 : typ == 2 ? 3 : typ == 4 ? 2 : 1;
        int bpp = tiefe >= 8 ? kan * (tiefe / 8) : 1;   /* Abstand fuer die Zeilenfilter in Byte */
        size_t zeile = ((size_t)w * kan * tiefe + 7) / 8, gr = (zeile + 1) * h;
        uint8_t* raw = (uint8_t*)malloc(gr); uint32_t* px = (uint32_t*)malloc((size_t)w * h * 4);
        if (raw && px && zn > 2 && entpacken(z + 2, zn - 2, raw, gr) >= (int)gr) {
            for (uint32_t y = 0; y < h; y++) {
                uint8_t* c = raw + y * (zeile + 1); int f = *c++; uint8_t* up = y ? raw + (y - 1) * (zeile + 1) + 1 : 0;
                for (size_t x = 0; x < zeile; x++) {
                    int a = x >= (size_t)bpp ? c[x - bpp] : 0, b = up ? up[x] : 0, cc = (up && x >= (size_t)bpp) ? up[x - bpp] : 0, v = c[x];
                    switch (f) { case 1: v += a; break; case 2: v += b; break; case 3: v += (a + b) / 2; break;
                        case 4: { int pp = a + b - cc, pa = abs(pp - a), pb = abs(pp - b), pc = abs(pp - cc); v += (pa <= pb && pa <= pc) ? a : (pb <= pc ? b : cc); break; } }
                    c[x] = (uint8_t)v;
                }
                for (uint32_t x = 0; x < w; x++) {
                    uint32_t R, G, B, A = 255;
                    if (tiefe < 8) {   /* gepackte Palette/Grau: Wert aus den oberen Bits zuerst */
                        uint32_t bit = x * (uint32_t)tiefe, v = (c[bit / 8] >> (8 - tiefe - (int)(bit % 8))) & ((1u << tiefe) - 1);
                        if (typ == 3) { R = pal[v][2]; G = pal[v][1]; B = pal[v][0]; A = pal[v][3]; } else { R = G = B = v * 255 / ((1u << tiefe) - 1); }
                        px[y * w + x] = (A << 24) | (R << 16) | (G << 8) | B; continue;
                    }
                    int s = tiefe / 8;   /* 16 Bit: hoeherwertiges Byte */
                    const uint8_t* q = c + (size_t)x * bpp;
                    if (typ == 6) { R = q[0]; G = q[s]; B = q[2 * s]; A = q[3 * s]; } else if (typ == 2) { R = q[0]; G = q[s]; B = q[2 * s]; }
                    else if (typ == 3) { R = pal[q[0]][2]; G = pal[q[0]][1]; B = pal[q[0]][0]; A = pal[q[0]][3]; } else { R = G = B = q[0]; if (typ == 4) A = q[s]; }
                    px[y * w + x] = (A << 24) | (R << 16) | (G << 8) | B;
                }
            }
            r = neu((int)w, (int)h, px); px = 0;
        }
        free(raw); free(px);
    }
    free(z); return r;
}

/* ───── BMP-Bild im Symbol (XOR-Bild + AND-Maske) ───── */
static WICON* bmp_dekod(const uint8_t* d, size_t n) {
    if (n < 40) return 0; uint32_t bs = *(const uint32_t*)d; int w = *(const int32_t*)(d + 4), h2 = *(const int32_t*)(d + 8); int bpp = *(const uint16_t*)(d + 14); uint32_t comp = *(const uint32_t*)(d + 16), ncol = *(const uint32_t*)(d + 32);
    if (bs < 40 || w <= 0 || w > 1024 || h2 == 0) return 0; int h = (h2 < 0 ? -h2 : h2) / 2; if (h <= 0 || h > 1024 || comp > 3) return 0;
    if (bpp <= 8 && !ncol) ncol = 1u << bpp; const uint8_t* pal = d + bs; const uint8_t* xo = pal + (bpp <= 8 ? ncol * 4 : 0);
    size_t xz = (((size_t)w * bpp + 31) / 32) * 4, az = (((size_t)w + 31) / 32) * 4; if ((size_t)(xo - d) + xz * h > n) return 0;
    const uint8_t* am = xo + xz * h; int hat_am = (size_t)(am - d) + az * h <= n;
    uint32_t* px = (uint32_t*)malloc((size_t)w * h * 4); if (!px) return 0; int alpha_da = 0;
    for (int y = 0; y < h; y++) {
        const uint8_t* r = xo + xz * (size_t)(h - 1 - y); const uint8_t* m = hat_am ? am + az * (size_t)(h - 1 - y) : 0;
        for (int x = 0; x < w; x++) {
            uint32_t B, G, R, A = 255;
            if (bpp == 32) { B = r[x * 4]; G = r[x * 4 + 1]; R = r[x * 4 + 2]; A = r[x * 4 + 3]; if (A) alpha_da = 1; }
            else if (bpp == 24) { B = r[x * 3]; G = r[x * 3 + 1]; R = r[x * 3 + 2]; }
            else { unsigned i = bpp == 8 ? r[x] : bpp == 4 ? ((r[x / 2] >> ((x & 1) ? 0 : 4)) & 15) : ((r[x / 8] >> (7 - (x & 7))) & 1); if (i >= ncol) i = 0; B = pal[i * 4]; G = pal[i * 4 + 1]; R = pal[i * 4 + 2]; }
            if (bpp != 32 && m && ((m[x / 8] >> (7 - (x & 7))) & 1)) A = 0;
            px[(size_t)y * w + x] = (A << 24) | (R << 16) | (G << 8) | B;
        }
    }
    if (bpp == 32 && !alpha_da) for (int y = 0; y < h; y++) for (int x = 0; x < w; x++) { const uint8_t* m = hat_am ? am + az * (size_t)(h - 1 - y) : 0; uint32_t* q = &px[(size_t)y * w + x]; *q = (*q & 0xFFFFFF) | ((m && ((m[x / 8] >> (7 - (x & 7))) & 1)) ? 0 : 0xFF000000u); }
    return neu(w, h, px);
}
static WICON* bild_dekod(const uint8_t* d, size_t n) { WICON* i = png_dekod(d, n); return i ? i : bmp_dekod(d, n); }

/* ───── Verzeichnisse: Ressource (GRPICONDIR) und Datei (ICONDIR) ───── */
#pragma pack(push, 1)
typedef struct { BYTE w, h, c, r; WORD pl, bit; DWORD bytes; WORD id; } GRPE;
typedef struct { BYTE w, h, c, r; WORD pl, bit; DWORD bytes, off; } FILEE;
#pragma pack(pop)
static int waehle(int n, int (*bw)(const void*, int), const void* e, int cx, int cy) {   /* bestes Bild fuer die Wunschgroesse */
    int best = -1; long bs = 0x7fffffff; (void)cy;
    for (int i = 0; i < n; i++) { int w = 0, b = 0; int g = bw(e, i); w = g & 0xFFFF; b = g >> 16; if (!w) w = 256; long d = (long)(w >= cx ? w - cx : (cx - w) * 4) * 64 - b; if (d < bs) { bs = d; best = i; } }
    return best;
}
static int bw_grp(const void* e, int i) { const GRPE* g = (const GRPE*)e + i; return (g->w ? g->w : 256) | (g->bit << 16); }
static int bw_file(const void* e, int i) { const FILEE* g = (const FILEE*)e + i; return (g->w ? g->w : 256) | (g->bit << 16); }
int W w95_LookupIconIdFromDirectoryEx(const BYTE* dir, BOOL ficon, int cx, int cy, UINT fl) {
    (void)ficon; (void)fl; if (!dir) return 0; int n = *(const WORD*)(dir + 4); if (n <= 0) return 0; if (cx <= 0) cx = 32;
    const GRPE* e = (const GRPE*)(dir + 6); int k = waehle(n, bw_grp, e, cx, cy); return k < 0 ? 0 : e[k].id;
}
int W w95_LookupIconIdFromDirectory(const BYTE* dir, BOOL ficon) { return w95_LookupIconIdFromDirectoryEx(dir, ficon, 32, 32, 0); }

static const void* res_name(const void* name, int wide) { (void)wide; return name; }
static WICON* ico_ressource(HINSTANCE i, const void* name, int wide, int cx, int cy) {
    if (!i) i = GetModuleHandleA(0); if (cx <= 0) cx = 32; if (cy <= 0) cy = cx;
    HRSRC r = wide ? FindResourceW(i, (LPCWSTR)res_name(name, wide), (LPCWSTR)RT_GROUP_ICON) : FindResourceA(i, (LPCSTR)res_name(name, wide), (LPCSTR)RT_GROUP_ICON); if (!r) return 0;
    HGLOBAL g = LoadResource(i, r); if (!g) return 0; const BYTE* dir = (const BYTE*)LockResource(g); if (!dir) return 0;
    int id = w95_LookupIconIdFromDirectoryEx(dir, TRUE, cx, cy, 0); if (!id) return 0;
    HRSRC ri = FindResourceA(i, MAKEINTRESOURCEA(id), (LPCSTR)RT_ICON); if (!ri) return 0; HGLOBAL gi = LoadResource(i, ri); if (!gi) return 0;
    const BYTE* d = (const BYTE*)LockResource(gi); return d ? bild_dekod(d, SizeofResource(i, ri)) : 0;
}
static WICON* ico_datei(const char* pfad, int cx, int cy) {
    HANDLE f = CreateFileA(pfad, GENERIC_READ, FILE_SHARE_READ, 0, OPEN_EXISTING, 0, 0); if (f == INVALID_HANDLE_VALUE) return 0; DWORD n = GetFileSize(f, 0), g = 0; WICON* r = 0;
    if (n > 22 && n < 32u * 1024 * 1024) { BYTE* p = (BYTE*)malloc(n); if (p && ReadFile(f, p, n, &g, 0) && g == n && *(WORD*)(p + 2) == 1) {
        int c = *(WORD*)(p + 4); if (cx <= 0) cx = 32; if (cy <= 0) cy = cx; if (6 + c * 16 <= (int)n) { const FILEE* e = (const FILEE*)(p + 6); int k = waehle(c, bw_file, e, cx, cy);
            if (k >= 0 && e[k].off + e[k].bytes <= n) r = bild_dekod(p + e[k].off, e[k].bytes); } }
        free(p); }
    CloseHandle(f); return r;
}

/* Von extra2.c aufgerufen (LoadImage): Handle oder 0 */
HANDLE w95i_laden(HINSTANCE i, const void* name, int cx, int cy, UINT fl, int wide) {
    WICON* r = 0;
    if (fl & LR_LOADFROMFILE) { char a[MAX_PATH]; if (wide) WideCharToMultiByte(CP_ACP, 0, (LPCWSTR)name, -1, a, sizeof a, 0, 0); else { strncpy(a, (const char*)name, sizeof a - 1); } a[MAX_PATH - 1] = 0; r = ico_datei(a, cx, cy); }
    else if (i || (uintptr_t)name >= 0x10000) r = ico_ressource(i, name, wide, cx, cy);
    return (HANDLE)r;
}
HICON W w95_CreateIconFromResourceEx(BYTE* bits, DWORD n, BOOL ficon, DWORD ver, int cx, int cy, UINT fl) { (void)ficon; (void)ver; (void)cx; (void)cy; (void)fl; return (HICON)bild_dekod(bits, n); }
HICON W w95_CreateIconFromResource(BYTE* bits, DWORD n, BOOL ficon, DWORD ver) { return w95_CreateIconFromResourceEx(bits, n, ficon, ver, 0, 0, 0); }

/* ───── Zeichnen und Verwalten ───── */
void w95i_zeichnen(HDC dc, int x, int y, int cx, int cy, HICON h, int maske) {
    WICON* i = ic(h); if (!i || !i->px) return; if (cx <= 0) cx = i->cx; if (cy <= 0) cy = i->cy;
    w95k_BlitARGB(dc, x, y, cx, cy, i->px, (uint64_t)i->cx | ((uint64_t)i->cy << 20) | ((uint64_t)(maske ? 1 : 0) << 40));
}
BOOL W w95_DrawIconEx(HDC d, int x, int y, HICON h, int cx, int cy, UINT s, HBRUSH b, UINT f) {
    (void)s; (void)b; WICON* i = ic(h); if (!i) return TRUE; if (!cx || (f & 0x8)) cx = i->cx; if (!cy || (f & 0x8)) cy = i->cy;
    if (f & 1 /*DI_MASK*/ && !(f & 2)) return TRUE; w95i_zeichnen(d, x, y, cx, cy, h, 0); return TRUE;
}
BOOL W w95_DrawIcon(HDC d, int x, int y, HICON h) { return w95_DrawIconEx(d, x, y, h, 0, 0, 0, 0, 3); }
BOOL W w95_DestroyIcon(HICON h) { WICON* i = ic(h); if (i) { i->magic = 0; free(i->px); free(i); } return TRUE; }
HICON W w95_CopyIcon(HICON h) { WICON* i = ic(h); if (!i) return h; uint32_t* p = (uint32_t*)malloc((size_t)i->cx * i->cy * 4); if (!p) return 0; memcpy(p, i->px, (size_t)i->cx * i->cy * 4); WICON* n = neu(i->cx, i->cy, p); if (n) { n->hx = i->hx; n->hy = i->hy; n->cursor = i->cursor; } return (HICON)n; }
HICON W w95_CopyImage(HANDLE h, UINT t, int cx, int cy, UINT f) { (void)t; (void)cx; (void)cy; (void)f; return ic((HICON)h) ? w95_CopyIcon((HICON)h) : (HICON)h; }

BOOL W w95_GetIconInfo(HICON h, ICONINFO* ii) {
    WICON* i = ic(h); if (!ii) return FALSE; memset(ii, 0, sizeof *ii); if (!i) return FALSE;
    ii->fIcon = !i->cursor; ii->xHotspot = (DWORD)i->hx; ii->yHotspot = (DWORD)i->hy;
    HDC sd = GetDC(0); HBITMAP col = CreateCompatibleBitmap(sd, i->cx, i->cy); HBITMAP mk = CreateCompatibleBitmap(sd, i->cx, i->cy); ReleaseDC(0, sd);
    HDC m = CreateCompatibleDC(0); HGDIOBJ o = SelectObject(m, col); RECT r = { 0, 0, i->cx, i->cy }; HBRUSH b = CreateSolidBrush(0); FillRect(m, &r, b); DeleteObject(b); w95i_zeichnen(m, 0, 0, i->cx, i->cy, h, 1); SelectObject(m, o);
    o = SelectObject(m, mk); b = CreateSolidBrush(RGB(255, 255, 255)); FillRect(m, &r, b); DeleteObject(b);
    for (int y = 0; y < i->cy; y++) for (int x = 0; x < i->cx; x++) if ((i->px[y * i->cx + x] >> 24) >= 128) SetPixelV(m, x, y, 0);
    SelectObject(m, o); DeleteDC(m); ii->hbmColor = col; ii->hbmMask = mk; return TRUE;
}
HICON W w95_CreateIconIndirect(ICONINFO* ii) {
    if (!ii || !ii->hbmColor) return 0; BITMAP bm; if (!GetObject(ii->hbmColor, sizeof bm, &bm) || bm.bmWidth <= 0 || bm.bmHeight <= 0) return 0; int w = bm.bmWidth, h = bm.bmHeight;
    uint32_t* px = (uint32_t*)malloc((size_t)w * h * 4); uint32_t* mp = ii->hbmMask ? (uint32_t*)malloc((size_t)w * h * 4) : 0; if (!px) { free(mp); return 0; }
    BITMAPINFO bi; memset(&bi, 0, sizeof bi); bi.bmiHeader.biSize = sizeof bi.bmiHeader; bi.bmiHeader.biWidth = w; bi.bmiHeader.biHeight = -h; bi.bmiHeader.biPlanes = 1; bi.bmiHeader.biBitCount = 32;
    HDC dc = GetDC(0); GetDIBits(dc, ii->hbmColor, 0, h, px, &bi, DIB_RGB_COLORS); if (mp) GetDIBits(dc, ii->hbmMask, 0, h, mp, &bi, DIB_RGB_COLORS); ReleaseDC(0, dc);
    int a_da = 0; for (int k = 0; k < w * h; k++) if (px[k] >> 24) { a_da = 1; break; }
    for (int k = 0; k < w * h; k++) { uint32_t v = px[k] & 0xFFFFFF; uint32_t a = 255; if (mp && (mp[k] & 0xFFFFFF) != 0 && !a_da) a = 0; else if (a_da) a = px[k] >> 24; px[k] = v | (a << 24); }
    free(mp); WICON* n = neu(w, h, px); if (n) { n->hx = (int)ii->xHotspot; n->hy = (int)ii->yHotspot; n->cursor = !ii->fIcon; } return (HICON)n;
}

/* Hilfen fuer die Bildliste */
HICON w95i_aus_argb(const uint32_t* px, int w, int h) { uint32_t* p = (uint32_t*)malloc((size_t)w * h * 4); if (!p) return 0; memcpy(p, px, (size_t)w * h * 4); return (HICON)neu(w, h, p); }
const uint32_t* w95i_px(HICON h, int* w, int* hh) { WICON* i = ic(h); if (!i) return 0; *w = i->cx; *hh = i->cy; return i->px; }
