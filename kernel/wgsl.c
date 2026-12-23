/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
/* wgsl.c — WGSL-Frontend und Compute-Interpreter. Teile ws1..ws4 (Lexer/Typen, Parser, Auswertung, Builtins/API) */
#include "wgsl.h"
#include "glsl.h"
#include "par.h"
#include "wgpu.h"
#include <stdlib.h>
#include <string.h>
#include <stdint.h>

static int wg_strncmp(const char* a, const char* b, size_t n) { for (size_t i = 0; i < n; i++) { if (a[i] != b[i]) return (unsigned char)a[i] - (unsigned char)b[i]; if (!a[i]) return 0; } return 0; }
#define MAXBIND 32
#define MAXENT 16
#define MAXPARAM 12
#define MAXMEM 24
#define MAXLANE 256
#define NAMELEN 40
#define MAXIO 32
#define MAXLOC 16

/* ───────── Lexer ───────── */
enum { TK_EOF, TK_ID, TK_INT, TK_FLT, TK_P };
enum { P_EQ = 256, P_NE, P_LE, P_GE, P_LAND, P_LOR, P_SHL, P_SHR, P_INC, P_DEC, P_ADDEQ, P_SUBEQ, P_MULEQ, P_DIVEQ, P_MODEQ, P_ANDEQ, P_OREQ, P_XOREQ, P_SHLEQ, P_SHREQ, P_ARROW };
struct tok { uint8_t t, suf, adj; int p; int line, col; const char* s; int len; uint64_t iv; double dv; };

struct wty { uint8_t kind; int n, m, el; int size, align, stride; int sidx; uint8_t space, access; };
enum { K_VOID, K_BOOL, K_I32, K_U32, K_F32, K_AINT, K_AFLT, K_VEC, K_MAT, K_ARR, K_STRUCT, K_ATOMIC, K_PTR, K_OPAQUE };
enum { T_VOID, T_BOOL, T_I32, T_U32, T_F32, T_AINT, T_AFLT };
enum { SP_FUNC, SP_PRIV, SP_WG, SP_STOR, SP_UNI, SP_HANDLE };
/* Textur-/Sampler-Arten (wty.n bei K_OPAQUE) */
enum { TK_NONE, TK_1D, TK_2D, TK_2DA, TK_3D, TK_CUBE, TK_CUBEA, TK_MS2D, TK_D2D, TK_D2DA, TK_DCUBE, TK_DCUBEA, TK_DMS2D, TK_S1D, TK_S2D, TK_S2DA, TK_S3D, TK_SAMP = 20, TK_SAMPC = 21 };

struct sdef { char name[NAMELEN]; int nmem; struct { char name[NAMELEN]; int ty, off; int builtin; int ali, siz; int loc, interp, samp; } mem[MAXMEM]; };

struct ex;
struct var { char name[NAMELEN]; int ty; uint8_t space, access, imm; int off, bind; struct ex* cv; };

enum { E_LIT, E_CONSTV, E_VAR, E_UN, E_BIN, E_LAND, E_LOR, E_CALLU, E_CALLB, E_CTOR, E_IDX, E_MEMBER, E_SWZ, E_ADDR, E_DEREF };
struct ex {
    uint8_t op, isref, cnst, nsw, ro, sp; int ty, line, col;
    struct ex *a, *b, *c; struct ex** args; int na;
    int i0, i1;                     /* E_UN/E_BIN: Operator; E_VAR: space/off/bind; E_MEMBER: Wortversatz; E_CALLU: Funktion; E_CALLB: Builtin-ID */
    int64_t iv; double dv; uint32_t k[4]; uint32_t* w; uint8_t sw[4];
};

enum { S_BLOCK, S_VAR, S_ASSIGN, S_IF, S_SWITCH, S_CASE, S_LOOP, S_FOR, S_WHILE, S_BREAK, S_CONT, S_RET, S_CALL, S_NOP, S_DISCARD };
struct stmt {
    uint8_t op; int line;
    struct ex *e, *e2; struct stmt *s1, *s2, *s3, *next;
    int off, ty, aop; uint32_t* selv; int nsel; int isdef; int hasinit;
};

struct bin_in { int kind, off; };
struct io { int8_t builtin; int8_t interp, samp; int loc, ty, off, n, sk; };
struct fn {
    char name[NAMELEN]; int np, pty[MAXPARAM], poff[MAXPARAM]; char pname[MAXPARAM][NAMELEN];
    int ret; struct stmt* body; int frame, maxframe;
    int stage, wx, wy, wz; int wxe[3];
    uint64_t used; int calls[24]; int ncalls;
    int tokbody, sigdone, bodydone, gdi;
    struct bin_in bi[MAXPARAM * 2]; int nbi; int maxdepth;
    struct io in[MAXIO], out[MAXIO]; int nin, nout; int retwords;
};

struct cst { char name[NAMELEN]; int ty; int isov; int ok; uint32_t* w; struct ex* abs; /* abstrakte Konstante: Literalknoten */ };
struct gv { char name[NAMELEN]; int ty; uint8_t space, access; int off, bind; uint32_t* initw; int imm; };

enum { GD_STRUCT, GD_ALIAS, GD_CONST, GD_OVERRIDE, GD_VAR, GD_FN, GD_ASSERT };
struct gdecl { uint8_t kind; char name[NAMELEN]; int tok, state, idx; };

struct arch { struct arch* next; size_t used, cap; };
struct wg_mod {
    char* src; struct tok* tk; int ntk, captk;
    struct wty* ty; int nty, capty;
    struct sdef* st; int nst, capst;
    struct gv* gv; int ngv, capgv;
    struct fn* fn; int nfn, capfn;
    struct cst* cs; int ncs, capcs;
    struct gdecl* gd; int ngd, capgd;
    struct arch* ar;
    int privwords, wgwords;
    struct wg_bindinfo bi[MAXBIND]; int nbi;
    struct wg_entryinfo en[MAXENT]; int enfn[MAXENT]; int nen;
    char err[200]; int eline, ecol;
    const char** ovn; const double* ovv; int nov;
    intptr_t jb[5];
    int ctype_cmpx;   /* Typ __atomic_compare_exchange_result */
    int ptrwords; int lenient;
    uint32_t* tmpw; int tmpn;
};

/* ───────── Fehler / Speicher ───────── */
__attribute__((noreturn)) static void m_fail(struct wg_mod* m, int line, int col, const char* msg, const char* zusatz) {
    int i = 0; if (!m->err[0]) {
        for (; msg[i] && i < 150; i++) m->err[i] = msg[i];
        if (zusatz) { m->err[i++] = ' '; m->err[i++] = '\''; for (int j = 0; zusatz[j] && i < 190; j++) m->err[i++] = zusatz[j]; m->err[i++] = '\''; }
        m->err[i] = 0; m->eline = line; m->ecol = col;
    }
    __builtin_longjmp(m->jb, 1);
}
static void* ar_alloc(struct wg_mod* m, size_t n) {
    n = (n + 15) & ~(size_t)15;
    if (!m->ar || m->ar->used + n > m->ar->cap) {
        size_t cap = n + sizeof(struct arch) + 16 > 65536 ? n + sizeof(struct arch) + 16 : 65536;
        struct arch* a = (struct arch*)calloc(1, cap); if (!a) m_fail(m, 0, 0, "out of memory", 0);
        a->cap = cap; a->used = (sizeof(struct arch) + 15) & ~(size_t)15; a->next = m->ar; m->ar = a;
    }
    void* p = (char*)m->ar + m->ar->used; m->ar->used += n; return p;
}
#define GROW(arr, n, cap, T) do { if ((n) >= (cap)) { int nc = (cap) ? (cap) * 2 : 16; T* np_ = (T*)realloc((arr), (size_t)nc * sizeof(T)); if (!np_) m_fail(m, 0, 0, "out of memory", 0); (arr) = np_; (cap) = nc; } } while (0)

static int is_idc(int c) { return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || c == '_' || (c >= '0' && c <= '9'); }

