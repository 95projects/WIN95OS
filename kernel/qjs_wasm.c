/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
/*
 * WebAssembly-Anbindung an QuickJS: Objekt-Handles (Ganzzahlen) zwischen JavaScript und der Engine (wasm.c / wasm_run.c).
 * Die Klassen WebAssembly.Module/Instance/Memory/Table/Global baut der Prelude (qjs_prelude.js) aus D.wasm(sub, ...).
 *
 * Lebensdauer: Alle Objekte leben bis zum Ende der Seite bzw. des Workers (qjs_wasm_ctx_frei gibt die JS-Werte frei, der
 * Engine-Speicher wird mit dem Seitenspeicher gesammelt). JS-Importfunktionen bleiben bis dahin erreichbar.
 */
#include "quickjs.h"
#include "wasm.h"
#include <stdlib.h>
#include <string.h>

int qjs_deadline_ueberschritten(JSContext* ctx);   /* qjs_dom.c */

enum { K_FREI = 0, K_MOD, K_INST, K_MEM, K_TAB, K_GLOB, K_FUNC };
struct rec { uint8_t kind; void* p; JSContext* ctx; JSValue v; };
static struct rec* R = 0; static uint32_t nR = 0, capR = 0;
struct hostfn { JSContext* ctx; JSValue fn; const struct wasm_typ* typ; };
static JSValue* XP = 0; static JSContext** XC = 0; static uint32_t nXP = 0, capXP = 0;   /* externref-Werte */
static JSValue g_pending; static int g_pending_da = 0; static JSContext* g_pending_ctx = 0;
static JSContext* g_aktiv = 0;                      /* Kontext des laufenden WebAssembly-Aufrufs (fuer die Zeitgrenze) */
static int g_zeit = 0;

static int w_abbruch(void* u) { (void)u; if (g_aktiv && qjs_deadline_ueberschritten(g_aktiv)) { g_zeit = 1; return 1; } return 0; }

static int rec_neu(int kind, void* p, JSContext* ctx) {
    for (uint32_t i = 0; i < nR; i++) if (R[i].kind == K_FREI) { R[i].kind = (uint8_t)kind; R[i].p = p; R[i].ctx = ctx; R[i].v = JS_UNDEFINED; return (int)i; }
    if (nR == capR) {
        uint32_t nc = capR ? capR * 2 : 64; struct rec* nb = (struct rec*)realloc(R, nc * sizeof *nb);
        if (!nb) return -1;
        R = nb; capR = nc;
    }
    R[nR].kind = (uint8_t)kind; R[nR].p = p; R[nR].ctx = ctx; R[nR].v = JS_UNDEFINED; return (int)nR++;
}
static struct rec* rec_von(int h, int kind) { if (h < 0 || (uint32_t)h >= nR || R[h].kind != kind) return 0; return &R[h]; }

static int func_handle(JSContext* ctx, struct wasm_funktion* f) {
    if (!f) return -1;
    if (f->jsid) return (int)f->jsid - 1;
    int h = rec_neu(K_FUNC, f, ctx); if (h >= 0) f->jsid = (uint32_t)h + 1; return h;
}
static int mem_handle(JSContext* ctx, struct wasm_speicher* m) {
    if (m->js) return (int)(uintptr_t)m->js - 1;
    int h = rec_neu(K_MEM, m, ctx); if (h >= 0) m->js = (void*)(uintptr_t)(h + 1); return h;
}
static int tab_handle(JSContext* ctx, struct wasm_tabelle* t) {
    if (t->js) return (int)t->js - 1;
    int h = rec_neu(K_TAB, t, ctx); if (h >= 0) t->js = (uint32_t)h + 1; return h;
}
static int glob_handle(JSContext* ctx, struct wasm_global* g) {
    if (g->js) return (int)g->js - 1;
    int h = rec_neu(K_GLOB, g, ctx); if (h >= 0) g->js = (uint32_t)h + 1; return h;
}

/* nach jedem Wachsen: den zwischengespeicherten ArrayBuffer ungueltig machen */
static void speicher_gewachsen(struct wasm_speicher* m) {
    if (!m->js) return;
    struct rec* r = &R[(uintptr_t)m->js - 1];
    if (!JS_IsUndefined(r->v)) { JS_DetachArrayBuffer(r->ctx, r->v); JS_FreeValue(r->ctx, r->v); r->v = JS_UNDEFINED; }
}

