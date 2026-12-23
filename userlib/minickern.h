/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
/*
 * minickern.h — MiniC: eine winzige C-aehnliche Sprache (Uebersetzer + virtuelle Maschine).
 *
 * Reiner Rechenkern ohne System-Aufrufe (Ein-/Ausgabe, Grafik, Zeit ueber Rueckrufe des Programms),
 * damit er am PC getestet werden kann (tools/minic_test.c). Header-only.
 *
 *   mc_init(speicher)        einmal; mc_speicherbedarf() Byte, genullt
 *   mc_host_*                Rueckrufe setzen (siehe mc_host)
 *   mc_compile(text, laenge) 0 = ok, -1 = Fehler (mc_fehler, mc_fehler_zeile, mc_fehler_spalte)
 *   mc_step(n)               fuehrt bis zu n Befehle aus -> MC_RUN / MC_DONE / MC_ERROR / MC_WAIT_INPUT / MC_SLEEP
 *   mc_input_geben(zeile)    Antwort fuer input() liefern (nach MC_WAIT_INPUT)
 *
 * Die Sprache (Kurzfassung, Einzelheiten im Hilfetext des Programms):
 *   Typen: int (64 Bit), float (double), string, var (beliebig); Felder: int a[10]; int b[] = {1,2,3};
 *   Anweisungen: if/else, while, for, break, continue, return, Bloecke, Ausdrucksanweisungen.
 *   Funktionen: int f(int a, int b[]) { ... } (auch rekursiv, auch nach dem Aufruf definiert).
 *   Anweisungen duerfen auch ausserhalb von Funktionen stehen (Skriptstil); sie laufen der Reihe nach.
 *   Operatoren: + - * / % == != < <= > >= && || ! = += -= *= /= %= ++ -- ; Text mit + verketten.
 *   Kommentare: // und / * ... * /
 */
#ifndef MINICKERN_H
#define MINICKERN_H

#include <stdint.h>
#include "w95math.h"
#include "mcbytecode.h"

#define MC_CODE_MAX    24000
#define MC_CONST_MAX   2048
#define MC_STACK_MAX   32768
#define MC_FRAME_MAX   2000
#define MC_GLOB_MAX    400
#define MC_LOC_MAX     400
#define MC_FUNC_MAX    200
#define MC_STRTAB_MAX  16384
#define MC_STRARENA    (1u << 20)
#define MC_ARRTAB_MAX  8192
#define MC_ARRARENA    262144u
#define MC_FEHLER_LEN  120
#define MC_TOKLEN      520
#define MC_LOOP_MAX    16
#define MC_BRK_MAX     32
#define MC_ARG_MAX     16

enum { MC_RUN, MC_DONE, MC_ERROR, MC_WAIT_INPUT, MC_SLEEP };

/* Grafik-/System-Rueckrufe: op siehe MG_* */
enum { MG_WINDOW = 1, MG_COLOR, MG_CLEAR, MG_PIXEL, MG_LINE, MG_RECT, MG_FRECT, MG_CIRCLE, MG_FCIRCLE, MG_TEXT,
       MG_FLIP, MG_KEY, MG_CLICK, MG_MOUSEX, MG_MOUSEY, MG_CLS, MG_ZEIGER };
#define MG_KEIN_FENSTER (-1000000)

typedef struct { uint8_t t; union { int64_t i; double f; } u; } mc_v;
typedef struct { uint32_t off, len; uint8_t mark, pinned, used; } mc_str;
typedef struct { uint32_t off, n; uint8_t etype, mark, used; } mc_arr;
typedef struct { char name[MC_NAME]; int slot; uint8_t type, arr; int depth; } mc_sym;



typedef struct {
    void     (*out)(const char* s, int n);
    int      (*gfx)(int op, int a, int b, int c, int d, const char* s);
    uint64_t (*ticks)(void);     /* Millisekunden */
} mc_host_t;

static struct {
    mc_host_t host;
    /* Programm */
    mc_ins* code; int ncode;
    mc_v* kon; int nkon;
    mc_fn fn[MC_FUNC_MAX]; int nfn;
    int nglob;
    /* Laufzeit */
    mc_v* stack; int sp, base, pc;
    int32_t* fret; int32_t* fbase; int nframes;
    mc_v* glob;
    mc_str* st; uint8_t* sa; uint32_t sa_top, st_scan;
    mc_arr* ar; mc_v* aa; uint32_t aa_top, ar_scan;
    int empty;                      /* Handle des leeren Textes */
    int state, waiting_sleep; uint64_t wake;
    uint64_t rng;
    /* Fehler */
    char err[MC_FEHLER_LEN]; int err_line, err_col;
    int compiling;
} mc;

static inline uint64_t mc_speicherbedarf(void) {
    return (uint64_t)MC_CODE_MAX * sizeof(mc_ins) + MC_CONST_MAX * sizeof(mc_v) + MC_STACK_MAX * sizeof(mc_v)
         + 2u * MC_FRAME_MAX * 4 + MC_GLOB_MAX * sizeof(mc_v) + MC_STRTAB_MAX * sizeof(mc_str) + MC_STRARENA
         + MC_ARRTAB_MAX * sizeof(mc_arr) + (uint64_t)MC_ARRARENA * sizeof(mc_v) + 4096;
}

static inline void mc_init(void* mem) {
    uint8_t* p = (uint8_t*)mem;
    mc.code = (mc_ins*)p;  p += (uint64_t)MC_CODE_MAX * sizeof(mc_ins);
    mc.kon = (mc_v*)p;     p += MC_CONST_MAX * sizeof(mc_v);
    mc.stack = (mc_v*)p;   p += MC_STACK_MAX * sizeof(mc_v);
    mc.fret = (int32_t*)p; p += MC_FRAME_MAX * 4;
    mc.fbase = (int32_t*)p; p += MC_FRAME_MAX * 4;
    mc.glob = (mc_v*)p;    p += MC_GLOB_MAX * sizeof(mc_v);
    mc.st = (mc_str*)p;    p += MC_STRTAB_MAX * sizeof(mc_str);
    mc.sa = p;             p += MC_STRARENA;
    mc.ar = (mc_arr*)p;    p += MC_ARRTAB_MAX * sizeof(mc_arr);
    mc.aa = (mc_v*)p;
}

/* ═══════════════ Hilfsfunktionen ═══════════════ */
static inline int mc_len(const char* s) { int n = 0; while (s[n]) n++; return n; }
static inline void mc_cpy(char* d, const char* s, int max) { int i = 0; while (s[i] && i < max - 1) { d[i] = s[i]; i++; } d[i] = 0; }
static inline int mc_eq(const char* a, const char* b) { while (*a && *a == *b) { a++; b++; } return *a == *b; }

static inline void mc_wr32(uint8_t* p, uint32_t v) { p[0] = (uint8_t)v; p[1] = (uint8_t)(v >> 8); p[2] = (uint8_t)(v >> 16); p[3] = (uint8_t)(v >> 24); }
static inline uint32_t mc_rd32(const uint8_t* p) { return p[0] | (p[1] << 8) | (p[2] << 16) | ((uint32_t)p[3] << 24); }

static inline int mc_itoa(char* b, int64_t v) {
    char t[24]; int l = 0, p = 0; uint64_t u;
    if (v < 0) { b[p++] = '-'; u = (uint64_t)0 - (uint64_t)v; } else u = (uint64_t)v;
    if (!u) t[l++] = '0';
    while (u) { t[l++] = (char)('0' + u % 10); u /= 10; }
    while (l) b[p++] = t[--l];
    b[p] = 0; return p;
}
/* Zahl -> Text ("3.0" statt "3" bei float) */
static inline int mc_fmt_flt(char* b, double v) {
    int n = w_dtoa(b, v, 6, 1);
    int punkt = 0;
    for (int i = 0; i < n; i++) if (b[i] == '.' || b[i] == 'e' || b[i] == 'N' || b[i] == 'i') punkt = 1;
    if (!punkt) { b[n++] = '.'; b[n++] = '0'; b[n] = 0; }
    return n;
}

static void mc_set_err(const char* m, int line, int col) {
    if (mc.err[0]) return;
    mc_cpy(mc.err, m, MC_FEHLER_LEN); mc.err_line = line; mc.err_col = col;
}

/* ═══════════════ Speicher: Texte und Felder mit Muellsammler ═══════════════ */
static void mc_mark_arr(int h);
static inline void mc_mark_val(mc_v v) {
    if (v.t == MT_STR) mc.st[v.u.i].mark = 1;
    else if (v.t == MT_ARR) mc_mark_arr((int)v.u.i);
}
static void mc_mark_arr(int h) {
    mc_arr* a = &mc.ar[h];
    if (a->mark) return;
    a->mark = 1;
    for (uint32_t i = 0; i < a->n; i++) mc_mark_val(mc.aa[a->off + i]);
}

static void mc_gc(void) {
    for (uint32_t i = 0; i < MC_STRTAB_MAX; i++) mc.st[i].mark = mc.st[i].used && mc.st[i].pinned;
    for (uint32_t i = 0; i < MC_ARRTAB_MAX; i++) mc.ar[i].mark = 0;
    for (int i = 0; i < mc.sp; i++) mc_mark_val(mc.stack[i]);
    for (int i = 0; i < mc.nglob; i++) mc_mark_val(mc.glob[i]);
    /* Texte zusammenschieben (Kopf je Eintrag: 4 Byte Handle) */
    uint32_t r = 0, w = 0;
    while (r < mc.sa_top) {
        uint32_t h = mc_rd32(mc.sa + r), rec = 4 + mc.st[h].len + 1;
        if (mc.st[h].mark) {
            if (w != r) for (uint32_t i = 0; i < rec; i++) mc.sa[w + i] = mc.sa[r + i];
            mc.st[h].off = w + 4; w += rec;
        } else mc.st[h].used = 0;
        r += rec;
    }
    mc.sa_top = w;
    /* Felder zusammenschieben (Kopf: ein Wert, u.i = Handle) */
    r = 0; w = 0;
    while (r < mc.aa_top) {
        uint32_t h = (uint32_t)mc.aa[r].u.i, rec = 1 + mc.ar[h].n;
        if (mc.ar[h].mark) {
            if (w != r) for (uint32_t i = 0; i < rec; i++) mc.aa[w + i] = mc.aa[r + i];
            mc.ar[h].off = w + 1; w += rec;
        } else mc.ar[h].used = 0;
        r += rec;
    }
    mc.aa_top = w;
}

static int mc_str_new(uint32_t len, int pin) {
    for (int versuch = 0; versuch < 2; versuch++) {
        uint32_t need = 4 + len + 1;
        int h = -1;
        if ((uint64_t)mc.sa_top + need <= MC_STRARENA) {
            for (uint32_t i = 0; i < MC_STRTAB_MAX; i++) {
                uint32_t k = (mc.st_scan + i) % MC_STRTAB_MAX;
                if (!mc.st[k].used) { h = (int)k; mc.st_scan = k + 1; break; }
            }
        }
        if (h >= 0) {
            mc_wr32(mc.sa + mc.sa_top, (uint32_t)h);
            mc.st[h].off = mc.sa_top + 4; mc.st[h].len = len; mc.st[h].mark = 0; mc.st[h].pinned = (uint8_t)pin; mc.st[h].used = 1;
            mc.sa[mc.sa_top + 4 + len] = 0;
            mc.sa_top += need;
            return h;
        }
        if (versuch == 0 && !mc.compiling) mc_gc(); else break;
    }
    return -1;
}
static inline const char* mc_str_ptr(int h) { return (const char*)(mc.sa + mc.st[h].off); }

static int mc_str_from(const char* s, uint32_t len, int pin) {
    int h = mc_str_new(len, pin);
    if (h < 0) return -1;
    char* d = (char*)(mc.sa + mc.st[h].off);
    for (uint32_t i = 0; i < len; i++) d[i] = s[i];
    return h;
}

/* Feld anlegen; etype = MY_*; Rueckgabe Handle oder -1 */
static int mc_arr_new(int64_t n, int etype) {
    if (n < 0 || n > (int64_t)MC_ARRARENA) return -1;
    for (int versuch = 0; versuch < 2; versuch++) {
        int h = -1;
        if ((uint64_t)mc.aa_top + 1 + (uint64_t)n <= MC_ARRARENA) {
            for (uint32_t i = 0; i < MC_ARRTAB_MAX; i++) {
                uint32_t k = (mc.ar_scan + i) % MC_ARRTAB_MAX;
                if (!mc.ar[k].used) { h = (int)k; mc.ar_scan = k + 1; break; }
            }
        }
        if (h >= 0) {
            mc.aa[mc.aa_top].t = MT_INT; mc.aa[mc.aa_top].u.i = h;
            mc.ar[h].off = mc.aa_top + 1; mc.ar[h].n = (uint32_t)n; mc.ar[h].etype = (uint8_t)etype; mc.ar[h].mark = 0; mc.ar[h].used = 1;
            for (int64_t i = 0; i < n; i++) {
                mc_v* e = &mc.aa[mc.ar[h].off + i];
                if (etype == MY_FLT) { e->t = MT_FLT; e->u.f = 0.0; }
                else if (etype == MY_STR) { e->t = MT_STR; e->u.i = mc.empty; }
                else { e->t = MT_INT; e->u.i = 0; }
            }
            mc.aa_top += 1 + (uint32_t)n;
            return h;
        }
        if (versuch == 0) mc_gc(); else break;
    }
    return -1;
}

