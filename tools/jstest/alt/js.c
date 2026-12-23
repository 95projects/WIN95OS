/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
/*
 * Minimale JavaScript-Engine -- siehe js.h fuer Umfang und Grenzen.
 * Aufbau: Lexer -> Parser (Syntaxbaum im Engine-Speicher) -> Baum-Interpreter. Alles liegt in einem Speicherbereich
 * ("Arena"), der mit js_frei() auf einmal zurueckgegeben wird. Zahlen sind Ganzzahlen (kein Gleitkomma im Kernel).
 */
#ifdef JS_HOST
#include <stdlib.h>
#include <string.h>
#define JS_ALLOC(n) malloc(n)
#define JS_FREE(p)  free(p)
#else
#include "heap.h"
#include "string.h"
static int js_strncmp(const char* a, const char* b, size_t n) { for (; n; n--, a++, b++) { if (*a != *b) return (unsigned char)*a - (unsigned char)*b; if (!*a) return 0; } return 0; }
#define strncmp js_strncmp
#define JS_ALLOC(n) kmalloc(n)
#define JS_FREE(p)  kfree(p)
#endif
#include "js.h"

#define MAXSTR (1 << 20)

typedef struct js_prop { const char* name; js_val v; struct js_prop* next; } js_prop;
typedef struct scope { js_prop* vars; struct scope* parent; js_val thisv; int has_this; } scope;
typedef struct node node;

struct js_obj {
    int cls;
    js_prop* props;
    js_obj* proto;
    js_val* arr; int alen, acap;     /* JC_ARR */
    node* fn; scope* sc;             /* JC_FUNC */
    js_native_fn nat;                /* JC_NATIVE */
    void* host; int hart;            /* JC_HOST */
};

typedef struct blk { struct blk* next; size_t used, cap; } blk;
typedef struct timer { int id; js_val fn; unsigned long long due, iv; int aktiv; struct timer* next; } timer;

struct js_ctx {
    const js_wirt* w;
    blk* blocks; size_t total; int oom;
    long long steps; char* stackbase; int depth, calldepth;
    char err[260]; int nerr;
    int thrown, fatal; js_val exc; js_val ret;
    int line;
    scope* global;
    js_obj *p_obj, *p_arr, *p_str, *p_fn, *p_num;
    timer* timers; int timer_id; unsigned long long rnd; int strtiefe;
    char sink[65536] __attribute__((aligned(16)));
};

static js_val U = { JT_UNDEF, { 0 } };
js_val js_undef(void) { return U; }
js_val js_null(void) { js_val v; v.t = JT_NULL; v.u.n = 0; return v; }
js_val js_bool(int b) { js_val v; v.t = JT_BOOL; v.u.n = b != 0; return v; }
js_val js_zahl(long long n) { js_val v; v.t = JT_NUM; v.u.n = n; return v; }
js_val js_objval(js_obj* o) { js_val v; v.t = JT_OBJ; v.u.o = o; return v; }
static js_val nan_val(void) { js_val v; v.t = JT_NAN; v.u.n = 0; return v; }
static js_val strv(const char* s) { js_val v; v.t = JT_STR; v.u.s = s; return v; }

/* ───────── Speicher ───────── */
void* js_mem(js_ctx* c, size_t n) {
    n = (n + 7) & ~(size_t)7;
    if (c->oom || c->total + n > JS_SPEICHER_MAX) {
        c->oom = 1; c->fatal = 1; c->thrown = 1;
        if (!c->nerr) { strcpy(c->err, "Das Skript hat das Speicherlimit erreicht und wurde beendet."); c->nerr = 1; }
        if (n <= sizeof c->sink) { memset(c->sink, 0, n); return c->sink; }
        return 0;
    }
    blk* b = c->blocks;
    if (!b || b->used + n > b->cap) {
        size_t cap = n > 32768 ? n : 65536;
        blk* nb = (blk*)JS_ALLOC(sizeof(blk) + cap);
        if (!nb) { c->oom = 1; c->fatal = 1; c->thrown = 1; if (!c->nerr) { strcpy(c->err, "Zu wenig Speicher fuer das Skript."); c->nerr = 1; } if (n <= sizeof c->sink) { memset(c->sink, 0, n); return c->sink; } return 0; }
        nb->next = c->blocks; nb->used = 0; nb->cap = cap; c->blocks = nb; b = nb;
    }
    void* p = (char*)(b + 1) + b->used; b->used += n; c->total += n;
    memset(p, 0, n);
    return p;
}
static char* sdup_n(js_ctx* c, const char* s, size_t n) { char* d = (char*)js_mem(c, n + 1); if (!d) return (char*)""; memcpy(d, s, n); d[n] = 0; return d; }
static char* sdup(js_ctx* c, const char* s) { return sdup_n(c, s, strlen(s)); }
js_val js_str(js_ctx* c, const char* s) { return strv(sdup(c, s ? s : "")); }

/* ───────── Fehler ───────── */
static void fehler_text(js_ctx* c, const char* a, const char* b) {
    if (c->nerr) return;
    size_t n = 0; c->err[0] = 0;
    for (const char* p = a; *p && n < 200; p++) c->err[n++] = *p;
    if (b) { c->err[n++] = ':'; c->err[n++] = ' '; for (const char* p = b; *p && n < 230; p++) c->err[n++] = *p; }
    const char* z = " (Zeile "; for (const char* p = z; *p; p++) c->err[n++] = *p;
    char t[12]; int tn = 0; int l = c->line; if (l <= 0) l = 1; while (l) { t[tn++] = (char)('0' + l % 10); l /= 10; } while (tn) c->err[n++] = t[--tn];
    c->err[n++] = ')'; c->err[n] = 0; c->nerr = 1;
}
static js_val to_str_v(js_ctx* c, js_val v);
static js_val to_str_obj(js_ctx* c, js_val v);
static js_obj* obj_neu_cls(js_ctx* c, int cls, js_obj* proto) { js_obj* o = (js_obj*)js_mem(c, sizeof *o); if (!o) return c->p_obj; o->cls = cls; o->proto = proto; return o; }
js_obj* js_obj_neu(js_ctx* c, int cls) { return obj_neu_cls(c, cls, cls == JC_ARR ? c->p_arr : (cls == JC_OBJ ? c->p_obj : c->p_fn)); }
static void prop_set(js_ctx* c, js_obj* o, const char* name, js_val v) {
    for (js_prop* p = o->props; p; p = p->next) if (!strcmp(p->name, name)) { p->v = v; return; }
    js_prop* p = (js_prop*)js_mem(c, sizeof *p); if (!p) return;
    p->name = sdup(c, name); p->v = v; p->next = o->props; o->props = p;
}
static int prop_find(js_obj* o, const char* name, js_val* out) {
    for (; o; o = o->proto) for (js_prop* p = o->props; p; p = p->next) if (!strcmp(p->name, name)) { if (out) *out = p->v; return 1; }
    return 0;
}
static js_val throw_err(js_ctx* c, const char* art, const char* msg) {
    if (c->thrown) return U;
    js_obj* e = obj_neu_cls(c, JC_OBJ, c->p_obj);
    prop_set(c, e, "name", js_str(c, art)); prop_set(c, e, "message", js_str(c, msg));
    c->thrown = 1; c->exc = js_objval(e);
    fehler_text(c, art, msg);   /* nur falls niemand faengt, wird er gemeldet; bei try/catch wird nerr zurueckgesetzt */
    return U;
}
static void fatal(js_ctx* c, const char* msg) {
    if (!c->fatal) { c->fatal = 1; c->thrown = 1; c->nerr = 0; fehler_text(c, msg, 0); }
}

/* ───────── Wertumwandlung ───────── */
static void int_str(long long n, char* out) {
    char t[24]; int k = 0; unsigned long long u = n < 0 ? 0ULL - (unsigned long long)n : (unsigned long long)n;
    if (!u) t[k++] = '0'; while (u) { t[k++] = (char)('0' + u % 10); u /= 10; }
    int o = 0; if (n < 0) out[o++] = '-'; while (k) out[o++] = t[--k]; out[o] = 0;
}
static int is_ws(char ch) { return ch == ' ' || ch == '\t' || ch == '\n' || ch == '\r' || ch == '\v' || ch == '\f'; }
static js_val str_zahl(const char* s) {
    while (is_ws(*s)) s++;
    int neg = 0; const char* p = s;
    if (*p == '-') { neg = 1; p++; } else if (*p == '+') p++;
    long long n = 0; int any = 0;
    if (p[0] == '0' && (p[1] == 'x' || p[1] == 'X') && !neg) {
        p += 2; while (1) { int d; char ch = *p; if (ch >= '0' && ch <= '9') d = ch - '0'; else if (ch >= 'a' && ch <= 'f') d = ch - 'a' + 10; else if (ch >= 'A' && ch <= 'F') d = ch - 'A' + 10; else break; n = n * 16 + d; p++; any = 1; }
    } else {
        while (*p >= '0' && *p <= '9') { n = n * 10 + (*p - '0'); p++; any = 1; }
        if (*p == '.') { p++; while (*p >= '0' && *p <= '9') { p++; any = 1; } }
    }
    while (is_ws(*p)) p++;
    if (!any) return *s == 0 || *p == 0 ? (p == s || !*s ? js_zahl(0) : nan_val()) : nan_val();
    if (*p) return nan_val();
    return js_zahl(neg ? -n : n);
}
long long js_zu_zahl(js_ctx* c, js_val v, int* ok) {
    if (ok) *ok = 1;
    switch (v.t) {
    case JT_NUM: case JT_BOOL: return v.u.n;
    case JT_NULL: return 0;
    case JT_STR: { js_val r = str_zahl(v.u.s); if (r.t == JT_NAN) { if (ok) *ok = 0; return 0; } return r.u.n; }
    case JT_OBJ: { if (v.u.o->cls == JC_ARR && v.u.o->alen == 0) return 0; if (v.u.o->cls == JC_ARR && v.u.o->alen == 1) return js_zu_zahl(c, v.u.o->arr[0], ok); }
    /* fallthrough */
    default: if (ok) *ok = 0; return 0;
    }
}
static js_val to_num_v(js_ctx* c, js_val v) { int ok; long long n = js_zu_zahl(c, v, &ok); return ok ? js_zahl(n) : nan_val(); }
int js_wahr(js_val v) {
    switch (v.t) {
    case JT_UNDEF: case JT_NULL: case JT_NAN: return 0;
    case JT_BOOL: case JT_NUM: return v.u.n != 0;
    case JT_STR: return v.u.s[0] != 0;
    default: return 1;
    }
}
int js_ist_funktion(js_val v) { return v.t == JT_OBJ && (v.u.o->cls == JC_FUNC || v.u.o->cls == JC_NATIVE); }
static js_val call_fn(js_ctx* c, js_val f, js_val self, int argc, js_val* argv);
static js_val get_prop(js_ctx* c, js_val o, const char* name);
static char* cat(js_ctx* c, const char* a, const char* b) {
    size_t la = strlen(a), lb = strlen(b);
    if (la + lb > MAXSTR) { throw_err(c, "RangeError", "Text zu lang"); return (char*)""; }
    char* r = (char*)js_mem(c, la + lb + 1); if (!r) return (char*)""; memcpy(r, a, la); memcpy(r + la, b, lb + 1); return r;
}
static js_val json_str(js_ctx* c, js_val v, int tief, int* ausgelassen);
static js_val to_str_v(js_ctx* c, js_val v) {
    char t[24];
    switch (v.t) {
    case JT_UNDEF: return strv("undefined");
    case JT_NULL: return strv("null");
    case JT_BOOL: return strv(v.u.n ? "true" : "false");
    case JT_NAN: return strv("NaN");
    case JT_NUM: int_str(v.u.n, t); return js_str(c, t);
    case JT_STR: return v;
    default: {
        js_obj* o = v.u.o;
        if (o->cls == JC_FUNC || o->cls == JC_NATIVE) return strv("function () { ... }");
        if (c->strtiefe >= 12) { throw_err(c, "RangeError", "Objekt verweist auf sich selbst (Umwandlung in Text)"); return strv(""); }
        c->strtiefe++;
        js_val rr = to_str_obj(c, v); c->strtiefe--; return rr;
    }
    }
}
static js_val to_str_obj(js_ctx* c, js_val v) {
    {
        js_obj* o = v.u.o;
        if (o->cls == JC_ARR) {
            char* r = (char*)""; for (int i = 0; i < o->alen && !c->thrown; i++) {
                if (i) r = cat(c, r, ",");
                if (o->arr[i].t != JT_UNDEF && o->arr[i].t != JT_NULL) r = cat(c, r, to_str_v(c, o->arr[i]).u.s);
            } return strv(r);
        }
        js_val f = get_prop(c, v, "toString");
        if (js_ist_funktion(f) && f.u.o->cls == JC_FUNC) { js_val r = call_fn(c, f, v, 0, 0); if (r.t != JT_OBJ) return to_str_v(c, r); }
        if (o->cls == JC_HOST) return strv("[object HTMLElement]");
        js_val nm, ms; if (prop_find(o, "message", &ms) && prop_find(o, "name", &nm)) { char* r = cat(c, to_str_v(c, nm).u.s, ": "); return strv(cat(c, r, to_str_v(c, ms).u.s)); }
        return strv("[object Object]");
    }
}
const char* js_zu_str(js_ctx* c, js_val v) { return to_str_v(c, v).u.s; }

