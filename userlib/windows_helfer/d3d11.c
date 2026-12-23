/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
/* w95crt.dll, Direct3D 11 / DXGI: COM-Objekte (Fabrik, Adapter, Ausgabe, Swapchain, Geraet, Kontext, Ressourcen, Ansichten, Zustaende). */
#include "d3d11i.h"
#include <wchar.h>
int g_d3d11_ok = 1;
#define Z(p) memset((p), 0, sizeof *(p))
typedef struct obj OBJ;

/* ───── Hilfen ───── */
static void* mk(struct dev11* d, int kind, size_t sz, void** vt) { OBJ* o = calloc(1, sz); if (!o) return 0; o->vt = vt; o->ref = 1; o->d = d; o->kind = kind; return o; }
static ULONG WINAPI o_addref(OBJ* o) { return (ULONG)InterlockedIncrement(&o->ref); }
static void o_destroy(OBJ* o) {
    switch (o->kind) {
        case K_BUF: case K_TEX: res_free((struct res*)o); return;
        case K_VS: case K_PS: { struct shader* s = (struct shader*)o; dx_free(s->prog); break; }
        default: break;
    }
    free(o);
}
static ULONG WINAPI o_release(OBJ* o) { LONG r = InterlockedDecrement(&o->ref); if (r == 0) o_destroy(o); return (ULONG)r; }
#define REL(p) do { if (p) { o_release((OBJ*)(p)); (p) = 0; } } while (0)
static void bnd(void* slot, void* nv) { void** s = (void**)slot; if (nv) o_addref((OBJ*)nv); if (*s) o_release((OBJ*)*s); *s = nv; }
static int kind_ok(int kind, REFIID r) {
    if (IsEqualGUID(r, &IID_IUnknown) || IsEqualGUID(r, &IID_ID3D11DeviceChild)) return 1;
    switch (kind) {
        case K_BUF: return IsEqualGUID(r, &IID_ID3D11Resource) || IsEqualGUID(r, &IID_ID3D11Buffer);
        case K_TEX: return IsEqualGUID(r, &IID_ID3D11Resource) || IsEqualGUID(r, &IID_ID3D11Texture2D) || IsEqualGUID(r, &IID_ID3D11Texture1D) || IsEqualGUID(r, &IID_ID3D11Texture3D);
        case K_SRV: return IsEqualGUID(r, &IID_ID3D11View) || IsEqualGUID(r, &IID_ID3D11ShaderResourceView);
        case K_RTV: return IsEqualGUID(r, &IID_ID3D11View) || IsEqualGUID(r, &IID_ID3D11RenderTargetView);
        case K_DSV: return IsEqualGUID(r, &IID_ID3D11View) || IsEqualGUID(r, &IID_ID3D11DepthStencilView);
        case K_LAYOUT: return IsEqualGUID(r, &IID_ID3D11InputLayout);
        case K_VS: return IsEqualGUID(r, &IID_ID3D11VertexShader); case K_PS: return IsEqualGUID(r, &IID_ID3D11PixelShader);
        case K_BLEND: return IsEqualGUID(r, &IID_ID3D11BlendState); case K_DSS: return IsEqualGUID(r, &IID_ID3D11DepthStencilState); case K_RAST: return IsEqualGUID(r, &IID_ID3D11RasterizerState);
        case K_SAMP: return IsEqualGUID(r, &IID_ID3D11SamplerState); case K_QUERY: return IsEqualGUID(r, &IID_ID3D11Query) || IsEqualGUID(r, &IID_ID3D11Asynchronous) || IsEqualGUID(r, &IID_ID3D11Predicate);
        case K_CLASSLINK: return IsEqualGUID(r, &IID_ID3D11ClassLinkage);
    } return 0;
}
static HRESULT WINAPI o_qi(OBJ* o, REFIID r, void** out) { if (kind_ok(o->kind, r)) { *out = o; o_addref(o); return S_OK; } *out = 0; return E_NOINTERFACE; }
static void WINAPI o_getdev(OBJ* o, ID3D11Device** pp) { *pp = (ID3D11Device*)o->d; o_addref((OBJ*)o->d); }
static HRESULT WINAPI o_getpriv(OBJ* o, REFGUID g, UINT* n, void* d) { (void)o; (void)g; (void)d; *n = 0; return 0x887A0002; }
static HRESULT WINAPI o_setpriv(OBJ* o, REFGUID g, UINT n, const void* d) { (void)o; (void)g; (void)n; (void)d; return S_OK; }
static HRESULT WINAPI o_setprivi(OBJ* o, REFGUID g, const IUnknown* d) { (void)o; (void)g; (void)d; return S_OK; }
static HRESULT WINAPI ni(void) { return E_NOTIMPL; }
#define BASE o_qi, o_addref, o_release, o_getdev, o_getpriv, o_setpriv, o_setprivi
static void WINAPI res_gettype(struct res* r, D3D11_RESOURCE_DIMENSION* d) { *d = r->dim == 1 ? D3D11_RESOURCE_DIMENSION_BUFFER : r->dim == 3 ? D3D11_RESOURCE_DIMENSION_TEXTURE3D : r->is1d ? D3D11_RESOURCE_DIMENSION_TEXTURE1D : D3D11_RESOURCE_DIMENSION_TEXTURE2D; }
static void WINAPI res_setev(struct res* r, UINT p) { (void)r; (void)p; }
static UINT WINAPI res_getev(struct res* r) { (void)r; return 0; }
static void WINAPI buf_getdesc(struct res* r, D3D11_BUFFER_DESC* d) { Z(d); d->ByteWidth = (UINT)r->bytes; d->Usage = r->usage; d->BindFlags = r->bind; d->CPUAccessFlags = r->cpu; d->MiscFlags = r->misc; d->StructureByteStride = r->stride; }
static void WINAPI tex2_getdesc(struct res* r, D3D11_TEXTURE2D_DESC* d) { Z(d); d->Width = (UINT)r->w; d->Height = (UINT)r->h; d->MipLevels = (UINT)r->mips; d->ArraySize = (UINT)r->arr; d->Format = r->fmt; d->SampleDesc.Count = 1; d->Usage = r->usage; d->BindFlags = r->bind; d->CPUAccessFlags = r->cpu; d->MiscFlags = r->misc; }
static void WINAPI tex1_getdesc(struct res* r, D3D11_TEXTURE1D_DESC* d) { Z(d); d->Width = (UINT)r->w; d->MipLevels = (UINT)r->mips; d->ArraySize = (UINT)r->arr; d->Format = r->fmt; d->Usage = r->usage; d->BindFlags = r->bind; d->CPUAccessFlags = r->cpu; d->MiscFlags = r->misc; }
static void WINAPI tex3_getdesc(struct res* r, D3D11_TEXTURE3D_DESC* d) { Z(d); d->Width = (UINT)r->w; d->Height = (UINT)r->h; d->Depth = (UINT)r->dep; d->MipLevels = (UINT)r->mips; d->Format = r->fmt; d->Usage = r->usage; d->BindFlags = r->bind; d->CPUAccessFlags = r->cpu; d->MiscFlags = r->misc; }
static void* vt_buf[] = { BASE, (void*)res_gettype, (void*)res_setev, (void*)res_getev, (void*)buf_getdesc };
static void* vt_tex[] = { BASE, (void*)res_gettype, (void*)res_setev, (void*)res_getev, (void*)tex2_getdesc };
static void* vt_tex1[] = { BASE, (void*)res_gettype, (void*)res_setev, (void*)res_getev, (void*)tex1_getdesc };
static void* vt_tex3[] = { BASE, (void*)res_gettype, (void*)res_setev, (void*)res_getev, (void*)tex3_getdesc };
static void WINAPI view_getres(struct view* v, ID3D11Resource** pp) { *pp = (ID3D11Resource*)v->r; if (v->r) o_addref((OBJ*)v->r); }
static void WINAPI srv_getdesc(struct view* v, D3D11_SHADER_RESOURCE_VIEW_DESC* d) { Z(d); d->Format = v->fmt; d->ViewDimension = v->vdim; }
static void WINAPI rtv_getdesc(struct view* v, D3D11_RENDER_TARGET_VIEW_DESC* d) { Z(d); d->Format = v->fmt; d->ViewDimension = v->vdim; }
static void WINAPI dsv_getdesc(struct view* v, D3D11_DEPTH_STENCIL_VIEW_DESC* d) { Z(d); d->Format = v->fmt; d->ViewDimension = v->vdim; }
static void* vt_srv[] = { BASE, (void*)view_getres, (void*)srv_getdesc };
static void* vt_rtv[] = { BASE, (void*)view_getres, (void*)rtv_getdesc };
static void* vt_dsv[] = { BASE, (void*)view_getres, (void*)dsv_getdesc };
static void* vt_plain[] = { BASE };
static void WINAPI bs_getdesc(struct state_blend* s, D3D11_BLEND_DESC* d) { *d = s->d; }
static void WINAPI dss_getdesc(struct state_ds* s, D3D11_DEPTH_STENCIL_DESC* d) { *d = s->d; }
static void WINAPI rs_getdesc(struct state_rast* s, D3D11_RASTERIZER_DESC* d) { *d = s->d; }
static void WINAPI ss_getdesc(struct state_samp* s, D3D11_SAMPLER_DESC* d) { *d = s->d; }
static void* vt_bs[] = { BASE, (void*)bs_getdesc }; static void* vt_dss[] = { BASE, (void*)dss_getdesc }; static void* vt_rs[] = { BASE, (void*)rs_getdesc }; static void* vt_ss[] = { BASE, (void*)ss_getdesc };
static UINT WINAPI q_getsize(struct query* q) { switch (q->d.Query) { case D3D11_QUERY_TIMESTAMP: return 8; case D3D11_QUERY_TIMESTAMP_DISJOINT: return sizeof(D3D11_QUERY_DATA_TIMESTAMP_DISJOINT); case D3D11_QUERY_OCCLUSION: return 8; case D3D11_QUERY_EVENT: case D3D11_QUERY_OCCLUSION_PREDICATE: return 4; default: return 8; } }
static void WINAPI q_getdesc(struct query* q, D3D11_QUERY_DESC* d) { *d = q->d; }
static void* vt_query[] = { BASE, (void*)q_getsize, (void*)q_getdesc };