/* ═══════════════ Uebersetzer: Lexer ═══════════════ */
enum {
    T_EOF = 256, T_INT, T_FLT, T_STR, T_ID,
    T_EQ, T_NE, T_LE, T_GE, T_AND, T_OR, T_PLUSEQ, T_MINUSEQ, T_STAREQ, T_SLASHEQ, T_PERCEQ, T_INC, T_DEC,
    K_INT, K_FLOAT, K_STRING, K_VAR, K_VOID, K_IF, K_ELSE, K_WHILE, K_FOR, K_BREAK, K_CONTINUE, K_RETURN,
    K_TRUE, K_FALSE, K_PI
};

static const char* mc_keywords[] = { "int", "float", "string", "var", "void", "if", "else", "while", "for", "break",
                                     "continue", "return", "true", "false", "PI", 0 };

typedef struct { const char* name; int min, max, id; } mc_bi_t;
static const mc_bi_t mc_builtins[] = {
    { "print", 0, MC_ARG_MAX, B_PRINT }, { "write", 0, MC_ARG_MAX, B_WRITE }, { "input", 0, 1, B_INPUT }, { "cls", 0, 0, B_CLS },
    { "abs", 1, 1, B_ABS }, { "sqrt", 1, 1, B_SQRT }, { "sin", 1, 1, B_SIN }, { "cos", 1, 1, B_COS }, { "tan", 1, 1, B_TAN },
    { "atan", 1, 1, B_ATAN }, { "atan2", 2, 2, B_ATAN2 }, { "exp", 1, 1, B_EXP }, { "log", 1, 1, B_LOG }, { "pow", 2, 2, B_POW },
    { "floor", 1, 1, B_FLOOR }, { "ceil", 1, 1, B_CEIL }, { "round", 1, 1, B_ROUND }, { "min", 2, 2, B_MIN }, { "max", 2, 2, B_MAX },
    { "rnd", 1, 1, B_RND }, { "seed", 1, 1, B_SEED }, { "toint", 1, 1, B_TOINT }, { "tofloat", 1, 1, B_TOFLOAT }, { "str", 1, 1, B_STR },
    { "num", 1, 1, B_NUM }, { "isnum", 1, 1, B_ISNUM }, { "len", 1, 1, B_LEN }, { "substr", 3, 3, B_SUBSTR }, { "find", 2, 2, B_FIND },
    { "chr", 1, 1, B_CHR }, { "ord", 1, 1, B_ORD }, { "upper", 1, 1, B_UPPER }, { "lower", 1, 1, B_LOWER }, { "ticks", 0, 0, B_TICKS },
    { "sleep", 1, 1, B_SLEEP }, { "exit", 0, 0, B_EXIT },
    { "window", 2, 3, B_WINDOW }, { "color", 3, 3, B_COLOR }, { "clear", 0, 0, B_CLEAR }, { "pixel", 2, 2, B_PIXEL },
    { "line", 4, 4, B_LINE }, { "rect", 4, 4, B_RECT }, { "fillrect", 4, 4, B_FRECT }, { "circle", 3, 3, B_CIRCLE },
    { "fillcircle", 3, 3, B_FCIRCLE }, { "text", 3, 3, B_TEXT }, { "flip", 0, 0, B_FLIP }, { "key", 0, 0, B_KEY },
    { "click", 0, 0, B_CLICK }, { "mousex", 0, 0, B_MOUSEX }, { "mousey", 0, 0, B_MOUSEY },
    { "band", 2, 2, B_BAND }, { "bor", 2, 2, B_BOR }, { "bxor", 2, 2, B_BXOR }, { "shl", 2, 2, B_SHL }, { "shr", 2, 2, B_SHR }, { "bnot", 1, 1, B_BNOT },
    /* nur in Treibern (Treiber-Kompilieren, siehe kernel/mcdrv.h) */
    { "inb", 1, 1, B_INB }, { "inw", 1, 1, B_INW }, { "inl", 1, 1, B_INL },
    { "outb", 2, 2, B_OUTB }, { "outw", 2, 2, B_OUTW }, { "outl", 2, 2, B_OUTL },
    { "pci_lesen", 4, 4, B_PCIR }, { "pci_schreiben", 5, 5, B_PCIW },
    { "cursor", 1, 1, B_ZEIGER }, { "maus_senden", 3, 3, B_MAUSS }, { "taste_senden", 1, 1, B_TASTES }, { "warte_ms", 1, 1, B_WARTE },
    { 0, 0, 0, 0 }
};

static inline int mc_ist_keyword(const char* s, int len) {
    for (int i = 0; mc_keywords[i]; i++) {
        const char* k = mc_keywords[i]; int n = 0;
        while (k[n] && n < len && k[n] == s[n]) n++;
        if (!k[n] && n == len) return 1;
    }
    return 0;
}
static inline int mc_ist_builtin(const char* s, int len) {
    for (int i = 0; mc_builtins[i].name; i++) {
        const char* k = mc_builtins[i].name; int n = 0;
        while (k[n] && n < len && k[n] == s[n]) n++;
        if (!k[n] && n == len) return 1;
    }
    return 0;
}

static struct {
    const char* s; int p, len, ln, col0;       /* Quelltext, Position, Laenge, Zeile, Position des Zeilenanfangs */
    int tk, tkline, tkcol, tkstart, tkstart_ln, tkstart_col0, lastline;
    int64_t tki; double tkf; char tks[MC_TOKLEN]; int tkslen;
    int fail;
} L;

static void mc_cerr(const char* m) {
    if (!mc.err[0]) { mc_set_err(m, L.tkline, L.tkcol); }
    L.fail = 1; L.tk = T_EOF;
}
static inline int mc_pk(int o) { return (L.p + o < L.len) ? (unsigned char)L.s[L.p + o] : 0; }
static inline int mc_alpha(int c) { return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || c == '_'; }
static inline int mc_digit(int c) { return c >= '0' && c <= '9'; }

static void mc_lex(void) {
    L.lastline = L.tkline;
    if (L.fail) { L.tk = T_EOF; return; }
    for (;;) {
        int c = mc_pk(0);
        if (c == '\n') { L.p++; L.ln++; L.col0 = L.p; }
        else if (c == ' ' || c == '\t' || c == '\r') L.p++;
        else if (c == '/' && mc_pk(1) == '/') { while (mc_pk(0) && mc_pk(0) != '\n') L.p++; }
        else if (c == '/' && mc_pk(1) == '*') {
            int sl = L.ln; L.p += 2;
            while (mc_pk(0) && !(mc_pk(0) == '*' && mc_pk(1) == '/')) { if (mc_pk(0) == '\n') { L.ln++; L.col0 = L.p + 1; } L.p++; }
            if (!mc_pk(0)) { L.tkline = sl; L.tkcol = 1; mc_cerr("Kommentar nicht beendet (fehlendes */)"); return; }
            L.p += 2;
        } else break;
    }
    L.tkstart = L.p; L.tkstart_ln = L.ln; L.tkstart_col0 = L.col0;
    L.tkline = L.ln; L.tkcol = L.p - L.col0 + 1;
    int c = mc_pk(0);
    if (!c) { L.tk = T_EOF; return; }
    if (mc_digit(c) || (c == '.' && mc_digit(mc_pk(1)))) {
        if (c == '0' && (mc_pk(1) == 'x' || mc_pk(1) == 'X')) {
            L.p += 2; int64_t v = 0; int n = 0;
            for (;;) { int d = mc_pk(0), x;
                if (d >= '0' && d <= '9') x = d - '0'; else if (d >= 'a' && d <= 'f') x = d - 'a' + 10; else if (d >= 'A' && d <= 'F') x = d - 'A' + 10; else break;
                v = (v << 4) | x; n++; L.p++; }
            if (!n) { mc_cerr("Ungueltige Hexadezimalzahl"); return; }
            L.tk = T_INT; L.tki = v; return;
        }
        int st = L.p, fl = 0;
        while (mc_digit(mc_pk(0))) L.p++;
        if (mc_pk(0) == '.' && mc_digit(mc_pk(1))) { fl = 1; L.p++; while (mc_digit(mc_pk(0))) L.p++; }
        else if (mc_pk(0) == '.' && !mc_alpha(mc_pk(1)) && mc_pk(1) != '.') { fl = 1; L.p++; }
        if ((mc_pk(0) == 'e' || mc_pk(0) == 'E') && (mc_digit(mc_pk(1)) || ((mc_pk(1) == '-' || mc_pk(1) == '+') && mc_digit(mc_pk(2))))) {
            fl = 1; L.p += 2; while (mc_digit(mc_pk(0))) L.p++;
        }
        char buf[64]; int n = L.p - st; if (n > 60) { mc_cerr("Zahl zu lang"); return; }
        for (int i = 0; i < n; i++) buf[i] = L.s[st + i];
        buf[n] = 0;
        if (fl) { L.tk = T_FLT; L.tkf = w_strtod_ex(buf, 0, 0); }
        else {
            int64_t v = 0; int ueber = 0;
            for (int i = 0; i < n; i++) { if (v > (INT64_MAX - 9) / 10) ueber = 1; v = v * 10 + (buf[i] - '0'); }
            if (ueber) { L.tk = T_FLT; L.tkf = w_strtod_ex(buf, 0, 0); } else { L.tk = T_INT; L.tki = v; }
        }
        return;
    }
    if (mc_alpha(c)) {
        int n = 0;
        while (mc_alpha(mc_pk(0)) || mc_digit(mc_pk(0))) { if (n < MC_NAME - 1) L.tks[n] = (char)mc_pk(0); n++; L.p++; }
        if (n > MC_NAME - 1) { mc_cerr("Name zu lang (hoechstens 23 Zeichen)"); return; }
        L.tks[n] = 0; L.tkslen = n;
        for (int i = 0; mc_keywords[i]; i++) if (mc_eq(L.tks, mc_keywords[i])) { L.tk = K_INT + i; return; }
        L.tk = T_ID; return;
    }
    if (c == '"') {
        int n = 0; L.p++;
        for (;;) {
            int d = mc_pk(0);
            if (!d || d == '\n') { mc_cerr("Text nicht beendet (fehlendes \")"); return; }
            L.p++;
            if (d == '"') break;
            if (d == '\\') {
                int e = mc_pk(0); L.p++;
                if (e == 'n') d = '\n'; else if (e == 't') d = '\t'; else if (e == '"') d = '"'; else if (e == '\\') d = '\\';
                else if (e == 'r') d = '\r'; else if (e == '0') d = 0;
                else { mc_cerr("Unbekannte Escape-Folge im Text (erlaubt: \\n \\t \\\" \\\\)"); return; }
            }
            if (n >= MC_TOKLEN - 1) { mc_cerr("Text zu lang (hoechstens 500 Zeichen im Quelltext)"); return; }
            L.tks[n++] = (char)d;
        }
        L.tks[n] = 0; L.tkslen = n; L.tk = T_STR; return;
    }
    if (c == '\'') {
        int d = mc_pk(1), adv = 2;
        if (d == '\\') { int e = mc_pk(2); adv = 3; d = e == 'n' ? '\n' : e == 't' ? '\t' : e == '\\' ? '\\' : e == '\'' ? '\'' : e == '0' ? 0 : -1; }
        if (d < 0 || mc_pk(adv) != '\'') { mc_cerr("Ungueltiges Zeichen-Literal (Beispiel: 'A')"); return; }
        L.p += adv + 1; L.tk = T_INT; L.tki = d; return;
    }
    L.p++;
    int n = mc_pk(0);
    switch (c) {
        case '=': if (n == '=') { L.p++; L.tk = T_EQ; } else L.tk = '='; return;
        case '!': if (n == '=') { L.p++; L.tk = T_NE; } else L.tk = '!'; return;
        case '<': if (n == '=') { L.p++; L.tk = T_LE; } else L.tk = '<'; return;
        case '>': if (n == '=') { L.p++; L.tk = T_GE; } else L.tk = '>'; return;
        case '&': if (n == '&') { L.p++; L.tk = T_AND; return; } mc_cerr("Einzelnes & gibt es nicht (meinten Sie &&?)"); return;
        case '|': if (n == '|') { L.p++; L.tk = T_OR; return; } mc_cerr("Einzelnes | gibt es nicht (meinten Sie ||?)"); return;
        case '+': if (n == '+') { L.p++; L.tk = T_INC; } else if (n == '=') { L.p++; L.tk = T_PLUSEQ; } else L.tk = '+'; return;
        case '-': if (n == '-') { L.p++; L.tk = T_DEC; } else if (n == '=') { L.p++; L.tk = T_MINUSEQ; } else L.tk = '-'; return;
        case '*': if (n == '=') { L.p++; L.tk = T_STAREQ; } else L.tk = '*'; return;
        case '/': if (n == '=') { L.p++; L.tk = T_SLASHEQ; } else L.tk = '/'; return;
        case '%': if (n == '=') { L.p++; L.tk = T_PERCEQ; } else L.tk = '%'; return;
        case '(': case ')': case '{': case '}': case '[': case ']': case ';': case ',': L.tk = c; return;
    }
    mc_cerr("Unbekanntes Zeichen im Quelltext");
}

