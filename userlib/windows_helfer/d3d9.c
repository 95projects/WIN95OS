/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
/* w95crt.dll, Direct3D 9: eigener Software-Renderer (Festfunktions-Pipeline). Alles von Grund auf: Eckpunkte holen, transformieren,
 * beleuchten, Dreiecke am Nahclip beschneiden, mit perspektivisch korrekter Interpolation rastern, texturieren (Stufen), mischen, Tiefentest.
 * Shader (Vertex/Pixel) folgen in d3d9s.c; hier liegen die Ablaufstellen (Haken g_vs_ausfuehren / g_ps_ausfuehren). */
#define CINTERFACE
#define COBJMACROS
#include <windows.h>
#include <d3d9.h>
#include <stdint.h>
#include <string.h>
#include <stdlib.h>
#include <xmmintrin.h>

#define DEV struct dev*
static float fsqrt(float x) { return _mm_cvtss_f32(_mm_sqrt_ss(_mm_set_ss(x))); }
static float ffloor(float x) { int i = (int)x; return (float)(i - (x < (float)i)); }
static float fabsf_(float x) { return x < 0 ? -x : x; }

/* ───── Objekte ───── */
struct surf { const IDirect3DSurface9Vtbl* vt; LONG ref; DEV d; int w, h, fmt, bpp, pitch, level, pool; uint8_t* data; uint32_t* dec; int dec_ok, ist_tex, depth; struct tex* owner; int locked; };
struct tex { const IDirect3DTexture9Vtbl* vt; LONG ref; DEV d; int n, fmt, usage, pool; struct surf lv[12]; DWORD lod; };
struct vbuf { const IDirect3DVertexBuffer9Vtbl* vt; LONG ref; DEV d; int len; uint8_t* data; DWORD usage, fvf; int pool; };
struct ibuf { const IDirect3DIndexBuffer9Vtbl* vt; LONG ref; DEV d; int len, fmt; uint8_t* data; DWORD usage; int pool; };
struct decl { const IDirect3DVertexDeclaration9Vtbl* vt; LONG ref; DEV d; int n; D3DVERTEXELEMENT9 el[24]; };
struct sh { const void* vt; LONG ref; DEV d; int pix; DWORD* code; int n; void* prog; };
struct stream { struct vbuf* vb; UINT off, stride; };
#define NLIGHT 16
struct dev {
    const IDirect3DDevice9Vtbl* vt; LONG ref; struct d3d* d3d; HWND hwnd, focus; D3DPRESENT_PARAMETERS pp; DWORD flags;
    struct surf* bb; struct surf* rt; struct surf* dss; float* zbuf; int zw, zh; struct surf* zsurf;
    D3DVIEWPORT9 vp; float w[16], v[16], p[16], wvp[16], tt[8][16]; int wvp_ok;
    DWORD rs[256]; DWORD tss[8][40]; DWORD smp[16][16]; struct tex* tex[16];
    struct stream st[16]; struct ibuf* ib; struct decl* decl; struct decl fvfdecl; DWORD fvf;
    D3DMATERIAL9 mat; D3DLIGHT9 light[NLIGHT]; int lset[NLIGHT], lon[NLIGHT];
    struct sh* vs; struct sh* ps; float vsc[256][4], psc[224][4]; int vsi[16][4], psi[16][4]; int vsb[16], psb[16];
    int scene; RECT scissor; D3DCLIPSTATUS9 clip;
};
struct d3d { const IDirect3D9Vtbl* vt; LONG ref; };

/* Haken fuer Shader (d3d9s.c); 0 = Festfunktion */
int (*g_vs_ausfuehren)(struct dev* d, const float* attr_in, float* out) = 0;
int (*g_ps_ausfuehren)(struct dev* d, const float* in, float* col, int* kill) = 0;

/* ───── Hilfen ───── */
static const IDirect3D9Vtbl d3dvt; static const IDirect3DDevice9Vtbl devvt; static const IDirect3DSurface9Vtbl survt; static const IDirect3DTexture9Vtbl texvt;
static const IDirect3DVertexBuffer9Vtbl vbvt; static const IDirect3DIndexBuffer9Vtbl ibvt; static const IDirect3DVertexDeclaration9Vtbl declvt;
static int fmt_bpp(int f) {
    switch (f) {
        case D3DFMT_A8R8G8B8: case D3DFMT_X8R8G8B8: case D3DFMT_A8B8G8R8: case D3DFMT_X8B8G8R8: case D3DFMT_D24S8: case D3DFMT_D24X8: case D3DFMT_D32: case D3DFMT_G16R16: case D3DFMT_A2R10G10B10: return 4;
        case D3DFMT_R5G6B5: case D3DFMT_X1R5G5B5: case D3DFMT_A1R5G5B5: case D3DFMT_A4R4G4B4: case D3DFMT_D16: case D3DFMT_A8L8: case D3DFMT_V8U8: return 2;
        case D3DFMT_R8G8B8: return 3;
        case D3DFMT_A8: case D3DFMT_L8: case D3DFMT_P8: return 1;
        case D3DFMT_A16B16G16R16F: return 8; case D3DFMT_A32B32G32R32F: return 16; case D3DFMT_R32F: case D3DFMT_G16R16F: return 4; case D3DFMT_R16F: return 2;
    }
    return 0;
}
static int ist_dxt(int f) { return f == D3DFMT_DXT1 || f == D3DFMT_DXT2 || f == D3DFMT_DXT3 || f == D3DFMT_DXT4 || f == D3DFMT_DXT5; }
static int dxt_blk(int f) { return f == D3DFMT_DXT1 ? 8 : 16; }
static int surf_pitch(int f, int w) { if (ist_dxt(f)) return ((w + 3) / 4) * dxt_blk(f); return w * fmt_bpp(f); }
static int surf_size(int f, int w, int h) { if (ist_dxt(f)) return surf_pitch(f, w) * ((h + 3) / 4); return surf_pitch(f, w) * h; }
static void zero(void* p, size_t n) { memset(p, 0, n); }

/* Pixel -> A8R8G8B8 */
static uint32_t pix32(int f, const uint8_t* p) {
    switch (f) {
        case D3DFMT_A8R8G8B8: return *(const uint32_t*)p; case D3DFMT_X8R8G8B8: return *(const uint32_t*)p | 0xFF000000u;
        case D3DFMT_A8B8G8R8: { uint32_t v = *(const uint32_t*)p; return (v & 0xFF00FF00u) | ((v & 0xFF) << 16) | ((v >> 16) & 0xFF); }
        case D3DFMT_X8B8G8R8: { uint32_t v = *(const uint32_t*)p; return 0xFF000000u | (v & 0xFF00u) | ((v & 0xFF) << 16) | ((v >> 16) & 0xFF); }
        case D3DFMT_R5G6B5: { unsigned v = *(const uint16_t*)p; unsigned r = (v >> 11) & 31, g = (v >> 5) & 63, b = v & 31; return 0xFF000000u | ((r << 3 | r >> 2) << 16) | ((g << 2 | g >> 4) << 8) | (b << 3 | b >> 2); }
        case D3DFMT_X1R5G5B5: case D3DFMT_A1R5G5B5: { unsigned v = *(const uint16_t*)p; unsigned r = (v >> 10) & 31, g = (v >> 5) & 31, b = v & 31; unsigned a = (f == D3DFMT_A1R5G5B5 && !(v & 0x8000)) ? 0 : 255; return (a << 24) | ((r << 3 | r >> 2) << 16) | ((g << 3 | g >> 2) << 8) | (b << 3 | b >> 2); }
        case D3DFMT_A4R4G4B4: { unsigned v = *(const uint16_t*)p; unsigned a = v >> 12, r = (v >> 8) & 15, g = (v >> 4) & 15, b = v & 15; return ((a * 17) << 24) | ((r * 17) << 16) | ((g * 17) << 8) | (b * 17); }
        case D3DFMT_A8: return (uint32_t)p[0] << 24 | 0x00FFFFFFu;
        case D3DFMT_L8: return 0xFF000000u | p[0] * 0x010101u;
        case D3DFMT_A8L8: return (uint32_t)p[1] << 24 | p[0] * 0x010101u;
        case D3DFMT_R8G8B8: return 0xFF000000u | (uint32_t)p[2] << 16 | (uint32_t)p[1] << 8 | p[0];
    }
    return 0xFFFF00FFu;
}
static void pix_set(int f, uint8_t* p, uint32_t c) {
    switch (f) {
        case D3DFMT_A8R8G8B8: case D3DFMT_X8R8G8B8: *(uint32_t*)p = c; break;
        case D3DFMT_R5G6B5: *(uint16_t*)p = (uint16_t)(((c >> 8) & 0xF800) | ((c >> 5) & 0x7E0) | ((c >> 3) & 31)); break;
        case D3DFMT_X1R5G5B5: case D3DFMT_A1R5G5B5: *(uint16_t*)p = (uint16_t)(((c >> 31) << 15) | ((c >> 9) & 0x7C00) | ((c >> 6) & 0x3E0) | ((c >> 3) & 31)); break;
        case D3DFMT_A4R4G4B4: *(uint16_t*)p = (uint16_t)(((c >> 16) & 0xF000) | ((c >> 12) & 0xF00) | ((c >> 8) & 0xF0) | ((c >> 4) & 15)); break;
        default: *(uint32_t*)p = c;
    }
}
static uint32_t rgb565(unsigned v) { unsigned r = (v >> 11) & 31, g = (v >> 5) & 63, b = v & 31; return ((r << 3 | r >> 2) << 16) | ((g << 2 | g >> 4) << 8) | (b << 3 | b >> 2); }
static void dxt_block(int f, const uint8_t* b, uint32_t out[16]) {
    const uint8_t* cb = f == D3DFMT_DXT1 ? b : b + 8; unsigned c0 = cb[0] | cb[1] << 8, c1 = cb[2] | cb[3] << 8; uint32_t col[4];
    col[0] = rgb565(c0); col[1] = rgb565(c1); int tr = f == D3DFMT_DXT1 && c0 <= c1;
    for (int k = 0; k < 3; k++) { int s = 16 - 8 * k; (void)s; }
    #define CH(c, s) (((c) >> (s)) & 255)
    if (!tr) { col[2] = (((2 * CH(col[0], 16) + CH(col[1], 16)) / 3) << 16) | (((2 * CH(col[0], 8) + CH(col[1], 8)) / 3) << 8) | ((2 * CH(col[0], 0) + CH(col[1], 0)) / 3);
               col[3] = (((CH(col[0], 16) + 2 * CH(col[1], 16)) / 3) << 16) | (((CH(col[0], 8) + 2 * CH(col[1], 8)) / 3) << 8) | ((CH(col[0], 0) + 2 * CH(col[1], 0)) / 3); }
    else { col[2] = (((CH(col[0], 16) + CH(col[1], 16)) / 2) << 16) | (((CH(col[0], 8) + CH(col[1], 8)) / 2) << 8) | ((CH(col[0], 0) + CH(col[1], 0)) / 2); col[3] = 0; }
    uint32_t bits = cb[4] | cb[5] << 8 | cb[6] << 16 | (uint32_t)cb[7] << 24; uint8_t al[16];
    for (int i = 0; i < 16; i++) al[i] = 255;
    if (f == D3DFMT_DXT2 || f == D3DFMT_DXT3) for (int i = 0; i < 16; i++) { int v = (b[i / 2] >> ((i & 1) * 4)) & 15; al[i] = (uint8_t)(v * 17); }
    else if (f == D3DFMT_DXT4 || f == D3DFMT_DXT5) { int a0 = b[0], a1 = b[1]; int t[8]; t[0] = a0; t[1] = a1;
        if (a0 > a1) for (int k = 1; k < 7; k++) t[1 + k] = ((7 - k) * a0 + k * a1) / 7; else { for (int k = 1; k < 5; k++) t[1 + k] = ((5 - k) * a0 + k * a1) / 5; t[6] = 0; t[7] = 255; }
        uint64_t ab = 0; for (int k = 0; k < 6; k++) ab |= (uint64_t)b[2 + k] << (8 * k); for (int i = 0; i < 16; i++) al[i] = (uint8_t)t[(ab >> (3 * i)) & 7]; }
    for (int i = 0; i < 16; i++) { unsigned ix = (bits >> (2 * i)) & 3; uint32_t c = col[ix]; unsigned a = al[i]; if (f == D3DFMT_DXT1) a = (tr && ix == 3) ? 0 : 255; out[i] = (a << 24) | (c & 0xFFFFFF); }
}
/* nach dem Schreiben: 32-Bit-Kopie aktualisieren */
static void surf_dec(struct surf* s) {
    if (s->fmt == D3DFMT_A8R8G8B8 || s->fmt == D3DFMT_X8R8G8B8) { s->dec_ok = 1; return; }
    if (!s->dec) s->dec = malloc((size_t)s->w * s->h * 4); if (!s->dec) return;
    if (ist_dxt(s->fmt)) { int bw = (s->w + 3) / 4, bh = (s->h + 3) / 4; for (int by = 0; by < bh; by++) for (int bx = 0; bx < bw; bx++) { uint32_t px[16]; dxt_block(s->fmt, s->data + (size_t)(by * bw + bx) * dxt_blk(s->fmt), px);
            for (int j = 0; j < 4; j++) for (int i = 0; i < 4; i++) { int x = bx * 4 + i, y = by * 4 + j; if (x < s->w && y < s->h) s->dec[y * s->w + x] = px[j * 4 + i]; } } }
    else for (int y = 0; y < s->h; y++) for (int x = 0; x < s->w; x++) s->dec[y * s->w + x] = pix32(s->fmt, s->data + (size_t)y * s->pitch + x * s->bpp);
    s->dec_ok = 1;
}
static void surf_init(struct surf* s, DEV d, int w, int h, int fmt, int level, int pool) {
    zero(s, sizeof *s); s->vt = &survt; s->ref = 1; s->d = d; s->w = w; s->h = h; s->fmt = fmt; s->bpp = fmt_bpp(fmt); s->pitch = surf_pitch(fmt, w); s->level = level; s->pool = pool;
    size_t n = (size_t)surf_size(fmt, w, h); s->data = calloc(1, n ? n : 1); if (fmt == D3DFMT_D16 || fmt == D3DFMT_D24S8 || fmt == D3DFMT_D24X8 || fmt == D3DFMT_D32 || fmt == D3DFMT_D15S1 || fmt == D3DFMT_D24X4S4 || fmt == D3DFMT_D16_LOCKABLE) s->depth = 1;
}
#define E_NI ((HRESULT)0x8876086CL)   /* D3DERR_NOTAVAILABLE */
static HRESULT WINAPI stub_ni(void) { return D3DERR_NOTAVAILABLE; }
static HRESULT WINAPI qi_ok(void* t, REFIID r, void** o) { (void)r; *o = t; ((IUnknown*)t)->lpVtbl->AddRef((IUnknown*)t); return S_OK; }