/* ───── Formate ───── */
static int fmt_typed(int f) { switch (f) { case 1: return 2; case 5: return 6; case 9: return 11; case 15: return 16; case 19: return 20; case 23: return 24; case 27: return 28; case 33: return 35; case 39: return 41; case 44: return 45; case 48: return 49; case 53: return 56; case 60: return 61; case 90: return 87; case 92: return 88; case 70: return 71; case 73: return 74; case 76: return 77; case 79: return 80; case 82: return 83; } return f; }
static int fmt_depth_typed(int f) { switch (f) { case 39: return 40; case 44: return 45; case 53: return 55; case 19: return 20; } return f; }

/* ───── Geraet: Ressourcen ───── */
#define DV(self) ((struct dev11*)(self))
static HRESULT WINAPI dv_createbuffer(struct dev11* d, const D3D11_BUFFER_DESC* bd, const D3D11_SUBRESOURCE_DATA* init, ID3D11Buffer** pp) {
    if (!bd || bd->ByteWidth == 0) return E_INVALIDARG; if (!pp) return S_FALSE; struct res* r = res_new(d, 1, (int)bd->ByteWidth, 1, 1, 1, 1, 0, bd->BindFlags, 0); if (!r) return E_OUTOFMEMORY; r->o.vt = vt_buf; r->usage = bd->Usage; r->cpu = bd->CPUAccessFlags; r->misc = bd->MiscFlags; r->stride = bd->StructureByteStride;
    if (init && init->pSysMem) memcpy(r->mem, init->pSysMem, bd->ByteWidth); *pp = (ID3D11Buffer*)r; return S_OK;
}
static int mips_for(int w, int h, int d) { int n = 1; while (w > 1 || h > 1 || d > 1) { w = w > 1 ? w / 2 : 1; h = h > 1 ? h / 2 : 1; d = d > 1 ? d / 2 : 1; n++; } return n; }
static void init_subs(struct res* r, const D3D11_SUBRESOURCE_DATA* init) {
    if (!init) return; for (int i = 0; i < r->nsub; i++) { const D3D11_SUBRESOURCE_DATA* s = &init[i]; if (!s->pSysMem) continue; struct sub* S = &r->subs[i]; int rows = fmt_compressed(r->fmt) ? (S->h + 3) / 4 : S->h; UINT sp = s->SysMemPitch ? s->SysMemPitch : (UINT)S->pitch;
        for (int z = 0; z < S->dep; z++) for (int y = 0; y < rows; y++) memcpy(S->data + (size_t)z * S->slice + (size_t)y * S->pitch, (const uint8_t*)s->pSysMem + (size_t)z * s->SysMemSlicePitch + (size_t)y * sp, (size_t)S->pitch); }
}
static HRESULT WINAPI dv_createtex2d(struct dev11* d, const D3D11_TEXTURE2D_DESC* td, const D3D11_SUBRESOURCE_DATA* init, ID3D11Texture2D** pp) {
    if (!td || !td->Width || !td->Height || fmt_bits(td->Format) == 0) return E_INVALIDARG; if (!pp) return S_FALSE; int cube = (td->MiscFlags & D3D11_RESOURCE_MISC_TEXTURECUBE) != 0; int mips = td->MipLevels ? (int)td->MipLevels : mips_for((int)td->Width, (int)td->Height, 1); int arr = td->ArraySize ? (int)td->ArraySize : 1;
    struct res* r = res_new(d, 2, (int)td->Width, (int)td->Height, 1, mips, arr, td->Format, td->BindFlags, cube); if (!r) return E_OUTOFMEMORY; r->o.vt = vt_tex; r->usage = td->Usage; r->cpu = td->CPUAccessFlags; r->misc = td->MiscFlags; init_subs(r, init); *pp = (ID3D11Texture2D*)r; return S_OK;
}
static HRESULT WINAPI dv_createtex1d(struct dev11* d, const D3D11_TEXTURE1D_DESC* td, const D3D11_SUBRESOURCE_DATA* init, ID3D11Texture1D** pp) {
    if (!td || !td->Width || fmt_bits(td->Format) == 0) return E_INVALIDARG; if (!pp) return S_FALSE; int mips = td->MipLevels ? (int)td->MipLevels : mips_for((int)td->Width, 1, 1); int arr = td->ArraySize ? (int)td->ArraySize : 1;
    struct res* r = res_new(d, 2, (int)td->Width, 1, 1, mips, arr, td->Format, td->BindFlags, 0); if (!r) return E_OUTOFMEMORY; r->is1d = 1; r->o.vt = vt_tex1; r->usage = td->Usage; r->cpu = td->CPUAccessFlags; r->misc = td->MiscFlags; init_subs(r, init); *pp = (ID3D11Texture1D*)r; return S_OK;
}
static HRESULT WINAPI dv_createtex3d(struct dev11* d, const D3D11_TEXTURE3D_DESC* td, const D3D11_SUBRESOURCE_DATA* init, ID3D11Texture3D** pp) {
    if (!td || !td->Width || !td->Height || !td->Depth || fmt_bits(td->Format) == 0) return E_INVALIDARG; if (!pp) return S_FALSE; int mips = td->MipLevels ? (int)td->MipLevels : mips_for((int)td->Width, (int)td->Height, (int)td->Depth);
    struct res* r = res_new(d, 3, (int)td->Width, (int)td->Height, (int)td->Depth, mips, 1, td->Format, td->BindFlags, 0); if (!r) return E_OUTOFMEMORY; r->o.vt = vt_tex3; r->usage = td->Usage; r->cpu = td->CPUAccessFlags; r->misc = td->MiscFlags; init_subs(r, init); *pp = (ID3D11Texture3D*)r; return S_OK;
}
static struct view* newview(struct dev11* d, int kind, void** vt, struct res* r) { struct view* v = mk(d, kind, sizeof *v, vt); if (!v) return 0; v->r = r; o_addref((OBJ*)r); return v; }
static HRESULT WINAPI dv_createsrv(struct dev11* d, struct res* r, const D3D11_SHADER_RESOURCE_VIEW_DESC* sd, ID3D11ShaderResourceView** pp) {
    if (!r) return E_INVALIDARG; if (!pp) return S_FALSE; struct view* v = newview(d, K_SRV, vt_srv, r); if (!v) return E_OUTOFMEMORY;
    int rf = r->fmt; v->fmt = (sd && sd->Format) ? sd->Format : fmt_typed(rf); if (!sd) { if (r->dim == 1) v->vdim = D3D11_SRV_DIMENSION_BUFFER; else if (r->dim == 3) v->vdim = D3D11_SRV_DIMENSION_TEXTURE3D; else if (r->cube) v->vdim = D3D11_SRV_DIMENSION_TEXTURECUBE; else if (r->arr > 1) v->vdim = r->is1d ? D3D11_SRV_DIMENSION_TEXTURE1DARRAY : D3D11_SRV_DIMENSION_TEXTURE2DARRAY; else v->vdim = r->is1d ? D3D11_SRV_DIMENSION_TEXTURE1D : D3D11_SRV_DIMENSION_TEXTURE2D; v->nmip = r->mips; v->nslice = r->arr; }
    else { v->vdim = sd->ViewDimension; switch (sd->ViewDimension) {
            case D3D11_SRV_DIMENSION_BUFFER: case D3D11_SRV_DIMENSION_BUFFEREX: v->first = (int)sd->Buffer.FirstElement; v->num = (int)sd->Buffer.NumElements; break;
            case D3D11_SRV_DIMENSION_TEXTURE1D: case D3D11_SRV_DIMENSION_TEXTURE2D: case D3D11_SRV_DIMENSION_TEXTURE3D: v->mip0 = (int)sd->Texture2D.MostDetailedMip; v->nmip = (int)sd->Texture2D.MipLevels; v->nslice = 1; break;
            case D3D11_SRV_DIMENSION_TEXTURECUBE: v->mip0 = (int)sd->TextureCube.MostDetailedMip; v->nmip = (int)sd->TextureCube.MipLevels; v->nslice = 6; v->cube = 1; break;
            case D3D11_SRV_DIMENSION_TEXTURECUBEARRAY: v->mip0 = (int)sd->TextureCubeArray.MostDetailedMip; v->nmip = (int)sd->TextureCubeArray.MipLevels; v->slice0 = (int)sd->TextureCubeArray.First2DArrayFace; v->nslice = (int)sd->TextureCubeArray.NumCubes * 6; v->cube = 1; break;
            case D3D11_SRV_DIMENSION_TEXTURE1DARRAY: case D3D11_SRV_DIMENSION_TEXTURE2DARRAY: v->mip0 = (int)sd->Texture2DArray.MostDetailedMip; v->nmip = (int)sd->Texture2DArray.MipLevels; v->slice0 = (int)sd->Texture2DArray.FirstArraySlice; v->nslice = (int)sd->Texture2DArray.ArraySize; break;
            default: v->nmip = r->mips; v->nslice = 1; break; }
        if (v->nmip == -1 || v->nmip == 0 || (UINT)v->nmip > 100) v->nmip = r->mips - v->mip0; if (v->nslice == -1 || v->nslice == 0 || (UINT)v->nslice > 100000) v->nslice = r->arr - v->slice0; }
    if (v->nmip <= 0 && r->dim != 1) v->nmip = r->mips; if (!v->fmt) v->fmt = r->fmt; *pp = (ID3D11ShaderResourceView*)v; return S_OK;
}
static HRESULT WINAPI dv_creatertv(struct dev11* d, struct res* r, const D3D11_RENDER_TARGET_VIEW_DESC* rd, ID3D11RenderTargetView** pp) {
    if (!r) return E_INVALIDARG; if (!pp) return S_FALSE; struct view* v = newview(d, K_RTV, vt_rtv, r); if (!v) return E_OUTOFMEMORY; v->fmt = (rd && rd->Format) ? rd->Format : fmt_typed(r->fmt); v->nslice = 1; v->nmip = 1;
    if (rd) { v->vdim = rd->ViewDimension; switch (rd->ViewDimension) { case D3D11_RTV_DIMENSION_TEXTURE1D: case D3D11_RTV_DIMENSION_TEXTURE2D: v->mip0 = (int)rd->Texture2D.MipSlice; break;
            case D3D11_RTV_DIMENSION_TEXTURE1DARRAY: case D3D11_RTV_DIMENSION_TEXTURE2DARRAY: v->mip0 = (int)rd->Texture2DArray.MipSlice; v->slice0 = (int)rd->Texture2DArray.FirstArraySlice; v->nslice = (int)rd->Texture2DArray.ArraySize; if (v->nslice == -1 || v->nslice == 0 || (UINT)v->nslice > 100000) v->nslice = r->arr - v->slice0; break;
            case D3D11_RTV_DIMENSION_TEXTURE3D: v->mip0 = (int)rd->Texture3D.MipSlice; break; default: break; } }
    *pp = (ID3D11RenderTargetView*)v; return S_OK;
}
static HRESULT WINAPI dv_createdsv(struct dev11* d, struct res* r, const D3D11_DEPTH_STENCIL_VIEW_DESC* dd, ID3D11DepthStencilView** pp) {
    if (!r) return E_INVALIDARG; if (!pp) return S_FALSE; struct view* v = newview(d, K_DSV, vt_dsv, r); if (!v) return E_OUTOFMEMORY; v->fmt = (dd && dd->Format) ? dd->Format : fmt_depth_typed(r->fmt); v->nslice = 1; v->nmip = 1;
    if (dd) { v->vdim = dd->ViewDimension; if (dd->ViewDimension == D3D11_DSV_DIMENSION_TEXTURE2D || dd->ViewDimension == D3D11_DSV_DIMENSION_TEXTURE1D) v->mip0 = (int)dd->Texture2D.MipSlice; else if (dd->ViewDimension == D3D11_DSV_DIMENSION_TEXTURE2DARRAY || dd->ViewDimension == D3D11_DSV_DIMENSION_TEXTURE1DARRAY) { v->mip0 = (int)dd->Texture2DArray.MipSlice; v->slice0 = (int)dd->Texture2DArray.FirstArraySlice; v->nslice = (int)dd->Texture2DArray.ArraySize; if (v->nslice == -1 || (UINT)v->nslice > 100000) v->nslice = r->arr - v->slice0; } v->flags = (int)dd->Flags; }
    *pp = (ID3D11DepthStencilView*)v; return S_OK;
}
static HRESULT WINAPI dv_createlayout(struct dev11* d, const D3D11_INPUT_ELEMENT_DESC* el, UINT n, const void* code, SIZE_T len, ID3D11InputLayout** pp) {
    (void)code; (void)len; if (!el || n == 0 || n > 32) return E_INVALIDARG; if (!pp) return S_FALSE; struct layout* L = mk(d, K_LAYOUT, sizeof *L, vt_plain); if (!L) return E_OUTOFMEMORY; L->n = (int)n; UINT slotoff[16] = { 0 };
    for (UINT i = 0; i < n; i++) { L->el[i] = el[i]; int k = 0; const char* s = el[i].SemanticName; while (s && s[k] && k < 31) { L->names[i][k] = s[k]; k++; } L->names[i][k] = 0; L->el[i].SemanticName = L->names[i]; UINT sl = el[i].InputSlot & 15;
        if (el[i].AlignedByteOffset == 0xFFFFFFFFu) L->el[i].AlignedByteOffset = slotoff[sl]; slotoff[sl] = L->el[i].AlignedByteOffset + (UINT)(fmt_bits(el[i].Format) / 8); }
    *pp = (ID3D11InputLayout*)L; return S_OK;
}
static HRESULT mkshader(struct dev11* d, int kind, int type, const void* code, SIZE_T len, void** pp) {
    if (!code || !len) return E_INVALIDARG; struct dxprog* p = dx_parse(code, len); if (!p || p->type != type) { dx_free(p); return E_INVALIDARG; } if (!pp) { dx_free(p); return S_FALSE; }
    struct shader* s = mk(d, kind, sizeof *s, vt_plain); if (!s) { dx_free(p); return E_OUTOFMEMORY; } s->prog = p; *pp = s; return S_OK;
}
static HRESULT WINAPI dv_createvs(struct dev11* d, const void* c, SIZE_T n, ID3D11ClassLinkage* l, ID3D11VertexShader** pp) { (void)l; return mkshader(d, K_VS, 1, c, n, (void**)pp); }
static HRESULT WINAPI dv_createps(struct dev11* d, const void* c, SIZE_T n, ID3D11ClassLinkage* l, ID3D11PixelShader** pp) { (void)l; return mkshader(d, K_PS, 0, c, n, (void**)pp); }
static HRESULT WINAPI dv_createlink(struct dev11* d, ID3D11ClassLinkage** pp) { if (!pp) return S_FALSE; *pp = mk(d, K_CLASSLINK, sizeof(OBJ), vt_plain); return *pp ? S_OK : E_OUTOFMEMORY; }
static HRESULT WINAPI dv_createbs(struct dev11* d, const D3D11_BLEND_DESC* ds, ID3D11BlendState** pp) { if (!ds) return E_INVALIDARG; if (!pp) return S_FALSE; struct state_blend* s = mk(d, K_BLEND, sizeof *s, vt_bs); if (!s) return E_OUTOFMEMORY; s->d = *ds; *pp = (ID3D11BlendState*)s; return S_OK; }
static HRESULT WINAPI dv_createdss(struct dev11* d, const D3D11_DEPTH_STENCIL_DESC* ds, ID3D11DepthStencilState** pp) { if (!ds) return E_INVALIDARG; if (!pp) return S_FALSE; struct state_ds* s = mk(d, K_DSS, sizeof *s, vt_dss); if (!s) return E_OUTOFMEMORY; s->d = *ds; *pp = (ID3D11DepthStencilState*)s; return S_OK; }
static HRESULT WINAPI dv_creaters(struct dev11* d, const D3D11_RASTERIZER_DESC* ds, ID3D11RasterizerState** pp) { if (!ds) return E_INVALIDARG; if (!pp) return S_FALSE; struct state_rast* s = mk(d, K_RAST, sizeof *s, vt_rs); if (!s) return E_OUTOFMEMORY; s->d = *ds; *pp = (ID3D11RasterizerState*)s; return S_OK; }
static HRESULT WINAPI dv_createss(struct dev11* d, const D3D11_SAMPLER_DESC* ds, ID3D11SamplerState** pp) { if (!ds) return E_INVALIDARG; if (!pp) return S_FALSE; struct state_samp* s = mk(d, K_SAMP, sizeof *s, vt_ss); if (!s) return E_OUTOFMEMORY; s->d = *ds; *pp = (ID3D11SamplerState*)s; return S_OK; }
static HRESULT WINAPI dv_createquery(struct dev11* d, const D3D11_QUERY_DESC* qd, ID3D11Query** pp) { if (!qd) return E_INVALIDARG; if (!pp) return S_FALSE; struct query* q = mk(d, K_QUERY, sizeof *q, vt_query); if (!q) return E_OUTOFMEMORY; q->d = *qd; *pp = (ID3D11Query*)q; return S_OK; }
static HRESULT WINAPI dv_createpred(struct dev11* d, const D3D11_QUERY_DESC* qd, ID3D11Predicate** pp) { return dv_createquery(d, qd, (ID3D11Query**)pp); }
static HRESULT WINAPI dv_checkfmt(struct dev11* d, DXGI_FORMAT f, UINT* o) { (void)d; if (fmt_bits(f) == 0) { *o = 0; return E_FAIL; }
    if (fmt_is_depth(f) || f == 39 || f == 44 || f == 53 || f == 19) *o = 0x20 | 0x10 | 0x100 | 0x200 | 0x1000 | 0x10000 | 0x400 | 0x800000; else if (fmt_compressed(f)) *o = 0x20 | 0x80 | 0x100 | 0x200 | 0x1000 | 0x800000 | 0x40 | 0x10; else *o = 0x1 | 0x2 | 0x10 | 0x20 | 0x40 | 0x80 | 0x100 | 0x200 | 0x1000 | 0x2000 | 0x4000 | 0x8000 | 0x20000 | 0x80000 | 0x800000; return S_OK; }