/* ═══════════════ Uebersetzer: Code ═══════════════ */
static mc_sym C_loc[MC_LOC_MAX]; static int C_nloc, C_maxloc, C_depth, C_infunc, C_fnidx, C_rettype, C_nest;
static mc_sym C_gl[MC_GLOB_MAX]; static int C_ngl;
static struct { int cont; int brk[MC_BRK_MAX]; int nbrk; } C_loop[MC_LOOP_MAX]; static int C_nloop;

static int mc_emit(int op, int a, int b) {
    if (mc.ncode >= MC_CODE_MAX) { mc_cerr("Programm zu gross"); return 0; }
    mc_ins* i = &mc.code[mc.ncode];
    i->op = (uint8_t)op; i->a = a; i->b = (uint8_t)b; i->line = (uint16_t)(L.lastline > 65535 ? 65535 : L.lastline);
    return mc.ncode++;
}
static void mc_patch(int at, int ziel) { if (at >= 0 && at < mc.ncode) mc.code[at].a = ziel; }

static int mc_kon_add(mc_v v) {
    if (mc.nkon >= MC_CONST_MAX) { mc_cerr("Zu viele Konstanten im Programm"); return 0; }
    mc.kon[mc.nkon] = v; return mc.nkon++;
}

static void mc_next(void) { mc_lex(); }
static int mc_accept(int t) { if (L.tk == t) { mc_next(); return 1; } return 0; }
static void mc_expect(int t, const char* msg) {
    if (L.tk == t) { mc_next(); return; }
    if (t == ';' || t == ')' || t == ']') L.tkline = L.lastline;      /* Fehler in der Zeile davor melden */
    mc_cerr(msg);
}

static int mc_find_loc(const char* n) { for (int i = C_nloc - 1; i >= 0; i--) if (mc_eq(C_loc[i].name, n)) return i; return -1; }
static int mc_find_gl(const char* n) { for (int i = 0; i < C_ngl; i++) if (mc_eq(C_gl[i].name, n)) return i; return -1; }
static int mc_find_fn(const char* n) { for (int i = 0; i < mc.nfn; i++) if (mc_eq(mc.fn[i].name, n)) return i; return -1; }
static int mc_builtin_idx(const char* n) { for (int i = 0; mc_builtins[i].name; i++) if (mc_eq(mc_builtins[i].name, n)) return i; return -1; }

static int mc_decl_var(const char* name, int type, int arr) {   /* Rueckgabe: Symbol-Zeiger-Ersatz: 1 lokal, 2 global; schreibt Slot in *nur ueber C_* */
    if (C_depth == 0 && !C_infunc) {
        if (mc_find_gl(name) >= 0) { mc_cerr("Variable ist schon deklariert"); return -1; }
        if (C_ngl >= MC_GLOB_MAX) { mc_cerr("Zu viele globale Variablen"); return -1; }
        mc_cpy(C_gl[C_ngl].name, name, MC_NAME); C_gl[C_ngl].slot = C_ngl; C_gl[C_ngl].type = (uint8_t)type; C_gl[C_ngl].arr = (uint8_t)arr; C_gl[C_ngl].depth = 0;
        mc.nglob = C_ngl + 1;
        return 1000000 + C_ngl++;
    }
    for (int i = C_nloc - 1; i >= 0 && C_loc[i].depth >= C_depth; i--)
        if (mc_eq(C_loc[i].name, name)) { mc_cerr("Variable ist in diesem Block schon deklariert"); return -1; }
    if (C_nloc >= MC_LOC_MAX) { mc_cerr("Zu viele lokale Variablen"); return -1; }
    mc_cpy(C_loc[C_nloc].name, name, MC_NAME); C_loc[C_nloc].slot = C_nloc; C_loc[C_nloc].type = (uint8_t)type; C_loc[C_nloc].arr = (uint8_t)arr; C_loc[C_nloc].depth = C_depth;
    C_nloc++; if (C_nloc > C_maxloc) C_maxloc = C_nloc;
    return C_nloc - 1;
}

static void mc_assign(void);

static void mc_name_load(const char* name) {
    int i = mc_find_loc(name);
    if (i >= 0) { mc_emit(OP_LOADL, C_loc[i].slot, 0); return; }
    i = mc_find_gl(name);
    if (i >= 0) { mc_emit(OP_LOADG, i, 0); return; }
    mc_cerr("Unbekannte Variable (mit z.B. 'int x = 0;' deklarieren)");
}

static void mc_call(const char* name) {            /* Aktuelles Token ist '(' */
    char nm[MC_NAME]; mc_cpy(nm, name, MC_NAME);
    int callline = L.tkline;
    mc_next();
    int nargs = 0;
    if (L.tk != ')') {
        for (;;) {
            mc_assign(); nargs++;
            if (nargs > 250) { mc_cerr("Zu viele Argumente"); return; }
            if (!mc_accept(',')) break;
        }
    }
    mc_expect(')', "')' erwartet nach den Argumenten");
    if (L.fail) return;
    int fi = mc_find_fn(nm);
    if (fi < 0) {
        int bi = mc_builtin_idx(nm);
        if (bi >= 0) {
            if (nargs < mc_builtins[bi].min || nargs > mc_builtins[bi].max) {
                char m[MC_FEHLER_LEN]; m[0] = 0; mc_cpy(m, nm, 40);
                int l = mc_len(m); mc_cpy(m + l, ": falsche Anzahl Argumente", MC_FEHLER_LEN - l);
                mc_cerr(m); return;
            }
            mc_emit(OP_CALLB, mc_builtins[bi].id, nargs); return;
        }
        if (mc.nfn >= MC_FUNC_MAX) { mc_cerr("Zu viele Funktionen"); return; }
        fi = mc.nfn++;
        mc_cpy(mc.fn[fi].name, nm, MC_NAME); mc.fn[fi].defined = 0; mc.fn[fi].call_line = callline; mc.fn[fi].nparams = -1;
    } else if (mc.fn[fi].defined && mc.fn[fi].nparams != nargs) {
        mc_cerr("Falsche Anzahl Argumente beim Aufruf dieser Funktion"); return;
    }
    mc_emit(OP_CALL, fi, nargs);
}

static void mc_primary(void) {
    if (++C_nest > 60) { mc_cerr("Ausdruck zu tief verschachtelt"); C_nest--; return; }
    switch (L.tk) {
        case T_INT:
            if (L.tki >= -2000000000LL && L.tki <= 2000000000LL) mc_emit(OP_PUSHI, (int)L.tki, 0);
            else { mc_v v; v.t = MT_INT; v.u.i = L.tki; mc_emit(OP_PUSHK, mc_kon_add(v), 0); }
            mc_next(); break;
        case T_FLT: { mc_v v; v.t = MT_FLT; v.u.f = L.tkf; mc_emit(OP_PUSHK, mc_kon_add(v), 0); mc_next(); break; }
        case K_PI: { mc_v v; v.t = MT_FLT; v.u.f = W_PI; mc_emit(OP_PUSHK, mc_kon_add(v), 0); mc_next(); break; }
        case K_TRUE: mc_emit(OP_PUSHI, 1, 0); mc_next(); break;
        case K_FALSE: mc_emit(OP_PUSHI, 0, 0); mc_next(); break;
        case T_STR: {
            int h = mc_str_from(L.tks, (uint32_t)L.tkslen, 1);
            if (h < 0) { mc_cerr("Zu viel Text im Programm"); break; }
            mc_emit(OP_PUSHS, h, 0); mc_next(); break;
        }
        case '(': mc_next(); mc_assign(); mc_expect(')', "')' erwartet"); break;
        case T_ID: {
            char nm[MC_NAME]; mc_cpy(nm, L.tks, MC_NAME);
            mc_next();
            if (L.tk == '(') mc_call(nm); else mc_name_load(nm);
            break;
        }
        default:
            mc_cerr("Ausdruck erwartet");
    }
    C_nest--;
}

static void mc_postfix(void) {
    mc_primary();
    while (!L.fail && L.tk == '[') {
        mc_next(); mc_assign(); mc_expect(']', "']' erwartet");
        mc_emit(OP_ALOAD, 0, 0);
    }
}

static void mc_unary(void) {
    if (++C_nest > 60) { mc_cerr("Ausdruck zu tief verschachtelt"); C_nest--; return; }
    if (L.tk == '-') { mc_next(); mc_unary(); mc_emit(OP_NEG, 0, 0); }
    else if (L.tk == '+') { mc_next(); mc_unary(); }
    else if (L.tk == '!') { mc_next(); mc_unary(); mc_emit(OP_NOT, 0, 0); }
    else mc_postfix();
    C_nest--;
}
static void mc_mul(void) {
    mc_unary();
    while (!L.fail && (L.tk == '*' || L.tk == '/' || L.tk == '%')) {
        int t = L.tk; mc_next(); mc_unary();
        mc_emit(t == '*' ? OP_MUL : t == '/' ? OP_DIV : OP_MOD, 0, 0);
    }
}
static void mc_add(void) {
    mc_mul();
    while (!L.fail && (L.tk == '+' || L.tk == '-')) {
        int t = L.tk; mc_next(); mc_mul();
        mc_emit(t == '+' ? OP_ADD : OP_SUB, 0, 0);
    }
}
static void mc_rel(void) {
    mc_add();
    while (!L.fail && (L.tk == '<' || L.tk == '>' || L.tk == T_LE || L.tk == T_GE)) {
        int t = L.tk; mc_next(); mc_add();
        mc_emit(t == '<' ? OP_LT : t == '>' ? OP_GT : t == T_LE ? OP_LE : OP_GE, 0, 0);
    }
}
static void mc_equ(void) {
    mc_rel();
    while (!L.fail && (L.tk == T_EQ || L.tk == T_NE)) {
        int t = L.tk; mc_next(); mc_rel();
        mc_emit(t == T_EQ ? OP_EQ : OP_NE, 0, 0);
    }
}
static void mc_and(void) {
    mc_equ();
    if (L.tk == T_AND) {
        int sprung[16], n = 0;
        while (!L.fail && L.tk == T_AND && n < 16) { mc_next(); sprung[n++] = mc_emit(OP_JFK, 0, 0); mc_equ(); }
        for (int i = 0; i < n; i++) mc_patch(sprung[i], mc.ncode);
        mc_emit(OP_TOBOOL, 0, 0);
    }
}
static void mc_or(void) {
    mc_and();
    if (L.tk == T_OR) {
        int sprung[16], n = 0;
        while (!L.fail && L.tk == T_OR && n < 16) { mc_next(); sprung[n++] = mc_emit(OP_JTK, 0, 0); mc_and(); }
        for (int i = 0; i < n; i++) mc_patch(sprung[i], mc.ncode);
        mc_emit(OP_TOBOOL, 0, 0);
    }
}

static int mc_is_assign_op(int t) { return t == '=' || t == T_PLUSEQ || t == T_MINUSEQ || t == T_STAREQ || t == T_SLASHEQ || t == T_PERCEQ; }

/* Zuweisung (rechtsassoziativ). Linke Seite: Name oder Name[index]; Wert bleibt auf dem Stapel. */
static void mc_assign(void) {
    if (L.tk == T_ID || L.tk == T_INC || L.tk == T_DEC) {
        int s_start = L.tkstart, s_ln = L.tkstart_ln, s_col0 = L.tkstart_col0, s_code = mc.ncode, s_last = L.lastline;
        int pre = 0;
        if (L.tk == T_INC || L.tk == T_DEC) { pre = L.tk; mc_next(); if (L.tk != T_ID) { mc_cerr("Variable nach ++/-- erwartet"); return; } }
        char nm[MC_NAME]; mc_cpy(nm, L.tks, MC_NAME);
        mc_next();
        int li = mc_find_loc(nm), gi = li < 0 ? mc_find_gl(nm) : -1;
        const mc_sym* sym = li >= 0 ? &C_loc[li] : gi >= 0 ? &C_gl[gi] : 0;
        int element = 0, ok = 0;
        if (sym && L.tk == '[' && sym->arr) {
            mc_name_load(nm); mc_next(); mc_assign(); mc_expect(']', "']' erwartet"); element = 1; ok = 1;
        } else if (sym && L.tk != '[' && L.tk != '(') ok = 1;
        if (L.fail) return;
        if (!sym && L.tk != '(' && (mc_is_assign_op(L.tk) || L.tk == T_INC || L.tk == T_DEC || pre)) { mc_cerr("Unbekannte Variable (mit z.B. 'int x = 0;' deklarieren)"); return; }
        if (ok && (pre || mc_is_assign_op(L.tk) || L.tk == T_INC || L.tk == T_DEC)) {
            if (!element && sym->arr) { mc_cerr("Ein ganzes Feld kann nicht zugewiesen werden (nur einzelne Elemente)"); return; }
            int stype = element ? 0 : sym->type;
            int is_loc = li >= 0;
            int slot = is_loc ? C_loc[li].slot : gi;
            int op = 0;                                  /* Rechenoperation fuer += usw. */
            int incdec = pre ? pre : (L.tk == T_INC || L.tk == T_DEC) ? L.tk : 0;
            int at = L.tk;
            if (incdec) { if (!pre) mc_next(); op = incdec == T_INC ? OP_ADD : OP_SUB; }
            else { mc_next(); op = at == T_PLUSEQ ? OP_ADD : at == T_MINUSEQ ? OP_SUB : at == T_STAREQ ? OP_MUL : at == T_SLASHEQ ? OP_DIV : at == T_PERCEQ ? OP_MOD : -1; }
            if (element) {
                if (op >= 0) { mc_emit(OP_DUP2, 0, 0); mc_emit(OP_ALOAD, 0, 0); }
                if (incdec) mc_emit(OP_PUSHI, 1, 0); else mc_assign();
                if (op >= 0) mc_emit(op, 0, 0);
                mc_emit(OP_ASTORE, 0, 0);
            } else {
                if (op >= 0) mc_emit(is_loc ? OP_LOADL : OP_LOADG, slot, 0);
                if (incdec) mc_emit(OP_PUSHI, 1, 0); else mc_assign();
                if (op >= 0) mc_emit(op, 0, 0);
                mc_emit(is_loc ? OP_STOREL : OP_STOREG, slot, stype);
            }
            return;
        }
        /* keine Zuweisung: zurueck auf den Anfang und als normalen Ausdruck lesen */
        L.p = s_start; L.ln = s_ln; L.col0 = s_col0; mc.ncode = s_code; L.lastline = s_last;
        mc_lex();
    }
    mc_or();
}


