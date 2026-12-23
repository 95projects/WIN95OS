/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
/* D.cache(sub, ...): Anbindung der Cache API (swcache.c) an JavaScript. Gilt in der Seite, in Workern und im Service Worker. */
#include "quickjs.h"
#include "swcache.h"
#include <stdlib.h>
#include <string.h>

enum { C_OPEN, C_HAS, C_DELETE, C_NAMES, C_MATCH, C_PUT, C_DEL, C_KEYS, C_MATCHALL, C_USAGE };
static JSValue str(JSContext* ctx, const char* s) { return JS_NewString(ctx, s ? s : ""); }
static char* cs(JSContext* ctx, JSValueConst v) { const char* s = JS_ToCString(ctx, v); if (!s) return 0; char* r = (char*)malloc(strlen(s) + 1); if (r) strcpy(r, s); JS_FreeCString(ctx, s); return r; }
static int iarg(JSContext* ctx, JSValueConst v, int d) { int32_t x = d; if (!JS_IsUndefined(v)) JS_ToInt32(ctx, &x, v); return x; }
static JSValue antwort(JSContext* ctx, struct swc_eintrag* e) {
    JSValue a = JS_NewArray(ctx);
    JS_SetPropertyUint32(ctx, a, 0, JS_NewInt32(ctx, e->status)); JS_SetPropertyUint32(ctx, a, 1, str(ctx, e->statustext)); JS_SetPropertyUint32(ctx, a, 2, str(ctx, e->kopf));
    JS_SetPropertyUint32(ctx, a, 3, JS_NewArrayBufferCopy(ctx, e->koerper, e->laenge));
    JS_SetPropertyUint32(ctx, a, 4, str(ctx, e->antwort_url)); JS_SetPropertyUint32(ctx, a, 5, str(ctx, e->typ));
    return a;
}
JSValue qjs_cache_op(JSContext* ctx, int argc, JSValueConst* argv) {
#define ARG(i) ((i) < argc ? argv[i] : JS_UNDEFINED)
    int sub = iarg(ctx, ARG(0), -1);
    switch (sub) {
    case C_OPEN: { char* n = cs(ctx, ARG(1)); if (!n) return JS_EXCEPTION; int k = swc_oeffnen(n); free(n); return JS_NewInt32(ctx, k); }
    case C_HAS: { char* n = cs(ctx, ARG(1)); if (!n) return JS_EXCEPTION; int k = swc_kennung(n); free(n); return JS_NewBool(ctx, k != 0); }
    case C_DELETE: { char* n = cs(ctx, ARG(1)); if (!n) return JS_EXCEPTION; int k = swc_loeschen(n); free(n); return JS_NewBool(ctx, k); }
    case C_NAMES: { JSValue a = JS_NewArray(ctx); char nm[200]; for (int i = 0; swc_name(i, nm, sizeof nm); i++) JS_SetPropertyUint32(ctx, a, (uint32_t)i, str(ctx, nm)); return a; }
    case C_MATCH: case C_MATCHALL: {
        int cid = iarg(ctx, ARG(1), 0); int alle = JS_IsUndefined(ARG(2)); char* url = cs(ctx, ARG(2)); char* m = cs(ctx, ARG(3)); char* kopf = cs(ctx, ARG(4)); int fl = iarg(ctx, ARG(5), 0);
        if (!url || !m || !kopf) { free(url); free(m); free(kopf); return JS_EXCEPTION; }
        JSValue r = JS_NULL;
        if (sub == C_MATCH) { struct swc_eintrag* e = swc_suchen(cid, url, m, kopf, fl & 1, fl & 2, fl & 4); if (e) r = antwort(ctx, e); }
        else {
            r = JS_NewArray(ctx); uint32_t n = 0;
            for (int c = cid > 0 ? cid : swc_kennung_nach(0); c; c = cid > 0 ? 0 : swc_kennung_nach(c))
                for (struct swc_eintrag* e = swc_erster(c); e; e = e->next)
                    if (alle || swc_trifft(e, url, m, kopf, fl & 1, fl & 2, fl & 4)) JS_SetPropertyUint32(ctx, r, n++, antwort(ctx, e));
        }
        free(url); free(m); free(kopf); return r; }
    case C_PUT: {
        int cid = iarg(ctx, ARG(1), 0); char* url = cs(ctx, ARG(2)); char* m = cs(ctx, ARG(3)); char* rk = cs(ctx, ARG(4)); int st = iarg(ctx, ARG(5), 200);
        char* stt = cs(ctx, ARG(6)); char* kopf = cs(ctx, ARG(7)); char* typ = cs(ctx, ARG(9)); char* ru = cs(ctx, ARG(10));
        size_t n = 0; uint8_t* b = JS_IsObject(ARG(8)) ? JS_GetArrayBuffer(ctx, &n, ARG(8)) : 0;
        if (!b) JS_FreeValue(ctx, JS_GetException(ctx));
        int ok = (url && m && rk && stt && kopf && typ && ru) ? swc_ablegen(cid, url, m, rk, st, stt, kopf, b, b ? (uint32_t)n : 0, typ, ru) : 0;
        free(url); free(m); free(rk); free(stt); free(kopf); free(typ); free(ru); return JS_NewBool(ctx, ok); }
    case C_DEL: {
        int cid = iarg(ctx, ARG(1), 0); char* url = cs(ctx, ARG(2)); char* m = cs(ctx, ARG(3)); int fl = iarg(ctx, ARG(4), 0);
        if (!url || !m) { free(url); free(m); return JS_EXCEPTION; }
        int n = swc_eintrag_loeschen(cid, url, m, fl & 1, fl & 2); free(url); free(m); return JS_NewBool(ctx, n > 0); }
    case C_KEYS: {
        int cid = iarg(ctx, ARG(1), 0); char* url = JS_IsUndefined(ARG(2)) ? 0 : cs(ctx, ARG(2)); char* m = cs(ctx, ARG(3)); int fl = iarg(ctx, ARG(4), 0);
        JSValue a = JS_NewArray(ctx); uint32_t n = 0;
        for (struct swc_eintrag* e = swc_erster(cid); e; e = e->next) {
            if (url) {
                /* gleiche Pruefung wie beim Suchen, aber fuer jeden Eintrag */
                int la = 0, lb = 0; const char* a1 = e->url; const char* b1 = url;
                if (fl & 1) { while (a1[la] && a1[la] != '?' && a1[la] != '#') la++; while (b1[lb] && b1[lb] != '?' && b1[lb] != '#') lb++; }
                else { while (a1[la] && a1[la] != '#') la++; while (b1[lb] && b1[lb] != '#') lb++; }
                if (la != lb || memcmp(a1, b1, (size_t)la)) continue;
                if (!(fl & 2) && m && strcmp(e->methode, m)) continue;
            }
            JSValue t = JS_NewArray(ctx); JS_SetPropertyUint32(ctx, t, 0, str(ctx, e->url)); JS_SetPropertyUint32(ctx, t, 1, str(ctx, e->methode)); JS_SetPropertyUint32(ctx, t, 2, str(ctx, e->anfragekopf));
            JS_SetPropertyUint32(ctx, a, n++, t);
        }
        free(url); free(m); return a; }
    case C_USAGE: return JS_NewInt64(ctx, (int64_t)swc_gesamt());
    }
    return JS_UNDEFINED;
}