static HRESULT WINAPI dv_checkms(struct dev11* d, DXGI_FORMAT f, UINT c, UINT* q) { (void)d; (void)f; *q = c == 1 ? 1 : 0; return S_OK; }
static HRESULT WINAPI dv_checkfeat(struct dev11* d, D3D11_FEATURE f, void* data, UINT n) { (void)d; if (f == D3D11_FEATURE_FORMAT_SUPPORT) { D3D11_FEATURE_DATA_FORMAT_SUPPORT* fs = data; return dv_checkfmt(d, fs->InFormat, &fs->OutFormatSupport); } if (data) memset(data, 0, n); return S_OK; }
static HRESULT WINAPI dv_nil(void) { return S_OK; }
static D3D_FEATURE_LEVEL WINAPI dv_getlevel(struct dev11* d) { return (D3D_FEATURE_LEVEL)d->level; }
static UINT WINAPI dv_getflags(struct dev11* d) { return d->flags; }
static void WINAPI dv_getimm(struct dev11* d, ID3D11DeviceContext** pp) { *pp = (ID3D11DeviceContext*)&d->ctx; o_addref((OBJ*)&d->ctx); }
static HRESULT WINAPI dv_getdevpriv(struct dev11* d, REFGUID g, UINT* n, void* p) { (void)d; (void)g; (void)p; *n = 0; return 0x887A0002; }
static HRESULT WINAPI dv_setdevpriv(struct dev11* d, REFGUID g, UINT n, const void* p) { (void)d; (void)g; (void)n; (void)p; return S_OK; }
extern void** dxgi_device_of(struct dev11* d);
static HRESULT WINAPI dv_qi(struct dev11* d, REFIID r, void** out) {
    if (IsEqualGUID(r, &IID_IUnknown) || IsEqualGUID(r, &IID_ID3D11Device)) { *out = d; o_addref((OBJ*)d); return S_OK; }
    if (IsEqualGUID(r, &IID_IDXGIDevice) || IsEqualGUID(r, &IID_IDXGIDevice1) || IsEqualGUID(r, &IID_IDXGIObject)) { *out = &d->dxgi; o_addref((OBJ*)d); return S_OK; }
    *out = 0; return E_NOINTERFACE;
}
static ULONG WINAPI dv_addref(struct dev11* d) { return (ULONG)InterlockedIncrement(&d->o.ref); }
static ULONG WINAPI dv_release(struct dev11* d) { LONG r = InterlockedDecrement(&d->o.ref); return (ULONG)(r < 0 ? 0 : r); }