/* ═══════════════ Uebersetzer: Anweisungen ═══════════════ */
static void mc_statement(void);
static void mc_block(void);

static int mc_type_of(int tk) { return tk == K_INT ? MY_INT : tk == K_FLOAT ? MY_FLT : tk == K_STRING ? MY_STR : tk == K_VAR ? MY_VAR : MY_VOID; }

static void mc_default_wert(int type) {
    if (type == MY_FLT) { mc_v v; v.t = MT_FLT; v.u.f = 0.0; mc_emit(OP_PUSHK, mc_kon_add(v), 0); }
    else if (type == MY_STR) mc_emit(OP_PUSHS, mc.empty, 0);
    else mc_emit(OP_PUSHI, 0, 0);
}

/* "type name ..." (Typ und Name sind schon gelesen; aktuelles Token danach). Ein Aufruf je Variable. */
static void mc_var_rest(int type, const char* name) {
    char nm[MC_NAME]; mc_cpy(nm, name, MC_NAME);
    if (type == MY_VOID) { mc_cerr("'void' ist nur fuer Funktionen erlaubt"); return; }
    if (L.tk == '[') {                                  /* Feld */
        mc_next();
        if (L.tk == ']') {                              /* Feld mit Anfangswerten: int a[] = {1,2,3}; */
            mc_next();
            if (L.tk != '=') { mc_cerr("Bei 'a[]' muessen Anfangswerte folgen: int a[] = {1, 2, 3};"); return; }
            mc_next();
            if (L.tk != '{') { mc_cerr("'{' mit Anfangswerten erwartet"); return; }
            mc_next();
            int n = 0, mark = mc.ncode;
            mc_emit(OP_PUSHI, 0, 0);                    /* Platzhalter fuer die Groesse */
            mc_emit(OP_ARRNEW, 0, type);
            if (L.tk != '}') for (;;) {
                mc_emit(OP_DUP, 0, 0); mc_emit(OP_PUSHI, n, 0); mc_assign(); mc_emit(OP_ASTORE, 0, 0); mc_emit(OP_POP, 0, 0);
                n++;
                if (L.fail || !mc_accept(',')) break;
                if (L.tk == '}') break;
            }
            mc_expect('}', "'}' oder ',' erwartet");
            mc.code[mark].a = n;
        } else {
            mc_assign(); mc_expect(']', "']' erwartet");
            mc_emit(OP_ARRNEW, 0, type);
        }
        int s = mc_decl_var(nm, type, 1);
        if (s < 0) return;
        if (s >= 1000000) mc_emit(OP_STOREG, s - 1000000, MY_VAR); else mc_emit(OP_STOREL, s, MY_VAR);
        mc_emit(OP_POP, 0, 0);
        return;
    }
    if (mc_accept('=')) mc_assign(); else mc_default_wert(type);
    if (L.fail) return;
    int s = mc_decl_var(nm, type, 0);
    if (s < 0) return;
    if (s >= 1000000) mc_emit(OP_STOREG, s - 1000000, type); else mc_emit(OP_STOREL, s, type);
    mc_emit(OP_POP, 0, 0);
}

static void mc_function(int rettype, const char* name) {      /* aktuelles Token: '(' */
    char nm[MC_NAME]; mc_cpy(nm, name, MC_NAME);
    if (C_depth != 0 || C_infunc) { mc_cerr("Funktionen koennen nur ausserhalb von Bloecken und anderen Funktionen stehen"); return; }
    if (mc_builtin_idx(nm) >= 0) { mc_cerr("Dieser Name gehoert zu einer eingebauten Funktion"); return; }
    int fi = mc_find_fn(nm);
    if (fi >= 0 && mc.fn[fi].defined) { mc_cerr("Funktion ist schon definiert"); return; }
    if (fi < 0) {
        if (mc.nfn >= MC_FUNC_MAX) { mc_cerr("Zu viele Funktionen"); return; }
        fi = mc.nfn++; mc_cpy(mc.fn[fi].name, nm, MC_NAME); mc.fn[fi].call_line = 0; mc.fn[fi].nparams = -1; mc.fn[fi].defined = 0;
    }
    mc_next();
    int skip = mc_emit(OP_JMP, 0, 0);
    int main_max = C_maxloc;
    C_infunc = 1; C_fnidx = fi; C_rettype = rettype; C_nloc = 0; C_maxloc = 0; C_depth = 1;
    int np = 0;
    int convl[64], convt[64], nconv = 0;
    if (L.tk == K_VOID) { mc_next(); }
    else if (L.tk != ')') for (;;) {
        int t = L.tk;
        if (t != K_INT && t != K_FLOAT && t != K_STRING && t != K_VAR) { mc_cerr("Parametertyp erwartet (int, float, string oder var)"); return; }
        mc_next();
        if (L.tk != T_ID) { mc_cerr("Parametername erwartet"); return; }
        int isarr = 0;
        char pn[MC_NAME]; mc_cpy(pn, L.tks, MC_NAME);
        mc_next();
        if (L.tk == '[') { mc_next(); mc_expect(']', "']' erwartet (Feldparameter: int a[])"); isarr = 1; }
        int s = mc_decl_var(pn, mc_type_of(t), isarr);
        if (s < 0) return;
        if (!isarr && mc_type_of(t) != MY_VAR && nconv < 64) { convl[nconv] = s; convt[nconv] = mc_type_of(t); nconv++; }
        np++;
        if (!mc_accept(',')) break;
    }
    mc_expect(')', "')' nach den Parametern erwartet");
    if (L.fail) return;
    if (mc.fn[fi].nparams >= 0 && mc.fn[fi].nparams != np) { mc_cerr("Parameterzahl passt nicht zu einem frueheren Aufruf"); return; }
    mc.fn[fi].nparams = (int16_t)np; mc.fn[fi].defined = 1; mc.fn[fi].ret = (uint8_t)rettype;
    mc.fn[fi].entry = mc.ncode;
    int enter = mc_emit(OP_ENTER, 0, 0);
    for (int i = 0; i < nconv; i++) mc_emit(OP_CONVL, convl[i], convt[i]);
    if (L.tk != '{') { mc_cerr("'{' erwartet (Funktionsrumpf)"); return; }
    mc_block();
    mc_emit(OP_PUSHNONE, 0, 0); mc_emit(OP_RET, 0, MY_VOID);
    mc.code[enter].a = C_maxloc; mc.fn[fi].nlocals = (int16_t)C_maxloc;
    mc_patch(skip, mc.ncode);
    C_infunc = 0; C_depth = 0; C_nloc = 0; C_maxloc = main_max;
}

static void mc_block(void) {
    mc_expect('{', "'{' erwartet");
    int saved = C_nloc; C_depth++;
    while (!L.fail && L.tk != '}' && L.tk != T_EOF) mc_statement();
    if (L.tk != '}') mc_cerr("'}' fehlt am Ende des Blocks");
    else mc_next();
    C_depth--; C_nloc = saved;
}

static void mc_decl_statement(void) {                           /* aktuelles Token: Typ */
    int type = mc_type_of(L.tk);
    mc_next();
    if (L.tk != T_ID) { mc_cerr("Name erwartet"); return; }
    char nm[MC_NAME]; mc_cpy(nm, L.tks, MC_NAME);
    mc_next();
    if (L.tk == '(') { mc_function(type, nm); return; }
    for (;;) {
        mc_var_rest(type, nm);
        if (L.fail) return;
        if (mc_accept(',')) {
            if (L.tk != T_ID) { mc_cerr("Name erwartet"); return; }
            mc_cpy(nm, L.tks, MC_NAME); mc_next();
        } else break;
    }
    mc_expect(';', "';' erwartet");
}

static void mc_cond_klammer(void) {
    mc_expect('(', "'(' erwartet");
    mc_assign();
    mc_expect(')', "')' erwartet");
}

static void mc_statement(void) {
    if (++C_nest > 60) { mc_cerr("Anweisungen zu tief verschachtelt"); C_nest--; return; }
    switch (L.tk) {
        case ';': mc_next(); break;
        case '{': mc_block(); break;
        case K_INT: case K_FLOAT: case K_STRING: case K_VAR: case K_VOID: mc_decl_statement(); break;
        case K_IF: {
            mc_next(); mc_cond_klammer();
            int jz = mc_emit(OP_JZ, 0, 0);
            { int saved = C_nloc; C_depth++; mc_statement(); C_depth--; C_nloc = saved; }
            if (L.tk == K_ELSE) {
                mc_next();
                int jend = mc_emit(OP_JMP, 0, 0);
                mc_patch(jz, mc.ncode);
                { int saved = C_nloc; C_depth++; mc_statement(); C_depth--; C_nloc = saved; }
                mc_patch(jend, mc.ncode);
            } else mc_patch(jz, mc.ncode);
            break;
        }
        case K_WHILE: {
            mc_next();
            if (C_nloop >= MC_LOOP_MAX) { mc_cerr("Schleifen zu tief verschachtelt"); break; }
            int start = mc.ncode;
            mc_cond_klammer();
            int jz = mc_emit(OP_JZ, 0, 0);
            C_loop[C_nloop].cont = start; C_loop[C_nloop].nbrk = 0; C_nloop++;
            { int saved = C_nloc; C_depth++; mc_statement(); C_depth--; C_nloc = saved; }
            mc_emit(OP_JMP, start, 0);
            C_nloop--;
            mc_patch(jz, mc.ncode);
            for (int i = 0; i < C_loop[C_nloop].nbrk; i++) mc_patch(C_loop[C_nloop].brk[i], mc.ncode);
            break;
        }
        case K_FOR: {
            mc_next();
            if (C_nloop >= MC_LOOP_MAX) { mc_cerr("Schleifen zu tief verschachtelt"); break; }
            mc_expect('(', "'(' erwartet");
            int saved = C_nloc; C_depth++;
            if (L.tk == ';') mc_next();
            else if (L.tk == K_INT || L.tk == K_FLOAT || L.tk == K_STRING || L.tk == K_VAR) {
                int type = mc_type_of(L.tk); mc_next();
                if (L.tk != T_ID) { mc_cerr("Name erwartet"); break; }
                char nm[MC_NAME]; mc_cpy(nm, L.tks, MC_NAME); mc_next();
                mc_var_rest(type, nm);
                mc_expect(';', "';' erwartet");
            } else { mc_assign(); mc_emit(OP_POP, 0, 0); mc_expect(';', "';' erwartet"); }
            int cond = mc.ncode, jz = -1;
            if (L.tk != ';') { mc_assign(); jz = mc_emit(OP_JZ, 0, 0); }
            mc_expect(';', "';' erwartet");
            int jbody = mc_emit(OP_JMP, 0, 0);
            int upd = mc.ncode;
            if (L.tk != ')') { mc_assign(); mc_emit(OP_POP, 0, 0); }
            mc_expect(')', "')' erwartet");
            mc_emit(OP_JMP, cond, 0);
            mc_patch(jbody, mc.ncode);
            C_loop[C_nloop].cont = upd; C_loop[C_nloop].nbrk = 0; C_nloop++;
            { int s2 = C_nloc; C_depth++; mc_statement(); C_depth--; C_nloc = s2; }
            mc_emit(OP_JMP, upd, 0);
            C_nloop--;
            if (jz >= 0) mc_patch(jz, mc.ncode);
            for (int i = 0; i < C_loop[C_nloop].nbrk; i++) mc_patch(C_loop[C_nloop].brk[i], mc.ncode);
            C_depth--; C_nloc = saved;
            break;
        }
        case K_BREAK:
            mc_next();
            if (C_nloop == 0) { mc_cerr("'break' ausserhalb einer Schleife"); break; }
            if (C_loop[C_nloop - 1].nbrk >= MC_BRK_MAX) { mc_cerr("Zu viele 'break' in einer Schleife"); break; }
            C_loop[C_nloop - 1].brk[C_loop[C_nloop - 1].nbrk++] = mc_emit(OP_JMP, 0, 0);
            mc_expect(';', "';' erwartet");
            break;
        case K_CONTINUE:
            mc_next();
            if (C_nloop == 0) { mc_cerr("'continue' ausserhalb einer Schleife"); break; }
            mc_emit(OP_JMP, C_loop[C_nloop - 1].cont, 0);
            mc_expect(';', "';' erwartet");
            break;
        case K_RETURN:
            mc_next();
            if (!C_infunc) { mc_cerr("'return' nur innerhalb einer Funktion"); break; }
            if (L.tk == ';') {
                if (C_rettype != MY_VOID) { mc_cerr("Diese Funktion muss mit 'return Wert;' einen Wert liefern"); break; }
                mc_emit(OP_PUSHNONE, 0, 0);
            } else {
                if (C_rettype == MY_VOID) { mc_cerr("Eine 'void'-Funktion darf keinen Wert liefern"); break; }
                mc_assign();
            }
            mc_emit(OP_RET, 0, C_rettype);
            mc_expect(';', "';' erwartet");
            break;
        default:
            mc_assign(); mc_emit(OP_POP, 0, 0);
            if (L.tk == '=' && !L.fail) { mc_cerr("Links vom '=' muss eine Variable oder ein Feldelement stehen (Texte sind nicht veraenderbar)"); break; }
            if (L.tk != ';' && !L.fail) { L.tkline = L.lastline; mc_cerr("';' erwartet (oder ein Operator fehlt)"); break; }
            mc_expect(';', "';' erwartet");
    }
    C_nest--;
}