static void lex(struct wg_mod* m) {
    const char* s = m->src; int i = 0, line = 1, lstart = 0; int prev_end = -1;
    for (;;) {
        for (;;) {
            char c = s[i];
            if (c == '\n') { line++; i++; lstart = i; }
            else if (c == ' ' || c == '\t' || c == '\r' || c == '\f' || c == '\v') i++;
            else if (c == '/' && s[i + 1] == '/') { while (s[i] && s[i] != '\n') i++; }
            else if (c == '/' && s[i + 1] == '*') {
                int d = 1; i += 2;
                while (s[i] && d) {
                    if (s[i] == '\n') { line++; lstart = i + 1; i++; }
                    else if (s[i] == '/' && s[i + 1] == '*') { d++; i += 2; }
                    else if (s[i] == '*' && s[i + 1] == '/') { d--; i += 2; }
                    else i++;
                }
            } else break;
        }
        GROW(m->tk, m->ntk, m->captk, struct tok);
        struct tok* t = &m->tk[m->ntk++]; memset(t, 0, sizeof *t);
        t->line = line; t->col = i - lstart + 1; t->s = s + i; t->adj = (prev_end == i);
        char c = s[i];
        if (!c) { t->t = TK_EOF; return; }
        if ((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || c == '_') {
            int j = i; while (is_idc(s[j])) j++;
            t->t = TK_ID; t->len = j - i; i = j;
        } else if ((c >= '0' && c <= '9') || (c == '.' && s[i + 1] >= '0' && s[i + 1] <= '9')) {
            int j = i; int isf = 0;
            if (c == '0' && (s[j + 1] == 'x' || s[j + 1] == 'X')) {
                j += 2; uint64_t v = 0; int nd = 0;
                while ((s[j] >= '0' && s[j] <= '9') || (s[j] >= 'a' && s[j] <= 'f') || (s[j] >= 'A' && s[j] <= 'F')) {
                    int d = s[j] <= '9' ? s[j] - '0' : (s[j] | 32) - 'a' + 10; v = v * 16 + (uint64_t)d; j++; nd++;
                }
                if (!nd) m_fail(m, line, i - lstart + 1, "malformed hex literal", 0);
                t->t = TK_INT; t->iv = v;
                if (s[j] == 'i' || s[j] == 'u') t->suf = (uint8_t)s[j++];
            } else {
                double mant = 0; int scale = 0; uint64_t iv = 0; int ovf = 0;
                while (s[j] >= '0' && s[j] <= '9') { int d = s[j] - '0'; mant = mant * 10 + d; if (iv > (UINT64_MAX - 9) / 10) ovf = 1; else iv = iv * 10 + (uint64_t)d; j++; }
                if (s[j] == '.') { isf = 1; j++; while (s[j] >= '0' && s[j] <= '9') { mant = mant * 10 + (s[j] - '0'); scale--; j++; } }
                if (s[j] == 'e' || s[j] == 'E') {
                    int k = j + 1, sg = 1; if (s[k] == '+') k++; else if (s[k] == '-') { sg = -1; k++; }
                    if (s[k] >= '0' && s[k] <= '9') { int ex = 0; while (s[k] >= '0' && s[k] <= '9') { if (ex < 10000) ex = ex * 10 + (s[k] - '0'); k++; } scale += sg * ex; isf = 1; j = k; }
                }
                if (s[j] == 'f' || s[j] == 'h') isf = 1;
                if (isf) {
                    double v = mant; int sc = scale; double p10 = 1;
                    int a = sc < 0 ? -sc : sc; if (a > 400) a = 400;
                    double b = 10; int e = a; while (e) { if (e & 1) p10 *= b; b *= b; e >>= 1; }
                    v = sc < 0 ? v / p10 : v * p10;
                    t->t = TK_FLT; t->dv = v;
                    if (s[j] == 'f' || s[j] == 'h') t->suf = (uint8_t)s[j++];
                } else {
                    if (ovf) m_fail(m, line, i - lstart + 1, "integer literal too large", 0);
                    t->t = TK_INT; t->iv = iv;
                    if (s[j] == 'i' || s[j] == 'u') t->suf = (uint8_t)s[j++];
                }
            }
            t->len = j - i; i = j;
        } else {
            static const struct { const char* s; int c; } mp[] = {
                { "<<=", P_SHLEQ }, { "==", P_EQ }, { "!=", P_NE }, { "<=", P_LE }, { ">=", P_GE }, { "&&", P_LAND }, { "||", P_LOR }, { "<<", P_SHL },
                { "++", P_INC }, { "--", P_DEC }, { "+=", P_ADDEQ }, { "-=", P_SUBEQ }, { "*=", P_MULEQ }, { "/=", P_DIVEQ }, { "%=", P_MODEQ },
                { "&=", P_ANDEQ }, { "|=", P_OREQ }, { "^=", P_XOREQ }, { "->", P_ARROW }, { 0, 0 } };
            t->t = TK_P; t->p = c; t->len = 1;
            for (int k = 0; mp[k].s; k++) { int L = (int)strlen(mp[k].s); if (!wg_strncmp(s + i, mp[k].s, (size_t)L)) { t->p = mp[k].c; t->len = L; break; } }
            if (!strchr("{}()[]<>;:,.=+-*/%&|^!~@", c) && t->p == c) m_fail(m, line, i - lstart + 1, "unexpected character", 0);
            i += t->len;
        }
        prev_end = i;
    }
}

/* ───────── Typen ───────── */
static int ty_new(struct wg_mod* m, struct wty* t) {
    for (int i = 0; i < m->nty; i++) {
        struct wty* o = &m->ty[i];
        if (o->kind == t->kind && o->n == t->n && o->m == t->m && o->el == t->el && o->sidx == t->sidx && o->space == t->space && o->access == t->access && t->kind != K_STRUCT) return i;
    }
    GROW(m->ty, m->nty, m->capty, struct wty);
    m->ty[m->nty] = *t; return m->nty++;
}
static int ty_scalar_of(const struct wg_mod* m, int t) { const struct wty* x = &m->ty[t]; return (x->kind == K_VEC || x->kind == K_MAT) ? x->el : t; }
static int is_abs(int t) { return t == T_AINT || t == T_AFLT; }
static int is_scalar(int t) { return t >= T_BOOL && t <= T_AFLT; }
static int is_int_k(int t) { return t == T_I32 || t == T_U32 || t == T_AINT; }
static int is_float_k(int t) { return t == T_F32 || t == T_AFLT; }
static int ty_vec(struct wg_mod* m, int n, int el) {
    struct wty t; memset(&t, 0, sizeof t); t.kind = K_VEC; t.n = n; t.el = el; t.size = n == 3 ? 12 : n * 4; t.align = n == 2 ? 8 : n == 1 ? 4 : 16; t.sidx = -1; if (n == 2) t.align = 8; return ty_new(m, &t);
}
static int mat_cs(int r) { return r == 3 ? 4 : r; }
static int ty_mat(struct wg_mod* m, int c, int r, int el) {
    struct wty t; memset(&t, 0, sizeof t); t.kind = K_MAT; t.n = c; t.m = r; t.el = el; t.sidx = -1;
    t.align = r == 2 ? 8 : 16; t.stride = mat_cs(r) * 4; t.size = c * t.stride; return ty_new(m, &t);
}
static int ty_arr(struct wg_mod* m, int el, int n) {
    struct wty t; memset(&t, 0, sizeof t); t.kind = K_ARR; t.n = n; t.el = el; t.sidx = -1;
    int a = m->ty[el].align, s = m->ty[el].size; t.align = a; t.stride = (s + a - 1) / a * a; t.size = n * t.stride; return ty_new(m, &t);
}
static int ty_ptr(struct wg_mod* m, int el, int space, int access) {
    struct wty t; memset(&t, 0, sizeof t); t.kind = K_PTR; t.el = el; t.space = (uint8_t)space; t.access = (uint8_t)access; t.size = 8; t.align = 8; t.sidx = -1; return ty_new(m, &t);
}
static int ty_atomic(struct wg_mod* m, int el) {
    struct wty t; memset(&t, 0, sizeof t); t.kind = K_ATOMIC; t.el = el; t.size = 4; t.align = 4; t.sidx = -1; return ty_new(m, &t);
}
static int ty_struct_done(struct wg_mod* m, int si) {
    struct sdef* s = &m->st[si]; int off = 0, al = 4;
    for (int i = 0; i < s->nmem; i++) {
        struct wty* t = &m->ty[s->mem[i].ty]; int a = t->align; if (s->mem[i].ali > a) a = s->mem[i].ali; if (a > al) al = a;
        off = (off + a - 1) / a * a; s->mem[i].off = off; off += (s->mem[i].siz > t->size ? s->mem[i].siz : t->size);
    }
    struct wty t; memset(&t, 0, sizeof t); t.kind = K_STRUCT; t.sidx = si; t.align = al; t.size = (off + al - 1) / al * al; if (!t.size) t.size = 4;
    GROW(m->ty, m->nty, m->capty, struct wty); m->ty[m->nty] = t; return m->nty++;
}
static void ty_init(struct wg_mod* m) {
    struct wty t; memset(&t, 0, sizeof t); t.sidx = -1;
    for (int k = K_VOID; k <= K_AFLT; k++) { t.kind = (uint8_t)k; t.size = k == K_VOID ? 0 : 4; t.align = 4; GROW(m->ty, m->nty, m->capty, struct wty); m->ty[m->nty++] = t; }
}
static int tw(const struct wg_mod* m, int t) { return m->ty[t].size >> 2; }

/* ───────── Parser: Grundlagen ───────── */
struct P { struct wg_mod* m; int pos; int fi; struct var* sc; int nsc, capsc; int depth; int loopd; int swd; int ret; int top; int fr; int nogt; struct ex* breakif; int stage; };

enum { B_NONE, B_ABS, B_ACOS, B_ACOSH, B_ALL, B_ANY, B_ARRAYLENGTH, B_ASIN, B_ASINH, B_ATAN, B_ATAN2, B_ATANH,
       B_ATOMICLOAD, B_ATOMICSTORE, B_ATOMICADD, B_ATOMICSUB, B_ATOMICMAX, B_ATOMICMIN, B_ATOMICAND, B_ATOMICOR, B_ATOMICXOR, B_ATOMICXCHG, B_ATOMICCMPXCHG,
       B_BITCAST, B_CEIL, B_CLAMP, B_COS, B_COSH, B_CLZ, B_COUNTONE, B_CTZ, B_CROSS, B_DEGREES, B_DETERMINANT, B_DISTANCE, B_DOT, B_EXP, B_EXP2,
       B_EXTRACTBITS, B_FACEFORWARD, B_FIRSTLEAD, B_FIRSTTRAIL, B_FLOOR, B_FMA, B_FRACT, B_INSERTBITS, B_INVSQRT, B_LENGTH, B_LOG, B_LOG2,
       B_MAX, B_MIN, B_MIX, B_NORMALIZE, B_POW, B_RADIANS, B_REFLECT, B_REFRACT, B_REVERSEBITS, B_ROUND, B_SATURATE, B_SELECT, B_SIGN, B_SIN, B_SINH,
       B_SMOOTHSTEP, B_SQRT, B_STEP, B_TAN, B_TANH, B_TRANSPOSE, B_TRUNC, B_BARRIER, B_PACK4X8S, B_PACK4X8U, B_PACK2X16S, B_PACK2X16U, B_PACK2X16F,
       B_UNPACK4X8S, B_UNPACK4X8U, B_UNPACK2X16S, B_UNPACK2X16U, B_UNPACK2X16F, B_WGLOAD, B_LDEXP, B_MODF, B_FREXP, B_DOT4U, B_DOT4I,
       B_TEXDIM, B_TEXLAYERS, B_TEXLEVELS, B_TEXSAMPLES, B_TEXLOAD, B_TEXSTORE, B_TEXSAMPLE, B_TEXSAMPLEBIAS, B_TEXSAMPLELEVEL, B_TEXSAMPLEGRAD, B_TEXSAMPLECMP, B_TEXSAMPLECMPLEVEL,
       B_TEXSAMPLECLAMP, B_TEXGATHER, B_TEXGATHERCMP, B_DPDX, B_DPDXC, B_DPDXF, B_DPDY, B_DPDYC, B_DPDYF, B_FWIDTH, B_FWIDTHC, B_FWIDTHF };
static const struct { const char* n; int id; int amin, amax; } BITAB[] = {
    { "abs", B_ABS, 1, 1 }, { "acos", B_ACOS, 1, 1 }, { "acosh", B_ACOSH, 1, 1 }, { "all", B_ALL, 1, 1 }, { "any", B_ANY, 1, 1 }, { "arrayLength", B_ARRAYLENGTH, 1, 1 },
    { "asin", B_ASIN, 1, 1 }, { "asinh", B_ASINH, 1, 1 }, { "atan", B_ATAN, 1, 1 }, { "atan2", B_ATAN2, 2, 2 }, { "atanh", B_ATANH, 1, 1 },
    { "atomicLoad", B_ATOMICLOAD, 1, 1 }, { "atomicStore", B_ATOMICSTORE, 2, 2 }, { "atomicAdd", B_ATOMICADD, 2, 2 }, { "atomicSub", B_ATOMICSUB, 2, 2 },
    { "atomicMax", B_ATOMICMAX, 2, 2 }, { "atomicMin", B_ATOMICMIN, 2, 2 }, { "atomicAnd", B_ATOMICAND, 2, 2 }, { "atomicOr", B_ATOMICOR, 2, 2 },
    { "atomicXor", B_ATOMICXOR, 2, 2 }, { "atomicExchange", B_ATOMICXCHG, 2, 2 }, { "atomicCompareExchangeWeak", B_ATOMICCMPXCHG, 3, 3 },
    { "ceil", B_CEIL, 1, 1 }, { "clamp", B_CLAMP, 3, 3 }, { "cos", B_COS, 1, 1 }, { "cosh", B_COSH, 1, 1 }, { "countLeadingZeros", B_CLZ, 1, 1 },
    { "countOneBits", B_COUNTONE, 1, 1 }, { "countTrailingZeros", B_CTZ, 1, 1 }, { "cross", B_CROSS, 2, 2 }, { "degrees", B_DEGREES, 1, 1 },
    { "determinant", B_DETERMINANT, 1, 1 }, { "distance", B_DISTANCE, 2, 2 }, { "dot", B_DOT, 2, 2 }, { "exp", B_EXP, 1, 1 }, { "exp2", B_EXP2, 1, 1 },
    { "extractBits", B_EXTRACTBITS, 3, 3 }, { "faceForward", B_FACEFORWARD, 3, 3 }, { "firstLeadingBit", B_FIRSTLEAD, 1, 1 }, { "firstTrailingBit", B_FIRSTTRAIL, 1, 1 },
    { "floor", B_FLOOR, 1, 1 }, { "fma", B_FMA, 3, 3 }, { "fract", B_FRACT, 1, 1 }, { "insertBits", B_INSERTBITS, 4, 4 }, { "inverseSqrt", B_INVSQRT, 1, 1 },
    { "length", B_LENGTH, 1, 1 }, { "log", B_LOG, 1, 1 }, { "log2", B_LOG2, 1, 1 }, { "max", B_MAX, 2, 2 }, { "min", B_MIN, 2, 2 }, { "mix", B_MIX, 3, 3 },
    { "normalize", B_NORMALIZE, 1, 1 }, { "pow", B_POW, 2, 2 }, { "radians", B_RADIANS, 1, 1 }, { "reflect", B_REFLECT, 2, 2 }, { "refract", B_REFRACT, 3, 3 },
    { "reverseBits", B_REVERSEBITS, 1, 1 }, { "round", B_ROUND, 1, 1 }, { "saturate", B_SATURATE, 1, 1 }, { "select", B_SELECT, 3, 3 }, { "sign", B_SIGN, 1, 1 },
    { "sin", B_SIN, 1, 1 }, { "sinh", B_SINH, 1, 1 }, { "smoothstep", B_SMOOTHSTEP, 3, 3 }, { "sqrt", B_SQRT, 1, 1 }, { "step", B_STEP, 2, 2 }, { "tan", B_TAN, 1, 1 },
    { "tanh", B_TANH, 1, 1 }, { "transpose", B_TRANSPOSE, 1, 1 }, { "trunc", B_TRUNC, 1, 1 }, { "workgroupBarrier", B_BARRIER, 0, 0 }, { "storageBarrier", B_BARRIER, 0, 0 },
    { "textureBarrier", B_BARRIER, 0, 0 }, { "pack4x8snorm", B_PACK4X8S, 1, 1 }, { "pack4x8unorm", B_PACK4X8U, 1, 1 }, { "pack2x16snorm", B_PACK2X16S, 1, 1 },
    { "pack2x16unorm", B_PACK2X16U, 1, 1 }, { "pack2x16float", B_PACK2X16F, 1, 1 }, { "unpack4x8snorm", B_UNPACK4X8S, 1, 1 }, { "unpack4x8unorm", B_UNPACK4X8U, 1, 1 },
    { "unpack2x16snorm", B_UNPACK2X16S, 1, 1 }, { "unpack2x16unorm", B_UNPACK2X16U, 1, 1 }, { "unpack2x16float", B_UNPACK2X16F, 1, 1 },
    { "workgroupUniformLoad", B_WGLOAD, 1, 1 }, { "ldexp", B_LDEXP, 2, 2 }, { "modf", B_MODF, 1, 1 }, { "frexp", B_FREXP, 1, 1 }, { "dot4U8Packed", B_DOT4U, 2, 2 }, { "dot4I8Packed", B_DOT4I, 2, 2 },
    { "textureDimensions", B_TEXDIM, 1, 2 }, { "textureNumLayers", B_TEXLAYERS, 1, 1 }, { "textureNumLevels", B_TEXLEVELS, 1, 1 }, { "textureNumSamples", B_TEXSAMPLES, 1, 1 },
    { "textureLoad", B_TEXLOAD, 2, 4 }, { "textureStore", B_TEXSTORE, 3, 4 }, { "textureSample", B_TEXSAMPLE, 3, 5 }, { "textureSampleBias", B_TEXSAMPLEBIAS, 4, 6 },
    { "textureSampleLevel", B_TEXSAMPLELEVEL, 4, 6 }, { "textureSampleGrad", B_TEXSAMPLEGRAD, 5, 7 }, { "textureSampleCompare", B_TEXSAMPLECMP, 4, 6 },
    { "textureSampleCompareLevel", B_TEXSAMPLECMPLEVEL, 4, 6 }, { "textureSampleBaseClampToEdge", B_TEXSAMPLECLAMP, 3, 3 }, { "textureGather", B_TEXGATHER, 3, 6 }, { "textureGatherCompare", B_TEXGATHERCMP, 4, 6 },
    { "dpdx", B_DPDX, 1, 1 }, { "dpdxCoarse", B_DPDXC, 1, 1 }, { "dpdxFine", B_DPDXF, 1, 1 }, { "dpdy", B_DPDY, 1, 1 }, { "dpdyCoarse", B_DPDYC, 1, 1 }, { "dpdyFine", B_DPDYF, 1, 1 },
    { "fwidth", B_FWIDTH, 1, 1 }, { "fwidthCoarse", B_FWIDTHC, 1, 1 }, { "fwidthFine", B_FWIDTHF, 1, 1 }, { 0, 0, 0, 0 } };

static struct tok* cur(struct P* p) { return &p->m->tk[p->pos]; }
static struct tok* peek(struct P* p, int k) { int i = p->pos + k; if (i >= p->m->ntk) i = p->m->ntk - 1; return &p->m->tk[i]; }
static int tok_is(const struct tok* t, const char* s) { size_t n = strlen(s); return t->t == TK_ID && (size_t)t->len == n && !memcmp(t->s, s, n); }
static int is_p(struct P* p, int c) { return cur(p)->t == TK_P && cur(p)->p == c; }
static int is_kw(struct P* p, const char* s) { return tok_is(cur(p), s); }
static void perr(struct P* p, const char* msg) {
    char buf[32]; struct tok* t = cur(p); int n = t->len < 24 ? t->len : 24; if (t->t == TK_EOF) { buf[0] = 0; } else { memcpy(buf, t->s, (size_t)n); buf[n] = 0; }
    m_fail(p->m, t->line, t->col, msg, t->t == TK_EOF ? 0 : buf);
}
static void perr_at(struct P* p, int line, int col, const char* msg, const char* z) { m_fail(p->m, line, col, msg, z); }
static int accept_p(struct P* p, int c) { if (is_p(p, c)) { p->pos++; return 1; } return 0; }
static int accept_kw(struct P* p, const char* s) { if (is_kw(p, s)) { p->pos++; return 1; } return 0; }
static void expect_p(struct P* p, int c, const char* msg) { if (!accept_p(p, c)) perr(p, msg); }
static void name_of(const struct tok* t, char* out) { int n = t->len < NAMELEN - 1 ? t->len : NAMELEN - 1; memcpy(out, t->s, (size_t)n); out[n] = 0; }
static void expect_name(struct P* p, char* out, const char* what) { if (cur(p)->t != TK_ID) perr(p, what); name_of(cur(p), out); p->pos++; }

static int gfind(struct wg_mod* m, const char* name) {
    for (int i = 0; i < m->ngd; i++) if (!strcmp(m->gd[i].name, name)) return i;
    return -1;
}
static void gresolve(struct wg_mod* m, int gi);

static struct ex* mk(struct P* p, int op, int ty) {
    struct ex* e = (struct ex*)ar_alloc(p->m, sizeof *e); memset(e, 0, sizeof *e);
    e->op = (uint8_t)op; e->ty = ty; struct tok* t = cur(p); e->line = t->line; e->col = t->col; return e;
}
static struct ex* mk_lit(struct P* p, int ty, uint32_t w) { struct ex* e = mk(p, E_LIT, ty); e->k[0] = w; e->cnst = 1; return e; }
static uint32_t f2w(float f) { uint32_t w; memcpy(&w, &f, 4); return w; }
static float w2f(uint32_t w) { float f; memcpy(&f, &w, 4); return f; }
static struct ex* mk_abs_int(struct P* p, int64_t v) { struct ex* e = mk(p, E_LIT, T_AINT); e->iv = v; e->cnst = 1; return e; }
static struct ex* mk_abs_flt(struct P* p, double v) { struct ex* e = mk(p, E_LIT, T_AFLT); e->dv = v; e->cnst = 1; return e; }

static void perr_ex(struct P* p, const struct ex* e, const char* msg) { m_fail(p->m, e ? e->line : cur(p)->line, e ? e->col : cur(p)->col, msg, 0); }

/* abstraktes Literal -> konkreter Skalar */
static struct ex* coerce_s(struct P* p, struct ex* e, int target) {
    if (e->ty == target) return e;
    if (!is_abs(e->ty) || e->op != E_LIT) return e;
    if (e->ty == T_AINT) {
        if (target == T_AFLT) { struct ex* r = mk_abs_flt(p, (double)e->iv); r->line = e->line; r->col = e->col; return r; }
        if (target == T_I32) { if (e->iv < -2147483648LL || e->iv > 2147483647LL) perr_ex(p, e, "value out of range for i32"); return mk_lit(p, T_I32, (uint32_t)(int32_t)e->iv); }
        if (target == T_U32) { if (e->iv < 0 || e->iv > 4294967295LL) perr_ex(p, e, "value out of range for u32"); return mk_lit(p, T_U32, (uint32_t)e->iv); }
        if (target == T_F32) return mk_lit(p, T_F32, f2w((float)e->iv));
    } else {
        if (target == T_F32) { float f = (float)e->dv; if (f != f || f > 3.4028235e38f || f < -3.4028235e38f) perr_ex(p, e, "value out of range for f32"); return mk_lit(p, T_F32, f2w(f)); }
    }
    return e;
}
static int def_conc(int t) { return t == T_AINT ? T_I32 : t == T_AFLT ? T_F32 : t; }
static struct ex* to_conc(struct P* p, struct ex* e) { return is_abs(e->ty) ? coerce_s(p, e, def_conc(e->ty)) : e; }
static const char* tyname(struct wg_mod* m, int t);

static struct ex* coerce(struct P* p, struct ex* e, int target) {
    if (e->ty == target) return e;
    if (is_abs(e->ty) && is_scalar(target)) {
        if (e->ty == T_AFLT && is_int_k(target)) perr_ex(p, e, "cannot convert floating-point literal to integer type");
        if (target == T_BOOL) perr_ex(p, e, "type mismatch");
        return coerce_s(p, e, target);
    }
    perr_ex(p, e, "type mismatch");
    return e;
}

/* ───────── Typen parsen ───────── */
static int const_u32(struct P* p, struct ex* e, const char* what);
static struct ex* parse_expr(struct P* p, int expect);
static int parse_type(struct P* p, int* infer);
static int ty_opaque(struct wg_mod* m, int tk, int el, int fmt, int acc) {
    struct wty t; memset(&t, 0, sizeof t); t.kind = K_OPAQUE; t.n = tk; t.el = el; t.m = fmt; t.access = (uint8_t)acc; t.size = 4; t.align = 4; t.sidx = -1; return ty_new(m, &t);
}
static int parse_opaque(struct P* p, const char* n, int line, int col);

static int tyname_known(const char* n, int* kind, int* a, int* b, int* el) {
    /* kind: 1 = scalar, 2 = vec, 3 = mat; a,b = Groesse; el = Skalartyp */
    if (!strcmp(n, "bool")) { *kind = 1; *el = T_BOOL; return 1; }
    if (!strcmp(n, "i32")) { *kind = 1; *el = T_I32; return 1; }
    if (!strcmp(n, "u32")) { *kind = 1; *el = T_U32; return 1; }
    if (!strcmp(n, "f32")) { *kind = 1; *el = T_F32; return 1; }
    if (!wg_strncmp(n, "vec", 3) && n[3] >= '2' && n[3] <= '4') {
        *kind = 2; *a = n[3] - '0'; *el = -1;
        if (!n[4]) return 1;
        if (!n[5]) { *el = n[4] == 'f' ? T_F32 : n[4] == 'i' ? T_I32 : n[4] == 'u' ? T_U32 : n[4] == 'h' ? -2 : -3; return *el != -3; }
        return 0;
    }
    if (!wg_strncmp(n, "mat", 3) && n[3] >= '2' && n[3] <= '4' && n[4] == 'x' && n[5] >= '2' && n[5] <= '4') {
        *kind = 3; *a = n[3] - '0'; *b = n[5] - '0'; *el = -1;
        if (!n[6]) return 1;
        if (!n[7]) { *el = n[6] == 'f' ? T_F32 : n[6] == 'h' ? -2 : -3; return *el != -3; }
        return 0;
    }
    return 0;
}
static int is_template_name(const struct tok* t) {
    char n[NAMELEN]; name_of(t, n); int k, a = 0, b = 0, el;
    if (tyname_known(n, &k, &a, &b, &el)) return (k == 2 || k == 3) && el == -1;
    return !strcmp(n, "array") || !strcmp(n, "atomic") || !strcmp(n, "ptr") || !wg_strncmp(n, "texture_", 8) || !strcmp(n, "bitcast");
}
static int is_type_name(struct P* p, const struct tok* t) {
    char n[NAMELEN]; name_of(t, n); int k, a = 0, b = 0, el;
    if (tyname_known(n, &k, &a, &b, &el)) return 1;
    if (!strcmp(n, "array") || !strcmp(n, "atomic") || !strcmp(n, "ptr") || !strcmp(n, "sampler") || !strcmp(n, "sampler_comparison") || !wg_strncmp(n, "texture_", 8)) return 1;
    int gi = gfind(p->m, n); if (gi >= 0) { gresolve(p->m, gi); return p->m->gd[gi].kind == GD_STRUCT || p->m->gd[gi].kind == GD_ALIAS; }
    return 0;
}
/* Teil-Typen ohne Template (nur fuer Konstruktoren): -(10+n) = vecN, -(20+c*4+r) = matCxR, -50 = array */
static int parse_type(struct P* p, int* infer) {
    struct wg_mod* m = p->m; struct tok* t = cur(p);
    if (t->t != TK_ID) perr(p, "type expected");
    char n[NAMELEN]; name_of(t, n); int k, a = 0, b = 0, el;
    if (tyname_known(n, &k, &a, &b, &el)) {
        p->pos++;
        if (el == -2) perr_at(p, t->line, t->col, "f16 is not supported", 0);
        if (k == 1) return el;
        if (el == -1) {
            if (!is_p(p, '<')) { if (infer) { *infer = 1; return k == 2 ? -(10 + a) : -(20 + a * 4 + b); } perr(p, "template argument expected"); }
            p->pos++; int ety = parse_type(p, 0); accept_p(p, ',');
            if (!is_p(p, '>')) perr(p, "'>' expected"); p->pos++;
            if (ety < T_BOOL || ety > T_F32 || (k == 3 && ety != T_F32)) perr_at(p, t->line, t->col, "invalid component type", 0);
            el = ety;
        }
        return k == 2 ? ty_vec(m, a, el) : ty_mat(m, a, b, el);
    }
    if (!strcmp(n, "array")) {
        p->pos++;
        if (!is_p(p, '<')) { if (infer) { *infer = 1; return -50; } perr(p, "template argument expected"); }
        p->pos++; int ety = parse_type(p, 0); int cnt = 0;
        if (accept_p(p, ',')) { p->nogt++; struct ex* ce = parse_expr(p, T_U32); p->nogt--; cnt = const_u32(p, ce, "array size"); if (cnt <= 0) perr_at(p, t->line, t->col, "array size must be positive", 0); accept_p(p, ','); }
        if (!is_p(p, '>')) perr(p, "'>' expected"); p->pos++;
        if (m->ty[ety].kind == K_ARR && m->ty[ety].n == 0) perr_at(p, t->line, t->col, "runtime-sized array cannot be an element", 0);
        return ty_arr(m, ety, cnt);
    }
    if (!strcmp(n, "atomic")) {
        p->pos++; expect_p(p, '<', "'<' expected"); int ety = parse_type(p, 0); if (!is_p(p, '>')) perr(p, "'>' expected"); p->pos++;
        if (ety != T_I32 && ety != T_U32) perr_at(p, t->line, t->col, "atomic type must be i32 or u32", 0);
        return ty_atomic(m, ety);
    }
    if (!strcmp(n, "ptr")) {
        p->pos++; expect_p(p, '<', "'<' expected");
        char sp[NAMELEN]; expect_name(p, sp, "address space expected");
        int space = !strcmp(sp, "function") ? SP_FUNC : !strcmp(sp, "private") ? SP_PRIV : !strcmp(sp, "workgroup") ? SP_WG : !strcmp(sp, "storage") ? SP_STOR : !strcmp(sp, "uniform") ? SP_UNI : -1;
        if (space < 0) perr_at(p, t->line, t->col, "invalid address space", sp);
        expect_p(p, ',', "',' expected"); int ety = parse_type(p, 0); int acc = space == SP_STOR ? 0 : space == SP_UNI ? 0 : 1;
        if (accept_p(p, ',')) { char ac[NAMELEN]; expect_name(p, ac, "access mode expected"); acc = !strcmp(ac, "read_write") ? 1 : !strcmp(ac, "read") ? 0 : 1; }
        if (!is_p(p, '>')) perr(p, "'>' expected"); p->pos++;
        return ty_ptr(m, ety, space, acc);
    }
    if (!strcmp(n, "sampler") || !strcmp(n, "sampler_comparison") || !wg_strncmp(n, "texture_", 8)) return parse_opaque(p, n, t->line, t->col);
    int gi = gfind(m, n);
    if (gi < 0) perr(p, "unknown type");
    gresolve(m, gi);
    p->pos++;
    if (m->gd[gi].kind == GD_STRUCT || m->gd[gi].kind == GD_ALIAS) return m->gd[gi].idx;
    perr_at(p, t->line, t->col, "not a type", n);
    return 0;
}
static int parse_opaque(struct P* p, const char* n, int line, int col) {
    struct wg_mod* m = p->m; p->pos++;
    if (!strcmp(n, "sampler")) return ty_opaque(m, TK_SAMP, 0, 0, 0);
    if (!strcmp(n, "sampler_comparison")) return ty_opaque(m, TK_SAMPC, 0, 0, 0);
    static const struct { const char* nm; int tk, tmpl; } TT[] = {
        { "texture_1d", TK_1D, 1 }, { "texture_2d", TK_2D, 1 }, { "texture_2d_array", TK_2DA, 1 }, { "texture_3d", TK_3D, 1 }, { "texture_cube", TK_CUBE, 1 }, { "texture_cube_array", TK_CUBEA, 1 },
        { "texture_multisampled_2d", TK_MS2D, 1 }, { "texture_depth_2d", TK_D2D, 0 }, { "texture_depth_2d_array", TK_D2DA, 0 }, { "texture_depth_cube", TK_DCUBE, 0 }, { "texture_depth_cube_array", TK_DCUBEA, 0 },
        { "texture_depth_multisampled_2d", TK_DMS2D, 0 }, { "texture_storage_1d", TK_S1D, 2 }, { "texture_storage_2d", TK_S2D, 2 }, { "texture_storage_2d_array", TK_S2DA, 2 }, { "texture_storage_3d", TK_S3D, 2 }, { 0, 0, 0 } };
    for (int i = 0; TT[i].nm; i++) if (!strcmp(TT[i].nm, n)) {
        if (TT[i].tmpl == 0) return ty_opaque(m, TT[i].tk, T_F32, 0, 0);
        expect_p(p, '<', "'<' expected");
        if (TT[i].tmpl == 1) {
            int et = parse_type(p, 0); if (et != T_F32 && et != T_I32 && et != T_U32) perr_at(p, line, col, "sampled texture type must be f32, i32 or u32", n);
            if (!is_p(p, '>')) perr(p, "'>' expected"); p->pos++; return ty_opaque(m, TT[i].tk, et, 0, 0);
        }
        char fname[NAMELEN], ac[NAMELEN]; expect_name(p, fname, "texel format expected"); expect_p(p, ',', "',' expected"); expect_name(p, ac, "access mode expected");
        if (!is_p(p, '>')) perr(p, "'>' expected"); p->pos++;
        int fid = wp_fmt_find(fname); const struct wp_fmt* f = wp_fmt(fid);
        if (!f || !(f->flags & (WPF_STORAGE | WPF_FEAT_BGRA_STOR))) perr_at(p, line, col, "invalid storage texel format", fname);
        int acm = !strcmp(ac, "read") ? 0 : !strcmp(ac, "write") ? 1 : !strcmp(ac, "read_write") ? 2 : -1; if (acm < 0) perr_at(p, line, col, "invalid access mode", ac);
        return ty_opaque(m, TT[i].tk, f->cls == 0 ? T_F32 : f->cls == 1 ? T_I32 : T_U32, fid, acm);
    }
    perr_at(p, line, col, "unknown texture type", n); return 0;
}
static const char* tyname(struct wg_mod* m, int t) {
    static char buf[48]; const struct wty* x = &m->ty[t]; const char* sn[] = { "void", "bool", "i32", "u32", "f32", "abstract-int", "abstract-float" };
    switch (x->kind) {
    case K_VEC: { const char* e = sn[x->el]; buf[0] = 'v'; buf[1] = 'e'; buf[2] = 'c'; buf[3] = (char)('0' + x->n); buf[4] = '<'; int i = 5; while (*e) buf[i++] = *e++; buf[i++] = '>'; buf[i] = 0; return buf; }
    case K_MAT: return "matrix";
    case K_ARR: return "array";
    case K_STRUCT: return m->st[x->sidx].name;
    case K_ATOMIC: return "atomic";
    case K_PTR: return "pointer";
    default: return sn[t < 7 ? t : 0];
    }
}

/* ───────── Parser: Ausdruecke ───────── */
static void const_eval(struct wg_mod* m, const struct ex* e, uint32_t* out);
static int sh_n(const struct wg_mod* m, int t) { return m->ty[t].kind == K_VEC ? m->ty[t].n : 1; }

static int const_u32(struct P* p, struct ex* e, const char* what) {
    struct wg_mod* m = p->m;
    if (!e->cnst) perr_ex(p, e, "constant expression required");
    if (e->ty == T_AINT) e = coerce_s(p, e, T_I32);
    if (e->ty != T_I32 && e->ty != T_U32) perr_ex(p, e, "integer constant expected");
    uint32_t w[4]; const_eval(m, e, w);
    if (e->ty == T_I32 && (int32_t)w[0] < 0) perr_ex(p, e, "value must not be negative");
    (void)what; return (int)w[0];
}

static void fold_abs(struct P* p, int op, struct ex* a, struct ex* b, struct ex** out) {
    int fl = a->ty == T_AFLT || b->ty == T_AFLT; double x = a->ty == T_AFLT ? a->dv : (double)a->iv, y = b->ty == T_AFLT ? b->dv : (double)b->iv;
    int64_t i = a->iv, j = b->iv; int cmp = 0, r = 0;
    switch (op) { case P_EQ: case P_NE: case '<': case '>': case P_LE: case P_GE: cmp = 1; }
    if (cmp) {
        switch (op) {
        case P_EQ: r = fl ? x == y : i == j; break; case P_NE: r = fl ? x != y : i != j; break;
        case '<': r = fl ? x < y : i < j; break; case '>': r = fl ? x > y : i > j; break;
        case P_LE: r = fl ? x <= y : i <= j; break; default: r = fl ? x >= y : i >= j;
        }
        *out = mk_lit(p, T_BOOL, (uint32_t)r); return;
    }
    if (fl) {
        double v;
        switch (op) {
        case '+': v = x + y; break; case '-': v = x - y; break; case '*': v = x * y; break;
        case '/': if (y == 0) perr_ex(p, b, "division by zero in constant expression"); v = x / y; break;
        case '%': { if (y == 0) perr_ex(p, b, "division by zero in constant expression"); double q = x / y; double tq = (double)(int64_t)q; v = x - y * tq; break; }
        default: perr_ex(p, a, "invalid operands for floating-point operator"); v = 0;
        }
        *out = mk_abs_flt(p, v); return;
    }
    int64_t v;
    switch (op) {
    case '+': v = (int64_t)((uint64_t)i + (uint64_t)j); break; case '-': v = (int64_t)((uint64_t)i - (uint64_t)j); break; case '*': v = (int64_t)((uint64_t)i * (uint64_t)j); break;
    case '/': if (!j) perr_ex(p, b, "division by zero in constant expression"); v = i / j; break;
    case '%': if (!j) perr_ex(p, b, "division by zero in constant expression"); v = i % j; break;
    case '&': v = i & j; break; case '|': v = i | j; break; case '^': v = i ^ j; break;
    case P_SHL: v = j >= 63 ? 0 : (int64_t)((uint64_t)i << j); break; case P_SHR: v = j >= 63 ? (i < 0 ? -1 : 0) : (i >> j); break;
    default: perr_ex(p, a, "invalid operator"); v = 0;
    }
    *out = mk_abs_int(p, v);
}

static struct ex* mk_bin0(struct P* p, int op, struct ex* a, struct ex* b) {
    struct wg_mod* m = p->m;
    if (op == P_LAND || op == P_LOR) {
        if (a->ty != T_BOOL || b->ty != T_BOOL) perr_ex(p, a, "operands of && and || must be bool");
        struct ex* e = mk(p, op == P_LAND ? E_LAND : E_LOR, T_BOOL); e->line = a->line; e->col = a->col; e->a = a; e->b = b; e->cnst = a->cnst && b->cnst; return e;
    }
    if (is_abs(a->ty) && is_abs(b->ty) && a->op == E_LIT && b->op == E_LIT) { struct ex* r; fold_abs(p, op, a, b, &r); r->line = a->line; r->col = a->col; return r; }
    int shift = op == P_SHL || op == P_SHR;
    if (shift) {
        if (is_abs(b->ty)) { if (b->ty == T_AFLT) perr_ex(p, b, "shift count must be integer"); b = coerce_s(p, b, T_U32); }
        if (is_abs(a->ty)) a = to_conc(p, a);
    } else {
        int sa = ty_scalar_of(m, a->ty), sb = ty_scalar_of(m, b->ty);
        if (is_abs(a->ty)) a = coerce_s(p, a, is_abs(sb) ? sb : sb);
        else if (is_abs(b->ty)) b = coerce_s(p, b, sa);
    }
    if (is_abs(a->ty) || is_abs(b->ty)) perr_ex(p, a, "type mismatch in operands");
    struct ex* e = mk(p, E_BIN, 0); e->line = a->line; e->col = a->col; e->i0 = op; e->a = a; e->b = b; e->cnst = a->cnst && b->cnst;
    const struct wty* ta = &m->ty[a->ty]; const struct wty* tb = &m->ty[b->ty];
    int sa = ty_scalar_of(m, a->ty), sb = ty_scalar_of(m, b->ty);
    int ra = ta->kind == K_VEC || ta->kind == K_MAT || (a->ty >= T_BOOL && a->ty <= T_F32), rb = tb->kind == K_VEC || tb->kind == K_MAT || (b->ty >= T_BOOL && b->ty <= T_F32);
    if (!ra || !rb) perr_ex(p, a, "invalid operand types for operator");
    switch (op) {
    case P_EQ: case P_NE: case '<': case '>': case P_LE: case P_GE:
        if (a->ty != b->ty || ta->kind == K_MAT) perr_ex(p, a, "operands of comparison must have the same type");
        if (op != P_EQ && op != P_NE && sa == T_BOOL) perr_ex(p, a, "ordering comparison of bool");
        e->ty = ta->kind == K_VEC ? ty_vec(m, ta->n, T_BOOL) : T_BOOL; return e;
    case '&': case '|': case '^':
        if (a->ty != b->ty || !(is_int_k(sa) || sa == T_BOOL) || ta->kind == K_MAT) perr_ex(p, a, "invalid operands for bitwise operator");
        e->ty = a->ty; return e;
    case P_SHL: case P_SHR:
        if (!is_int_k(sa) || sb != T_U32 || ta->kind == K_MAT || sh_n(m, a->ty) != sh_n(m, b->ty)) perr_ex(p, a, "invalid operands for shift");
        e->ty = a->ty; return e;
    }
    if (sa == T_BOOL || sb == T_BOOL) perr_ex(p, a, "arithmetic on bool");
    if (sa != sb) perr_ex(p, a, "operand types do not match");
    if (op == '*') {
        if (ta->kind == K_MAT && tb->kind == K_MAT) { if (ta->n != tb->m) perr_ex(p, a, "matrix dimensions do not match"); e->ty = ty_mat(m, tb->n, ta->m, sa); return e; }
        if (ta->kind == K_MAT && tb->kind == K_VEC) { if (ta->n != tb->n) perr_ex(p, a, "matrix and vector dimensions do not match"); e->ty = ty_vec(m, ta->m, sa); return e; }
        if (ta->kind == K_VEC && tb->kind == K_MAT) { if (ta->n != tb->m) perr_ex(p, a, "vector and matrix dimensions do not match"); e->ty = ty_vec(m, tb->n, sa); return e; }
        if (ta->kind == K_MAT) { if (tb->kind != K_VOID && b->ty != sb) perr_ex(p, a, "invalid operands"); e->ty = a->ty; return e; }
        if (tb->kind == K_MAT) { if (a->ty != sa) perr_ex(p, a, "invalid operands"); e->ty = b->ty; return e; }
    } else if (ta->kind == K_MAT || tb->kind == K_MAT) {
        if (!(op == '+' || op == '-') || a->ty != b->ty) perr_ex(p, a, "invalid matrix operands");
        e->ty = a->ty; return e;
    }
    if (ta->kind == K_VEC && tb->kind == K_VEC) { if (ta->n != tb->n) perr_ex(p, a, "vector sizes do not match"); e->ty = a->ty; return e; }
    if (ta->kind == K_VEC) { if (b->ty != sb) perr_ex(p, a, "invalid operands"); e->ty = a->ty; return e; }
    if (tb->kind == K_VEC) { if (a->ty != sa) perr_ex(p, a, "invalid operands"); e->ty = b->ty; return e; }
    e->ty = a->ty; return e;
}

static struct ex* mk_bin(struct P* p, int op, struct ex* a, struct ex* b) {
    struct ex* e = mk_bin0(p, op, a, b);
    if (e->op == E_BIN && e->a->ty >= T_BOOL && e->a->ty <= T_F32 && e->b->ty >= T_BOOL && e->b->ty <= T_F32) { e->nsw = 1; e->sw[0] = (uint8_t)e->a->ty; }
    return e;
}
static struct ex* deref_if_ptr(struct P* p, struct ex* e) {
    struct wg_mod* m = p->m;
    if (m->ty[e->ty].kind != K_PTR) return e;
    struct ex* d = mk(p, E_DEREF, m->ty[e->ty].el); d->line = e->line; d->col = e->col; d->a = e; d->isref = 1; d->sp = m->ty[e->ty].space; d->ro = m->ty[e->ty].access == 0 && (m->ty[e->ty].space == SP_STOR || m->ty[e->ty].space == SP_UNI);
    return d;
}

static struct ex* var_ref(struct P* p, const struct var* v) {
    struct ex* e = mk(p, E_VAR, v->ty); e->isref = 1; e->i0 = v->space; e->i1 = v->off; e->k[0] = (uint32_t)v->bind; e->sp = v->space;
    e->ro = v->imm || v->space == SP_UNI || v->space == SP_HANDLE || (v->space == SP_STOR && v->access == 0);
    if (p->fi >= 0 && (v->space == SP_STOR || v->space == SP_UNI || v->space == SP_HANDLE)) p->m->fn[p->fi].used |= 1ull << v->bind;
    return e;
}

static struct ex* parse_unary(struct P* p, int expect);
static struct ex* parse_bin(struct P* p, int minprec, int expect);

static struct ex* swz_node(struct P* p, struct ex* b, const char* nm, int line, int col) {
    struct wg_mod* m = p->m; const struct wty* t = &m->ty[b->ty]; int n = (int)strlen(nm);
    if (n < 1 || n > 4) m_fail(m, line, col, "invalid swizzle", nm);
    uint8_t idx[4]; int set = 0;
    for (int i = 0; i < n; i++) {
        char c = nm[i]; int k, s;
        if (c == 'x' || c == 'y' || c == 'z' || c == 'w') { k = c == 'x' ? 0 : c == 'y' ? 1 : c == 'z' ? 2 : 3; s = 1; }
        else if (c == 'r' || c == 'g' || c == 'b' || c == 'a') { k = c == 'r' ? 0 : c == 'g' ? 1 : c == 'b' ? 2 : 3; s = 2; }
        else m_fail(m, line, col, "invalid swizzle", nm);
        if (set && set != s) m_fail(m, line, col, "cannot mix xyzw and rgba in a swizzle", nm);
        set = s; if (k >= t->n) m_fail(m, line, col, "swizzle component out of range", nm); idx[i] = (uint8_t)k;
    }
    struct ex* e = mk(p, E_SWZ, n == 1 ? t->el : ty_vec(m, n, t->el)); e->line = line; e->col = col; e->a = b; e->nsw = (uint8_t)n; memcpy(e->sw, idx, 4);
    e->cnst = b->cnst; e->isref = (uint8_t)(n == 1 && b->isref); e->ro = b->ro; e->sp = b->sp;
    return e;
}

static struct ex* parse_postfix(struct P* p, struct ex* e) {
    struct wg_mod* m = p->m;
    for (;;) {
        if (is_p(p, '.')) {
            struct tok* t = peek(p, 1); if (t->t != TK_ID) perr(p, "member name expected");
            int line = t->line, col = t->col; char nm[NAMELEN]; name_of(t, nm); p->pos += 2;
            e = deref_if_ptr(p, e);
            const struct wty* ty = &m->ty[e->ty];
            if (ty->kind == K_STRUCT) {
                struct sdef* s = &m->st[ty->sidx]; int k = -1;
                for (int i = 0; i < s->nmem; i++) if (!strcmp(s->mem[i].name, nm)) k = i;
                if (k < 0) m_fail(m, line, col, "no such member", nm);
                struct ex* r = mk(p, E_MEMBER, s->mem[k].ty); r->line = line; r->col = col; r->a = e; r->i0 = s->mem[k].off >> 2; r->i1 = k;
                r->isref = e->isref; r->ro = e->ro; r->sp = e->sp; r->cnst = e->cnst; e = r;
            } else if (ty->kind == K_VEC) e = swz_node(p, e, nm, line, col);
            else m_fail(m, line, col, "member access on a non-composite value", nm);
        } else if (is_p(p, '[')) {
            int line = cur(p)->line, col = cur(p)->col; p->pos++;
            e = deref_if_ptr(p, e);
            struct ex* ix = parse_expr(p, 0); expect_p(p, ']', "']' expected");
            const struct wty* ty = &m->ty[e->ty];
            if (ty->kind != K_VEC && ty->kind != K_MAT && ty->kind != K_ARR) m_fail(m, line, col, "cannot index this type", 0);
            if (ix->ty == T_AINT) ix = coerce_s(p, ix, T_I32);
            if (ix->ty != T_I32 && ix->ty != T_U32) m_fail(m, line, col, "index must be an integer", 0);
            if (ix->cnst && ix->op == E_LIT && ty->n > 0) { int64_t v = ix->ty == T_I32 ? (int32_t)ix->k[0] : (int64_t)ix->k[0]; if (v < 0 || v >= ty->n) m_fail(m, line, col, "index out of bounds", 0); }
            int et = ty->kind == K_VEC ? ty->el : ty->kind == K_MAT ? ty_vec(m, ty->m, ty->el) : ty->el;
            struct ex* r = mk(p, E_IDX, et); r->line = line; r->col = col; r->a = e; r->b = ix; r->i0 = ty->kind == K_VEC ? 1 : (ty->stride >> 2); r->i1 = ty->n;
            if (ty->kind == K_ARR && ty->n == 0) {
                r->k[1] = 0xFFFFFFFFu;
                if (e->op == E_VAR && (e->i0 == SP_STOR || e->i0 == SP_UNI)) { r->k[0] = e->k[0]; r->k[1] = 0; }
                else if (e->op == E_MEMBER && e->a->op == E_VAR && (e->a->i0 == SP_STOR || e->a->i0 == SP_UNI)) { r->k[0] = e->a->k[0]; r->k[1] = (uint32_t)e->i0 * 4; }
            } r->isref = e->isref; r->ro = e->ro; r->sp = e->sp; r->cnst = e->cnst && ix->cnst; e = r;
        } else break;
    }
    return e;
}

static int parse_args(struct P* p, struct ex*** out, const int* exp, int nexp, int expdef) {
    struct ex* tmp[64]; int n = 0;
    expect_p(p, '(', "'(' expected");
    while (!is_p(p, ')')) {
        if (n >= 63) perr(p, "too many arguments");
        tmp[n] = parse_expr(p, n < nexp ? exp[n] : expdef); n++;
        if (!accept_p(p, ',')) break;
    }
    expect_p(p, ')', "')' expected");
    struct ex** a = (struct ex**)ar_alloc(p->m, (size_t)(n + 1) * sizeof(struct ex*)); memcpy(a, tmp, (size_t)n * sizeof(struct ex*)); *out = a; return n;
}

static int unify(struct P* p, struct ex** a, int n) {
    struct wg_mod* m = p->m; int T = 0;
    for (int i = 0; i < n; i++) if (!is_abs(a[i]->ty) && !T) T = a[i]->ty;
    if (!T) { int fl = 0; for (int i = 0; i < n; i++) if (a[i]->ty == T_AFLT) fl = 1; T = fl ? T_F32 : T_I32; }
    int sc = ty_scalar_of(m, T);
    for (int i = 0; i < n; i++) if (is_abs(a[i]->ty)) a[i] = coerce_s(p, a[i], sc);
    return T;
}
static void same_ty(struct P* p, struct ex** a, int n, int T) { for (int i = 0; i < n; i++) if (a[i]->ty != T) perr_ex(p, a[i], "argument types do not match"); }


/* ───────── Texturfunktionen (Typpruefung) ───────── */
static const struct wty* opq(struct wg_mod* m, const struct ex* a) { const struct wty* t = &m->ty[a->ty]; return t->kind == K_OPAQUE ? t : 0; }
static int tk_isdepth(int tk) { return tk >= TK_D2D && tk <= TK_DMS2D; }
static int tk_isstor(int tk) { return tk >= TK_S1D && tk <= TK_S3D; }
static int tk_isms(int tk) { return tk == TK_MS2D || tk == TK_DMS2D; }
static int tk_isarr(int tk) { return tk == TK_2DA || tk == TK_CUBEA || tk == TK_D2DA || tk == TK_DCUBEA || tk == TK_S2DA; }
static int tk_iscube(int tk) { return tk == TK_CUBE || tk == TK_CUBEA || tk == TK_DCUBE || tk == TK_DCUBEA; }
static int tk_nc(int tk) { switch (tk) { case TK_1D: case TK_S1D: return 1; case TK_3D: case TK_S3D: case TK_CUBE: case TK_CUBEA: case TK_DCUBE: case TK_DCUBEA: return 3; default: return 2; } }
static int tk_nd(int tk) { switch (tk) { case TK_1D: case TK_S1D: return 1; case TK_3D: case TK_S3D: return 3; default: return 2; } }
static struct ex* int_scalar(struct P* p, struct ex* a, const char* what) {
    if (is_abs(a->ty)) a = a->ty == T_AFLT ? (perr_ex(p, a, what), a) : coerce_s(p, a, T_I32);
    if (a->ty != T_I32 && a->ty != T_U32) perr_ex(p, a, what); return a;
}
static struct ex* int_coords(struct P* p, struct ex* a, int n, const char* what) {
    struct wg_mod* m = p->m; if (n == 1) return int_scalar(p, a, what);
    if (m->ty[a->ty].kind != K_VEC || m->ty[a->ty].n != n || (m->ty[a->ty].el != T_I32 && m->ty[a->ty].el != T_U32)) perr_ex(p, a, what); return a;
}
static struct ex* flt_coords(struct P* p, struct ex* a, int n, const char* what) {
    struct wg_mod* m = p->m; a = to_conc(p, a);
    if (n == 1) { if (a->ty != T_F32) perr_ex(p, a, what); return a; }
    if (m->ty[a->ty].kind != K_VEC || m->ty[a->ty].n != n || m->ty[a->ty].el != T_F32) perr_ex(p, a, what); return a;
}
static struct ex* flt_scalar(struct P* p, struct ex* a, const char* what) { a = to_conc(p, a); if (a->ty != T_F32) perr_ex(p, a, what); return a; }
static struct ex* tex_offset(struct P* p, struct ex* a, int nd) {
    struct wg_mod* m = p->m; if (!a->cnst) perr_ex(p, a, "texture offset must be a const-expression");
    if (m->ty[a->ty].kind != K_VEC || m->ty[a->ty].n != nd || m->ty[a->ty].el != T_I32) perr_ex(p, a, "texture offset must be a vecN<i32>"); return a;
}
static int bi_check_tex(struct P* p, struct ex* e, int id) {
    struct wg_mod* m = p->m; struct ex** a = e->args; int na = e->na; e->cnst = 0;
    if (id >= B_DPDX) {
        a[0] = to_conc(p, a[0]); if (ty_scalar_of(m, a[0]->ty) != T_F32 || m->ty[a[0]->ty].kind == K_MAT) perr_ex(p, a[0], "derivative functions need f32 scalars or vectors");
        if (p->fi >= 0 && (m->fn[p->fi].stage == 1 || m->fn[p->fi].stage == 2)) perr_ex(p, e, "derivative functions are only available in fragment shaders");
        return a[0]->ty;
    }
    struct ex** S = (struct ex**)ar_alloc(m, 8 * sizeof(struct ex*)); for (int i = 0; i < 8; i++) S[i] = 0;
    int gcomp = 0, k = 0; const struct wty* T = 0;
    if (id == B_TEXGATHER && !opq(m, a[0])) { S[7] = int_scalar(p, a[0], "gather component must be an integer"); if (!S[7]->cnst) perr_ex(p, S[7], "gather component must be a const-expression"); gcomp = 1; k = 1; }
    if (k >= na) perr_ex(p, e, "missing texture argument");
    T = opq(m, a[k]); if (!T || T->n >= TK_SAMP) perr_ex(p, a[k], "texture argument expected");
    int tk = T->n, nc = tk_nc(tk), arr = tk_isarr(tk), dep = tk_isdepth(tk), sto = tk_isstor(tk), ms = tk_isms(tk), el = T->el; S[0] = a[k++];
    int rt4 = ty_vec(m, 4, el);
    #define NEED(cond, msg) if (!(cond)) perr_ex(p, e, msg)
    switch (id) {
    case B_TEXDIM: {
        NEED(na <= 2, "wrong number of arguments"); if (na == 2) { NEED(!sto && !ms, "level not allowed for this texture"); S[4] = int_scalar(p, a[1], "level must be an integer"); }
        int nd = tk_nd(tk); e->ty = nd == 1 ? T_U32 : ty_vec(m, nd, T_U32); break;
    }
    case B_TEXLAYERS: NEED(arr, "textureNumLayers needs an array texture"); e->ty = T_U32; break;
    case B_TEXLEVELS: NEED(!sto && !ms, "textureNumLevels needs a sampled non-multisampled texture"); e->ty = T_U32; break;
    case B_TEXSAMPLES: NEED(ms, "textureNumSamples needs a multisampled texture"); e->ty = T_U32; break;
    case B_TEXLOAD: {
        NEED(!tk_iscube(tk), "textureLoad does not support cube textures");
        int want = 2 + arr + (sto ? 0 : 1); NEED(na == want, "wrong number of arguments for textureLoad");
        S[2] = int_coords(p, a[k++], nc, "texture coordinates must be integers"); if (arr) S[3] = int_scalar(p, a[k++], "array index must be an integer");
        if (!sto) S[4] = int_scalar(p, a[k++], ms ? "sample index must be an integer" : "level must be an integer");
        else NEED(T->access != 1, "textureLoad needs a readable storage texture");
        e->ty = dep ? T_F32 : rt4; break;
    }
    case B_TEXSTORE: {
        NEED(sto, "textureStore needs a storage texture"); NEED(T->access != 0, "textureStore needs a writable storage texture");
        NEED(na == 3 + arr, "wrong number of arguments for textureStore");
        S[2] = int_coords(p, a[k++], nc, "texture coordinates must be integers"); if (arr) S[3] = int_scalar(p, a[k++], "array index must be an integer");
        S[4] = a[k++]; if (S[4]->ty != rt4) { if (is_abs(S[4]->ty) || m->ty[S[4]->ty].kind == K_VEC) perr_ex(p, S[4], "texel value type does not match the storage texture format"); perr_ex(p, S[4], "texel value must be a vec4"); }
        e->ty = T_VOID; break;
    }
    case B_TEXSAMPLE: case B_TEXSAMPLEBIAS: case B_TEXSAMPLELEVEL: case B_TEXSAMPLEGRAD: case B_TEXSAMPLECMP: case B_TEXSAMPLECMPLEVEL: case B_TEXSAMPLECLAMP: {
        int cmp = id == B_TEXSAMPLECMP || id == B_TEXSAMPLECMPLEVEL;
        NEED(!sto && !ms, "this texture cannot be sampled"); NEED(dep || el == T_F32, "textureSample needs a float or depth texture");
        if (cmp) NEED(dep, "comparison sampling needs a depth texture"); if (id == B_TEXSAMPLEBIAS || id == B_TEXSAMPLEGRAD || id == B_TEXSAMPLECLAMP) NEED(!dep, "this function needs a float texture");
        if (id == B_TEXSAMPLECLAMP) NEED(tk == TK_2D, "textureSampleBaseClampToEdge needs texture_2d<f32>");
        NEED(k < na, "sampler argument expected"); const struct wty* SM = opq(m, a[k]); NEED(SM && SM->n == (cmp ? TK_SAMPC : TK_SAMP), cmp ? "a sampler_comparison is required" : "a sampler is required"); S[1] = a[k++];
        NEED(k < na, "coordinates expected"); S[2] = flt_coords(p, a[k++], nc, "texture coordinates must be f32 vectors");
        if (arr) { NEED(k < na, "array index expected"); S[3] = int_scalar(p, a[k++], "array index must be an integer"); }
        if (id == B_TEXSAMPLEBIAS) { NEED(k < na, "bias expected"); S[4] = flt_scalar(p, a[k++], "bias must be f32"); }
        else if (id == B_TEXSAMPLELEVEL) { NEED(k < na, "level expected"); S[4] = a[k]; if (is_abs(S[4]->ty)) S[4] = to_conc(p, S[4]); k++;
            if (dep) { if (S[4]->ty != T_I32 && S[4]->ty != T_U32) perr_ex(p, S[4], "depth texture level must be an integer"); } else if (S[4]->ty != T_F32) perr_ex(p, S[4], "level must be f32"); }
        else if (id == B_TEXSAMPLEGRAD) { NEED(k + 1 < na, "gradients expected"); S[4] = flt_coords(p, a[k++], tk_nd(tk) + (tk_iscube(tk) ? 1 : 0), "gradient must match the coordinate type"); S[5] = flt_coords(p, a[k++], tk_nd(tk) + (tk_iscube(tk) ? 1 : 0), "gradient must match the coordinate type"); }
        else if (cmp) { NEED(k < na, "depth reference expected"); S[4] = flt_scalar(p, a[k++], "depth reference must be f32"); }
        if (k < na) { NEED(!tk_iscube(tk) && id != B_TEXSAMPLECLAMP && k == na - 1, "too many arguments"); NEED(tk == TK_2D || tk == TK_2DA || tk == TK_3D || tk == TK_D2D || tk == TK_D2DA, "offset is not supported for this texture"); S[6] = tex_offset(p, a[k++], tk_nd(tk)); }
        if (id == B_TEXSAMPLE || id == B_TEXSAMPLEBIAS || id == B_TEXSAMPLE + 0) { if (p->fi >= 0 && (m->fn[p->fi].stage == 1 || m->fn[p->fi].stage == 2) && id != B_TEXSAMPLELEVEL) perr_ex(p, e, "implicit-derivative sampling is only available in fragment shaders"); }
        if (id == B_TEXSAMPLECMP && p->fi >= 0 && (m->fn[p->fi].stage == 1 || m->fn[p->fi].stage == 2)) perr_ex(p, e, "implicit-derivative sampling is only available in fragment shaders");
        e->ty = (dep) ? T_F32 : ty_vec(m, 4, T_F32); break;
    }
    case B_TEXGATHER: case B_TEXGATHERCMP: {
        int cmp = id == B_TEXGATHERCMP;
        NEED(!sto && !ms, "this texture cannot be gathered"); NEED(tk == TK_2D || tk == TK_2DA || tk == TK_CUBE || tk == TK_CUBEA || tk == TK_D2D || tk == TK_D2DA || tk == TK_DCUBE || tk == TK_DCUBEA, "textureGather is not supported for this texture");
        if (cmp) NEED(dep, "textureGatherCompare needs a depth texture"); else NEED(gcomp == !dep, dep ? "depth textures take no component argument" : "textureGather needs a component argument");
        NEED(k < na, "sampler argument expected"); const struct wty* SM = opq(m, a[k]); NEED(SM && SM->n == (cmp ? TK_SAMPC : TK_SAMP), cmp ? "a sampler_comparison is required" : "a sampler is required"); S[1] = a[k++];
        NEED(k < na, "coordinates expected"); S[2] = flt_coords(p, a[k++], nc, "texture coordinates must be f32 vectors");
        if (arr) { NEED(k < na, "array index expected"); S[3] = int_scalar(p, a[k++], "array index must be an integer"); }
        if (cmp) { NEED(k < na, "depth reference expected"); S[4] = flt_scalar(p, a[k++], "depth reference must be f32"); }
        if (k < na) { NEED(k == na - 1 && !tk_iscube(tk), "too many arguments"); S[6] = tex_offset(p, a[k++], 2); }
        e->ty = dep ? ty_vec(m, 4, T_F32) : rt4; break;
    }
    default: perr_ex(p, e, "unsupported texture function");
    }
    #undef NEED
    e->args = S; e->na = 8; e->i1 = tk; e->k[0] = (uint32_t)arr; return e->ty;
}

static int bi_check(struct P* p, struct ex* e, int id, int tmpl) {
    struct wg_mod* m = p->m; struct ex** a = e->args; int na = e->na; int T, sc;
    e->cnst = 1; for (int i = 0; i < na; i++) if (!a[i]->cnst) e->cnst = 0;
    if (id >= B_TEXDIM && id <= B_FWIDTHF) return bi_check_tex(p, e, id);
    switch (id) {
    case B_ACOS: case B_ACOSH: case B_ASIN: case B_ASINH: case B_ATAN: case B_ATANH: case B_CEIL: case B_COS: case B_COSH: case B_DEGREES: case B_EXP: case B_EXP2:
    case B_FLOOR: case B_FRACT: case B_INVSQRT: case B_LOG: case B_LOG2: case B_RADIANS: case B_ROUND: case B_SATURATE: case B_SIN: case B_SINH: case B_SQRT:
    case B_TAN: case B_TANH: case B_TRUNC:
        a[0] = to_conc(p, a[0]); if (ty_scalar_of(m, a[0]->ty) != T_F32 || m->ty[a[0]->ty].kind == K_MAT) perr_ex(p, a[0], "argument must be a floating-point scalar or vector"); return a[0]->ty;
    case B_ABS: a[0] = to_conc(p, a[0]); sc = ty_scalar_of(m, a[0]->ty); if (sc == T_BOOL || m->ty[a[0]->ty].kind == K_MAT || sc > T_F32) perr_ex(p, a[0], "argument must be numeric"); return a[0]->ty;
    case B_SIGN: a[0] = to_conc(p, a[0]); sc = ty_scalar_of(m, a[0]->ty); if (sc != T_F32 && sc != T_I32) perr_ex(p, a[0], "argument must be f32 or i32"); return a[0]->ty;
    case B_ATAN2: case B_POW: case B_STEP: T = unify(p, a, 2); same_ty(p, a, 2, T); if (ty_scalar_of(m, T) != T_F32 || m->ty[T].kind == K_MAT) perr_ex(p, a[0], "arguments must be floating-point"); return T;
    case B_MODF: case B_FREXP: {
        a[0] = to_conc(p, a[0]); if (a[0]->ty != T_F32) perr_ex(p, a[0], id == B_MODF ? "modf supports f32 scalars" : "frexp supports f32 scalars");
        const char* nm = id == B_MODF ? "__modf_result_f32" : "__frexp_result_f32";
        for (int i = 0; i < m->nst; i++) if (!strcmp(m->st[i].name, nm)) for (int k = 0; k < m->nty; k++) if (m->ty[k].kind == K_STRUCT && m->ty[k].sidx == i) return k;
        GROW(m->st, m->nst, m->capst, struct sdef);
        int si = m->nst++; memset(&m->st[si], 0, sizeof(struct sdef)); strcpy(m->st[si].name, nm); m->st[si].nmem = 2;
        strcpy(m->st[si].mem[0].name, id == B_MODF ? "fract" : "fract"); m->st[si].mem[0].ty = T_F32; strcpy(m->st[si].mem[1].name, id == B_MODF ? "whole" : "exp"); m->st[si].mem[1].ty = id == B_MODF ? T_F32 : T_I32;
        return ty_struct_done(m, si);
    }
    case B_LDEXP: T = a[0]->ty; a[0] = to_conc(p, a[0]); a[1] = is_abs(a[1]->ty) ? coerce_s(p, a[1], T_I32) : a[1]; if (a[0]->ty != T_F32 || a[1]->ty != T_I32) perr_ex(p, a[0], "ldexp supports f32 and i32 scalars"); return T_F32;
    case B_MIN: case B_MAX: T = unify(p, a, 2); same_ty(p, a, 2, T); sc = ty_scalar_of(m, T); if (sc == T_BOOL || m->ty[T].kind == K_MAT) perr_ex(p, a[0], "arguments must be numeric"); return T;
    case B_CLAMP: T = unify(p, a, 3); same_ty(p, a, 3, T); sc = ty_scalar_of(m, T); if (sc == T_BOOL || m->ty[T].kind == K_MAT) perr_ex(p, a[0], "arguments must be numeric"); return T;
    case B_FMA: case B_SMOOTHSTEP: T = unify(p, a, 3); same_ty(p, a, 3, T); if (ty_scalar_of(m, T) != T_F32 || m->ty[T].kind == K_MAT) perr_ex(p, a[0], "arguments must be floating-point"); return T;
    case B_MIX:
        T = unify(p, a, 2); same_ty(p, a, 2, T); if (ty_scalar_of(m, T) != T_F32 || m->ty[T].kind == K_MAT) perr_ex(p, a[0], "arguments must be floating-point");
        if (is_abs(a[2]->ty)) a[2] = coerce_s(p, a[2], T_F32);
        if (a[2]->ty != T && a[2]->ty != T_F32) perr_ex(p, a[2], "third argument of mix must match or be f32"); return T;
    case B_CLZ: case B_COUNTONE: case B_CTZ: case B_FIRSTLEAD: case B_FIRSTTRAIL: case B_REVERSEBITS:
        a[0] = to_conc(p, a[0]); sc = ty_scalar_of(m, a[0]->ty); if ((sc != T_I32 && sc != T_U32) || m->ty[a[0]->ty].kind == K_MAT) perr_ex(p, a[0], "argument must be an integer scalar or vector"); return a[0]->ty;
    case B_EXTRACTBITS:
        a[0] = to_conc(p, a[0]); sc = ty_scalar_of(m, a[0]->ty); if ((sc != T_I32 && sc != T_U32) || m->ty[a[0]->ty].kind == K_MAT) perr_ex(p, a[0], "argument must be integer");
        for (int i = 1; i < 3; i++) { if (is_abs(a[i]->ty)) a[i] = coerce_s(p, a[i], T_U32); if (a[i]->ty != T_U32) perr_ex(p, a[i], "offset and count must be u32"); } return a[0]->ty;
    case B_INSERTBITS:
        T = unify(p, a, 2); same_ty(p, a, 2, T); sc = ty_scalar_of(m, T); if ((sc != T_I32 && sc != T_U32) || m->ty[T].kind == K_MAT) perr_ex(p, a[0], "argument must be integer");
        for (int i = 2; i < 4; i++) { if (is_abs(a[i]->ty)) a[i] = coerce_s(p, a[i], T_U32); if (a[i]->ty != T_U32) perr_ex(p, a[i], "offset and count must be u32"); } return T;
    case B_DOT: T = unify(p, a, 2); same_ty(p, a, 2, T); if (m->ty[T].kind != K_VEC || ty_scalar_of(m, T) == T_BOOL) perr_ex(p, a[0], "dot needs numeric vectors"); return m->ty[T].el;
    case B_DISTANCE: T = unify(p, a, 2); same_ty(p, a, 2, T); if (ty_scalar_of(m, T) != T_F32 || m->ty[T].kind == K_MAT) perr_ex(p, a[0], "arguments must be floating-point"); return T_F32;
    case B_LENGTH: a[0] = to_conc(p, a[0]); if (ty_scalar_of(m, a[0]->ty) != T_F32 || m->ty[a[0]->ty].kind == K_MAT) perr_ex(p, a[0], "argument must be floating-point"); return T_F32;
    case B_NORMALIZE: a[0] = to_conc(p, a[0]); if (m->ty[a[0]->ty].kind != K_VEC || ty_scalar_of(m, a[0]->ty) != T_F32) perr_ex(p, a[0], "normalize needs a float vector"); return a[0]->ty;
    case B_CROSS: T = unify(p, a, 2); same_ty(p, a, 2, T); if (m->ty[T].kind != K_VEC || m->ty[T].n != 3 || m->ty[T].el != T_F32) perr_ex(p, a[0], "cross needs vec3<f32>"); return T;
    case B_REFLECT: T = unify(p, a, 2); same_ty(p, a, 2, T); if (m->ty[T].kind != K_VEC || m->ty[T].el != T_F32) perr_ex(p, a[0], "reflect needs float vectors"); return T;
    case B_REFRACT: T = unify(p, a, 2); same_ty(p, a, 2, T); if (m->ty[T].kind != K_VEC || m->ty[T].el != T_F32) perr_ex(p, a[0], "refract needs float vectors");
        if (is_abs(a[2]->ty)) a[2] = coerce_s(p, a[2], T_F32); if (a[2]->ty != T_F32) perr_ex(p, a[2], "eta must be f32"); return T;
    case B_FACEFORWARD: T = unify(p, a, 3); same_ty(p, a, 3, T); if (m->ty[T].kind != K_VEC || m->ty[T].el != T_F32) perr_ex(p, a[0], "faceForward needs float vectors"); return T;
    case B_TRANSPOSE: if (m->ty[a[0]->ty].kind != K_MAT) perr_ex(p, a[0], "transpose needs a matrix"); return ty_mat(m, m->ty[a[0]->ty].m, m->ty[a[0]->ty].n, m->ty[a[0]->ty].el);
    case B_DETERMINANT: if (m->ty[a[0]->ty].kind != K_MAT || m->ty[a[0]->ty].n != m->ty[a[0]->ty].m) perr_ex(p, a[0], "determinant needs a square matrix"); return T_F32;
    case B_ALL: case B_ANY: if (a[0]->ty == T_BOOL) return T_BOOL; if (m->ty[a[0]->ty].kind != K_VEC || m->ty[a[0]->ty].el != T_BOOL) perr_ex(p, a[0], "argument must be bool or vector of bool"); return T_BOOL;
    case B_SELECT:
        T = unify(p, a, 2); same_ty(p, a, 2, T);
        if (a[2]->ty == T_BOOL) return T;
        if (m->ty[a[2]->ty].kind != K_VEC || m->ty[a[2]->ty].el != T_BOOL || m->ty[T].kind != K_VEC || m->ty[T].n != m->ty[a[2]->ty].n) perr_ex(p, a[2], "invalid select condition");
        return T;
    case B_ARRAYLENGTH:
        if (a[0]->op != E_ADDR || m->ty[a[0]->ty].kind != K_PTR || m->ty[m->ty[a[0]->ty].el].kind != K_ARR || m->ty[m->ty[a[0]->ty].el].n != 0) perr_ex(p, a[0], "arrayLength needs a pointer to a runtime-sized array");
        return T_U32;
    case B_ATOMICLOAD: case B_ATOMICSTORE: case B_ATOMICADD: case B_ATOMICSUB: case B_ATOMICMAX: case B_ATOMICMIN: case B_ATOMICAND: case B_ATOMICOR: case B_ATOMICXOR: case B_ATOMICXCHG: case B_ATOMICCMPXCHG: {
        if (m->ty[a[0]->ty].kind != K_PTR || m->ty[m->ty[a[0]->ty].el].kind != K_ATOMIC) perr_ex(p, a[0], "first argument must be a pointer to an atomic");
        int sp = m->ty[a[0]->ty].space; if (sp != SP_WG && !(sp == SP_STOR && m->ty[a[0]->ty].access == 1)) perr_ex(p, a[0], "atomic requires workgroup or read_write storage memory");
        int el = m->ty[m->ty[a[0]->ty].el].el;
        for (int i = 1; i < na; i++) { if (is_abs(a[i]->ty)) a[i] = coerce_s(p, a[i], el); if (a[i]->ty != el) perr_ex(p, a[i], "atomic operand type mismatch"); }
        e->cnst = 0;
        if (id == B_ATOMICSTORE) return T_VOID;
        if (id == B_ATOMICCMPXCHG) {
            if (!m->ctype_cmpx) {
                /* Ergebnisstrukturen je Elementtyp: ein Typ je i32 / u32 */
            }
            int base = el == T_I32 ? 0 : 1; static const char* nm[2] = { "__atomic_compare_exchange_result_i32", "__atomic_compare_exchange_result_u32" };
            for (int i = 0; i < m->nst; i++) if (!strcmp(m->st[i].name, nm[base])) for (int k = 0; k < m->nty; k++) if (m->ty[k].kind == K_STRUCT && m->ty[k].sidx == i) return k;
            GROW(m->st, m->nst, m->capst, struct sdef);
            int si = m->nst++; memset(&m->st[si], 0, sizeof(struct sdef)); strcpy(m->st[si].name, nm[base]);
            m->st[si].nmem = 2; strcpy(m->st[si].mem[0].name, "old_value"); m->st[si].mem[0].ty = el; strcpy(m->st[si].mem[1].name, "exchanged"); m->st[si].mem[1].ty = T_BOOL;
            return ty_struct_done(m, si);
        }
        return el;
    }
    case B_BARRIER: e->cnst = 0; return T_VOID;
    case B_WGLOAD: if (m->ty[a[0]->ty].kind != K_PTR || m->ty[a[0]->ty].space != SP_WG) perr_ex(p, a[0], "workgroupUniformLoad needs a workgroup pointer"); e->cnst = 0; return m->ty[a[0]->ty].el;
    case B_PACK4X8S: case B_PACK4X8U: a[0] = to_conc(p, a[0]); if (a[0]->ty != ty_vec(m, 4, T_F32)) perr_ex(p, a[0], "argument must be vec4<f32>"); return T_U32;
    case B_PACK2X16S: case B_PACK2X16U: case B_PACK2X16F: a[0] = to_conc(p, a[0]); if (a[0]->ty != ty_vec(m, 2, T_F32)) perr_ex(p, a[0], "argument must be vec2<f32>"); return T_U32;
    case B_UNPACK4X8S: case B_UNPACK4X8U: a[0] = coerce(p, a[0], T_U32); return ty_vec(m, 4, T_F32);
    case B_UNPACK2X16S: case B_UNPACK2X16U: case B_UNPACK2X16F: a[0] = coerce(p, a[0], T_U32); return ty_vec(m, 2, T_F32);
    case B_DOT4U: case B_DOT4I: a[0] = coerce(p, a[0], T_U32); a[1] = coerce(p, a[1], T_U32); return id == B_DOT4U ? T_U32 : T_I32;
    case B_BITCAST: {
        a[0] = to_conc(p, a[0]); int s = m->ty[a[0]->ty].size; if (s != m->ty[tmpl].size || m->ty[tmpl].kind > K_VEC || m->ty[a[0]->ty].kind > K_VEC || m->ty[tmpl].kind < K_BOOL || ty_scalar_of(m, tmpl) == T_BOOL || ty_scalar_of(m, a[0]->ty) == T_BOOL)
            perr_ex(p, a[0], "invalid bitcast");
        return tmpl;
    }
    }
    perr_ex(p, e, "unsupported builtin"); return 0;
}

/* Konstruktoren */
static struct ex* ctor_make(struct P* p, int ty, int infer, struct ex** a, int na, int expect, int line, int col) {
    struct wg_mod* m = p->m;
    struct ex* e = mk(p, E_CTOR, 0); e->line = line; e->col = col; e->args = a; e->na = na; e->cnst = 1;
    for (int i = 0; i < na; i++) if (!a[i]->cnst) e->cnst = 0;
    if (!infer) {
        const struct wty* t = &m->ty[ty];
        if (is_scalar(ty) && ty != T_AINT && ty != T_AFLT && ty != T_VOID) {
            if (na > 1) m_fail(m, line, col, "too many arguments for scalar conversion", 0);
            if (na == 1) { a[0] = to_conc(p, a[0]); if (!is_scalar(a[0]->ty)) m_fail(m, line, col, "scalar conversion needs a scalar", 0); }
            e->ty = ty; return e;
        }
        if (t->kind == K_VEC) {
            int n = t->n, el = t->el, cnt = 0;
            for (int i = 0; i < na; i++) {
                if (is_abs(a[i]->ty)) { if (a[i]->ty == T_AFLT && is_int_k(el)) a[i] = to_conc(p, a[i]); else a[i] = coerce_s(p, a[i], el); }
                const struct wty* at = &m->ty[a[i]->ty];
                if (at->kind == K_VEC) cnt += at->n; else if (a[i]->ty >= T_BOOL && a[i]->ty <= T_F32) cnt++; else m_fail(m, line, col, "invalid vector constructor argument", 0);
            }
            if (na && !(cnt == n || (na == 1 && cnt == 1))) m_fail(m, line, col, "wrong number of components in vector constructor", 0);
            e->ty = ty; return e;
        }
        if (t->kind == K_MAT) {
            int c = t->n, r = t->m, cnt = 0, allv = 1;
            for (int i = 0; i < na; i++) {
                if (is_abs(a[i]->ty)) a[i] = coerce_s(p, a[i], T_F32);
                const struct wty* at = &m->ty[a[i]->ty];
                if (at->kind == K_VEC) { if (at->n != r || at->el != T_F32) m_fail(m, line, col, "matrix column type mismatch", 0); cnt++; }
                else if (a[i]->ty == T_F32) { cnt++; allv = 0; } else m_fail(m, line, col, "invalid matrix constructor argument", 0);
            }
            if (na && !((allv && cnt == c) || (!allv && cnt == c * r))) m_fail(m, line, col, "wrong number of arguments in matrix constructor", 0);
            e->ty = ty; return e;
        }
        if (t->kind == K_ARR) {
            if (t->n == 0) m_fail(m, line, col, "cannot construct a runtime-sized array", 0);
            if (na && na != t->n) m_fail(m, line, col, "wrong number of array elements", 0);
            for (int i = 0; i < na; i++) a[i] = coerce(p, a[i], t->el);
            e->ty = ty; return e;
        }
        if (t->kind == K_STRUCT) {
            struct sdef* s = &m->st[t->sidx];
            if (na && na != s->nmem) m_fail(m, line, col, "wrong number of struct members", 0);
            for (int i = 0; i < na; i++) a[i] = coerce(p, a[i], s->mem[i].ty);
            e->ty = ty; return e;
        }
        m_fail(m, line, col, "type cannot be constructed", 0);
    }
    /* Teiltyp ohne Elementtyp */
    if (ty == -50) {
        if (!na) m_fail(m, line, col, "array constructor needs elements", 0);
        int el = 0;
        if (expect && m->ty[expect].kind == K_ARR) el = m->ty[expect].el;
        for (int i = 0; i < na && !el; i++) if (!is_abs(a[i]->ty)) el = a[i]->ty;
        if (!el) { int fl = 0; for (int i = 0; i < na; i++) if (a[i]->ty == T_AFLT) fl = 1; el = fl ? T_F32 : T_I32; }
        for (int i = 0; i < na; i++) a[i] = coerce(p, a[i], el);
        e->ty = ty_arr(m, el, na); return e;
    }
    if (ty <= -20) {
        int c = (-ty - 20) / 4, r = (-ty - 20) % 4;
        return ctor_make(p, ty_mat(m, c, r, T_F32), 0, a, na, expect, line, col);
    }
    int n = -ty - 10, el = 0;
    if (expect && m->ty[expect].kind == K_VEC && m->ty[expect].n == n) el = m->ty[expect].el;
    for (int i = 0; i < na && !el; i++) if (!is_abs(a[i]->ty)) el = ty_scalar_of(m, a[i]->ty);
    if (!el) { int fl = 0; for (int i = 0; i < na; i++) if (a[i]->ty == T_AFLT) fl = 1; el = fl ? T_F32 : T_I32; }
    if (!na) m_fail(m, line, col, "vector constructor without element type needs arguments", 0);
    return ctor_make(p, ty_vec(m, n, el), 0, a, na, expect, line, col);
}

static int local_find(struct P* p, const char* nm) { for (int i = p->nsc - 1; i >= 0; i--) if (!strcmp(p->sc[i].name, nm)) return i; return -1; }
static int builtin_find(const char* nm) { for (int i = 0; BITAB[i].n; i++) if (!strcmp(BITAB[i].n, nm)) return i; return -1; }

static struct ex* parse_primary(struct P* p, int expect) {
    struct wg_mod* m = p->m; struct tok* t = cur(p); int line = t->line, col = t->col;
    if (++p->depth > 48) perr(p, "expression nested too deeply");
    struct ex* r = 0;
    if (t->t == TK_INT) {
        p->pos++;
        if (t->suf == 'u') { if (t->iv > 4294967295ull) perr_at(p, line, col, "u32 literal out of range", 0); r = mk_lit(p, T_U32, (uint32_t)t->iv); }
        else if (t->suf == 'i') { if (t->iv > 2147483647ull) perr_at(p, line, col, "i32 literal out of range", 0); r = mk_lit(p, T_I32, (uint32_t)t->iv); }
        else { if (t->iv > 9223372036854775807ull) perr_at(p, line, col, "integer literal out of range", 0); r = mk_abs_int(p, (int64_t)t->iv); }
    } else if (t->t == TK_FLT) {
        p->pos++;
        if (t->suf == 'h') perr_at(p, line, col, "f16 literals are not supported", 0);
        if (t->suf == 'f') r = mk_lit(p, T_F32, f2w((float)t->dv)); else r = mk_abs_flt(p, t->dv);
    } else if (t->t == TK_P && t->p == '(') {
        p->pos++; { int sg = p->nogt; p->nogt = 0; r = parse_expr(p, expect); p->nogt = sg; } expect_p(p, ')', "')' expected");
    } else if (t->t == TK_ID) {
        char nm[NAMELEN]; name_of(t, nm);
        if (!strcmp(nm, "true") || !strcmp(nm, "false")) { p->pos++; r = mk_lit(p, T_BOOL, nm[0] == 't'); goto done; }
        int li = local_find(p, nm);
        if (li >= 0) {
            p->pos++;
            if (p->sc[li].cv) { struct ex* c = (struct ex*)ar_alloc(m, sizeof *c); *c = *p->sc[li].cv; c->line = line; c->col = col; r = c; goto done; }
            r = var_ref(p, &p->sc[li]); r->line = line; r->col = col; goto done;
        }
        int gi = gfind(m, nm);
        if (gi >= 0) {
            gresolve(m, gi); struct gdecl* g = &m->gd[gi];
            if (g->kind == GD_CONST || g->kind == GD_OVERRIDE) {
                p->pos++; struct cst* c = &m->cs[g->idx];
                if (c->abs) { struct ex* x = (struct ex*)ar_alloc(m, sizeof *x); *x = *c->abs; x->line = line; x->col = col; r = x; }
                else if (is_scalar(c->ty)) { r = mk_lit(p, c->ty, c->w[0]); r->line = line; r->col = col; }
                else { r = mk(p, E_CONSTV, c->ty); r->w = c->w; r->cnst = 1; r->line = line; r->col = col; }
                goto done;
            }
            if (g->kind == GD_VAR) {
                p->pos++; struct gv* v = &m->gv[g->idx]; struct var tv; memset(&tv, 0, sizeof tv); tv.ty = v->ty; tv.space = v->space; tv.access = v->access; tv.off = v->off; tv.bind = v->bind; tv.imm = (uint8_t)v->imm;
                r = var_ref(p, &tv); r->line = line; r->col = col; goto done;
            }
            if (g->kind == GD_FN) {
                p->pos++; if (!is_p(p, '(')) perr(p, "'(' expected"); struct fn* f = &m->fn[g->idx];
                int exps[MAXPARAM]; for (int i = 0; i < f->np; i++) exps[i] = f->pty[i];
                struct ex** a; int na = parse_args(p, &a, exps, f->np, 0);
                if (na != f->np) m_fail(m, line, col, "wrong number of arguments", nm);
                for (int i = 0; i < na; i++) {
                    if (m->ty[f->pty[i]].kind == K_PTR) { if (a[i]->ty != f->pty[i]) perr_ex(p, a[i], "pointer argument type mismatch"); }
                    else a[i] = coerce(p, a[i], f->pty[i]);
                }
                r = mk(p, E_CALLU, f->ret); r->line = line; r->col = col; r->i0 = g->idx; r->args = a; r->na = na;
                if (p->fi >= 0) { struct fn* cf = &m->fn[p->fi]; int dup = 0; for (int i = 0; i < cf->ncalls; i++) if (cf->calls[i] == g->idx) dup = 1; if (!dup && cf->ncalls < 24) cf->calls[cf->ncalls++] = g->idx; }
                goto done;
            }
        }
        if (!strcmp(nm, "bitcast")) {
            p->pos++; expect_p(p, '<', "'<' expected"); int tt = parse_type(p, 0); if (!is_p(p, '>')) perr(p, "'>' expected"); p->pos++;
            struct ex** a; int na = parse_args(p, &a, 0, 0, 0); if (na != 1) m_fail(m, line, col, "bitcast takes one argument", 0);
            r = mk(p, E_CALLB, 0); r->line = line; r->col = col; r->i0 = B_BITCAST; r->args = a; r->na = 1; r->ty = bi_check(p, r, B_BITCAST, tt); goto done;
        }
        if (is_type_name(p, t)) {
            int infer = 0; int ty = parse_type(p, &infer);
            if (!is_p(p, '(')) perr(p, "'(' expected");
            int exps[64]; int ne = 0, ed = 0;
            if (!infer) {
                const struct wty* tt = &m->ty[ty];
                if (is_scalar(ty)) ed = ty;
                else if (tt->kind == K_VEC) ed = tt->el;
                else if (tt->kind == K_MAT) ed = 0;
                else if (tt->kind == K_ARR) ed = tt->el;
                else if (tt->kind == K_STRUCT) { struct sdef* s = &m->st[tt->sidx]; for (int i = 0; i < s->nmem && i < 64; i++) exps[ne++] = s->mem[i].ty; }
                if (is_scalar(ty)) ed = 0;
            } else if (ty == -50 && expect && m->ty[expect].kind == K_ARR) ed = m->ty[expect].el;
            struct ex** a; int na = parse_args(p, &a, exps, ne, ed);
            r = ctor_make(p, ty, infer, a, na, expect, line, col); goto done;
        }
        int bi = builtin_find(nm);
        if (bi >= 0) {
            p->pos++; if (!is_p(p, '(')) perr(p, "'(' expected");
            struct ex** a; int na = parse_args(p, &a, 0, 0, 0);
            if (na < BITAB[bi].amin || na > BITAB[bi].amax) m_fail(m, line, col, "wrong number of arguments for builtin", nm);
            r = mk(p, E_CALLB, 0); r->line = line; r->col = col; r->i0 = BITAB[bi].id; r->args = a; r->na = na; r->ty = bi_check(p, r, BITAB[bi].id, 0);
            if (p->fi >= 0 && !p->top) { /* Aufrufe merken nicht noetig */ }
            goto done;
        }
        perr_at(p, line, col, "unknown identifier", nm);
    } else perr(p, "expression expected");
done:
    p->depth--;
    return parse_postfix(p, r);
}

static struct ex* parse_unary(struct P* p, int expect) {
    struct wg_mod* m = p->m; struct tok* t = cur(p); int line = t->line, col = t->col;
    if (t->t == TK_P) {
        if (t->p == '-' || t->p == '!' || t->p == '~') {
            p->pos++; struct ex* a = parse_unary(p, expect);
            if (a->op == E_LIT && is_abs(a->ty)) {
                if (t->p == '-') { if (a->ty == T_AINT) return mk_abs_int(p, -a->iv); return mk_abs_flt(p, -a->dv); }
                if (t->p == '~' && a->ty == T_AINT) return mk_abs_int(p, ~a->iv);
                m_fail(m, line, col, "invalid operand for unary operator", 0);
            }
            a = deref_if_ptr(p, a); int sc = ty_scalar_of(m, a->ty);
            if (m->ty[a->ty].kind == K_MAT && t->p != '-') m_fail(m, line, col, "invalid operand for unary operator", 0);
            if (t->p == '-' && (sc == T_BOOL || sc == T_U32)) m_fail(m, line, col, "cannot negate this type", 0);
            if (t->p == '!' && sc != T_BOOL) m_fail(m, line, col, "'!' needs bool", 0);
            if (t->p == '~' && !is_int_k(sc)) m_fail(m, line, col, "'~' needs an integer", 0);
            struct ex* e = mk(p, E_UN, a->ty); e->line = line; e->col = col; e->i0 = t->p; e->a = a; e->cnst = a->cnst; if (a->ty >= T_BOOL && a->ty <= T_F32) { e->nsw = 1; e->sw[0] = (uint8_t)a->ty; } return e;
        }
        if (t->p == '*') {
            p->pos++; struct ex* a = parse_unary(p, 0);
            if (m->ty[a->ty].kind != K_PTR) m_fail(m, line, col, "cannot dereference a non-pointer", 0);
            struct ex* d = deref_if_ptr(p, a); d->line = line; d->col = col; return parse_postfix(p, d);
        }
        if (t->p == '&') {
            p->pos++; struct ex* a = parse_unary(p, 0);
            if (!a->isref) m_fail(m, line, col, "cannot take the address of a value", 0);
            struct ex* e = mk(p, E_ADDR, ty_ptr(m, a->ty, a->sp, a->ro ? 0 : 1)); e->line = line; e->col = col; e->a = a; e->sp = a->sp; return e;
        }
    }
    return parse_primary(p, expect);
}

static int binop_at(struct P* p, int* op, int* ntok) {
    struct tok* t = cur(p); if (t->t != TK_P) return 0; *ntok = 1; *op = t->p;
    switch (t->p) {
    case P_LOR: return 1; case P_LAND: return 2; case '|': return 3; case '^': return 4; case '&': return 5;
    case P_EQ: case P_NE: return 6;
    case '<': case P_LE: case P_GE: return 7;
    case '>': {
        if (p->nogt) return 0;
        struct tok* n = peek(p, 1);
        if (n->t == TK_P && n->p == '>' && n->adj) { struct tok* n2 = peek(p, 2); if (n2->t == TK_P && n2->p == '=' && n2->adj) return 0; *op = P_SHR; *ntok = 2; return 8; }
        return 7;
    }
    case P_SHL: return 8; case '+': case '-': return 9; case '*': case '/': case '%': return 10;
    }
    return 0;
}
static struct ex* parse_bin(struct P* p, int minprec, int expect) {
    struct ex* lhs = parse_unary(p, expect);
    for (;;) {
        int op, nt, pr = binop_at(p, &op, &nt);
        if (!pr || pr < minprec) break;
        p->pos += nt;
        int rexp = (op == P_SHL || op == P_SHR) ? T_U32 : !is_abs(lhs->ty) ? lhs->ty : expect;
        if (pr <= 2) rexp = 0;
        struct ex* rhs = parse_bin(p, pr + 1, rexp);
        lhs = mk_bin(p, op, lhs, rhs);
    }
    return lhs;
}
static struct ex* parse_expr(struct P* p, int expect) { return parse_bin(p, 1, expect); }

/* ───────── Parser: Anweisungen ───────── */
static struct stmt* mks(struct P* p, int op) { struct stmt* s = (struct stmt*)ar_alloc(p->m, sizeof *s); memset(s, 0, sizeof *s); s->op = (uint8_t)op; s->line = cur(p)->line; return s; }
static struct stmt* parse_block(struct P* p);
static struct stmt* parse_stmt(struct P* p);

static int frame_alloc(struct P* p, int words) {
    struct fn* f = &p->m->fn[p->fi]; if (words < 1) words = 1; words = (words + 1) & ~1;
    int off = f->frame; f->frame += words; if (f->frame > f->maxframe) f->maxframe = f->frame; if (f->frame > 60000) perr(p, "function too large"); return off;
}
static void scope_push_var(struct P* p, const struct var* v) {
    if (p->nsc >= p->capsc) {
        int nc = p->capsc ? p->capsc * 2 : 32; struct var* n = (struct var*)ar_alloc(p->m, (size_t)nc * sizeof(struct var));
        if (p->nsc) memcpy(n, p->sc, (size_t)p->nsc * sizeof(struct var)); p->sc = n; p->capsc = nc;
    }
    p->sc[p->nsc++] = *v;
}
static struct ex* fold_const(struct P* p, struct ex* e) {
    struct wg_mod* m = p->m; if (is_abs(e->ty)) return e;
    int n = tw(m, e->ty); if (n < 4) n = 4;
    uint32_t* w = (uint32_t*)ar_alloc(m, (size_t)n * 4); const_eval(m, e, w);
    struct ex* r;
    if (is_scalar(e->ty)) { r = mk_lit(p, e->ty, w[0]); } else { r = mk(p, E_CONSTV, e->ty); r->w = w; r->cnst = 1; }
    r->line = e->line; r->col = e->col; return r;
}

static struct ex* parse_lhs_or_call(struct P* p) { return parse_unary(p, 0); }

static struct stmt* parse_vardecl(struct P* p, int isfor) {
    struct wg_mod* m = p->m; struct tok* kt = cur(p); int line = kt->line, col = kt->col;
    int isvar = tok_is(kt, "var"), islet = tok_is(kt, "let"), isconst = tok_is(kt, "const");
    p->pos++;
    if (isvar && is_p(p, '<')) {
        p->pos++; char sp[NAMELEN]; expect_name(p, sp, "address space expected"); if (strcmp(sp, "function")) perr_at(p, line, col, "only the 'function' address space is allowed here", sp);
        if (accept_p(p, ',')) { char ac[NAMELEN]; expect_name(p, ac, "access mode expected"); }
        if (!is_p(p, '>')) perr(p, "'>' expected"); p->pos++;
    }
    char nm[NAMELEN]; expect_name(p, nm, "variable name expected");
    int ty = 0; if (accept_p(p, ':')) ty = parse_type(p, 0);
    struct ex* init = 0;
    if (accept_p(p, '=')) { init = parse_expr(p, ty); }
    if (!init && !isvar) perr_at(p, line, col, "initializer required", nm);
    if (!isfor) expect_p(p, ';', "';' expected");
    if (init) {
        if (ty) { if (init->ty != ty) init = coerce(p, init, ty); if (init->ty != ty) perr_ex(p, init, "initializer type mismatch"); }
        else { init = to_conc(p, init); ty = init->ty; }
    }
    if (m->ty[ty].kind == K_ARR && m->ty[ty].n == 0) perr_at(p, line, col, "runtime-sized array not allowed here", nm);
    struct var v; memset(&v, 0, sizeof v); strcpy(v.name, nm); v.ty = ty; v.space = SP_FUNC; v.access = 1; v.bind = 0;
    struct stmt* s = mks(p, S_NOP); s->line = line;
    if (isconst) {
        if (!init->cnst) perr_at(p, line, col, "const initializer must be a constant expression", nm);
        v.cv = fold_const(p, init); v.imm = 1; scope_push_var(p, &v); return s;
    }
    v.off = frame_alloc(p, tw(m, ty)); v.imm = (uint8_t)islet;
    s->op = S_VAR; s->off = v.off; s->ty = ty; s->e = init; s->hasinit = init != 0;
    scope_push_var(p, &v); return s;
}

static int assign_op(int t) {
    switch (t) { case '=': return -1; case P_ADDEQ: return '+'; case P_SUBEQ: return '-'; case P_MULEQ: return '*'; case P_DIVEQ: return '/'; case P_MODEQ: return '%';
    case P_ANDEQ: return '&'; case P_OREQ: return '|'; case P_XOREQ: return '^'; case P_SHLEQ: return P_SHL; }
    return -2;
}
static struct stmt* parse_simple(struct P* p, int need_semi) {
    struct wg_mod* m = p->m; struct tok* t = cur(p); int line = t->line, col = t->col;
    if (t->t == TK_ID && t->len == 1 && t->s[0] == '_' && peek(p, 1)->t == TK_P && peek(p, 1)->p == '=') {
        p->pos += 2; struct ex* r = parse_expr(p, 0); r = to_conc(p, r); if (need_semi) expect_p(p, ';', "';' expected");
        struct stmt* s = mks(p, S_CALL); s->line = line; s->e = r; return s;
    }
    struct ex* lhs = parse_lhs_or_call(p);
    struct tok* o = cur(p);
    if (o->t == TK_P && (o->p == P_INC || o->p == P_DEC)) {
        p->pos++; if (need_semi) expect_p(p, ';', "';' expected");
        if (!lhs->isref || lhs->ro) m_fail(m, line, col, "cannot modify this expression", 0);
        if (lhs->ty != T_I32 && lhs->ty != T_U32) m_fail(m, line, col, "++/-- need an integer variable", 0);
        struct ex* one = mk_lit(p, lhs->ty, 1); struct stmt* s = mks(p, S_ASSIGN); s->line = line; s->e = lhs; s->e2 = mk_bin(p, o->p == P_INC ? '+' : '-', lhs, one); return s;
    }
    int aop = o->t == TK_P ? assign_op(o->p) : -2;
    if (o->t == TK_P && o->p == '>' && peek(p, 1)->t == TK_P && peek(p, 1)->p == P_GE && peek(p, 1)->adj) { p->pos += 2; aop = P_SHR; goto have; }
    if (aop == -2) {
        if (lhs->op != E_CALLU && lhs->op != E_CALLB) m_fail(m, line, col, "expression is not a statement", 0);
        if (need_semi) expect_p(p, ';', "';' expected");
        struct stmt* s = mks(p, S_CALL); s->line = line; s->e = lhs; return s;
    }
    p->pos++;
have:;
    if (!lhs->isref || lhs->ro) m_fail(m, line, col, "cannot assign to this expression", 0);
    struct ex* rhs = parse_expr(p, lhs->ty);
    if (need_semi) expect_p(p, ';', "';' expected");
    struct stmt* s = mks(p, S_ASSIGN); s->line = line; s->e = lhs;
    if (aop == -1) { if (rhs->ty != lhs->ty) rhs = coerce(p, rhs, lhs->ty); if (rhs->ty != lhs->ty) perr_ex(p, rhs, "assignment type mismatch"); s->e2 = rhs; }
    else { struct ex* bn = mk_bin(p, aop, lhs, rhs); if (bn->ty != lhs->ty) m_fail(m, line, col, "compound assignment type mismatch", 0); s->e2 = bn; }
    if (m->ty[lhs->ty].kind == K_ATOMIC) m_fail(m, line, col, "atomics can only be accessed through atomic builtins", 0);
    return s;
}

static struct stmt* parse_stmt_list(struct P* p, int until_continuing) {
    struct stmt *head = 0, *tail = 0;
    while (!is_p(p, '}')) {
        if (cur(p)->t == TK_EOF) perr(p, "'}' expected");
        if (until_continuing && is_kw(p, "continuing")) break;
        struct stmt* s = parse_stmt(p); if (!s) continue;
        if (!head) head = tail = s; else { tail->next = s; tail = s; }
    }
    return head;
}
static struct stmt* parse_block(struct P* p) {
    struct stmt* b = mks(p, S_BLOCK); expect_p(p, '{', "'{' expected");
    int nsc = p->nsc, fr = p->m->fn[p->fi].frame;
    if (++p->depth > 40) perr(p, "statements nested too deeply");
    b->s1 = parse_stmt_list(p, 0);
    p->depth--; expect_p(p, '}', "'}' expected");
    p->nsc = nsc; p->m->fn[p->fi].frame = fr; return b;
}

static struct ex* parse_cond(struct P* p) {
    struct ex* c = parse_expr(p, T_BOOL); if (c->ty != T_BOOL) perr_ex(p, c, "condition must be bool"); return c;
}

static struct stmt* parse_stmt(struct P* p) {
    struct wg_mod* m = p->m; struct tok* t = cur(p); int line = t->line;
    if (t->t == TK_P) {
        if (t->p == ';') { p->pos++; return 0; }
        if (t->p == '{') return parse_block(p);
        if (t->p == '@') { /* Attribute vor Anweisung (z. B. @diagnostic): ueberspringen */
            p->pos++; if (cur(p)->t == TK_ID) p->pos++; if (is_p(p, '(')) { int d = 0; do { if (is_p(p, '(')) d++; else if (is_p(p, ')')) d--; p->pos++; } while (d > 0 && cur(p)->t != TK_EOF); } return 0;
        }
    }
    if (t->t == TK_ID) {
        if (tok_is(t, "return")) {
            p->pos++; struct stmt* s = mks(p, S_RET); s->line = line;
            if (!is_p(p, ';')) { struct ex* v = parse_expr(p, p->ret); if (p->ret == T_VOID) perr_ex(p, v, "void function cannot return a value"); v = v->ty == p->ret ? v : coerce(p, v, p->ret); if (v->ty != p->ret) perr_ex(p, v, "return type mismatch"); s->e = v; }
            else if (p->ret != T_VOID) perr(p, "return value expected");
            expect_p(p, ';', "';' expected"); return s;
        }
        if (tok_is(t, "if")) {
            p->pos++; struct stmt* s = mks(p, S_IF); s->line = line; s->e = parse_cond(p); s->s1 = parse_block(p);
            if (accept_kw(p, "else")) { if (is_kw(p, "if")) s->s2 = parse_stmt(p); else s->s2 = parse_block(p); }
            return s;
        }
        if (tok_is(t, "loop")) {
            p->pos++; struct stmt* s = mks(p, S_LOOP); s->line = line; expect_p(p, '{', "'{' expected");
            int nsc = p->nsc, fr = m->fn[p->fi].frame; p->loopd++;
            struct stmt* body = mks(p, S_BLOCK); body->s1 = parse_stmt_list(p, 1); s->s1 = body;
            if (accept_kw(p, "continuing")) {
                struct stmt* cb = mks(p, S_BLOCK); expect_p(p, '{', "'{' expected"); struct ex* sv = p->breakif; p->breakif = 0;
                cb->s1 = parse_stmt_list(p, 0); expect_p(p, '}', "'}' expected"); s->s2 = cb; s->e = p->breakif; p->breakif = sv;
            }
            expect_p(p, '}', "'}' expected"); p->loopd--; p->nsc = nsc; m->fn[p->fi].frame = fr; return s;
        }
        if (tok_is(t, "for")) {
            p->pos++; struct stmt* s = mks(p, S_FOR); s->line = line; expect_p(p, '(', "'(' expected");
            int nsc = p->nsc, fr = m->fn[p->fi].frame;
            if (!is_p(p, ';')) { if (is_kw(p, "var") || is_kw(p, "let") || is_kw(p, "const")) s->s3 = parse_vardecl(p, 1); else s->s3 = parse_simple(p, 0); }
            expect_p(p, ';', "';' expected");
            if (!is_p(p, ';')) s->e = parse_cond(p);
            expect_p(p, ';', "';' expected");
            if (!is_p(p, ')')) s->s2 = parse_simple(p, 0);
            expect_p(p, ')', "')' expected"); p->loopd++; s->s1 = parse_block(p); p->loopd--;
            p->nsc = nsc; m->fn[p->fi].frame = fr; return s;
        }
        if (tok_is(t, "while")) { p->pos++; struct stmt* s = mks(p, S_WHILE); s->line = line; s->e = parse_cond(p); p->loopd++; s->s1 = parse_block(p); p->loopd--; return s; }
        if (tok_is(t, "switch")) {
            p->pos++; struct stmt* s = mks(p, S_SWITCH); s->line = line; expect_p(p, '(', "'(' expected");
            struct ex* sel = parse_expr(p, 0); expect_p(p, ')', "')' expected");
            if (sel->ty == T_AINT) sel = coerce_s(p, sel, T_I32); if (sel->ty != T_I32 && sel->ty != T_U32) perr_ex(p, sel, "switch selector must be i32 or u32");
            s->e = sel; expect_p(p, '{', "'{' expected"); struct stmt *head = 0, *tail = 0; int ndef = 0;
            p->swd++;
            while (!is_p(p, '}')) {
                struct stmt* c = mks(p, S_CASE); uint32_t tmp[64]; int ns = 0;
                if (accept_kw(p, "default")) { c->isdef = 1; ndef++; }
                else {
                    if (!accept_kw(p, "case")) perr(p, "'case' or 'default' expected");
                    for (;;) {
                        if (accept_kw(p, "default")) { c->isdef = 1; ndef++; }
                        else { struct ex* ce = parse_expr(p, sel->ty); ce = ce->ty == sel->ty ? ce : coerce(p, ce, sel->ty); if (!ce->cnst || ce->ty != sel->ty) perr_ex(p, ce, "case selector must be a constant of the selector type"); uint32_t w[4]; const_eval(m, ce, w); if (ns < 64) tmp[ns++] = w[0]; }
                        if (!accept_p(p, ',')) break; if (is_p(p, ':') || is_p(p, '{')) break;
                    }
                }
                accept_p(p, ':'); c->s1 = parse_block(p);
                c->selv = (uint32_t*)ar_alloc(m, (size_t)(ns + 1) * 4); memcpy(c->selv, tmp, (size_t)ns * 4); c->nsel = ns;
                if (!head) head = tail = c; else { tail->next = c; tail = c; }
            }
            p->swd--; expect_p(p, '}', "'}' expected"); if (ndef != 1) perr_at(p, line, 1, "switch needs exactly one default", 0);
            s->s1 = head; return s;
        }
        if (tok_is(t, "break")) {
            p->pos++;
            if (is_kw(p, "if")) { p->pos++; if (p->breakif) perr(p, "duplicate break-if"); p->breakif = parse_cond(p); expect_p(p, ';', "';' expected"); return 0; }
            if (!p->loopd && !p->swd) perr_at(p, line, t->col, "break outside of loop or switch", 0);
            expect_p(p, ';', "';' expected"); return mks(p, S_BREAK);
        }
        if (tok_is(t, "continue")) { p->pos++; if (!p->loopd) perr_at(p, line, t->col, "continue outside of loop", 0); expect_p(p, ';', "';' expected"); return mks(p, S_CONT); }
        if (tok_is(t, "discard")) {
            if (p->stage == 1 || p->stage == 2) perr_at(p, line, t->col, "discard is only allowed in fragment shaders", 0);
            p->pos++; expect_p(p, ';', "';' expected"); return mks(p, S_DISCARD);
        }
        if (tok_is(t, "var") || tok_is(t, "let") || tok_is(t, "const")) return parse_vardecl(p, 0);
        if (tok_is(t, "const_assert")) {
            p->pos++; struct ex* c = parse_expr(p, T_BOOL); expect_p(p, ';', "';' expected");
            if (!c->cnst || c->ty != T_BOOL) perr_ex(p, c, "const_assert needs a constant bool"); uint32_t w[4]; const_eval(m, c, w); if (!w[0]) perr_ex(p, c, "const_assert failed"); return 0;
        }
    }
    return parse_simple(p, 1);
}

/* ───────── Deklarationen ───────── */
static void skip_balanced(struct P* p, int open, int close) {
    int d = 0;
    do { if (is_p(p, open)) d++; else if (is_p(p, close)) d--; if (cur(p)->t == TK_EOF) perr(p, "unbalanced brackets"); p->pos++; } while (d > 0);
}
static int builtin_kind(const char* n) {
    if (!strcmp(n, "global_invocation_id")) return 1; if (!strcmp(n, "local_invocation_id")) return 2; if (!strcmp(n, "local_invocation_index")) return 3;
    if (!strcmp(n, "workgroup_id")) return 4; if (!strcmp(n, "num_workgroups")) return 5;
    if (!strcmp(n, "position")) return 6; if (!strcmp(n, "vertex_index")) return 7; if (!strcmp(n, "instance_index")) return 8; if (!strcmp(n, "front_facing")) return 9;
    if (!strcmp(n, "frag_depth")) return 10; if (!strcmp(n, "sample_index")) return 11; if (!strcmp(n, "sample_mask")) return 12; return -1;
}
struct attrs { int group, binding, id, stage, wx, wy, wz, builtin, ali, siz, haswg, loc, interp, samp; };
static void parse_attrs(struct P* p, struct attrs* a) {
    a->group = a->binding = a->id = -1; a->stage = 0; a->wx = a->wy = a->wz = 1; a->builtin = -1; a->ali = a->siz = 0; a->haswg = 0; a->loc = -1; a->interp = 0; a->samp = 0;
    while (is_p(p, '@')) {
        p->pos++; char nm[NAMELEN]; if (cur(p)->t != TK_ID) perr(p, "attribute name expected"); name_of(cur(p), nm); p->pos++;
        if (!strcmp(nm, "compute")) a->stage = 1; else if (!strcmp(nm, "vertex")) a->stage = 2; else if (!strcmp(nm, "fragment")) a->stage = 3;
        else if (is_p(p, '(')) {
            p->pos++;
            if (!strcmp(nm, "group") || !strcmp(nm, "binding") || !strcmp(nm, "id") || !strcmp(nm, "align") || !strcmp(nm, "size") || !strcmp(nm, "location")) {
                struct ex* e = parse_expr(p, T_U32); int v = const_u32(p, e, nm);
                if (!strcmp(nm, "group")) a->group = v; else if (!strcmp(nm, "binding")) a->binding = v; else if (!strcmp(nm, "id")) a->id = v; else if (!strcmp(nm, "align")) a->ali = v; else if (!strcmp(nm, "size")) a->siz = v; else if (!strcmp(nm, "location")) a->loc = v;
                accept_p(p, ',');
            } else if (!strcmp(nm, "workgroup_size")) {
                int v[3] = { 1, 1, 1 }; int k = 0;
                while (!is_p(p, ')') && k < 3) { struct ex* e = parse_expr(p, T_U32); v[k++] = const_u32(p, e, nm); if (!accept_p(p, ',')) break; }
                a->wx = v[0]; a->wy = v[1]; a->wz = v[2]; a->haswg = 1;
            } else if (!strcmp(nm, "builtin")) { char b[NAMELEN]; expect_name(p, b, "builtin name expected"); a->builtin = builtin_kind(b); if (a->builtin < 0) a->builtin = 99; accept_p(p, ','); }
            else if (!strcmp(nm, "interpolate")) {
                char t1[NAMELEN]; expect_name(p, t1, "interpolation type expected");
                if (strcmp(t1, "flat") && strcmp(t1, "linear") && strcmp(t1, "perspective")) perr(p, "invalid interpolation type");
                a->interp = !strcmp(t1, "flat") ? 2 : !strcmp(t1, "linear") ? 1 : 0;
                if (accept_p(p, ',')) { char t2[NAMELEN]; if (cur(p)->t == TK_ID) { expect_name(p, t2, "sampling expected"); a->samp = !strcmp(t2, "centroid") ? 1 : !strcmp(t2, "sample") ? 2 : 0; } accept_p(p, ','); }
            }
            else { int d = 1; while (d > 0 && cur(p)->t != TK_EOF) { if (is_p(p, '(')) d++; else if (is_p(p, ')')) { d--; if (!d) break; } p->pos++; } }
            expect_p(p, ')', "')' expected");
        }
    }
}
static int ty_minsize(struct wg_mod* m, int t) {
    const struct wty* x = &m->ty[t];
    if (x->kind == K_ARR && x->n == 0) return x->stride;
    if (x->kind == K_STRUCT) { struct sdef* s = &m->st[x->sidx]; int last = s->nmem - 1; if (last >= 0 && m->ty[s->mem[last].ty].kind == K_ARR && m->ty[s->mem[last].ty].n == 0) { int e = s->mem[last].off + m->ty[s->mem[last].ty].stride; return (e + x->align - 1) / x->align * x->align; } }
    return x->size;
}


static int tk_isstor_(int tk) { return tk >= TK_S1D && tk <= TK_S3D; }
static void io_add(struct wg_mod* m, struct io* arr, int* n, int stage, int isout, int ty, int off, int builtin, int loc, int interp, int samp, int line, int col, const char* nm) {
    if (*n >= MAXIO) m_fail(m, line, col, "too many entry point inputs or outputs", nm);
    const struct wty* t = &m->ty[ty]; int sk = ty_scalar_of(m, ty), cnt = t->kind == K_VEC ? t->n : 1;
    if (!((ty >= T_BOOL && ty <= T_F32) || t->kind == K_VEC)) m_fail(m, line, col, "entry point inputs and outputs must be scalars or vectors", nm);
    if (builtin >= 0) {
        int ok = 0;
        switch (builtin) {
        case 6: ok = ty == ty_vec(m, 4, T_F32) && ((stage == 2 && isout) || (stage == 3 && !isout)); break;
        case 7: case 8: ok = ty == T_U32 && stage == 2 && !isout; break;
        case 9: ok = ty == T_BOOL && stage == 3 && !isout; break;
        case 10: ok = ty == T_F32 && stage == 3 && isout; break;
        case 11: ok = ty == T_U32 && stage == 3 && !isout; break;
        case 12: ok = ty == T_U32 && stage == 3; break;
        }
        if (!ok) m_fail(m, line, col, "unsupported @builtin for this entry point, direction or type", nm);
        loc = -1;
    } else {
        if (loc < 0 || loc >= MAXLOC) m_fail(m, line, col, "@location out of range (0..15)", nm);
        if (sk == T_BOOL) m_fail(m, line, col, "bool cannot be used for @location inputs or outputs", nm);
        if ((stage == 2 && isout) || (stage == 3 && !isout)) { if ((sk == T_I32 || sk == T_U32) && interp != 2) m_fail(m, line, col, "integer inter-stage variables need @interpolate(flat)", nm); }
        for (int i = 0; i < *n; i++) if (arr[i].builtin < 0 && arr[i].loc == loc) m_fail(m, line, col, "duplicate @location", nm);
    }
    struct io* e = &arr[(*n)++]; memset(e, 0, sizeof *e); e->builtin = (int8_t)builtin; e->loc = loc; e->ty = ty; e->off = off; e->n = cnt; e->sk = sk; e->interp = (int8_t)interp; e->samp = (int8_t)samp;
}
static void io_value(struct wg_mod* m, struct io* arr, int* n, int stage, int isout, int ty, int off, int builtin, int loc, int interp, int samp, int line, int col, const char* nm) {
    const struct wty* t = &m->ty[ty];
    if (builtin >= 0 || loc >= 0) { io_add(m, arr, n, stage, isout, ty, off, builtin, loc, interp, samp, line, col, nm); return; }
    if (t->kind != K_STRUCT) m_fail(m, line, col, "entry point input or output needs @location or @builtin", nm);
    struct sdef* s = &m->st[t->sidx];
    for (int k = 0; k < s->nmem; k++) {
        if (s->mem[k].builtin < 0 && s->mem[k].loc < 0) m_fail(m, line, col, "struct member needs @location or @builtin", s->mem[k].name);
        io_add(m, arr, n, stage, isout, s->mem[k].ty, off + (s->mem[k].off >> 2), s->mem[k].builtin, s->mem[k].loc, s->mem[k].interp, s->mem[k].samp, line, col, s->mem[k].name);
    }
}

static void gresolve(struct wg_mod* m, int gi) {
    struct gdecl* g = &m->gd[gi];
    if (g->state == 2) return;
    struct P q; memset(&q, 0, sizeof q); q.m = m; q.fi = -1; q.top = 1; q.pos = g->tok;
    if (g->state == 1) m_fail(m, m->tk[g->tok].line, m->tk[g->tok].col, "declaration depends on itself", g->name);
    g->state = 1;
    struct P* p = &q; struct attrs at; parse_attrs(p, &at);
    struct tok* kt = cur(p); int line = kt->line, col = kt->col;
    switch (g->kind) {
    case GD_STRUCT: {
        p->pos++; p->pos++; expect_p(p, '{', "'{' expected");
        GROW(m->st, m->nst, m->capst, struct sdef); int si = m->nst++; memset(&m->st[si], 0, sizeof(struct sdef)); strcpy(m->st[si].name, g->name);
        while (!is_p(p, '}')) {
            struct attrs ma; parse_attrs(p, &ma); char mn[NAMELEN]; expect_name(p, mn, "member name expected"); expect_p(p, ':', "':' expected"); int mt = parse_type(p, 0);
            if (!accept_p(p, ',') && !is_p(p, '}')) perr(p, "',' or '}' expected");
            struct sdef* s = &m->st[si]; if (s->nmem >= MAXMEM) perr(p, "too many struct members");
            if (m->ty[mt].kind == K_ARR && m->ty[mt].n == 0 && !is_p(p, '}')) perr(p, "runtime-sized array must be the last member");
            strcpy(s->mem[s->nmem].name, mn); s->mem[s->nmem].ty = mt; s->mem[s->nmem].builtin = ma.builtin; s->mem[s->nmem].ali = ma.ali; s->mem[s->nmem].siz = ma.siz; s->mem[s->nmem].loc = ma.loc; s->mem[s->nmem].interp = ma.interp; s->mem[s->nmem].samp = ma.samp; s->nmem++;
        }
        p->pos++; g->idx = ty_struct_done(m, si); break;
    }
    case GD_ALIAS: p->pos++; p->pos++; expect_p(p, '=', "'=' expected"); g->idx = parse_type(p, 0); expect_p(p, ';', "';' expected"); break;
    case GD_CONST: {
        p->pos++; p->pos++; int ty = 0; if (accept_p(p, ':')) ty = parse_type(p, 0);
        expect_p(p, '=', "'=' expected"); struct ex* e = parse_expr(p, ty); expect_p(p, ';', "';' expected");
        if (!e->cnst) perr_ex(p, e, "const initializer must be a constant expression");
        if (ty && e->ty != ty) e = coerce(p, e, ty); if (ty && e->ty != ty) perr_ex(p, e, "initializer type mismatch");
        GROW(m->cs, m->ncs, m->capcs, struct cst); int ci = m->ncs++; struct cst* c = &m->cs[ci]; memset(c, 0, sizeof *c); strcpy(c->name, g->name);
        if (is_abs(e->ty)) { c->abs = e; c->ty = e->ty; }
        else { struct ex* f = fold_const(p, e); c->ty = f->ty; if (f->op == E_LIT) { c->w = (uint32_t*)ar_alloc(m, 16); c->w[0] = f->k[0]; } else c->w = f->w; }
        c->ok = 1; g->idx = ci; break;
    }
    case GD_OVERRIDE: {
        p->pos++; p->pos++; int ty = 0; if (accept_p(p, ':')) ty = parse_type(p, 0);
        struct ex* e = 0; if (accept_p(p, '=')) e = parse_expr(p, ty); expect_p(p, ';', "';' expected");
        GROW(m->cs, m->ncs, m->capcs, struct cst); int ci = m->ncs++; struct cst* c = &m->cs[ci]; memset(c, 0, sizeof *c); strcpy(c->name, g->name); c->isov = 1;
        if (e) { if (!e->cnst) perr_ex(p, e, "override default must be a constant expression"); if (ty && e->ty != ty) e = coerce(p, e, ty); e = to_conc(p, e); if (!ty) ty = e->ty; if (e->ty != ty) perr_ex(p, e, "initializer type mismatch"); }
        if (!ty) m_fail(m, line, col, "override needs a type or default", g->name);
        if (!is_scalar(ty)) m_fail(m, line, col, "override must be a scalar", g->name);
        c->ty = ty; c->w = (uint32_t*)ar_alloc(m, 16);
        int found = 0; double val = 0; char idn[16]; { int v = at.id; int k = 0; char tmp[12]; if (v < 0) idn[0] = 0; else { if (!v) tmp[k++] = '0'; while (v) { tmp[k++] = (char)('0' + v % 10); v /= 10; } int j = 0; while (k) idn[j++] = tmp[--k]; idn[j] = 0; } }
        for (int i = 0; i < m->nov; i++) if (!strcmp(m->ovn[i], g->name) || (idn[0] && !strcmp(m->ovn[i], idn))) { found = 1; val = m->ovv[i]; }
        if (found) {
            if (ty == T_BOOL) c->w[0] = val != 0; else if (ty == T_F32) c->w[0] = f2w((float)val); else if (ty == T_I32) c->w[0] = (uint32_t)(int32_t)val; else c->w[0] = (uint32_t)val;
        } else if (e) const_eval(m, e, c->w);
        else if (m->lenient) c->w[0] = 0;
        else m_fail(m, line, col, "override has no value and no default", g->name);
        c->ok = 1; g->idx = ci; break;
    }
    case GD_VAR: {
        p->pos++; int space = -1, acc = 0;
        if (accept_p(p, '<')) {
            char sp[NAMELEN]; expect_name(p, sp, "address space expected");
            space = !strcmp(sp, "private") ? SP_PRIV : !strcmp(sp, "workgroup") ? SP_WG : !strcmp(sp, "storage") ? SP_STOR : !strcmp(sp, "uniform") ? SP_UNI : -1;
            if (space < 0) m_fail(m, line, col, "invalid address space for module-scope variable", sp);
            if (accept_p(p, ',')) { char ac[NAMELEN]; expect_name(p, ac, "access mode expected"); acc = !strcmp(ac, "read_write") ? 1 : 0; }
            if (!is_p(p, '>')) perr(p, "'>' expected"); p->pos++;
        } else space = -2;
        p->pos++; expect_p(p, ':', "':' expected"); int ty = parse_type(p, 0);
        if (space == -2) { if (m->ty[ty].kind != K_OPAQUE) m_fail(m, line, col, "module-scope var needs an address space", g->name); space = SP_HANDLE; }
        else if (m->ty[ty].kind == K_OPAQUE) m_fail(m, line, col, "textures and samplers cannot have an address space", g->name);
        struct ex* init = 0; if (accept_p(p, '=')) init = parse_expr(p, ty); expect_p(p, ';', "';' expected");
        GROW(m->gv, m->ngv, m->capgv, struct gv); int vi = m->ngv++; struct gv* v = &m->gv[vi]; memset(v, 0, sizeof *v); strcpy(v->name, g->name); v->ty = ty; v->space = (uint8_t)space; v->access = (uint8_t)acc;
        int words = tw(m, ty);
        if (space == SP_PRIV) { v->off = m->privwords; m->privwords += (words + 1) & ~1; }
        else if (space == SP_WG) { v->off = m->wgwords; m->wgwords += (words + 3) & ~3; }
        else {
            if (at.group < 0 || at.binding < 0) m_fail(m, line, col, "resource variable needs @group and @binding", g->name);
            if (m->nbi >= MAXBIND) m_fail(m, line, col, "too many bindings", g->name);
            for (int i = 0; i < m->nbi; i++) if (m->bi[i].group == at.group && m->bi[i].binding == at.binding) m_fail(m, line, col, "duplicate binding", g->name);
            struct wg_bindinfo* b = &m->bi[m->nbi]; memset(b, 0, sizeof *b); b->group = at.group; b->binding = at.binding; b->space = space; b->access = space == SP_STOR ? acc : 0; b->minsize = (unsigned)ty_minsize(m, ty);
            if (space == SP_HANDLE) {
                const struct wty* ot = &m->ty[ty]; b->minsize = 0; b->tk = ot->n; b->access = ot->access;
                b->space = ot->n >= TK_SAMP ? 6 : tk_isstor_(ot->n) ? 7 : 5; b->sfmt = ot->m;
                b->stype = ot->n >= TK_SAMP ? 0 : (ot->n >= TK_D2D && ot->n <= TK_DMS2D) ? 3 : ot->el == T_F32 ? 0 : ot->el == T_I32 ? 1 : 2;
            }
            strcpy(b->name, g->name); v->bind = m->nbi++;
            if (init) m_fail(m, line, col, "resource variables cannot have an initializer", g->name);
        }
        if (init) {
            if (space != SP_PRIV) m_fail(m, line, col, "only private variables can have an initializer", g->name);
            if (!init->cnst) perr_ex(p, init, "initializer must be a constant expression");
            if (init->ty != ty) init = coerce(p, init, ty); if (init->ty != ty) perr_ex(p, init, "initializer type mismatch");
            v->initw = (uint32_t*)ar_alloc(m, (size_t)(words < 4 ? 4 : words) * 4); const_eval(m, init, v->initw);
        }
        g->idx = vi; break;
    }
    case GD_FN: {
        p->pos++; p->pos++; struct fn* f = &m->fn[g->idx]; f->stage = at.stage; f->gdi = gi;
        if (at.stage == 1) {
            if (!at.haswg) m_fail(m, line, col, "compute entry point needs @workgroup_size", g->name);
            if (at.wx < 1 || at.wy < 1 || at.wz < 1 || at.wx > 65535 || at.wy > 65535 || at.wz > 65535) m_fail(m, line, col, "invalid workgroup size", g->name);
            f->wx = at.wx; f->wy = at.wy; f->wz = at.wz;
        }
        expect_p(p, '(', "'(' expected"); strcpy(f->name, g->name);
        /* Parameter: Rahmenversatz wird beim Koerper-Parsen vergeben (hier nur Typen); Builtin-Eingaben merken */
        struct { int builtin, loc, interp, samp; } pb[MAXPARAM];
        while (!is_p(p, ')')) {
            struct attrs pa; parse_attrs(p, &pa); if (f->np >= MAXPARAM) perr(p, "too many parameters");
            expect_name(p, f->pname[f->np], "parameter name expected"); expect_p(p, ':', "':' expected"); f->pty[f->np] = parse_type(p, 0); pb[f->np].builtin = pa.builtin; pb[f->np].loc = pa.loc; pb[f->np].interp = pa.interp; pb[f->np].samp = pa.samp; f->np++;
            if (!accept_p(p, ',')) break;
        }
        expect_p(p, ')', "')' expected");
        struct attrs ra; ra.builtin = -1; ra.loc = -1; ra.interp = 0; ra.samp = 0;
        f->ret = T_VOID; if (accept_p(p, P_ARROW)) { parse_attrs(p, &ra); f->ret = parse_type(p, 0); }
        f->retwords = (tw(m, f->ret) + 4) & ~3;
        if (!is_p(p, '{')) perr(p, "'{' expected");
        f->tokbody = p->pos; f->sigdone = 1;
        /* Eintrittspunkt: Builtin-Parameter vorab festhalten (Versatz im Rahmen = Summe der Parameterworte) */
        int off = 0;
        for (int i = 0; i < f->np; i++) {
            f->poff[i] = off; int w = tw(m, f->pty[i]); w = (w + 1) & ~1; if (w < 2) w = 2;
            if (at.stage == 1) {
                const struct wty* pt = &m->ty[f->pty[i]];
                if (pb[i].builtin >= 1 && pb[i].builtin <= 5) { if (f->nbi < MAXPARAM * 2) { f->bi[f->nbi].kind = pb[i].builtin; f->bi[f->nbi].off = off; f->nbi++; } }
                else if (pt->kind == K_STRUCT) { struct sdef* s = &m->st[pt->sidx]; for (int k = 0; k < s->nmem; k++) if (s->mem[k].builtin >= 1 && s->mem[k].builtin <= 5 && f->nbi < MAXPARAM * 2) { f->bi[f->nbi].kind = s->mem[k].builtin; f->bi[f->nbi].off = off + (s->mem[k].off >> 2); f->nbi++; } }
                else if (pb[i].builtin == 99 || pb[i].builtin < 0) m_fail(m, line, col, "compute entry parameters need a supported @builtin", f->pname[i]);
            } else if (at.stage >= 2) {
                if (pb[i].builtin == 99) m_fail(m, line, col, "unsupported @builtin", f->pname[i]);
                io_value(m, f->in, &f->nin, at.stage, 0, f->pty[i], off, pb[i].builtin, pb[i].loc, pb[i].interp, pb[i].samp, line, col, f->pname[i]);
            }
            off += w;
        }
        f->frame = off; f->maxframe = off;
        if (at.stage >= 2) {
            if (ra.builtin == 99) m_fail(m, line, col, "unsupported @builtin", g->name);
            if (f->ret != T_VOID) io_value(m, f->out, &f->nout, at.stage, 1, f->ret, 0, ra.builtin, ra.loc, ra.interp, ra.samp, line, col, g->name);
            if (at.stage == 2) { int pos = 0; for (int i = 0; i < f->nout; i++) if (f->out[i].builtin == 6) pos = 1; if (!pos) m_fail(m, line, col, "vertex shader must return @builtin(position)", g->name); }
        }
        skip_balanced(p, '{', '}'); break;
    }
    case GD_ASSERT: {
        p->pos++; struct ex* c = parse_expr(p, T_BOOL); expect_p(p, ';', "';' expected");
        if (!c->cnst || c->ty != T_BOOL) perr_ex(p, c, "const_assert needs a constant bool"); uint32_t w[4]; const_eval(m, c, w); if (!w[0]) perr_ex(p, c, "const_assert failed"); break;
    }
    }
    m->gd[gi].state = 2;
}

static void parse_fn_body(struct wg_mod* m, int fi) {
    struct fn* f = &m->fn[fi]; struct P q; memset(&q, 0, sizeof q); q.m = m; q.fi = fi; q.pos = f->tokbody; q.ret = f->ret; q.stage = f->stage;
    for (int i = 0; i < f->np; i++) {
        struct var v; memset(&v, 0, sizeof v); strcpy(v.name, f->pname[i]); v.ty = f->pty[i]; v.space = SP_FUNC; v.off = f->poff[i]; v.imm = 1; v.access = 1; scope_push_var(&q, &v);
    }
    f->frame = f->maxframe;
    f->body = parse_block(&q); f->bodydone = 1;
}

static int fn_chain(struct wg_mod* m, int fi, int depth, uint64_t* used) {
    if (depth > 24) m_fail(m, 0, 0, "recursion is not allowed in WGSL", m->fn[fi].name);
    struct fn* f = &m->fn[fi]; int best = 0; uint64_t u = f->used;
    for (int i = 0; i < f->ncalls; i++) { uint64_t cu = 0; int d = fn_chain(m, f->calls[i], depth + 1, &cu); u |= cu; if (d > best) best = d; }
    *used = u; return f->maxframe + best;
}

static void compile_all(struct wg_mod* m) {
    ty_init(m); lex(m);
    struct P q; memset(&q, 0, sizeof q); q.m = m; q.fi = -1; q.top = 1;
    /* Durchgang 1: Deklarationen registrieren */
    for (;;) {
        while (cur(&q)->t == TK_P && cur(&q)->p == ';') q.pos++;
        if (cur(&q)->t == TK_EOF) break;
        int start = q.pos; struct attrs at; parse_attrs_skip: ;
        while (is_p(&q, '@')) { q.pos++; q.pos++; if (is_p(&q, '(')) skip_balanced(&q, '(', ')'); }
        (void)at; struct tok* kt = cur(&q); int kind = -1;
        if (tok_is(kt, "struct")) kind = GD_STRUCT; else if (tok_is(kt, "alias")) kind = GD_ALIAS; else if (tok_is(kt, "const")) kind = GD_CONST; else if (tok_is(kt, "override")) kind = GD_OVERRIDE;
        else if (tok_is(kt, "var")) kind = GD_VAR; else if (tok_is(kt, "fn")) kind = GD_FN; else if (tok_is(kt, "const_assert")) kind = GD_ASSERT;
        else perr(&q, "declaration expected");
        GROW(m->gd, m->ngd, m->capgd, struct gdecl); struct gdecl* g = &m->gd[m->ngd++]; memset(g, 0, sizeof *g); g->kind = (uint8_t)kind; g->tok = start;
        q.pos++;
        if (kind == GD_VAR && is_p(&q, '<')) { while (!is_p(&q, '>') && cur(&q)->t != TK_EOF) q.pos++; q.pos++; }
        if (kind != GD_ASSERT) { if (cur(&q)->t != TK_ID) perr(&q, "name expected"); name_of(cur(&q), g->name); if (gfind(m, g->name) != m->ngd - 1) perr(&q, "duplicate declaration"); }
        if (kind == GD_FN) {
            GROW(m->fn, m->nfn, m->capfn, struct fn); memset(&m->fn[m->nfn], 0, sizeof(struct fn)); g->idx = m->nfn++;
            while (!is_p(&q, '{') && cur(&q)->t != TK_EOF) q.pos++; skip_balanced(&q, '{', '}');
        } else if (kind == GD_STRUCT) { while (!is_p(&q, '{') && cur(&q)->t != TK_EOF) q.pos++; skip_balanced(&q, '{', '}'); }
        else { int d = 0; while (cur(&q)->t != TK_EOF) { if (is_p(&q, '(') || is_p(&q, '[') || is_p(&q, '{')) d++; else if (is_p(&q, ')') || is_p(&q, ']') || is_p(&q, '}')) d--; else if (d == 0 && is_p(&q, ';')) break; q.pos++; } q.pos++; }
    }
    /* Durchgang 2: aufloesen */
    for (int i = 0; i < m->ngd; i++) gresolve(m, i);
    /* Durchgang 3: Funktionskoerper */
    for (int i = 0; i < m->nfn; i++) parse_fn_body(m, i);
    /* Eintrittspunkte */
    for (int i = 0; i < m->nfn; i++) {
        struct fn* f = &m->fn[i]; if (f->stage < 1) continue;
        if (m->nen >= MAXENT) m_fail(m, 0, 0, "too many entry points", 0);
        uint64_t used = 0; f->maxdepth = fn_chain(m, i, 0, &used);
        struct wg_entryinfo* e = &m->en[m->nen]; memset(e, 0, sizeof *e); strcpy(e->name, f->name); e->stage = f->stage; e->wx = f->wx; e->wy = f->wy; e->wz = f->wz; e->bindmask = used; m->enfn[m->nen++] = i;
    }
}

/* ───────── Auswertung ───────── */
struct lane {
    uint32_t *priv, *fp, *sp, *fend, *tp, *tbase, *tend, *rv;
    int flow, idx; uint32_t lid[3], gid[3], lidx; int disc;
};
struct lset { int n; uint8_t v[MAXLANE]; };
struct ctx {
    struct wg_mod* m; const struct wg_data* b; int nb;
    uint32_t* wg; struct lane* L; int nl; uint32_t wgid[3], nwg[3];
    long steps, maxsteps; int err; uint32_t* dummy; int dummyn;
    int wsx, wsy, wsz; int xd; int quad;
};
enum { ER_STEPS = 1, ER_STACK, ER_DEPTH, ER_RES };
#define TWC(C, t) ((C)->m->ty[t].size >> 2)
#define FL_BRK 1
#define FL_CNT 2
#define FL_RET 3

static void ev_tex(struct ctx* C, struct lane* L, const struct ex* e, uint32_t* dst);
static void ev_deriv(struct ctx* C, struct lane* L, const struct ex* e, uint32_t* dst);
static void ev_builtin(struct ctx* C, struct lane* L, const struct ex* e, uint32_t* dst);
static void ev_ctor(struct ctx* C, struct lane* L, const struct ex* e, uint32_t* dst);
static int rt_dummy;
static void ev(struct ctx* C, struct lane* L, const struct ex* e, uint32_t* dst);
static uint32_t* evp(struct ctx* C, struct lane* L, const struct ex* e);
static void exec(struct ctx* C, const struct stmt* s, struct lset* act);

static uint32_t* tmpalloc(struct ctx* C, struct lane* L, int words) {
    words = (words + 3) & ~3; if (words < 4) words = 4;
    if (L->tp + words > L->tend) { C->err = ER_STACK; return C->dummy; }
    uint32_t* p = L->tp; L->tp += words; return p;
}

static int32_t f2i_sat(float f) { if (f != f) return 0; if (f >= 2147483648.0f) return 2147483647; if (f <= -2147483648.0f) return (int32_t)0x80000000; return (int32_t)f; }
static uint32_t f2u_sat(float f) { if (f != f || f <= 0) return 0; if (f >= 4294967296.0f) return 0xFFFFFFFFu; return (uint32_t)f; }
static uint32_t conv(int from, int to, uint32_t w) {
    if (from == to) return w;
    switch (to) {
    case T_BOOL: return from == T_F32 ? (w2f(w) != 0.0f) : (w != 0);
    case T_I32: return from == T_F32 ? (uint32_t)f2i_sat(w2f(w)) : from == T_BOOL ? (w != 0) : w;
    case T_U32: return from == T_F32 ? f2u_sat(w2f(w)) : from == T_BOOL ? (w != 0) : w;
    case T_F32: return f2w(from == T_I32 ? (float)(int32_t)w : from == T_U32 ? (float)w : (w != 0 ? 1.0f : 0.0f));
    }
    return w;
}
static float f_trunc(float x) { if (x != x || x >= 8388608.0f || x <= -8388608.0f) return x; return (float)(int32_t)x; }
static float f_round(float x) {
    if (x != x || x >= 8388608.0f || x <= -8388608.0f) return x;
    float r = gm_floor(x + 0.5f); if (r - x == 0.5f && ((int32_t)r & 1)) r -= 1.0f; return r;
}

static uint32_t sbin(int op, int k, uint32_t a, uint32_t b) {
    if (k == T_F32) {
        float x = w2f(a), y = w2f(b);
        switch (op) {
        case '+': return f2w(x + y); case '-': return f2w(x - y); case '*': return f2w(x * y); case '/': return f2w(x / y);
        case '%': return f2w(x - y * f_trunc(x / y));
        case P_EQ: return x == y; case P_NE: return x != y; case '<': return x < y; case '>': return x > y; case P_LE: return x <= y; case P_GE: return x >= y;
        }
        return 0;
    }
    if (k == T_I32) {
        int32_t x = (int32_t)a, y = (int32_t)b;
        switch (op) {
        case '+': return a + b; case '-': return a - b; case '*': return a * b;
        case '/': if (y == 0) return a; if (x == (int32_t)0x80000000 && y == -1) return a; return (uint32_t)(x / y);
        case '%': if (y == 0) return 0; if (y == -1) return 0; return (uint32_t)(x % y);
        case '&': return a & b; case '|': return a | b; case '^': return a ^ b;
        case P_SHL: return a << (b & 31); case P_SHR: return (uint32_t)(x >> (b & 31));
        case P_EQ: return x == y; case P_NE: return x != y; case '<': return x < y; case '>': return x > y; case P_LE: return x <= y; case P_GE: return x >= y;
        }
        return 0;
    }
    if (k == T_U32) {
        switch (op) {
        case '+': return a + b; case '-': return a - b; case '*': return a * b; case '/': return b ? a / b : a; case '%': return b ? a % b : 0;
        case '&': return a & b; case '|': return a | b; case '^': return a ^ b; case P_SHL: return a << (b & 31); case P_SHR: return a >> (b & 31);
        case P_EQ: return a == b; case P_NE: return a != b; case '<': return a < b; case '>': return a > b; case P_LE: return a <= b; case P_GE: return a >= b;
        }
        return 0;
    }
    switch (op) { case '&': return a & b; case '|': return a | b; case P_EQ: return a == b; case P_NE: return a != b; }
    return 0;
}

static void bin_ev(struct ctx* C, const struct ex* e, const uint32_t* A, const uint32_t* B, uint32_t* dst) {
    struct wg_mod* m = C->m; const struct wty* ta = &m->ty[e->a->ty]; const struct wty* tb = &m->ty[e->b->ty]; int op = e->i0;
    if (ta->kind == K_MAT || tb->kind == K_MAT) {
        if (op == '*') {
            if (ta->kind == K_MAT && tb->kind == K_MAT) {
                int csa = ta->stride >> 2, csb = tb->stride >> 2, R = ta->m, K = ta->n, Cc = tb->n, csd = mat_cs(R);
                for (int c = 0; c < Cc; c++) for (int r = 0; r < R; r++) { float s = 0; for (int k = 0; k < K; k++) s += w2f(A[k * csa + r]) * w2f(B[c * csb + k]); dst[c * csd + r] = f2w(s); }
                return;
            }
            if (ta->kind == K_MAT && tb->kind == K_VEC) {
                int csa = ta->stride >> 2, R = ta->m, K = ta->n;
                for (int r = 0; r < R; r++) { float s = 0; for (int k = 0; k < K; k++) s += w2f(A[k * csa + r]) * w2f(B[k]); dst[r] = f2w(s); }
                return;
            }
            if (ta->kind == K_VEC && tb->kind == K_MAT) {
                int csb = tb->stride >> 2, R = tb->m, Cc = tb->n;
                for (int c = 0; c < Cc; c++) { float s = 0; for (int r = 0; r < R; r++) s += w2f(A[r]) * w2f(B[c * csb + r]); dst[c] = f2w(s); }
                return;
            }
            const struct wty* mt = ta->kind == K_MAT ? ta : tb; const uint32_t* M = ta->kind == K_MAT ? A : B; const uint32_t* S = ta->kind == K_MAT ? B : A;
            int cs = mt->stride >> 2; float s = w2f(S[0]);
            for (int c = 0; c < mt->n; c++) for (int r = 0; r < mt->m; r++) dst[c * cs + r] = f2w(w2f(M[c * cs + r]) * s);
            return;
        }
        int cs = ta->stride >> 2;
        for (int c = 0; c < ta->n; c++) for (int r = 0; r < ta->m; r++) dst[c * cs + r] = sbin(op, T_F32, A[c * cs + r], B[c * cs + r]);
        return;
    }
    int n = ta->kind == K_VEC ? ta->n : (tb->kind == K_VEC ? tb->n : 1);
    int sk = ty_scalar_of(m, e->a->ty); int sa = ta->kind == K_VEC, sbv = tb->kind == K_VEC;
    for (int i = 0; i < n; i++) dst[i] = sbin(op, sk, A[sa ? i : 0], B[sbv ? i : 0]);
}

static uint32_t rt_len(struct ctx* C, const struct ex* e) {
    const struct wty* t = &C->m->ty[e->ty]; if (t->kind != K_ARR || t->n) return 0;
    const struct ex* v = e; unsigned off = 0;
    if (e->op == E_MEMBER) { v = e->a; off = (unsigned)e->i0 * 4; }
    if (v->op != E_VAR || (v->i0 != SP_STOR && v->i0 != SP_UNI)) return 0;
    unsigned sz = C->b[v->k[0]].size; if (sz <= off) return 0;
    return (sz - off) / (unsigned)t->stride;
}

static inline uint32_t evs(struct ctx* C, struct lane* L, const struct ex* e) {
    if (e->op == E_LIT) return e->k[0];
    if (e->op == E_VAR && C->m->ty[e->ty].size == 4) {
        switch (e->i0) { case SP_FUNC: return L->fp[e->i1]; case SP_PRIV: return L->priv[e->i1]; case SP_WG: return C->wg[e->i1]; case SP_HANDLE: return e->k[0]; default: return ((uint32_t*)C->b[e->k[0]].data)[e->i1 ? 0 : 0]; }
    }
    uint32_t v = 0; ev(C, L, e, &v); return v;
}
static uint32_t* evp(struct ctx* C, struct lane* L, const struct ex* e) {
    switch (e->op) {
    case E_VAR:
        switch (e->i0) {
        case SP_FUNC: return L->fp + e->i1; case SP_PRIV: return L->priv + e->i1; case SP_WG: return C->wg + e->i1;
        case SP_HANDLE: { uint32_t* t = tmpalloc(C, L, 4); t[0] = e->k[0]; return t; }
        default: return (uint32_t*)C->b[e->k[0]].data;
        }
    case E_CONSTV: return e->w;
    case E_DEREF: {
        uint32_t* sv = L->tp; uint32_t* t = tmpalloc(C, L, 2); ev(C, L, e->a, t); uintptr_t pp; memcpy(&pp, t, sizeof pp); L->tp = sv;
        if (!pp) { C->err = ER_STACK; return C->dummy; } return (uint32_t*)pp;
    }
    case E_MEMBER: return evp(C, L, e->a) + e->i0;
    case E_SWZ: if (e->nsw == 1) return evp(C, L, e->a) + e->sw[0]; break;
    case E_IDX: {
        uint32_t* bp = evp(C, L, e->a); uint32_t iw = evs(C, L, e->b);
        int64_t idx = e->b->ty == T_I32 ? (int32_t)iw : (int64_t)iw;
        int64_t cnt = e->i1; if (!cnt) { cnt = 0; if (e->k[1] != 0xFFFFFFFFu) { unsigned sz = C->b[e->k[0]].size; if (sz > e->k[1]) cnt = (sz - e->k[1]) / ((unsigned)e->i0 * 4u); } }
        if (cnt <= 0) return C->dummy;
        if (idx < 0) idx = 0; if (idx >= cnt) idx = cnt - 1;
        return bp + idx * e->i0;
    }
    }
    uint32_t* t = tmpalloc(C, L, TWC(C, e->ty)); ev(C, L, e, t); return t;
}

static void call_user(struct ctx* C, struct lane* L, const struct ex* e, uint32_t* dst);

static void ev(struct ctx* C, struct lane* L, const struct ex* e, uint32_t* dst) {
    struct wg_mod* m = C->m;
    switch (e->op) {
    case E_LIT: dst[0] = e->k[0]; return;
    case E_CONSTV: memcpy(dst, e->w, (size_t)m->ty[e->ty].size); return;
    case E_VAR: {
        if (e->i0 == SP_HANDLE) { dst[0] = e->k[0]; return; }
        uint32_t* p; switch (e->i0) { case SP_FUNC: p = L->fp + e->i1; break; case SP_PRIV: p = L->priv + e->i1; break; case SP_WG: p = C->wg + e->i1; break; default: p = (uint32_t*)C->b[e->k[0]].data; }
        int sz = m->ty[e->ty].size; if (sz == 4) dst[0] = p[0]; else memcpy(dst, p, (size_t)sz); return;
    }
    case E_IDX: case E_MEMBER: case E_DEREF: { uint32_t* sv = L->tp; uint32_t* p = evp(C, L, e); int sz = m->ty[e->ty].size; if (sz == 4) dst[0] = p[0]; else memcpy(dst, p, (size_t)sz); L->tp = sv; return; }
    case E_SWZ: {
        uint32_t* sv = L->tp; uint32_t* p = evp(C, L, e->a);
        for (int i = 0; i < e->nsw; i++) dst[i] = p[e->sw[i]];
        L->tp = sv; return;
    }
    case E_UN: {
        if (e->nsw) { uint32_t v = evs(C, L, e->a); int sk = e->sw[0]; dst[0] = e->i0 == '-' ? (sk == T_F32 ? (v ^ 0x80000000u) : (0u - v)) : e->i0 == '!' ? !v : ~v; return; }
        uint32_t* sv = L->tp; int n = tw(m, e->ty); uint32_t* a = tmpalloc(C, L, n); ev(C, L, e->a, a);
        const struct wty* t = &m->ty[e->ty];
        if (t->kind == K_MAT) { int cs = t->stride >> 2; for (int c = 0; c < t->n; c++) for (int r = 0; r < t->m; r++) dst[c * cs + r] = a[c * cs + r] ^ 0x80000000u; }
        else {
            int sk = ty_scalar_of(m, e->ty); int cnt = t->kind == K_VEC ? t->n : 1;
            for (int i = 0; i < cnt; i++) {
                uint32_t v = a[i];
                if (e->i0 == '-') dst[i] = sk == T_F32 ? (v ^ 0x80000000u) : (0u - v);
                else if (e->i0 == '!') dst[i] = !v; else dst[i] = ~v;
            }
        }
        L->tp = sv; return;
    }
    case E_BIN: {
        if (e->nsw) { uint32_t a = evs(C, L, e->a), b = evs(C, L, e->b); dst[0] = sbin(e->i0, e->sw[0], a, b); return; }
        uint32_t* sv = L->tp; uint32_t* a = tmpalloc(C, L, tw(m, e->a->ty)); uint32_t* b = tmpalloc(C, L, tw(m, e->b->ty));
        ev(C, L, e->a, a); ev(C, L, e->b, b); bin_ev(C, e, a, b, dst); L->tp = sv; return;
    }
    case E_LAND: { uint32_t t[4]; ev(C, L, e->a, t); if (!t[0]) { dst[0] = 0; return; } ev(C, L, e->b, t); dst[0] = t[0]; return; }
    case E_LOR: { uint32_t t[4]; ev(C, L, e->a, t); if (t[0]) { dst[0] = 1; return; } ev(C, L, e->b, t); dst[0] = t[0]; return; }
    case E_ADDR: { uint32_t* sv = L->tp; uint32_t* p = evp(C, L, e->a); uintptr_t pp = (uintptr_t)p; memcpy(dst, &pp, sizeof pp); L->tp = sv; return; }
    case E_CALLU: call_user(C, L, e, dst); return;
    case E_CALLB: ev_builtin(C, L, e, dst); return;
    case E_CTOR: ev_ctor(C, L, e, dst); return;
    }
}

static void ev_ctor(struct ctx* C, struct lane* L, const struct ex* e, uint32_t* dst) {
    struct wg_mod* m = C->m; const struct wty* t = &m->ty[e->ty]; int na = e->na; uint32_t* sv = L->tp;
    if (na == 0) { memset(dst, 0, (size_t)t->size); return; }
    if (is_scalar(e->ty)) { uint32_t a[4]; ev(C, L, e->args[0], a); dst[0] = conv(e->args[0]->ty, e->ty, a[0]); return; }
    if (t->kind == K_VEC) {
        uint32_t comp[4]; int k = 0; int el = t->el;
        for (int i = 0; i < na && k < 4; i++) {
            const struct ex* a = e->args[i]; uint32_t v[4]; ev(C, L, a, v); int ak = ty_scalar_of(m, a->ty); int an = sh_n(m, a->ty);
            for (int j = 0; j < an && k < 4; j++) comp[k++] = conv(ak, el, v[j]);
        }
        if (k == 1) for (int i = 0; i < t->n; i++) dst[i] = comp[0]; else for (int i = 0; i < t->n; i++) dst[i] = comp[i];
        return;
    }
    if (t->kind == K_MAT) {
        int cs = t->stride >> 2;
        if (m->ty[e->args[0]->ty].kind == K_VEC) { for (int c = 0; c < t->n; c++) { uint32_t v[4]; ev(C, L, e->args[c], v); for (int r = 0; r < t->m; r++) dst[c * cs + r] = v[r]; } }
        else { for (int c = 0; c < t->n; c++) for (int r = 0; r < t->m; r++) { uint32_t v[4]; ev(C, L, e->args[c * t->m + r], v); dst[c * cs + r] = v[0]; } }
        return;
    }
    if (t->kind == K_ARR) {
        int st = t->stride >> 2, esz = m->ty[t->el].size; memset(dst, 0, (size_t)t->size);
        for (int i = 0; i < na; i++) { uint32_t* s2 = L->tp; uint32_t* v = tmpalloc(C, L, esz >> 2); ev(C, L, e->args[i], v); memcpy(dst + i * st, v, (size_t)esz); L->tp = s2; }
        L->tp = sv; return;
    }
    if (t->kind == K_STRUCT) {
        struct sdef* s = &m->st[t->sidx]; memset(dst, 0, (size_t)t->size);
        for (int i = 0; i < na; i++) { uint32_t* s2 = L->tp; int msz = m->ty[s->mem[i].ty].size; uint32_t* v = tmpalloc(C, L, msz >> 2); ev(C, L, e->args[i], v); memcpy(dst + (s->mem[i].off >> 2), v, (size_t)msz); L->tp = s2; }
        return;
    }
}

static void call_user(struct ctx* C, struct lane* L, const struct ex* e, uint32_t* dst) {
    struct wg_mod* m = C->m; struct fn* f = &m->fn[e->i0];
    uint32_t* sv_tp = L->tp; uint32_t* sv_fp = L->fp; uint32_t* sv_sp = L->sp; uint32_t* sv_rv = L->rv;
    uint32_t* nfp = L->sp;
    if (nfp + f->maxframe > L->fend) { C->err = ER_DEPTH; return; }
    uint32_t* rbuf = tmpalloc(C, L, tw(m, f->ret) + 1);
    L->sp = nfp + f->maxframe;
    for (int i = 0; i < e->na; i++) ev(C, L, e->args[i], nfp + f->poff[i]);
    if (C->err) { L->sp = sv_sp; L->tp = sv_tp; return; }
    L->fp = nfp; L->rv = rbuf;
    struct lset one; one.n = 1; one.v[0] = (uint8_t)L->idx; L->flow = 0;
    exec(C, f->body, &one);
    L->flow = 0; L->fp = sv_fp; L->sp = sv_sp; L->rv = sv_rv;
    if (f->ret != T_VOID) memcpy(dst, rbuf, (size_t)m->ty[f->ret].size);
    L->tp = sv_tp;
}

/* ───────── Anweisungen ───────── */
static void compact(struct ctx* C, struct lset* a) { int k = 0; for (int i = 0; i < a->n; i++) if (C->L[a->v[i]].flow == 0) a->v[k++] = a->v[i]; a->n = k; }
/* nach einem Schleifenkoerper: break -> Lane verlassen, continue -> weiter, return -> Lane verlassen (Fluss bleibt) */
static void loop_flows(struct ctx* C, struct lset* m) {
    int k = 0;
    for (int i = 0; i < m->n; i++) {
        struct lane* L = &C->L[m->v[i]];
        if (L->flow == FL_BRK) { L->flow = 0; continue; }
        if (L->flow == FL_CNT) L->flow = 0;
        if (L->flow == FL_RET) continue;
        m->v[k++] = m->v[i];
    }
    m->n = k;
}
static void filter_cond(struct ctx* C, const struct ex* cond, struct lset* m) {
    int k = 0;
    for (int i = 0; i < m->n; i++) {
        struct lane* L = &C->L[m->v[i]]; uint32_t* sv = L->tp; uint32_t t[4]; ev(C, L, cond, t); L->tp = sv;
        if (t[0]) m->v[k++] = m->v[i];
    }
    m->n = k;
}

#define NOINL __attribute__((noinline))
static NOINL void x_if(struct ctx* C, const struct stmt* s, struct lset* act) {
    struct lset th, el; th.n = 0; el.n = 0;
    for (int i = 0; i < act->n; i++) {
        struct lane* L = &C->L[act->v[i]]; uint32_t* sv = L->tp; uint32_t t = evs(C, L, s->e); L->tp = sv;
        if (t) th.v[th.n++] = act->v[i]; else el.v[el.n++] = act->v[i];
    }
    if (th.n) exec(C, s->s1, &th);
    if (el.n && s->s2) exec(C, s->s2, &el);
}
static NOINL void x_loop(struct ctx* C, const struct stmt* s, struct lset* act) {
    struct lset mm = *act;
    for (;;) {
        { struct lset it = mm; exec(C, s->s1, &it); }
        if (C->err) return;
        loop_flows(C, &mm); if (!mm.n) break;
        if (s->s2) { struct lset ct = mm; exec(C, s->s2, &ct); if (C->err) return; }
        if (s->e) {
            int k = 0;
            for (int i = 0; i < mm.n; i++) { struct lane* L = &C->L[mm.v[i]]; uint32_t* sv = L->tp; uint32_t t = evs(C, L, s->e); L->tp = sv; if (!t) mm.v[k++] = mm.v[i]; }
            mm.n = k;
        }
        compact(C, &mm); if (!mm.n) break;
        C->steps += 4; if (C->steps > C->maxsteps) { C->err = ER_STEPS; return; }
    }
}
static NOINL void x_for(struct ctx* C, const struct stmt* s, struct lset* act) {
    struct lset mm = *act;
    if (s->op == S_FOR && s->s3) { exec(C, s->s3, &mm); if (C->err) return; compact(C, &mm); }
    for (;;) {
        if (s->e) filter_cond(C, s->e, &mm);
        if (!mm.n || C->err) break;
        { struct lset it = mm; exec(C, s->s1, &it); }
        if (C->err) return;
        loop_flows(C, &mm); if (!mm.n) break;
        if (s->op == S_FOR && s->s2) { struct lset u = mm; exec(C, s->s2, &u); if (C->err) return; compact(C, &mm); if (!mm.n) break; }
        C->steps += 4; if (C->steps > C->maxsteps) { C->err = ER_STEPS; return; }
    }
}
static NOINL void x_switch(struct ctx* C, const struct stmt* s, struct lset* act) {
    uint8_t ch[MAXLANE]; const struct stmt* cases[64]; int ci = 0;
    for (const struct stmt* c = s->s1; c && ci < 64; c = c->next) cases[ci++] = c;
    int defi = 0; for (int k = 0; k < ci; k++) if (cases[k]->isdef) defi = k;
    for (int i = 0; i < act->n; i++) {
        struct lane* L = &C->L[act->v[i]]; uint32_t* sv = L->tp; uint32_t t = evs(C, L, s->e); L->tp = sv;
        int pick = defi; for (int k = 0; k < ci; k++) for (int j = 0; j < cases[k]->nsel; j++) if (cases[k]->selv[j] == t) pick = k;
        ch[i] = (uint8_t)pick;
    }
    for (int k = 0; k < ci; k++) {
        struct lset g; g.n = 0; for (int i = 0; i < act->n; i++) if (ch[i] == k) g.v[g.n++] = act->v[i];
        if (!g.n) continue;
        { struct lset g2 = g; exec(C, cases[k]->s1, &g2); }
        for (int i = 0; i < g.n; i++) { struct lane* L = &C->L[g.v[i]]; if (L->flow == FL_BRK) L->flow = 0; }
    }
}
static void exec_in(struct ctx* C, const struct stmt* s, struct lset* act) {
    compact(C, act); if (!act->n) return;
    C->steps += act->n; if (C->steps > C->maxsteps) { C->err = ER_STEPS; return; }
    struct wg_mod* m = C->m;
    switch (s->op) {
    case S_NOP: return;
    case S_BLOCK: for (const struct stmt* c = s->s1; c; c = c->next) { exec(C, c, act); if (!act->n || C->err) break; } return;
    case S_VAR:
        for (int i = 0; i < act->n; i++) {
            struct lane* L = &C->L[act->v[i]]; uint32_t* sv = L->tp; uint32_t* d = L->fp + s->off;
            if (s->e) ev(C, L, s->e, d); else memset(d, 0, (size_t)m->ty[s->ty].size);
            L->tp = sv;
        }
        return;
    case S_ASSIGN:
        for (int i = 0; i < act->n; i++) {
            struct lane* L = &C->L[act->v[i]]; uint32_t* sv = L->tp; int sz = m->ty[s->e->ty].size;
            if (sz == 4) { uint32_t v = evs(C, L, s->e2); uint32_t* d = evp(C, L, s->e); if (!C->err) d[0] = v; L->tp = sv; continue; }
            uint32_t* t = tmpalloc(C, L, sz >> 2); ev(C, L, s->e2, t); uint32_t* d = evp(C, L, s->e); if (!C->err) memcpy(d, t, (size_t)sz);
            L->tp = sv;
        }
        return;
    case S_CALL:
        for (int i = 0; i < act->n; i++) {
            struct lane* L = &C->L[act->v[i]]; uint32_t* sv = L->tp; uint32_t* t = tmpalloc(C, L, tw(m, s->e->ty) + 1); ev(C, L, s->e, t); L->tp = sv;
        }
        return;
    case S_RET:
        for (int i = 0; i < act->n; i++) { struct lane* L = &C->L[act->v[i]]; if (s->e) { uint32_t* sv = L->tp; ev(C, L, s->e, L->rv); L->tp = sv; } L->flow = FL_RET; }
        return;
    case S_DISCARD: for (int i = 0; i < act->n; i++) { C->L[act->v[i]].disc = 1; C->L[act->v[i]].flow = FL_RET; } return;
    case S_BREAK: for (int i = 0; i < act->n; i++) C->L[act->v[i]].flow = FL_BRK; return;
    case S_CONT: for (int i = 0; i < act->n; i++) C->L[act->v[i]].flow = FL_CNT; return;
    case S_IF: x_if(C, s, act); return;
    case S_LOOP: x_loop(C, s, act); return;
    case S_FOR: case S_WHILE: x_for(C, s, act); return;
    case S_SWITCH: x_switch(C, s, act); return;
    }
}
static void exec(struct ctx* C, const struct stmt* s, struct lset* act) {
    if (C->err) return;
    if (C->xd >= 56) { C->err = ER_DEPTH; return; }
    C->xd++; exec_in(C, s, act); C->xd--;
}

/* ───────── Builtins ───────── */
static uint16_t f2h(float f) {
    uint32_t x = f2w(f); uint32_t s = (x >> 16) & 0x8000; int32_t e = (int32_t)((x >> 23) & 0xFF) - 127 + 15; uint32_t mant = x & 0x7FFFFF;
    if (((x >> 23) & 0xFF) == 0xFF) return (uint16_t)(s | 0x7C00 | (mant ? 0x200 : 0));
    if (e >= 31) return (uint16_t)(s | 0x7C00);
    if (e <= 0) {
        if (e < -10) return (uint16_t)s;
        mant |= 0x800000; int sh = 14 - e; uint32_t r = mant >> sh; uint32_t rem = mant & ((1u << sh) - 1), half = 1u << (sh - 1);
        if (rem > half || (rem == half && (r & 1))) r++;
        return (uint16_t)(s | r);
    }
    uint32_t r = ((uint32_t)e << 10) | (mant >> 13); uint32_t rem = mant & 0x1FFF;
    if (rem > 0x1000 || (rem == 0x1000 && (r & 1))) r++;
    return (uint16_t)(s | r);
}
static float h2f(uint16_t h) {
    uint32_t s = (uint32_t)(h & 0x8000) << 16, e = (h >> 10) & 0x1F, m = h & 0x3FF, x;
    if (e == 0) { if (!m) x = s; else { int sh = 0; while (!(m & 0x400)) { m <<= 1; sh++; } m &= 0x3FF; x = s | ((uint32_t)(127 - 15 - sh + 1) << 23) | (m << 13); } }
    else if (e == 31) x = s | 0x7F800000 | (m << 13);
    else x = s | ((e + 127 - 15) << 23) | (m << 13);
    return w2f(x);
}
static float fclamp(float x, float lo, float hi) { float r = x < lo ? lo : x; return r > hi ? hi : r; }
static float fsqrt(float x) { return gm_sqrt(x); }
static uint32_t popc(uint32_t x) { x = x - ((x >> 1) & 0x55555555u); x = (x & 0x33333333u) + ((x >> 2) & 0x33333333u); x = (x + (x >> 4)) & 0x0F0F0F0Fu; return (x * 0x01010101u) >> 24; }
static uint32_t clz32(uint32_t x) { if (!x) return 32; uint32_t n = 0; while (!(x & 0x80000000u)) { x <<= 1; n++; } return n; }
static uint32_t ctz32(uint32_t x) { if (!x) return 32; uint32_t n = 0; while (!(x & 1)) { x >>= 1; n++; } return n; }
static uint32_t rev32(uint32_t x) { uint32_t r = 0; for (int i = 0; i < 32; i++) { r = (r << 1) | (x & 1); x >>= 1; } return r; }

static float det_f(const uint32_t* M, int n, int cs) {
#define MM(c, r) w2f(M[(c) * cs + (r)])
    if (n == 2) return MM(0, 0) * MM(1, 1) - MM(1, 0) * MM(0, 1);
    if (n == 3) return MM(0, 0) * (MM(1, 1) * MM(2, 2) - MM(2, 1) * MM(1, 2)) - MM(1, 0) * (MM(0, 1) * MM(2, 2) - MM(2, 1) * MM(0, 2)) + MM(2, 0) * (MM(0, 1) * MM(1, 2) - MM(1, 1) * MM(0, 2));
    float d = 0;
    for (int c = 0; c < 4; c++) {
        float sub[9]; int k = 0;
        for (int cc = 0; cc < 4; cc++) { if (cc == c) continue; for (int r = 1; r < 4; r++) sub[k++] = MM(cc, r); }
        /* sub: Spalten (3) mit Zeilen 1..3 */
        float a = sub[0], b = sub[1], cx = sub[2], dd = sub[3], ee = sub[4], f = sub[5], g = sub[6], h = sub[7], i = sub[8];
        float m3 = a * (ee * i - h * f) - dd * (b * i - h * cx) + g * (b * f - ee * cx);
        d += (c & 1 ? -1.0f : 1.0f) * MM(c, 0) * m3;
    }
    return d;
#undef MM
}

static void ev_builtin(struct ctx* C, struct lane* L, const struct ex* e, uint32_t* dst) {
    struct wg_mod* m = C->m; int id = e->i0, na = e->na; uint32_t* sv = L->tp; uint32_t* A[4] = { 0, 0, 0, 0 };
    if (id >= B_TEXDIM && id <= B_FWIDTHF) { if (id >= B_DPDX) ev_deriv(C, L, e, dst); else ev_tex(C, L, e, dst); L->tp = sv; return; }
    if (id == B_ARRAYLENGTH) { dst[0] = rt_len(C, e->args[0]->a); return; }
    if (id == B_BARRIER) return;
    for (int i = 0; i < na; i++) { A[i] = tmpalloc(C, L, tw(m, e->args[i]->ty) + 1); ev(C, L, e->args[i], A[i]); }
    if (C->err) { L->tp = sv; return; }
    int n = sh_n(m, e->ty); int k0 = ty_scalar_of(m, e->args[0]->ty); const struct wty* t0 = &m->ty[e->args[0]->ty];
#define MAPF(EXPR) for (int i = 0; i < n; i++) { float x = w2f(A[0][i]); dst[i] = f2w(EXPR); } break
#define MAP2F(EXPR) for (int i = 0; i < n; i++) { float x = w2f(A[0][i]), y = w2f(A[1][i]); dst[i] = f2w(EXPR); } break
    switch (id) {
    case B_SIN: MAPF(gm_sin(x)); case B_COS: MAPF(gm_cos(x)); case B_TAN: MAPF(gm_tan(x)); case B_ASIN: MAPF(gm_asin(x)); case B_ACOS: MAPF(gm_acos(x)); case B_ATAN: MAPF(gm_atan(x));
    case B_SINH: MAPF(gm_sinh(x)); case B_COSH: MAPF(gm_cosh(x)); case B_TANH: MAPF(gm_tanh(x)); case B_ASINH: MAPF(gm_asinh(x)); case B_ACOSH: MAPF(gm_acosh(x)); case B_ATANH: MAPF(gm_atanh(x));
    case B_SQRT: MAPF(fsqrt(x)); case B_INVSQRT: MAPF(1.0f / fsqrt(x)); case B_EXP: MAPF(gm_exp(x)); case B_EXP2: MAPF(gm_exp2(x)); case B_LOG: MAPF(gm_log(x)); case B_LOG2: MAPF(gm_log2(x));
    case B_FLOOR: MAPF(gm_floor(x)); case B_CEIL: MAPF(gm_ceil(x)); case B_ROUND: MAPF(f_round(x)); case B_TRUNC: MAPF(f_trunc(x)); case B_FRACT: MAPF(x - gm_floor(x));
    case B_SATURATE: MAPF(fclamp(x, 0.0f, 1.0f)); case B_DEGREES: MAPF(x * 57.295779513082320876798f); case B_RADIANS: MAPF(x * 0.017453292519943295769f);
    case B_POW: MAP2F(gm_pow(x, y)); case B_ATAN2: MAP2F(gm_atan2(x, y)); case B_STEP: MAP2F(y < x ? 0.0f : 1.0f);
    case B_MODF: { float x = w2f(A[0][0]); float wh = f_trunc(x); dst[0] = f2w(x - wh); dst[1] = f2w(wh); break; }
    case B_FREXP: {
        float x = w2f(A[0][0]); uint32_t b = A[0][0]; int adj = 0; uint32_t ex = (b >> 23) & 255u;
        if ((b & 0x7FFFFFFFu) == 0 || ex == 255u) { dst[0] = b; dst[1] = 0; break; }
        if (ex == 0) { x *= 8388608.0f; b = f2w(x); adj = -23; ex = (b >> 23) & 255u; }
        dst[0] = (b & 0x807FFFFFu) | (126u << 23); dst[1] = (uint32_t)((int32_t)ex - 126 + adj); break;
    }
    case B_LDEXP: dst[0] = f2w(w2f(A[0][0]) * gm_exp2((float)(int32_t)A[1][0])); break;
    case B_ABS:
        for (int i = 0; i < n; i++) { uint32_t v = A[0][i]; dst[i] = k0 == T_F32 ? (v & 0x7FFFFFFFu) : k0 == T_I32 ? ((int32_t)v < 0 ? 0u - v : v) : v; } break;
    case B_SIGN:
        for (int i = 0; i < n; i++) { uint32_t v = A[0][i]; if (k0 == T_F32) { float x = w2f(v); dst[i] = f2w(x > 0 ? 1.0f : x < 0 ? -1.0f : 0.0f); } else dst[i] = (int32_t)v > 0 ? 1u : (int32_t)v < 0 ? 0xFFFFFFFFu : 0u; } break;
    case B_MIN: case B_MAX: {
        int mx = id == B_MAX;
        for (int i = 0; i < n; i++) {
            uint32_t a = A[0][i], b = A[1][i]; int lt;
            if (k0 == T_F32) lt = w2f(a) < w2f(b); else if (k0 == T_I32) lt = (int32_t)a < (int32_t)b; else lt = a < b;
            dst[i] = mx ? (lt ? b : a) : (lt ? a : b);
        }
        break;
    }
    case B_CLAMP:
        for (int i = 0; i < n; i++) {
            uint32_t x = A[0][i], lo = A[1][i], hi = A[2][i];
            if (k0 == T_F32) { float r = fclamp(w2f(x), w2f(lo), w2f(hi)); dst[i] = f2w(r); }
            else if (k0 == T_I32) { int32_t r = (int32_t)x; if (r < (int32_t)lo) r = (int32_t)lo; if (r > (int32_t)hi) r = (int32_t)hi; dst[i] = (uint32_t)r; }
            else { uint32_t r = x; if (r < lo) r = lo; if (r > hi) r = hi; dst[i] = r; }
        }
        break;
    case B_MIX: { int ts = m->ty[e->args[2]->ty].kind != K_VEC; for (int i = 0; i < n; i++) { float x = w2f(A[0][i]), y = w2f(A[1][i]), t = w2f(A[2][ts ? 0 : i]); dst[i] = f2w(x * (1.0f - t) + y * t); } break; }
    case B_FMA: for (int i = 0; i < n; i++) dst[i] = f2w(w2f(A[0][i]) * w2f(A[1][i]) + w2f(A[2][i])); break;
    case B_SMOOTHSTEP: for (int i = 0; i < n; i++) { float e0 = w2f(A[0][i]), e1 = w2f(A[1][i]), x = w2f(A[2][i]); float t = fclamp((x - e0) / (e1 - e0), 0.0f, 1.0f); dst[i] = f2w(t * t * (3.0f - 2.0f * t)); } break;
    case B_DOT: {
        int c = t0->kind == K_VEC ? t0->n : 1;
        if (k0 == T_F32) { float s = 0; for (int i = 0; i < c; i++) s += w2f(A[0][i]) * w2f(A[1][i]); dst[0] = f2w(s); }
        else { uint32_t s = 0; for (int i = 0; i < c; i++) s += A[0][i] * A[1][i]; dst[0] = s; }
        break;
    }
    case B_CROSS: {
        float a0 = w2f(A[0][0]), a1 = w2f(A[0][1]), a2 = w2f(A[0][2]), b0 = w2f(A[1][0]), b1 = w2f(A[1][1]), b2 = w2f(A[1][2]);
        dst[0] = f2w(a1 * b2 - a2 * b1); dst[1] = f2w(a2 * b0 - a0 * b2); dst[2] = f2w(a0 * b1 - a1 * b0); break;
    }
    case B_LENGTH: case B_DISTANCE: {
        int c = t0->kind == K_VEC ? t0->n : 1; float s = 0;
        for (int i = 0; i < c; i++) { float d = w2f(A[0][i]); if (id == B_DISTANCE) d -= w2f(A[1][i]); s += d * d; }
        dst[0] = f2w(fsqrt(s)); break;
    }
    case B_NORMALIZE: { int c = t0->n; float s = 0; for (int i = 0; i < c; i++) { float d = w2f(A[0][i]); s += d * d; } float inv = 1.0f / fsqrt(s); for (int i = 0; i < c; i++) dst[i] = f2w(w2f(A[0][i]) * inv); break; }
    case B_REFLECT: { int c = t0->n; float d = 0; for (int i = 0; i < c; i++) d += w2f(A[0][i]) * w2f(A[1][i]); for (int i = 0; i < c; i++) dst[i] = f2w(w2f(A[0][i]) - 2.0f * d * w2f(A[1][i])); break; }
    case B_REFRACT: {
        int c = t0->n; float d = 0; float eta = w2f(A[2][0]); for (int i = 0; i < c; i++) d += w2f(A[0][i]) * w2f(A[1][i]);
        float k = 1.0f - eta * eta * (1.0f - d * d);
        if (k < 0) for (int i = 0; i < c; i++) dst[i] = 0; else for (int i = 0; i < c; i++) dst[i] = f2w(eta * w2f(A[0][i]) - (eta * d + fsqrt(k)) * w2f(A[1][i]));
        break;
    }
    case B_FACEFORWARD: { int c = t0->n; float d = 0; for (int i = 0; i < c; i++) d += w2f(A[1][i]) * w2f(A[2][i]); for (int i = 0; i < c; i++) dst[i] = d < 0 ? A[0][i] : (A[0][i] ^ 0x80000000u); break; }
    case B_TRANSPOSE: {
        int csa = t0->stride >> 2, csd = mat_cs(t0->n);
        for (int c = 0; c < t0->n; c++) for (int r = 0; r < t0->m; r++) dst[r * csd + c] = A[0][c * csa + r];
        break;
    }
    case B_DETERMINANT: dst[0] = f2w(det_f(A[0], t0->n, t0->stride >> 2)); break;
    case B_CLZ: for (int i = 0; i < n; i++) dst[i] = clz32(A[0][i]); break;
    case B_CTZ: for (int i = 0; i < n; i++) dst[i] = ctz32(A[0][i]); break;
    case B_COUNTONE: for (int i = 0; i < n; i++) dst[i] = popc(A[0][i]); break;
    case B_REVERSEBITS: for (int i = 0; i < n; i++) dst[i] = rev32(A[0][i]); break;
    case B_FIRSTLEAD: for (int i = 0; i < n; i++) { uint32_t v = A[0][i]; if (k0 == T_I32 && (int32_t)v < 0) v = ~v; dst[i] = v ? 31u - clz32(v) : (k0 == T_I32 ? 0xFFFFFFFFu : 0xFFFFFFFFu); } break;
    case B_FIRSTTRAIL: for (int i = 0; i < n; i++) { uint32_t v = A[0][i]; dst[i] = v ? ctz32(v) : 0xFFFFFFFFu; } break;
    case B_EXTRACTBITS:
        for (int i = 0; i < n; i++) {
            uint32_t v = A[0][i], o = A[1][0], c = A[2][0]; if (o > 32) o = 32; if (c > 32 - o) c = 32 - o;
            if (!c) { dst[i] = 0; continue; }
            uint32_t r = (v >> o) & (c >= 32 ? 0xFFFFFFFFu : ((1u << c) - 1));
            if (k0 == T_I32 && c < 32 && (r & (1u << (c - 1)))) r |= ~((1u << c) - 1);
            dst[i] = r;
        }
        break;
    case B_INSERTBITS:
        for (int i = 0; i < n; i++) {
            uint32_t v = A[0][i], nb = A[1][i], o = A[2][0], c = A[3][0]; if (o > 32) o = 32; if (c > 32 - o) c = 32 - o;
            uint32_t mask = c >= 32 ? 0xFFFFFFFFu : (((1u << c) - 1) << o); if (c == 0) mask = 0;
            dst[i] = (v & ~mask) | ((nb << o) & mask);
        }
        break;
    case B_ALL: { int c = t0->kind == K_VEC ? t0->n : 1; uint32_t r = 1; for (int i = 0; i < c; i++) r &= (A[0][i] != 0); dst[0] = r; break; }
    case B_ANY: { int c = t0->kind == K_VEC ? t0->n : 1; uint32_t r = 0; for (int i = 0; i < c; i++) r |= (A[0][i] != 0); dst[0] = r; break; }
    case B_SELECT: { int vc = m->ty[e->args[2]->ty].kind == K_VEC; for (int i = 0; i < n; i++) dst[i] = A[2][vc ? i : 0] ? A[1][i] : A[0][i]; break; }
    case B_BITCAST: { int w = m->ty[e->ty].size >> 2; for (int i = 0; i < w; i++) dst[i] = A[0][i]; break; }
    case B_BARRIER: break;
    case B_WGLOAD: { uintptr_t pp; memcpy(&pp, A[0], sizeof pp); memcpy(dst, (void*)pp, (size_t)m->ty[e->ty].size); break; }
    case B_PACK4X8S: case B_PACK4X8U: {
        uint32_t r = 0; for (int i = 0; i < 4; i++) { float x = w2f(A[0][i]); int32_t q = id == B_PACK4X8S ? (int32_t)f_round(fclamp(x, -1.0f, 1.0f) * 127.0f) : (int32_t)f_round(fclamp(x, 0.0f, 1.0f) * 255.0f); r |= ((uint32_t)q & 0xFF) << (8 * i); }
        dst[0] = r; break;
    }
    case B_PACK2X16S: case B_PACK2X16U: case B_PACK2X16F: {
        uint32_t r = 0; for (int i = 0; i < 2; i++) { float x = w2f(A[0][i]); uint32_t q;
            if (id == B_PACK2X16S) q = (uint32_t)(int32_t)f_round(fclamp(x, -1.0f, 1.0f) * 32767.0f) & 0xFFFF; else if (id == B_PACK2X16U) q = (uint32_t)f_round(fclamp(x, 0.0f, 1.0f) * 65535.0f) & 0xFFFF; else q = f2h(x);
            r |= q << (16 * i); }
        dst[0] = r; break;
    }
    case B_UNPACK4X8S: case B_UNPACK4X8U: for (int i = 0; i < 4; i++) { uint32_t b = (A[0][0] >> (8 * i)) & 0xFF; float f = id == B_UNPACK4X8S ? (float)(int8_t)b / 127.0f : (float)b / 255.0f; if (f < -1.0f) f = -1.0f; dst[i] = f2w(f); } break;
    case B_UNPACK2X16S: case B_UNPACK2X16U: case B_UNPACK2X16F:
        for (int i = 0; i < 2; i++) { uint32_t b = (A[0][0] >> (16 * i)) & 0xFFFF; float f = id == B_UNPACK2X16S ? (float)(int16_t)b / 32767.0f : id == B_UNPACK2X16U ? (float)b / 65535.0f : h2f((uint16_t)b); if (id == B_UNPACK2X16S && f < -1.0f) f = -1.0f; dst[i] = f2w(f); }
        break;
    case B_DOT4U: { uint32_t s = 0; for (int i = 0; i < 4; i++) s += ((A[0][0] >> (8 * i)) & 0xFF) * ((A[1][0] >> (8 * i)) & 0xFF); dst[0] = s; break; }
    case B_DOT4I: { int32_t s = 0; for (int i = 0; i < 4; i++) s += (int32_t)(int8_t)((A[0][0] >> (8 * i)) & 0xFF) * (int32_t)(int8_t)((A[1][0] >> (8 * i)) & 0xFF); dst[0] = (uint32_t)s; break; }
    default:
        if (id >= B_ATOMICLOAD && id <= B_ATOMICCMPXCHG) {
            uintptr_t pp; memcpy(&pp, A[0], sizeof pp); uint32_t* p = (uint32_t*)pp; if (!p) { C->err = ER_STACK; break; }
            int sk = m->ty[m->ty[e->args[0]->ty].el].el; uint32_t v = na > 1 ? A[1][0] : 0;
            switch (id) {
            case B_ATOMICLOAD: dst[0] = __atomic_load_n(p, __ATOMIC_RELAXED); break;
            case B_ATOMICSTORE: __atomic_store_n(p, v, __ATOMIC_RELAXED); break;
            case B_ATOMICADD: dst[0] = __atomic_fetch_add(p, v, __ATOMIC_RELAXED); break;
            case B_ATOMICSUB: dst[0] = __atomic_fetch_sub(p, v, __ATOMIC_RELAXED); break;
            case B_ATOMICAND: dst[0] = __atomic_fetch_and(p, v, __ATOMIC_RELAXED); break;
            case B_ATOMICOR: dst[0] = __atomic_fetch_or(p, v, __ATOMIC_RELAXED); break;
            case B_ATOMICXOR: dst[0] = __atomic_fetch_xor(p, v, __ATOMIC_RELAXED); break;
            case B_ATOMICXCHG: dst[0] = __atomic_exchange_n(p, v, __ATOMIC_RELAXED); break;
            case B_ATOMICMAX: case B_ATOMICMIN: {
                uint32_t old = __atomic_load_n(p, __ATOMIC_RELAXED);
                for (;;) {
                    int gt = sk == T_I32 ? (int32_t)v > (int32_t)old : v > old; uint32_t nv = (id == B_ATOMICMAX) ? (gt ? v : old) : (gt ? old : v);
                    if (nv == old || __atomic_compare_exchange_n(p, &old, nv, 0, __ATOMIC_RELAXED, __ATOMIC_RELAXED)) break;
                }
                dst[0] = old; break;
            }
            case B_ATOMICCMPXCHG: { uint32_t exp = A[1][0]; int ok = __atomic_compare_exchange_n(p, &exp, A[2][0], 0, __ATOMIC_RELAXED, __ATOMIC_RELAXED); dst[0] = exp; dst[1] = ok; break; }
            }
        }
        break;
    }
    L->tp = sv;
}

/* ───────── Konstantenauswertung beim Uebersetzen ───────── */
static void const_eval(struct wg_mod* m, const struct ex* e, uint32_t* out) {
    if (!m->tmpw) { m->tmpn = 16384; m->tmpw = (uint32_t*)ar_alloc(m, (size_t)m->tmpn * 4); }
    struct ctx C; memset(&C, 0, sizeof C); C.m = m; C.maxsteps = 4000000000L;
    struct lane L; memset(&L, 0, sizeof L);
    L.tbase = L.tp = m->tmpw + 64; L.tend = m->tmpw + m->tmpn; C.dummy = m->tmpw; C.dummyn = 64; C.L = &L; C.nl = 1;
    int n = tw(m, e->ty); if (n < 4) n = 4;
    uint32_t* t = (uint32_t*)ar_alloc(m, (size_t)n * 4);
    ev(&C, &L, e, t);
    if (C.err) m_fail(m, e->line, e->col, "constant expression could not be evaluated", 0);
    memcpy(out, t, (size_t)tw(m, e->ty) * 4 < 4 ? 4 : (size_t)tw(m, e->ty) * 4);
}

/* ───────── Einstieg / Ausfuehrung ───────── */
struct slot { struct ctx C; struct lane* L; uint32_t* mem; uint32_t* wg; uint32_t* dummy; volatile int used; };
struct djob {
    struct wg_mod* m; int fi; const struct wg_data* b; int nb; uint32_t n[3]; struct slot* sl; int nsl; volatile int err;
    int nl, wsx, wsy, wsz; size_t privw, framew, tempw, lanew;
};

static int slot_claim(struct djob* J) {
    for (;;) for (int i = 0; i < J->nsl; i++) if (!J->sl[i].used && __sync_bool_compare_and_swap(&J->sl[i].used, 0, 1)) return i;
}
static void run_wg(struct djob* J, struct slot* S, uint32_t gx, uint32_t gy, uint32_t gz) {
    struct wg_mod* m = J->m; struct ctx* C = &S->C; struct fn* f = &m->fn[J->fi];
    C->steps = 0; C->err = 0; C->xd = 0; C->wgid[0] = gx; C->wgid[1] = gy; C->wgid[2] = gz;
    if (m->wgwords) memset(S->wg, 0, (size_t)m->wgwords * 4);
    for (int i = 0; i < J->nl; i++) {
        struct lane* L = &S->L[i]; uint32_t* base = S->mem + (size_t)i * J->lanew;
        L->priv = base; L->fp = base + J->privw; L->sp = L->fp + f->maxframe; L->fend = L->fp + J->framew;
        L->tbase = L->tp = L->fend; L->tend = L->tbase + J->tempw; L->rv = L->tbase; L->flow = 0; L->idx = i;
        int lx = i % J->wsx, ly = (i / J->wsx) % J->wsy, lz = i / (J->wsx * J->wsy);
        L->lid[0] = (uint32_t)lx; L->lid[1] = (uint32_t)ly; L->lid[2] = (uint32_t)lz; L->lidx = (uint32_t)i;
        L->gid[0] = gx * (uint32_t)J->wsx + (uint32_t)lx; L->gid[1] = gy * (uint32_t)J->wsy + (uint32_t)ly; L->gid[2] = gz * (uint32_t)J->wsz + (uint32_t)lz;
        if (J->privw) memset(L->priv, 0, J->privw * 4);
        for (int v = 0; v < m->ngv; v++) if (m->gv[v].space == SP_PRIV && m->gv[v].initw) memcpy(L->priv + m->gv[v].off, m->gv[v].initw, (size_t)tw(m, m->gv[v].ty) * 4);
        for (int b = 0; b < f->nbi; b++) {
            uint32_t* d = L->fp + f->bi[b].off;
            switch (f->bi[b].kind) {
            case 1: d[0] = L->gid[0]; d[1] = L->gid[1]; d[2] = L->gid[2]; break;
            case 2: d[0] = L->lid[0]; d[1] = L->lid[1]; d[2] = L->lid[2]; break;
            case 3: d[0] = L->lidx; break;
            case 4: d[0] = gx; d[1] = gy; d[2] = gz; break;
            case 5: d[0] = J->n[0]; d[1] = J->n[1]; d[2] = J->n[2]; break;
            }
        }
    }
    struct lset all; all.n = J->nl; for (int i = 0; i < J->nl; i++) all.v[i] = (uint8_t)i;
    exec(C, f->body, &all);
}
static void dispatch_fn(void* ctx, int von, int bis) {
    struct djob* J = (struct djob*)ctx; int si = slot_claim(J); struct slot* S = &J->sl[si];
    for (int w = von; w < bis; w++) {
        if (J->err) break;
        uint32_t gx = (uint32_t)w % J->n[0], gy = ((uint32_t)w / J->n[0]) % J->n[1], gz = (uint32_t)w / (J->n[0] * J->n[1]);
        run_wg(J, S, gx, gy, gz);
        if (S->C.err) { J->err = S->C.err; break; }
    }
    __atomic_store_n(&S->used, 0, __ATOMIC_RELEASE);
}

int wg_dispatch(struct wg_mod* m, int entry, const struct wg_data* b, int nb, unsigned x, unsigned y, unsigned z, char* err, int errlen) {
    const char* msg = 0;
    if (entry < 0 || entry >= m->nen || m->en[entry].stage != 1) msg = "invalid entry point";
    else if (x > 65535 || y > 65535 || z > 65535) msg = "dispatch dimension too large";
    if (msg) goto fail;
    if (!x || !y || !z) return 1;
    int fi = m->enfn[entry]; struct fn* f = &m->fn[fi];
    if ((uint64_t)f->wx * f->wy * f->wz > MAXLANE) { msg = "workgroup size exceeds 256 invocations"; goto fail; }
    for (int i = 0; i < m->nbi; i++) if (m->en[entry].bindmask & (1ull << i)) {
        int sp_ = m->bi[i].space;
        if (sp_ == 5 || sp_ == 7) { if (i >= nb || !b[i].tex) { msg = "a texture used by the shader is not bound"; goto fail; } continue; }
        if (sp_ == 6) { if (i >= nb || !b[i].smp) { msg = "a sampler used by the shader is not bound"; goto fail; } continue; }
        if (i >= nb || !b[i].data) { msg = "a binding used by the shader is not bound"; goto fail; }
        if (b[i].size < m->bi[i].minsize) { msg = "a bound buffer is smaller than the shader requires"; goto fail; }
        if (((uintptr_t)b[i].data & 3)) { msg = "misaligned buffer"; goto fail; }
    }
    uint64_t total = (uint64_t)x * y * z; if (total > 0x7FFFFFFFu) { msg = "too many workgroups"; goto fail; }
    struct djob J; memset(&J, 0, sizeof J); J.m = m; J.fi = fi; J.b = b; J.nb = nb; J.n[0] = x; J.n[1] = y; J.n[2] = z;
    J.wsx = f->wx; J.wsy = f->wy; J.wsz = f->wz; J.nl = f->wx * f->wy * f->wz;
    int maxw = 64; for (int i = 0; i < m->nty; i++) { int w = m->ty[i].size >> 2; if (w > maxw) maxw = w; }
    size_t dum = (size_t)(maxw > 4096 ? 4096 : maxw) + 64;
    J.privw = (size_t)m->privwords; J.framew = (size_t)f->maxdepth + 64; J.tempw = 1024 + 2 * (size_t)(maxw > 2048 ? 2048 : maxw);
    J.lanew = J.privw + J.framew + J.tempw;
    size_t memw = J.lanew * (size_t)J.nl + (size_t)m->wgwords + dum + (size_t)J.nl * sizeof(struct lane) / 4 + 64;
    int cores = par_kerne(); if (cores < 1) cores = 1; J.nsl = cores + 2; if ((uint64_t)J.nsl > total + 1) J.nsl = (int)total + 1;
    if (memw * 4 * (size_t)J.nsl > (size_t)96 << 20) { msg = "workgroup memory requirement too large"; goto fail; }
    J.sl = (struct slot*)calloc((size_t)J.nsl, sizeof(struct slot)); if (!J.sl) { msg = "out of memory"; goto fail; }
    for (int i = 0; i < J.nsl; i++) {
        struct slot* S = &J.sl[i]; S->mem = (uint32_t*)malloc(memw * 4 + 64); if (!S->mem) { J.err = -1; break; }
        S->L = (struct lane*)calloc((size_t)J.nl, sizeof(struct lane)); S->wg = S->mem + J.lanew * (size_t)J.nl; S->dummy = S->wg + m->wgwords;
        if (!S->L) { J.err = -1; break; }
        S->C.m = m; S->C.b = b; S->C.nb = nb; S->C.wg = S->wg; S->C.L = S->L; S->C.nl = J.nl; S->C.dummy = S->dummy; S->C.dummyn = (int)dum;
        S->C.maxsteps = 60000000L; S->C.nwg[0] = x; S->C.nwg[1] = y; S->C.nwg[2] = z; S->C.wsx = J.wsx; S->C.wsy = J.wsy; S->C.wsz = J.wsz;
    }
    if (J.err == 0) {
        long arbeit = (long)total * J.nl * 16; int chunk = (int)(total / ((uint64_t)cores * 8)); if (chunk < 1) chunk = 1;
        par_fuer((int)total, chunk, arbeit, dispatch_fn, &J);
    }
    int er = J.err;
    for (int i = 0; i < J.nsl; i++) { free(J.sl[i].mem); free(J.sl[i].L); }
    free(J.sl);
    if (er) { msg = er == -1 ? "out of memory" : er == ER_STEPS ? "shader exceeded the execution step limit" : er == ER_STACK ? "shader stack or memory access error" : er == ER_RES ? "a texture or sampler used by the shader is not bound" : "shader call depth exceeded"; goto fail; }
    return 1;
fail:
    if (err && errlen > 0) { int i = 0; for (; msg[i] && i < errlen - 1; i++) err[i] = msg[i]; err[i] = 0; }
    return 0;
}

/* ───────── API ───────── */
struct wg_mod* wg_compile(const char* src, const char** ovn, const double* ovv, int nov, char* err, int errlen, int* line, int* col) {
    struct wg_mod* m = (struct wg_mod*)calloc(1, sizeof *m); if (!m) { if (err && errlen > 0) { { const char* q_ = "out of memory"; int i_ = 0; for (; q_[i_] && i_ < errlen - 1; i_++) err[i_] = q_[i_]; err[i_] = 0; } } return 0; }
    size_t n = strlen(src); m->src = (char*)malloc(n + 1); if (!m->src) { free(m); return 0; } memcpy(m->src, src, n + 1);
    m->ovn = ovn; m->ovv = ovv; m->nov = nov;
    for (int i = 0; i < nov; i++) if (ovn[i][0] == 1) m->lenient = 1;
    if (__builtin_setjmp(m->jb)) {
        if (err && errlen > 0) { int i = 0; for (; m->err[i] && i < errlen - 1; i++) err[i] = m->err[i]; err[i] = 0; }
        if (line) *line = m->eline; if (col) *col = m->ecol;
        wg_free(m); return 0;
    }
    compile_all(m);
    m->ovn = 0; m->ovv = 0; m->nov = 0;
    return m;
}
void wg_free(struct wg_mod* m) {
    if (!m) return;
    free(m->src); free(m->tk); free(m->ty); free(m->st); free(m->gv); free(m->fn); free(m->cs); free(m->gd);
    struct arch* a = m->ar; while (a) { struct arch* nx = a->next; free(a); a = nx; }
    free(m);
}
int wg_nentry(const struct wg_mod* m) { return m->nen; }
const struct wg_entryinfo* wg_entry(const struct wg_mod* m, int i) { return (i >= 0 && i < m->nen) ? &m->en[i] : 0; }
int wg_nbind(const struct wg_mod* m) { return m->nbi; }
unsigned wg_wgbytes(const struct wg_mod* m) { return (unsigned)m->wgwords * 4; }
const struct wg_bindinfo* wg_bind(const struct wg_mod* m, int i) { return (i >= 0 && i < m->nbi) ? &m->bi[i] : 0; }

/* ───────── Texturfunktionen und Ableitungen: Auswertung ───────── */
static void lane_val(struct ctx* C, struct lane* L, int idx, const struct ex* x, uint32_t* out) {
    if (idx == L->idx) { uint32_t* sv = L->tp; ev(C, L, x, out); L->tp = sv; return; }
    struct lane* N = &C->L[idx]; uint32_t* sv = N->tp; ev(C, N, x, out); N->tp = sv;
}
static void ev_deriv(struct ctx* C, struct lane* L, const struct ex* e, uint32_t* dst) {
    int id = e->i0; int n = sh_n(C->m, e->ty);
    if (!C->quad) { for (int i = 0; i < n; i++) dst[i] = 0; return; }
    int idx = L->idx; int sel = 0;   /* 0 normal/fein, 1 grob */
    int fam = (id >= B_FWIDTH) ? 2 : (id >= B_DPDY ? 1 : 0);
    switch (id) { case B_DPDXC: case B_DPDYC: case B_FWIDTHC: sel = 1; break; }
    uint32_t a[4], b[4]; float dx[4] = { 0, 0, 0, 0 }, dy[4] = { 0, 0, 0, 0 };
    if (fam == 0 || fam == 2) {
        int l = sel ? 0 : (idx & ~1), r = sel ? 1 : (idx | 1);
        lane_val(C, L, l, e->args[0], a); lane_val(C, L, r, e->args[0], b);
        for (int i = 0; i < n; i++) dx[i] = w2f(b[i]) - w2f(a[i]);
    }
    if (fam == 1 || fam == 2) {
        int t = sel ? 0 : (idx & ~2), bt = sel ? 2 : (idx | 2);
        lane_val(C, L, t, e->args[0], a); lane_val(C, L, bt, e->args[0], b);
        for (int i = 0; i < n; i++) dy[i] = w2f(b[i]) - w2f(a[i]);
    }
    for (int i = 0; i < n; i++) {
        float v = fam == 0 ? dx[i] : fam == 1 ? dy[i] : (dx[i] < 0 ? -dx[i] : dx[i]) + (dy[i] < 0 ? -dy[i] : dy[i]);
        dst[i] = f2w(v);
    }
}
static int tk_dims_(int tk) { switch (tk) { case TK_1D: case TK_S1D: return 1; case TK_3D: case TK_S3D: return 3; default: return 2; } }
static int tk_nc_(int tk) { switch (tk) { case TK_1D: case TK_S1D: return 1; case TK_3D: case TK_S3D: case TK_CUBE: case TK_CUBEA: case TK_DCUBE: case TK_DCUBEA: return 3; default: return 2; } }
static void ev_tex(struct ctx* C, struct lane* L, const struct ex* e, uint32_t* dst) {
    int id = e->i0, tk = e->i1; struct ex* const* A = e->args; struct wg_mod* m = C->m;
    uint32_t bi = evs(C, L, A[0]); const struct wg_tex* T = (bi < (uint32_t)C->nb) ? C->b[bi].tex : 0;
    if (!T) { C->err = ER_RES; return; }
    int nc = tk_nc_(tk), dep = tk >= TK_D2D && tk <= TK_DMS2D, sto = tk >= TK_S1D && tk <= TK_S3D, ms = tk == TK_MS2D || tk == TK_DMS2D;
    uint32_t t1[4], t2[4]; int ci[3] = { 0, 0, 0 }; int idxv = 0;
    switch (id) {
    case B_TEXDIM: {
        int lv = A[4] ? (int32_t)evs(C, L, A[4]) : 0; if (lv < 0) lv = 0; if (lv >= T->nlevels) lv = T->nlevels > 0 ? T->nlevels - 1 : 0; lv += T->base_level;
        int nd = tk_dims_(tk); dst[0] = (uint32_t)wp_lvw(T, lv); if (nd > 1) dst[1] = (uint32_t)wp_lvh(T, lv); if (nd > 2) dst[2] = (uint32_t)(T->vdim == 6 ? wp_lvd(T, lv) : T->nlayers);
        return;
    }
    case B_TEXLAYERS: dst[0] = (uint32_t)(tk == TK_CUBEA || tk == TK_DCUBEA ? T->nlayers / 6 : T->nlayers); return;
    case B_TEXLEVELS: dst[0] = (uint32_t)T->nlevels; return;
    case B_TEXSAMPLES: dst[0] = (uint32_t)T->samples; return;
    case B_TEXLOAD: case B_TEXSTORE: {
        ev(C, L, A[2], t1); for (int i = 0; i < nc; i++) ci[i] = (int)t1[i];
        /* uint-Koordinaten >= 2^31 werden zu negativen int: ausserhalb */
        int layer = 0; if (A[3]) layer = (int32_t)evs(C, L, A[3]);
        int lv = 0, smp = 0; if (id == B_TEXLOAD && A[4]) { int v = (int32_t)evs(C, L, A[4]); if (ms) smp = v; else lv = v; }
        uint32_t zero[4] = { 0, 0, 0, 0 };
        if (lv < 0 || lv >= (sto ? 1 : T->nlevels) || smp < 0 || smp >= T->samples) { if (id == B_TEXLOAD) { memcpy(dst, zero, 16); } return; }
        lv += T->base_level; int W = wp_lvw(T, lv), H = wp_lvh(T, lv);
        int x = ci[0], y = nc > 1 ? ci[1] : 0, z = 0;
        if (T->vdim == 6) { z = ci[2]; if (z < 0 || z >= wp_lvd(T, lv)) { if (id == B_TEXLOAD) memcpy(dst, zero, 16); return; } }
        else { if (A[3]) { if (layer < 0 || layer >= T->nlayers) { if (id == B_TEXLOAD) memcpy(dst, zero, 16); return; } z = T->base_layer + layer; } else z = T->base_layer; }
        if (x < 0 || y < 0 || x >= W || (T->vdim != 1 && y >= H)) { if (id == B_TEXLOAD) memcpy(dst, zero, 16); return; }
        if (id == B_TEXLOAD) { wp_fetch(T, lv, z, x, y, smp, t2); if (dep) dst[0] = t2[0]; else memcpy(dst, t2, 16); return; }
        ev(C, L, A[4], t2); wp_put(T, lv, z, x, y, 0, t2); return;
    }
    case B_TEXGATHER: case B_TEXGATHERCMP: {
        uint32_t si = evs(C, L, A[1]); const struct wg_samp* S = si < (uint32_t)C->nb ? C->b[si].smp : 0; if (!S) { C->err = ER_RES; return; }
        float c[3] = { 0, 0, 0 }; ev(C, L, A[2], t1); for (int i = 0; i < nc; i++) c[i] = w2f(t1[i]);
        int layer = A[3] ? (int32_t)evs(C, L, A[3]) : 0; int off[3] = { 0, 0, 0 }; int hoff = 0;
        if (A[6]) { ev(C, L, A[6], t1); for (int i = 0; i < 2; i++) off[i] = (int)t1[i]; hoff = 1; }
        int comp = A[7] ? (int)evs(C, L, A[7]) : -1; if (comp > 3) comp = 3; if (comp < 0 && !dep) comp = 0;
        float dref = id == B_TEXGATHERCMP ? w2f(evs(C, L, A[4])) : 0;
        wp_gather(T, S, c, layer, comp, hoff ? off : 0, dref, dst); return;
    }
    default: break;
    }
    /* Abtastung */
    uint32_t si = evs(C, L, A[1]); const struct wg_samp* S = si < (uint32_t)C->nb ? C->b[si].smp : 0; if (!S) { C->err = ER_RES; return; }
    float c[3] = { 0, 0, 0 }; ev(C, L, A[2], t1); for (int i = 0; i < nc; i++) c[i] = w2f(t1[i]);
    int layer = A[3] ? (int32_t)evs(C, L, A[3]) : 0; int off[3] = { 0, 0, 0 }; int hoff = 0;
    if (A[6]) { ev(C, L, A[6], t1); for (int i = 0; i < 3; i++) off[i] = (int)t1[i]; hoff = 1; }
    float ddx[3] = { 0, 0, 0 }, ddy[3] = { 0, 0, 0 }, lod = 0, dref = 0; int mode = 0; struct wg_samp S2;
    switch (id) {
    case B_TEXSAMPLE: mode = 0; break;
    case B_TEXSAMPLEBIAS: mode = 3; lod = w2f(evs(C, L, A[4])); break;
    case B_TEXSAMPLELEVEL: mode = 1; { uint32_t v = evs(C, L, A[4]); lod = A[4]->ty == T_F32 ? w2f(v) : (float)(int32_t)v; } break;
    case B_TEXSAMPLEGRAD: mode = 2; ev(C, L, A[4], t1); ev(C, L, A[5], t2); for (int i = 0; i < nc; i++) { ddx[i] = w2f(t1[i]); ddy[i] = w2f(t2[i]); } break;
    case B_TEXSAMPLECMP: mode = 0; dref = w2f(evs(C, L, A[4])); break;
    case B_TEXSAMPLECMPLEVEL: mode = 1; lod = 0; dref = w2f(evs(C, L, A[4])); break;
    case B_TEXSAMPLECLAMP: mode = 1; lod = 0; S2 = *S; S2.addr[0] = S2.addr[1] = S2.addr[2] = 0; S = &S2; break;
    }
    if (mode == 0 || mode == 3) {
        if (C->quad) {
            uint32_t a[4], b[4]; int idx = L->idx;
            lane_val(C, L, idx & ~1, A[2], a); lane_val(C, L, idx | 1, A[2], b); for (int i = 0; i < nc; i++) ddx[i] = w2f(b[i]) - w2f(a[i]);
            lane_val(C, L, idx & ~2, A[2], a); lane_val(C, L, idx | 2, A[2], b); for (int i = 0; i < nc; i++) ddy[i] = w2f(b[i]) - w2f(a[i]);
        }
    }
    uint32_t out[4]; wp_sample(T, S, c, layer, mode, lod, ddx, ddy, hoff ? off : 0, dref, out);
    if (dep) dst[0] = out[0]; else memcpy(dst, out, 16);
    (void)idxv; (void)m;
}

/* ───────── Vertex-/Fragmentstufen ───────── */
struct wg_stage { struct wg_mod* m; int fi, entry, stage; const struct wg_data* b; int nb, nl, nslots; struct slot* sl; size_t privw, framew, tempw, lanew, rvw; };

const char* wg_stage_err(int code) {
    return code == -1 ? "out of memory" : code == ER_STEPS ? "shader exceeded the execution step limit" : code == ER_STACK ? "shader stack or memory access error" : code == ER_RES ? "a texture or sampler used by the shader is not bound" : code ? "shader call depth exceeded" : "";
}
int wg_entry_sig(const struct wg_mod* m, int entry, struct wg_sig* in, struct wg_sig* out) {
    if (entry < 0 || entry >= m->nen) return 0;
    const struct fn* f = &m->fn[m->enfn[entry]];
    for (int d = 0; d < 2; d++) {
        const struct io* src = d ? f->out : f->in; int n = d ? f->nout : f->nin; struct wg_sig* s = d ? out : in; if (!s) continue;
        s->n = n;
        for (int i = 0; i < n; i++) { s->e[i].builtin = src[i].builtin; s->e[i].loc = src[i].loc; s->e[i].ncomp = src[i].n; s->e[i].sk = src[i].sk == T_F32 ? 0 : src[i].sk == T_I32 ? 1 : src[i].sk == T_U32 ? 2 : 3; s->e[i].interp = src[i].interp; s->e[i].samp = src[i].samp; }
    }
    return 1;
}
struct wg_stage* wg_stage_new(struct wg_mod* m, int entry, const struct wg_data* b, int nb, int maxlanes, int nslots, char* err, int errlen) {
    const char* msg = 0; struct wg_stage* S = 0;
    if (entry < 0 || entry >= m->nen || m->en[entry].stage < 2) { msg = "invalid entry point"; goto fail; }
    if (maxlanes < 1 || maxlanes > MAXLANE) { msg = "invalid lane count"; goto fail; }
    int fi = m->enfn[entry]; struct fn* f = &m->fn[fi];
    for (int i = 0; i < m->nbi; i++) if (m->en[entry].bindmask & (1ull << i)) {
        int sp_ = m->bi[i].space;
        if (sp_ == 5 || sp_ == 7) { if (i >= nb || !b[i].tex) { msg = "a texture used by the shader is not bound"; goto fail; } continue; }
        if (sp_ == 6) { if (i >= nb || !b[i].smp) { msg = "a sampler used by the shader is not bound"; goto fail; } continue; }
        if (i >= nb || !b[i].data) { msg = "a binding used by the shader is not bound"; goto fail; }
        if (b[i].size < m->bi[i].minsize) { msg = "a bound buffer is smaller than the shader requires"; goto fail; }
        if (((uintptr_t)b[i].data & 3)) { msg = "misaligned buffer"; goto fail; }
    }
    S = (struct wg_stage*)calloc(1, sizeof *S); if (!S) { msg = "out of memory"; goto fail; }
    S->m = m; S->fi = fi; S->entry = entry; S->stage = f->stage; S->b = b; S->nb = nb; S->nl = maxlanes;
    int maxw = 64; for (int i = 0; i < m->nty; i++) { int w = m->ty[i].size >> 2; if (w > maxw) maxw = w; }
    size_t dum = (size_t)(maxw > 4096 ? 4096 : maxw) + 64;
    S->privw = (size_t)m->privwords; S->framew = (size_t)f->maxdepth + 64; S->rvw = (size_t)f->retwords + 4; S->tempw = 1024 + 2 * (size_t)(maxw > 2048 ? 2048 : maxw) + S->rvw;
    S->lanew = S->privw + S->framew + S->tempw;
    size_t memw = S->lanew * (size_t)maxlanes + dum + (size_t)maxlanes * sizeof(struct lane) / 4 + 64;
    if (nslots < 1) nslots = 1; S->nslots = nslots;
    if (memw * 4 * (size_t)nslots > (size_t)256 << 20) { msg = "shader memory requirement too large"; goto fail; }
    S->sl = (struct slot*)calloc((size_t)nslots, sizeof(struct slot)); if (!S->sl) { msg = "out of memory"; goto fail; }
    for (int i = 0; i < nslots; i++) {
        struct slot* sl = &S->sl[i]; sl->mem = (uint32_t*)malloc(memw * 4 + 64); sl->L = (struct lane*)calloc((size_t)maxlanes, sizeof(struct lane));
        if (!sl->mem || !sl->L) { msg = "out of memory"; goto fail; }
        sl->wg = sl->mem + S->lanew * (size_t)maxlanes; sl->dummy = sl->wg;
        sl->C.m = m; sl->C.b = b; sl->C.nb = nb; sl->C.wg = sl->wg; sl->C.L = sl->L; sl->C.nl = maxlanes; sl->C.dummy = sl->dummy; sl->C.dummyn = (int)dum;
        sl->C.maxsteps = f->stage == 2 ? 6000000L : 600000L; sl->C.quad = f->stage == 3; sl->C.wsx = sl->C.wsy = sl->C.wsz = 1;
    }
    return S;
fail:
    if (err && errlen > 0) { int i = 0; for (; msg && msg[i] && i < errlen - 1; i++) err[i] = msg[i]; err[i] = 0; }
    wg_stage_free(S); return 0;
}
void wg_stage_free(struct wg_stage* S) {
    if (!S) return; if (S->sl) for (int i = 0; i < S->nslots; i++) { free(S->sl[i].mem); free(S->sl[i].L); } free(S->sl); free(S);
}
int wg_stage_claim(struct wg_stage* S) { for (;;) for (int i = 0; i < S->nslots; i++) if (!S->sl[i].used && __sync_bool_compare_and_swap(&S->sl[i].used, 0, 1)) return i; }
void wg_stage_release(struct wg_stage* S, int slot) { __atomic_store_n(&S->sl[slot].used, 0, __ATOMIC_RELEASE); }

static void stg_lane_init(struct wg_stage* S, struct slot* sl, int i) {
    struct wg_mod* m = S->m; struct fn* f = &m->fn[S->fi]; struct lane* L = &sl->L[i]; uint32_t* base = sl->mem + (size_t)i * S->lanew;
    memset(L, 0, sizeof *L);
    L->priv = base; L->fp = base + S->privw; L->sp = L->fp + f->maxframe; L->fend = L->fp + S->framew; L->rv = L->fend; L->tbase = L->tp = L->fend + S->rvw; L->tend = L->fend + S->tempw; L->idx = i;
    if (S->privw) memset(L->priv, 0, S->privw * 4);
    for (int v = 0; v < m->ngv; v++) if (m->gv[v].space == SP_PRIV && m->gv[v].initw) memcpy(L->priv + m->gv[v].off, m->gv[v].initw, (size_t)tw(m, m->gv[v].ty) * 4);
}
int wg_stage_vs(struct wg_stage* S, int slot, int n, const struct wg_vsin* in, struct wg_vsout* out) {
    struct slot* sl = &S->sl[slot]; struct ctx* C = &sl->C; struct wg_mod* m = S->m; struct fn* f = &m->fn[S->fi];
    if (n < 1 || n > S->nl) return ER_STACK;
    C->steps = 0; C->err = 0; C->xd = 0;
    for (int i = 0; i < n; i++) {
        stg_lane_init(S, sl, i); struct lane* L = &sl->L[i];
        for (int k = 0; k < f->nin; k++) {
            const struct io* e = &f->in[k]; uint32_t* d = L->fp + e->off;
            if (e->builtin == 7) d[0] = in[i].vindex; else if (e->builtin == 8) d[0] = in[i].iindex;
            else if (e->builtin < 0) memcpy(d, in[i].attr[e->loc], (size_t)e->n * 4);
        }
    }
    struct lset all; all.n = n; for (int i = 0; i < n; i++) all.v[i] = (uint8_t)i;
    exec(C, f->body, &all);
    if (C->err) return C->err;
    for (int i = 0; i < n; i++) {
        struct lane* L = &sl->L[i]; memset(&out[i], 0, sizeof out[i]);
        for (int k = 0; k < f->nout; k++) {
            const struct io* e = &f->out[k]; const uint32_t* s = L->rv + e->off;
            if (e->builtin == 6) memcpy(out[i].pos, s, 16); else if (e->builtin < 0) memcpy(out[i].var[e->loc], s, (size_t)e->n * 4);
        }
    }
    return 0;
}
int wg_stage_fs(struct wg_stage* S, int slot, const struct wg_fsin in[4], struct wg_fsout out[4]) {
    struct slot* sl = &S->sl[slot]; struct ctx* C = &sl->C; struct wg_mod* m = S->m; struct fn* f = &m->fn[S->fi];
    C->steps = 0; C->err = 0; C->xd = 0; C->quad = 1;
    for (int i = 0; i < 4; i++) {
        stg_lane_init(S, sl, i); struct lane* L = &sl->L[i];
        for (int k = 0; k < f->nin; k++) {
            const struct io* e = &f->in[k]; uint32_t* d = L->fp + e->off;
            switch (e->builtin) {
            case 6: memcpy(d, in[i].pos, 16); break;
            case 9: d[0] = in[i].front; break;
            case 11: d[0] = in[i].sidx; break;
            case 12: d[0] = in[i].smask; break;
            default: if (e->builtin < 0) memcpy(d, in[i].var[e->loc], (size_t)e->n * 4);
            }
        }
    }
    struct lset all; all.n = 4; for (int i = 0; i < 4; i++) all.v[i] = (uint8_t)i;
    exec(C, f->body, &all);
    if (C->err) return C->err;
    for (int i = 0; i < 4; i++) {
        struct lane* L = &sl->L[i]; memset(&out[i], 0, sizeof out[i]); out[i].disc = (uint8_t)L->disc;
        for (int k = 0; k < f->nout; k++) {
            const struct io* e = &f->out[k]; const uint32_t* s = L->rv + e->off;
            if (e->builtin == 10) { out[i].depth = w2f(s[0]); out[i].has_depth = 1; }
            else if (e->builtin == 12) { out[i].smask = s[0]; out[i].has_mask = 1; }
            else if (e->builtin < 0) { memcpy(out[i].color[e->loc < 8 ? e->loc : 7], s, (size_t)e->n * 4); }
        }
    }
    return 0;
}