/* ───────── Eigenschaften lesen/schreiben ───────── */
static int idx_von(const char* s, int* out) {
    if (!*s || (s[0] == '0' && s[1])) return 0; int n = 0;
    for (; *s; s++) { if (*s < '0' || *s > '9') return 0; n = n * 10 + (*s - '0'); if (n > 50000000) return 0; }
    *out = n; return 1;
}
static js_val get_prop(js_ctx* c, js_val ov, const char* name) {
    int ix;
    if (ov.t == JT_STR) {
        if (!strcmp(name, "length")) return js_zahl((long long)strlen(ov.u.s));
        if (idx_von(name, &ix)) { if ((size_t)ix < strlen(ov.u.s)) { char t[2] = { ov.u.s[ix], 0 }; return js_str(c, t); } return U; }
        js_val r; return prop_find(c->p_str, name, &r) ? r : U;
    }
    if (ov.t == JT_NUM || ov.t == JT_NAN || ov.t == JT_BOOL) { js_val r; return prop_find(c->p_num, name, &r) ? r : U; }
    if (ov.t != JT_OBJ) { throw_err(c, "TypeError", ov.t == JT_NULL ? "Eigenschaft von null gelesen" : "Eigenschaft von undefined gelesen"); return U; }
    js_obj* o = ov.u.o; js_val r;
    if (o->cls == JC_ARR) {
        if (!strcmp(name, "length")) return js_zahl(o->alen);
        if (idx_von(name, &ix)) return ix < o->alen ? o->arr[ix] : U;
    }
    if (o->cls == JC_HOST && c->w && c->w->lesen && c->w->lesen(c, o, name, &r)) return r;
    if (o->cls == JC_FUNC && !strcmp(name, "prototype") && !prop_find(o, "prototype", 0)) { js_obj* p = obj_neu_cls(c, JC_OBJ, c->p_obj); prop_set(c, o, "prototype", js_objval(p)); return js_objval(p); }
    if (prop_find(o, name, &r)) return r;
    if (o->cls == JC_FUNC || o->cls == JC_NATIVE) { if (prop_find(c->p_fn, name, &r)) return r; }
    return U;
}
static void arr_grow(js_ctx* c, js_obj* a, int need) {
    if (need <= a->acap) return;
    int nc = a->acap ? a->acap * 2 : 8; while (nc < need) nc *= 2;
    js_val* na = (js_val*)js_mem(c, (size_t)nc * sizeof(js_val)); if (!na) return;
    if (a->alen) memcpy(na, a->arr, (size_t)a->alen * sizeof(js_val));
    a->arr = na; a->acap = nc;
}
void js_array_push(js_ctx* c, js_obj* a, js_val v) { arr_grow(c, a, a->alen + 1); if (a->alen < a->acap) a->arr[a->alen++] = v; }
js_obj* js_array_neu(js_ctx* c) { return obj_neu_cls(c, JC_ARR, c->p_arr); }
static void set_prop(js_ctx* c, js_val ov, const char* name, js_val v) {
    int ix;
    if (ov.t != JT_OBJ) { if (ov.t == JT_NULL || ov.t == JT_UNDEF) throw_err(c, "TypeError", "Eigenschaft von null/undefined gesetzt"); return; }
    js_obj* o = ov.u.o;
    if (o->cls == JC_ARR) {
        if (!strcmp(name, "length")) { int ok; long long n = js_zu_zahl(c, v, &ok); if (ok && n >= 0 && n < 50000000) { if (n > o->alen) { arr_grow(c, o, (int)n); if (n <= o->acap) { for (int i = o->alen; i < n; i++) o->arr[i] = U; o->alen = (int)n; } } else o->alen = (int)n; } return; }
        if (idx_von(name, &ix)) { if (ix >= o->alen) { if (ix > o->alen + 100000) { throw_err(c, "RangeError", "Array-Index zu gross"); return; } arr_grow(c, o, ix + 1); if (ix >= o->acap) return; for (int i = o->alen; i < ix; i++) o->arr[i] = U; o->alen = ix + 1; } o->arr[ix] = v; return; }
    }
    if (o->cls == JC_HOST && c->w && c->w->schreiben && c->w->schreiben(c, o, name, v)) return;
    prop_set(c, o, name, v);
}
void js_setzen(js_ctx* c, js_obj* o, const char* name, js_val v) { prop_set(c, o, name, v); }
js_val js_holen(js_ctx* c, js_obj* o, const char* name) { return get_prop(c, js_objval(o), name); }
js_obj* js_wirt_neu(js_ctx* c, void* wirt, int art) { js_obj* o = obj_neu_cls(c, JC_HOST, c->p_obj); o->host = wirt; o->hart = art; return o; }
int js_obj_art(js_obj* o) { return o->hart; }
void* js_obj_host(js_obj* o) { return o->host; }
void js_obj_host_setzen(js_obj* o, void* p) { o->host = p; }
void* js_wirt_zeiger(js_val v, int* art) { if (v.t == JT_OBJ && v.u.o->cls == JC_HOST) { if (art) *art = v.u.o->hart; return v.u.o->host; } return 0; }
js_val js_native(js_ctx* c, js_native_fn f) { js_obj* o = obj_neu_cls(c, JC_NATIVE, c->p_fn); o->nat = f; return js_objval(o); }
void js_global_setzen(js_ctx* c, const char* name, js_val v) {
    for (js_prop* p = c->global->vars; p; p = p->next) if (!strcmp(p->name, name)) { p->v = v; return; }
    js_prop* p = (js_prop*)js_mem(c, sizeof *p); if (!p) return; p->name = sdup(c, name); p->v = v; p->next = c->global->vars; c->global->vars = p;
}
js_val js_global_holen(js_ctx* c, const char* name) { for (js_prop* p = c->global->vars; p; p = p->next) if (!strcmp(p->name, name)) return p->v; return U; }

/* ═══════════════════════ Lexer ═══════════════════════ */
enum { T_EOF, T_NUM, T_STR, T_ID, T_P, T_TPL };
static const char* const PUNCT[] = { ">>>=", "===", "!==", ">>>", "<<=", ">>=", "...", "=>", "==", "!=", "<=", ">=", "&&", "||", "++", "--", "+=", "-=", "*=", "/=", "%=", "&=", "|=", "^=", "<<", ">>", 0 };
#define P(i) (256 + (i))
enum { P_SHRU_A = 256, P_SEQ, P_SNE, P_SHRU, P_SHL_A, P_SHR_A, P_ELL, P_ARROW, P_EQ, P_NE, P_LE, P_GE, P_AND, P_OR, P_INC, P_DEC, P_ADD_A, P_SUB_A, P_MUL_A, P_DIV_A, P_MOD_A, P_AND_A, P_OR_A, P_XOR_A, P_SHL, P_SHR };

typedef struct { const char* src; const char* p; int line; int kind; int op; char* str; long long num; int nl; int tline; } lex;
typedef struct { lex L; js_ctx* c; int err; node** vars; int* uses_args; int tiefe; } parser;

static int is_idc(char ch) { return (ch >= 'a' && ch <= 'z') || (ch >= 'A' && ch <= 'Z') || ch == '_' || ch == '$' || (ch >= '0' && ch <= '9') || (unsigned char)ch >= 0x80; }
static void perr(parser* ps, const char* msg) { if (!ps->err) { ps->err = 1; ps->c->line = ps->L.tline; fehler_text(ps->c, "SyntaxError", msg); } }
static int hexw(char ch) { if (ch >= '0' && ch <= '9') return ch - '0'; if (ch >= 'a' && ch <= 'f') return ch - 'a' + 10; if (ch >= 'A' && ch <= 'F') return ch - 'A' + 10; return -1; }
/* Escape-Folge ab p (nach dem Backslash) lesen; schreibt ein Byte */
static const char* esc_lesen(const char* p, char* out) {
    char ch = *p++;
    switch (ch) {
    case 'n': *out = '\n'; break; case 't': *out = '\t'; break; case 'r': *out = '\r'; break; case 'b': *out = '\b'; break;
    case 'f': *out = '\f'; break; case 'v': *out = '\v'; break; case '0': *out = 0; break;
    case 'x': { int a = hexw(p[0]), b = a >= 0 ? hexw(p[1]) : -1; if (b >= 0) { *out = (char)(a * 16 + b); p += 2; } else *out = 'x'; break; }
    case 'u': { int v = 0, k = 0; while (k < 4 && hexw(p[k]) >= 0) { v = v * 16 + hexw(p[k]); k++; } if (k == 4) { p += 4; *out = v < 256 ? (char)v : '?'; } else *out = 'u'; break; }
    default: *out = ch; break;
    }
    return p;
}
static void lex_next(parser* ps) {
    lex* L = &ps->L; const char* p = L->p; L->nl = 0;
    for (;;) {
        if (*p == '\n') { L->line++; L->nl = 1; p++; }
        else if (is_ws(*p)) p++;
        else if (p[0] == '/' && p[1] == '/') { while (*p && *p != '\n') p++; }
        else if (p[0] == '/' && p[1] == '*') { p += 2; while (*p && !(p[0] == '*' && p[1] == '/')) { if (*p == '\n') { L->line++; L->nl = 1; } p++; } if (*p) p += 2; }
        else if (p[0] == '<' && p[1] == '!' && p[2] == '-' && p[3] == '-') { while (*p && *p != '\n') p++; }   /* <!-- am Skriptanfang */
        else break;
    }
    L->tline = L->line; L->str = 0; L->op = 0;
    if (!*p) { L->kind = T_EOF; L->p = p; return; }
    char ch = *p;
    if ((ch >= '0' && ch <= '9') || (ch == '.' && p[1] >= '0' && p[1] <= '9')) {
        long long n = 0;
        if (ch == '0' && (p[1] == 'x' || p[1] == 'X')) { p += 2; while (hexw(*p) >= 0) { n = n * 16 + hexw(*p); p++; } }
        else {
            while (*p >= '0' && *p <= '9') { n = n * 10 + (*p - '0'); p++; }
            if (*p == '.') { p++; while (*p >= '0' && *p <= '9') p++; }
            if (*p == 'e' || *p == 'E') { const char* q = p + 1; int neg = 0; if (*q == '-') { neg = 1; q++; } else if (*q == '+') q++; if (*q >= '0' && *q <= '9') { int e = 0; while (*q >= '0' && *q <= '9') { if (e < 30) e = e * 10 + (*q - '0'); q++; } p = q; while (e-- > 0) { if (neg) n /= 10; else n *= 10; } } }
        }
        L->kind = T_NUM; L->num = n; L->p = p; return;
    }
    if (is_idc(ch)) { const char* s = p; while (is_idc(*p)) p++; L->kind = T_ID; L->str = sdup_n(ps->c, s, (size_t)(p - s)); L->p = p; return; }
    if (ch == '"' || ch == '\'') {
        char q = ch; p++; const char* s = p; size_t n = 0;
        char* buf = (char*)js_mem(ps->c, 1);   /* Grenze erst unten bekannt: zweimal laufen */
        (void)buf;
        const char* t = p; while (*t && *t != q && *t != '\n') { if (*t == '\\' && t[1]) t++; t++; n++; }
        char* d = (char*)js_mem(ps->c, n + 2); size_t o = 0;
        while (*p && *p != q && *p != '\n') {
            if (*p == '\\') { p++; if (*p == '\n') { L->line++; p++; continue; } char e; p = esc_lesen(p, &e); d[o++] = e; }
            else d[o++] = *p++;
        }
        (void)s; d[o] = 0;
        if (*p != q) perr(ps, "Text nicht beendet"); else p++;
        L->kind = T_STR; L->str = d; L->p = p; return;
    }
    if (ch == '`') {
        p++; const char* s = p; int depth = 0;
        while (*p && !(*p == '`' && depth == 0)) { if (*p == '\n') L->line++; if (*p == '\\' && p[1]) p++; else if (p[0] == '$' && p[1] == '{') { depth++; p++; } else if (*p == '}' && depth > 0) depth--; p++; }
        L->str = sdup_n(ps->c, s, (size_t)(p - s)); if (*p) p++; else perr(ps, "Vorlagentext nicht beendet");
        L->kind = T_TPL; L->p = p; return;
    }
    for (int i = 0; PUNCT[i]; i++) { size_t n = strlen(PUNCT[i]); if (!strncmp(p, PUNCT[i], n)) { L->kind = T_P; L->op = P(i); L->p = p + n; return; } }
    L->kind = T_P; L->op = (unsigned char)ch; L->p = p + 1;
}

/* ═══════════════════════ Syntaxbaum ═══════════════════════ */
enum { N_NUM, N_STR, N_BOOL, N_NULL, N_UNDEF, N_ID, N_THIS, N_ARR, N_OBJ, N_FUNC, N_MEMBER, N_INDEX, N_CALL, N_NEW, N_UN, N_UPD, N_BIN, N_LOG, N_COND, N_ASSIGN, N_SEQ,
       N_VAR, N_EXPR, N_IF, N_FOR, N_FORIN, N_WHILE, N_DO, N_RET, N_BRK, N_CONT, N_THROW, N_TRY, N_SWITCH, N_CASE, N_BLOCK, N_FUNCDECL, N_EMPTY, N_PROP };
struct node { int type, line, op, flag; long long num; const char* str; node *a, *b, *c, *d, *next; };
static node* nn(parser* ps, int type) { node* n = (node*)js_mem(ps->c, sizeof *n); if (!n) { ps->err = 1; static node dummy; return &dummy; } n->type = type; n->line = ps->L.tline; return n; }

static int is_p(parser* ps, int op) { return ps->L.kind == T_P && ps->L.op == op; }
static int is_kw(parser* ps, const char* k) { return ps->L.kind == T_ID && !strcmp(ps->L.str, k); }
static int eat_p(parser* ps, int op) { if (is_p(ps, op)) { lex_next(ps); return 1; } return 0; }
static int eat_kw(parser* ps, const char* k) { if (is_kw(ps, k)) { lex_next(ps); return 1; } return 0; }
static void need_p(parser* ps, int op, const char* msg) { if (!eat_p(ps, op)) perr(ps, msg); }
static node* parse_expr(parser* ps);
static node* parse_assign(parser* ps);
static node* parse_stmt(parser* ps);
static node* parse_block_body(parser* ps);

static const char* const RESERVED[] = { "var", "let", "const", "function", "return", "if", "else", "for", "while", "do", "break", "continue", "new", "delete", "typeof", "void", "in", "instanceof", "this", "null", "true", "false", "try", "catch", "finally", "throw", "switch", "case", "default", "class", "of", 0 };
static int reserviert(const char* s) { for (int i = 0; RESERVED[i]; i++) if (!strcmp(s, RESERVED[i])) return strcmp(s, "of") != 0; return 0; }

static node* parse_function(parser* ps, int arrow, const char* name) {
    node* f = nn(ps, N_FUNC); f->str = name ? name : ""; f->flag = arrow ? 1 : 0;
    node** pt = &f->a; node* vars = 0; int uses = 0;
    node** sv = ps->vars; int* su = ps->uses_args; ps->vars = &vars; ps->uses_args = &uses;
    if (arrow && ps->L.kind == T_ID) { node* p = nn(ps, N_ID); p->str = ps->L.str; *pt = p; lex_next(ps); }
    else {
        need_p(ps, '(', "( erwartet");
        while (!is_p(ps, ')') && !ps->err) {
            if (ps->L.kind != T_ID) { perr(ps, "Parametername erwartet"); break; }
            node* p = nn(ps, N_ID); p->str = ps->L.str; *pt = p; pt = &p->next; lex_next(ps);
            if (!eat_p(ps, ',')) break;
        }
        need_p(ps, ')', ") erwartet");
    }
    if (arrow) {
        need_p(ps, P_ARROW, "=> erwartet");
        if (is_p(ps, '{')) { lex_next(ps); f->b = parse_block_body(ps); }
        else { node* r = nn(ps, N_RET); r->a = parse_assign(ps); f->b = r; }
    } else { need_p(ps, '{', "{ erwartet"); f->b = parse_block_body(ps); }
    f->c = vars; f->op = uses;
    ps->vars = sv; ps->uses_args = su;
    return f;
}
/* Anweisungen bis zur schliessenden Klammer (die oeffnende ist schon gelesen) */
static node* parse_block_body(parser* ps) {
    node* first = 0; node** t = &first;
    while (!is_p(ps, '}') && ps->L.kind != T_EOF && !ps->err) { node* s = parse_stmt(ps); if (s) { *t = s; while (s->next) s = s->next; t = &s->next; } }
    need_p(ps, '}', "} erwartet");
    return first;
}

static node* parse_template(parser* ps, const char* raw) {
    /* in Teile zerlegen: Text und ${ausdruck}; Ergebnis: ""+t1+e1+t2... */
    node* acc = nn(ps, N_STR); acc->str = "";
    const char* p = raw;
    while (*p && !ps->err) {
        char* d = (char*)js_mem(ps->c, strlen(p) + 1); size_t o = 0;
        while (*p && !(p[0] == '$' && p[1] == '{')) { if (*p == '\\' && p[1]) { p++; char e; p = esc_lesen(p, &e); d[o++] = e; } else d[o++] = *p++; }
        d[o] = 0;
        if (o) { node* s = nn(ps, N_STR); s->str = d; node* b = nn(ps, N_BIN); b->op = '+'; b->a = acc; b->b = s; acc = b; }
        if (*p) {
            p += 2; const char* s = p; int depth = 0;
            while (*p && !(*p == '}' && depth == 0)) { if (*p == '{') depth++; else if (*p == '}') depth--; p++; }
            char* ex = sdup_n(ps->c, s, (size_t)(p - s)); if (*p) p++;
            parser sub = *ps; sub.L.src = ex; sub.L.p = ex; lex_next(&sub);
            node* e = parse_expr(&sub); if (sub.err) { ps->err = 1; return acc; }
            node* b = nn(ps, N_BIN); b->op = '+'; b->a = acc; b->b = e; acc = b;
        }
    }
    return acc;
}