/* ───── Kontext ───── */
#define CT(self) ((struct ctx*)(self))
static int stage_of(int s) { return s; }
static void WINAPI cx_setcb(struct ctx* c, int st, UINT s0, UINT n, ID3D11Buffer* const* b) { for (UINT i = 0; i < n && s0 + i < 14; i++) { bnd(&c->cb[st][s0 + i].b, b ? b[i] : 0); c->cb[st][s0 + i].first = 0; } }
static void WINAPI cx_vscb(struct ctx* c, UINT s0, UINT n, ID3D11Buffer* const* b) { cx_setcb(c, 0, s0, n, b); }
static void WINAPI cx_pscb(struct ctx* c, UINT s0, UINT n, ID3D11Buffer* const* b) { cx_setcb(c, 1, s0, n, b); }
static void WINAPI cx_gscb(struct ctx* c, UINT s0, UINT n, ID3D11Buffer* const* b) { cx_setcb(c, 2, s0, n, b); }
static void setsrv(struct ctx* c, int st, UINT s0, UINT n, ID3D11ShaderResourceView* const* v) { for (UINT i = 0; i < n && s0 + i < 128; i++) bnd(&c->srv[st][s0 + i], v ? v[i] : 0); }
static void WINAPI cx_vssrv(struct ctx* c, UINT s0, UINT n, ID3D11ShaderResourceView* const* v) { setsrv(c, 0, s0, n, v); }
static void WINAPI cx_pssrv(struct ctx* c, UINT s0, UINT n, ID3D11ShaderResourceView* const* v) { setsrv(c, 1, s0, n, v); }
static void WINAPI cx_gssrv(struct ctx* c, UINT s0, UINT n, ID3D11ShaderResourceView* const* v) { setsrv(c, 2, s0, n, v); }
static void setsmp(struct ctx* c, int st, UINT s0, UINT n, ID3D11SamplerState* const* v) { for (UINT i = 0; i < n && s0 + i < 16; i++) bnd(&c->smp[st][s0 + i], v ? v[i] : 0); }
static void WINAPI cx_vssmp(struct ctx* c, UINT s0, UINT n, ID3D11SamplerState* const* v) { setsmp(c, 0, s0, n, v); }
static void WINAPI cx_pssmp(struct ctx* c, UINT s0, UINT n, ID3D11SamplerState* const* v) { setsmp(c, 1, s0, n, v); }
static void WINAPI cx_gssmp(struct ctx* c, UINT s0, UINT n, ID3D11SamplerState* const* v) { setsmp(c, 2, s0, n, v); }
static void WINAPI cx_vsset(struct ctx* c, ID3D11VertexShader* s, ID3D11ClassInstance* const* ci, UINT n) { (void)ci; (void)n; bnd(&c->sh[0], s); }
static void WINAPI cx_psset(struct ctx* c, ID3D11PixelShader* s, ID3D11ClassInstance* const* ci, UINT n) { (void)ci; (void)n; bnd(&c->sh[1], s); }
static void WINAPI cx_gsset(struct ctx* c, ID3D11GeometryShader* s, ID3D11ClassInstance* const* ci, UINT n) { (void)ci; (void)n; (void)s; (void)c; }
static void WINAPI cx_drawidx(struct ctx* c, UINT n, UINT s, INT b) { ctx_draw(c, 1, n, s, b, 1, 0); }
static void WINAPI cx_draw(struct ctx* c, UINT n, UINT s) { ctx_draw(c, 0, n, s, 0, 1, 0); }
static void WINAPI cx_drawidxi(struct ctx* c, UINT n, UINT ni, UINT s, INT b, UINT fi) { ctx_draw(c, 1, n, s, b, ni, fi); }
static void WINAPI cx_drawi(struct ctx* c, UINT n, UINT ni, UINT s, UINT fi) { ctx_draw(c, 0, n, s, 0, ni, fi); }
static HRESULT WINAPI cx_map(struct ctx* c, ID3D11Resource* rr, UINT sub, D3D11_MAP mt, UINT fl, D3D11_MAPPED_SUBRESOURCE* m) {
    (void)c; (void)mt; (void)fl; struct res* r = (struct res*)rr; if (!r || !m) return E_INVALIDARG; if (r->dim == 1) { m->pData = r->mem; m->RowPitch = m->DepthPitch = (UINT)r->bytes; return S_OK; }
    if ((int)sub >= r->nsub) return E_INVALIDARG; struct sub* s = &r->subs[sub]; free(s->dec); s->dec = 0; m->pData = s->data; m->RowPitch = (UINT)s->pitch; m->DepthPitch = (UINT)s->slice; return S_OK;
}
static void WINAPI cx_unmap(struct ctx* c, ID3D11Resource* rr, UINT sub) { (void)c; struct res* r = (struct res*)rr; if (r && r->dim != 1 && (int)sub < r->nsub) { free(r->subs[sub].dec); r->subs[sub].dec = 0; } }
static void WINAPI cx_setlayout(struct ctx* c, ID3D11InputLayout* l) { bnd(&c->il, l); }
static void WINAPI cx_setvb(struct ctx* c, UINT s0, UINT n, ID3D11Buffer* const* b, const UINT* st, const UINT* off) { for (UINT i = 0; i < n && s0 + i < 16; i++) { bnd(&c->vb[s0 + i], b ? b[i] : 0); c->vstride[s0 + i] = st ? st[i] : 0; c->voff[s0 + i] = off ? off[i] : 0; } }
static void WINAPI cx_setib(struct ctx* c, ID3D11Buffer* b, DXGI_FORMAT f, UINT off) { bnd(&c->ib, b); c->ibfmt = f; c->iboff = off; }
static void WINAPI cx_settopo(struct ctx* c, D3D11_PRIMITIVE_TOPOLOGY t) { c->topo = (int)t; }
static void WINAPI cx_nop(void) { }
static void WINAPI cx_setrt(struct ctx* c, UINT n, ID3D11RenderTargetView* const* r, ID3D11DepthStencilView* d) { for (UINT i = 0; i < 8; i++) bnd(&c->rtv[i], (i < n && r) ? r[i] : 0); bnd(&c->dsv, d); }
static void WINAPI cx_setrtuav(struct ctx* c, UINT n, ID3D11RenderTargetView* const* r, ID3D11DepthStencilView* d, UINT us, UINT nu, ID3D11UnorderedAccessView* const* u, const UINT* ic) { (void)us; (void)nu; (void)u; (void)ic; if (n != 0xFFFFFFFFu) cx_setrt(c, n, r, d); }
static void WINAPI cx_setbs(struct ctx* c, ID3D11BlendState* b, const FLOAT* f, UINT m) { bnd(&c->bs, b); if (f) memcpy(c->bfactor, f, 16); else c->bfactor[0] = c->bfactor[1] = c->bfactor[2] = c->bfactor[3] = 1; c->smask = m; }
static void WINAPI cx_setdss(struct ctx* c, ID3D11DepthStencilState* s, UINT ref) { bnd(&c->dss, s); c->sref = ref; }
static void WINAPI cx_setrs(struct ctx* c, ID3D11RasterizerState* s) { bnd(&c->rs, s); }
static void WINAPI cx_setvp(struct ctx* c, UINT n, const D3D11_VIEWPORT* v) { if (n > 16) n = 16; for (UINT i = 0; i < n; i++) c->vp[i] = v[i]; c->nvp = (int)n; }
static void WINAPI cx_setsc(struct ctx* c, UINT n, const D3D11_RECT* r) { if (n > 16) n = 16; for (UINT i = 0; i < n; i++) c->sc[i] = r[i]; c->nsc = (int)n; }
static void WINAPI cx_begin(struct ctx* c, ID3D11Asynchronous* a) { (void)c; (void)a; }
static void WINAPI cx_end(struct ctx* c, ID3D11Asynchronous* a) { (void)c; struct query* q = (struct query*)a; if (q && q->o.kind == K_QUERY) q->val = (UINT64)GetTickCount() * 1000; }
static HRESULT WINAPI cx_getdata(struct ctx* c, ID3D11Asynchronous* a, void* data, UINT sz, UINT fl) { (void)c; (void)fl; struct query* q = (struct query*)a; if (!data || !q) return S_OK; memset(data, 0, sz);
    if (q->d.Query == D3D11_QUERY_TIMESTAMP_DISJOINT && sz >= sizeof(D3D11_QUERY_DATA_TIMESTAMP_DISJOINT)) { D3D11_QUERY_DATA_TIMESTAMP_DISJOINT* t = data; t->Frequency = 1000000; t->Disjoint = FALSE; } else if (q->d.Query == D3D11_QUERY_TIMESTAMP && sz >= 8) *(UINT64*)data = q->val; else if (q->d.Query == D3D11_QUERY_EVENT && sz >= 4) *(BOOL*)data = TRUE; else if (q->d.Query == D3D11_QUERY_OCCLUSION && sz >= 8) *(UINT64*)data = 1; return S_OK; }