/* ───── Wertumwandlung ───── */
static uint64_t extern_ablegen(JSContext* ctx, JSValueConst v) {
    if (JS_IsNull(v)) return 0;
    for (uint32_t i = 0; i < nXP && i < 512; i++) if (XC[i] == ctx && JS_VALUE_GET_TAG(XP[i]) == JS_VALUE_GET_TAG(v) && JS_VALUE_GET_PTR(XP[i]) == JS_VALUE_GET_PTR(v) && (JS_VALUE_GET_TAG(v) == JS_TAG_OBJECT)) return i + 1;
    if (nXP == capXP) {
        uint32_t nc = capXP ? capXP * 2 : 64; JSValue* a = (JSValue*)realloc(XP, nc * sizeof *a); JSContext** b = (JSContext**)realloc(XC, nc * sizeof *b);
        if (a) XP = a;
        if (b) XC = b;
        if (!a || !b) return 0;
        capXP = nc;
    }
    XP[nXP] = JS_DupValue(ctx, v); XC[nXP] = ctx; return ++nXP;
}
/* 0 = ok, -1 = JS-Ausnahme gesetzt */
static int js_zu_slot(JSContext* ctx, uint8_t t, JSValueConst v, uint64_t* out) {
    switch (t) {
    case WT_I32: { int32_t x; if (JS_ToInt32(ctx, &x, v)) return -1; out[0] = (uint32_t)x; return 0; }
    case WT_I64: { int64_t x; if (JS_ToBigInt64(ctx, &x, v)) return -1; out[0] = (uint64_t)x; return 0; }
    case WT_F32: { double d; if (JS_ToFloat64(ctx, &d, v)) return -1; union { float f; uint32_t u; } x; x.f = (float)d; out[0] = x.u; return 0; }
    case WT_F64: { double d; if (JS_ToFloat64(ctx, &d, v)) return -1; union { double f; uint64_t u; } x; x.f = d; out[0] = x.u; return 0; }
    case WT_EXTERNREF: out[0] = extern_ablegen(ctx, v); return 0;
    case WT_FUNCREF: {
        if (JS_IsNull(v)) { out[0] = 0; return 0; }
        if (JS_IsObject(v)) {
            JSValue h = JS_GetPropertyStr(ctx, v, "__wf"); int32_t hi = -1;
            if (JS_IsNumber(h)) JS_ToInt32(ctx, &hi, h);
            JS_FreeValue(ctx, h);
            struct rec* r = rec_von(hi, K_FUNC);
            if (r) { out[0] = (uint64_t)(uintptr_t)r->p; return 0; }
        }
        JS_ThrowTypeError(ctx, "WebAssembly function reference expected (an exported WebAssembly function or null)"); return -1; }
    }
    JS_ThrowTypeError(ctx, "type incompatibility when transforming from/to JS"); return -1;
}
static JSValue slot_zu_js(JSContext* ctx, uint8_t t, const uint64_t* s) {
    switch (t) {
    case WT_I32: return JS_NewInt32(ctx, (int32_t)(uint32_t)s[0]);
    case WT_I64: return JS_NewBigInt64(ctx, (int64_t)s[0]);
    case WT_F32: { union { float f; uint32_t u; } x; x.u = (uint32_t)s[0]; return JS_NewFloat64(ctx, (double)x.f); }
    case WT_F64: { union { double f; uint64_t u; } x; x.u = s[0]; return JS_NewFloat64(ctx, x.f); }
    case WT_EXTERNREF: if (!s[0] || s[0] > nXP) return JS_NULL; return JS_DupValue(ctx, XP[s[0] - 1]);
    case WT_FUNCREF: {
        if (!s[0]) return JS_NULL;
        int h = func_handle(ctx, (struct wasm_funktion*)(uintptr_t)s[0]);
        JSValue g = JS_GetGlobalObject(ctx); JSValue mk = JS_GetPropertyStr(ctx, g, "__wasmMk"); JS_FreeValue(ctx, g);
        JSValue a = JS_NewInt32(ctx, h); JSValue r = JS_Call(ctx, mk, JS_UNDEFINED, 1, (JSValueConst*)&a); JS_FreeValue(ctx, a); JS_FreeValue(ctx, mk); return r; }
    }
    return JS_ThrowTypeError(ctx, "type incompatibility when transforming from/to JS");
}
static int typ_von_name(JSContext* ctx, JSValueConst v) {
    const char* s = JS_ToCString(ctx, v); int t = 0;
    if (!s) return 0;
    if (!strcmp(s, "i32")) t = WT_I32; else if (!strcmp(s, "i64")) t = WT_I64; else if (!strcmp(s, "f32")) t = WT_F32; else if (!strcmp(s, "f64")) t = WT_F64;
    else if (!strcmp(s, "externref")) t = WT_EXTERNREF; else if (!strcmp(s, "anyfunc") || !strcmp(s, "funcref")) t = WT_FUNCREF; else if (!strcmp(s, "v128")) t = WT_V128;
    JS_FreeCString(ctx, s); return t;
}