static int arrow_voraus(parser* ps) {
    /* aktuelles Token ist '(' : passende ')' suchen, danach '=>' ? */
    parser sv = *ps; int depth = 0, ok = 0;
    for (;;) {
        if (ps->L.kind == T_EOF) break;
        if (is_p(ps, '(')) depth++;
        else if (is_p(ps, ')')) { depth--; if (depth == 0) { lex_next(ps); ok = is_p(ps, P_ARROW); break; } }
        lex_next(ps);
    }
    int e = ps->err; *ps = sv; ps->err = e; return ok;
}

static node* parse_primary(parser* ps) {
    node* n;
    if (++ps->tiefe > 120) { perr(ps, "Ausdruck zu tief verschachtelt"); ps->tiefe--; return nn(ps, N_UNDEF); }
    switch (ps->L.kind) {
    case T_NUM: n = nn(ps, N_NUM); n->num = ps->L.num; lex_next(ps); break;
    case T_STR: n = nn(ps, N_STR); n->str = ps->L.str; lex_next(ps); break;
    case T_TPL: { const char* raw = ps->L.str; lex_next(ps); n = parse_template(ps, raw); break; }
    case T_ID: {
        const char* s = ps->L.str;
        if (!strcmp(s, "function")) { lex_next(ps); const char* nm = 0; if (ps->L.kind == T_ID && !is_p(ps, '(')) { nm = ps->L.str; lex_next(ps); } n = parse_function(ps, 0, nm); break; }
        if (!strcmp(s, "true") || !strcmp(s, "false")) { n = nn(ps, N_BOOL); n->num = s[0] == 't'; lex_next(ps); break; }
        if (!strcmp(s, "null")) { n = nn(ps, N_NULL); lex_next(ps); break; }
        if (!strcmp(s, "this")) { n = nn(ps, N_THIS); lex_next(ps); break; }
        if (!strcmp(s, "class")) { perr(ps, "class wird nicht unterstuetzt"); n = nn(ps, N_UNDEF); break; }
        if (reserviert(s)) { perr(ps, "unerwartetes Schluesselwort"); n = nn(ps, N_UNDEF); break; }
        lex_next(ps);
        if (is_p(ps, P_ARROW)) {   /* x => ... */
            /* Parameter zurueckgeben: Lexer steht auf '=>' -- Funktion mit einem Parameter bauen */
            node* f = nn(ps, N_FUNC); f->str = ""; f->flag = 1; node* p = nn(ps, N_ID); p->str = s; f->a = p;
            node* vars = 0; int uses = 0; node** sv = ps->vars; int* su = ps->uses_args; ps->vars = &vars; ps->uses_args = &uses;
            lex_next(ps);
            if (is_p(ps, '{')) { lex_next(ps); f->b = parse_block_body(ps); } else { node* r = nn(ps, N_RET); r->a = parse_assign(ps); f->b = r; }
            f->c = vars; f->op = uses; ps->vars = sv; ps->uses_args = su; n = f; break;
        }
        n = nn(ps, N_ID); n->str = s;
        if (!strcmp(s, "arguments") && ps->uses_args) *ps->uses_args = 1;
        break;
    }
    case T_P:
        if (ps->L.op == '(') {
            if (arrow_voraus(ps)) { n = parse_function(ps, 1, 0); break; }
            lex_next(ps); n = parse_expr(ps); need_p(ps, ')', ") erwartet"); break;
        }
        if (ps->L.op == '[') {
            lex_next(ps); n = nn(ps, N_ARR); node** t = &n->a;
            while (!is_p(ps, ']') && !ps->err) { if (is_p(ps, ',')) { lex_next(ps); node* u = nn(ps, N_UNDEF); *t = u; t = &u->next; continue; } node* e = parse_assign(ps); *t = e; t = &e->next; if (!eat_p(ps, ',')) break; }
            need_p(ps, ']', "] erwartet"); break;
        }
        if (ps->L.op == '{') {
            lex_next(ps); n = nn(ps, N_OBJ); node** t = &n->a;
            while (!is_p(ps, '}') && !ps->err) {
                node* pr = nn(ps, N_PROP);
                if (ps->L.kind == T_ID || ps->L.kind == T_STR) pr->str = ps->L.str;
                else if (ps->L.kind == T_NUM) { char tb[24]; int_str(ps->L.num, tb); pr->str = sdup(ps->c, tb); }
                else { perr(ps, "Eigenschaftsname erwartet"); break; }
                int war_id = ps->L.kind == T_ID; lex_next(ps);
                if (eat_p(ps, ':')) pr->a = parse_assign(ps);
                else if (is_p(ps, '(')) pr->a = parse_function(ps, 0, pr->str);
                else if (war_id) { node* id = nn(ps, N_ID); id->str = pr->str; pr->a = id; }
                else { perr(ps, ": erwartet"); break; }
                *t = pr; t = &pr->next;
                if (!eat_p(ps, ',')) break;
            }
            need_p(ps, '}', "} erwartet"); break;
        }
        if (ps->L.op == '/') { perr(ps, "Regulaere Ausdruecke werden nicht unterstuetzt"); n = nn(ps, N_UNDEF); break; }
        perr(ps, "unerwartetes Zeichen"); n = nn(ps, N_UNDEF); break;
    default: perr(ps, "Ausdruck erwartet"); n = nn(ps, N_UNDEF); break;
    }
    ps->tiefe--;
    return n;
}
static node* parse_call_tail(parser* ps, node* e, int mit_call) {
    for (;;) {
        if (ps->err) return e;
        if (is_p(ps, '.')) { lex_next(ps); if (ps->L.kind != T_ID) { perr(ps, "Name nach . erwartet"); return e; } node* m = nn(ps, N_MEMBER); m->a = e; m->str = ps->L.str; lex_next(ps); e = m; }
        else if (is_p(ps, '[')) { lex_next(ps); node* m = nn(ps, N_INDEX); m->a = e; m->b = parse_expr(ps); need_p(ps, ']', "] erwartet"); e = m; }
        else if (mit_call && is_p(ps, '(')) {
            lex_next(ps); node* cl = nn(ps, N_CALL); cl->a = e; node** t = &cl->b;
            while (!is_p(ps, ')') && !ps->err) { node* a = parse_assign(ps); *t = a; t = &a->next; if (!eat_p(ps, ',')) break; }
            need_p(ps, ')', ") erwartet"); e = cl;
        } else return e;
    }
}
static node* parse_unary(parser* ps);
static node* parse_postfix(parser* ps) {
    node* e;
    if (is_kw(ps, "new")) {
        lex_next(ps); node* nw = nn(ps, N_NEW);
        node* ziel = parse_primary(ps); ziel = parse_call_tail(ps, ziel, 0); nw->a = ziel; node** t = &nw->b;
        if (eat_p(ps, '(')) { while (!is_p(ps, ')') && !ps->err) { node* a = parse_assign(ps); *t = a; t = &a->next; if (!eat_p(ps, ',')) break; } need_p(ps, ')', ") erwartet"); }
        e = parse_call_tail(ps, nw, 1);
    } else e = parse_call_tail(ps, parse_primary(ps), 1);
    if ((is_p(ps, P_INC) || is_p(ps, P_DEC)) && !ps->L.nl) { node* u = nn(ps, N_UPD); u->op = is_p(ps, P_INC) ? 1 : -1; u->a = e; u->flag = 0; lex_next(ps); return u; }
    return e;
}
static node* parse_unary(parser* ps) {
    if (++ps->tiefe > 120) { perr(ps, "Ausdruck zu tief verschachtelt"); ps->tiefe--; return nn(ps, N_UNDEF); }
    node* r;
    if (ps->L.kind == T_P && (ps->L.op == '!' || ps->L.op == '-' || ps->L.op == '+' || ps->L.op == '~')) { node* u = nn(ps, N_UN); u->op = ps->L.op; lex_next(ps); u->a = parse_unary(ps); r = u; }
    else if (is_p(ps, P_INC) || is_p(ps, P_DEC)) { node* u = nn(ps, N_UPD); u->op = is_p(ps, P_INC) ? 1 : -1; u->flag = 1; lex_next(ps); u->a = parse_unary(ps); r = u; }
    else if (is_kw(ps, "typeof") || is_kw(ps, "void") || is_kw(ps, "delete")) { node* u = nn(ps, N_UN); u->op = ps->L.str[0] == 't' ? 't' : (ps->L.str[0] == 'v' ? 'v' : 'd'); lex_next(ps); u->a = parse_unary(ps); r = u; }
    else r = parse_postfix(ps);
    ps->tiefe--; return r;
}
static int binprec(parser* ps, int* op) {
    if (ps->L.kind == T_P) {
        int o = ps->L.op; *op = o;
        switch (o) {
        case P_OR: return 1; case P_AND: return 2; case '|': return 3; case '^': return 4; case '&': return 5;
        case P_EQ: case P_NE: case P_SEQ: case P_SNE: return 6;
        case '<': case '>': case P_LE: case P_GE: return 7;
        case P_SHL: case P_SHR: case P_SHRU: return 8;
        case '+': case '-': return 9; case '*': case '/': case '%': return 10;
        }
    } else if (ps->L.kind == T_ID) {
        if (!strcmp(ps->L.str, "instanceof")) { *op = 'I'; return 7; }
        if (!strcmp(ps->L.str, "in")) { *op = 'N'; return 7; }
    }
    return 0;
}
static node* parse_bin(parser* ps, int minprec) {
    node* l = parse_unary(ps);
    for (;;) {
        int op, pr = binprec(ps, &op);
        if (!pr || pr < minprec || ps->err) return l;
        lex_next(ps);
        node* r = parse_bin(ps, pr + 1);
        node* b = nn(ps, op == P_AND || op == P_OR ? N_LOG : N_BIN); b->op = op; b->a = l; b->b = r; l = b;
    }
}
static node* parse_assign(parser* ps) {
    if (++ps->tiefe > 120) { perr(ps, "Ausdruck zu tief verschachtelt"); ps->tiefe--; return nn(ps, N_UNDEF); }
    node* l = parse_bin(ps, 1);
    if (is_p(ps, '?')) { lex_next(ps); node* cd = nn(ps, N_COND); cd->a = l; cd->b = parse_assign(ps); need_p(ps, ':', ": erwartet"); cd->c = parse_assign(ps); l = cd; }
    if (ps->L.kind == T_P) {
        int o = ps->L.op, aop = 0;
        switch (o) { case '=': aop = '='; break; case P_ADD_A: aop = '+'; break; case P_SUB_A: aop = '-'; break; case P_MUL_A: aop = '*'; break; case P_DIV_A: aop = '/'; break; case P_MOD_A: aop = '%'; break;
                     case P_AND_A: aop = '&'; break; case P_OR_A: aop = '|'; break; case P_XOR_A: aop = '^'; break; case P_SHL_A: aop = P_SHL; break; case P_SHR_A: aop = P_SHR; break; case P_SHRU_A: aop = P_SHRU; break; }
        if (aop) {
            if (l->type != N_ID && l->type != N_MEMBER && l->type != N_INDEX) perr(ps, "ungueltiges Ziel der Zuweisung");
            lex_next(ps); node* a = nn(ps, N_ASSIGN); a->op = aop; a->a = l; a->b = parse_assign(ps); l = a;
        }
    }
    ps->tiefe--; return l;
}
static node* parse_expr(parser* ps) {
    node* e = parse_assign(ps);
    while (is_p(ps, ',') && !ps->err) { lex_next(ps); node* s = nn(ps, N_SEQ); s->a = e; s->b = parse_assign(ps); e = s; }
    return e;
}
static void semi(parser* ps) {
    if (eat_p(ps, ';')) return;
    if (is_p(ps, '}') || ps->L.kind == T_EOF || ps->L.nl) return;
    perr(ps, "; erwartet");
}
static void var_merken(parser* ps, const char* name) {
    if (!ps->vars) return;
    node* v = nn(ps, N_ID); v->str = name; v->next = *ps->vars; *ps->vars = v;
}
static node* parse_vardecl(parser* ps, int ohne_in) {
    node* first = 0; node** t = &first;
    do {
        if (ps->L.kind != T_ID || reserviert(ps->L.str)) { perr(ps, "Variablenname erwartet"); break; }
        node* v = nn(ps, N_VAR); v->str = ps->L.str; var_merken(ps, v->str); lex_next(ps);
        if (eat_p(ps, '=')) v->a = parse_assign(ps);
        *t = v; t = &v->next;
    } while (eat_p(ps, ',') && !ps->err);
    (void)ohne_in;
    return first;
}
static node* parse_stmt(parser* ps) {
    if (++ps->tiefe > 100) { perr(ps, "Anweisungen zu tief verschachtelt"); ps->tiefe--; return 0; }
    node* r = 0; int line = ps->L.tline;
    if (is_p(ps, '{')) { lex_next(ps); r = nn(ps, N_BLOCK); r->a = parse_block_body(ps); }
    else if (is_p(ps, ';')) { lex_next(ps); r = 0; }
    else if (ps->L.kind == T_ID) {
        const char* s = ps->L.str;
        if (!strcmp(s, "var") || !strcmp(s, "let") || !strcmp(s, "const")) { lex_next(ps); r = parse_vardecl(ps, 0); semi(ps); }
        else if (!strcmp(s, "function")) {
            lex_next(ps); if (ps->L.kind != T_ID) { perr(ps, "Funktionsname erwartet"); ps->tiefe--; return 0; }
            const char* nm = ps->L.str; lex_next(ps); r = nn(ps, N_FUNCDECL); r->str = nm; r->a = parse_function(ps, 0, nm); var_merken(ps, nm);
        }
        else if (!strcmp(s, "if")) { lex_next(ps); r = nn(ps, N_IF); need_p(ps, '(', "( erwartet"); r->a = parse_expr(ps); need_p(ps, ')', ") erwartet"); r->b = parse_stmt(ps); if (eat_kw(ps, "else")) r->c = parse_stmt(ps); }
        else if (!strcmp(s, "while")) { lex_next(ps); r = nn(ps, N_WHILE); need_p(ps, '(', "( erwartet"); r->a = parse_expr(ps); need_p(ps, ')', ") erwartet"); r->d = parse_stmt(ps); }
        else if (!strcmp(s, "do")) { lex_next(ps); r = nn(ps, N_DO); r->d = parse_stmt(ps); if (!eat_kw(ps, "while")) perr(ps, "while erwartet"); need_p(ps, '(', "( erwartet"); r->a = parse_expr(ps); need_p(ps, ')', ") erwartet"); eat_p(ps, ';'); }
        else if (!strcmp(s, "for")) {
            lex_next(ps); need_p(ps, '(', "( erwartet");
            parser sv = *ps; int decl = 0, forin = 0, forof = 0; const char* vn = 0;
            if (ps->L.kind == T_ID && (!strcmp(ps->L.str, "var") || !strcmp(ps->L.str, "let") || !strcmp(ps->L.str, "const"))) { decl = 1; lex_next(ps); }
            if (ps->L.kind == T_ID && !reserviert(ps->L.str)) { vn = ps->L.str; lex_next(ps); if (is_kw(ps, "in")) forin = 1; else if (is_kw(ps, "of")) forof = 1; }
            if (forin || forof) {
                lex_next(ps); r = nn(ps, N_FORIN); r->str = vn; r->flag = forof; r->op = decl; if (decl) var_merken(ps, vn);
                r->b = parse_expr(ps); need_p(ps, ')', ") erwartet"); r->d = parse_stmt(ps);
            } else {
                *ps = sv; r = nn(ps, N_FOR);
                if (!is_p(ps, ';')) {
                    if (ps->L.kind == T_ID && (!strcmp(ps->L.str, "var") || !strcmp(ps->L.str, "let") || !strcmp(ps->L.str, "const"))) { lex_next(ps); r->a = parse_vardecl(ps, 1); }
                    else { node* e = nn(ps, N_EXPR); e->a = parse_expr(ps); r->a = e; }
                }
                need_p(ps, ';', "; erwartet");
                if (!is_p(ps, ';')) r->b = parse_expr(ps);
                need_p(ps, ';', "; erwartet");
                if (!is_p(ps, ')')) r->c = parse_expr(ps);
                need_p(ps, ')', ") erwartet"); r->d = parse_stmt(ps);
            }
        }
        else if (!strcmp(s, "return")) { lex_next(ps); r = nn(ps, N_RET); if (!is_p(ps, ';') && !is_p(ps, '}') && ps->L.kind != T_EOF && !ps->L.nl) r->a = parse_expr(ps); semi(ps); }
        else if (!strcmp(s, "break")) { lex_next(ps); r = nn(ps, N_BRK); if (ps->L.kind == T_ID && !ps->L.nl && !reserviert(ps->L.str)) lex_next(ps); semi(ps); }
        else if (!strcmp(s, "continue")) { lex_next(ps); r = nn(ps, N_CONT); if (ps->L.kind == T_ID && !ps->L.nl && !reserviert(ps->L.str)) lex_next(ps); semi(ps); }
        else if (!strcmp(s, "throw")) { lex_next(ps); r = nn(ps, N_THROW); r->a = parse_expr(ps); semi(ps); }
        else if (!strcmp(s, "try")) {
            lex_next(ps); r = nn(ps, N_TRY); need_p(ps, '{', "{ erwartet"); r->a = parse_block_body(ps);
            if (eat_kw(ps, "catch")) { r->flag |= 1; if (eat_p(ps, '(')) { if (ps->L.kind == T_ID) { r->str = ps->L.str; lex_next(ps); } need_p(ps, ')', ") erwartet"); } need_p(ps, '{', "{ erwartet"); r->b = parse_block_body(ps); }
            if (eat_kw(ps, "finally")) { r->flag |= 2; need_p(ps, '{', "{ erwartet"); r->c = parse_block_body(ps); }
            if (!(r->flag & 3)) perr(ps, "catch oder finally erwartet");
        }
        else if (!strcmp(s, "switch")) {
            lex_next(ps); r = nn(ps, N_SWITCH); need_p(ps, '(', "( erwartet"); r->a = parse_expr(ps); need_p(ps, ')', ") erwartet"); need_p(ps, '{', "{ erwartet");
            node** t = &r->b;
            while (!is_p(ps, '}') && ps->L.kind != T_EOF && !ps->err) {
                node* cs = nn(ps, N_CASE);
                if (eat_kw(ps, "case")) cs->a = parse_expr(ps); else if (eat_kw(ps, "default")) cs->flag = 1; else { perr(ps, "case erwartet"); break; }
                need_p(ps, ':', ": erwartet");
                node** st = &cs->b;
                while (!is_p(ps, '}') && !is_kw(ps, "case") && !is_kw(ps, "default") && ps->L.kind != T_EOF && !ps->err) { node* x = parse_stmt(ps); if (x) { *st = x; while (x->next) x = x->next; st = &x->next; } }
                *t = cs; t = &cs->next;
            }
            need_p(ps, '}', "} erwartet");
        }
        else if (!strcmp(s, "class") || !strcmp(s, "import") || !strcmp(s, "export")) { perr(ps, "diese Anweisung wird nicht unterstuetzt"); }
        else { r = nn(ps, N_EXPR); r->a = parse_expr(ps); semi(ps); }
    }
    else { r = nn(ps, N_EXPR); r->a = parse_expr(ps); semi(ps); }
    if (r && !r->line) r->line = line;
    ps->tiefe--;
    return r;
}