/* ───── Oberflaechen ───── */
static ULONG WINAPI su_addref(struct surf* s) { if (s->owner) return (ULONG)InterlockedIncrement(&s->owner->ref); return (ULONG)InterlockedIncrement(&s->ref); }
static ULONG WINAPI su_release(struct surf* s) { if (s->owner) return (ULONG)InterlockedDecrement(&s->owner->ref); LONG r = InterlockedDecrement(&s->ref); if (r == 0 && !s->ist_tex) { free(s->data); free(s->dec); if (s != (struct surf*)0 && s->d && s != s->d->bb && s != s->d->zsurf) free(s); } return (ULONG)r; }
static HRESULT WINAPI su_getdev(struct surf* s, IDirect3DDevice9** o) { *o = (IDirect3DDevice9*)s->d; return S_OK; }
static HRESULT WINAPI su_desc(struct surf* s, D3DSURFACE_DESC* d) { zero(d, sizeof *d); d->Format = s->fmt; d->Type = D3DRTYPE_SURFACE; d->Usage = s->depth ? D3DUSAGE_DEPTHSTENCIL : (s == s->d->bb ? D3DUSAGE_RENDERTARGET : 0); d->Pool = s->pool; d->Width = s->w; d->Height = s->h; return S_OK; }
static HRESULT WINAPI su_lock(struct surf* s, D3DLOCKED_RECT* r, const RECT* rc, DWORD fl) {
    (void)fl; int x = 0, y = 0; if (rc) { x = rc->left; y = rc->top; } r->Pitch = s->pitch; if (ist_dxt(s->fmt)) r->pBits = s->data + (size_t)(y / 4) * s->pitch + (x / 4) * dxt_blk(s->fmt); else r->pBits = s->data + (size_t)y * s->pitch + (size_t)x * s->bpp; s->locked = 1; return S_OK;
}
static HRESULT WINAPI su_unlock(struct surf* s) { s->locked = 0; s->dec_ok = 0; return S_OK; }
static HRESULT WINAPI su_getdc(struct surf* s, HDC* dc) { (void)s; *dc = 0; return D3DERR_INVALIDCALL; }
static HRESULT WINAPI su_relDC(struct surf* s, HDC dc) { (void)s; (void)dc; return D3DERR_INVALIDCALL; }
static HRESULT WINAPI su_container(struct surf* s, REFIID r, void** o) { (void)r; if (s->owner) { *o = s->owner; return S_OK; } *o = 0; return E_NOINTERFACE; }
static DWORD WINAPI su_zero(void) { return 0; }
static HRESULT WINAPI su_ok(void) { return S_OK; }

/* ───── Texturen ───── */
static ULONG WINAPI tx_addref(struct tex* t) { return (ULONG)InterlockedIncrement(&t->ref); }
static ULONG WINAPI tx_release(struct tex* t) { LONG r = InterlockedDecrement(&t->ref); if (r == 0) { for (int i = 0; i < t->n; i++) { free(t->lv[i].data); free(t->lv[i].dec); } if (t->d) for (int i = 0; i < 16; i++) if (t->d->tex[i] == t) t->d->tex[i] = 0; free(t); } return (ULONG)r; }
static HRESULT WINAPI tx_getdev(struct tex* t, IDirect3DDevice9** o) { *o = (IDirect3DDevice9*)t->d; return S_OK; }
static DWORD WINAPI tx_getlevelcount(struct tex* t) { return (DWORD)t->n; }
static HRESULT WINAPI tx_getdesc(struct tex* t, UINT l, D3DSURFACE_DESC* d) { if ((int)l >= t->n) return D3DERR_INVALIDCALL; su_desc(&t->lv[l], d); d->Type = D3DRTYPE_TEXTURE; d->Usage = t->usage; return S_OK; }
static HRESULT WINAPI tx_getsurf(struct tex* t, UINT l, IDirect3DSurface9** o) { if ((int)l >= t->n) return D3DERR_INVALIDCALL; InterlockedIncrement(&t->ref); *o = (IDirect3DSurface9*)&t->lv[l]; return S_OK; }
static HRESULT WINAPI tx_lock(struct tex* t, UINT l, D3DLOCKED_RECT* r, const RECT* rc, DWORD fl) { if ((int)l >= t->n) return D3DERR_INVALIDCALL; return su_lock(&t->lv[l], r, rc, fl); }
static HRESULT WINAPI tx_unlock(struct tex* t, UINT l) { if ((int)l >= t->n) return D3DERR_INVALIDCALL; return su_unlock(&t->lv[l]); }
static HRESULT WINAPI tx_dirty(struct tex* t, const RECT* r) { (void)r; for (int i = 0; i < t->n; i++) t->lv[i].dec_ok = 0; return S_OK; }
static D3DRESOURCETYPE WINAPI tx_type(struct tex* t) { (void)t; return D3DRTYPE_TEXTURE; }
static DWORD WINAPI tx_setlod(struct tex* t, DWORD l) { DWORD a = t->lod; t->lod = l; return a; }
static DWORD WINAPI tx_getlod(struct tex* t) { return t->lod; }
static HRESULT WINAPI tx_setpriv(void) { return S_OK; }

/* ───── Puffer ───── */
static ULONG WINAPI vb_addref(struct vbuf* b) { return (ULONG)InterlockedIncrement(&b->ref); }
static ULONG WINAPI vb_release(struct vbuf* b) { LONG r = InterlockedDecrement(&b->ref); if (r == 0) { if (b->d) for (int i = 0; i < 16; i++) if (b->d->st[i].vb == b) b->d->st[i].vb = 0; free(b->data); free(b); } return (ULONG)r; }
static HRESULT WINAPI vb_getdev(struct vbuf* b, IDirect3DDevice9** o) { *o = (IDirect3DDevice9*)b->d; return S_OK; }
static HRESULT WINAPI vb_lock(struct vbuf* b, UINT off, UINT sz, void** p, DWORD fl) { (void)sz; (void)fl; *p = b->data + off; return S_OK; }
static HRESULT WINAPI vb_unlock(struct vbuf* b) { (void)b; return S_OK; }
static HRESULT WINAPI vb_desc(struct vbuf* b, D3DVERTEXBUFFER_DESC* d) { zero(d, sizeof *d); d->Format = D3DFMT_VERTEXDATA; d->Type = D3DRTYPE_VERTEXBUFFER; d->Usage = b->usage; d->Pool = b->pool; d->Size = b->len; d->FVF = b->fvf; return S_OK; }
static D3DRESOURCETYPE WINAPI vb_type(struct vbuf* b) { (void)b; return D3DRTYPE_VERTEXBUFFER; }
static ULONG WINAPI ib_addref(struct ibuf* b) { return (ULONG)InterlockedIncrement(&b->ref); }
static ULONG WINAPI ib_release(struct ibuf* b) { LONG r = InterlockedDecrement(&b->ref); if (r == 0) { if (b->d && b->d->ib == b) b->d->ib = 0; free(b->data); free(b); } return (ULONG)r; }
static HRESULT WINAPI ib_lock(struct ibuf* b, UINT off, UINT sz, void** p, DWORD fl) { (void)sz; (void)fl; *p = b->data + off; return S_OK; }
static HRESULT WINAPI ib_desc(struct ibuf* b, D3DINDEXBUFFER_DESC* d) { zero(d, sizeof *d); d->Format = b->fmt; d->Type = D3DRTYPE_INDEXBUFFER; d->Usage = b->usage; d->Pool = b->pool; d->Size = b->len; return S_OK; }
static D3DRESOURCETYPE WINAPI ib_type(struct ibuf* b) { (void)b; return D3DRTYPE_INDEXBUFFER; }
static ULONG WINAPI dc_addref(struct decl* b) { return (ULONG)InterlockedIncrement(&b->ref); }
static ULONG WINAPI dc_release(struct decl* b) { LONG r = InterlockedDecrement(&b->ref); if (r == 0) { if (b->d && b->d->decl == b) b->d->decl = 0; free(b); } return (ULONG)r; }
static HRESULT WINAPI dc_getdev(struct decl* b, IDirect3DDevice9** o) { *o = (IDirect3DDevice9*)b->d; return S_OK; }
static HRESULT WINAPI dc_getdecl(struct decl* b, D3DVERTEXELEMENT9* e, UINT* n) { if (!e) { *n = (UINT)b->n + 1; return S_OK; } memcpy(e, b->el, (size_t)(b->n + 1) * sizeof *e); *n = (UINT)b->n + 1; return S_OK; }

/* ───── Deklarationen / FVF ───── */
static void fvf_decl(DWORD fvf, struct decl* o) {
    int n = 0, off = 0; D3DVERTEXELEMENT9* e = o->el; DWORD pos = fvf & D3DFVF_POSITION_MASK;
    #define EL(ty, us, ix, sz) do { e[n].Stream = 0; e[n].Offset = (WORD)off; e[n].Type = ty; e[n].Method = 0; e[n].Usage = us; e[n].UsageIndex = ix; n++; off += sz; } while (0)
    if (pos == D3DFVF_XYZRHW) EL(D3DDECLTYPE_FLOAT4, D3DDECLUSAGE_POSITIONT, 0, 16);
    else if (pos >= D3DFVF_XYZB1 && pos <= D3DFVF_XYZB5) { int nb = (int)((pos - D3DFVF_XYZ) / 2) - 1; EL(D3DDECLTYPE_FLOAT3, D3DDECLUSAGE_POSITION, 0, 12); if (nb > 0) EL(D3DDECLTYPE_FLOAT1 + nb - 1, D3DDECLUSAGE_BLENDWEIGHT, 0, nb * 4); }
    else if (pos == D3DFVF_XYZ) EL(D3DDECLTYPE_FLOAT3, D3DDECLUSAGE_POSITION, 0, 12);
    if (fvf & D3DFVF_NORMAL) EL(D3DDECLTYPE_FLOAT3, D3DDECLUSAGE_NORMAL, 0, 12);
    if (fvf & D3DFVF_PSIZE) EL(D3DDECLTYPE_FLOAT1, D3DDECLUSAGE_PSIZE, 0, 4);
    if (fvf & D3DFVF_DIFFUSE) EL(D3DDECLTYPE_D3DCOLOR, D3DDECLUSAGE_COLOR, 0, 4);
    if (fvf & D3DFVF_SPECULAR) EL(D3DDECLTYPE_D3DCOLOR, D3DDECLUSAGE_COLOR, 1, 4);
    int nt = (int)((fvf & D3DFVF_TEXCOUNT_MASK) >> D3DFVF_TEXCOUNT_SHIFT);
    for (int i = 0; i < nt && n < 22; i++) { int c = (int)((fvf >> (16 + i * 2)) & 3); int ty = c == 0 ? D3DDECLTYPE_FLOAT2 : c == 1 ? D3DDECLTYPE_FLOAT3 : c == 2 ? D3DDECLTYPE_FLOAT4 : D3DDECLTYPE_FLOAT1; int sz = (c == 0 ? 2 : c == 1 ? 3 : c == 2 ? 4 : 1) * 4; EL(ty, D3DDECLUSAGE_TEXCOORD, i, sz); }
    e[n].Stream = 0xFF; e[n].Offset = 0; e[n].Type = D3DDECLTYPE_UNUSED; e[n].Method = 0; e[n].Usage = 0; e[n].UsageIndex = 0; o->n = n;
}
/* Eckpunkt holen: attr[ ] = pos(4) nrm(3) col0(4) col1(4) tex0..7(4 je) = 4+3+8+32 = 47 Gleitkommazahlen */
#define A_POS 0
#define A_NRM 4
#define A_COL 7
#define A_TEX 15
#define A_BW 47
#define A_BI 51
#define A_TAN 55
#define A_BIN 59
#define A_PSZ 63
#define NATTR 67
static int hat_posT;
static void fetch_vertex(DEV d, const struct decl* dc, int vi, float* a) {
    for (int i = 0; i < NATTR; i++) a[i] = 0; a[A_POS + 3] = 1; for (int i = 0; i < 4; i++) { a[A_COL + i] = 1; a[A_COL + 4 + i] = 0; }
    hat_posT = 0;
    for (int k = 0; k < dc->n; k++) {
        const D3DVERTEXELEMENT9* e = &dc->el[k]; struct stream* st = &d->st[e->Stream & 15]; if (!st->vb) continue; const uint8_t* p = st->vb->data + st->off + (size_t)vi * st->stride + e->Offset;
        float v[4] = { 0, 0, 0, 1 };
        switch (e->Type) {
            case D3DDECLTYPE_FLOAT1: v[0] = ((const float*)p)[0]; break;
            case D3DDECLTYPE_FLOAT2: v[0] = ((const float*)p)[0]; v[1] = ((const float*)p)[1]; break;
            case D3DDECLTYPE_FLOAT3: v[0] = ((const float*)p)[0]; v[1] = ((const float*)p)[1]; v[2] = ((const float*)p)[2]; break;
            case D3DDECLTYPE_FLOAT4: for (int i = 0; i < 4; i++) v[i] = ((const float*)p)[i]; break;
            case D3DDECLTYPE_D3DCOLOR: { uint32_t c = *(const uint32_t*)p; v[0] = ((c >> 16) & 255) / 255.f; v[1] = ((c >> 8) & 255) / 255.f; v[2] = (c & 255) / 255.f; v[3] = (c >> 24) / 255.f; break; }
            case D3DDECLTYPE_UBYTE4: for (int i = 0; i < 4; i++) v[i] = p[i]; break;
            case D3DDECLTYPE_UBYTE4N: for (int i = 0; i < 4; i++) v[i] = p[i] / 255.f; break;
            case D3DDECLTYPE_SHORT2: for (int i = 0; i < 2; i++) v[i] = ((const int16_t*)p)[i]; break;
            case D3DDECLTYPE_SHORT4: for (int i = 0; i < 4; i++) v[i] = ((const int16_t*)p)[i]; break;
            case D3DDECLTYPE_SHORT2N: for (int i = 0; i < 2; i++) v[i] = ((const int16_t*)p)[i] / 32767.f; break;
            case D3DDECLTYPE_SHORT4N: for (int i = 0; i < 4; i++) v[i] = ((const int16_t*)p)[i] / 32767.f; break;
            case D3DDECLTYPE_USHORT2N: for (int i = 0; i < 2; i++) v[i] = ((const uint16_t*)p)[i] / 65535.f; break;
            case D3DDECLTYPE_USHORT4N: for (int i = 0; i < 4; i++) v[i] = ((const uint16_t*)p)[i] / 65535.f; break;
            default: break;
        }
        int n = e->Type == D3DDECLTYPE_FLOAT1 ? 1 : (e->Type == D3DDECLTYPE_FLOAT2 || e->Type == D3DDECLTYPE_SHORT2 || e->Type == D3DDECLTYPE_SHORT2N || e->Type == D3DDECLTYPE_USHORT2N) ? 2 : e->Type == D3DDECLTYPE_FLOAT3 ? 3 : 4;
        switch (e->Usage) {
            case D3DDECLUSAGE_POSITIONT: hat_posT = 1; /* faellt durch */
            case D3DDECLUSAGE_POSITION: if (e->UsageIndex == 0) { a[A_POS] = v[0]; a[A_POS + 1] = v[1]; a[A_POS + 2] = v[2]; a[A_POS + 3] = n >= 4 ? v[3] : 1; } break;
            case D3DDECLUSAGE_NORMAL: if (e->UsageIndex == 0) { a[A_NRM] = v[0]; a[A_NRM + 1] = v[1]; a[A_NRM + 2] = v[2]; } break;
            case D3DDECLUSAGE_COLOR: if (e->UsageIndex < 2) for (int i = 0; i < 4; i++) a[A_COL + e->UsageIndex * 4 + i] = v[i]; break;
            case D3DDECLUSAGE_BLENDWEIGHT: for (int i = 0; i < 4; i++) a[A_BW + i] = v[i]; break;
            case D3DDECLUSAGE_BLENDINDICES: for (int i = 0; i < 4; i++) a[A_BI + i] = v[i]; break;
            case D3DDECLUSAGE_TANGENT: for (int i = 0; i < 4; i++) a[A_TAN + i] = v[i]; break;
            case D3DDECLUSAGE_BINORMAL: for (int i = 0; i < 4; i++) a[A_BIN + i] = v[i]; break;
            case D3DDECLUSAGE_PSIZE: a[A_PSZ] = v[0]; break;
            case D3DDECLUSAGE_TEXCOORD: if (e->UsageIndex < 8) { for (int i = 0; i < 4; i++) a[A_TEX + e->UsageIndex * 4 + i] = i < n ? v[i] : (i == 3 ? 1 : 0); } break;
            default: break;
        }
    }
}
static int hat_attr(const struct decl* dc, int usage, int idx) { for (int k = 0; k < dc->n; k++) if (dc->el[k].Usage == usage && dc->el[k].UsageIndex == idx) return 1; return 0; }