static void WINAPI cx_setpred(struct ctx* c, ID3D11Predicate* p, BOOL v) { (void)c; (void)p; (void)v; }
static void WINAPI cx_copysub(struct ctx* c, ID3D11Resource* d, UINT ds, UINT dx, UINT dy, UINT dz, ID3D11Resource* s, UINT ss, const D3D11_BOX* b) { (void)c; ctx_copy((struct res*)d, ds, dx, dy, dz, (struct res*)s, ss, b); }
static void WINAPI cx_copyres(struct ctx* c, ID3D11Resource* d, ID3D11Resource* s) { (void)c; struct res* D = (struct res*)d; struct res* S = (struct res*)s; if (!D || !S) return; if (D->dim == 1) { ctx_copy(D, 0, 0, 0, 0, S, 0, 0); return; } int n = D->nsub < S->nsub ? D->nsub : S->nsub; for (int i = 0; i < n; i++) ctx_copy(D, (UINT)i, 0, 0, 0, S, (UINT)i, 0); }
static void WINAPI cx_updatesub(struct ctx* c, ID3D11Resource* rr, UINT sub, const D3D11_BOX* box, const void* data, UINT rp, UINT dp) {
    (void)c; struct res* r = (struct res*)rr; if (!r || !data) return; if (r->dim == 1) { size_t o = box ? box->left : 0, n = box ? (size_t)(box->right - box->left) : r->bytes; if (o + n > r->bytes) return; memcpy(r->mem + o, data, n); return; }
    if ((int)sub >= r->nsub) return; struct sub* s = &r->subs[sub]; int comp = fmt_compressed(r->fmt), bw = comp ? 4 : 1, bs = comp ? fmt_blockbytes(r->fmt) : fmt_bits(r->fmt) / 8; int l = box ? (int)box->left : 0, t = box ? (int)box->top : 0, f = box ? (int)box->front : 0, rg = box ? (int)box->right : s->w, bt = box ? (int)box->bottom : s->h, bk = box ? (int)box->back : s->dep;
    if (!rp) rp = (UINT)s->pitch; for (int z = f; z < bk; z++) for (int y = t; y < bt; y += bw) { size_t n = (size_t)((rg - l + bw - 1) / bw) * bs; size_t dof = (size_t)z * s->slice + (size_t)(y / bw) * s->pitch + (size_t)(l / bw) * bs; if (dof + n > (size_t)s->slice * s->dep) continue; memcpy(s->data + dof, (const uint8_t*)data + (size_t)(z - f) * dp + (size_t)((y - t) / bw) * rp, n); }
    free(s->dec); s->dec = 0;
}
static void WINAPI cx_clearrtv(struct ctx* c, ID3D11RenderTargetView* v, const FLOAT col[4]) { (void)c; ctx_clear_rtv((struct view*)v, col); }
static void WINAPI cx_cleardsv(struct ctx* c, ID3D11DepthStencilView* v, UINT fl, FLOAT z, UINT8 st) { (void)c; ctx_clear_dsv((struct view*)v, fl, z, st); }
static void WINAPI cx_genmips(struct ctx* c, ID3D11ShaderResourceView* v) { (void)c; ctx_genmips((struct view*)v); }
static void WINAPI cx_resolve(struct ctx* c, ID3D11Resource* d, UINT ds, ID3D11Resource* s, UINT ss, DXGI_FORMAT f) { (void)f; ctx_copy((struct res*)d, ds, 0, 0, 0, (struct res*)s, ss, 0); (void)c; }
static void WINAPI cx_clearstate(struct ctx* c) { for (int i = 0; i < 16; i++) { REL(c->vb[i]); } REL(c->ib); REL(c->il); for (int s = 0; s < 3; s++) { REL(c->sh[s]); for (int i = 0; i < 14; i++) REL(c->cb[s][i].b); for (int i = 0; i < 128; i++) REL(c->srv[s][i]); for (int i = 0; i < 16; i++) REL(c->smp[s][i]); } for (int i = 0; i < 8; i++) REL(c->rtv[i]); REL(c->dsv); REL(c->bs); REL(c->dss); REL(c->rs); c->nvp = c->nsc = 0; c->topo = 0; }
static void WINAPI cx_flush(struct ctx* c) { (void)c; }
static D3D11_DEVICE_CONTEXT_TYPE WINAPI cx_gettype(struct ctx* c) { (void)c; return D3D11_DEVICE_CONTEXT_IMMEDIATE; }
static UINT WINAPI cx_getcflags(struct ctx* c) { (void)c; return 0; }
static HRESULT WINAPI cx_finish(struct ctx* c, BOOL r, ID3D11CommandList** pp) { (void)c; (void)r; (void)pp; return E_NOTIMPL; }
static void WINAPI cx_execcl(struct ctx* c, ID3D11CommandList* l, BOOL r) { (void)c; (void)l; (void)r; }
static void WINAPI cx_dispatch(struct ctx* c, UINT x, UINT y, UINT z) { (void)c; (void)x; (void)y; (void)z; }
/* Get-Aufrufe (Zustand sichern/wiederherstellen) */
static void geta(void** out, void* v) { *out = v; if (v) o_addref((OBJ*)v); }
static void WINAPI cx_getrt(struct ctx* c, UINT n, ID3D11RenderTargetView** r, ID3D11DepthStencilView** d) { for (UINT i = 0; i < n && r; i++) geta((void**)&r[i], i < 8 ? c->rtv[i] : 0); if (d) geta((void**)d, c->dsv); }
static void WINAPI cx_getrtuav(struct ctx* c, UINT n, ID3D11RenderTargetView** r, ID3D11DepthStencilView** d, UINT us, UINT nu, ID3D11UnorderedAccessView** u) { (void)us; for (UINT i = 0; i < nu && u; i++) u[i] = 0; cx_getrt(c, n, r, d); }
static void WINAPI cx_getbs(struct ctx* c, ID3D11BlendState** b, FLOAT* f, UINT* m) { geta((void**)b, c->bs); if (f) memcpy(f, c->bfactor, 16); if (m) *m = c->smask; }
static void WINAPI cx_getdss(struct ctx* c, ID3D11DepthStencilState** s, UINT* r) { geta((void**)s, c->dss); if (r) *r = c->sref; }
static void WINAPI cx_getrs(struct ctx* c, ID3D11RasterizerState** s) { geta((void**)s, c->rs); }
static void WINAPI cx_getvp(struct ctx* c, UINT* n, D3D11_VIEWPORT* v) { if (v) for (int i = 0; i < c->nvp && (UINT)i < *n; i++) v[i] = c->vp[i]; *n = (UINT)c->nvp; }
static void WINAPI cx_getsc(struct ctx* c, UINT* n, D3D11_RECT* r) { if (r) for (int i = 0; i < c->nsc && (UINT)i < *n; i++) r[i] = c->sc[i]; *n = (UINT)c->nsc; }
static void WINAPI cx_getlayout(struct ctx* c, ID3D11InputLayout** l) { geta((void**)l, c->il); }
static void WINAPI cx_gettopo(struct ctx* c, D3D11_PRIMITIVE_TOPOLOGY* t) { *t = (D3D11_PRIMITIVE_TOPOLOGY)c->topo; }
static void WINAPI cx_getvb(struct ctx* c, UINT s0, UINT n, ID3D11Buffer** b, UINT* st, UINT* off) { for (UINT i = 0; i < n && s0 + i < 16; i++) { if (b) geta((void**)&b[i], c->vb[s0 + i]); if (st) st[i] = c->vstride[s0 + i]; if (off) off[i] = c->voff[s0 + i]; } }
static void WINAPI cx_getib(struct ctx* c, ID3D11Buffer** b, DXGI_FORMAT* f, UINT* o) { geta((void**)b, c->ib); if (f) *f = c->ibfmt; if (o) *o = c->iboff; }
static void WINAPI cx_getvs(struct ctx* c, ID3D11VertexShader** s, ID3D11ClassInstance** ci, UINT* n) { geta((void**)s, c->sh[0]); if (n) *n = 0; (void)ci; }
static void WINAPI cx_getps(struct ctx* c, ID3D11PixelShader** s, ID3D11ClassInstance** ci, UINT* n) { geta((void**)s, c->sh[1]); if (n) *n = 0; (void)ci; }
static void WINAPI cx_getgs(struct ctx* c, ID3D11GeometryShader** s, ID3D11ClassInstance** ci, UINT* n) { (void)c; *s = 0; if (n) *n = 0; (void)ci; }
static void getcb(struct ctx* c, int st, UINT s0, UINT n, ID3D11Buffer** b) { for (UINT i = 0; i < n && s0 + i < 14; i++) geta((void**)&b[i], c->cb[st][s0 + i].b); }
static void WINAPI cx_getvscb(struct ctx* c, UINT s0, UINT n, ID3D11Buffer** b) { getcb(c, 0, s0, n, b); }
static void WINAPI cx_getpscb(struct ctx* c, UINT s0, UINT n, ID3D11Buffer** b) { getcb(c, 1, s0, n, b); }
static void WINAPI cx_getpssrv(struct ctx* c, UINT s0, UINT n, ID3D11ShaderResourceView** v) { for (UINT i = 0; i < n && s0 + i < 128; i++) geta((void**)&v[i], c->srv[1][s0 + i]); }
static void WINAPI cx_getvssrv(struct ctx* c, UINT s0, UINT n, ID3D11ShaderResourceView** v) { for (UINT i = 0; i < n && s0 + i < 128; i++) geta((void**)&v[i], c->srv[0][s0 + i]); }
static void WINAPI cx_getpssmp(struct ctx* c, UINT s0, UINT n, ID3D11SamplerState** v) { for (UINT i = 0; i < n && s0 + i < 16; i++) geta((void**)&v[i], c->smp[1][s0 + i]); }
static void WINAPI cx_getvssmp(struct ctx* c, UINT s0, UINT n, ID3D11SamplerState** v) { for (UINT i = 0; i < n && s0 + i < 16; i++) geta((void**)&v[i], c->smp[0][s0 + i]); }
static void WINAPI cx_getpred(struct ctx* c, ID3D11Predicate** p, BOOL* v) { (void)c; *p = 0; if (v) *v = FALSE; }
static HRESULT WINAPI cx_qi(struct ctx* c, REFIID r, void** out) { if (IsEqualGUID(r, &IID_IUnknown) || IsEqualGUID(r, &IID_ID3D11DeviceChild) || IsEqualGUID(r, &IID_ID3D11DeviceContext)) { *out = c; return S_OK; } *out = 0; return E_NOINTERFACE; }
static ULONG WINAPI cx_addref(struct ctx* c) { return (ULONG)InterlockedIncrement(&c->o.ref); }
static ULONG WINAPI cx_release(struct ctx* c) { LONG r = InterlockedDecrement(&c->o.ref); return (ULONG)(r < 0 ? 0 : r); }
static void WINAPI cx_getdevice(struct ctx* c, ID3D11Device** pp) { *pp = (ID3D11Device*)c->dv; o_addref((OBJ*)c->dv); }