/* ═══════════════════════ Interpreter ═══════════════════════ */
enum { S_OK, S_BRK, S_CONT, S_RET, S_THR };
static js_val eval(js_ctx* c, node* n, scope* sc);
static __attribute__((noinline)) int exec_list(js_ctx* c, node* n, scope* sc);

static int guard(js_ctx* c) {
    if (c->fatal) return 1;
    if (++c->steps > JS_SCHRITTE_MAX) { fatal(c, "Das Skript hat das Rechenlimit erreicht und wurde beendet."); return 1; }
    char marke; if (c->stackbase && (long)(c->stackbase - &marke) > JS_STACK_MAX) { fatal(c, "Rekursion zu tief; das Skript wurde beendet."); return 1; }
    return 0;
}
static js_prop* var_find(scope* sc, const char* name, scope** wo) { for (; sc; sc = sc->parent) for (js_prop* p = sc->vars; p; p = p->next) if (!strcmp(p->name, name)) { if (wo) *wo = sc; return p; } return 0; }
static void var_def(js_ctx* c, scope* sc, const char* name, js_val v) {
    for (js_prop* p = sc->vars; p; p = p->next) if (!strcmp(p->name, name)) { p->v = v; return; }
    js_prop* p = (js_prop*)js_mem(c, sizeof *p); if (!p) return; p->name = name; p->v = v; p->next = sc->vars; sc->vars = p;
}
static scope* scope_neu(js_ctx* c, scope* parent) { scope* s = (scope*)js_mem(c, sizeof *s); if (!s) return parent; s->parent = parent; return s; }

static js_val make_func(js_ctx* c, node* f, scope* sc) { js_obj* o = obj_neu_cls(c, JC_FUNC, c->p_fn); o->fn = f; o->sc = sc; return js_objval(o); }

static js_val call_fn(js_ctx* c, js_val f, js_val self, int argc, js_val* argv) {
    if (c->thrown) return U;
    if (!js_ist_funktion(f)) return throw_err(c, "TypeError", "Das ist keine Funktion"), U;
    js_obj* fo = f.u.o;
    if (fo->cls == JC_NATIVE) return fo->nat(c, self, argc, argv);
    if (++c->calldepth > 48) { c->calldepth--; fatal(c, "Rekursion zu tief; das Skript wurde beendet."); return U; }
    node* fn = fo->fn; scope* s = scope_neu(c, fo->sc);
    if (!fn->flag) { s->has_this = 1; s->thisv = self; }
    int i = 0; for (node* p = fn->a; p; p = p->next, i++) var_def(c, s, p->str, i < argc ? argv[i] : U);
    if (fn->op) { js_obj* a = js_array_neu(c); for (int k = 0; k < argc; k++) js_array_push(c, a, argv[k]); var_def(c, s, "arguments", js_objval(a)); }
    for (node* v = fn->c; v; v = v->next) { int da = 0; for (js_prop* p = s->vars; p; p = p->next) if (!strcmp(p->name, v->str)) { da = 1; break; } if (!da) var_def(c, s, v->str, U); }
    c->ret = U;
    int st;
    if (fn->b && fn->b->type == N_RET && fn->flag && !fn->b->next) { js_val r = eval(c, fn->b->a, s); c->calldepth--; return c->thrown ? U : r; }
    st = exec_list(c, fn->b, s);
    c->calldepth--;
    if (st == S_RET) { js_val r = c->ret; c->ret = U; return r; }
    return U;
}
static void hoist(js_ctx* c, node* list, scope* sc) { for (node* n = list; n; n = n->next) if (n->type == N_FUNCDECL) var_def(c, sc, n->str, make_func(c, n->a, sc)); }

static js_val do_new(js_ctx* c, js_val f, int argc, js_val* argv) {
    if (!js_ist_funktion(f)) { throw_err(c, "TypeError", "new auf etwas, das keine Funktion ist"); return U; }
    if (f.u.o->cls == JC_NATIVE) { js_val r = f.u.o->nat(c, U, argc, argv); return r; }
    js_val pr = get_prop(c, f, "prototype");
    js_obj* o = obj_neu_cls(c, JC_OBJ, pr.t == JT_OBJ ? pr.u.o : c->p_obj);
    js_val r = call_fn(c, f, js_objval(o), argc, argv);
    return r.t == JT_OBJ ? r : js_objval(o);
}

static int strict_eq(js_val a, js_val b) {
    if (a.t != b.t) return 0;
    switch (a.t) { case JT_UNDEF: case JT_NULL: return 1; case JT_NAN: return 0; case JT_BOOL: case JT_NUM: return a.u.n == b.u.n; case JT_STR: return !strcmp(a.u.s, b.u.s); default: return a.u.o == b.u.o; }
}
static int loose_eq(js_ctx* c, js_val a, js_val b) {
    if (a.t == b.t) return strict_eq(a, b);
    if ((a.t == JT_NULL || a.t == JT_UNDEF) && (b.t == JT_NULL || b.t == JT_UNDEF)) return 1;
    if (a.t == JT_NULL || a.t == JT_UNDEF || b.t == JT_NULL || b.t == JT_UNDEF) return 0;
    if (a.t == JT_OBJ && b.t != JT_OBJ) a = to_str_v(c, a);
    if (b.t == JT_OBJ && a.t != JT_OBJ) b = to_str_v(c, b);
    if (a.t == JT_STR && b.t == JT_STR) return !strcmp(a.u.s, b.u.s);
    js_val x = to_num_v(c, a), y = to_num_v(c, b);
    if (x.t == JT_NAN || y.t == JT_NAN) return 0;
    return x.u.n == y.u.n;
}
static int to_i32(long long n) { return (int)(unsigned int)(unsigned long long)n; }
static const char* typ_name(js_val v) {
    switch (v.t) { case JT_UNDEF: return "undefined"; case JT_NULL: return "object"; case JT_BOOL: return "boolean"; case JT_NUM: case JT_NAN: return "number"; case JT_STR: return "string"; default: return js_ist_funktion(v) ? "function" : "object"; }
}
static __attribute__((noinline)) js_val binop(js_ctx* c, int op, js_val a, js_val b) {
    switch (op) {
    case '+': {
        if (a.t == JT_OBJ) a = to_str_v(c, a);
        if (b.t == JT_OBJ) b = to_str_v(c, b);
        if (a.t == JT_STR || b.t == JT_STR) { js_val x = to_str_v(c, a), y = to_str_v(c, b); return strv(cat(c, x.u.s, y.u.s)); }
        js_val x = to_num_v(c, a), y = to_num_v(c, b); if (x.t == JT_NAN || y.t == JT_NAN) return nan_val();
        return js_zahl((long long)((unsigned long long)x.u.n + (unsigned long long)y.u.n));
    }
    case '-': case '*': case '/': case '%': {
        js_val x = to_num_v(c, a), y = to_num_v(c, b); if (x.t == JT_NAN || y.t == JT_NAN) return nan_val();
        long long p = x.u.n, q = y.u.n;
        if (op == '-') return js_zahl((long long)((unsigned long long)p - (unsigned long long)q));
        if (op == '*') return js_zahl((long long)((unsigned long long)p * (unsigned long long)q));
        if (q == 0) return nan_val();
        if (q == -1) return op == '/' ? js_zahl((long long)(0ULL - (unsigned long long)p)) : js_zahl(0);
        return js_zahl(op == '/' ? p / q : p % q);
    }
    case '&': case '|': case '^': case P_SHL: case P_SHR: case P_SHRU: {
        js_val x = to_num_v(c, a), y = to_num_v(c, b); long long p = x.t == JT_NAN ? 0 : x.u.n, q = y.t == JT_NAN ? 0 : y.u.n;
        int l = to_i32(p), r = to_i32(q);
        switch (op) {
        case '&': return js_zahl(l & r); case '|': return js_zahl(l | r); case '^': return js_zahl(l ^ r);
        case P_SHL: return js_zahl(to_i32((long long)((unsigned)l << (r & 31))));
        case P_SHR: return js_zahl(l >> (r & 31));
        default: return js_zahl((unsigned)l >> (r & 31));
        }
    }
    case '<': case '>': case P_LE: case P_GE: {
        if (a.t == JT_OBJ) a = to_str_v(c, a);
        if (b.t == JT_OBJ) b = to_str_v(c, b);
        int cmp;
        if (a.t == JT_STR && b.t == JT_STR) cmp = strcmp(a.u.s, b.u.s);
        else { js_val x = to_num_v(c, a), y = to_num_v(c, b); if (x.t == JT_NAN || y.t == JT_NAN) return js_bool(0); cmp = x.u.n < y.u.n ? -1 : (x.u.n > y.u.n ? 1 : 0); }
        return js_bool(op == '<' ? cmp < 0 : op == '>' ? cmp > 0 : op == P_LE ? cmp <= 0 : cmp >= 0);
    }
    case P_EQ: return js_bool(loose_eq(c, a, b));
    case P_NE: return js_bool(!loose_eq(c, a, b));
    case P_SEQ: return js_bool(strict_eq(a, b));
    case P_SNE: return js_bool(!strict_eq(a, b));
    case 'I': {
        if (!js_ist_funktion(b)) return throw_err(c, "TypeError", "rechts von instanceof steht keine Funktion"), U;
        js_val pr = get_prop(c, b, "prototype"); if (a.t != JT_OBJ || pr.t != JT_OBJ) return js_bool(0);
        for (js_obj* o = a.u.o->proto; o; o = o->proto) if (o == pr.u.o) return js_bool(1);
        return js_bool(0);
    }
    case 'N': {
        if (b.t != JT_OBJ) return throw_err(c, "TypeError", "rechts von in steht kein Objekt"), U;
        const char* k = to_str_v(c, a).u.s; int ix;
        if (b.u.o->cls == JC_ARR && idx_von(k, &ix)) return js_bool(ix < b.u.o->alen);
        if (b.u.o->cls == JC_ARR && !strcmp(k, "length")) return js_bool(1);
        js_val tmp; if (b.u.o->cls == JC_HOST && c->w && c->w->lesen && c->w->lesen(c, b.u.o, k, &tmp)) return js_bool(tmp.t != JT_UNDEF);
        return js_bool(prop_find(b.u.o, k, 0));
    }
    }
    return U;
}