/* ───── Matrizen ───── */
static void mmul(const float* a, const float* b, float* o) { float t[16]; for (int i = 0; i < 4; i++) for (int j = 0; j < 4; j++) t[i * 4 + j] = a[i * 4] * b[j] + a[i * 4 + 1] * b[4 + j] + a[i * 4 + 2] * b[8 + j] + a[i * 4 + 3] * b[12 + j]; memcpy(o, t, 64); }
static void vmul(const float* v, const float* m, float* o) { float t[4]; for (int j = 0; j < 4; j++) t[j] = v[0] * m[j] + v[1] * m[4 + j] + v[2] * m[8 + j] + v[3] * m[12 + j]; memcpy(o, t, 16); }
static void midentity(float* m) { zero(m, 64); m[0] = m[5] = m[10] = m[15] = 1; }
static void wvp_berechnen(DEV d) { float t[16]; mmul(d->w, d->v, t); mmul(t, d->p, d->wvp); d->wvp_ok = 1; }

/* ───── Rasterisierung ───── */
struct sv { float c[4]; float a[NATTR]; };   /* c = Clip-Position; a = Attribute nach Verarbeitung (Farbe/Textur) */
struct pv { float x, y, z, iw; float a[NATTR]; };
static uint32_t pack_col(const float* c) { int r = (int)(c[0] * 255.f + .5f), g = (int)(c[1] * 255.f + .5f), b = (int)(c[2] * 255.f + .5f), a = (int)(c[3] * 255.f + .5f); if (r < 0) r = 0; if (r > 255) r = 255; if (g < 0) g = 0; if (g > 255) g = 255; if (b < 0) b = 0; if (b > 255) b = 255; if (a < 0) a = 0; if (a > 255) a = 255; return (uint32_t)a << 24 | (uint32_t)r << 16 | (uint32_t)g << 8 | (uint32_t)b; }
static void unpack_col(uint32_t c, float* o) { o[0] = ((c >> 16) & 255) / 255.f; o[1] = ((c >> 8) & 255) / 255.f; o[2] = (c & 255) / 255.f; o[3] = (c >> 24) / 255.f; }
static float clamp01(float x) { return x < 0 ? 0 : x > 1 ? 1 : x; }
static float addr(float t, int mode, int n) {   /* Texel-Koordinate 0..n-1 */
    (void)n; switch (mode) { case D3DTADDRESS_WRAP: t = t - ffloor(t); break; case D3DTADDRESS_MIRROR: { float f = t - 2 * ffloor(t / 2); t = f > 1 ? 2 - f : f; break; }
        case D3DTADDRESS_MIRRORONCE: t = fabsf_(t); if (t > 1) t = 1; break; default: t = clamp01(t); }
    return t;
}
void d3d9_sample(DEV d, int s, float u, float v, float* o);
static void sample(DEV d, int s, float u, float v, float* o) { d3d9_sample(d, s, u, v, o); }
void d3d9_sample(DEV d, int s, float u, float v, float* o) {
    struct tex* t = d->tex[s]; if (!t) { o[0] = o[1] = o[2] = o[3] = 1; return; }
    struct surf* sf = &t->lv[0]; if (!sf->dec_ok) surf_dec(sf); const uint32_t* px = sf->dec ? sf->dec : (const uint32_t*)sf->data; int w = sf->w, h = sf->h;
    int au = (int)d->smp[s][D3DSAMP_ADDRESSU], av = (int)d->smp[s][D3DSAMP_ADDRESSV];
    u = addr(u, au, w) * w; v = addr(v, av, h) * h;
    int lin = d->smp[s][D3DSAMP_MAGFILTER] >= D3DTEXF_LINEAR || d->smp[s][D3DSAMP_MINFILTER] >= D3DTEXF_LINEAR;
    #define TEX(x, y) (px[(((y) < 0 ? 0 : (y) >= h ? h - 1 : (y)) * w) + ((x) < 0 ? 0 : (x) >= w ? w - 1 : (x))])
    int wrapu = au == D3DTADDRESS_WRAP, wrapv = av == D3DTADDRESS_WRAP;
    if (!lin) { int x = (int)u, y = (int)v; if (x >= w) x = w - 1; if (y >= h) y = h - 1; unpack_col(TEX(x, y), o); return; }
    u -= .5f; v -= .5f; int x0 = (int)ffloor(u), y0 = (int)ffloor(v); float fx = u - x0, fy = v - y0; int x1 = x0 + 1, y1 = y0 + 1;
    if (wrapu) { x0 = ((x0 % w) + w) % w; x1 = ((x1 % w) + w) % w; } if (wrapv) { y0 = ((y0 % h) + h) % h; y1 = ((y1 % h) + h) % h; }
    float c00[4], c10[4], c01[4], c11[4]; unpack_col(TEX(x0, y0), c00); unpack_col(TEX(x1, y0), c10); unpack_col(TEX(x0, y1), c01); unpack_col(TEX(x1, y1), c11);
    for (int i = 0; i < 4; i++) o[i] = (c00[i] * (1 - fx) + c10[i] * fx) * (1 - fy) + (c01[i] * (1 - fx) + c11[i] * fx) * fy;
}
/* Stufenargumente */
static void get_arg(DEV d, int stage, DWORD arg, const float* cur, const float* diff, const float* spec, const float* tex, float* o) {
    switch (arg & D3DTA_SELECTMASK) { case D3DTA_DIFFUSE: memcpy(o, diff, 16); break; case D3DTA_CURRENT: memcpy(o, cur, 16); break; case D3DTA_TEXTURE: memcpy(o, tex, 16); break;
        case D3DTA_TFACTOR: unpack_col(d->rs[D3DRS_TEXTUREFACTOR], o); break; case D3DTA_SPECULAR: memcpy(o, spec, 16); break; case D3DTA_TEMP: memcpy(o, cur, 16); break; default: o[0] = o[1] = o[2] = o[3] = 1; }
    (void)stage;
    if (arg & D3DTA_COMPLEMENT) for (int i = 0; i < 4; i++) o[i] = 1 - o[i];
    if (arg & D3DTA_ALPHAREPLICATE) o[0] = o[1] = o[2] = o[3];
}
static void do_op(DWORD op, const float* a1, const float* a2, const float* a0, float* cur, const float* diff, const float* tex, int comp, int alpha_only, int stage_alpha_src, float* o) {
    (void)a0; (void)alpha_only; float r[3]; int n = comp ? 1 : 3; float ba = 0;
    switch (op) { case D3DTOP_BLENDDIFFUSEALPHA: ba = diff[3]; break; case D3DTOP_BLENDTEXTUREALPHA: case D3DTOP_BLENDTEXTUREALPHAPM: ba = tex[3]; break; case D3DTOP_BLENDCURRENTALPHA: ba = cur[3]; break; case D3DTOP_BLENDFACTORALPHA: ba = stage_alpha_src ? 1 : 1; break; }
    for (int i = 0; i < n; i++) { float x = comp ? a1[3] : a1[i], y = comp ? a2[3] : a2[i], z;
        switch (op) { case D3DTOP_SELECTARG1: z = x; break; case D3DTOP_SELECTARG2: z = y; break; case D3DTOP_MODULATE: z = x * y; break; case D3DTOP_MODULATE2X: z = x * y * 2; break; case D3DTOP_MODULATE4X: z = x * y * 4; break;
            case D3DTOP_ADD: z = x + y; break; case D3DTOP_ADDSIGNED: z = x + y - .5f; break; case D3DTOP_ADDSIGNED2X: z = (x + y - .5f) * 2; break; case D3DTOP_SUBTRACT: z = x - y; break; case D3DTOP_ADDSMOOTH: z = x + y - x * y; break;
            case D3DTOP_BLENDDIFFUSEALPHA: case D3DTOP_BLENDTEXTUREALPHA: case D3DTOP_BLENDFACTORALPHA: case D3DTOP_BLENDCURRENTALPHA: z = x * ba + y * (1 - ba); break;
            case D3DTOP_BLENDTEXTUREALPHAPM: z = x + y * (1 - ba); break; case D3DTOP_MODULATEALPHA_ADDCOLOR: z = x * y + (comp ? 0 : a1[3] * y) * 0 + (comp ? 0 : a1[3] * y); break;
            default: z = x * y; }
        r[i] = z; }
    if (comp) o[3] = r[0]; else { o[0] = r[0]; o[1] = r[1]; o[2] = r[2]; }
}
static void blend_factor(DWORD f, const float* s, const float* dd, float* o) {
    float a = s[3]; switch (f) { case D3DBLEND_ZERO: o[0] = o[1] = o[2] = o[3] = 0; break; case D3DBLEND_ONE: o[0] = o[1] = o[2] = o[3] = 1; break; case D3DBLEND_SRCCOLOR: memcpy(o, s, 16); break; case D3DBLEND_INVSRCCOLOR: for (int i = 0; i < 4; i++) o[i] = 1 - s[i]; break;
        case D3DBLEND_SRCALPHA: o[0] = o[1] = o[2] = o[3] = a; break; case D3DBLEND_INVSRCALPHA: o[0] = o[1] = o[2] = o[3] = 1 - a; break; case D3DBLEND_DESTALPHA: o[0] = o[1] = o[2] = o[3] = dd[3]; break;
        case D3DBLEND_INVDESTALPHA: o[0] = o[1] = o[2] = o[3] = 1 - dd[3]; break; case D3DBLEND_DESTCOLOR: memcpy(o, dd, 16); break; case D3DBLEND_INVDESTCOLOR: for (int i = 0; i < 4; i++) o[i] = 1 - dd[i]; break;
        case D3DBLEND_SRCALPHASAT: { float m = a < 1 - dd[3] ? a : 1 - dd[3]; o[0] = o[1] = o[2] = m; o[3] = 1; break; } default: o[0] = o[1] = o[2] = o[3] = 1; }
}
static int cmpf(DWORD fn, float a, float b) { switch (fn) { case D3DCMP_NEVER: return 0; case D3DCMP_LESS: return a < b; case D3DCMP_EQUAL: return a == b; case D3DCMP_LESSEQUAL: return a <= b; case D3DCMP_GREATER: return a > b; case D3DCMP_NOTEQUAL: return a != b; case D3DCMP_GREATEREQUAL: return a >= b; default: return 1; } }
static void pixel(DEV d, int x, int y, float z, const float* at, struct surf* rt) {
    float diff[4], spec[4], cur[4], tex[4], col[4];
    memcpy(diff, at + A_COL, 16); memcpy(spec, at + A_COL + 4, 16);
    int kill = 0;
    if (d->ps && g_ps_ausfuehren) { if (!g_ps_ausfuehren(d, at, col, &kill)) { memcpy(col, diff, 16); } if (kill) return; }
    else {
        memcpy(cur, diff, 16);
        for (int s = 0; s < 8; s++) {
            DWORD cop = d->tss[s][D3DTSS_COLOROP]; if (cop == D3DTOP_DISABLE) break;
            int ti = (int)(d->tss[s][D3DTSS_TEXCOORDINDEX] & 0xFFFF); float u = at[A_TEX + (ti & 7) * 4], v = at[A_TEX + (ti & 7) * 4 + 1];
            DWORD ttf = d->tss[s][D3DTSS_TEXTURETRANSFORMFLAGS];
            if ((ttf & 7) != D3DTTFF_DISABLE) { float in4[4] = { u, v, at[A_TEX + (ti & 7) * 4 + 2], 1 }, o4[4]; vmul(in4, d->tt[s], o4); u = o4[0]; v = o4[1]; if ((ttf & D3DTTFF_PROJECTED) && o4[(ttf & 7) - 1] != 0) { float q = o4[(ttf & 7) - 1]; u = o4[0] / q; v = o4[1] / q; } }
            int need_tex = ((d->tss[s][D3DTSS_COLORARG1] & 15) == D3DTA_TEXTURE) || ((d->tss[s][D3DTSS_COLORARG2] & 15) == D3DTA_TEXTURE) || ((d->tss[s][D3DTSS_ALPHAARG1] & 15) == D3DTA_TEXTURE) || ((d->tss[s][D3DTSS_ALPHAARG2] & 15) == D3DTA_TEXTURE) || cop == D3DTOP_BLENDTEXTUREALPHA;
            if (need_tex && !d->tex[s]) continue;
            if (d->tex[s]) sample(d, s, u, v, tex); else { tex[0] = tex[1] = tex[2] = tex[3] = 1; }
            float a1[4], a2[4], a0[4], res[4]; memcpy(res, cur, 16);
            get_arg(d, s, d->tss[s][D3DTSS_COLORARG1], cur, diff, spec, tex, a1); get_arg(d, s, d->tss[s][D3DTSS_COLORARG2], cur, diff, spec, tex, a2); get_arg(d, s, d->tss[s][D3DTSS_COLORARG0], cur, diff, spec, tex, a0);
            if (cop == D3DTOP_DOTPRODUCT3) { float x = (a1[0] - .5f) * 2, y = (a1[1] - .5f) * 2, zz = (a1[2] - .5f) * 2, x2 = (a2[0] - .5f) * 2, y2 = (a2[1] - .5f) * 2, z2 = (a2[2] - .5f) * 2; float dp = clamp01(x * x2 + y * y2 + zz * z2); res[0] = res[1] = res[2] = res[3] = dp; }
            else if (cop == D3DTOP_MULTIPLYADD) { for (int i = 0; i < 3; i++) res[i] = a0[i] + a1[i] * a2[i]; }
            else if (cop == D3DTOP_LERP) { for (int i = 0; i < 3; i++) res[i] = a1[i] * a0[i] + a2[i] * (1 - a0[i]); }
            else do_op(cop, a1, a2, a0, cur, diff, tex, 0, 0, 0, res);
            DWORD aop = d->tss[s][D3DTSS_ALPHAOP];
            if (aop != D3DTOP_DISABLE && cop != D3DTOP_DOTPRODUCT3) { float b1[4], b2[4]; get_arg(d, s, d->tss[s][D3DTSS_ALPHAARG1], cur, diff, spec, tex, b1); get_arg(d, s, d->tss[s][D3DTSS_ALPHAARG2], cur, diff, spec, tex, b2); if (aop == D3DTOP_BLENDFACTORALPHA) { float tf[4]; unpack_col(d->rs[D3DRS_TEXTUREFACTOR], tf); res[3] = b1[3] * tf[3] + b2[3] * (1 - tf[3]); } else do_op(aop, b1, b2, a0, cur, diff, tex, 1, 1, 0, res); }
            else if (cop != D3DTOP_DOTPRODUCT3) res[3] = cur[3];
            if (cop == D3DTOP_BLENDFACTORALPHA) { float tf[4]; unpack_col(d->rs[D3DRS_TEXTUREFACTOR], tf); for (int i = 0; i < 3; i++) res[i] = a1[i] * tf[3] + a2[i] * (1 - tf[3]); }
            memcpy(cur, res, 16);
        }
        memcpy(col, cur, 16);
        if (d->rs[D3DRS_SPECULARENABLE]) for (int i = 0; i < 3; i++) col[i] += spec[i];
    }
    if (d->rs[D3DRS_ALPHATESTENABLE]) { int a = (int)(col[3] * 255.f + .5f); if (!cmpf(d->rs[D3DRS_ALPHAFUNC], (float)a, (float)(d->rs[D3DRS_ALPHAREF] & 255))) return; }
    if (d->rs[D3DRS_FOGENABLE]) { /* Tabellenfreier Nebel: Vertex-/Pixelnebel mit FOGCOLOR */ float f = 1; DWORD tm = d->rs[D3DRS_FOGTABLEMODE]; float fs = *(float*)&d->rs[D3DRS_FOGSTART], fe = *(float*)&d->rs[D3DRS_FOGEND], fd = *(float*)&d->rs[D3DRS_FOGDENSITY]; float depth = z;
        if (tm == D3DFOG_LINEAR) f = fe != fs ? (fe - depth) / (fe - fs) : 1; else if (tm == D3DFOG_EXP) f = 1 / (1 + fd * depth); else if (tm == D3DFOG_EXP2) f = 1 / (1 + fd * fd * depth * depth * 1.5f); f = clamp01(f);
        float fc[4]; unpack_col(d->rs[D3DRS_FOGCOLOR], fc); for (int i = 0; i < 3; i++) col[i] = col[i] * f + fc[i] * (1 - f); }
    uint8_t* dp = rt->data + (size_t)y * rt->pitch + (size_t)x * rt->bpp;
    if (d->rs[D3DRS_ALPHABLENDENABLE]) {
        float dst[4]; unpack_col(pix32(rt->fmt, dp), dst); if (rt->fmt == D3DFMT_X8R8G8B8) dst[3] = 1; float sf[4], df[4]; blend_factor(d->rs[D3DRS_SRCBLEND], col, dst, sf); blend_factor(d->rs[D3DRS_DESTBLEND], col, dst, df);
        DWORD op = d->rs[D3DRS_BLENDOP]; for (int i = 0; i < 4; i++) { float s2 = col[i] * sf[i], d2 = dst[i] * df[i]; col[i] = op == D3DBLENDOP_SUBTRACT ? s2 - d2 : op == D3DBLENDOP_REVSUBTRACT ? d2 - s2 : op == D3DBLENDOP_MIN ? (col[i] < dst[i] ? col[i] : dst[i]) : op == D3DBLENDOP_MAX ? (col[i] > dst[i] ? col[i] : dst[i]) : s2 + d2; }
    }
    DWORD wm = d->rs[D3DRS_COLORWRITEENABLE]; uint32_t c = pack_col(col);
    if ((wm & 15) != 15 && wm != 0) { uint32_t o = pix32(rt->fmt, dp); uint32_t m = ((wm & 1) ? 0x00FF0000u : 0) | ((wm & 2) ? 0x0000FF00u : 0) | ((wm & 4) ? 0x000000FFu : 0) | ((wm & 8) ? 0xFF000000u : 0); c = (c & m) | (o & ~m); }
    pix_set(rt->fmt, dp, c);
    (void)z;
}
static void tri(DEV d, const struct pv* v0, const struct pv* v1, const struct pv* v2) {
    struct surf* rt = d->rt; if (!rt || !rt->data) return;
    float area = (v1->x - v0->x) * (v2->y - v0->y) - (v2->x - v0->x) * (v1->y - v0->y); if (area == 0) return;
    DWORD cull = d->rs[D3DRS_CULLMODE]; if ((cull == D3DCULL_CCW && area < 0) || (cull == D3DCULL_CW && area > 0)) return;
    float minx = v0->x, maxx = v0->x, miny = v0->y, maxy = v0->y; const struct pv* vs[3] = { v0, v1, v2 };
    for (int i = 1; i < 3; i++) { if (vs[i]->x < minx) minx = vs[i]->x; if (vs[i]->x > maxx) maxx = vs[i]->x; if (vs[i]->y < miny) miny = vs[i]->y; if (vs[i]->y > maxy) maxy = vs[i]->y; }
    int x0 = (int)ffloor(minx), x1 = (int)ffloor(maxx) + 1, y0 = (int)ffloor(miny), y1 = (int)ffloor(maxy) + 1;
    int vx0 = d->vp.X, vy0 = d->vp.Y, vx1 = d->vp.X + (int)d->vp.Width, vy1 = d->vp.Y + (int)d->vp.Height; if (vx0 < 0) vx0 = 0; if (vy0 < 0) vy0 = 0; if (vx1 > rt->w) vx1 = rt->w; if (vy1 > rt->h) vy1 = rt->h;
    if (d->rs[D3DRS_SCISSORTESTENABLE]) { if (d->scissor.left > vx0) vx0 = d->scissor.left; if (d->scissor.top > vy0) vy0 = d->scissor.top; if (d->scissor.right < vx1) vx1 = d->scissor.right; if (d->scissor.bottom < vy1) vy1 = d->scissor.bottom; }
    if (x0 < vx0) x0 = vx0; if (y0 < vy0) y0 = vy0; if (x1 > vx1) x1 = vx1; if (y1 > vy1) y1 = vy1; if (x0 >= x1 || y0 >= y1) return;
    float ia = 1.f / area; int zt = d->rs[D3DRS_ZENABLE] != D3DZB_FALSE && d->zbuf && d->zw >= rt->w && d->zh >= rt->h; DWORD zf = d->rs[D3DRS_ZFUNC]; int zw = d->rs[D3DRS_ZWRITEENABLE] != 0;
    float at[NATTR];
    for (int y = y0; y < y1; y++) for (int x = x0; x < x1; x++) {
        float px = x + .5f, py = y + .5f;
        float w0 = ((v1->x - px) * (v2->y - py) - (v2->x - px) * (v1->y - py)) * ia, w1 = ((v2->x - px) * (v0->y - py) - (v0->x - px) * (v2->y - py)) * ia, w2 = 1 - w0 - w1;
        if (w0 < 0 || w1 < 0 || w2 < 0) continue;
        float z = w0 * v0->z + w1 * v1->z + w2 * v2->z; if (z < 0 || z > 1) continue;
        if (zt) { float zz = d->zbuf[(size_t)y * d->zw + x]; if (!cmpf(zf, z, zz)) continue; }
        float p0 = w0 * v0->iw, p1 = w1 * v1->iw, p2 = w2 * v2->iw, sw = p0 + p1 + p2; if (sw == 0) continue; float isw = 1.f / sw; p0 *= isw; p1 *= isw; p2 *= isw;
        for (int k = 0; k < NATTR; k++) at[k] = p0 * v0->a[k] + p1 * v1->a[k] + p2 * v2->a[k];
        if (d->rs[D3DRS_SHADEMODE] == D3DSHADE_FLAT) for (int k = A_COL; k < A_COL + 8; k++) at[k] = v0->a[k];
        pixel(d, x, y, 1.f / sw, at, rt);
        if (zt && zw) d->zbuf[(size_t)y * d->zw + x] = z;
    }
}
/* Eckpunkt -> Bildschirm */
static void to_screen(DEV d, const float* c, const float* a, struct pv* o, int rhw) {
    memcpy(o->a, a, sizeof o->a);
    if (rhw) { o->x = c[0]; o->y = c[1]; o->z = c[2]; o->iw = c[3] != 0 ? c[3] : 1; return; }
    float iw = 1.f / c[3]; o->iw = iw; o->x = d->vp.X + (c[0] * iw * .5f + .5f) * d->vp.Width; o->y = d->vp.Y + (1 - (c[1] * iw * .5f + .5f)) * d->vp.Height; o->z = d->vp.MinZ + c[2] * iw * (d->vp.MaxZ - d->vp.MinZ);
}
static void lerp_sv(const struct sv* a, const struct sv* b, float t, struct sv* o) { for (int i = 0; i < 4; i++) o->c[i] = a->c[i] + (b->c[i] - a->c[i]) * t; for (int i = 0; i < NATTR; i++) o->a[i] = a->a[i] + (b->a[i] - a->a[i]) * t; }
static void draw_tri_sv(DEV d, const struct sv* s0, const struct sv* s1, const struct sv* s2, int rhw) {
    struct pv p[6];
    if (rhw) { to_screen(d, s0->c, s0->a, &p[0], 1); to_screen(d, s1->c, s1->a, &p[1], 1); to_screen(d, s2->c, s2->a, &p[2], 1); tri(d, &p[0], &p[1], &p[2]); return; }
    /* Beschnitt gegen z >= 0 (Nahebene) und w > 0 */
    struct sv in[3] = { *s0, *s1, *s2 }, out[4]; int n = 0;
    for (int i = 0; i < 3; i++) { const struct sv* a = &in[i]; const struct sv* b = &in[(i + 1) % 3]; float da = a->c[2], db = b->c[2]; int ia = da >= 0 && a->c[3] > 0, ib = db >= 0 && b->c[3] > 0;
        if (ia) out[n++] = *a; if (ia != ib) { float t = da / (da - db); struct sv m; lerp_sv(a, b, t, &m); if (n < 4) out[n++] = m; } if (n >= 4) break; }
    if (n < 3) return;
    for (int i = 0; i < n; i++) { if (out[i].c[3] <= 0) out[i].c[3] = 1e-6f; to_screen(d, out[i].c, out[i].a, &p[i], 0); }
    tri(d, &p[0], &p[1], &p[2]); if (n == 4) tri(d, &p[0], &p[2], &p[3]);
}
static void line_sv(DEV d, const struct sv* a, const struct sv* b, int rhw) {
    struct pv p, q; to_screen(d, a->c, a->a, &p, rhw); to_screen(d, b->c, b->a, &q, rhw); struct surf* rt = d->rt; if (!rt) return;
    float dx = q.x - p.x, dy = q.y - p.y; int n = (int)(fabsf_(dx) > fabsf_(dy) ? fabsf_(dx) : fabsf_(dy)) + 1; if (n > 4096) n = 4096;
    for (int i = 0; i <= n; i++) { float t = (float)i / n; int x = (int)(p.x + dx * t), y = (int)(p.y + dy * t); if (x < 0 || y < 0 || x >= rt->w || y >= rt->h) continue; float at[NATTR]; for (int k = 0; k < NATTR; k++) at[k] = p.a[k] + (q.a[k] - p.a[k]) * t; pixel(d, x, y, 0, at, rt); }
}