static ID3D11DeviceContextVtbl cxvt; static ID3D11DeviceVtbl dvvt; static int tab_done;
#define S(vt, m, f) ((vt).m = (void*)(f))
static void d3d11_tabellen(void) {
    if (tab_done) return; tab_done = 1; ID3D11DeviceVtbl* d = &dvvt; ID3D11DeviceContextVtbl* c = &cxvt;
    S(*d, QueryInterface, dv_qi); S(*d, AddRef, dv_addref); S(*d, Release, dv_release); S(*d, CreateBuffer, dv_createbuffer); S(*d, CreateTexture1D, dv_createtex1d); S(*d, CreateTexture2D, dv_createtex2d); S(*d, CreateTexture3D, dv_createtex3d);
    S(*d, CreateShaderResourceView, dv_createsrv); S(*d, CreateRenderTargetView, dv_creatertv); S(*d, CreateDepthStencilView, dv_createdsv); S(*d, CreateInputLayout, dv_createlayout); S(*d, CreateVertexShader, dv_createvs); S(*d, CreatePixelShader, dv_createps);
    S(*d, CreateClassLinkage, dv_createlink); S(*d, CreateBlendState, dv_createbs); S(*d, CreateDepthStencilState, dv_createdss); S(*d, CreateRasterizerState, dv_creaters); S(*d, CreateSamplerState, dv_createss); S(*d, CreateQuery, dv_createquery); S(*d, CreatePredicate, dv_createpred);
    S(*d, CheckFormatSupport, dv_checkfmt); S(*d, CheckMultisampleQualityLevels, dv_checkms); S(*d, CheckFeatureSupport, dv_checkfeat); S(*d, GetPrivateData, dv_getdevpriv); S(*d, SetPrivateData, dv_setdevpriv); S(*d, SetPrivateDataInterface, dv_nil);
    S(*d, GetFeatureLevel, dv_getlevel); S(*d, GetCreationFlags, dv_getflags); S(*d, GetDeviceRemovedReason, dv_nil); S(*d, GetImmediateContext, dv_getimm); S(*d, SetExceptionMode, dv_nil); S(*d, GetExceptionMode, dv_getflags);
    { void** p = (void**)d; for (size_t i = 0; i < sizeof(*d) / sizeof(void*); i++) if (!p[i]) p[i] = (void*)ni; }
    S(*c, QueryInterface, cx_qi); S(*c, AddRef, cx_addref); S(*c, Release, cx_release); S(*c, GetDevice, cx_getdevice); S(*c, GetPrivateData, o_getpriv); S(*c, SetPrivateData, o_setpriv); S(*c, SetPrivateDataInterface, o_setprivi);
    S(*c, VSSetConstantBuffers, cx_vscb); S(*c, PSSetShaderResources, cx_pssrv); S(*c, PSSetShader, cx_psset); S(*c, PSSetSamplers, cx_pssmp); S(*c, VSSetShader, cx_vsset); S(*c, DrawIndexed, cx_drawidx); S(*c, Draw, cx_draw); S(*c, Map, cx_map); S(*c, Unmap, cx_unmap);
    S(*c, PSSetConstantBuffers, cx_pscb); S(*c, IASetInputLayout, cx_setlayout); S(*c, IASetVertexBuffers, cx_setvb); S(*c, IASetIndexBuffer, cx_setib); S(*c, DrawIndexedInstanced, cx_drawidxi); S(*c, DrawInstanced, cx_drawi); S(*c, GSSetConstantBuffers, cx_gscb); S(*c, GSSetShader, cx_gsset);
    S(*c, IASetPrimitiveTopology, cx_settopo); S(*c, VSSetShaderResources, cx_vssrv); S(*c, VSSetSamplers, cx_vssmp); S(*c, Begin, cx_begin); S(*c, End, cx_end); S(*c, GetData, cx_getdata); S(*c, SetPredication, cx_setpred); S(*c, GSSetShaderResources, cx_gssrv); S(*c, GSSetSamplers, cx_gssmp);
    S(*c, OMSetRenderTargets, cx_setrt); S(*c, OMSetRenderTargetsAndUnorderedAccessViews, cx_setrtuav); S(*c, OMSetBlendState, cx_setbs); S(*c, OMSetDepthStencilState, cx_setdss); S(*c, RSSetState, cx_setrs); S(*c, RSSetViewports, cx_setvp); S(*c, RSSetScissorRects, cx_setsc);
    S(*c, CopySubresourceRegion, cx_copysub); S(*c, CopyResource, cx_copyres); S(*c, UpdateSubresource, cx_updatesub); S(*c, ClearRenderTargetView, cx_clearrtv); S(*c, ClearDepthStencilView, cx_cleardsv); S(*c, GenerateMips, cx_genmips); S(*c, ResolveSubresource, cx_resolve);
    S(*c, ExecuteCommandList, cx_execcl); S(*c, Dispatch, cx_dispatch); S(*c, ClearState, cx_clearstate); S(*c, Flush, cx_flush); S(*c, GetType, cx_gettype); S(*c, GetContextFlags, cx_getcflags); S(*c, FinishCommandList, cx_finish);
    S(*c, OMGetRenderTargets, cx_getrt); S(*c, OMGetRenderTargetsAndUnorderedAccessViews, cx_getrtuav); S(*c, OMGetBlendState, cx_getbs); S(*c, OMGetDepthStencilState, cx_getdss); S(*c, RSGetState, cx_getrs); S(*c, RSGetViewports, cx_getvp); S(*c, RSGetScissorRects, cx_getsc);
    S(*c, IAGetInputLayout, cx_getlayout); S(*c, IAGetPrimitiveTopology, cx_gettopo); S(*c, IAGetVertexBuffers, cx_getvb); S(*c, IAGetIndexBuffer, cx_getib); S(*c, VSGetShader, cx_getvs); S(*c, PSGetShader, cx_getps); S(*c, GSGetShader, cx_getgs);
    S(*c, VSGetConstantBuffers, cx_getvscb); S(*c, PSGetConstantBuffers, cx_getpscb); S(*c, PSGetShaderResources, cx_getpssrv); S(*c, VSGetShaderResources, cx_getvssrv); S(*c, PSGetSamplers, cx_getpssmp); S(*c, VSGetSamplers, cx_getvssmp); S(*c, GetPredication, cx_getpred);
    { void** p = (void**)c; for (size_t i = 0; i < sizeof(*c) / sizeof(void*); i++) if (!p[i]) p[i] = (void*)cx_nop; }
}