static __attribute__((noinline)) void assign_to(js_ctx* c, node* t, scope* sc, js_val v) {
    if (t->type == N_ID) { scope* w; js_prop* p = var_find(sc, t->str, &w); if (p) p->v = v; else var_def(c, c->global, t->str, v); }
    else if (t->type == N_MEMBER) { js_val o = eval(c, t->a, sc); if (!c->thrown) set_prop(c, o, t->str, v); }
    else if (t->type == N_INDEX) { js_val o = eval(c, t->a, sc); if (c->thrown) return; js_val k = eval(c, t->b, sc); if (c->thrown) return; set_prop(c, o, to_str_v(c, k).u.s, v); }
}
static __attribute__((noinline)) js_val eval_call(js_ctx* c, node* n, scope* sc, int neu) {
    js_val f, self = U; js_val argv[5]; int argc = 0;
    if (!neu && (n->a->type == N_MEMBER || n->a->type == N_INDEX)) {
        self = eval(c, n->a->a, sc); if (c->thrown) return U;
        const char* nm; if (n->a->type == N_MEMBER) nm = n->a->str; else { js_val k = eval(c, n->a->b, sc); if (c->thrown) return U; nm = to_str_v(c, k).u.s; }
        f = get_prop(c, self, nm); if (c->thrown) return U;
        if (!js_ist_funktion(f)) { char m[120]; size_t k = 0; for (const char* p = nm; *p && k < 90; p++) m[k++] = *p; strcpy(m + k, " ist keine Funktion"); return throw_err(c, "TypeError", m); }
    } else { f = eval(c, n->a, sc); if (c->thrown) return U; }
    js_val* av = argv; js_val* heap = 0;
    int cnt = 0; for (node* a = n->b; a; a = a->next) cnt++;
    if (cnt > 5) { heap = (js_val*)js_mem(c, (size_t)cnt * sizeof(js_val)); if (!heap) return U; av = heap; }
    for (node* a = n->b; a; a = a->next) { av[argc++] = eval(c, a, sc); if (c->thrown) return U; }
    if (neu) return do_new(c, f, argc, av);
    if (!js_ist_funktion(f)) return throw_err(c, "TypeError", "Das ist keine Funktion");
    return call_fn(c, f, self, argc, av);
}
static __attribute__((noinline)) js_val eval_unary(js_ctx* c, node* n, scope* sc) {
    if (n->op == 't') {
        if (n->a->type == N_ID && !var_find(sc, n->a->str, 0)) return strv("undefined");
        js_val v = eval(c, n->a, sc); return c->thrown ? U : strv(typ_name(v));
    }
    if (n->op == 'd') {
        if (n->a->type == N_MEMBER || n->a->type == N_INDEX) {
            js_val o = eval(c, n->a->a, sc); if (c->thrown) return U;
            const char* k; if (n->a->type == N_MEMBER) k = n->a->str; else { js_val kv = eval(c, n->a->b, sc); if (c->thrown) return U; k = to_str_v(c, kv).u.s; }
            if (o.t == JT_OBJ) { js_prop** pp = &o.u.o->props; while (*pp) { if (!strcmp((*pp)->name, k)) { *pp = (*pp)->next; break; } pp = &(*pp)->next; } }
        }
        return js_bool(1);
    }
    js_val v = eval(c, n->a, sc); if (c->thrown) return U;
    switch (n->op) {
    case '!': return js_bool(!js_wahr(v));
    case 'v': return U;
    case '-': { js_val x = to_num_v(c, v); return x.t == JT_NAN ? x : js_zahl((long long)(0ULL - (unsigned long long)x.u.n)); }
    case '+': return to_num_v(c, v);
    case '~': { js_val x = to_num_v(c, v); return js_zahl(~to_i32(x.t == JT_NAN ? 0 : x.u.n)); }
    }
    return U;
}
static __attribute__((noinline)) js_val eval_upd(js_ctx* c, node* n, scope* sc) {
    js_val old = eval(c, n->a, sc); if (c->thrown) return U;
    js_val x = to_num_v(c, old); js_val nv = x.t == JT_NAN ? x : js_zahl(x.u.n + n->op);
    assign_to(c, n->a, sc, nv);
    return n->flag ? nv : x;
}
static __attribute__((noinline)) js_val eval_assign(js_ctx* c, node* n, scope* sc) {
    js_val v;
    if (n->op == '=') { v = eval(c, n->b, sc); if (c->thrown) return U; }
    else { js_val old = eval(c, n->a, sc); if (c->thrown) return U; js_val r = eval(c, n->b, sc); if (c->thrown) return U; v = binop(c, n->op, old, r); if (c->thrown) return U; }
    assign_to(c, n->a, sc, v);
    return v;
}
static __attribute__((noinline)) js_val eval_lit(js_ctx* c, node* n, scope* sc) {
    switch (n->type) {
    case N_ARR: { js_obj* a = js_array_neu(c); for (node* e = n->a; e; e = e->next) { js_val v = eval(c, e, sc); if (c->thrown) return U; js_array_push(c, a, v); } return js_objval(a); }
    case N_OBJ: { js_obj* o = obj_neu_cls(c, JC_OBJ, c->p_obj); for (node* p = n->a; p; p = p->next) { js_val v = eval(c, p->a, sc); if (c->thrown) return U; prop_set(c, o, p->str, v); } return js_objval(o); }
    }
    return U;
}
static __attribute__((noinline)) js_val id_fehlt(js_ctx* c, const char* name) {
    if (!strcmp(name, "undefined")) return U;
    if (!strcmp(name, "NaN")) return nan_val();
    if (!strcmp(name, "Infinity")) return js_zahl(0x7fffffffffffffffLL);
    char m[100]; size_t k = 0; for (const char* q = name; *q && k < 70; q++) m[k++] = *q; strcpy(m + k, " ist nicht definiert"); return throw_err(c, "ReferenceError", m);
}
static js_val eval(js_ctx* c, node* n, scope* sc) {
    if (guard(c)) return U;
    if (n->line) c->line = n->line;
    switch (n->type) {
    case N_NUM: return js_zahl(n->num);
    case N_STR: return strv(n->str);
    case N_BOOL: return js_bool((int)n->num);
    case N_NULL: return js_null();
    case N_UNDEF: return U;
    case N_ID: { js_prop* p = var_find(sc, n->str, 0); if (p) return p->v; return id_fehlt(c, n->str); }
    case N_THIS: for (scope* s = sc; s; s = s->parent) if (s->has_this) return s->thisv; return U;
    case N_ARR: case N_OBJ: return eval_lit(c, n, sc);
    case N_FUNC: return make_func(c, n, sc);
    case N_MEMBER: { js_val o = eval(c, n->a, sc); if (c->thrown) return U; return get_prop(c, o, n->str); }
    case N_INDEX: {
        js_val o = eval(c, n->a, sc); if (c->thrown) return U; js_val k = eval(c, n->b, sc); if (c->thrown) return U;
        if (o.t == JT_OBJ && o.u.o->cls == JC_ARR && k.t == JT_NUM) return k.u.n >= 0 && k.u.n < o.u.o->alen ? o.u.o->arr[k.u.n] : U;
        return get_prop(c, o, to_str_v(c, k).u.s);
    }
    case N_CALL: return eval_call(c, n, sc, 0);
    case N_NEW: return eval_call(c, n, sc, 1);
    case N_UN: return eval_unary(c, n, sc);
    case N_UPD: return eval_upd(c, n, sc);
    case N_BIN: { js_val a = eval(c, n->a, sc); if (c->thrown) return U; js_val b = eval(c, n->b, sc); if (c->thrown) return U; return binop(c, n->op, a, b); }
    case N_LOG: { js_val a = eval(c, n->a, sc); if (c->thrown) return U; if (n->op == P_AND ? !js_wahr(a) : js_wahr(a)) return a; return eval(c, n->b, sc); }
    case N_COND: { js_val a = eval(c, n->a, sc); if (c->thrown) return U; return eval(c, js_wahr(a) ? n->b : n->c, sc); }
    case N_ASSIGN: return eval_assign(c, n, sc);
    case N_SEQ: { eval(c, n->a, sc); if (c->thrown) return U; return eval(c, n->b, sc); }
    }
    return U;
}

static int exec(js_ctx* c, node* n, scope* sc);
static int exec_list(js_ctx* c, node* n, scope* sc) {
    hoist(c, n, sc);
    for (; n; n = n->next) { int st = exec(c, n, sc); if (st != S_OK) return st; }
    return S_OK;
}
static int loop_st(int st, int* stop) { /* 1 = Schleife verlassen, Status weiterreichen */ *stop = 0; if (st == S_BRK) { *stop = 1; return S_OK; } if (st == S_CONT) return S_OK; if (st != S_OK) { *stop = 1; return st; } return S_OK; }
static __attribute__((noinline)) int exec_for(js_ctx* c, node* n, scope* sc) {
    if (n->a) { int st = exec(c, n->a, sc); if (st != S_OK) return st; }
    for (;;) {
        if (n->b) { js_val v = eval(c, n->b, sc); if (c->thrown) return S_THR; if (!js_wahr(v)) break; }
        int stop; int st = loop_st(exec(c, n->d, sc), &stop); if (stop) return st;
        if (n->c) { eval(c, n->c, sc); if (c->thrown) return S_THR; }
        if (guard(c)) return S_THR;
    }
    return S_OK;
}
static __attribute__((noinline)) int exec_forin(js_ctx* c, node* n, scope* sc) {
    js_val o = eval(c, n->b, sc); if (c->thrown) return S_THR;
    if (o.t != JT_OBJ && o.t != JT_STR) return S_OK;
    js_obj* keys = js_array_neu(c);
    if (o.t == JT_STR) { size_t l = strlen(o.u.s); for (size_t i = 0; i < l; i++) { char t[24]; int_str((long long)i, t); js_array_push(c, keys, n->flag ? js_str(c, (char[]){ o.u.s[i], 0 }) : js_str(c, t)); } }
    else if (n->flag) { if (o.u.o->cls == JC_ARR) for (int i = 0; i < o.u.o->alen; i++) js_array_push(c, keys, o.u.o->arr[i]); }
    else {
        if (o.u.o->cls == JC_ARR) for (int i = 0; i < o.u.o->alen; i++) { char t[24]; int_str(i, t); js_array_push(c, keys, js_str(c, t)); }
        js_prop* rev = 0; int cnt = 0; for (js_prop* p = o.u.o->props; p; p = p->next) cnt++;
        (void)rev; js_prop** tmp = (js_prop**)js_mem(c, (size_t)(cnt + 1) * sizeof(js_prop*)); int k = 0; if (tmp) for (js_prop* p = o.u.o->props; p; p = p->next) tmp[k++] = p;
        for (int i = k - 1; i >= 0; i--) js_array_push(c, keys, js_str(c, tmp[i]->name));
    }
    for (int i = 0; i < keys->alen; i++) {
        if (n->op) var_def(c, sc, n->str, keys->arr[i]); else { node t; memset(&t, 0, sizeof t); t.type = N_ID; t.str = n->str; assign_to(c, &t, sc, keys->arr[i]); }
        int stop; int st = loop_st(exec(c, n->d, sc), &stop); if (stop) return st;
        if (guard(c)) return S_THR;
    }
    return S_OK;
}
static __attribute__((noinline)) int exec_try(js_ctx* c, node* n, scope* sc) {
    int st = exec_list(c, n->a, sc);
    if (c->thrown && !c->fatal && (n->flag & 1)) {
        js_val e = c->exc; c->thrown = 0; c->nerr = 0; c->err[0] = 0;
        scope* cs = scope_neu(c, sc); if (n->str) var_def(c, cs, n->str, e);
        st = exec_list(c, n->b, cs);
    }
    if (n->flag & 2) {
        int th = c->thrown; js_val ex = c->exc; js_val rv = c->ret;
        if (!c->fatal) { c->thrown = 0; }
        int st2 = exec_list(c, n->c, sc);
        if (st2 != S_OK) return st2;
        if (th && !c->fatal && !c->thrown) { c->thrown = 1; c->exc = ex; }
        c->ret = rv;
    }
    return c->thrown ? S_THR : st;
}
static __attribute__((noinline)) int exec_switch(js_ctx* c, node* n, scope* sc) {
    js_val d = eval(c, n->a, sc); if (c->thrown) return S_THR;
    node* start = 0;
    for (node* cs = n->b; cs; cs = cs->next) { if (cs->flag) continue; js_val v = eval(c, cs->a, sc); if (c->thrown) return S_THR; if (strict_eq(d, v)) { start = cs; break; } }
    if (!start) for (node* cs = n->b; cs; cs = cs->next) if (cs->flag) { start = cs; break; }
    for (node* cs = start; cs; cs = cs->next) { int st = exec_list(c, cs->b, sc); if (st == S_BRK) return S_OK; if (st != S_OK) return st; }
    return S_OK;
}
static __attribute__((noinline)) int exec_var(js_ctx* c, node* n, scope* sc) {
    for (node* v = n; v; v = v->next) { if (v->type != N_VAR) break; js_val x = U; if (v->a) { x = eval(c, v->a, sc); if (c->thrown) return S_THR; } if (v->a || !var_find(sc, v->str, 0)) var_def(c, sc, v->str, x); }
    return S_OK;
}
static __attribute__((noinline)) int exec_while(js_ctx* c, node* n, scope* sc) {
    int dowhile = n->type == N_DO, st, stop;
    for (;;) {
        if (!dowhile) { js_val v = eval(c, n->a, sc); if (c->thrown) return S_THR; if (!js_wahr(v)) break; }
        st = loop_st(exec(c, n->d, sc), &stop); if (stop) return st;
        if (dowhile) { js_val v = eval(c, n->a, sc); if (c->thrown) return S_THR; if (!js_wahr(v)) break; }
        if (guard(c)) return S_THR;
    }
    return S_OK;
}
static __attribute__((noinline)) int exec_throw(js_ctx* c, node* n, scope* sc) {
    js_val v = eval(c, n->a, sc); if (c->thrown) return S_THR; c->thrown = 1; c->exc = v; if (!c->nerr) fehler_text(c, "Uncaught", to_str_v(c, v).u.s); return S_THR;
}
static int exec(js_ctx* c, node* n, scope* sc) {
    if (!n) return S_OK;
    if (guard(c)) return S_THR;
    if (n->line) c->line = n->line;
    switch (n->type) {
    case N_EXPR: eval(c, n->a, sc); return c->thrown ? S_THR : S_OK;
    case N_VAR: return exec_var(c, n, sc);
    case N_BLOCK: return exec_list(c, n->a, sc);
    case N_FUNCDECL: case N_EMPTY: return S_OK;
    case N_IF: { js_val v = eval(c, n->a, sc); if (c->thrown) return S_THR; if (js_wahr(v)) return exec(c, n->b, sc); if (n->c) return exec(c, n->c, sc); return S_OK; }
    case N_FOR: return exec_for(c, n, sc);
    case N_FORIN: return exec_forin(c, n, sc);
    case N_WHILE: case N_DO: return exec_while(c, n, sc);
    case N_RET: { if (n->a) { js_val v = eval(c, n->a, sc); if (c->thrown) return S_THR; c->ret = v; } else c->ret = U; return S_RET; }
    case N_BRK: return S_BRK;
    case N_CONT: return S_CONT;
    case N_THROW: return exec_throw(c, n, sc);
    case N_TRY: return exec_try(c, n, sc);
    case N_SWITCH: return exec_switch(c, n, sc);
    }
    return S_OK;
}

/* ═══════════════════════ Standardbibliothek ═══════════════════════ */
#define ARG(i) ((i) < argc ? argv[i] : U)
static long long arg_int(js_ctx* c, int argc, js_val* argv, int i, long long def) { if (i >= argc || argv[i].t == JT_UNDEF) return def; int ok; long long n = js_zu_zahl(c, argv[i], &ok); return ok ? n : 0; }
static js_obj* self_arr(js_ctx* c, js_val self) { if (self.t == JT_OBJ && self.u.o->cls == JC_ARR) return self.u.o; throw_err(c, "TypeError", "Das ist kein Array"); return 0; }
static const char* self_str(js_ctx* c, js_val self) { return to_str_v(c, self).u.s; }