/* ───── Eckpunktverarbeitung ───── */
static void transform_vertex(DEV d, const struct decl* dc, int vi, struct sv* o, int* rhw) {
    float a[NATTR]; fetch_vertex(d, dc, vi, a); *rhw = hat_posT;
    int has_n = hat_attr(dc, D3DDECLUSAGE_NORMAL, 0), has_diff = hat_attr(dc, D3DDECLUSAGE_COLOR, 0), has_spec = hat_attr(dc, D3DDECLUSAGE_COLOR, 1);
    if (d->vs && g_vs_ausfuehren) { float res[NATTR + 4]; zero(res, sizeof res); if (g_vs_ausfuehren(d, a, res)) { memcpy(o->c, res, 16); memcpy(o->a, res + 4, sizeof o->a); *rhw = 0; return; } }
    zero(o->a, sizeof o->a);
    if (*rhw) { o->c[0] = a[0]; o->c[1] = a[1]; o->c[2] = a[2]; o->c[3] = a[3]; for (int i = 0; i < 8; i++) o->a[A_COL + i] = a[A_COL + i]; for (int i = 0; i < 32; i++) o->a[A_TEX + i] = a[A_TEX + i]; for (int i = 0; i < 32; i += 4) { /* u,v bleiben */ } return; }
    if (!d->wvp_ok) wvp_berechnen(d);
    float pos[4] = { a[0], a[1], a[2], 1 }; vmul(pos, d->wvp, o->c);
    float diff[4] = { 1, 1, 1, 1 }, spec[4] = { 0, 0, 0, 0 };
    if (has_diff && d->rs[D3DRS_COLORVERTEX]) memcpy(diff, a + A_COL, 16); else if (has_diff && !d->rs[D3DRS_LIGHTING]) memcpy(diff, a + A_COL, 16);
    if (has_spec) memcpy(spec, a + A_COL + 4, 16);
    if (d->rs[D3DRS_LIGHTING]) {
        float n[4] = { a[A_NRM], a[A_NRM + 1], a[A_NRM + 2], 0 }, pw[4]; vmul(pos, d->w, pw); vmul(n, d->w, n); float nl = fsqrt(n[0] * n[0] + n[1] * n[1] + n[2] * n[2]); if (nl > 0) { n[0] /= nl; n[1] /= nl; n[2] /= nl; }
        float amb[4]; unpack_col(d->rs[D3DRS_AMBIENT], amb);
        const float* ma = (const float*)&d->mat.Ambient; const float* mdf = (const float*)&d->mat.Diffuse; const float* me = (const float*)&d->mat.Emissive; float md[4]; memcpy(md, mdf, 16);
        if (d->rs[D3DRS_COLORVERTEX] && has_diff && d->rs[D3DRS_DIFFUSEMATERIALSOURCE] == D3DMCS_COLOR1) memcpy(md, a + A_COL, 16);
        float ca[4]; memcpy(ca, ma, 16); if (d->rs[D3DRS_COLORVERTEX] && has_diff && d->rs[D3DRS_AMBIENTMATERIALSOURCE] == D3DMCS_COLOR1) memcpy(ca, a + A_COL, 16);
        float res[3]; for (int i = 0; i < 3; i++) res[i] = me[i] + amb[i] * ca[i];
        for (int l = 0; l < NLIGHT; l++) if (d->lon[l] && d->lset[l]) { const D3DLIGHT9* L = &d->light[l]; float lv[3], att = 1;
            if (L->Type == D3DLIGHT_DIRECTIONAL) { lv[0] = -L->Direction.x; lv[1] = -L->Direction.y; lv[2] = -L->Direction.z; float ll = fsqrt(lv[0] * lv[0] + lv[1] * lv[1] + lv[2] * lv[2]); if (ll > 0) { lv[0] /= ll; lv[1] /= ll; lv[2] /= ll; } }
            else { lv[0] = L->Position.x - pw[0]; lv[1] = L->Position.y - pw[1]; lv[2] = L->Position.z - pw[2]; float dd = fsqrt(lv[0] * lv[0] + lv[1] * lv[1] + lv[2] * lv[2]); if (dd > L->Range && L->Range > 0) continue; if (dd > 0) { lv[0] /= dd; lv[1] /= dd; lv[2] /= dd; } att = 1.f / (L->Attenuation0 + L->Attenuation1 * dd + L->Attenuation2 * dd * dd); if (L->Type == D3DLIGHT_SPOT) { float cs = -(lv[0] * L->Direction.x + lv[1] * L->Direction.y + lv[2] * L->Direction.z); if (cs < 0.5f * (1 + 0)) { float oc = L->Phi > 0 ? 0 : 0; (void)oc; } } }
            float nd = n[0] * lv[0] + n[1] * lv[1] + n[2] * lv[2]; if (nd < 0) nd = 0;
            res[0] += att * (L->Ambient.r * ca[0] + nd * L->Diffuse.r * md[0]); res[1] += att * (L->Ambient.g * ca[1] + nd * L->Diffuse.g * md[1]); res[2] += att * (L->Ambient.b * ca[2] + nd * L->Diffuse.b * md[2]); }
        diff[0] = clamp01(res[0]); diff[1] = clamp01(res[1]); diff[2] = clamp01(res[2]); diff[3] = md[3]; spec[0] = spec[1] = spec[2] = 0;
    }
    memcpy(o->a + A_COL, diff, 16); memcpy(o->a + A_COL + 4, spec, 16);
    for (int i = 0; i < 32; i++) o->a[A_TEX + i] = a[A_TEX + i];
    for (int s = 0; s < 8; s++) { int ti = (int)(d->tss[s][D3DTSS_TEXCOORDINDEX] >> 16); if (ti == 0x10000 >> 16 /* camera space normal */ ) { float n[4] = { a[A_NRM], a[A_NRM + 1], a[A_NRM + 2], 0 }; vmul(n, d->w, n); vmul(n, d->v, n); o->a[A_TEX + s * 4] = n[0]; o->a[A_TEX + s * 4 + 1] = n[1]; o->a[A_TEX + s * 4 + 2] = n[2]; } }
    (void)has_n;
}
/* Shader-Eingangsattribute eines Eckpunkts: Hilfe fuer d3d9s.c */
static const struct decl* cur_decl(DEV d) { return d->decl ? d->decl : &d->fvfdecl; }
static int prim_count_verts(D3DPRIMITIVETYPE t, UINT pc) { switch (t) { case D3DPT_POINTLIST: return (int)pc; case D3DPT_LINELIST: return (int)pc * 2; case D3DPT_LINESTRIP: return (int)pc + 1; case D3DPT_TRIANGLELIST: return (int)pc * 3; default: return (int)pc + 2; } }
/* Zeichnet Primitive; idx = 0 oder Indexfeld (16/32) mit Basis */
static void draw(DEV d, D3DPRIMITIVETYPE type, int basev, UINT minv, UINT nv, const void* idx, int idx32, UINT start, UINT pc) {
    if (!d->scene || !d->rt) return; const struct decl* dc = cur_decl(d); if (dc->n == 0) return;
    int nvx = prim_count_verts(type, pc); int cap = idx ? 0 : nvx; (void)cap;
    int maxv = 0; if (idx) { for (int i = 0; i < nvx; i++) { int k = idx32 ? ((const uint32_t*)idx)[start + i] : ((const uint16_t*)idx)[start + i]; if (k + 1 > maxv) maxv = k + 1; } } else maxv = (int)start + nvx;
    (void)minv; (void)nv; struct sv* tv = malloc((size_t)(maxv - (idx ? 0 : 0)) * sizeof *tv); char* done = calloc((size_t)maxv, 1); int* rh = calloc((size_t)maxv, sizeof(int)); if (!tv || !done || !rh) { free(tv); free(done); free(rh); return; }
    #define GETV(i) ({ int _i = (i); if (!done[_i]) { transform_vertex(d, dc, basev + _i, &tv[_i], &rh[_i]); done[_i] = 1; } &tv[_i]; })
    #define IX(k) (idx ? (idx32 ? (int)((const uint32_t*)idx)[start + (k)] : (int)((const uint16_t*)idx)[start + (k)]) : (int)start + (k))
    int fill = (int)d->rs[D3DRS_FILLMODE];
    for (UINT p = 0; p < pc; p++) {
        int a, b, c;
        switch (type) {
            case D3DPT_POINTLIST: { a = IX((int)p); struct sv* s = GETV(a); struct pv q; to_screen(d, s->c, s->a, &q, rh[a]); int x = (int)q.x, y = (int)q.y; if (x >= 0 && y >= 0 && x < d->rt->w && y < d->rt->h) pixel(d, x, y, 0, q.a, d->rt); continue; }
            case D3DPT_LINELIST: a = IX((int)p * 2); b = IX((int)p * 2 + 1); line_sv(d, GETV(a), GETV(b), rh[a]); continue;
            case D3DPT_LINESTRIP: a = IX((int)p); b = IX((int)p + 1); line_sv(d, GETV(a), GETV(b), rh[a]); continue;
            case D3DPT_TRIANGLELIST: a = IX((int)p * 3); b = IX((int)p * 3 + 1); c = IX((int)p * 3 + 2); break;
            case D3DPT_TRIANGLESTRIP: if (p & 1) { a = IX((int)p + 1); b = IX((int)p); } else { a = IX((int)p); b = IX((int)p + 1); } c = IX((int)p + 2); break;
            case D3DPT_TRIANGLEFAN: a = IX(0); b = IX((int)p + 1); c = IX((int)p + 2); break;
            default: continue;
        }
        const struct sv* s0 = GETV(a); const struct sv* s1 = GETV(b); const struct sv* s2 = GETV(c);
        if (fill == D3DFILL_WIREFRAME) { line_sv(d, s0, s1, rh[a]); line_sv(d, s1, s2, rh[a]); line_sv(d, s2, s0, rh[a]); } else if (fill == D3DFILL_POINT) { /* Punkte */ } else draw_tri_sv(d, s0, s1, s2, rh[a]);
    }
    free(tv); free(done); free(rh);
}