static int mc_compile(const char* text, int len) {
    mc.err[0] = 0; mc.err_line = 0; mc.err_col = 0; mc.compiling = 1;
    mc.ncode = 0; mc.nkon = 0; mc.nfn = 0; mc.nglob = 0; mc.sp = 0; mc.base = 0; mc.pc = 0; mc.nframes = 0;
    mc.sa_top = 0; mc.aa_top = 0; mc.st_scan = 0; mc.ar_scan = 0; mc.state = MC_DONE; mc.waiting_sleep = 0;
    for (uint32_t i = 0; i < MC_STRTAB_MAX; i++) mc.st[i].used = 0;
    for (uint32_t i = 0; i < MC_ARRTAB_MAX; i++) mc.ar[i].used = 0;
    mc.empty = mc_str_from("", 0, 1);
    C_nloc = C_maxloc = C_depth = C_infunc = C_ngl = C_nloop = C_nest = 0;
    L.s = text; L.p = 0; L.len = len; L.ln = 1; L.col0 = 0; L.fail = 0; L.tkline = 1; L.tkcol = 1; L.lastline = 1;
    int enter = mc_emit(OP_ENTER, 0, 0);
    mc_lex();
    while (!L.fail && L.tk != T_EOF) mc_statement();
    mc_emit(OP_HALT, 0, 0);
    mc.code[enter].a = C_maxloc;
    if (!L.fail) {
        for (int i = 0; i < mc.nfn; i++) if (!mc.fn[i].defined) {
            char m[MC_FEHLER_LEN]; m[0] = 0;
            mc_cpy(m, "Funktion '", 20); int l = mc_len(m); mc_cpy(m + l, mc.fn[i].name, 30); l = mc_len(m);
            mc_cpy(m + l, "' wird aufgerufen, ist aber nirgends definiert", MC_FEHLER_LEN - l);
            mc_set_err(m, mc.fn[i].call_line, 1);
            L.fail = 1; break;
        }
    }
    mc.compiling = 0;
    if (L.fail || mc.err[0]) return -1;
    mc.rng = 88172645463325252ull; mc.state = MC_RUN;
    return 0;
}

/* ═══════════════ Uebersetztes Programm sichern / laden ═══════════════
 * mc_export(): schreibt das zuletzt erfolgreich uebersetzte Programm (Code, Konstanten, Funktionen, Textkonstanten) in `out`.
 *   Rueckgabe: Laenge in Bytes, -1 = passt nicht in max / nicht exportierbar.
 * mc_import(): Gegenstueck; mc_init() muss vorher gelaufen sein. 0 = ok, -1 = Daten ungueltig.
 * Die Daten sind an diese Programmversion gebunden (Magic "MCBC0001", Strukturgroessen werden mitgeprueft). */
#define MC_EXP_MAGIC "MCBC0001"
static inline int mc_export(uint8_t* out, int max) {
    uint32_t nstr = 0, sbytes = 0;
    for (uint32_t i = 0; i < MC_STRTAB_MAX; i++) if (mc.st[i].used) {
        if (!mc.st[i].pinned || i != nstr) return -1;          /* beim Uebersetzen entstehen nur feste Texte, lueckenlos ab Handle 0 */
        nstr++; sbytes += 4 + mc.st[i].len;
    }
    uint64_t need = 8 + 9 * 4 + (uint64_t)mc.ncode * sizeof(mc_ins) + (uint64_t)mc.nkon * sizeof(mc_v) + (uint64_t)mc.nfn * sizeof(mc_fn) + sbytes;
    if (need > (uint64_t)max) return -1;
    uint8_t* p = out;
    for (int i = 0; i < 8; i++) *p++ = (uint8_t)MC_EXP_MAGIC[i];
    uint32_t h[9] = { (uint32_t)mc.ncode, (uint32_t)mc.nkon, (uint32_t)mc.nfn, (uint32_t)mc.nglob, nstr, sbytes,
                      (uint32_t)sizeof(mc_ins), (uint32_t)sizeof(mc_v), (uint32_t)sizeof(mc_fn) };
    for (int i = 0; i < 9; i++) { mc_wr32(p, h[i]); p += 4; }
    const uint8_t* q = (const uint8_t*)mc.code; for (uint64_t i = 0; i < (uint64_t)mc.ncode * sizeof(mc_ins); i++) *p++ = q[i];
    q = (const uint8_t*)mc.kon;  for (uint64_t i = 0; i < (uint64_t)mc.nkon * sizeof(mc_v); i++) *p++ = q[i];
    q = (const uint8_t*)mc.fn;   for (uint64_t i = 0; i < (uint64_t)mc.nfn * sizeof(mc_fn); i++) *p++ = q[i];
    for (uint32_t i = 0; i < nstr; i++) {
        mc_wr32(p, mc.st[i].len); p += 4;
        const char* t = (const char*)(mc.sa + mc.st[i].off); for (uint32_t k = 0; k < mc.st[i].len; k++) *p++ = (uint8_t)t[k];
    }
    return (int)(p - out);
}
static inline int mc_import(const uint8_t* d, int len) {
    if (len < 8 + 36) return -1;
    for (int i = 0; i < 8; i++) if (d[i] != (uint8_t)MC_EXP_MAGIC[i]) return -1;
    uint32_t h[9]; for (int i = 0; i < 9; i++) h[i] = mc_rd32(d + 8 + i * 4);
    if (h[6] != sizeof(mc_ins) || h[7] != sizeof(mc_v) || h[8] != sizeof(mc_fn)) return -1;
    if (h[0] < 2 || h[0] > MC_CODE_MAX || h[1] > MC_CONST_MAX || h[2] > MC_FUNC_MAX || h[3] > MC_GLOB_MAX || h[4] < 1 || h[4] > MC_STRTAB_MAX) return -1;
    uint64_t need = 8 + 36 + (uint64_t)h[0] * sizeof(mc_ins) + (uint64_t)h[1] * sizeof(mc_v) + (uint64_t)h[2] * sizeof(mc_fn) + h[5];
    if (need > (uint64_t)len) return -1;
    const uint8_t* p = d + 44;
    mc.err[0] = 0; mc.err_line = 0; mc.err_col = 0; mc.compiling = 1;
    mc.ncode = (int)h[0]; mc.nkon = (int)h[1]; mc.nfn = (int)h[2]; mc.nglob = (int)h[3];
    mc.sp = 0; mc.base = 0; mc.pc = 0; mc.nframes = 0;
    mc.sa_top = 0; mc.aa_top = 0; mc.st_scan = 0; mc.ar_scan = 0; mc.waiting_sleep = 0;
    for (uint32_t i = 0; i < MC_STRTAB_MAX; i++) mc.st[i].used = 0;
    for (uint32_t i = 0; i < MC_ARRTAB_MAX; i++) mc.ar[i].used = 0;
    uint8_t* z = (uint8_t*)mc.code; for (uint64_t i = 0; i < (uint64_t)h[0] * sizeof(mc_ins); i++) z[i] = *p++;
    z = (uint8_t*)mc.kon;  for (uint64_t i = 0; i < (uint64_t)h[1] * sizeof(mc_v); i++) z[i] = *p++;
    z = (uint8_t*)mc.fn;   for (uint64_t i = 0; i < (uint64_t)h[2] * sizeof(mc_fn); i++) z[i] = *p++;
    const uint8_t* ende = d + len;
    for (uint32_t i = 0; i < h[4]; i++) {
        if (p + 4 > ende) { mc.compiling = 0; return -1; }
        uint32_t l = mc_rd32(p); p += 4;
        if (p + l > ende) { mc.compiling = 0; return -1; }
        int hd = mc_str_from((const char*)p, l, 1); p += l;
        if (hd != (int)i) { mc.compiling = 0; return -1; }
    }
    mc.empty = 0;                                   /* der leere Text ist beim Uebersetzen immer der erste */
    mc.compiling = 0;
    mc.rng = 88172645463325252ull; mc.state = MC_RUN;
    return 0;
}

/* ═══════════════ Laufzeit ═══════════════ */
static const char* mc_typname(const mc_v* v) { return v->t == MT_INT ? "int" : v->t == MT_FLT ? "float" : v->t == MT_STR ? "Text" : v->t == MT_ARR ? "Feld" : "nichts"; }

static inline int mc_is_num(const mc_v* v) { return v->t == MT_INT || v->t == MT_FLT; }
static inline double mc_as_d(const mc_v* v) { return v->t == MT_INT ? (double)v->u.i : v->u.f; }
static inline int mc_truth(const mc_v* v) { return v->t == MT_INT ? v->u.i != 0 : v->t == MT_FLT ? v->u.f != 0.0 : v->t == MT_STR ? mc.st[v->u.i].len != 0 : v->t == MT_ARR; }

static int mc_rt_err(const char* m) { mc_set_err(m, mc.code[mc.pc > 0 ? mc.pc - 1 : 0].line, 0); mc.state = MC_ERROR; return MC_ERROR; }
static int mc_rt_err2(const char* a, const char* b) {
    char m[MC_FEHLER_LEN]; m[0] = 0; mc_cpy(m, a, 60); int l = mc_len(m); mc_cpy(m + l, b, MC_FEHLER_LEN - l);
    return mc_rt_err(m);
}

/* Wert in den deklarierten Typ bringen; 0 = ok, sonst Fehlertext */
static const char* mc_coerce(mc_v* v, int type) {
    switch (type) {
        case MY_INT:
            if (v->t == MT_INT) return 0;
            if (v->t == MT_FLT) { double f = v->u.f; if (!(f > -9.2e18 && f < 9.2e18)) return "Zahl zu gross fuer int"; v->u.i = (int64_t)f; v->t = MT_INT; return 0; }
            return "Typfehler: int erwartet";
        case MY_FLT:
            if (v->t == MT_FLT) return 0;
            if (v->t == MT_INT) { v->u.f = (double)v->u.i; v->t = MT_FLT; return 0; }
            return "Typfehler: float erwartet";
        case MY_STR:
            return v->t == MT_STR ? 0 : "Typfehler: Text (string) erwartet";
        case MY_VOID: return 0;
        default:
            if (v->t == MT_NONE) return "Die Funktion liefert keinen Wert";
            return 0;
    }
}

static int mc_text_len(const mc_v* v, char* nb) {      /* Laenge der Textform; Zahlen werden in nb gebaut */
    if (v->t == MT_STR) return (int)mc.st[v->u.i].len;
    if (v->t == MT_INT) return mc_itoa(nb, v->u.i);
    if (v->t == MT_FLT) return mc_fmt_flt(nb, v->u.f);
    return -1;
}
static const char* mc_text_ptr(const mc_v* v, const char* nb) { return v->t == MT_STR ? mc_str_ptr((int)v->u.i) : nb; }

static int mc_cmp_str(int a, int b) {
    uint32_t la = mc.st[a].len, lb = mc.st[b].len; const uint8_t* pa = mc.sa + mc.st[a].off; const uint8_t* pb = mc.sa + mc.st[b].off;
    uint32_t n = la < lb ? la : lb;
    for (uint32_t i = 0; i < n; i++) if (pa[i] != pb[i]) return pa[i] < pb[i] ? -1 : 1;
    return la < lb ? -1 : la > lb ? 1 : 0;
}