/* ───── Host-Funktionen (JS-Importe) ───── */
static int host_aufruf(void* nutzer, const uint64_t* arg, uint64_t* res, char* err, int emax) {
    struct hostfn* h = (struct hostfn*)nutzer; JSContext* ctx = h->ctx;
    const struct wasm_typ* t = h->typ;
    JSValue a[64]; uint32_t np = t->np > 64 ? 64 : t->np, k = 0, i;
    for (i = 0; i < np; i++) { a[i] = slot_zu_js(ctx, t->par[i], arg + k); k += t->par[i] == WT_V128 ? 2 : 1; }
    JSValue r = JS_Call(ctx, h->fn, JS_UNDEFINED, (int)np, (JSValueConst*)a);
    for (i = 0; i < np; i++) JS_FreeValue(ctx, a[i]);
    int fail = 0;
    if (JS_IsException(r)) fail = 1;
    else if (t->nr == 1) { uint64_t o[2] = {0, 0}; if (js_zu_slot(ctx, t->res[0], r, o)) fail = 1; else res[0] = o[0]; }
    else if (t->nr > 1) {
        uint32_t kk = 0;
        for (i = 0; i < t->nr && !fail; i++) {
            JSValue e = JS_GetPropertyUint32(ctx, r, i); uint64_t o[2] = {0, 0};
            if (js_zu_slot(ctx, t->res[i], e, o)) fail = 1; else { res[kk] = o[0]; kk++; }
            JS_FreeValue(ctx, e);
        }
    }
    JS_FreeValue(ctx, r);
    if (fail) {
        if (g_pending_da) JS_FreeValue(g_pending_ctx, g_pending);
        g_pending = JS_GetException(ctx); g_pending_da = 1; g_pending_ctx = ctx;
        int n = 0; const char* m = "JavaScript exception"; while (m[n] && n < emax - 1) { err[n] = m[n]; n++; } err[n] = 0;
        return 1;
    }
    return 0;
}

/* ───── Hilfen fuer Rueckgabewerte ───── */
static JSValue arr2(JSContext* ctx, JSValue a, JSValue b) { JSValue r = JS_NewArray(ctx); JS_SetPropertyUint32(ctx, r, 0, a); JS_SetPropertyUint32(ctx, r, 1, b); return r; }
static JSValue arr3(JSContext* ctx, JSValue a, JSValue b, JSValue c) { JSValue r = arr2(ctx, a, b); JS_SetPropertyUint32(ctx, r, 2, c); return r; }
static JSValue str(JSContext* ctx, const char* s) { return JS_NewString(ctx, s); }
static JSValue ival(JSContext* ctx, int v) { return JS_NewInt32(ctx, v); }
static const char* kindname(int k) { return k == 0 ? "function" : k == 1 ? "table" : k == 2 ? "memory" : "global"; }
static int arg_int(JSContext* ctx, JSValueConst v, int def) { int32_t x = def; if (!JS_IsUndefined(v)) JS_ToInt32(ctx, &x, v); return x; }
static const char* typ_text(uint8_t t) { return wasm_typ_name(t); }