/* ───── Geraet ───── */
static ULONG WINAPI dv_addref(DEV d) { return (ULONG)InterlockedIncrement(&d->ref); }
static ULONG WINAPI dv_release(DEV d) { LONG r = InterlockedDecrement(&d->ref); if (r == 0) { free(d->zbuf); free(d); } return (ULONG)r; }
static HRESULT WINAPI dv_testcoop(DEV d) { (void)d; return S_OK; }
static UINT WINAPI dv_availmem(DEV d) { (void)d; return 256u << 20; }
static HRESULT WINAPI dv_getd3d(DEV d, IDirect3D9** o) { *o = (IDirect3D9*)d->d3d; InterlockedIncrement(&d->d3d->ref); return S_OK; }
extern HRESULT WINAPI d3d9_caps(UINT a, D3DDEVTYPE t, D3DCAPS9* c);
static HRESULT WINAPI dv_getcaps(DEV d, D3DCAPS9* c) { (void)d; return d3d9_caps(0, D3DDEVTYPE_HAL, c); }
static HRESULT WINAPI dv_getdisp(DEV d, UINT sc, D3DDISPLAYMODE* m) { (void)d; (void)sc; m->Width = (UINT)GetSystemMetrics(SM_CXSCREEN); m->Height = (UINT)GetSystemMetrics(SM_CYSCREEN); m->RefreshRate = 60; m->Format = D3DFMT_X8R8G8B8; return S_OK; }
static HRESULT WINAPI dv_getcreate(DEV d, D3DDEVICE_CREATION_PARAMETERS* p) { p->AdapterOrdinal = 0; p->DeviceType = D3DDEVTYPE_HAL; p->hFocusWindow = d->focus; p->BehaviorFlags = d->flags; return S_OK; }
static HRESULT WINAPI dv_ok0(DEV d) { (void)d; return S_OK; }
static void zbuf_neu(DEV d, int w, int h) { if (d->zw == w && d->zh == h && d->zbuf) return; free(d->zbuf); d->zbuf = (float*)calloc((size_t)w * h, sizeof(float)); d->zw = w; d->zh = h; }
static void defaults(DEV d) {
    zero(d->rs, sizeof d->rs); zero(d->tss, sizeof d->tss); zero(d->smp, sizeof d->smp);
    d->rs[D3DRS_ZENABLE] = D3DZB_TRUE; d->rs[D3DRS_FILLMODE] = D3DFILL_SOLID; d->rs[D3DRS_SHADEMODE] = D3DSHADE_GOURAUD; d->rs[D3DRS_ZWRITEENABLE] = 1; d->rs[D3DRS_SRCBLEND] = D3DBLEND_ONE; d->rs[D3DRS_DESTBLEND] = D3DBLEND_ZERO;
    d->rs[D3DRS_CULLMODE] = D3DCULL_CCW; d->rs[D3DRS_ZFUNC] = D3DCMP_LESSEQUAL; d->rs[D3DRS_ALPHAFUNC] = D3DCMP_ALWAYS; d->rs[D3DRS_DITHERENABLE] = 0; d->rs[D3DRS_LIGHTING] = 1; d->rs[D3DRS_COLORVERTEX] = 1; d->rs[D3DRS_CLIPPING] = 1;
    d->rs[D3DRS_DIFFUSEMATERIALSOURCE] = D3DMCS_COLOR1; d->rs[D3DRS_SPECULARMATERIALSOURCE] = D3DMCS_COLOR2; d->rs[D3DRS_AMBIENTMATERIALSOURCE] = D3DMCS_MATERIAL; d->rs[D3DRS_EMISSIVEMATERIALSOURCE] = D3DMCS_MATERIAL;
    d->rs[D3DRS_COLORWRITEENABLE] = 15; d->rs[D3DRS_BLENDOP] = D3DBLENDOP_ADD; d->rs[D3DRS_TEXTUREFACTOR] = 0xFFFFFFFFu; float one = 1.f, zer = 0.f; d->rs[D3DRS_FOGEND] = *(DWORD*)&one; d->rs[D3DRS_FOGSTART] = *(DWORD*)&zer; d->rs[D3DRS_FOGDENSITY] = *(DWORD*)&one;
    d->rs[D3DRS_STENCILFUNC] = D3DCMP_ALWAYS; d->rs[D3DRS_STENCILMASK] = 0xFFFFFFFFu; d->rs[D3DRS_STENCILWRITEMASK] = 0xFFFFFFFFu;
    for (int s = 0; s < 8; s++) { d->tss[s][D3DTSS_COLOROP] = s == 0 ? D3DTOP_MODULATE : D3DTOP_DISABLE; d->tss[s][D3DTSS_COLORARG1] = D3DTA_TEXTURE; d->tss[s][D3DTSS_COLORARG2] = D3DTA_CURRENT; d->tss[s][D3DTSS_ALPHAOP] = s == 0 ? D3DTOP_SELECTARG1 : D3DTOP_DISABLE; d->tss[s][D3DTSS_ALPHAARG1] = D3DTA_TEXTURE; d->tss[s][D3DTSS_ALPHAARG2] = D3DTA_CURRENT; d->tss[s][D3DTSS_TEXCOORDINDEX] = (DWORD)s; }
    for (int s = 0; s < 16; s++) { d->smp[s][D3DSAMP_ADDRESSU] = d->smp[s][D3DSAMP_ADDRESSV] = d->smp[s][D3DSAMP_ADDRESSW] = D3DTADDRESS_WRAP; d->smp[s][D3DSAMP_MAGFILTER] = d->smp[s][D3DSAMP_MINFILTER] = D3DTEXF_POINT; d->smp[s][D3DSAMP_MIPFILTER] = D3DTEXF_NONE; d->smp[s][D3DSAMP_MAXANISOTROPY] = 1; }
    midentity(d->w); midentity(d->v); midentity(d->p); for (int i = 0; i < 8; i++) midentity(d->tt[i]); d->wvp_ok = 0;
    zero(&d->mat, sizeof d->mat); d->mat.Diffuse.r = d->mat.Diffuse.g = d->mat.Diffuse.b = d->mat.Diffuse.a = 1; d->mat.Ambient.a = 1;
    zero(d->lset, sizeof d->lset); zero(d->lon, sizeof d->lon);
}
static void viewport_voll(DEV d) { d->vp.X = d->vp.Y = 0; d->vp.Width = (DWORD)d->rt->w; d->vp.Height = (DWORD)d->rt->h; d->vp.MinZ = 0; d->vp.MaxZ = 1; }
static void bb_alloc(DEV d, D3DPRESENT_PARAMETERS* pp) {
    RECT rc = { 0, 0, 0, 0 }; HWND hw = pp->hDeviceWindow ? pp->hDeviceWindow : d->focus; if (hw) GetClientRect(hw, &rc);
    int w = pp->BackBufferWidth ? (int)pp->BackBufferWidth : rc.right, h = pp->BackBufferHeight ? (int)pp->BackBufferHeight : rc.bottom; if (w <= 0) w = 640; if (h <= 0) h = 480;
    pp->BackBufferWidth = (UINT)w; pp->BackBufferHeight = (UINT)h; int fmt = pp->BackBufferFormat == D3DFMT_UNKNOWN ? D3DFMT_X8R8G8B8 : pp->BackBufferFormat; pp->BackBufferFormat = (D3DFORMAT)fmt; if (!pp->BackBufferCount) pp->BackBufferCount = 1;
    d->bb = (struct surf*)calloc(1, sizeof(struct surf)); surf_init(d->bb, d, w, h, fmt, 0, D3DPOOL_DEFAULT); d->bb->ref = 1; d->rt = d->bb;
    if (pp->EnableAutoDepthStencil) { d->zsurf = (struct surf*)calloc(1, sizeof(struct surf)); surf_init(d->zsurf, d, w, h, pp->AutoDepthStencilFormat, 0, D3DPOOL_DEFAULT); d->dss = d->zsurf; zbuf_neu(d, w, h); }
    viewport_voll(d); zero(&d->scissor, sizeof d->scissor); d->scissor.right = w; d->scissor.bottom = h;
}
static HRESULT WINAPI dv_reset(DEV d, D3DPRESENT_PARAMETERS* pp) { free(d->bb ? d->bb->data : 0); free(d->bb); if (d->zsurf) { free(d->zsurf->data); free(d->zsurf); d->zsurf = 0; } d->dss = 0; free(d->zbuf); d->zbuf = 0; d->zw = d->zh = 0; d->pp = *pp; bb_alloc(d, &d->pp); *pp = d->pp; defaults(d); viewport_voll(d); return S_OK; }
static HRESULT WINAPI dv_present(DEV d, const RECT* sr, const RECT* dr, HWND ow, const RGNDATA* dirty) {
    (void)sr; (void)dr; (void)dirty; HWND hw = ow ? ow : (d->pp.hDeviceWindow ? d->pp.hDeviceWindow : d->focus); if (!hw || !d->bb) return S_OK;
    HDC dc = GetDC(hw); if (!dc) return S_OK; RECT rc; GetClientRect(hw, &rc);
    BITMAPINFO bi; zero(&bi, sizeof bi); bi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER); bi.bmiHeader.biWidth = d->bb->w; bi.bmiHeader.biHeight = -d->bb->h; bi.bmiHeader.biPlanes = 1; bi.bmiHeader.biBitCount = 32; bi.bmiHeader.biCompression = BI_RGB;
    if (d->bb->fmt != D3DFMT_A8R8G8B8 && d->bb->fmt != D3DFMT_X8R8G8B8) { surf_dec(d->bb); }
    const void* bits = d->bb->dec ? (const void*)d->bb->dec : (const void*)d->bb->data;
    if (rc.right == d->bb->w && rc.bottom == d->bb->h) SetDIBitsToDevice(dc, 0, 0, (DWORD)d->bb->w, (DWORD)d->bb->h, 0, 0, 0, (UINT)d->bb->h, bits, &bi, DIB_RGB_COLORS);
    else StretchDIBits(dc, 0, 0, rc.right, rc.bottom, 0, 0, d->bb->w, d->bb->h, bits, &bi, DIB_RGB_COLORS, SRCCOPY);
    ReleaseDC(hw, dc); return S_OK;
}
static HRESULT WINAPI dv_getbb(DEV d, UINT sc, UINT i, D3DBACKBUFFER_TYPE t, IDirect3DSurface9** o) { (void)sc; (void)i; (void)t; d->bb->ref++; *o = (IDirect3DSurface9*)d->bb; return S_OK; }
static HRESULT WINAPI dv_rasterstatus(DEV d, UINT sc, D3DRASTER_STATUS* s) { (void)d; (void)sc; s->InVBlank = 0; s->ScanLine = 0; return S_OK; }
static HRESULT WINAPI dv_createtex(DEV d, UINT w, UINT h, UINT lv, DWORD us, D3DFORMAT f, D3DPOOL pool, IDirect3DTexture9** o, HANDLE* sh) {
    (void)sh; if (!w || !h || (!fmt_bpp(f) && !ist_dxt(f))) return D3DERR_INVALIDCALL; struct tex* t = calloc(1, sizeof *t); if (!t) return E_OUTOFMEMORY;
    t->vt = &texvt; t->ref = 1; t->d = d; t->fmt = f; t->usage = (int)us; t->pool = pool; int n = 1, mw = (int)w, mh = (int)h; if (lv == 0) { while ((mw > 1 || mh > 1) && n < 12) { mw = mw > 1 ? mw / 2 : 1; mh = mh > 1 ? mh / 2 : 1; n++; } } else n = (int)(lv > 12 ? 12 : lv);
    t->n = n; mw = (int)w; mh = (int)h; for (int i = 0; i < n; i++) { surf_init(&t->lv[i], d, mw, mh, f, i, pool); t->lv[i].ist_tex = 1; t->lv[i].owner = t; t->lv[i].ref = 0; mw = mw > 1 ? mw / 2 : 1; mh = mh > 1 ? mh / 2 : 1; }
    *o = (IDirect3DTexture9*)t; return S_OK;
}
static HRESULT WINAPI dv_createvb(DEV d, UINT len, DWORD us, DWORD fvf, D3DPOOL pool, IDirect3DVertexBuffer9** o, HANDLE* sh) { (void)sh; struct vbuf* b = calloc(1, sizeof *b); if (!b) return E_OUTOFMEMORY; b->vt = &vbvt; b->ref = 1; b->d = d; b->len = (int)len; b->data = calloc(1, len ? len : 1); b->usage = us; b->fvf = fvf; b->pool = pool; *o = (IDirect3DVertexBuffer9*)b; return S_OK; }
static HRESULT WINAPI dv_createib(DEV d, UINT len, DWORD us, D3DFORMAT f, D3DPOOL pool, IDirect3DIndexBuffer9** o, HANDLE* sh) { (void)sh; struct ibuf* b = calloc(1, sizeof *b); if (!b) return E_OUTOFMEMORY; b->vt = &ibvt; b->ref = 1; b->d = d; b->len = (int)len; b->data = calloc(1, len ? len : 1); b->usage = us; b->fmt = f; b->pool = pool; *o = (IDirect3DIndexBuffer9*)b; return S_OK; }
static HRESULT WINAPI dv_creatert(DEV d, UINT w, UINT h, D3DFORMAT f, D3DMULTISAMPLE_TYPE ms, DWORD q, BOOL lockable, IDirect3DSurface9** o, HANDLE* sh) { (void)ms; (void)q; (void)lockable; (void)sh; struct surf* s = calloc(1, sizeof *s); surf_init(s, d, (int)w, (int)h, f, 0, D3DPOOL_DEFAULT); *o = (IDirect3DSurface9*)s; return S_OK; }
static HRESULT WINAPI dv_createds(DEV d, UINT w, UINT h, D3DFORMAT f, D3DMULTISAMPLE_TYPE ms, DWORD q, BOOL disc, IDirect3DSurface9** o, HANDLE* sh) { return dv_creatert(d, w, h, f, ms, q, disc, o, sh); }
static HRESULT WINAPI dv_createoff(DEV d, UINT w, UINT h, D3DFORMAT f, D3DPOOL pool, IDirect3DSurface9** o, HANDLE* sh) { (void)sh; struct surf* s = calloc(1, sizeof *s); surf_init(s, d, (int)w, (int)h, f, 0, pool); *o = (IDirect3DSurface9*)s; return S_OK; }
static void copy_surf(struct surf* dst, int dx, int dy, struct surf* src, const RECT* sr) {
    RECT r = { 0, 0, src->w, src->h }; if (sr) r = *sr; int w = r.right - r.left, h = r.bottom - r.top;
    if (src->fmt == dst->fmt && !ist_dxt(src->fmt)) { for (int y = 0; y < h; y++) { if (dy + y >= dst->h) break; int ww = w; if (dx + ww > dst->w) ww = dst->w - dx; memcpy(dst->data + (size_t)(dy + y) * dst->pitch + (size_t)dx * dst->bpp, src->data + (size_t)(r.top + y) * src->pitch + (size_t)r.left * src->bpp, (size_t)ww * src->bpp); } }
    else { if (!src->dec_ok) surf_dec(src); const uint32_t* sp = src->dec ? src->dec : (const uint32_t*)src->data; for (int y = 0; y < h && dy + y < dst->h; y++) for (int x = 0; x < w && dx + x < dst->w; x++) pix_set(dst->fmt, dst->data + (size_t)(dy + y) * dst->pitch + (size_t)(dx + x) * dst->bpp, sp[(r.top + y) * src->w + r.left + x]); }
    dst->dec_ok = 0;
}
static HRESULT WINAPI dv_updatesurf(DEV d, struct surf* s, const RECT* sr, struct surf* ds, const POINT* dp) { (void)d; copy_surf(ds, dp ? dp->x : 0, dp ? dp->y : 0, s, sr); return S_OK; }
static HRESULT WINAPI dv_updatetex(DEV d, struct tex* s, struct tex* t) { (void)d; for (int i = 0; i < s->n && i < t->n; i++) { if (s->lv[i].w == t->lv[i].w) copy_surf(&t->lv[i], 0, 0, &s->lv[i], 0); } return S_OK; }
static HRESULT WINAPI dv_rtdata(DEV d, struct surf* rt, struct surf* dst) { (void)d; copy_surf(dst, 0, 0, rt, 0); return S_OK; }
static HRESULT WINAPI dv_stretch(DEV d, struct surf* s, const RECT* sr, struct surf* t, const RECT* dr, D3DTEXTUREFILTERTYPE f) {
    (void)d; (void)f; RECT a = { 0, 0, s->w, s->h }, b = { 0, 0, t->w, t->h }; if (sr) a = *sr; if (dr) b = *dr; int sw = a.right - a.left, sh = a.bottom - a.top, tw = b.right - b.left, th = b.bottom - b.top; if (tw <= 0 || th <= 0) return S_OK;
    if (!s->dec_ok) surf_dec(s); const uint32_t* sp = s->dec ? s->dec : (const uint32_t*)s->data;
    for (int y = 0; y < th; y++) for (int x = 0; x < tw; x++) { int X = b.left + x, Y = b.top + y; if (X < 0 || Y < 0 || X >= t->w || Y >= t->h) continue; int sx = a.left + x * sw / tw, sy = a.top + y * sh / th; pix_set(t->fmt, t->data + (size_t)Y * t->pitch + (size_t)X * t->bpp, sp[sy * s->w + sx]); }
    t->dec_ok = 0; return S_OK;
}
static HRESULT WINAPI dv_colorfill(DEV d, struct surf* s, const RECT* r, D3DCOLOR c) { (void)d; RECT a = { 0, 0, s->w, s->h }; if (r) a = *r; for (int y = a.top; y < a.bottom; y++) for (int x = a.left; x < a.right; x++) pix_set(s->fmt, s->data + (size_t)y * s->pitch + (size_t)x * s->bpp, c); s->dec_ok = 0; return S_OK; }
static HRESULT WINAPI dv_setrt(DEV d, DWORD i, struct surf* s) { if (i != 0) return s ? D3DERR_INVALIDCALL : S_OK; if (!s) return D3DERR_INVALIDCALL; d->rt = s; viewport_voll(d); return S_OK; }
static HRESULT WINAPI dv_getrt(DEV d, DWORD i, IDirect3DSurface9** o) { if (i != 0) return D3DERR_NOTFOUND; d->rt->ref++; *o = (IDirect3DSurface9*)d->rt; return S_OK; }
static HRESULT WINAPI dv_setds(DEV d, struct surf* s) { d->dss = s; if (s) zbuf_neu(d, s->w, s->h); return S_OK; }
static HRESULT WINAPI dv_getds(DEV d, IDirect3DSurface9** o) { if (!d->dss) { *o = 0; return D3DERR_NOTFOUND; } d->dss->ref++; *o = (IDirect3DSurface9*)d->dss; return S_OK; }
static HRESULT WINAPI dv_begin(DEV d) { d->scene = 1; return S_OK; }
static HRESULT WINAPI dv_end(DEV d) { d->scene = 0; return S_OK; }
static HRESULT WINAPI dv_clear(DEV d, DWORD n, const D3DRECT* rects, DWORD fl, D3DCOLOR col, float z, DWORD st) {
    (void)st; struct surf* rt = d->rt; if (!rt) return D3DERR_INVALIDCALL; D3DRECT full = { 0, 0, rt->w, rt->h }; if (!n || !rects) { n = 1; rects = &full; }
    for (DWORD k = 0; k < n; k++) { int x0 = rects[k].x1, y0 = rects[k].y1, x1 = rects[k].x2, y1 = rects[k].y2; if (x0 < 0) x0 = 0; if (y0 < 0) y0 = 0; if (x1 > rt->w) x1 = rt->w; if (y1 > rt->h) y1 = rt->h;
        for (int y = y0; y < y1; y++) { if (fl & D3DCLEAR_TARGET) for (int x = x0; x < x1; x++) pix_set(rt->fmt, rt->data + (size_t)y * rt->pitch + (size_t)x * rt->bpp, col); if ((fl & D3DCLEAR_ZBUFFER) && d->zbuf && y < d->zh) for (int x = x0; x < x1 && x < d->zw; x++) d->zbuf[(size_t)y * d->zw + x] = z; } }
    rt->dec_ok = 0; return S_OK;
}
static HRESULT WINAPI dv_settr(DEV d, D3DTRANSFORMSTATETYPE t, const D3DMATRIX* m) { if (t == D3DTS_WORLD) memcpy(d->w, m, 64); else if (t == D3DTS_VIEW) memcpy(d->v, m, 64); else if (t == D3DTS_PROJECTION) memcpy(d->p, m, 64); else if (t >= D3DTS_TEXTURE0 && t < D3DTS_TEXTURE0 + 8) memcpy(d->tt[t - D3DTS_TEXTURE0], m, 64); d->wvp_ok = 0; return S_OK; }
static HRESULT WINAPI dv_gettr(DEV d, D3DTRANSFORMSTATETYPE t, D3DMATRIX* m) { if (t == D3DTS_WORLD) memcpy(m, d->w, 64); else if (t == D3DTS_VIEW) memcpy(m, d->v, 64); else if (t == D3DTS_PROJECTION) memcpy(m, d->p, 64); else if (t >= D3DTS_TEXTURE0 && t < D3DTS_TEXTURE0 + 8) memcpy(m, d->tt[t - D3DTS_TEXTURE0], 64); else midentity((float*)m); return S_OK; }
static HRESULT WINAPI dv_multr(DEV d, D3DTRANSFORMSTATETYPE t, const D3DMATRIX* m) { float c[16]; dv_gettr(d, t, (D3DMATRIX*)c); mmul((const float*)m, c, c); return dv_settr(d, t, (D3DMATRIX*)c); }
static HRESULT WINAPI dv_setvp(DEV d, const D3DVIEWPORT9* v) { d->vp = *v; return S_OK; }
static HRESULT WINAPI dv_getvp(DEV d, D3DVIEWPORT9* v) { *v = d->vp; return S_OK; }
static HRESULT WINAPI dv_setmat(DEV d, const D3DMATERIAL9* m) { d->mat = *m; return S_OK; }
static HRESULT WINAPI dv_getmat(DEV d, D3DMATERIAL9* m) { *m = d->mat; return S_OK; }
static HRESULT WINAPI dv_setlight(DEV d, DWORD i, const D3DLIGHT9* l) { if (i >= NLIGHT) return D3DERR_INVALIDCALL; d->light[i] = *l; d->lset[i] = 1; return S_OK; }
static HRESULT WINAPI dv_getlight(DEV d, DWORD i, D3DLIGHT9* l) { if (i >= NLIGHT || !d->lset[i]) return D3DERR_INVALIDCALL; *l = d->light[i]; return S_OK; }
static HRESULT WINAPI dv_lighten(DEV d, DWORD i, BOOL e) { if (i >= NLIGHT) return D3DERR_INVALIDCALL; d->lon[i] = e != 0; return S_OK; }
static HRESULT WINAPI dv_getlighten(DEV d, DWORD i, BOOL* e) { if (i >= NLIGHT) return D3DERR_INVALIDCALL; *e = d->lon[i]; return S_OK; }
static HRESULT WINAPI dv_setrs(DEV d, D3DRENDERSTATETYPE s, DWORD v) { if (s < 256) d->rs[s] = v; return S_OK; }
static HRESULT WINAPI dv_getrs(DEV d, D3DRENDERSTATETYPE s, DWORD* v) { *v = s < 256 ? d->rs[s] : 0; return S_OK; }
static HRESULT WINAPI dv_gettex(DEV d, DWORD s, IDirect3DBaseTexture9** o) { if (s >= 16 || !d->tex[s]) { *o = 0; return S_OK; } d->tex[s]->ref++; *o = (IDirect3DBaseTexture9*)d->tex[s]; return S_OK; }
static HRESULT WINAPI dv_settex(DEV d, DWORD s, struct tex* t) { if (s < 16) d->tex[s] = t; else if (s >= 257 && s < 261) {} return S_OK; }
static HRESULT WINAPI dv_gettss(DEV d, DWORD s, D3DTEXTURESTAGESTATETYPE t, DWORD* v) { *v = (s < 8 && t < 40) ? d->tss[s][t] : 0; return S_OK; }
static HRESULT WINAPI dv_settss(DEV d, DWORD s, D3DTEXTURESTAGESTATETYPE t, DWORD v) { if (s < 8 && t < 40) d->tss[s][t] = v; return S_OK; }
static HRESULT WINAPI dv_getsmp(DEV d, DWORD s, D3DSAMPLERSTATETYPE t, DWORD* v) { *v = (s < 16 && t < 16) ? d->smp[s][t] : 0; return S_OK; }
static HRESULT WINAPI dv_setsmp(DEV d, DWORD s, D3DSAMPLERSTATETYPE t, DWORD v) { if (s < 16 && t < 16) d->smp[s][t] = v; return S_OK; }
static HRESULT WINAPI dv_validate(DEV d, DWORD* n) { (void)d; *n = 1; return S_OK; }
static HRESULT WINAPI dv_setscissor(DEV d, const RECT* r) { d->scissor = *r; return S_OK; }
static HRESULT WINAPI dv_getscissor(DEV d, RECT* r) { *r = d->scissor; return S_OK; }
static HRESULT WINAPI dv_dp(DEV d, D3DPRIMITIVETYPE t, UINT start, UINT pc) { draw(d, t, 0, 0, 0, 0, 0, start, pc); return S_OK; }
static HRESULT WINAPI dv_dip(DEV d, D3DPRIMITIVETYPE t, INT base, UINT minv, UINT nv, UINT start, UINT pc) { if (!d->ib) return D3DERR_INVALIDCALL; draw(d, t, base, minv, nv, d->ib->data, d->ib->fmt == D3DFMT_INDEX32, start, pc); return S_OK; }
static void up_stream(DEV d, const void* data, UINT stride) {
    static struct vbuf tmp; tmp.vt = &vbvt; tmp.data = (uint8_t*)data; tmp.len = 0; d->st[0].vb = &tmp; d->st[0].off = 0; d->st[0].stride = stride;
}
static HRESULT WINAPI dv_dpup(DEV d, D3DPRIMITIVETYPE t, UINT pc, const void* data, UINT stride) { struct stream sv = d->st[0]; up_stream(d, data, stride); draw(d, t, 0, 0, 0, 0, 0, 0, pc); d->st[0] = sv; return S_OK; }
static HRESULT WINAPI dv_dipup(DEV d, D3DPRIMITIVETYPE t, UINT minv, UINT nv, UINT pc, const void* idx, D3DFORMAT f, const void* data, UINT stride) { struct stream sv = d->st[0]; up_stream(d, data, stride); draw(d, t, 0, minv, nv, idx, f == D3DFMT_INDEX32, 0, pc); d->st[0] = sv; return S_OK; }
static HRESULT WINAPI dv_createdecl(DEV d, const D3DVERTEXELEMENT9* e, IDirect3DVertexDeclaration9** o) { struct decl* c = calloc(1, sizeof *c); if (!c) return E_OUTOFMEMORY; c->vt = &declvt; c->ref = 1; c->d = d; int n = 0; while (e[n].Stream != 0xFF && n < 22) { c->el[n] = e[n]; n++; } c->el[n] = e[n < 24 ? n : 0]; c->el[n].Stream = 0xFF; c->n = n; *o = (IDirect3DVertexDeclaration9*)c; return S_OK; }
static HRESULT WINAPI dv_setdecl(DEV d, struct decl* c) { d->decl = c; return S_OK; }
static HRESULT WINAPI dv_getdecl(DEV d, IDirect3DVertexDeclaration9** o) { if (d->decl) d->decl->ref++; *o = (IDirect3DVertexDeclaration9*)d->decl; return S_OK; }
static HRESULT WINAPI dv_setfvf(DEV d, DWORD f) { d->fvf = f; if (f) { fvf_decl(f, &d->fvfdecl); d->decl = 0; } return S_OK; }
static HRESULT WINAPI dv_getfvf(DEV d, DWORD* f) { *f = d->fvf; return S_OK; }
static HRESULT WINAPI dv_setstream(DEV d, UINT i, struct vbuf* b, UINT off, UINT stride) { if (i >= 16) return D3DERR_INVALIDCALL; d->st[i].vb = b; d->st[i].off = off; d->st[i].stride = stride; return S_OK; }
static HRESULT WINAPI dv_getstream(DEV d, UINT i, IDirect3DVertexBuffer9** b, UINT* off, UINT* stride) { if (i >= 16) return D3DERR_INVALIDCALL; if (d->st[i].vb) d->st[i].vb->ref++; *b = (IDirect3DVertexBuffer9*)d->st[i].vb; *off = d->st[i].off; *stride = d->st[i].stride; return S_OK; }
static HRESULT WINAPI dv_setindices(DEV d, struct ibuf* b) { d->ib = b; return S_OK; }
static HRESULT WINAPI dv_getindices(DEV d, IDirect3DIndexBuffer9** b) { if (d->ib) d->ib->ref++; *b = (IDirect3DIndexBuffer9*)d->ib; return S_OK; }
static HRESULT WINAPI dv_streamfreq(DEV d, UINT i, UINT v) { (void)d; (void)i; (void)v; return S_OK; }
static HRESULT WINAPI dv_sw(DEV d, BOOL b) { (void)d; (void)b; return S_OK; }
static BOOL WINAPI dv_getsw(DEV d) { (void)d; return TRUE; }
static float WINAPI dv_getnp(DEV d) { (void)d; return 0; }
/* Shader: Erzeugen/Setzen/Konstanten (Ausfuehrung in d3d9s.c) */
extern void* d3d9s_create(struct dev* d, const DWORD* code, int pix);
static HRESULT WINAPI dv_createvs(DEV d, const DWORD* c, IDirect3DVertexShader9** o) { *o = (IDirect3DVertexShader9*)d3d9s_create(d, c, 0); return *o ? S_OK : E_OUTOFMEMORY; }
static HRESULT WINAPI dv_createps(DEV d, const DWORD* c, IDirect3DPixelShader9** o) { *o = (IDirect3DPixelShader9*)d3d9s_create(d, c, 1); return *o ? S_OK : E_OUTOFMEMORY; }
static HRESULT WINAPI dv_setvs(DEV d, struct sh* s) { d->vs = s; return S_OK; }
static HRESULT WINAPI dv_getvs(DEV d, IDirect3DVertexShader9** o) { *o = (IDirect3DVertexShader9*)d->vs; return S_OK; }
static HRESULT WINAPI dv_setps(DEV d, struct sh* s) { d->ps = s; return S_OK; }
static HRESULT WINAPI dv_getps(DEV d, IDirect3DPixelShader9** o) { *o = (IDirect3DPixelShader9*)d->ps; return S_OK; }
static HRESULT WINAPI dv_setvsf(DEV d, UINT r, const float* v, UINT n) { for (UINT i = 0; i < n && r + i < 256; i++) memcpy(d->vsc[r + i], v + i * 4, 16); return S_OK; }
static HRESULT WINAPI dv_getvsf(DEV d, UINT r, float* v, UINT n) { for (UINT i = 0; i < n && r + i < 256; i++) memcpy(v + i * 4, d->vsc[r + i], 16); return S_OK; }
static HRESULT WINAPI dv_setvsi(DEV d, UINT r, const int* v, UINT n) { for (UINT i = 0; i < n && r + i < 16; i++) memcpy(d->vsi[r + i], v + i * 4, 16); return S_OK; }
static HRESULT WINAPI dv_setvsb(DEV d, UINT r, const BOOL* v, UINT n) { for (UINT i = 0; i < n && r + i < 16; i++) d->vsb[r + i] = v[i]; return S_OK; }
static HRESULT WINAPI dv_setpsf(DEV d, UINT r, const float* v, UINT n) { for (UINT i = 0; i < n && r + i < 224; i++) memcpy(d->psc[r + i], v + i * 4, 16); return S_OK; }
static HRESULT WINAPI dv_getpsf(DEV d, UINT r, float* v, UINT n) { for (UINT i = 0; i < n && r + i < 224; i++) memcpy(v + i * 4, d->psc[r + i], 16); return S_OK; }
static HRESULT WINAPI dv_setpsi(DEV d, UINT r, const int* v, UINT n) { for (UINT i = 0; i < n && r + i < 16; i++) memcpy(d->psi[r + i], v + i * 4, 16); return S_OK; }
static HRESULT WINAPI dv_setpsb(DEV d, UINT r, const BOOL* v, UINT n) { for (UINT i = 0; i < n && r + i < 16; i++) d->psb[r + i] = v[i]; return S_OK; }
extern void d3d9s_free(void* p);
static ULONG WINAPI sh_addref(struct sh* s) { return (ULONG)InterlockedIncrement(&s->ref); }
static ULONG WINAPI sh_release(struct sh* s) { LONG r = InterlockedDecrement(&s->ref); if (r == 0) { if (s->d) { if (s->d->vs == s) s->d->vs = 0; if (s->d->ps == s) s->d->ps = 0; } if (s->prog) d3d9s_free(s->prog); free(s->code); free(s); } return (ULONG)r; }
static HRESULT WINAPI sh_getdev(struct sh* s, IDirect3DDevice9** o) { *o = (IDirect3DDevice9*)s->d; return S_OK; }
static HRESULT WINAPI sh_getfn(struct sh* s, void* data, UINT* sz) { if (!data) { *sz = (UINT)s->n * 4; return S_OK; } memcpy(data, s->code, (size_t)s->n * 4); *sz = (UINT)s->n * 4; return S_OK; }
static const void* shvt[5] = { (void*)qi_ok, (void*)sh_addref, (void*)sh_release, (void*)sh_getdev, (void*)sh_getfn };
void* d3d9s_make(struct dev* d, const DWORD* code, int pix, int ndw) { struct sh* s = calloc(1, sizeof *s); if (!s) return 0; s->vt = shvt; s->ref = 1; s->d = d; s->pix = pix; s->n = ndw; s->code = malloc((size_t)ndw * 4); if (!s->code) { free(s); return 0; } memcpy(s->code, code, (size_t)ndw * 4); return s; }
struct dev* d3d9_dev_von(void* shader) { return ((struct sh*)shader)->d; }