static void mc_print_val(const mc_v* v, int tief) {
    char nb[48];
    if (v->t == MT_STR) { mc.host.out(mc_str_ptr((int)v->u.i), (int)mc.st[v->u.i].len); }
    else if (v->t == MT_INT || v->t == MT_FLT) { int n = mc_text_len(v, nb); mc.host.out(nb, n); }
    else if (v->t == MT_ARR) {
        mc_arr* a = &mc.ar[v->u.i]; mc.host.out("[", 1);
        for (uint32_t i = 0; i < a->n; i++) {
            if (i >= 100) { mc.host.out(", ...", 5); break; }
            if (i) mc.host.out(", ", 2);
            mc_v e = mc.aa[a->off + i];
            if (e.t == MT_STR) { mc.host.out("\"", 1); mc_print_val(&e, tief + 1); mc.host.out("\"", 1); }
            else if (e.t == MT_ARR && tief >= 3) mc.host.out("[...]", 5);
            else mc_print_val(&e, tief + 1);
        }
        mc.host.out("]", 1);
    } else mc.host.out("(nichts)", 8);
}

static uint64_t mc_rand(void) { uint64_t x = mc.rng; x ^= x << 13; x ^= x >> 7; x ^= x << 17; mc.rng = x; return x; }

static int mc_to_int(const mc_v* v, int64_t* out) {
    if (v->t == MT_INT) { *out = v->u.i; return 1; }
    if (v->t == MT_FLT) { double f = v->u.f; if (!(f > -9.2e18 && f < 9.2e18)) return 0; *out = (int64_t)f; return 1; }
    return 0;
}

#define MC_PUSH_INT(x) do { mc.stack[mc.sp].t = MT_INT; mc.stack[mc.sp].u.i = (x); mc.sp++; } while (0)
#define MC_PUSH_FLT(x) do { mc.stack[mc.sp].t = MT_FLT; mc.stack[mc.sp].u.f = (x); mc.sp++; } while (0)

/* Eingebaute Funktion. Rueckgabe -1 = weiter, sonst Zustand (MC_ERROR/MC_WAIT_INPUT/MC_SLEEP/MC_DONE) */
static int mc_builtin(int id, int na) {
    mc_v* a = &mc.stack[mc.sp - na];
    int64_t i0 = 0, i1 = 0, i2 = 0, i3 = 0;
    char nb[48];
    switch (id) {
        case B_PRINT: case B_WRITE:
            for (int i = 0; i < na; i++) { if (i && id == B_PRINT) mc.host.out(" ", 1); mc_print_val(&a[i], 0); }
            if (id == B_PRINT) mc.host.out("\n", 1);
            mc.sp -= na; mc.stack[mc.sp].t = MT_NONE; mc.sp++; return -1;
        case B_INPUT:
            if (na == 1) mc_print_val(&a[0], 0);
            mc.sp -= na; mc.state = MC_WAIT_INPUT; return MC_WAIT_INPUT;
        case B_CLS: mc.host.gfx(MG_CLS, 0, 0, 0, 0, 0); mc.sp -= na; mc.stack[mc.sp].t = MT_NONE; mc.sp++; return -1;
        case B_ABS:
            if (a[0].t == MT_INT) { int64_t v = a[0].u.i; mc.sp--; MC_PUSH_INT(v < 0 ? -v : v); return -1; }
            if (a[0].t == MT_FLT) { double v = a[0].u.f; mc.sp--; MC_PUSH_FLT(v < 0 ? -v : v); return -1; }
            return mc_rt_err("abs: Zahl erwartet");
        case B_SQRT: case B_SIN: case B_COS: case B_TAN: case B_ATAN: case B_EXP: case B_LOG: {
            if (!mc_is_num(&a[0])) return mc_rt_err("Zahl erwartet");
            double x = mc_as_d(&a[0]), r = 0;
            if (id == B_SQRT) { if (x < 0) return mc_rt_err("sqrt: Wurzel aus negativer Zahl"); r = w_sqrt(x); }
            else if (id == B_SIN) r = w_sin(x); else if (id == B_COS) r = w_cos(x); else if (id == B_TAN) r = w_tan(x);
            else if (id == B_ATAN) r = w_atan(x); else if (id == B_EXP) r = w_exp(x);
            else { if (x <= 0) return mc_rt_err("log: Zahl muss groesser als 0 sein"); r = w_log(x); }
            mc.sp--; MC_PUSH_FLT(r); return -1;
        }
        case B_ATAN2: case B_POW: {
            if (!mc_is_num(&a[0]) || !mc_is_num(&a[1])) return mc_rt_err("Zahlen erwartet");
            double x = mc_as_d(&a[0]), y = mc_as_d(&a[1]);
            double r = id == B_ATAN2 ? w_atan2(x, y) : w_pow(x, y);
            mc.sp -= 2; MC_PUSH_FLT(r); return -1;
        }
        case B_FLOOR: case B_CEIL: case B_ROUND: {
            if (a[0].t == MT_INT) return -1;
            if (a[0].t != MT_FLT) return mc_rt_err("Zahl erwartet");
            double x = a[0].u.f, r = id == B_FLOOR ? w_floor(x) : id == B_CEIL ? w_ceil(x) : w_round(x);
            if (!(r > -9.2e18 && r < 9.2e18)) return mc_rt_err("Zahl zu gross");
            mc.sp--; MC_PUSH_INT((int64_t)r); return -1;
        }
        case B_MIN: case B_MAX: {
            if (!mc_is_num(&a[0]) || !mc_is_num(&a[1])) return mc_rt_err("Zahlen erwartet");
            int lt = mc_as_d(&a[0]) < mc_as_d(&a[1]);
            if (a[0].t == MT_INT && a[1].t == MT_INT) lt = a[0].u.i < a[1].u.i;
            mc_v r = (id == B_MIN) ? (lt ? a[0] : a[1]) : (lt ? a[1] : a[0]);
            mc.sp -= 2; mc.stack[mc.sp++] = r; return -1;
        }
        case B_RND:
            if (!mc_to_int(&a[0], &i0) || i0 <= 0) return mc_rt_err("rnd(n): n muss eine Zahl groesser als 0 sein");
            mc.sp--; MC_PUSH_INT((int64_t)(mc_rand() % (uint64_t)i0)); return -1;
        case B_SEED:
            if (!mc_to_int(&a[0], &i0)) return mc_rt_err("seed: Zahl erwartet");
            mc.rng = (uint64_t)i0 * 2654435761ull + 88172645463325252ull; if (!mc.rng) mc.rng = 1;
            mc.sp--; mc.stack[mc.sp].t = MT_NONE; mc.sp++; return -1;
        case B_TOINT:
            if (a[0].t == MT_INT) return -1;
            if (a[0].t == MT_FLT) { if (!mc_to_int(&a[0], &i0)) return mc_rt_err("Zahl zu gross"); mc.sp--; MC_PUSH_INT(i0); return -1; }
            return mc_rt_err("toint: Zahl erwartet (Text mit num() umwandeln)");
        case B_TOFLOAT:
            if (a[0].t == MT_FLT) return -1;
            if (a[0].t == MT_INT) { double f = (double)a[0].u.i; mc.sp--; MC_PUSH_FLT(f); return -1; }
            return mc_rt_err("tofloat: Zahl erwartet (Text mit num() umwandeln)");
        case B_STR: {
            if (a[0].t == MT_STR) return -1;
            int n = mc_text_len(&a[0], nb);
            if (n < 0) return mc_rt_err("str: Zahl oder Text erwartet");
            int h = mc_str_from(nb, (uint32_t)n, 0);
            if (h < 0) return mc_rt_err("Kein Speicher fuer Text");
            mc.sp--; mc.stack[mc.sp].t = MT_STR; mc.stack[mc.sp].u.i = h; mc.sp++; return -1;
        }
        case B_NUM: case B_ISNUM: {
            if (a[0].t != MT_STR) return mc_rt_err("Text erwartet");
            const char* s = mc_str_ptr((int)a[0].u.i); int n = (int)mc.st[a[0].u.i].len;
            char buf[64]; int bl = 0;
            while (n > 0 && (*s == ' ' || *s == '\t')) { s++; n--; }
            while (n > 0 && (s[n - 1] == ' ' || s[n - 1] == '\t' || s[n - 1] == '\r' || s[n - 1] == '\n')) n--;
            if (n > 60) n = 0;
            for (int i = 0; i < n; i++) buf[bl++] = s[i];
            buf[bl] = 0;
            const char* e = buf; int fl = 0;
            for (int i = 0; i < bl; i++) if (buf[i] == '.' || buf[i] == 'e' || buf[i] == 'E') fl = 1;
            double d = bl ? w_strtod_ex(buf, &e, 0) : 0.0;
            int ok = bl > 0 && e != buf && *e == 0;
            mc.sp--;
            if (id == B_ISNUM) { MC_PUSH_INT(ok ? 1 : 0); return -1; }
            if (!ok) { MC_PUSH_INT(0); return -1; }
            if (fl) { MC_PUSH_FLT(d); return -1; }
            { int64_t v = 0; int neg = 0, i = 0; if (buf[0] == '-') { neg = 1; i = 1; } else if (buf[0] == '+') i = 1;
              for (; buf[i]; i++) v = v * 10 + (buf[i] - '0');
              MC_PUSH_INT(neg ? -v : v); }
            return -1;
        }
        case B_LEN:
            if (a[0].t == MT_STR) { int64_t n = mc.st[a[0].u.i].len; mc.sp--; MC_PUSH_INT(n); return -1; }
            if (a[0].t == MT_ARR) { int64_t n = mc.ar[a[0].u.i].n; mc.sp--; MC_PUSH_INT(n); return -1; }
            return mc_rt_err("len: Text oder Feld erwartet");
        case B_SUBSTR: {
            if (a[0].t != MT_STR || !mc_to_int(&a[1], &i1) || !mc_to_int(&a[2], &i2)) return mc_rt_err("substr(text, start, anzahl): falsche Argumente");
            int64_t n = mc.st[a[0].u.i].len;
            if (i1 < 0) { i1 = 0; }
            if (i1 > n) { i1 = n; }
            if (i2 < 0) { i2 = 0; }
            if (i2 > n - i1) { i2 = n - i1; }
            int h = mc_str_new((uint32_t)i2, 0);
            if (h < 0) return mc_rt_err("Kein Speicher fuer Text");
            const char* src = mc_str_ptr((int)a[0].u.i) + i1; char* d = (char*)(mc.sa + mc.st[h].off);
            for (int64_t i = 0; i < i2; i++) d[i] = src[i];
            mc.sp -= 3; mc.stack[mc.sp].t = MT_STR; mc.stack[mc.sp].u.i = h; mc.sp++; return -1;
        }
        case B_FIND: {
            if (a[0].t != MT_STR || a[1].t != MT_STR) return mc_rt_err("find(text, suche): Texte erwartet");
            const char* s = mc_str_ptr((int)a[0].u.i); const char* t = mc_str_ptr((int)a[1].u.i);
            int64_t n = mc.st[a[0].u.i].len, m = mc.st[a[1].u.i].len, r = -1;
            for (int64_t i = 0; i + m <= n && r < 0; i++) { int64_t k = 0; while (k < m && s[i + k] == t[k]) k++; if (k == m) r = i; }
            mc.sp -= 2; MC_PUSH_INT(r); return -1;
        }
        case B_CHR: {
            if (!mc_to_int(&a[0], &i0) || i0 < 0 || i0 > 255) return mc_rt_err("chr: Zahl von 0 bis 255 erwartet");
            char c = (char)i0; int h = mc_str_from(&c, 1, 0);
            if (h < 0) return mc_rt_err("Kein Speicher fuer Text");
            mc.sp--; mc.stack[mc.sp].t = MT_STR; mc.stack[mc.sp].u.i = h; mc.sp++; return -1;
        }
        case B_ORD: {
            if (a[0].t != MT_STR) return mc_rt_err("ord: Text erwartet");
            int64_t v = mc.st[a[0].u.i].len ? (uint8_t)mc_str_ptr((int)a[0].u.i)[0] : 0;
            mc.sp--; MC_PUSH_INT(v); return -1;
        }
        case B_UPPER: case B_LOWER: {
            if (a[0].t != MT_STR) return mc_rt_err("Text erwartet");
            uint32_t n = mc.st[a[0].u.i].len; int h = mc_str_new(n, 0);
            if (h < 0) return mc_rt_err("Kein Speicher fuer Text");
            const char* s = mc_str_ptr((int)a[0].u.i); char* d = (char*)(mc.sa + mc.st[h].off);
            for (uint32_t i = 0; i < n; i++) { char c = s[i];
                if (id == B_UPPER && c >= 'a' && c <= 'z') c = (char)(c - 32); else if (id == B_LOWER && c >= 'A' && c <= 'Z') c = (char)(c + 32);
                d[i] = c; }
            mc.sp--; mc.stack[mc.sp].t = MT_STR; mc.stack[mc.sp].u.i = h; mc.sp++; return -1;
        }
        case B_TICKS: { int64_t t = (int64_t)mc.host.ticks(); MC_PUSH_INT(t); return -1; }
        case B_SLEEP:
            if (!mc_to_int(&a[0], &i0) || i0 < 0) return mc_rt_err("sleep(ms): Zahl erwartet");
            mc.sp--; mc.stack[mc.sp].t = MT_NONE; mc.sp++;
            mc.wake = mc.host.ticks() + (uint64_t)i0; mc.waiting_sleep = 1; mc.state = MC_SLEEP; return MC_SLEEP;
        case B_EXIT: mc.sp -= na; mc.state = MC_DONE; return MC_DONE;
        case B_BAND: case B_BOR: case B_BXOR: case B_SHL: case B_SHR: {
            if (!mc_to_int(&a[0], &i0) || !mc_to_int(&a[1], &i1)) return mc_rt_err("Bit-Funktion: ganze Zahlen erwartet");
            uint64_t x = (uint64_t)i0, y = (uint64_t)i1, r = 0;
            if (id == B_BAND) r = x & y; else if (id == B_BOR) r = x | y; else if (id == B_BXOR) r = x ^ y;
            else if (id == B_SHL) r = (i1 < 0 || i1 > 63) ? 0 : x << i1;
            else r = (i1 < 0 || i1 > 63) ? (i0 < 0 ? ~0ull : 0) : (uint64_t)(i0 >> i1);       /* shr: arithmetisch */
            mc.sp -= 2; MC_PUSH_INT((int64_t)r); return -1;
        }
        case B_BNOT:
            if (!mc_to_int(&a[0], &i0)) return mc_rt_err("bnot: ganze Zahl erwartet");
            mc.sp--; MC_PUSH_INT(~i0); return -1;
        case B_INB: case B_INW: case B_INL: case B_OUTB: case B_OUTW: case B_OUTL: case B_PCIR: case B_PCIW:
        case B_MAUSS: case B_TASTES: case B_WARTE:
            return mc_rt_err("Diese Funktion gibt es nur in Treibern (Kompilieren als Treiber)");
        default: break;
    }
    /* Grafik und Eingabe */
    for (int i = 0; i < na; i++) {
        int64_t v = 0;
        if ((id == B_TEXT || id == B_WINDOW) && i == 2) continue;
        if (!mc_to_int(&a[i], &v)) return mc_rt_err("Grafikbefehl: Zahlen erwartet");
        if (i == 0) i0 = v; else if (i == 1) i1 = v; else if (i == 2) i2 = v; else i3 = v;
    }
    int op = 0, r;
    switch (id) {
        case B_WINDOW: op = MG_WINDOW; break; case B_COLOR: op = MG_COLOR; break; case B_CLEAR: op = MG_CLEAR; break;
        case B_PIXEL: op = MG_PIXEL; break; case B_LINE: op = MG_LINE; break; case B_RECT: op = MG_RECT; break;
        case B_FRECT: op = MG_FRECT; break; case B_CIRCLE: op = MG_CIRCLE; break; case B_FCIRCLE: op = MG_FCIRCLE; break;
        case B_TEXT: op = MG_TEXT; break; case B_FLIP: op = MG_FLIP; break; case B_KEY: op = MG_KEY; break;
        case B_ZEIGER: op = MG_ZEIGER; break; case B_CLICK: op = MG_CLICK; break; case B_MOUSEX: op = MG_MOUSEX; break; case B_MOUSEY: op = MG_MOUSEY; break;
        default: return mc_rt_err("Unbekannte eingebaute Funktion");
    }
    if (id == B_TEXT) {
        char tb[48]; int n = mc_text_len(&a[2], tb);
        if (n < 0) return mc_rt_err("text: Zahl oder Text erwartet");
        char tmp[256]; int k = n > 250 ? 250 : n; const char* p = mc_text_ptr(&a[2], tb);
        for (int i = 0; i < k; i++) tmp[i] = p[i];
        tmp[k] = 0;
        r = mc.host.gfx(op, (int)i0, (int)i1, 0, 0, tmp);
    } else if (id == B_WINDOW && na == 3) {
        char tmp[64]; int k = 0;
        if (a[2].t != MT_STR) return mc_rt_err("window: Titel muss ein Text sein");
        { const char* p = mc_str_ptr((int)a[2].u.i); while (p[k] && k < 60) { tmp[k] = p[k]; k++; } tmp[k] = 0; }
        r = mc.host.gfx(op, (int)i0, (int)i1, 0, 0, tmp);
    } else r = mc.host.gfx(op, (int)i0, (int)i1, (int)i2, (int)i3, 0);
    if (r == MG_KEIN_FENSTER) return mc_rt_err("Kein Grafikfenster: zuerst window(breite, hoehe) aufrufen");
    mc.sp -= na;
    if (op == MG_KEY || op == MG_CLICK || op == MG_MOUSEX || op == MG_MOUSEY) MC_PUSH_INT(r);
    else { mc.stack[mc.sp].t = MT_NONE; mc.sp++; }
    if (op == MG_FLIP) { mc.state = MC_RUN; return MC_SLEEP; }       /* kurz abgeben, damit die Oberflaeche reagiert */
    return -1;
}