static js_val f_log(js_ctx* c, js_val self, int argc, js_val* argv) {
    char* r = (char*)""; for (int i = 0; i < argc; i++) { if (i) r = cat(c, r, " "); js_val a = argv[i]; int dummy = 0; r = cat(c, r, a.t == JT_OBJ && !js_ist_funktion(a) && a.u.o->cls != JC_HOST ? json_str(c, a, 0, &dummy).u.s : to_str_v(c, a).u.s); }
    if (c->w && c->w->protokoll) c->w->protokoll(r);
    return U;
}
static js_val f_parseint(js_ctx* c, js_val self, int argc, js_val* argv) {
    const char* s = js_zu_str(c, ARG(0)); int radix = (int)arg_int(c, argc, argv, 1, 10); while (is_ws(*s)) s++;
    int neg = 0; if (*s == '-') { neg = 1; s++; } else if (*s == '+') s++;
    if ((radix == 16 || radix == 0 || argc < 2) && s[0] == '0' && (s[1] == 'x' || s[1] == 'X')) { radix = 16; s += 2; }
    if (radix == 0) radix = 10; if (radix < 2 || radix > 36) return nan_val();
    long long n = 0; int any = 0;
    for (;; s++) { int d; char ch = *s; if (ch >= '0' && ch <= '9') d = ch - '0'; else if (ch >= 'a' && ch <= 'z') d = ch - 'a' + 10; else if (ch >= 'A' && ch <= 'Z') d = ch - 'A' + 10; else break; if (d >= radix) break; n = n * radix + d; any = 1; }
    return any ? js_zahl(neg ? -n : n) : nan_val();
}
static js_val f_isnan(js_ctx* c, js_val self, int argc, js_val* argv) { return js_bool(to_num_v(c, ARG(0)).t == JT_NAN); }
static js_val f_number(js_ctx* c, js_val self, int argc, js_val* argv) { return argc ? to_num_v(c, argv[0]) : js_zahl(0); }
static js_val f_string(js_ctx* c, js_val self, int argc, js_val* argv) { return argc ? to_str_v(c, argv[0]) : strv(""); }
static js_val f_boolean(js_ctx* c, js_val self, int argc, js_val* argv) { return js_bool(js_wahr(ARG(0))); }
static js_val f_array(js_ctx* c, js_val self, int argc, js_val* argv) { js_obj* a = js_array_neu(c); if (argc == 1 && argv[0].t == JT_NUM) { for (long long i = 0; i < argv[0].u.n && i < 100000; i++) js_array_push(c, a, U); } else for (int i = 0; i < argc; i++) js_array_push(c, a, argv[i]); return js_objval(a); }
static js_val f_object(js_ctx* c, js_val self, int argc, js_val* argv) { return js_objval(obj_neu_cls(c, JC_OBJ, c->p_obj)); }
static js_val f_error(js_ctx* c, js_val self, int argc, js_val* argv) { js_obj* e = obj_neu_cls(c, JC_OBJ, c->p_obj); prop_set(c, e, "name", strv("Error")); prop_set(c, e, "message", argc ? to_str_v(c, argv[0]) : strv("")); return js_objval(e); }
static js_val f_isarray(js_ctx* c, js_val self, int argc, js_val* argv) { return js_bool(ARG(0).t == JT_OBJ && ARG(0).u.o->cls == JC_ARR); }
static js_val f_keys(js_ctx* c, js_val self, int argc, js_val* argv) {
    js_obj* r = js_array_neu(c); js_val o = ARG(0); if (o.t != JT_OBJ) return js_objval(r);
    if (o.u.o->cls == JC_ARR) for (int i = 0; i < o.u.o->alen; i++) { char t[24]; int_str(i, t); js_array_push(c, r, js_str(c, t)); }
    int cnt = 0; for (js_prop* p = o.u.o->props; p; p = p->next) cnt++; js_prop** tmp = (js_prop**)js_mem(c, (size_t)(cnt + 1) * sizeof(js_prop*)); int k = 0; if (tmp) for (js_prop* p = o.u.o->props; p; p = p->next) tmp[k++] = p;
    for (int i = k - 1; i >= 0; i--) js_array_push(c, r, js_str(c, tmp[i]->name));
    return js_objval(r);
}
static js_val f_values(js_ctx* c, js_val self, int argc, js_val* argv) {
    js_val ks = f_keys(c, self, argc, argv); js_obj* r = js_array_neu(c);
    for (int i = 0; i < ks.u.o->alen; i++) js_array_push(c, r, get_prop(c, ARG(0), ks.u.o->arr[i].u.s));
    return js_objval(r);
}
static js_val f_assign(js_ctx* c, js_val self, int argc, js_val* argv) {
    for (int i = 1; i < argc; i++) { js_val ks = f_keys(c, self, 1, &argv[i]); for (int k = 0; k < ks.u.o->alen; k++) set_prop(c, argv[0], ks.u.o->arr[k].u.s, get_prop(c, argv[i], ks.u.o->arr[k].u.s)); }
    return ARG(0);
}
static js_val f_hasown(js_ctx* c, js_val self, int argc, js_val* argv) { if (self.t != JT_OBJ) return js_bool(0); const char* k = js_zu_str(c, ARG(0)); int ix; if (self.u.o->cls == JC_ARR && idx_von(k, &ix)) return js_bool(ix < self.u.o->alen); for (js_prop* p = self.u.o->props; p; p = p->next) if (!strcmp(p->name, k)) return js_bool(1); return js_bool(0); }
static js_val f_obj_tostring(js_ctx* c, js_val self, int argc, js_val* argv) { return strv(self.t == JT_OBJ && self.u.o->cls == JC_ARR ? to_str_v(c, self).u.s : "[object Object]"); }

/* Math */
static js_val m_floor(js_ctx* c, js_val s, int argc, js_val* argv) { return to_num_v(c, ARG(0)); }
static js_val m_abs(js_ctx* c, js_val s, int argc, js_val* argv) { js_val x = to_num_v(c, ARG(0)); return x.t == JT_NAN ? x : js_zahl(x.u.n < 0 ? -x.u.n : x.u.n); }
static js_val m_sign(js_ctx* c, js_val s, int argc, js_val* argv) { js_val x = to_num_v(c, ARG(0)); return x.t == JT_NAN ? x : js_zahl(x.u.n < 0 ? -1 : x.u.n > 0); }
static js_val m_minmax(js_ctx* c, int argc, js_val* argv, int max) { if (!argc) return js_zahl(max ? -0x7fffffffffffffffLL : 0x7fffffffffffffffLL); long long r = 0; for (int i = 0; i < argc; i++) { js_val x = to_num_v(c, argv[i]); if (x.t == JT_NAN) return x; if (!i || (max ? x.u.n > r : x.u.n < r)) r = x.u.n; } return js_zahl(r); }
static js_val m_min(js_ctx* c, js_val s, int argc, js_val* argv) { return m_minmax(c, argc, argv, 0); }
static js_val m_max(js_ctx* c, js_val s, int argc, js_val* argv) { return m_minmax(c, argc, argv, 1); }
static js_val m_pow(js_ctx* c, js_val s, int argc, js_val* argv) { js_val b = to_num_v(c, ARG(0)), e = to_num_v(c, ARG(1)); if (b.t == JT_NAN || e.t == JT_NAN) return nan_val(); if (e.u.n < 0) return js_zahl(b.u.n == 1 ? 1 : 0); long long r = 1; for (long long i = 0; i < e.u.n && i < 200; i++) r = (long long)((unsigned long long)r * (unsigned long long)b.u.n); return js_zahl(r); }
static js_val m_sqrt(js_ctx* c, js_val s, int argc, js_val* argv) { js_val x = to_num_v(c, ARG(0)); if (x.t == JT_NAN || x.u.n < 0) return nan_val(); long long lo = 0, hi = x.u.n < 3037000499LL ? x.u.n : 3037000499LL; while (lo < hi) { long long m = (lo + hi + 1) / 2; if (m * m <= x.u.n) lo = m; else hi = m - 1; } return js_zahl(lo); }
static js_val m_random(js_ctx* c, js_val s, int argc, js_val* argv) { c->rnd ^= c->rnd << 13; c->rnd ^= c->rnd >> 7; c->rnd ^= c->rnd << 17; return js_zahl((long long)(c->rnd % 2) ); }
static js_val date_now(js_ctx* c, js_val s, int argc, js_val* argv) { return js_zahl(c->w && c->w->zeit_ms ? (long long)c->w->zeit_ms() : 0); }

/* Strings */
static js_val s_charat(js_ctx* c, js_val self, int argc, js_val* argv) { const char* s = self_str(c, self); long long i = arg_int(c, argc, argv, 0, 0); char t[2] = { 0, 0 }; if (i >= 0 && (size_t)i < strlen(s)) t[0] = s[i]; return js_str(c, t); }
static js_val s_charcode(js_ctx* c, js_val self, int argc, js_val* argv) { const char* s = self_str(c, self); long long i = arg_int(c, argc, argv, 0, 0); if (i >= 0 && (size_t)i < strlen(s)) return js_zahl((unsigned char)s[i]); return nan_val(); }
static js_val s_fromcc(js_ctx* c, js_val self, int argc, js_val* argv) { char* d = (char*)js_mem(c, (size_t)argc + 1); for (int i = 0; i < argc; i++) d[i] = (char)arg_int(c, argc, argv, i, 63); return strv(d); }
static long long find_sub(const char* h, const char* n, long long from) { size_t hl = strlen(h), nl = strlen(n); if (from < 0) from = 0; for (size_t i = (size_t)from; i + nl <= hl; i++) if (!strncmp(h + i, n, nl)) return (long long)i; return -1; }
static js_val s_indexof(js_ctx* c, js_val self, int argc, js_val* argv) {
    if (self.t == JT_OBJ && self.u.o->cls == JC_ARR) { js_obj* a = self.u.o; for (int i = (int)arg_int(c, argc, argv, 1, 0); i < a->alen; i++) if (strict_eq(a->arr[i], ARG(0))) return js_zahl(i); return js_zahl(-1); }
    return js_zahl(find_sub(self_str(c, self), js_zu_str(c, ARG(0)), arg_int(c, argc, argv, 1, 0)));
}
static js_val s_lastindexof(js_ctx* c, js_val self, int argc, js_val* argv) {
    if (self.t == JT_OBJ && self.u.o->cls == JC_ARR) { js_obj* a = self.u.o; for (int i = a->alen - 1; i >= 0; i--) if (strict_eq(a->arr[i], ARG(0))) return js_zahl(i); return js_zahl(-1); }
    const char* h = self_str(c, self); const char* n = js_zu_str(c, ARG(0)); size_t hl = strlen(h), nl = strlen(n); for (long long i = (long long)hl - (long long)nl; i >= 0; i--) if (!strncmp(h + i, n, nl)) return js_zahl(i); return js_zahl(-1);
}
static js_val s_includes(js_ctx* c, js_val self, int argc, js_val* argv) {
    if (self.t == JT_OBJ && self.u.o->cls == JC_ARR) { js_obj* a = self.u.o; for (int i = 0; i < a->alen; i++) if (strict_eq(a->arr[i], ARG(0))) return js_bool(1); return js_bool(0); }
    return js_bool(find_sub(self_str(c, self), js_zu_str(c, ARG(0)), 0) >= 0);
}
static js_val s_startswith(js_ctx* c, js_val self, int argc, js_val* argv) { const char* s = self_str(c, self); const char* p = js_zu_str(c, ARG(0)); return js_bool(!strncmp(s, p, strlen(p))); }
static js_val s_endswith(js_ctx* c, js_val self, int argc, js_val* argv) { const char* s = self_str(c, self); const char* p = js_zu_str(c, ARG(0)); size_t a = strlen(s), b = strlen(p); return js_bool(b <= a && !strcmp(s + a - b, p)); }
static js_val sub_range(js_ctx* c, const char* s, long long a, long long b) { long long l = (long long)strlen(s); if (a < 0) a = 0; if (b > l) b = l; if (a >= b) return strv(""); return strv(sdup_n(c, s + a, (size_t)(b - a))); }
static js_val s_substring(js_ctx* c, js_val self, int argc, js_val* argv) { const char* s = self_str(c, self); long long l = (long long)strlen(s), a = arg_int(c, argc, argv, 0, 0), b = arg_int(c, argc, argv, 1, l); if (a < 0) a = 0; if (b < 0) b = 0; if (a > l) a = l; if (b > l) b = l; if (a > b) { long long t = a; a = b; b = t; } return sub_range(c, s, a, b); }
static js_val s_substr(js_ctx* c, js_val self, int argc, js_val* argv) { const char* s = self_str(c, self); long long l = (long long)strlen(s), a = arg_int(c, argc, argv, 0, 0), n = arg_int(c, argc, argv, 1, l); if (a < 0) a += l; if (a < 0) a = 0; return sub_range(c, s, a, a + n); }
static js_val s_slice(js_ctx* c, js_val self, int argc, js_val* argv) {
    if (self.t == JT_OBJ && self.u.o->cls == JC_ARR) {
        js_obj* a = self.u.o; long long l = a->alen, x = arg_int(c, argc, argv, 0, 0), y = arg_int(c, argc, argv, 1, l); if (x < 0) x += l; if (y < 0) y += l; if (x < 0) x = 0; if (y > l) y = l;
        js_obj* r = js_array_neu(c); for (long long i = x; i < y; i++) js_array_push(c, r, a->arr[i]); return js_objval(r);
    }
    const char* s = self_str(c, self); long long l = (long long)strlen(s), a = arg_int(c, argc, argv, 0, 0), b = arg_int(c, argc, argv, 1, l); if (a < 0) a += l; if (b < 0) b += l; return sub_range(c, s, a, b);
}
static js_val s_upper(js_ctx* c, js_val self, int argc, js_val* argv) { char* d = sdup(c, self_str(c, self)); for (char* p = d; *p; p++) if (*p >= 'a' && *p <= 'z') *p -= 32; return strv(d); }
static js_val s_lower(js_ctx* c, js_val self, int argc, js_val* argv) { char* d = sdup(c, self_str(c, self)); for (char* p = d; *p; p++) if (*p >= 'A' && *p <= 'Z') *p += 32; return strv(d); }
static js_val s_trim(js_ctx* c, js_val self, int argc, js_val* argv) { const char* s = self_str(c, self); while (is_ws(*s)) s++; size_t l = strlen(s); while (l && is_ws(s[l - 1])) l--; return strv(sdup_n(c, s, l)); }
static js_val s_split(js_ctx* c, js_val self, int argc, js_val* argv) {
    const char* s = self_str(c, self); js_obj* r = js_array_neu(c);
    if (argc < 1 || argv[0].t == JT_UNDEF) { js_array_push(c, r, strv(s)); return js_objval(r); }
    if (argv[0].t == JT_OBJ) return throw_err(c, "TypeError", "split mit regulaerem Ausdruck wird nicht unterstuetzt");
    const char* sep = js_zu_str(c, argv[0]); size_t sl = strlen(sep), l = strlen(s);
    if (!sl) { for (size_t i = 0; i < l; i++) js_array_push(c, r, strv(sdup_n(c, s + i, 1))); return js_objval(r); }
    const char* p = s; for (;;) { const char* q = strstr(p, sep); if (!q) { js_array_push(c, r, strv(sdup(c, p))); break; } js_array_push(c, r, strv(sdup_n(c, p, (size_t)(q - p)))); p = q + sl; if (c->thrown) break; }
    return js_objval(r);
}
static js_val replace_gen(js_ctx* c, js_val self, int argc, js_val* argv, int alle) {
    const char* s = self_str(c, self);
    if (ARG(0).t == JT_OBJ) return throw_err(c, "TypeError", "replace mit regulaerem Ausdruck wird nicht unterstuetzt");
    const char* a = js_zu_str(c, ARG(0)); size_t al = strlen(a);
    char* r = (char*)""; const char* p = s;
    for (;;) {
        const char* q = al ? strstr(p, a) : 0; if (!q) { r = cat(c, r, p); break; }
        r = cat(c, r, sdup_n(c, p, (size_t)(q - p)));
        js_val rep = ARG(1); if (js_ist_funktion(rep)) { js_val m = strv(a); rep = call_fn(c, rep, U, 1, &m); }
        r = cat(c, r, to_str_v(c, rep).u.s); p = q + al; if (!alle || c->thrown) { r = cat(c, r, p); break; }
    }
    return strv(r);
}
static js_val s_replace(js_ctx* c, js_val self, int argc, js_val* argv) { return replace_gen(c, self, argc, argv, 0); }
static js_val s_replaceall(js_ctx* c, js_val self, int argc, js_val* argv) { return replace_gen(c, self, argc, argv, 1); }
static js_val s_repeat(js_ctx* c, js_val self, int argc, js_val* argv) { const char* s = self_str(c, self); long long n = arg_int(c, argc, argv, 0, 0); char* r = (char*)""; for (long long i = 0; i < n && i < 10000 && !c->thrown; i++) r = cat(c, r, s); return strv(r); }
static js_val s_concat(js_ctx* c, js_val self, int argc, js_val* argv) {
    if (self.t == JT_OBJ && self.u.o->cls == JC_ARR) { js_obj* r = js_array_neu(c); for (int i = 0; i < self.u.o->alen; i++) js_array_push(c, r, self.u.o->arr[i]); for (int k = 0; k < argc; k++) { if (argv[k].t == JT_OBJ && argv[k].u.o->cls == JC_ARR) for (int i = 0; i < argv[k].u.o->alen; i++) js_array_push(c, r, argv[k].u.o->arr[i]); else js_array_push(c, r, argv[k]); } return js_objval(r); }
    char* r = sdup(c, self_str(c, self)); for (int i = 0; i < argc; i++) r = cat(c, r, js_zu_str(c, argv[i])); return strv(r);
}
static js_val s_pad(js_ctx* c, js_val self, int argc, js_val* argv, int start) {
    const char* s = self_str(c, self); long long n = arg_int(c, argc, argv, 0, 0); const char* f = argc > 1 ? js_zu_str(c, argv[1]) : " "; size_t sl = strlen(s), fl = strlen(f);
    if ((long long)sl >= n || !fl || n > 10000) return strv(s);
    char* d = (char*)js_mem(c, (size_t)n + 1); size_t pad = (size_t)n - sl; char* o = d;
    if (start) { for (size_t i = 0; i < pad; i++) *o++ = f[i % fl]; memcpy(o, s, sl); o += sl; } else { memcpy(o, s, sl); o += sl; for (size_t i = 0; i < pad; i++) *o++ = f[i % fl]; }
    *o = 0; return strv(d);
}
static js_val s_padstart(js_ctx* c, js_val self, int argc, js_val* argv) { return s_pad(c, self, argc, argv, 1); }
static js_val s_padend(js_ctx* c, js_val self, int argc, js_val* argv) { return s_pad(c, self, argc, argv, 0); }
static js_val n_tostring(js_ctx* c, js_val self, int argc, js_val* argv) {
    int radix = (int)arg_int(c, argc, argv, 0, 10); if (self.t != JT_NUM || radix == 10 || radix < 2 || radix > 36) return to_str_v(c, self);
    char t[70]; int k = 0; unsigned long long u = self.u.n < 0 ? 0ULL - (unsigned long long)self.u.n : (unsigned long long)self.u.n; if (!u) t[k++] = '0';
    while (u) { int d = (int)(u % (unsigned)radix); t[k++] = (char)(d < 10 ? '0' + d : 'a' + d - 10); u /= (unsigned)radix; }
    char* r = (char*)js_mem(c, (size_t)k + 2); int o = 0; if (self.u.n < 0) r[o++] = '-'; while (k) r[o++] = t[--k]; return strv(r);
}
static js_val n_tofixed(js_ctx* c, js_val self, int argc, js_val* argv) {
    js_val s = to_str_v(c, self); long long d = arg_int(c, argc, argv, 0, 0); if (d <= 0 || self.t != JT_NUM) return s;
    char* r = cat(c, s.u.s, "."); for (long long i = 0; i < d && i < 20; i++) r = cat(c, r, "0"); return strv(r);
}