/* ───── IDirect3D9 ───── */
static ULONG WINAPI d3_addref(struct d3d* d) { return (ULONG)InterlockedIncrement(&d->ref); }
static ULONG WINAPI d3_release(struct d3d* d) { LONG r = InterlockedDecrement(&d->ref); if (r == 0) free(d); return (ULONG)r; }
static HRESULT WINAPI d3_regsw(struct d3d* d, void* f) { (void)d; (void)f; return S_OK; }
static UINT WINAPI d3_adaptercount(struct d3d* d) { (void)d; return 1; }
static HRESULT WINAPI d3_ident(struct d3d* d, UINT a, DWORD fl, D3DADAPTER_IDENTIFIER9* i) { (void)d; (void)fl; if (a) return D3DERR_INVALIDCALL; zero(i, sizeof *i); strcpy(i->Driver, "w95d3d9.dll"); strcpy(i->Description, "Win95OS Software Renderer"); strcpy(i->DeviceName, "\\\\.\\DISPLAY1"); i->DriverVersion.QuadPart = 0x0001000000010000LL; i->VendorId = 0x1AF4; i->DeviceId = 0x0001; i->WHQLLevel = 1; return S_OK; }
static UINT WINAPI d3_modecount(struct d3d* d, UINT a, D3DFORMAT f) { (void)d; (void)a; (void)f; return 6; }
static void mode_nr(UINT i, UINT* w, UINT* h) { static const UINT t[6][2] = { { 640, 480 }, { 800, 600 }, { 1024, 768 }, { 1280, 720 }, { 1280, 1024 }, { 1920, 1080 } }; *w = t[i % 6][0]; *h = t[i % 6][1]; }
static HRESULT WINAPI d3_enummode(struct d3d* d, UINT a, D3DFORMAT f, UINT i, D3DDISPLAYMODE* m) { (void)d; (void)a; if (i >= 6) return D3DERR_INVALIDCALL; mode_nr(i, &m->Width, &m->Height); m->RefreshRate = 60; m->Format = f; return S_OK; }
static HRESULT WINAPI d3_curmode(struct d3d* d, UINT a, D3DDISPLAYMODE* m) { (void)d; (void)a; m->Width = (UINT)GetSystemMetrics(SM_CXSCREEN); m->Height = (UINT)GetSystemMetrics(SM_CYSCREEN); m->RefreshRate = 60; m->Format = D3DFMT_X8R8G8B8; return S_OK; }
static HRESULT WINAPI d3_ok4(struct d3d* d, UINT a, D3DDEVTYPE t, D3DFORMAT f1, D3DFORMAT f2, BOOL w) { (void)d; (void)a; (void)t; (void)f1; (void)f2; (void)w; return S_OK; }
static HRESULT WINAPI d3_checkfmt(struct d3d* d, UINT a, D3DDEVTYPE t, D3DFORMAT adf, DWORD us, D3DRESOURCETYPE rt, D3DFORMAT f) { (void)d; (void)a; (void)t; (void)adf; (void)rt; if (us & D3DUSAGE_DEPTHSTENCIL) return (f == D3DFMT_D16 || f == D3DFMT_D24S8 || f == D3DFMT_D24X8 || f == D3DFMT_D32 || f == D3DFMT_D16_LOCKABLE || f == D3DFMT_D15S1) ? S_OK : D3DERR_NOTAVAILABLE; if (fmt_bpp(f) == 0 && !ist_dxt(f)) return D3DERR_NOTAVAILABLE; if ((us & D3DUSAGE_RENDERTARGET) && (ist_dxt(f))) return D3DERR_NOTAVAILABLE; return S_OK; }
static HRESULT WINAPI d3_msaa(struct d3d* d, UINT a, D3DDEVTYPE t, D3DFORMAT f, BOOL w, D3DMULTISAMPLE_TYPE m, DWORD* q) { (void)d; (void)a; (void)t; (void)f; (void)w; if (q) *q = 0; return m == D3DMULTISAMPLE_NONE ? S_OK : D3DERR_NOTAVAILABLE; }
static HRESULT WINAPI d3_getcaps(struct d3d* d, UINT a, D3DDEVTYPE t, D3DCAPS9* c) { (void)d; return d3d9_caps(a, t, c); }
static HMONITOR WINAPI d3_monitor(struct d3d* d, UINT a) { (void)d; (void)a; return (HMONITOR)(uintptr_t)1; }
static HRESULT WINAPI d3_create(struct d3d* d3, UINT a, D3DDEVTYPE t, HWND focus, DWORD fl, D3DPRESENT_PARAMETERS* pp, IDirect3DDevice9** o) {
    (void)a; (void)t; DEV d = calloc(1, sizeof *d); if (!d) return E_OUTOFMEMORY; d->vt = &devvt; d->ref = 1; d->d3d = d3; InterlockedIncrement(&d3->ref); d->focus = focus; d->flags = fl; d->pp = *pp; if (!d->pp.hDeviceWindow) d->pp.hDeviceWindow = focus;
    bb_alloc(d, &d->pp); *pp = d->pp; defaults(d); fvf_decl(D3DFVF_XYZ | D3DFVF_DIFFUSE, &d->fvfdecl); *o = (IDirect3DDevice9*)d; return S_OK;
}
HRESULT WINAPI d3d9_caps(UINT a, D3DDEVTYPE t, D3DCAPS9* c) {
    (void)a; zero(c, sizeof *c); c->DeviceType = t; c->AdapterOrdinal = 0; c->Caps2 = D3DCAPS2_DYNAMICTEXTURES | D3DCAPS2_CANAUTOGENMIPMAP; c->Caps3 = D3DCAPS3_ALPHA_FULLSCREEN_FLIP_OR_DISCARD; c->PresentationIntervals = D3DPRESENT_INTERVAL_ONE | D3DPRESENT_INTERVAL_IMMEDIATE;
    c->DevCaps = D3DDEVCAPS_EXECUTESYSTEMMEMORY | D3DDEVCAPS_TLVERTEXSYSTEMMEMORY | D3DDEVCAPS_TLVERTEXVIDEOMEMORY | D3DDEVCAPS_TEXTURESYSTEMMEMORY | D3DDEVCAPS_TEXTUREVIDEOMEMORY | D3DDEVCAPS_DRAWPRIMTLVERTEX | D3DDEVCAPS_HWRASTERIZATION | D3DDEVCAPS_PUREDEVICE | D3DDEVCAPS_HWTRANSFORMANDLIGHT | D3DDEVCAPS_DRAWPRIMITIVES2 | D3DDEVCAPS_DRAWPRIMITIVES2EX | D3DDEVCAPS_CANRENDERAFTERFLIP;
    c->PrimitiveMiscCaps = D3DPMISCCAPS_MASKZ | D3DPMISCCAPS_CULLNONE | D3DPMISCCAPS_CULLCW | D3DPMISCCAPS_CULLCCW | D3DPMISCCAPS_COLORWRITEENABLE | D3DPMISCCAPS_BLENDOP | D3DPMISCCAPS_CLIPTLVERTS;
    c->RasterCaps = D3DPRASTERCAPS_ZTEST | D3DPRASTERCAPS_FOGVERTEX | D3DPRASTERCAPS_FOGTABLE | D3DPRASTERCAPS_SCISSORTEST;
    c->ZCmpCaps = c->AlphaCmpCaps = 0xFF; c->SrcBlendCaps = c->DestBlendCaps = 0x1FFF; c->ShadeCaps = D3DPSHADECAPS_COLORGOURAUDRGB | D3DPSHADECAPS_SPECULARGOURAUDRGB | D3DPSHADECAPS_ALPHAGOURAUDBLEND;
    c->TextureCaps = D3DPTEXTURECAPS_ALPHA | D3DPTEXTURECAPS_PERSPECTIVE | D3DPTEXTURECAPS_PROJECTED | D3DPTEXTURECAPS_TEXREPEATNOTSCALEDBYSIZE | D3DPTEXTURECAPS_MIPMAP;
    c->TextureFilterCaps = D3DPTFILTERCAPS_MINFPOINT | D3DPTFILTERCAPS_MINFLINEAR | D3DPTFILTERCAPS_MAGFPOINT | D3DPTFILTERCAPS_MAGFLINEAR | D3DPTFILTERCAPS_MIPFPOINT | D3DPTFILTERCAPS_MIPFLINEAR;
    c->TextureAddressCaps = D3DPTADDRESSCAPS_WRAP | D3DPTADDRESSCAPS_MIRROR | D3DPTADDRESSCAPS_CLAMP | D3DPTADDRESSCAPS_BORDER | D3DPTADDRESSCAPS_INDEPENDENTUV;
    c->StencilCaps = 0; c->TextureOpCaps = 0x03FFFFFF & ~(1u << 25) | 0; c->FVFCaps = 8 | D3DFVFCAPS_DONOTSTRIPELEMENTS; c->MaxTextureBlendStages = 8; c->MaxSimultaneousTextures = 8;
    c->MaxTextureWidth = c->MaxTextureHeight = 4096; c->MaxVolumeExtent = 256; c->MaxTextureRepeat = 8192; c->MaxTextureAspectRatio = 4096; c->MaxAnisotropy = 1; c->MaxVertexW = 1e10f; c->GuardBandLeft = c->GuardBandTop = -1e8f; c->GuardBandRight = c->GuardBandBottom = 1e8f;
    c->MaxActiveLights = 8; c->MaxUserClipPlanes = 0; c->MaxVertexBlendMatrices = 4; c->MaxPointSize = 64.f; c->MaxPrimitiveCount = 0xFFFFF; c->MaxVertexIndex = 0xFFFFF; c->MaxStreams = 16; c->MaxStreamStride = 255; c->NumSimultaneousRTs = 1;
    c->VertexShaderVersion = D3DVS_VERSION(3, 0); c->PixelShaderVersion = D3DPS_VERSION(3, 0); c->MaxVertexShaderConst = 256; c->PixelShader1xMaxValue = 8.f; c->MasterAdapterOrdinal = 0; c->NumberOfAdaptersInGroup = 1;
    c->DevCaps2 = D3DDEVCAPS2_STREAMOFFSET; c->VS20Caps.NumTemps = 32; c->PS20Caps.NumTemps = 32; c->MaxNpatchTessellationLevel = 0; c->DeclTypes = D3DDTCAPS_UBYTE4 | D3DDTCAPS_UBYTE4N | D3DDTCAPS_SHORT2N | D3DDTCAPS_SHORT4N | D3DDTCAPS_USHORT2N | D3DDTCAPS_USHORT4N;
    c->MaxVShaderInstructionsExecuted = c->MaxPShaderInstructionsExecuted = 65535; c->MaxVertexShader30InstructionSlots = c->MaxPixelShader30InstructionSlots = 512; c->VertexTextureFilterCaps = 0;
    return S_OK;
}