static inline int mc_arith(int op) {
    mc_v* b = &mc.stack[mc.sp - 1]; mc_v* a = &mc.stack[mc.sp - 2];
    if (op == OP_ADD && (a->t == MT_STR || b->t == MT_STR)) {
        char na[48], nbf[48];
        int la = mc_text_len(a, na), lb = mc_text_len(b, nbf);
        if (la < 0 || lb < 0) return mc_rt_err("Text kann nur mit Zahlen oder Text verkettet werden");
        int h = mc_str_new((uint32_t)(la + lb), 0);
        if (h < 0) return mc_rt_err("Kein Speicher fuer Text");
        a = &mc.stack[mc.sp - 2]; b = &mc.stack[mc.sp - 1];
        char* d = (char*)(mc.sa + mc.st[h].off); const char* pa = mc_text_ptr(a, na); const char* pb = mc_text_ptr(b, nbf);
        for (int i = 0; i < la; i++) d[i] = pa[i];
        for (int i = 0; i < lb; i++) d[la + i] = pb[i];
        mc.sp--; mc.stack[mc.sp - 1].t = MT_STR; mc.stack[mc.sp - 1].u.i = h;
        return -1;
    }
    if (!mc_is_num(a) || !mc_is_num(b)) {
        if (a->t == MT_NONE || b->t == MT_NONE) return mc_rt_err("Die Funktion liefert keinen Wert");
        return mc_rt_err2("Rechnen nicht moeglich mit: ", a->t == MT_INT || a->t == MT_FLT ? mc_typname(b) : mc_typname(a));
    }
    if (a->t == MT_INT && b->t == MT_INT) {
        int64_t x = a->u.i, y = b->u.i, r = 0;
        switch (op) {
            case OP_ADD: r = (int64_t)((uint64_t)x + (uint64_t)y); break;
            case OP_SUB: r = (int64_t)((uint64_t)x - (uint64_t)y); break;
            case OP_MUL: r = (int64_t)((uint64_t)x * (uint64_t)y); break;
            case OP_DIV: if (y == 0) return mc_rt_err("Division durch 0"); r = (y == -1) ? (int64_t)((uint64_t)0 - (uint64_t)x) : x / y; break;
            case OP_MOD: if (y == 0) return mc_rt_err("Modulo durch 0"); r = (y == -1) ? 0 : x % y; break;
        }
        mc.sp--; mc.stack[mc.sp - 1].t = MT_INT; mc.stack[mc.sp - 1].u.i = r;
        return -1;
    }
    double x = mc_as_d(a), y = mc_as_d(b), r = 0;
    switch (op) {
        case OP_ADD: r = x + y; break; case OP_SUB: r = x - y; break; case OP_MUL: r = x * y; break;
        case OP_DIV: if (y == 0.0) return mc_rt_err("Division durch 0"); r = x / y; break;
        case OP_MOD: if (y == 0.0) return mc_rt_err("Modulo durch 0"); r = w_fmod(x, y); break;
    }
    mc.sp--; mc.stack[mc.sp - 1].t = MT_FLT; mc.stack[mc.sp - 1].u.f = r;
    return -1;
}

static inline int mc_compare(int op) {
    mc_v* b = &mc.stack[mc.sp - 1]; mc_v* a = &mc.stack[mc.sp - 2];
    int r = 0;
    if (mc_is_num(a) && mc_is_num(b)) {
        if (a->t == MT_INT && b->t == MT_INT) { int64_t x = a->u.i, y = b->u.i; r = op == OP_EQ ? x == y : op == OP_NE ? x != y : op == OP_LT ? x < y : op == OP_LE ? x <= y : op == OP_GT ? x > y : x >= y; }
        else { double x = mc_as_d(a), y = mc_as_d(b); r = op == OP_EQ ? x == y : op == OP_NE ? x != y : op == OP_LT ? x < y : op == OP_LE ? x <= y : op == OP_GT ? x > y : x >= y; }
    } else if (a->t == MT_STR && b->t == MT_STR) {
        int c = mc_cmp_str((int)a->u.i, (int)b->u.i);
        r = op == OP_EQ ? c == 0 : op == OP_NE ? c != 0 : op == OP_LT ? c < 0 : op == OP_LE ? c <= 0 : op == OP_GT ? c > 0 : c >= 0;
    } else if (op == OP_EQ || op == OP_NE) {
        int gleich = (a->t == MT_ARR && b->t == MT_ARR && a->u.i == b->u.i);
        r = op == OP_EQ ? gleich : !gleich;
    } else return mc_rt_err2("Vergleich nicht moeglich: ", mc_typname(a) == mc_typname(b) ? mc_typname(a) : "verschiedene Typen");
    mc.sp--; mc.stack[mc.sp - 1].t = MT_INT; mc.stack[mc.sp - 1].u.i = r;
    return -1;
}

static void mc_input_geben(const char* s, int n) {
    int h = mc_str_from(s, (uint32_t)n, 0);
    if (h < 0) h = mc.empty;
    mc.stack[mc.sp].t = MT_STR; mc.stack[mc.sp].u.i = h; mc.sp++;
    mc.state = MC_RUN;
}