/* ───── DXGI ───── */
struct dxo { void** vt; LONG ref; struct dev11* d; int kind; };
static ULONG WINAPI dxo_addref(void* o) { (void)o; return 2; }
static ULONG WINAPI dxo_release(void* o) { (void)o; return 1; }
static HRESULT WINAPI dxo_setpriv(void* o, REFGUID g, UINT n, const void* d) { (void)o; (void)g; (void)n; (void)d; return S_OK; }
static HRESULT WINAPI dxo_setprivi(void* o, REFGUID g, const IUnknown* d) { (void)o; (void)g; (void)d; return S_OK; }
static HRESULT WINAPI dxo_getpriv(void* o, REFGUID g, UINT* n, void* d) { (void)o; (void)g; (void)d; *n = 0; return 0x887A0002; }
static struct dxo g_factory, g_adapter, g_output; static void* fvt[40], *avt[20], *ovt[40];
static HRESULT WINAPI dxo_qi_any(void* o, REFIID r, void** out) {
    if (IsEqualGUID(r, &IID_IUnknown) || IsEqualGUID(r, &IID_IDXGIObject)) { *out = o; return S_OK; }
    struct dxo* x = o; if (x == &g_factory && (IsEqualGUID(r, &IID_IDXGIFactory) || IsEqualGUID(r, &IID_IDXGIFactory1) || IsEqualGUID(r, &IID_IDXGIFactory2))) { *out = o; return S_OK; }
    if (x == &g_adapter && (IsEqualGUID(r, &IID_IDXGIAdapter) || IsEqualGUID(r, &IID_IDXGIAdapter1))) { *out = o; return S_OK; }
    if (x == &g_output && IsEqualGUID(r, &IID_IDXGIOutput)) { *out = o; return S_OK; } *out = 0; return E_NOINTERFACE;
}
static HRESULT WINAPI dxo_getparent(void* o, REFIID r, void** out) { struct dxo* x = o; (void)r; if (x == &g_adapter) { *out = &g_factory; return S_OK; } if (x == &g_output) { *out = &g_adapter; return S_OK; } *out = 0; return E_NOINTERFACE; }
static HRESULT WINAPI fa_enum(void* f, UINT i, IDXGIAdapter** pp) { (void)f; if (i != 0) { *pp = 0; return 0x887A0002; } *pp = (IDXGIAdapter*)&g_adapter; return S_OK; }
static HRESULT WINAPI fa_assoc(void* f, HWND h, UINT fl) { (void)f; (void)h; (void)fl; return S_OK; }
static HRESULT WINAPI fa_getassoc(void* f, HWND* h) { (void)f; *h = 0; return S_OK; }
static HRESULT WINAPI fa_swsoft(void* f, HMODULE m, IDXGIAdapter** pp) { (void)f; (void)m; *pp = 0; return E_NOTIMPL; }
static BOOL WINAPI fa_iscur(void* f) { (void)f; return TRUE; }
static BOOL WINAPI fa_stereo(void* f) { (void)f; return FALSE; }
static HRESULT sc_create(struct dev11* d, HWND hw, const DXGI_SWAP_CHAIN_DESC* desc, void** pp);
static struct dev11* dev_of(IUnknown* u) { void* out = 0; if (!u) return 0; if (SUCCEEDED(u->lpVtbl->QueryInterface(u, &IID_ID3D11Device, &out)) && out) { ((IUnknown*)out)->lpVtbl->Release((IUnknown*)out); return (struct dev11*)out; } return 0; }
static HRESULT WINAPI fa_createsc(void* f, IUnknown* dev, DXGI_SWAP_CHAIN_DESC* desc, IDXGISwapChain** pp) { (void)f; struct dev11* d = dev_of(dev); if (!d || !desc) return DXGI_ERROR_INVALID_CALL; if (!pp) return S_FALSE; return sc_create(d, desc->OutputWindow, desc, (void**)pp); }
static HRESULT WINAPI fa_createschwnd(void* f, IUnknown* dev, HWND hw, const DXGI_SWAP_CHAIN_DESC1* d1, const DXGI_SWAP_CHAIN_FULLSCREEN_DESC* fs, IDXGIOutput* ro, IDXGISwapChain1** pp) {
    (void)f; (void)fs; (void)ro; struct dev11* d = dev_of(dev); if (!d || !d1 || !hw) return DXGI_ERROR_INVALID_CALL; if (!pp) return S_FALSE; DXGI_SWAP_CHAIN_DESC dd; Z(&dd); dd.BufferDesc.Width = d1->Width; dd.BufferDesc.Height = d1->Height; dd.BufferDesc.Format = d1->Format; dd.SampleDesc = d1->SampleDesc; dd.BufferUsage = d1->BufferUsage; dd.BufferCount = d1->BufferCount; dd.OutputWindow = hw; dd.Windowed = TRUE; dd.SwapEffect = d1->SwapEffect; dd.Flags = d1->Flags;
    return sc_create(d, hw, &dd, (void**)pp);
}
static HRESULT WINAPI fa_ni(void) { return DXGI_ERROR_UNSUPPORTED; }
static HRESULT WINAPI ad_enumout(void* a, UINT i, IDXGIOutput** pp) { (void)a; if (i != 0) { *pp = 0; return 0x887A0002; } *pp = (IDXGIOutput*)&g_output; return S_OK; }
static HRESULT WINAPI ad_getdesc(void* a, DXGI_ADAPTER_DESC* d) { (void)a; Z(d); const wchar_t* n = L"Win95OS Software Renderer"; for (int i = 0; n[i]; i++) d->Description[i] = n[i]; d->VendorId = 0x1414; d->DeviceId = 0x8C; d->DedicatedVideoMemory = 256u << 20; d->SharedSystemMemory = 512u << 20; d->AdapterLuid.LowPart = 1; return S_OK; }
static HRESULT WINAPI ad_getdesc1(void* a, DXGI_ADAPTER_DESC1* d) { (void)a; Z(d); const wchar_t* n = L"Win95OS Software Renderer"; for (int i = 0; n[i]; i++) d->Description[i] = n[i]; d->VendorId = 0x1414; d->DeviceId = 0x8C; d->DedicatedVideoMemory = 256u << 20; d->SharedSystemMemory = 512u << 20; d->AdapterLuid.LowPart = 1; d->Flags = 0; return S_OK; }
static HRESULT WINAPI ad_checkiface(void* a, REFGUID g, LARGE_INTEGER* v) { (void)a; (void)g; v->QuadPart = 0x000A00000001LL; return S_OK; }
static HRESULT WINAPI ou_getdesc(void* o, DXGI_OUTPUT_DESC* d) { (void)o; Z(d); const wchar_t* n = L"\\\\.\\DISPLAY1"; for (int i = 0; n[i]; i++) d->DeviceName[i] = n[i]; d->DesktopCoordinates.right = GetSystemMetrics(SM_CXSCREEN); d->DesktopCoordinates.bottom = GetSystemMetrics(SM_CYSCREEN); d->AttachedToDesktop = TRUE; d->Rotation = DXGI_MODE_ROTATION_IDENTITY; d->Monitor = (HMONITOR)(intptr_t)1; return S_OK; }
static const int modes[][2] = { { 640, 480 }, { 800, 600 }, { 1024, 768 }, { 1280, 720 }, { 1280, 1024 }, { 1600, 900 }, { 1920, 1080 } };
static HRESULT WINAPI ou_getmodes(void* o, DXGI_FORMAT f, UINT fl, UINT* n, DXGI_MODE_DESC* m) { (void)o; (void)fl; if (f != DXGI_FORMAT_R8G8B8A8_UNORM && f != DXGI_FORMAT_B8G8R8A8_UNORM && f != DXGI_FORMAT_R8G8B8A8_UNORM_SRGB && f != DXGI_FORMAT_B8G8R8A8_UNORM_SRGB) { *n = 0; return S_OK; } UINT cnt = (UINT)(sizeof modes / sizeof modes[0]);
    if (!m) { *n = cnt; return S_OK; } UINT k = *n < cnt ? *n : cnt; for (UINT i = 0; i < k; i++) { Z(&m[i]); m[i].Width = (UINT)modes[i][0]; m[i].Height = (UINT)modes[i][1]; m[i].RefreshRate.Numerator = 60; m[i].RefreshRate.Denominator = 1; m[i].Format = f; } *n = k; return k < cnt ? DXGI_ERROR_MORE_DATA : S_OK; }
