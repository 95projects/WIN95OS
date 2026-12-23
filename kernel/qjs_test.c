/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
/* Selbsttest der QuickJS-Anbindung: Shell-Befehl "js <Ausdruck>" (nur zum Pruefen, kein Teil der Benutzeroberflaeche). */
#include "quickjs.h"
#include "../../qjs_glue.h"

static struct { const char* src; char* out; int max; } A;
static void kopiere(char* o, int max, const char* s) { int i = 0; while (s && s[i] && i < max - 1) { o[i] = s[i]; i++; } o[i] = 0; }
static void lauf(void* p) {
    (void)p;
    JSRuntime* rt = JS_NewRuntime(); if (!rt) { kopiere(A.out, A.max, "Laufzeit nicht erzeugt"); return; }
    JS_SetMemoryLimit(rt, 32u << 20); JS_SetMaxStackSize(rt, qg_stack_groesse() - 64 * 1024);
    JSContext* ctx = JS_NewContext(rt); if (!ctx) { kopiere(A.out, A.max, "Kontext nicht erzeugt"); JS_FreeRuntime(rt); return; }
    JSValue v = JS_Eval(ctx, A.src, strlen(A.src), "<js>", JS_EVAL_TYPE_GLOBAL);
    if (JS_IsException(v)) {
        JSValue e = JS_GetException(ctx); const char* s = JS_ToCString(ctx, e);
        char t[300]; kopiere(t, sizeof t, "Fehler: "); int n = strlen(t); kopiere(t + n, (int)sizeof t - n, s ? s : "?"); kopiere(A.out, A.max, t);
        if (s) JS_FreeCString(ctx, s); JS_FreeValue(ctx, e);
    } else {
        const char* s = JS_ToCString(ctx, v); kopiere(A.out, A.max, s ? s : "(kein Text)"); if (s) JS_FreeCString(ctx, s);
    }
    JS_FreeValue(ctx, v); JS_FreeContext(ctx); JS_FreeRuntime(rt);
}
int qjs_selbsttest(const char* src, char* out, int max) {
    qg_init(); A.src = src; A.out = out; A.max = max; out[0] = 0;
    int ok = qg_aufruf(lauf, 0);
    qg_alles_freigeben();
    if (!ok) { kopiere(out, max, "abort() in der Engine"); return 0; }
    return 1;
}