/* Arrays */
static js_val a_push(js_ctx* c, js_val self, int argc, js_val* argv) { js_obj* a = self_arr(c, self); if (!a) return U; for (int i = 0; i < argc; i++) js_array_push(c, a, argv[i]); return js_zahl(a->alen); }
static js_val a_pop(js_ctx* c, js_val self, int argc, js_val* argv) { js_obj* a = self_arr(c, self); if (!a || !a->alen) return U; return a->arr[--a->alen]; }
static js_val a_shift(js_ctx* c, js_val self, int argc, js_val* argv) { js_obj* a = self_arr(c, self); if (!a || !a->alen) return U; js_val v = a->arr[0]; memmove(a->arr, a->arr + 1, (size_t)(a->alen - 1) * sizeof(js_val)); a->alen--; return v; }
static js_val a_unshift(js_ctx* c, js_val self, int argc, js_val* argv) { js_obj* a = self_arr(c, self); if (!a) return U; arr_grow(c, a, a->alen + argc); if (a->alen + argc > a->acap) return U; memmove(a->arr + argc, a->arr, (size_t)a->alen * sizeof(js_val)); for (int i = 0; i < argc; i++) a->arr[i] = argv[i]; a->alen += argc; return js_zahl(a->alen); }
static js_val a_join(js_ctx* c, js_val self, int argc, js_val* argv) {
    js_obj* a = self_arr(c, self); if (!a) return U; const char* sep = argc && argv[0].t != JT_UNDEF ? js_zu_str(c, argv[0]) : ",";
    char* r = (char*)""; for (int i = 0; i < a->alen && !c->thrown; i++) { if (i) r = cat(c, r, sep); if (a->arr[i].t != JT_UNDEF && a->arr[i].t != JT_NULL) r = cat(c, r, to_str_v(c, a->arr[i]).u.s); } return strv(r);
}
static js_val a_reverse(js_ctx* c, js_val self, int argc, js_val* argv) { js_obj* a = self_arr(c, self); if (!a) return U; for (int i = 0, j = a->alen - 1; i < j; i++, j--) { js_val t = a->arr[i]; a->arr[i] = a->arr[j]; a->arr[j] = t; } return self; }
static js_val a_splice(js_ctx* c, js_val self, int argc, js_val* argv) {
    js_obj* a = self_arr(c, self); if (!a) return U; long long l = a->alen, st = arg_int(c, argc, argv, 0, 0), dl = arg_int(c, argc, argv, 1, l); if (st < 0) st += l; if (st < 0) st = 0; if (st > l) st = l; if (dl < 0) dl = 0; if (st + dl > l) dl = l - st;
    js_obj* rem = js_array_neu(c); for (long long i = 0; i < dl; i++) js_array_push(c, rem, a->arr[st + i]);
    int ins = argc > 2 ? argc - 2 : 0; int nl = (int)(l - dl + ins); arr_grow(c, a, nl); if (nl > a->acap) return js_objval(rem);
    memmove(a->arr + st + ins, a->arr + st + dl, (size_t)(l - st - dl) * sizeof(js_val)); for (int i = 0; i < ins; i++) a->arr[st + i] = argv[2 + i]; a->alen = nl; return js_objval(rem);
}
static js_val a_foreach_gen(js_ctx* c, js_val self, int argc, js_val* argv, int mode) {
    js_obj* a = self_arr(c, self); if (!a) return U; js_val f = ARG(0); if (!js_ist_funktion(f)) return throw_err(c, "TypeError", "Rueckruf ist keine Funktion");
    js_obj* r = js_array_neu(c); js_val found = U; js_val idx = js_zahl(-1);
    for (int i = 0; i < a->alen && !c->thrown; i++) {
        js_val args[3] = { a->arr[i], js_zahl(i), self }; js_val v = call_fn(c, f, ARG(1), 3, args); if (c->thrown) break;
        if (mode == 1) js_array_push(c, r, v);
        else if (mode == 2 && js_wahr(v)) js_array_push(c, r, a->arr[i]);
        else if (mode == 3 && js_wahr(v)) { found = a->arr[i]; idx = js_zahl(i); break; }
        else if (mode == 4 && js_wahr(v)) return js_bool(1);
        else if (mode == 5 && !js_wahr(v)) return js_bool(0);
    }
    if (mode == 1 || mode == 2) return js_objval(r); if (mode == 3) return found; if (mode == 6) return idx; if (mode == 4) return js_bool(0); if (mode == 5) return js_bool(1); return U;
}
static js_val a_foreach(js_ctx* c, js_val s, int n, js_val* v) { return a_foreach_gen(c, s, n, v, 0); }
static js_val a_map(js_ctx* c, js_val s, int n, js_val* v) { return a_foreach_gen(c, s, n, v, 1); }
static js_val a_filter(js_ctx* c, js_val s, int n, js_val* v) { return a_foreach_gen(c, s, n, v, 2); }
static js_val a_find(js_ctx* c, js_val s, int n, js_val* v) { return a_foreach_gen(c, s, n, v, 3); }
static js_val a_some(js_ctx* c, js_val s, int n, js_val* v) { return a_foreach_gen(c, s, n, v, 4); }
static js_val a_every(js_ctx* c, js_val s, int n, js_val* v) { return a_foreach_gen(c, s, n, v, 5); }
static js_val a_findindex(js_ctx* c, js_val s, int n, js_val* v) { a_foreach_gen(c, s, n, v, 3); js_obj* a = self_arr(c, s); js_val f = n ? v[0] : U; if (!a) return U; for (int i = 0; i < a->alen && !c->thrown; i++) { js_val args[3] = { a->arr[i], js_zahl(i), s }; if (js_wahr(call_fn(c, f, U, 3, args))) return js_zahl(i); } return js_zahl(-1); }
static js_val a_reduce(js_ctx* c, js_val self, int argc, js_val* argv) {
    js_obj* a = self_arr(c, self); if (!a) return U; js_val f = ARG(0); int i = 0; js_val acc;
    if (argc > 1) acc = argv[1]; else { if (!a->alen) return throw_err(c, "TypeError", "reduce eines leeren Arrays ohne Startwert"); acc = a->arr[0]; i = 1; }
    for (; i < a->alen && !c->thrown; i++) { js_val args[4] = { acc, a->arr[i], js_zahl(i), self }; acc = call_fn(c, f, U, 4, args); }
    return acc;
}
typedef struct { js_ctx* c; js_val f; } sortctx;
static int sort_cmp(sortctx* s, js_val a, js_val b) {
    if (s->c->thrown) return 0;
    if (a.t == JT_UNDEF) return b.t == JT_UNDEF ? 0 : 1; if (b.t == JT_UNDEF) return -1;
    if (js_ist_funktion(s->f)) { js_val args[2] = { a, b }; js_val r = call_fn(s->c, s->f, U, 2, args); int ok; long long n = js_zu_zahl(s->c, r, &ok); return !ok ? 0 : (n < 0 ? -1 : n > 0); }
    return strcmp(to_str_v(s->c, a).u.s, to_str_v(s->c, b).u.s);
}
static void msort(sortctx* s, js_val* a, js_val* t, int n) {
    if (n < 2) return; int m = n / 2; msort(s, a, t, m); msort(s, a + m, t, n - m);
    int i = 0, j = m, k = 0; while (i < m && j < n) t[k++] = sort_cmp(s, a[j], a[i]) < 0 ? a[j++] : a[i++]; while (i < m) t[k++] = a[i++]; while (j < n) t[k++] = a[j++];
    memcpy(a, t, (size_t)n * sizeof(js_val));
}
static js_val a_sort(js_ctx* c, js_val self, int argc, js_val* argv) { js_obj* a = self_arr(c, self); if (!a || a->alen < 2) return self; js_val* t = (js_val*)js_mem(c, (size_t)a->alen * sizeof(js_val)); if (!t) return self; sortctx s = { c, ARG(0) }; msort(&s, a->arr, t, a->alen); return self; }
static js_val a_fill(js_ctx* c, js_val self, int argc, js_val* argv) { js_obj* a = self_arr(c, self); if (!a) return U; for (int i = 0; i < a->alen; i++) a->arr[i] = ARG(0); return self; }

/* Funktionen: call/apply/bind(nur call/apply) */
static js_val fn_call(js_ctx* c, js_val self, int argc, js_val* argv) { return call_fn(c, self, ARG(0), argc > 1 ? argc - 1 : 0, argv + 1); }
static js_val fn_apply(js_ctx* c, js_val self, int argc, js_val* argv) {
    js_val a = ARG(1); if (a.t == JT_OBJ && a.u.o->cls == JC_ARR) return call_fn(c, self, ARG(0), a.u.o->alen, a.u.o->arr); return call_fn(c, self, ARG(0), 0, 0);
}