static HRESULT WINAPI ou_closest(void* o, const DXGI_MODE_DESC* want, DXGI_MODE_DESC* got, IUnknown* dev) { (void)o; (void)dev; *got = *want; if (!got->RefreshRate.Numerator) { got->RefreshRate.Numerator = 60; got->RefreshRate.Denominator = 1; } return S_OK; }
static HRESULT WINAPI ou_ok(void) { return S_OK; }
static void dxgi_tabellen(void) {
    static int done; if (done) return; done = 1;
    for (int i = 0; i < 40; i++) { fvt[i] = (void*)fa_ni; ovt[i] = (void*)fa_ni; } for (int i = 0; i < 20; i++) avt[i] = (void*)fa_ni;
    void** v = fvt; v[0] = (void*)dxo_qi_any; v[1] = (void*)dxo_addref; v[2] = (void*)dxo_release; v[3] = (void*)dxo_setpriv; v[4] = (void*)dxo_setprivi; v[5] = (void*)dxo_getpriv; v[6] = (void*)dxo_getparent;
    v[7] = (void*)fa_enum; v[8] = (void*)fa_assoc; v[9] = (void*)fa_getassoc; v[10] = (void*)fa_createsc; v[11] = (void*)fa_swsoft; v[12] = (void*)fa_enum; v[13] = (void*)fa_iscur; v[14] = (void*)fa_stereo; v[17] = (void*)fa_createschwnd;
    v = avt; v[0] = (void*)dxo_qi_any; v[1] = (void*)dxo_addref; v[2] = (void*)dxo_release; v[3] = (void*)dxo_setpriv; v[4] = (void*)dxo_setprivi; v[5] = (void*)dxo_getpriv; v[6] = (void*)dxo_getparent; v[7] = (void*)ad_enumout; v[8] = (void*)ad_getdesc; v[9] = (void*)ad_checkiface; v[10] = (void*)ad_getdesc1;
    v = ovt; v[0] = (void*)dxo_qi_any; v[1] = (void*)dxo_addref; v[2] = (void*)dxo_release; v[3] = (void*)dxo_setpriv; v[4] = (void*)dxo_setprivi; v[5] = (void*)dxo_getpriv; v[6] = (void*)dxo_getparent; v[7] = (void*)ou_getdesc; v[8] = (void*)ou_getmodes; v[9] = (void*)ou_closest; v[10] = (void*)ou_ok; v[11] = (void*)ou_ok;
    g_factory.vt = fvt; g_adapter.vt = avt; g_output.vt = ovt; g_factory.ref = g_adapter.ref = g_output.ref = 1;
}
/* IDXGIDevice */
static HRESULT WINAPI xd_qi(void* o, REFIID r, void** out) { struct dev11* d = (struct dev11*)((char*)o - offsetof(struct dev11, dxgi)); return dv_qi(d, r, out); }
static ULONG WINAPI xd_addref(void* o) { struct dev11* d = (struct dev11*)((char*)o - offsetof(struct dev11, dxgi)); return dv_addref(d); }
static ULONG WINAPI xd_release(void* o) { struct dev11* d = (struct dev11*)((char*)o - offsetof(struct dev11, dxgi)); return dv_release(d); }
static HRESULT WINAPI xd_getparent(void* o, REFIID r, void** out) { (void)o; (void)r; *out = &g_adapter; return S_OK; }
static HRESULT WINAPI xd_getadapter(void* o, IDXGIAdapter** pp) { (void)o; *pp = (IDXGIAdapter*)&g_adapter; return S_OK; }
static HRESULT WINAPI xd_createsurface(void) { return E_NOTIMPL; }
static HRESULT WINAPI xd_ok(void) { return S_OK; }
static HRESULT WINAPI xd_getprio(void* o, INT* p) { (void)o; *p = 0; return S_OK; }
static HRESULT WINAPI xd_getlat(void* o, UINT* p) { (void)o; *p = 3; return S_OK; }
static void* xdvt[16];
/* IDXGISwapChain1 */
struct sc { void** vt; LONG ref; struct dev11* d; HWND hw; DXGI_SWAP_CHAIN_DESC desc; struct res* bb; UINT count; };
static HRESULT sc_alloc(struct sc* s, UINT w, UINT h, DXGI_FORMAT f) { if (s->bb) { o_release((OBJ*)s->bb); s->bb = 0; } s->bb = res_new(s->d, 2, (int)w, (int)h, 1, 1, 1, f, D3D11_BIND_RENDER_TARGET | D3D11_BIND_SHADER_RESOURCE, 0); if (!s->bb) return E_OUTOFMEMORY; s->bb->o.vt = vt_tex; s->bb->usage = D3D11_USAGE_DEFAULT; return S_OK; }
static HRESULT WINAPI sc_qi(struct sc* s, REFIID r, void** out) { if (IsEqualGUID(r, &IID_IUnknown) || IsEqualGUID(r, &IID_IDXGIObject) || IsEqualGUID(r, &IID_IDXGIDeviceSubObject) || IsEqualGUID(r, &IID_IDXGISwapChain) || IsEqualGUID(r, &IID_IDXGISwapChain1)) { *out = s; InterlockedIncrement(&s->ref); return S_OK; } *out = 0; return E_NOINTERFACE; }
static ULONG WINAPI sc_addref(struct sc* s) { return (ULONG)InterlockedIncrement(&s->ref); }
static ULONG WINAPI sc_release(struct sc* s) { LONG r = InterlockedDecrement(&s->ref); if (r == 0) { if (s->bb) o_release((OBJ*)s->bb); free(s); } return (ULONG)r; }
static HRESULT WINAPI sc_getparent(struct sc* s, REFIID r, void** out) { (void)s; (void)r; *out = &g_factory; return S_OK; }
static HRESULT WINAPI sc_getdevice(struct sc* s, REFIID r, void** out) { (void)r; *out = s->d; o_addref((OBJ*)s->d); return S_OK; }
static HRESULT WINAPI sc_present(struct sc* s, UINT sync, UINT fl) { (void)fl; present_res(s->bb, s->hw); if (sync) Sleep(1); return S_OK; }
static HRESULT WINAPI sc_present1(struct sc* s, UINT sync, UINT fl, const DXGI_PRESENT_PARAMETERS* p) { (void)p; return sc_present(s, sync, fl); }
static HRESULT WINAPI sc_getbuffer(struct sc* s, UINT i, REFIID r, void** out) { (void)i; (void)r; *out = s->bb; o_addref((OBJ*)s->bb); return S_OK; }
static HRESULT WINAPI sc_setfs(struct sc* s, BOOL fs, IDXGIOutput* o) { (void)s; (void)fs; (void)o; return S_OK; }
static HRESULT WINAPI sc_getfs(struct sc* s, BOOL* fs, IDXGIOutput** o) { (void)s; if (fs) *fs = FALSE; if (o) *o = 0; return S_OK; }
static HRESULT WINAPI sc_getdesc(struct sc* s, DXGI_SWAP_CHAIN_DESC* d) { *d = s->desc; return S_OK; }
static HRESULT WINAPI sc_resize(struct sc* s, UINT n, UINT w, UINT h, DXGI_FORMAT f, UINT fl) { (void)n; (void)fl; RECT rc; GetClientRect(s->hw, &rc); if (!w) w = (UINT)rc.right; if (!h) h = (UINT)rc.bottom; if (!w) w = 1; if (!h) h = 1; if (f == DXGI_FORMAT_UNKNOWN) f = s->desc.BufferDesc.Format; s->desc.BufferDesc.Width = w; s->desc.BufferDesc.Height = h; s->desc.BufferDesc.Format = f; return sc_alloc(s, w, h, f); }
static HRESULT WINAPI sc_resizetarget(struct sc* s, const DXGI_MODE_DESC* m) { (void)s; (void)m; return S_OK; }
static HRESULT WINAPI sc_getout(struct sc* s, IDXGIOutput** o) { (void)s; *o = (IDXGIOutput*)&g_output; return S_OK; }
static HRESULT WINAPI sc_getstats(struct sc* s, DXGI_FRAME_STATISTICS* st) { (void)s; Z(st); return DXGI_ERROR_FRAME_STATISTICS_DISJOINT; }
static HRESULT WINAPI sc_getcount(struct sc* s, UINT* n) { *n = s->count; return S_OK; }
static HRESULT WINAPI sc_getdesc1(struct sc* s, DXGI_SWAP_CHAIN_DESC1* d) { Z(d); d->Width = s->desc.BufferDesc.Width; d->Height = s->desc.BufferDesc.Height; d->Format = s->desc.BufferDesc.Format; d->SampleDesc.Count = 1; d->BufferUsage = s->desc.BufferUsage; d->BufferCount = s->desc.BufferCount; d->SwapEffect = s->desc.SwapEffect; d->Flags = s->desc.Flags; return S_OK; }
static HRESULT WINAPI sc_getfsdesc(struct sc* s, DXGI_SWAP_CHAIN_FULLSCREEN_DESC* d) { (void)s; Z(d); d->Windowed = TRUE; return S_OK; }
static HRESULT WINAPI sc_gethwnd(struct sc* s, HWND* h) { *h = s->hw; return S_OK; }
static BOOL WINAPI sc_mono(struct sc* s) { (void)s; return FALSE; }
static HRESULT WINAPI sc_ok(void) { return S_OK; }
static void* scvt[32];
static HRESULT sc_create(struct dev11* d, HWND hw, const DXGI_SWAP_CHAIN_DESC* desc, void** pp) {
    static int done; if (!done) { done = 1; for (int i = 0; i < 32; i++) scvt[i] = (void*)fa_ni; void** v = scvt; v[0] = (void*)sc_qi; v[1] = (void*)sc_addref; v[2] = (void*)sc_release; v[3] = (void*)dxo_setpriv; v[4] = (void*)dxo_setprivi; v[5] = (void*)dxo_getpriv; v[6] = (void*)sc_getparent; v[7] = (void*)sc_getdevice;
        v[8] = (void*)sc_present; v[9] = (void*)sc_getbuffer; v[10] = (void*)sc_setfs; v[11] = (void*)sc_getfs; v[12] = (void*)sc_getdesc; v[13] = (void*)sc_resize; v[14] = (void*)sc_resizetarget; v[15] = (void*)sc_getout; v[16] = (void*)sc_getstats; v[17] = (void*)sc_getcount;
        v[18] = (void*)sc_getdesc1; v[19] = (void*)sc_getfsdesc; v[20] = (void*)sc_gethwnd; v[22] = (void*)sc_present1; v[23] = (void*)sc_mono; v[25] = (void*)sc_ok; v[26] = (void*)sc_ok; v[27] = (void*)sc_ok; v[28] = (void*)sc_ok; v[29] = (void*)sc_ok; }
    struct sc* s = calloc(1, sizeof *s); if (!s) return E_OUTOFMEMORY; s->vt = scvt; s->ref = 1; s->d = d; s->hw = hw; s->desc = *desc; s->count = 0; RECT rc; GetClientRect(hw, &rc); UINT w = desc->BufferDesc.Width ? desc->BufferDesc.Width : (UINT)rc.right, h = desc->BufferDesc.Height ? desc->BufferDesc.Height : (UINT)rc.bottom; if (!w) w = 1; if (!h) h = 1;
    s->desc.BufferDesc.Width = w; s->desc.BufferDesc.Height = h; DXGI_FORMAT f = desc->BufferDesc.Format ? desc->BufferDesc.Format : DXGI_FORMAT_R8G8B8A8_UNORM; s->desc.BufferDesc.Format = f; if (!s->desc.BufferCount) s->desc.BufferCount = 1; if (FAILED(sc_alloc(s, w, h, f))) { free(s); return E_OUTOFMEMORY; } *pp = s; return S_OK;
}

/* ───── Einstiegspunkte ───── */
static void dev_init_ctx(struct dev11* d) { d->ctx.o.vt = (void**)&cxvt; d->ctx.o.ref = 1; d->ctx.o.d = d; d->ctx.dv = d; d->ctx.bfactor[0] = d->ctx.bfactor[1] = d->ctx.bfactor[2] = d->ctx.bfactor[3] = 1; d->ctx.smask = 0xFFFFFFFFu; }
HRESULT WINAPI w95_D3D11CreateDevice(IDXGIAdapter* ad, D3D_DRIVER_TYPE dt, HMODULE sw, UINT fl, const D3D_FEATURE_LEVEL* levels, UINT nl, UINT sdk, ID3D11Device** ppd, D3D_FEATURE_LEVEL* pl, ID3D11DeviceContext** ppc) {
    (void)ad; (void)dt; (void)sw; (void)sdk; d3d11_tabellen(); dxgi_tabellen(); int lv = 0xb000; if (levels && nl) { lv = 0; for (UINT i = 0; i < nl; i++) if ((int)levels[i] <= 0xb000 && (int)levels[i] >= 0xa000) { lv = (int)levels[i]; break; } if (!lv) return E_INVALIDARG; }
    if (!ppd && !ppc && !pl) return S_FALSE; struct dev11* d = calloc(1, sizeof *d); if (!d) return E_OUTOFMEMORY; d->o.vt = (void**)&dvvt; d->o.ref = 1; d->o.d = d; d->flags = fl; d->level = lv; dev_init_ctx(d);
    for (int i = 0; i < 16; i++) xdvt[i] = (void*)fa_ni; xdvt[0] = (void*)xd_qi; xdvt[1] = (void*)xd_addref; xdvt[2] = (void*)xd_release; xdvt[3] = (void*)dxo_setpriv; xdvt[4] = (void*)dxo_setprivi; xdvt[5] = (void*)dxo_getpriv; xdvt[6] = (void*)xd_getparent; xdvt[7] = (void*)xd_getadapter; xdvt[8] = (void*)xd_createsurface; xdvt[9] = (void*)xd_ok; xdvt[10] = (void*)xd_ok; xdvt[11] = (void*)xd_getprio; xdvt[12] = (void*)xd_ok; xdvt[13] = (void*)xd_getlat;
    d->dxgi.vt = xdvt; d->dxgi.d = d; if (pl) *pl = (D3D_FEATURE_LEVEL)lv; if (ppc) { *ppc = (ID3D11DeviceContext*)&d->ctx; d->ctx.o.ref++; } if (ppd) *ppd = (ID3D11Device*)d; else d->o.ref--; return S_OK;
}
HRESULT WINAPI w95_D3D11CreateDeviceAndSwapChain(IDXGIAdapter* ad, D3D_DRIVER_TYPE dt, HMODULE sw, UINT fl, const D3D_FEATURE_LEVEL* levels, UINT nl, UINT sdk, const DXGI_SWAP_CHAIN_DESC* sd, IDXGISwapChain** ppsc, ID3D11Device** ppd, D3D_FEATURE_LEVEL* pl, ID3D11DeviceContext** ppc) {
    ID3D11Device* dev = 0; HRESULT hr = w95_D3D11CreateDevice(ad, dt, sw, fl, levels, nl, sdk, &dev, pl, ppc); if (FAILED(hr)) return hr;
    if (ppsc && sd) { hr = sc_create((struct dev11*)dev, sd->OutputWindow, sd, (void**)ppsc); if (FAILED(hr)) { return hr; } } if (ppd) *ppd = dev; else if (dev) o_release((OBJ*)dev); return S_OK;
}
HRESULT WINAPI w95_CreateDXGIFactory(REFIID r, void** pp) { (void)r; dxgi_tabellen(); *pp = &g_factory; return S_OK; }
HRESULT WINAPI w95_CreateDXGIFactory1(REFIID r, void** pp) { (void)r; dxgi_tabellen(); *pp = &g_factory; return S_OK; }
HRESULT WINAPI w95_CreateDXGIFactory2(UINT fl, REFIID r, void** pp) { (void)fl; (void)r; dxgi_tabellen(); *pp = &g_factory; return S_OK; }