enum { WS_COMPILE, WS_VALIDATE, WS_MODINFO, WS_CUSTOM, WS_INSTANTIATE, WS_CALL, WS_MEM_NEW, WS_MEM_GROW, WS_MEM_BUF, WS_MEM_PAGES,
       WS_TAB_NEW, WS_TAB_GET, WS_TAB_SET, WS_TAB_GROW, WS_TAB_LEN, WS_GLOB_NEW, WS_GLOB_GET, WS_GLOB_SET, WS_FUNC_INFO, WS_GLOB_INFO, WS_TAB_INFO, WS_MEM_INFO };

static int bytes_von(JSContext* ctx, JSValueConst v, uint8_t** p, size_t* n) {
    *p = JS_IsObject(v) ? JS_GetArrayBuffer(ctx, n, v) : 0;
    if (!*p) { JS_FreeValue(ctx, JS_GetException(ctx)); JS_ThrowTypeError(ctx, "Argument 0 must be a buffer source"); return -1; }
    return 0;
}

JSValue qjs_wasm_op(JSContext* ctx, int argc, JSValueConst* argv) {
    int sub = 0; if (argc > 0) JS_ToInt32(ctx, &sub, argv[0]);
#define ARG(i) ((i) < argc ? argv[i] : JS_UNDEFINED)
    wasm_abbruch = w_abbruch; wasm_speicher_hook = speicher_gewachsen;
    switch (sub) {
    case WS_COMPILE: case WS_VALIDATE: {
        uint8_t* p; size_t n; if (bytes_von(ctx, ARG(1), &p, &n)) return JS_EXCEPTION;
        if (sub == WS_VALIDATE) return JS_NewBool(ctx, wasm_pruefen(p, (uint32_t)n));
        char err[300]; struct wasm_modul* m = wasm_laden(p, (uint32_t)n, err, sizeof err);
        if (!m) return arr2(ctx, ival(ctx, 1), str(ctx, err));
        int h = rec_neu(K_MOD, m, ctx); if (h < 0) return arr2(ctx, ival(ctx, 1), str(ctx, "out of memory"));
        return arr2(ctx, ival(ctx, 0), ival(ctx, h)); }
    case WS_MODINFO: {
        struct rec* r = rec_von(arg_int(ctx, ARG(1), -1), K_MOD); if (!r) return JS_ThrowTypeError(ctx, "invalid WebAssembly.Module");
        struct wasm_modul* m = (struct wasm_modul*)r->p; int which = arg_int(ctx, ARG(2), 0);
        JSValue a = JS_NewArray(ctx);
        if (which == 0) {
            for (uint32_t i = 0; i < m->nimp; i++) {
                struct wasm_import* im = &m->imp[i];
                JSValue e = JS_NewArray(ctx);
                JS_SetPropertyUint32(ctx, e, 0, str(ctx, im->mod)); JS_SetPropertyUint32(ctx, e, 1, str(ctx, im->name)); JS_SetPropertyUint32(ctx, e, 2, str(ctx, kindname(im->art)));
                if (im->art == 3) { JS_SetPropertyUint32(ctx, e, 3, str(ctx, typ_text(im->gtyp))); JS_SetPropertyUint32(ctx, e, 4, JS_NewBool(ctx, im->gmut)); }
                JS_SetPropertyUint32(ctx, a, i, e);
            }
        } else {
            for (uint32_t i = 0; i < m->nexp; i++) {
                JSValue e = arr2(ctx, str(ctx, m->exp[i].name), str(ctx, kindname(m->exp[i].art)));
                JS_SetPropertyUint32(ctx, a, i, e);
            }
        }
        return a; }
    case WS_CUSTOM: {
        struct rec* r = rec_von(arg_int(ctx, ARG(1), -1), K_MOD); if (!r) return JS_ThrowTypeError(ctx, "invalid WebAssembly.Module");
        struct wasm_modul* m = (struct wasm_modul*)r->p; const char* nm = JS_ToCString(ctx, ARG(2)); if (!nm) return JS_EXCEPTION;
        JSValue a = JS_NewArray(ctx); uint32_t k = 0;
        for (uint32_t i = 0; i < m->ncustom; i++) if (!strcmp(m->custom[i].name, nm)) JS_SetPropertyUint32(ctx, a, k++, JS_NewArrayBufferCopy(ctx, m->custom[i].b, m->custom[i].n));
        JS_FreeCString(ctx, nm); return a; }
    case WS_INSTANTIATE: {
        struct rec* r = rec_von(arg_int(ctx, ARG(1), -1), K_MOD); if (!r) return JS_ThrowTypeError(ctx, "invalid WebAssembly.Module");
        struct wasm_modul* m = (struct wasm_modul*)r->p; JSValueConst imps = ARG(2);
        union wasm_binding* b = (union wasm_binding*)calloc(m->nimp + 1, sizeof *b);
        if (!b) return arr3(ctx, ival(ctx, 1), str(ctx, "oom"), str(ctx, "out of memory"));
        for (uint32_t i = 0; i < m->nimp; i++) {
            JSValue d = JS_GetPropertyUint32(ctx, imps, i);          /* [art, wert] : 'f' wasm-Funktion, 'j' JS-Funktion, 'm','t','g' Handle, 'v' Zahl fuer Global */
            JSValue ka = JS_GetPropertyUint32(ctx, d, 0), va = JS_GetPropertyUint32(ctx, d, 1);
            const char* kc = JS_ToCString(ctx, ka); char k = kc ? kc[0] : 0; if (kc) JS_FreeCString(ctx, kc);
            struct wasm_import* im = &m->imp[i];
            if (k == 'f') { struct rec* fr = rec_von(arg_int(ctx, va, -1), K_FUNC); if (fr) b[i].f = (struct wasm_funktion*)fr->p; }
            else if (k == 'j') {
                struct hostfn* hf = (struct hostfn*)malloc(sizeof *hf);
                if (hf) { hf->ctx = ctx; hf->fn = JS_DupValue(ctx, va); hf->typ = &m->typ[im->typ_idx]; b[i].f = wasm_host_neu(&m->typ[im->typ_idx], host_aufruf, hf); }
            }
            else if (k == 'm') { struct rec* mr = rec_von(arg_int(ctx, va, -1), K_MEM); if (mr) b[i].m = (struct wasm_speicher*)mr->p; }
            else if (k == 't') { struct rec* tr = rec_von(arg_int(ctx, va, -1), K_TAB); if (tr) b[i].t = (struct wasm_tabelle*)tr->p; }
            else if (k == 'g') { struct rec* gr = rec_von(arg_int(ctx, va, -1), K_GLOB); if (gr) b[i].g = (struct wasm_global*)gr->p; }
            else if (k == 'v') {
                struct wasm_global* g = wasm_global_neu(im->gtyp, 0);
                if (g) { uint64_t o[2] = {0, 0}; if (js_zu_slot(ctx, im->gtyp, va, o)) { JS_FreeValue(ctx, JS_GetException(ctx)); g = 0; } else { g->v[0] = o[0]; } }
                b[i].g = g;
            }
            JS_FreeValue(ctx, d); JS_FreeValue(ctx, ka); JS_FreeValue(ctx, va);
        }
        char err[300]; int lf = 0; JSContext* alt = g_aktiv; g_aktiv = ctx; g_zeit = 0;
        struct wasm_inst* in = wasm_instanziieren(m, b, err, sizeof err, &lf);
        g_aktiv = alt; free(b);
        if (g_pending_da && g_pending_ctx == ctx) { JSValue e = g_pending; g_pending_da = 0; return JS_Throw(ctx, e); }
        if (g_zeit) return JS_ThrowInternalError(ctx, "interrupted");
        if (!in) {
            const char* msg = err; const char* kind = lf ? "link" : "trap";
            if (!strncmp(msg, "LinkError: ", 11)) { msg += 11; kind = "link"; } else if (!strncmp(msg, "RuntimeError: ", 14)) { msg += 14; kind = "trap"; }
            if (!strncmp(msg, "out of memory", 13)) kind = "oom";
            return arr3(ctx, ival(ctx, 1), str(ctx, kind), str(ctx, msg));
        }
        int ih = rec_neu(K_INST, in, ctx);
        JSValue ex = JS_NewArray(ctx);
        for (uint32_t i = 0; i < m->nexp; i++) {
            struct wasm_export* e = &m->exp[i]; int h = -1;
            if (e->art == 0) h = func_handle(ctx, in->funk[e->idx]);
            else if (e->art == 1) h = tab_handle(ctx, in->tab[e->idx]);
            else if (e->art == 2) h = mem_handle(ctx, in->mem);
            else h = glob_handle(ctx, in->glob[e->idx]);
            JSValue ent = arr3(ctx, str(ctx, e->name), str(ctx, kindname(e->art)), ival(ctx, h));
            JS_SetPropertyUint32(ctx, ex, i, ent);
        }
        return arr3(ctx, ival(ctx, 0), ival(ctx, ih), ex); }
    case WS_CALL: {
        struct rec* r = rec_von(arg_int(ctx, ARG(1), -1), K_FUNC); if (!r) return JS_ThrowTypeError(ctx, "invalid WebAssembly function");
        struct wasm_funktion* f = (struct wasm_funktion*)r->p; JSValueConst args = ARG(2);
        uint64_t in[512], out[512]; uint32_t k = 0;
        for (uint32_t i = 0; i < f->typ->np; i++) {
            if (k + 2 > 500) return JS_ThrowRangeError(ctx, "too many arguments");
            JSValue v = JS_GetPropertyUint32(ctx, args, i); in[k] = 0; in[k + 1] = 0;
            int rc = js_zu_slot(ctx, f->typ->par[i], v, in + k); JS_FreeValue(ctx, v);
            if (rc) return JS_EXCEPTION;
            k += f->typ->par[i] == WT_V128 ? 2 : 1;
        }
        char err[300]; JSContext* alt = g_aktiv; g_aktiv = ctx; g_zeit = 0;
        int rc = wasm_aufruf(f, in, out, err, sizeof err);
        g_aktiv = alt;
        if (g_pending_da && g_pending_ctx == ctx) { JSValue e = g_pending; g_pending_da = 0; return JS_Throw(ctx, e); }
        if (rc) { if (g_zeit) return JS_ThrowInternalError(ctx, "interrupted"); return arr2(ctx, ival(ctx, 1), str(ctx, err)); }
        if (f->typ->nr == 0) return arr2(ctx, ival(ctx, 0), JS_UNDEFINED);
        if (f->typ->nr == 1) return arr2(ctx, ival(ctx, 0), slot_zu_js(ctx, f->typ->res[0], out));
        JSValue a = JS_NewArray(ctx); k = 0;
        for (uint32_t i = 0; i < f->typ->nr; i++) { JS_SetPropertyUint32(ctx, a, i, slot_zu_js(ctx, f->typ->res[i], out + k)); k += f->typ->res[i] == WT_V128 ? 2 : 1; }
        return arr2(ctx, ival(ctx, 0), a); }
    case WS_FUNC_INFO: {
        struct rec* r = rec_von(arg_int(ctx, ARG(1), -1), K_FUNC); if (!r) return JS_NULL;
        struct wasm_funktion* f = (struct wasm_funktion*)r->p;
        return arr2(ctx, ival(ctx, (int)f->typ->np), ival(ctx, f->inst ? (int)(f->inst->m->nfunk_imp + f->idx) : 0)); }
    case WS_MEM_NEW: {
        int mn = arg_int(ctx, ARG(1), 0), mx = arg_int(ctx, ARG(2), -1);
        struct wasm_speicher* m = wasm_speicher_neu((uint32_t)mn, mx < 0 ? 0 : (uint32_t)mx, mx >= 0, 0);
        if (!m) return JS_NewInt32(ctx, -1);
        return JS_NewInt32(ctx, mem_handle(ctx, m)); }
    case WS_MEM_GROW: {
        struct rec* r = rec_von(arg_int(ctx, ARG(1), -1), K_MEM); if (!r) return JS_NewInt32(ctx, -1);
        double d = 0; JS_ToFloat64(ctx, &d, ARG(2)); if (d < 0 || d > 65536) return JS_NewInt32(ctx, -1);
        return JS_NewInt32(ctx, wasm_speicher_wachsen((struct wasm_speicher*)r->p, (uint32_t)d)); }
    case WS_MEM_BUF: {
        struct rec* r = rec_von(arg_int(ctx, ARG(1), -1), K_MEM); if (!r) return JS_UNDEFINED;
        struct wasm_speicher* m = (struct wasm_speicher*)r->p;
        if (JS_IsUndefined(r->v)) r->v = JS_NewArrayBuffer(ctx, m->daten, (size_t)m->seiten * WASM_SEITE, 0, 0, 0, 0);
        return JS_DupValue(ctx, r->v); }
    case WS_MEM_PAGES: { struct rec* r = rec_von(arg_int(ctx, ARG(1), -1), K_MEM); return JS_NewInt32(ctx, r ? (int)((struct wasm_speicher*)r->p)->seiten : 0); }
    case WS_MEM_INFO: { struct rec* r = rec_von(arg_int(ctx, ARG(1), -1), K_MEM); if (!r) return JS_NULL; struct wasm_speicher* m = (struct wasm_speicher*)r->p;
        return arr2(ctx, ival(ctx, (int)m->seiten), ival(ctx, m->hat_max ? (int)m->max : -1)); }
    case WS_TAB_NEW: {
        int et = arg_int(ctx, ARG(1), 0), mn = arg_int(ctx, ARG(2), 0), mx = arg_int(ctx, ARG(3), -1);
        struct wasm_tabelle* t = wasm_tabelle_neu(et ? WT_EXTERNREF : WT_FUNCREF, (uint32_t)mn, mx < 0 ? 0 : (uint32_t)mx, mx >= 0);
        if (!t) return JS_NewInt32(ctx, -1);
        if (argc > 4 && !JS_IsUndefined(argv[4])) { uint64_t o[2] = {0, 0}; if (js_zu_slot(ctx, t->etyp, argv[4], o)) return JS_EXCEPTION; for (uint32_t i = 0; i < t->n; i++) t->el[i] = o[0]; }
        return JS_NewInt32(ctx, tab_handle(ctx, t)); }
    case WS_TAB_GET: {
        struct rec* r = rec_von(arg_int(ctx, ARG(1), -1), K_TAB); if (!r) return JS_ThrowTypeError(ctx, "invalid WebAssembly.Table");
        struct wasm_tabelle* t = (struct wasm_tabelle*)r->p; double d = 0; JS_ToFloat64(ctx, &d, ARG(2));
        if (!(d >= 0 && d < t->n)) return JS_NULL;
        uint64_t s = t->el[(uint32_t)d];
        if (t->etyp == WT_FUNCREF) return s ? JS_NewInt32(ctx, func_handle(ctx, (struct wasm_funktion*)(uintptr_t)s)) : JS_NULL;
        return slot_zu_js(ctx, WT_EXTERNREF, &s); }
    case WS_TAB_SET: {
        struct rec* r = rec_von(arg_int(ctx, ARG(1), -1), K_TAB); if (!r) return JS_ThrowTypeError(ctx, "invalid WebAssembly.Table");
        struct wasm_tabelle* t = (struct wasm_tabelle*)r->p; double d = 0; JS_ToFloat64(ctx, &d, ARG(2));
        if (!(d >= 0 && d < t->n)) return JS_FALSE;
        uint64_t o[2] = {0, 0};
        if (argc > 3) { if (js_zu_slot(ctx, t->etyp, argv[3], o)) return JS_EXCEPTION; }
        else if (t->etyp == WT_EXTERNREF) o[0] = extern_ablegen(ctx, JS_UNDEFINED);
        t->el[(uint32_t)d] = o[0]; return JS_TRUE; }
    case WS_TAB_GROW: {
        struct rec* r = rec_von(arg_int(ctx, ARG(1), -1), K_TAB); if (!r) return JS_NewInt32(ctx, -1);
        struct wasm_tabelle* t = (struct wasm_tabelle*)r->p; double d = 0; JS_ToFloat64(ctx, &d, ARG(2)); if (d < 0 || d > 10000000) return JS_NewInt32(ctx, -1);
        uint64_t o[2] = {0, 0};
        if (argc > 3 && !JS_IsUndefined(argv[3])) { if (js_zu_slot(ctx, t->etyp, argv[3], o)) return JS_EXCEPTION; }
        else if (t->etyp == WT_EXTERNREF) o[0] = extern_ablegen(ctx, JS_UNDEFINED);
        return JS_NewInt32(ctx, wasm_tabelle_wachsen(t, (uint32_t)d, o[0])); }
    case WS_TAB_LEN: { struct rec* r = rec_von(arg_int(ctx, ARG(1), -1), K_TAB); return JS_NewInt32(ctx, r ? (int)((struct wasm_tabelle*)r->p)->n : 0); }
    case WS_TAB_INFO: { struct rec* r = rec_von(arg_int(ctx, ARG(1), -1), K_TAB); if (!r) return JS_NULL; struct wasm_tabelle* t = (struct wasm_tabelle*)r->p;
        return arr3(ctx, ival(ctx, t->etyp == WT_FUNCREF ? 0 : 1), ival(ctx, (int)t->n), ival(ctx, t->hat_max ? (int)t->max : -1)); }
    case WS_GLOB_NEW: {
        int t = typ_von_name(ctx, ARG(1)); int mut = JS_ToBool(ctx, ARG(2));
        if (!t) return JS_NewInt32(ctx, -2);
        if (t == WT_V128) return JS_NewInt32(ctx, -3);
        struct wasm_global* g = wasm_global_neu((uint8_t)t, mut); if (!g) return JS_NewInt32(ctx, -1);
        uint64_t o[2] = {0, 0};
        if (argc > 3 && !JS_IsUndefined(argv[3])) { if (js_zu_slot(ctx, (uint8_t)t, argv[3], o)) return JS_EXCEPTION; }
        else if (t == WT_EXTERNREF) o[0] = extern_ablegen(ctx, JS_UNDEFINED);
        g->v[0] = o[0];
        return JS_NewInt32(ctx, glob_handle(ctx, g)); }
    case WS_GLOB_GET: {
        struct rec* r = rec_von(arg_int(ctx, ARG(1), -1), K_GLOB); if (!r) return JS_ThrowTypeError(ctx, "invalid WebAssembly.Global");
        struct wasm_global* g = (struct wasm_global*)r->p;
        if (g->typ == WT_V128) return JS_ThrowTypeError(ctx, "type incompatibility when transforming from/to JS");
        return slot_zu_js(ctx, g->typ, g->v); }
    case WS_GLOB_SET: {
        struct rec* r = rec_von(arg_int(ctx, ARG(1), -1), K_GLOB); if (!r) return JS_ThrowTypeError(ctx, "invalid WebAssembly.Global");
        struct wasm_global* g = (struct wasm_global*)r->p; uint64_t o[2] = {0, 0};
        if (js_zu_slot(ctx, g->typ, ARG(2), o)) return JS_EXCEPTION;
        g->v[0] = o[0]; return JS_UNDEFINED; }
    case WS_GLOB_INFO: { struct rec* r = rec_von(arg_int(ctx, ARG(1), -1), K_GLOB); if (!r) return JS_NULL; struct wasm_global* g = (struct wasm_global*)r->p;
        return arr2(ctx, str(ctx, typ_text(g->typ)), JS_NewBool(ctx, g->mut)); }
    }
    return JS_UNDEFINED;
}

/* Seite/Worker endet: JS-Werte dieses Kontexts freigeben */
void qjs_wasm_ctx_frei(JSContext* ctx) {
    for (uint32_t i = 0; i < nR; i++) if (R[i].kind != K_FREI && R[i].ctx == ctx) {
        if (!JS_IsUndefined(R[i].v)) { JS_FreeValue(ctx, R[i].v); R[i].v = JS_UNDEFINED; }
        R[i].kind = K_FREI;
    }
    for (uint32_t i = 0; i < nXP; i++) if (XC[i] == ctx) { JS_FreeValue(ctx, XP[i]); XP[i] = JS_UNDEFINED; XC[i] = 0; }
    if (g_pending_da && g_pending_ctx == ctx) { JS_FreeValue(ctx, g_pending); g_pending_da = 0; }
}
/* Ende der Seite (vor qg_alles_freigeben): alle Zeiger vergessen */
void qjs_wasm_reset(void) {
    wasm_laufzeit_frei();
    R = 0; nR = capR = 0; XP = 0; XC = 0; nXP = capXP = 0; g_pending_da = 0; g_aktiv = 0;
    wasm_abbruch = 0; wasm_speicher_hook = 0;
}