/* JSON */
static char* json_quote(js_ctx* c, const char* s) {
    size_t l = strlen(s); char* d = (char*)js_mem(c, l * 6 + 3); if (!d) return (char*)"\"\""; size_t o = 0; d[o++] = '"';
    for (; *s; s++) { unsigned char ch = (unsigned char)*s; if (ch == '"' || ch == '\\') { d[o++] = '\\'; d[o++] = (char)ch; } else if (ch == '\n') { d[o++] = '\\'; d[o++] = 'n'; } else if (ch == '\r') { d[o++] = '\\'; d[o++] = 'r'; } else if (ch == '\t') { d[o++] = '\\'; d[o++] = 't'; } else if (ch < 32) { const char* h = "0123456789abcdef"; d[o++] = '\\'; d[o++] = 'u'; d[o++] = '0'; d[o++] = '0'; d[o++] = h[ch >> 4]; d[o++] = h[ch & 15]; } else d[o++] = (char)ch; }
    d[o++] = '"'; d[o] = 0; return d;
}
static js_val json_str(js_ctx* c, js_val v, int tief, int* ausgelassen) {
    *ausgelassen = 0; if (tief > 20) return strv("null");
    switch (v.t) {
    case JT_UNDEF: *ausgelassen = 1; return U;
    case JT_NULL: case JT_NAN: return strv("null");
    case JT_BOOL: case JT_NUM: return to_str_v(c, v);
    case JT_STR: return strv(json_quote(c, v.u.s));
    default: {
        js_obj* o = v.u.o; if (o->cls == JC_FUNC || o->cls == JC_NATIVE || o->cls == JC_HOST) { *ausgelassen = 1; return U; }
        char* r = (char*)""; int first = 1;
        if (o->cls == JC_ARR) { r = cat(c, r, "["); for (int i = 0; i < o->alen && !c->thrown; i++) { int om; js_val e = json_str(c, o->arr[i], tief + 1, &om); if (!first) r = cat(c, r, ","); first = 0; r = cat(c, r, om ? "null" : e.u.s); } return strv(cat(c, r, "]")); }
        r = cat(c, r, "{"); int cnt = 0; for (js_prop* p = o->props; p; p = p->next) cnt++;
        js_prop** tmp = (js_prop**)js_mem(c, (size_t)(cnt + 1) * sizeof(js_prop*)); int k = 0; if (tmp) for (js_prop* p = o->props; p; p = p->next) tmp[k++] = p;
        for (int i = k - 1; i >= 0 && !c->thrown; i--) { int om; js_val e = json_str(c, tmp[i]->v, tief + 1, &om); if (om) continue; if (!first) r = cat(c, r, ","); first = 0; r = cat(c, r, json_quote(c, tmp[i]->name)); r = cat(c, r, ":"); r = cat(c, r, e.u.s); }
        return strv(cat(c, r, "}"));
    }
    }
}
static js_val j_stringify(js_ctx* c, js_val self, int argc, js_val* argv) { int om; js_val r = json_str(c, ARG(0), 0, &om); return om ? U : r; }
typedef struct { js_ctx* c; const char* p; int err; int tief; } jp;
static void jws(jp* j) { while (is_ws(*j->p)) j->p++; }
static js_val jval(jp* j);
static js_val jparse_str(jp* j) {
    j->p++; const char* s = j->p; size_t n = 0; for (const char* t = s; *t && *t != '"'; t++) { if (*t == '\\' && t[1]) t++; n++; }
    char* d = (char*)js_mem(j->c, n + 1); size_t o = 0;
    while (*j->p && *j->p != '"') { if (*j->p == '\\') { j->p++; char e; j->p = esc_lesen(j->p, &e); d[o++] = e; } else d[o++] = *j->p++; }
    if (*j->p != '"') { j->err = 1; return U; } j->p++; d[o] = 0; return strv(d);
}
static js_val jval(jp* j) {
    jws(j); if (j->err || ++j->tief > 40) { j->err = 1; return U; }
    js_val r = U; char ch = *j->p;
    if (ch == '{') {
        j->p++; js_obj* o = obj_neu_cls(j->c, JC_OBJ, j->c->p_obj); r = js_objval(o); jws(j);
        if (*j->p == '}') j->p++; else for (;;) { jws(j); if (*j->p != '"') { j->err = 1; break; } js_val k = jparse_str(j); jws(j); if (*j->p != ':') { j->err = 1; break; } j->p++; js_val v = jval(j); if (j->err) break; prop_set(j->c, o, k.u.s, v); jws(j); if (*j->p == ',') { j->p++; continue; } if (*j->p == '}') { j->p++; break; } j->err = 1; break; }
    } else if (ch == '[') {
        j->p++; js_obj* a = js_array_neu(j->c); r = js_objval(a); jws(j);
        if (*j->p == ']') j->p++; else for (;;) { js_val v = jval(j); if (j->err) break; js_array_push(j->c, a, v); jws(j); if (*j->p == ',') { j->p++; continue; } if (*j->p == ']') { j->p++; break; } j->err = 1; break; }
    } else if (ch == '"') r = jparse_str(j);
    else if (!strncmp(j->p, "true", 4)) { j->p += 4; r = js_bool(1); } else if (!strncmp(j->p, "false", 5)) { j->p += 5; r = js_bool(0); } else if (!strncmp(j->p, "null", 4)) { j->p += 4; r = js_null(); }
    else if (ch == '-' || (ch >= '0' && ch <= '9')) { int neg = 0; if (ch == '-') { neg = 1; j->p++; } long long n = 0; while (*j->p >= '0' && *j->p <= '9') n = n * 10 + (*j->p++ - '0'); if (*j->p == '.') { j->p++; while (*j->p >= '0' && *j->p <= '9') j->p++; } r = js_zahl(neg ? -n : n); }
    else j->err = 1;
    j->tief--; return r;
}
static js_val j_parse(js_ctx* c, js_val self, int argc, js_val* argv) {
    jp j = { c, js_zu_str(c, ARG(0)), 0, 0 }; js_val r = jval(&j); jws(&j); if (j.err || *j.p) return throw_err(c, "SyntaxError", "JSON.parse: ungueltiger Text"); return r;
}

/* Zeitgeber */
static js_val t_set(js_ctx* c, int argc, js_val* argv, int wieder) {
    if (!js_ist_funktion(ARG(0))) return throw_err(c, "TypeError", "Zeitgeber braucht eine Funktion");
    timer* t = (timer*)js_mem(c, sizeof *t); if (!t) return U; long long ms = arg_int(c, argc, argv, 1, 0); if (ms < 0) ms = 0; if (wieder && ms < 10) ms = 10;
    t->id = ++c->timer_id; t->fn = argv[0]; t->due = (c->w && c->w->zeit_ms ? c->w->zeit_ms() : 0) + (unsigned long long)ms; t->iv = wieder ? (unsigned long long)ms : 0; t->aktiv = 1;
    timer** pp = &c->timers; while (*pp) pp = &(*pp)->next; *pp = t; return js_zahl(t->id);
}
static js_val f_settimeout(js_ctx* c, js_val s, int n, js_val* v) { return t_set(c, n, v, 0); }
static js_val f_setinterval(js_ctx* c, js_val s, int n, js_val* v) { return t_set(c, n, v, 1); }
static js_val f_cleartimer(js_ctx* c, js_val s, int n, js_val* v) { long long id = arg_int(c, n, v, 0, -1); for (timer* t = c->timers; t; t = t->next) if (t->id == id) t->aktiv = 0; return U; }
int js_zeitgeber_offen(js_ctx* c) { for (timer* t = c->timers; t; t = t->next) if (t->aktiv) return 1; return 0; }
int js_zeitgeber_faellig(js_ctx* c, unsigned long long jetzt) {
    int lief = 0;
    for (timer* t = c->timers; t && !c->fatal; t = t->next) {
        if (!t->aktiv || t->due > jetzt) continue;
        if (t->iv) t->due = jetzt + t->iv; else t->aktiv = 0;
        if (!js_aufrufen(c, t->fn, U, 0, 0, 0) && c->w && c->w->fehler) c->w->fehler(js_letzter_fehler(c));
        lief = 1;
    }
    return lief;
}

/* ═══════════════════════ Einstieg ═══════════════════════ */
static void def_fn(js_ctx* c, js_obj* o, const char* name, js_native_fn f) { prop_set(c, o, name, js_native(c, f)); }
js_ctx* js_neu(const js_wirt* wirt) {
    js_ctx* c = (js_ctx*)JS_ALLOC(sizeof *c); if (!c) return 0; memset(c, 0, sizeof *c); c->w = wirt; c->rnd = 88172645463325252ULL;
    c->p_obj = obj_neu_cls(c, JC_OBJ, 0); c->p_fn = obj_neu_cls(c, JC_OBJ, c->p_obj); c->p_arr = obj_neu_cls(c, JC_OBJ, c->p_obj); c->p_str = obj_neu_cls(c, JC_OBJ, c->p_obj); c->p_num = obj_neu_cls(c, JC_OBJ, c->p_obj);
    c->global = scope_neu(c, 0); c->global->has_this = 1; c->global->thisv = U;
    def_fn(c, c->p_obj, "hasOwnProperty", f_hasown); def_fn(c, c->p_obj, "toString", f_obj_tostring);
    def_fn(c, c->p_fn, "call", fn_call); def_fn(c, c->p_fn, "apply", fn_apply);
    def_fn(c, c->p_str, "charAt", s_charat); def_fn(c, c->p_str, "charCodeAt", s_charcode); def_fn(c, c->p_str, "indexOf", s_indexof); def_fn(c, c->p_str, "lastIndexOf", s_lastindexof);
    def_fn(c, c->p_str, "includes", s_includes); def_fn(c, c->p_str, "startsWith", s_startswith); def_fn(c, c->p_str, "endsWith", s_endswith); def_fn(c, c->p_str, "substring", s_substring);
    def_fn(c, c->p_str, "substr", s_substr); def_fn(c, c->p_str, "slice", s_slice); def_fn(c, c->p_str, "toUpperCase", s_upper); def_fn(c, c->p_str, "toLowerCase", s_lower);
    def_fn(c, c->p_str, "trim", s_trim); def_fn(c, c->p_str, "split", s_split); def_fn(c, c->p_str, "replace", s_replace); def_fn(c, c->p_str, "replaceAll", s_replaceall);
    def_fn(c, c->p_str, "repeat", s_repeat); def_fn(c, c->p_str, "concat", s_concat); def_fn(c, c->p_str, "padStart", s_padstart); def_fn(c, c->p_str, "padEnd", s_padend);
    def_fn(c, c->p_num, "toString", n_tostring); def_fn(c, c->p_num, "toFixed", n_tofixed);
    def_fn(c, c->p_arr, "push", a_push); def_fn(c, c->p_arr, "pop", a_pop); def_fn(c, c->p_arr, "shift", a_shift); def_fn(c, c->p_arr, "unshift", a_unshift); def_fn(c, c->p_arr, "join", a_join);
    def_fn(c, c->p_arr, "reverse", a_reverse); def_fn(c, c->p_arr, "splice", a_splice); def_fn(c, c->p_arr, "slice", s_slice); def_fn(c, c->p_arr, "concat", s_concat);
    def_fn(c, c->p_arr, "indexOf", s_indexof); def_fn(c, c->p_arr, "lastIndexOf", s_lastindexof); def_fn(c, c->p_arr, "includes", s_includes);
    def_fn(c, c->p_arr, "forEach", a_foreach); def_fn(c, c->p_arr, "map", a_map); def_fn(c, c->p_arr, "filter", a_filter); def_fn(c, c->p_arr, "find", a_find); def_fn(c, c->p_arr, "findIndex", a_findindex);
    def_fn(c, c->p_arr, "some", a_some); def_fn(c, c->p_arr, "every", a_every); def_fn(c, c->p_arr, "reduce", a_reduce); def_fn(c, c->p_arr, "sort", a_sort); def_fn(c, c->p_arr, "fill", a_fill);
    js_global_setzen(c, "parseInt", js_native(c, f_parseint)); js_global_setzen(c, "parseFloat", js_native(c, f_parseint)); js_global_setzen(c, "isNaN", js_native(c, f_isnan));
    js_global_setzen(c, "isFinite", js_native(c, f_isnan));
    js_global_setzen(c, "setTimeout", js_native(c, f_settimeout)); js_global_setzen(c, "setInterval", js_native(c, f_setinterval));
    js_global_setzen(c, "clearTimeout", js_native(c, f_cleartimer)); js_global_setzen(c, "clearInterval", js_native(c, f_cleartimer));
    js_obj* num = js_obj_neu(c, JC_NATIVE); num->nat = f_number; num->proto = c->p_fn; js_global_setzen(c, "Number", js_objval(num));
    js_obj* str = js_obj_neu(c, JC_NATIVE); str->nat = f_string; str->proto = c->p_fn; def_fn(c, str, "fromCharCode", s_fromcc); js_global_setzen(c, "String", js_objval(str));
    js_global_setzen(c, "Boolean", js_native(c, f_boolean));
    js_obj* arr = js_obj_neu(c, JC_NATIVE); arr->nat = f_array; arr->proto = c->p_fn; def_fn(c, arr, "isArray", f_isarray); js_global_setzen(c, "Array", js_objval(arr));
    js_obj* ob = js_obj_neu(c, JC_NATIVE); ob->nat = f_object; ob->proto = c->p_fn; def_fn(c, ob, "keys", f_keys); def_fn(c, ob, "values", f_values); def_fn(c, ob, "assign", f_assign); js_global_setzen(c, "Object", js_objval(ob));
    const char* en[] = { "Error", "TypeError", "RangeError", "SyntaxError", "ReferenceError", 0 }; for (int i = 0; en[i]; i++) js_global_setzen(c, en[i], js_native(c, f_error));
    js_obj* m = js_obj_neu(c, JC_OBJ); def_fn(c, m, "floor", m_floor); def_fn(c, m, "ceil", m_floor); def_fn(c, m, "round", m_floor); def_fn(c, m, "trunc", m_floor); def_fn(c, m, "abs", m_abs); def_fn(c, m, "sign", m_sign);
    def_fn(c, m, "min", m_min); def_fn(c, m, "max", m_max); def_fn(c, m, "pow", m_pow); def_fn(c, m, "sqrt", m_sqrt); def_fn(c, m, "random", m_random); prop_set(c, m, "PI", js_zahl(3)); js_global_setzen(c, "Math", js_objval(m));
    js_obj* j = js_obj_neu(c, JC_OBJ); def_fn(c, j, "stringify", j_stringify); def_fn(c, j, "parse", j_parse); js_global_setzen(c, "JSON", js_objval(j));
    js_obj* d = js_obj_neu(c, JC_OBJ); def_fn(c, d, "now", date_now); js_global_setzen(c, "Date", js_objval(d));
    js_obj* con = js_obj_neu(c, JC_OBJ); def_fn(c, con, "log", f_log); def_fn(c, con, "info", f_log); def_fn(c, con, "warn", f_log); def_fn(c, con, "error", f_log); def_fn(c, con, "debug", f_log); js_global_setzen(c, "console", js_objval(con));
    return c;
}
void js_frei(js_ctx* c) { if (!c) return; blk* b = c->blocks; while (b) { blk* n = b->next; JS_FREE(b); b = n; } JS_FREE(c); }
const char* js_letzter_fehler(js_ctx* c) { return c->nerr ? c->err : ""; }
int js_fehler_anzahl(js_ctx* c) { return c->nerr; }

#define EINTRITT(c) char marke_; do { if ((c)->depth++ == 0) { (c)->stackbase = &marke_; (c)->steps = 0; (c)->calldepth = 0; if (!(c)->oom) (c)->fatal = 0; } } while (0)
static void austritt(js_ctx* c) { if (--c->depth == 0) c->stackbase = 0; }

int js_ausfuehren(js_ctx* c, const char* quelle, js_val self) {
    EINTRITT(c); (void)marke_;
    c->nerr = 0; c->thrown = 0; c->line = 1;
    parser ps; memset(&ps, 0, sizeof ps); ps.c = c; ps.L.src = quelle; ps.L.p = quelle; ps.L.line = 1;
    node* vars = 0; ps.vars = &vars;
    lex_next(&ps);
    node* first = 0; node** t = &first;
    while (ps.L.kind != T_EOF && !ps.err) { node* s = parse_stmt(&ps); if (s) { *t = s; while (s->next) s = s->next; t = &s->next; } }
    int ok = 1;
    if (ps.err) ok = 0;
    else {
        scope* sc = c->global; scope* run = scope_neu(c, sc); run = sc; (void)run;
        js_val oldthis = c->global->thisv; c->global->thisv = self;
        for (node* v = vars; v; v = v->next) if (!var_find(c->global, v->str, 0)) var_def(c, c->global, v->str, U);
        int st = exec_list(c, first, c->global);
        c->global->thisv = oldthis;
        if (st == S_THR || c->thrown) ok = 0;
    }
    if (!ok && !c->nerr) fehler_text(c, "Fehler", 0);
    c->thrown = 0;
    austritt(c);
    return ok;
}
int js_aufrufen(js_ctx* c, js_val fn, js_val self, int argc, js_val* argv, js_val* ergebnis) {
    EINTRITT(c); (void)marke_;
    c->nerr = 0; c->thrown = 0;
    js_val r = call_fn(c, fn, self, argc, argv);
    int ok = !c->thrown; if (!ok && !c->nerr) fehler_text(c, "Fehler", 0);
    c->thrown = 0;
    if (ergebnis) *ergebnis = r;
    austritt(c);
    return ok;
}