static int mc_step(int budget) {
    if (mc.state == MC_ERROR || mc.state == MC_DONE) return mc.state;
    if (mc.state == MC_WAIT_INPUT) return MC_WAIT_INPUT;
    if (mc.waiting_sleep) {
        if (mc.host.ticks() < mc.wake) return MC_SLEEP;
        mc.waiting_sleep = 0;
    }
    mc.state = MC_RUN;
    while (budget-- > 0) {
        const mc_ins* in = &mc.code[mc.pc++];
        switch (in->op) {
            case OP_PUSHI: MC_PUSH_INT(in->a); break;
            case OP_PUSHK: mc.stack[mc.sp++] = mc.kon[in->a]; break;
            case OP_PUSHS: mc.stack[mc.sp].t = MT_STR; mc.stack[mc.sp].u.i = in->a; mc.sp++; break;
            case OP_PUSHNONE: mc.stack[mc.sp].t = MT_NONE; mc.sp++; break;
            case OP_POP: mc.sp--; break;
            case OP_DUP: mc.stack[mc.sp] = mc.stack[mc.sp - 1]; mc.sp++; break;
            case OP_DUP2: mc.stack[mc.sp] = mc.stack[mc.sp - 2]; mc.stack[mc.sp + 1] = mc.stack[mc.sp - 1]; mc.sp += 2; break;
            case OP_LOADL: mc.stack[mc.sp++] = mc.stack[mc.base + in->a]; break;
            case OP_STOREL: {
                mc_v v = mc.stack[mc.sp - 1]; const char* e = mc_coerce(&v, in->b);
                if (e) return mc_rt_err(e);
                mc.stack[mc.sp - 1] = v; mc.stack[mc.base + in->a] = v; break;
            }
            case OP_LOADG: mc.stack[mc.sp++] = mc.glob[in->a]; break;
            case OP_STOREG: {
                mc_v v = mc.stack[mc.sp - 1]; const char* e = mc_coerce(&v, in->b);
                if (e) return mc_rt_err(e);
                mc.stack[mc.sp - 1] = v; mc.glob[in->a] = v; break;
            }
            case OP_CONVL: {
                mc_v v = mc.stack[mc.base + in->a]; const char* e = mc_coerce(&v, in->b);
                if (e) return mc_rt_err2("Parameter: ", e);
                mc.stack[mc.base + in->a] = v; break;
            }
            case OP_ADD: case OP_SUB: case OP_MUL: case OP_DIV: case OP_MOD: { int r = mc_arith(in->op); if (r != -1) return r; break; }
            case OP_NEG: {
                mc_v* v = &mc.stack[mc.sp - 1];
                if (v->t == MT_INT) v->u.i = (int64_t)((uint64_t)0 - (uint64_t)v->u.i);
                else if (v->t == MT_FLT) v->u.f = -v->u.f;
                else return mc_rt_err("Minus nur bei Zahlen moeglich");
                break;
            }
            case OP_NOT: { int t = mc_truth(&mc.stack[mc.sp - 1]); mc.stack[mc.sp - 1].t = MT_INT; mc.stack[mc.sp - 1].u.i = !t; break; }
            case OP_TOBOOL: { int t = mc_truth(&mc.stack[mc.sp - 1]); mc.stack[mc.sp - 1].t = MT_INT; mc.stack[mc.sp - 1].u.i = t; break; }
            case OP_EQ: case OP_NE: case OP_LT: case OP_LE: case OP_GT: case OP_GE: { int r = mc_compare(in->op); if (r != -1) return r; break; }
            case OP_JMP: mc.pc = in->a; break;
            case OP_JZ: { int t = mc_truth(&mc.stack[--mc.sp]); if (!t) mc.pc = in->a; break; }
            case OP_JFK: if (!mc_truth(&mc.stack[mc.sp - 1])) mc.pc = in->a; else mc.sp--; break;
            case OP_JTK: if (mc_truth(&mc.stack[mc.sp - 1])) mc.pc = in->a; else mc.sp--; break;
            case OP_ARRNEW: {
                int64_t n;
                if (!mc_to_int(&mc.stack[mc.sp - 1], &n)) return mc_rt_err("Feldgroesse muss eine Zahl sein");
                if (n < 0) return mc_rt_err("Feldgroesse darf nicht negativ sein");
                int h = mc_arr_new(n, in->b);
                if (h < 0) return mc_rt_err("Nicht genug Speicher fuer das Feld");
                mc.stack[mc.sp - 1].t = MT_ARR; mc.stack[mc.sp - 1].u.i = h; break;
            }
            case OP_ALOAD: {
                mc_v* ix = &mc.stack[mc.sp - 1]; mc_v* base = &mc.stack[mc.sp - 2];
                int64_t i;
                if (!mc_to_int(ix, &i)) return mc_rt_err("Index muss eine Zahl sein");
                if (base->t == MT_ARR) {
                    mc_arr* ar = &mc.ar[base->u.i];
                    if (i < 0 || i >= (int64_t)ar->n) { char m[MC_FEHLER_LEN]; m[0] = 0; mc_cpy(m, "Index ausserhalb des Feldes: ", 40); int l = mc_len(m); mc_itoa(m + l, i); l = mc_len(m); mc_cpy(m + l, " (Groesse ", MC_FEHLER_LEN - l); l = mc_len(m); l += mc_itoa(m + l, ar->n); mc_cpy(m + l, ")", MC_FEHLER_LEN - l); return mc_rt_err(m); }
                    mc_v e = mc.aa[ar->off + i];
                    mc.sp--; mc.stack[mc.sp - 1] = e;
                } else if (base->t == MT_STR) {
                    if (i < 0 || i >= (int64_t)mc.st[base->u.i].len) return mc_rt_err("Index ausserhalb des Textes");
                    char c = mc_str_ptr((int)base->u.i)[i];
                    int h = mc_str_from(&c, 1, 0);
                    if (h < 0) return mc_rt_err("Kein Speicher fuer Text");
                    mc.sp--; mc.stack[mc.sp - 1].t = MT_STR; mc.stack[mc.sp - 1].u.i = h;
                } else return mc_rt_err("Nur Felder und Texte haben einen Index [ ]");
                break;
            }
            case OP_ASTORE: {
                mc_v v = mc.stack[mc.sp - 1]; mc_v* ix = &mc.stack[mc.sp - 2]; mc_v* base = &mc.stack[mc.sp - 3];
                int64_t i;
                if (base->t != MT_ARR) return mc_rt_err("Nur Felder koennen veraendert werden (Texte nicht)");
                if (!mc_to_int(ix, &i)) return mc_rt_err("Index muss eine Zahl sein");
                mc_arr* ar = &mc.ar[base->u.i];
                if (i < 0 || i >= (int64_t)ar->n) { char m[MC_FEHLER_LEN]; m[0] = 0; mc_cpy(m, "Index ausserhalb des Feldes: ", 40); int l = mc_len(m); mc_itoa(m + l, i); l = mc_len(m); mc_cpy(m + l, " (Groesse ", MC_FEHLER_LEN - l); l = mc_len(m); l += mc_itoa(m + l, ar->n); mc_cpy(m + l, ")", MC_FEHLER_LEN - l); return mc_rt_err(m); }
                const char* e = mc_coerce(&v, ar->etype);
                if (e) return mc_rt_err(e);
                mc.aa[ar->off + i] = v;
                mc.sp -= 2; mc.stack[mc.sp - 1] = v; break;
            }
            case OP_CALL: {
                mc_fn* f = &mc.fn[in->a];
                if (in->b != f->nparams) return mc_rt_err("Falsche Anzahl Argumente beim Aufruf");
                if (mc.nframes >= MC_FRAME_MAX) return mc_rt_err("Rekursion zu tief (Funktion ruft sich zu oft selbst auf)");
                if (mc.sp + f->nlocals + 400 > MC_STACK_MAX) return mc_rt_err("Stapel voll (Rekursion zu tief?)");
                mc.fret[mc.nframes] = mc.pc; mc.fbase[mc.nframes] = mc.base; mc.nframes++;
                mc.base = mc.sp - in->b; mc.pc = f->entry; break;
            }
            case OP_CALLB: { int r = mc_builtin(in->a, in->b); if (r != -1) return r; break; }
            case OP_RET: {
                mc_v v = mc.stack[mc.sp - 1];
                const char* e = mc_coerce(&v, in->b);
                if (e) return mc_rt_err2("Rueckgabewert: ", e);
                mc.sp = mc.base; mc.stack[mc.sp++] = v;
                mc.nframes--; mc.pc = mc.fret[mc.nframes]; mc.base = mc.fbase[mc.nframes];
                break;
            }
            case OP_ENTER: {
                if (mc.sp + in->a + 400 > MC_STACK_MAX) return mc_rt_err("Stapel voll (Rekursion zu tief?)");
                int voll = mc.base + in->a;
                for (int i = mc.sp; i < voll; i++) { mc.stack[i].t = MT_INT; mc.stack[i].u.i = 0; }
                mc.sp = voll; break;
            }
            case OP_HALT: mc.state = MC_DONE; return MC_DONE;
            default: return mc_rt_err("Interner Fehler: unbekannter Befehl");
        }
        if (mc.waiting_sleep) return MC_SLEEP;
    }
    return MC_RUN;
}

/* ═══════════════ Treiber (C:\TREIBER) ═══════════════
 * Ein MiniC-Programm kann als Treiberdatei (.W95D, Klasse 3, siehe kernel/w95treiber.h) gespeichert werden.
 * Der Kernel fuehrt den Bytecode mit einer Ganzzahl-VM aus (kernel/mcdrv.c): kein float, keine Texte
 * (ausser festen Texten fuer print), keine Grafik/Eingabe/sleep; dafuer Port-Zugriff, PCI, Maus/Tastatur.
 * Pflicht: int init() (0 = Geraet gefunden), dazu entweder  void poll()  (Eingabegeraet)  oder
 * int sektoren(), int sektor_lesen(int lba, int p[]), int sektor_schreiben(int lba, int p[])  (Blockgeraet).
 */
static char mc_tr_meldung[MC_FEHLER_LEN];
static int  mc_tr_zeile;
static inline const char* mc_builtin_name_by_id(int id) { for (int i = 0; mc_builtins[i].name; i++) if (mc_builtins[i].id == id) return mc_builtins[i].name; return "?"; }
static inline int mc_tr_builtin_ok(int id) {
    switch (id) {
        case B_PRINT: case B_WRITE: case B_ABS: case B_MIN: case B_MAX: case B_LEN: case B_TICKS:
        case B_BAND: case B_BOR: case B_BXOR: case B_SHL: case B_SHR: case B_BNOT:
        case B_INB: case B_INW: case B_INL: case B_OUTB: case B_OUTW: case B_OUTL:
        case B_PCIR: case B_PCIW: case B_MAUSS: case B_TASTES: case B_WARTE: return 1;
        default: return 0;
    }
}
static inline const char* mc_tr_fehler(const char* a, const char* b, int zeile) {
    mc_tr_meldung[0] = 0; mc_cpy(mc_tr_meldung, a, 70); int l = mc_len(mc_tr_meldung); if (b) { mc_cpy(mc_tr_meldung + l, b, MC_FEHLER_LEN - l); }
    mc_tr_zeile = zeile; return mc_tr_meldung;
}
static inline int mc_tr_fn(const char* name, int np) {
    for (int i = 0; i < mc.nfn; i++) if (mc.fn[i].defined && mc_eq(mc.fn[i].name, name) && (np < 0 || mc.fn[i].nparams == np)) return i;
    return -1;
}
/* Prueft das zuletzt uebersetzte Programm auf Treibertauglichkeit. NULL = ok, sonst Fehlertext (Zeile in mc_tr_zeile). */
static inline const char* mc_treiber_pruefen(void) {
    for (int i = 0; i < mc.ncode; i++) {
        const mc_ins* in = &mc.code[i];
        if (in->op == OP_PUSHK && mc.kon[in->a].t == MT_FLT) return mc_tr_fehler("Kommazahlen (float) sind in Treibern nicht erlaubt", 0, in->line);
        if ((in->op == OP_STOREL || in->op == OP_STOREG || in->op == OP_CONVL || in->op == OP_RET || in->op == OP_ARRNEW) && in->b == MY_FLT)
            return mc_tr_fehler("float ist in Treibern nicht erlaubt (int benutzen)", 0, in->line);
        if (in->op == OP_ARRNEW && in->b != MY_INT) return mc_tr_fehler("In Treibern sind nur int-Felder erlaubt", 0, in->line);
        if (in->op == OP_CALLB && !mc_tr_builtin_ok(in->a)) return mc_tr_fehler("In Treibern nicht erlaubt: ", mc_builtin_name_by_id(in->a), in->line);
    }
    int fi = mc_tr_fn("init", 0);
    if (fi < 0) return mc_tr_fehler("Es fehlt:  int init() { ... return 0; }  (0 = Geraet gefunden)", 0, 0);
    int fp = mc_tr_fn("poll", 0), fl = mc_tr_fn("sektor_lesen", -1), fw = mc_tr_fn("sektor_schreiben", -1), fa = mc_tr_fn("sektoren", -1);
    if (fp >= 0 && (fl >= 0 || fw >= 0 || fa >= 0)) return mc_tr_fehler("poll() (Eingabegeraet) und sektor_*() (Blockgeraet) gehen nicht zusammen", 0, 0);
    if (fp < 0 && fl < 0 && fw < 0 && fa < 0) return mc_tr_fehler("Es fehlt  void poll()  (Eingabegeraet) oder  sektoren(), sektor_lesen(), sektor_schreiben()  (Blockgeraet)", 0, 0);
    if (fp < 0) {
        if (fl < 0 || fw < 0 || fa < 0) return mc_tr_fehler("Blockgeraet braucht sektoren(), sektor_lesen(lba, p[]) und sektor_schreiben(lba, p[])", 0, 0);
        if (mc.fn[fl].nparams != 2 || mc.fn[fw].nparams != 2) return mc_tr_fehler("sektor_lesen/sektor_schreiben brauchen genau 2 Parameter: (int lba, int p[])", 0, 0);
        if (mc.fn[fa].nparams != 0) return mc_tr_fehler("sektoren() hat keine Parameter", 0, 0);
    }
    return 0;
}

static inline uint32_t mc_tr_crc32(const uint8_t* d, uint32_t n) {
    uint32_t c = 0xFFFFFFFFu;
    for (uint32_t i = 0; i < n; i++) { c ^= d[i]; for (int b = 0; b < 8; b++) c = (c & 1) ? (0xEDB88320u ^ (c >> 1)) : (c >> 1); }
    return ~c;
}
/* Treiberdatei bauen: 80-Byte-Kopf (struct w95treiber_header) + Bytecode. Rueckgabe: Laenge, -1 = zu gross. */
static inline int mc_export_treiber(uint8_t* out, int max, const char* name, const char* version) {
    if (max < 200) return -1;
    int bl = mc_export(out + 80, max - 80);
    if (bl < 0 || bl > 250 * 1024) return -1;
    for (int i = 0; i < 80; i++) out[i] = 0;
    static const char mg[8] = { 'W', '9', '5', 'T', 'R', 'B', '1', 0 };
    for (int i = 0; i < 8; i++) out[i] = (uint8_t)mg[i];
    mc_wr32(out + 8, 1);                                  /* abi_version */
    mc_wr32(out + 12, 3);                                 /* TREIBERKLASSE_MINIC */
    for (int i = 0; i < 31 && name[i]; i++) out[16 + i] = (uint8_t)name[i];
    for (int i = 0; i < 15 && version[i]; i++) out[48 + i] = (uint8_t)version[i];
    mc_wr32(out + 64, 0); mc_wr32(out + 68, 0); mc_wr32(out + 72, 0);   /* einstiegspunkt, reloc_tabelle_offset, reloc_anzahl */
    mc_wr32(out + 76, mc_tr_crc32(out + 80, (uint32_t)bl));
    return 80 + bl;
}

#endif