/* Tabellen fuellen */
static int tabellen_fertig;
#define FILL(vt, T) do { void** p = (void**)&(vt); size_t n = sizeof(T) / sizeof(void*); for (size_t i = 0; i < n; i++) if (!p[i]) p[i] = (void*)stub_ni; } while (0)
static void tabellen(void) {
    if (tabellen_fertig) return; tabellen_fertig = 1;
    #define S(vt, m, f) ((vt).m = (void*)(f))
    IDirect3D9Vtbl* v = (IDirect3D9Vtbl*)&d3dvt; S(*v, QueryInterface, qi_ok); S(*v, AddRef, d3_addref); S(*v, Release, d3_release); S(*v, RegisterSoftwareDevice, d3_regsw); S(*v, GetAdapterCount, d3_adaptercount); S(*v, GetAdapterIdentifier, d3_ident);
    S(*v, GetAdapterModeCount, d3_modecount); S(*v, EnumAdapterModes, d3_enummode); S(*v, GetAdapterDisplayMode, d3_curmode); S(*v, CheckDeviceType, d3_ok4); S(*v, CheckDeviceFormat, d3_checkfmt); S(*v, CheckDeviceMultiSampleType, d3_msaa);
    S(*v, CheckDepthStencilMatch, d3_ok4); S(*v, CheckDeviceFormatConversion, d3_ok4); S(*v, GetDeviceCaps, d3_getcaps); S(*v, GetAdapterMonitor, d3_monitor); S(*v, CreateDevice, d3_create); FILL(d3dvt, IDirect3D9Vtbl);
    IDirect3DDevice9Vtbl* d = (IDirect3DDevice9Vtbl*)&devvt;
    S(*d, QueryInterface, qi_ok); S(*d, AddRef, dv_addref); S(*d, Release, dv_release); S(*d, TestCooperativeLevel, dv_testcoop); S(*d, GetAvailableTextureMem, dv_availmem); S(*d, EvictManagedResources, dv_ok0); S(*d, GetDirect3D, dv_getd3d); S(*d, GetDeviceCaps, dv_getcaps);
    S(*d, GetDisplayMode, dv_getdisp); S(*d, GetCreationParameters, dv_getcreate); S(*d, Reset, dv_reset); S(*d, Present, dv_present); S(*d, GetBackBuffer, dv_getbb); S(*d, GetRasterStatus, dv_rasterstatus); S(*d, CreateTexture, dv_createtex);
    S(*d, CreateVertexBuffer, dv_createvb); S(*d, CreateIndexBuffer, dv_createib); S(*d, CreateRenderTarget, dv_creatert); S(*d, CreateDepthStencilSurface, dv_createds); S(*d, UpdateSurface, dv_updatesurf); S(*d, UpdateTexture, dv_updatetex);
    S(*d, GetRenderTargetData, dv_rtdata); S(*d, StretchRect, dv_stretch); S(*d, ColorFill, dv_colorfill); S(*d, CreateOffscreenPlainSurface, dv_createoff); S(*d, SetRenderTarget, dv_setrt); S(*d, GetRenderTarget, dv_getrt);
    S(*d, SetDepthStencilSurface, dv_setds); S(*d, GetDepthStencilSurface, dv_getds); S(*d, BeginScene, dv_begin); S(*d, EndScene, dv_end); S(*d, Clear, dv_clear); S(*d, SetTransform, dv_settr); S(*d, GetTransform, dv_gettr); S(*d, MultiplyTransform, dv_multr);
    S(*d, SetViewport, dv_setvp); S(*d, GetViewport, dv_getvp); S(*d, SetMaterial, dv_setmat); S(*d, GetMaterial, dv_getmat); S(*d, SetLight, dv_setlight); S(*d, GetLight, dv_getlight); S(*d, LightEnable, dv_lighten); S(*d, GetLightEnable, dv_getlighten);
    S(*d, SetRenderState, dv_setrs); S(*d, GetRenderState, dv_getrs); S(*d, GetTexture, dv_gettex); S(*d, SetTexture, dv_settex); S(*d, GetTextureStageState, dv_gettss); S(*d, SetTextureStageState, dv_settss); S(*d, GetSamplerState, dv_getsmp);
    S(*d, SetSamplerState, dv_setsmp); S(*d, ValidateDevice, dv_validate); S(*d, SetScissorRect, dv_setscissor); S(*d, GetScissorRect, dv_getscissor); S(*d, SetSoftwareVertexProcessing, dv_sw); S(*d, GetSoftwareVertexProcessing, dv_getsw);
    S(*d, GetNPatchMode, dv_getnp); S(*d, DrawPrimitive, dv_dp); S(*d, DrawIndexedPrimitive, dv_dip); S(*d, DrawPrimitiveUP, dv_dpup); S(*d, DrawIndexedPrimitiveUP, dv_dipup); S(*d, CreateVertexDeclaration, dv_createdecl);
    S(*d, SetVertexDeclaration, dv_setdecl); S(*d, GetVertexDeclaration, dv_getdecl); S(*d, SetFVF, dv_setfvf); S(*d, GetFVF, dv_getfvf); S(*d, CreateVertexShader, dv_createvs); S(*d, SetVertexShader, dv_setvs); S(*d, GetVertexShader, dv_getvs);
    S(*d, SetVertexShaderConstantF, dv_setvsf); S(*d, GetVertexShaderConstantF, dv_getvsf); S(*d, SetVertexShaderConstantI, dv_setvsi); S(*d, SetVertexShaderConstantB, dv_setvsb); S(*d, SetStreamSource, dv_setstream); S(*d, GetStreamSource, dv_getstream);
    S(*d, SetStreamSourceFreq, dv_streamfreq); S(*d, SetIndices, dv_setindices); S(*d, GetIndices, dv_getindices); S(*d, CreatePixelShader, dv_createps); S(*d, SetPixelShader, dv_setps); S(*d, GetPixelShader, dv_getps);
    S(*d, SetPixelShaderConstantF, dv_setpsf); S(*d, GetPixelShaderConstantF, dv_getpsf); S(*d, SetPixelShaderConstantI, dv_setpsi); S(*d, SetPixelShaderConstantB, dv_setpsb); FILL(devvt, IDirect3DDevice9Vtbl);
    IDirect3DSurface9Vtbl* s = (IDirect3DSurface9Vtbl*)&survt; S(*s, QueryInterface, qi_ok); S(*s, AddRef, su_addref); S(*s, Release, su_release); S(*s, GetDevice, su_getdev); S(*s, SetPrivateData, su_ok); S(*s, FreePrivateData, su_ok); S(*s, SetPriority, su_zero); S(*s, GetPriority, su_zero);
    S(*s, PreLoad, su_zero); S(*s, GetContainer, su_container); S(*s, GetDesc, su_desc); S(*s, LockRect, su_lock); S(*s, UnlockRect, su_unlock); S(*s, GetDC, su_getdc); S(*s, ReleaseDC, su_relDC); FILL(survt, IDirect3DSurface9Vtbl);
    IDirect3DTexture9Vtbl* t = (IDirect3DTexture9Vtbl*)&texvt; S(*t, QueryInterface, qi_ok); S(*t, AddRef, tx_addref); S(*t, Release, tx_release); S(*t, GetDevice, tx_getdev); S(*t, SetPrivateData, tx_setpriv); S(*t, FreePrivateData, tx_setpriv);
    S(*t, SetPriority, su_zero); S(*t, GetPriority, su_zero); S(*t, PreLoad, su_zero); S(*t, GetType, tx_type); S(*t, SetLOD, tx_setlod); S(*t, GetLOD, tx_getlod); S(*t, GetLevelCount, tx_getlevelcount); S(*t, SetAutoGenFilterType, tx_setpriv);
    S(*t, GetAutoGenFilterType, su_zero); S(*t, GenerateMipSubLevels, su_zero); S(*t, GetLevelDesc, tx_getdesc); S(*t, GetSurfaceLevel, tx_getsurf); S(*t, LockRect, tx_lock); S(*t, UnlockRect, tx_unlock); S(*t, AddDirtyRect, tx_dirty); FILL(texvt, IDirect3DTexture9Vtbl);
    IDirect3DVertexBuffer9Vtbl* b = (IDirect3DVertexBuffer9Vtbl*)&vbvt; S(*b, QueryInterface, qi_ok); S(*b, AddRef, vb_addref); S(*b, Release, vb_release); S(*b, GetDevice, vb_getdev); S(*b, SetPrivateData, su_ok); S(*b, FreePrivateData, su_ok); S(*b, SetPriority, su_zero); S(*b, GetPriority, su_zero);
    S(*b, PreLoad, su_zero); S(*b, GetType, vb_type); S(*b, Lock, vb_lock); S(*b, Unlock, vb_unlock); S(*b, GetDesc, vb_desc); FILL(vbvt, IDirect3DVertexBuffer9Vtbl);
    IDirect3DIndexBuffer9Vtbl* i = (IDirect3DIndexBuffer9Vtbl*)&ibvt; S(*i, QueryInterface, qi_ok); S(*i, AddRef, ib_addref); S(*i, Release, ib_release); S(*i, GetDevice, vb_getdev); S(*i, SetPrivateData, su_ok); S(*i, FreePrivateData, su_ok); S(*i, SetPriority, su_zero); S(*i, GetPriority, su_zero);
    S(*i, PreLoad, su_zero); S(*i, GetType, ib_type); S(*i, Lock, ib_lock); S(*i, Unlock, vb_unlock); S(*i, GetDesc, ib_desc); FILL(ibvt, IDirect3DIndexBuffer9Vtbl);
    IDirect3DVertexDeclaration9Vtbl* c = (IDirect3DVertexDeclaration9Vtbl*)&declvt; S(*c, QueryInterface, qi_ok); S(*c, AddRef, dc_addref); S(*c, Release, dc_release); S(*c, GetDevice, dc_getdev); S(*c, GetDeclaration, dc_getdecl); FILL(declvt, IDirect3DVertexDeclaration9Vtbl);
}
IDirect3D9* WINAPI w95_Direct3DCreate9(UINT sdk) { (void)sdk; tabellen(); struct d3d* d = calloc(1, sizeof *d); if (!d) return 0; d->vt = &d3dvt; d->ref = 1; return (IDirect3D9*)d; }

/* Zugriff fuer d3d9s.c */
const float* d3d9_constf(struct dev* d, int pix, int i) { static const float z[4] = { 0, 0, 0, 0 }; if (i < 0) return z; if (pix) return i < 224 ? d->psc[i] : z; return i < 256 ? d->vsc[i] : z; }
const int* d3d9_consti(struct dev* d, int pix, int i) { static const int z[4] = { 0, 0, 0, 0 }; if (i < 0 || i >= 16) return z; return pix ? d->psi[i] : d->vsi[i]; }
int d3d9_constb(struct dev* d, int pix, int i) { if (i < 0 || i >= 16) return 0; return pix ? d->psb[i] : d->vsb[i]; }
void* d3d9_prog(struct dev* d, int pix) { struct sh* s = pix ? d->ps : d->vs; return s ? s->prog : 0; }
void d3d9_setprog(void* sh, void* p) { ((struct sh*)sh)->prog = p; }
