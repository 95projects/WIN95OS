/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
#include "mcdrv.h"
#include "mcbytecode.h"

/*
 * Ganzzahl-VM fuer MiniC-Treiber — siehe mcdrv.h. Fuehrt den Bytecode aus, den userlib/minickern.h
 * erzeugt (mc_export), aber ohne Fliesskomma. Zugelassen: Ganzzahlen, Ganzzahl-Felder, feste Texte
 * (nur fuer print/write und len), alle Kontrollstrukturen, Funktionen, Rekursion (begrenzt).
 *
 * Jeder Aufruf hat ein Befehls-Budget (Schutz vor Endlosschleifen im Treiber).
 */

#define MCD_STACK      2048
#define MCD_FRAMES     96
#define MCD_GLOB_MAX   400
#define MCD_ARR_MAX    64
#define MCD_ARENA      16384       /* Feldelemente (je 8 Byte) fuer ALLE Felder zusammen */
#define MCD_CODE_MAX   24000
#define MCD_CONST_MAX  2048
#define MCD_FUNC_MAX   200
#define MCD_STR_MAX    1024
#define MCD_LINE       150

typedef struct { uint8_t t; int64_t i; } v_t;
typedef struct { uint32_t off, n; } arr_t;

struct mcd {
    const struct mcd_host* host;
    mc_ins* code; int ncode;
    v_t* kon; int nkon;
    mc_fn* fn; int nfn;
    v_t* glob; int nglob;
    uint32_t* soff; uint32_t* slen; int nstr; char* sdata;
    v_t* stack; int sp, base, pc;
    int32_t fret[MCD_FRAMES], fbase[MCD_FRAMES]; int nframes;
    arr_t ar[MCD_ARR_MAX]; int nar; int64_t* arena; uint32_t arena_top;
    int nar_fest; uint32_t arena_fest;
    char err[120]; int err_line;
    char line[MCD_LINE + 1]; int linelen; char last[MCD_LINE + 1];
};

/* ───────────── kleine Hilfen (kein libc) ───────────── */
static void scpy(char* d, const char* s, int max) { int i = 0; while (s[i] && i < max - 1) { d[i] = s[i]; i++; } d[i] = 0; }
static uint32_t rd32(const uint8_t* p) { return p[0] | (p[1] << 8) | (p[2] << 16) | ((uint32_t)p[3] << 24); }
static int itoa_(char* b, int64_t v) {
    char t[24]; int l = 0, p = 0; uint64_t u;
    if (v < 0) { b[p++] = '-'; u = (uint64_t)0 - (uint64_t)v; } else u = (uint64_t)v;
    if (!u) t[l++] = '0';
    while (u) { t[l++] = (char)('0' + u % 10); u /= 10; }
    while (l) b[p++] = t[--l];
    b[p] = 0; return p;
}

static int fehler_(struct mcd* m, const char* text) {
    if (!m->err[0]) {
        scpy(m->err, text, sizeof(m->err));
        m->err_line = (m->pc > 0 && m->pc <= m->ncode) ? m->code[m->pc - 1].line : 0;
    }
    return -1;
}

/* ───────────── Laden und Pruefen ───────────── */
static int builtin_erlaubt(int id) {
    switch (id) {
        case B_PRINT: case B_WRITE: case B_ABS: case B_MIN: case B_MAX: case B_LEN: case B_TICKS:
        case B_BAND: case B_BOR: case B_BXOR: case B_SHL: case B_SHR: case B_BNOT:
        case B_INB: case B_INW: case B_INL: case B_OUTB: case B_OUTW: case B_OUTL:
        case B_PCIR: case B_PCIW: case B_MAUSS: case B_TASTES: case B_WARTE:
            return 1;
        default: return 0;
    }
}

struct mcd* mcd_laden(const uint8_t* d, uint32_t len, const struct mcd_host* host, const char** fehler) {
    static const char magic[8] = { 'M', 'C', 'B', 'C', '0', '0', '0', '1' };
    const char* dummy; if (!fehler) fehler = &dummy;
    if (len < 8 + 36) { *fehler = "Treiberdaten zu kurz"; return 0; }
    for (int i = 0; i < 8; i++) if (d[i] != (uint8_t)magic[i]) { *fehler = "Kein MiniC-Bytecode"; return 0; }
    uint32_t h[9]; for (int i = 0; i < 9; i++) h[i] = rd32(d + 8 + i * 4);
    if (h[6] != sizeof(mc_ins) || h[7] != 16 || h[8] != sizeof(mc_fn)) { *fehler = "Bytecode-Format passt nicht zu diesem System"; return 0; }
    if (h[0] < 2 || h[0] > MCD_CODE_MAX || h[1] > MCD_CONST_MAX || h[2] > MCD_FUNC_MAX || h[3] > MCD_GLOB_MAX || h[4] < 1 || h[4] > MCD_STR_MAX) {
        *fehler = "Bytecode-Groessen ungueltig"; return 0;
    }
    uint64_t need = 44 + (uint64_t)h[0] * sizeof(mc_ins) + (uint64_t)h[1] * 16 + (uint64_t)h[2] * sizeof(mc_fn) + h[5];
    if (need > len || h[5] > 1000000) { *fehler = "Bytecode abgeschnitten"; return 0; }

    struct mcd* m = (struct mcd*)host->alloc(sizeof(struct mcd));
    if (!m) { *fehler = "Kein Speicher"; return 0; }
    m->host = host;
    m->code = (mc_ins*)host->alloc((size_t)h[0] * sizeof(mc_ins));
    m->kon = (v_t*)host->alloc((size_t)(h[1] + 1) * sizeof(v_t));
    m->fn = (mc_fn*)host->alloc((size_t)(h[2] + 1) * sizeof(mc_fn));
    m->glob = (v_t*)host->alloc(MCD_GLOB_MAX * sizeof(v_t));
    m->stack = (v_t*)host->alloc(MCD_STACK * sizeof(v_t));
    m->arena = (int64_t*)host->alloc(MCD_ARENA * sizeof(int64_t));
    m->soff = (uint32_t*)host->alloc((size_t)h[4] * 4); m->slen = (uint32_t*)host->alloc((size_t)h[4] * 4);
    m->sdata = (char*)host->alloc((size_t)h[5] + 1);
    if (!m->code || !m->kon || !m->fn || !m->glob || !m->stack || !m->arena || !m->soff || !m->slen || !m->sdata) { *fehler = "Kein Speicher"; return 0; }
    m->ncode = (int)h[0]; m->nkon = (int)h[1]; m->nfn = (int)h[2]; m->nglob = (int)h[3]; m->nstr = (int)h[4];

    const uint8_t* p = d + 44;
    uint8_t* z = (uint8_t*)m->code; for (uint64_t i = 0; i < (uint64_t)h[0] * sizeof(mc_ins); i++) z[i] = *p++;
    for (uint32_t i = 0; i < h[1]; i++) {                       /* Konstanten: 16 Byte (Typ + 8 Byte Wert) */
        uint8_t t = p[0]; int64_t v = 0;
        for (int k = 7; k >= 0; k--) v = (int64_t)(((uint64_t)v << 8) | p[8 + k]);
        p += 16;
        if (t != MT_INT) { *fehler = "Treiber duerfen keine Kommazahlen benutzen"; return 0; }
        m->kon[i].t = MT_INT; m->kon[i].i = v;
    }
    z = (uint8_t*)m->fn; for (uint64_t i = 0; i < (uint64_t)h[2] * sizeof(mc_fn); i++) z[i] = *p++;
    const uint8_t* ende = d + len; uint32_t so = 0;
    for (uint32_t i = 0; i < h[4]; i++) {
        if (p + 4 > ende) { *fehler = "Bytecode abgeschnitten"; return 0; }
        uint32_t l = rd32(p); p += 4;
        if (p + l > ende || so + l > h[5]) { *fehler = "Bytecode abgeschnitten"; return 0; }
        m->soff[i] = so; m->slen[i] = l;
        for (uint32_t k = 0; k < l; k++) m->sdata[so + k] = (char)p[k];
        so += l; p += l;
    }

    /* Jeden Befehl pruefen: ein beschaedigter oder fremder Bytecode darf den Kernel nicht stoeren. */
    for (int i = 0; i < m->ncode; i++) {
        const mc_ins* in = &m->code[i];
        if (in->op > OP_HALT) { *fehler = "Unbekannter Befehl im Bytecode"; return 0; }
        switch (in->op) {
            case OP_JMP: case OP_JZ: case OP_JFK: case OP_JTK: if (in->a < 0 || in->a >= m->ncode) { *fehler = "Sprungziel ungueltig"; return 0; } break;
            case OP_PUSHK: if (in->a < 0 || in->a >= m->nkon) { *fehler = "Konstante ungueltig"; return 0; } break;
            case OP_PUSHS: if (in->a < 0 || in->a >= m->nstr) { *fehler = "Text ungueltig"; return 0; } break;
            case OP_LOADG: case OP_STOREG: if (in->a < 0 || in->a >= m->nglob) { *fehler = "Variable ungueltig"; return 0; } break;
            case OP_CALL: if (in->a < 0 || in->a >= m->nfn || !m->fn[in->a].defined) { *fehler = "Funktionsaufruf ungueltig"; return 0; } break;
            case OP_CALLB: if (!builtin_erlaubt(in->a)) { *fehler = "Eine Funktion ist in Treibern nicht erlaubt (Grafik, Eingabe, Kommazahlen, Texte)"; return 0; } break;
            case OP_ARRNEW: if (in->b != MY_INT) { *fehler = "Treiber koennen nur int-Felder benutzen"; return 0; } break;
            default: break;
        }
        if ((in->op == OP_STOREL || in->op == OP_STOREG || in->op == OP_CONVL || in->op == OP_RET) && in->b == MY_FLT) { *fehler = "Treiber duerfen keine float-Variablen benutzen"; return 0; }
    }
    for (int i = 0; i < m->nfn; i++) if (m->fn[i].defined && (m->fn[i].entry < 0 || m->fn[i].entry >= m->ncode)) { *fehler = "Funktion ungueltig"; return 0; }
    return m;
}

/* ───────────── Ausfuehren ───────────── */
static void zeile_ende(struct mcd* m) {
    if (!m->linelen) return;
    m->line[m->linelen] = 0;
    scpy(m->last, m->line, sizeof(m->last));
    m->host->log(m->line, m->linelen);
    m->linelen = 0;
}
static void zeile_text(struct mcd* m, const char* s, int n) {
    for (int i = 0; i < n; i++) {
        if (m->linelen >= MCD_LINE) zeile_ende(m);
        char c = s[i];
        if (c == '\n') { zeile_ende(m); continue; }
        if ((uint8_t)c < 32 || (uint8_t)c > 126) c = '?';
        m->line[m->linelen++] = c;
    }
}

static int wahr(struct mcd* m, const v_t* v) {
    if (v->t == MT_INT) return v->i != 0;
    if (v->t == MT_STR) return m->slen[v->i] != 0;
    return v->t == MT_ARR;
}

static const char* zwang(v_t* v, int typ) {
    switch (typ) {
        case MY_INT: return v->t == MT_INT ? 0 : "Typfehler: int erwartet";
        case MY_STR: return v->t == MT_STR ? 0 : "Typfehler: Text erwartet";
        case MY_VOID: return 0;
        default: return v->t == MT_NONE ? "Die Funktion liefert keinen Wert" : 0;
    }
}

#define PUSHI(x) do { m->stack[m->sp].t = MT_INT; m->stack[m->sp].i = (x); m->sp++; } while (0)
#define PUSHN() do { m->stack[m->sp].t = MT_NONE; m->stack[m->sp].i = 0; m->sp++; } while (0)
#define FEHL(t) do { fehler_(m, t); return -1; } while (0)

/* Eingebaute Funktion. 0 = weiter, -1 = Fehler */
static int builtin(struct mcd* m, int id, int na) {
    if (na > m->sp) FEHL("Interner Fehler (Stapel)");
    v_t* a = &m->stack[m->sp - na];
    int64_t x[5] = { 0, 0, 0, 0, 0 };
    switch (id) {
        case B_PRINT: case B_WRITE: {
            for (int i = 0; i < na; i++) {
                char nb[32];
                if (i && id == B_PRINT) zeile_text(m, " ", 1);
                if (a[i].t == MT_INT) { int n = itoa_(nb, a[i].i); zeile_text(m, nb, n); }
                else if (a[i].t == MT_STR) zeile_text(m, m->sdata + m->soff[a[i].i], (int)m->slen[a[i].i]);
                else if (a[i].t == MT_ARR) zeile_text(m, "[Feld]", 6);
                else zeile_text(m, "(nichts)", 8);
            }
            if (id == B_PRINT) zeile_text(m, "\n", 1);
            m->sp -= na; PUSHN(); return 0;
        }
        case B_ABS: if (a[0].t != MT_INT) FEHL("abs: Zahl erwartet"); { int64_t v = a[0].i; m->sp--; PUSHI(v < 0 ? (int64_t)((uint64_t)0 - (uint64_t)v) : v); } return 0;
        case B_MIN: case B_MAX: {
            if (a[0].t != MT_INT || a[1].t != MT_INT) FEHL("min/max: Zahlen erwartet");
            int64_t p = a[0].i, q = a[1].i, r = (id == B_MIN) ? (p < q ? p : q) : (p > q ? p : q);
            m->sp -= 2; PUSHI(r); return 0;
        }
        case B_LEN:
            if (a[0].t == MT_STR) { int64_t n = m->slen[a[0].i]; m->sp--; PUSHI(n); return 0; }
            if (a[0].t == MT_ARR) { if (a[0].i < 0 || a[0].i >= m->nar) FEHL("Feld ist nicht mehr gueltig"); int64_t n = m->ar[a[0].i].n; m->sp--; PUSHI(n); return 0; }
            FEHL("len: Text oder Feld erwartet");
        case B_TICKS: { int64_t t = (int64_t)m->host->ms(); PUSHI(t); return 0; }
        default: break;
    }
    for (int i = 0; i < na && i < 5; i++) { if (a[i].t != MT_INT) FEHL("Zahlen erwartet"); x[i] = a[i].i; }
    switch (id) {
        case B_BAND: case B_BOR: case B_BXOR: case B_SHL: case B_SHR: {
            uint64_t p = (uint64_t)x[0], q = (uint64_t)x[1], r = 0;
            if (id == B_BAND) r = p & q; else if (id == B_BOR) r = p | q; else if (id == B_BXOR) r = p ^ q;
            else if (id == B_SHL) r = (x[1] < 0 || x[1] > 63) ? 0 : p << x[1];
            else r = (x[1] < 0 || x[1] > 63) ? (x[0] < 0 ? ~0ull : 0) : (uint64_t)(x[0] >> x[1]);
            m->sp -= na; PUSHI((int64_t)r); return 0;
        }
        case B_BNOT: m->sp -= na; PUSHI(~x[0]); return 0;
        case B_WARTE: {
            int64_t ms = x[0]; if (ms < 0) ms = 0; if (ms > 100) ms = 100;
            uint64_t ende = m->host->ms() + (uint64_t)ms;
            for (uint32_t n = 0; n < 4000000u && m->host->ms() < ende; n++) { }
            m->sp -= na; PUSHN(); return 0;
        }
        default: break;
    }
    int io;
    switch (id) {
        case B_INB: io = MCD_IO_INB; break;   case B_INW: io = MCD_IO_INW; break;   case B_INL: io = MCD_IO_INL; break;
        case B_OUTB: io = MCD_IO_OUTB; break; case B_OUTW: io = MCD_IO_OUTW; break; case B_OUTL: io = MCD_IO_OUTL; break;
        case B_PCIR: io = MCD_IO_PCIR; break; case B_PCIW: io = MCD_IO_PCIW; break;
        case B_MAUSS: io = MCD_IO_MAUS; break; case B_TASTES: io = MCD_IO_TASTE; break;
        default: FEHL("Unbekannte eingebaute Funktion");
    }
    const char* fe = 0;
    int64_t r = m->host->io(io, x, na, &fe);
    if (fe) FEHL(fe);
    m->sp -= na;
    if (io == MCD_IO_INB || io == MCD_IO_INW || io == MCD_IO_INL || io == MCD_IO_PCIR) PUSHI(r); else PUSHN();
    return 0;
}

/* Befehle ausfuehren, bis HALT (Hauptprogramm) bzw. Rueckkehr aus dem Sentinel-Rahmen (pc < 0). 0 = ok */
static int laufen(struct mcd* m, uint32_t budget) {
    for (;;) {
        if (m->pc < 0) return 0;
        if (budget-- == 0) FEHL("Zeitlimit: der Treiber braucht zu lange (Endlosschleife?)");
        if (m->pc >= m->ncode) FEHL("Programmende ueberschritten");
        if (m->sp < 0 || m->sp > MCD_STACK - 40) FEHL("Stapel voll");
        const mc_ins* in = &m->code[m->pc++];
        switch (in->op) {
            case OP_PUSHI: PUSHI(in->a); break;
            case OP_PUSHK: m->stack[m->sp++] = m->kon[in->a]; break;
            case OP_PUSHS: m->stack[m->sp].t = MT_STR; m->stack[m->sp].i = in->a; m->sp++; break;
            case OP_PUSHNONE: PUSHN(); break;
            case OP_POP: if (m->sp < 1) FEHL("Stapel leer"); m->sp--; break;
            case OP_DUP: if (m->sp < 1) FEHL("Stapel leer"); m->stack[m->sp] = m->stack[m->sp - 1]; m->sp++; break;
            case OP_DUP2: if (m->sp < 2) FEHL("Stapel leer"); m->stack[m->sp] = m->stack[m->sp - 2]; m->stack[m->sp + 1] = m->stack[m->sp - 1]; m->sp += 2; break;
            case OP_LOADL: { int ix = m->base + in->a; if (ix < 0 || ix >= MCD_STACK) FEHL("Variable ungueltig"); m->stack[m->sp++] = m->stack[ix]; break; }
            case OP_STOREL: {
                int ix = m->base + in->a; if (ix < 0 || ix >= MCD_STACK || m->sp < 1) FEHL("Variable ungueltig");
                v_t v = m->stack[m->sp - 1]; const char* e = zwang(&v, in->b); if (e) FEHL(e);
                m->stack[m->sp - 1] = v; m->stack[ix] = v; break;
            }
            case OP_LOADG: m->stack[m->sp++] = m->glob[in->a]; break;
            case OP_STOREG: {
                if (m->sp < 1) FEHL("Stapel leer");
                v_t v = m->stack[m->sp - 1]; const char* e = zwang(&v, in->b); if (e) FEHL(e);
                m->stack[m->sp - 1] = v; m->glob[in->a] = v; break;
            }
            case OP_CONVL: {
                int ix = m->base + in->a; if (ix < 0 || ix >= MCD_STACK) FEHL("Variable ungueltig");
                v_t v = m->stack[ix]; const char* e = zwang(&v, in->b); if (e) FEHL(e);
                m->stack[ix] = v; break;
            }
            case OP_ADD: case OP_SUB: case OP_MUL: case OP_DIV: case OP_MOD: {
                if (m->sp < 2) FEHL("Stapel leer");
                v_t* b = &m->stack[m->sp - 1]; v_t* a = &m->stack[m->sp - 2];
                if (a->t == MT_STR || b->t == MT_STR) FEHL("Texte lassen sich im Treiber nicht verketten");
                if (a->t != MT_INT || b->t != MT_INT) FEHL("Rechnen nur mit Zahlen moeglich");
                int64_t x = a->i, y = b->i, r = 0;
                switch (in->op) {
                    case OP_ADD: r = (int64_t)((uint64_t)x + (uint64_t)y); break;
                    case OP_SUB: r = (int64_t)((uint64_t)x - (uint64_t)y); break;
                    case OP_MUL: r = (int64_t)((uint64_t)x * (uint64_t)y); break;
                    case OP_DIV: if (y == 0) FEHL("Division durch 0"); r = (y == -1) ? (int64_t)((uint64_t)0 - (uint64_t)x) : x / y; break;
                    default:     if (y == 0) FEHL("Modulo durch 0"); r = (y == -1) ? 0 : x % y; break;
                }
                m->sp--; m->stack[m->sp - 1].t = MT_INT; m->stack[m->sp - 1].i = r; break;
            }
            case OP_NEG: {
                if (m->sp < 1) FEHL("Stapel leer");
                v_t* v = &m->stack[m->sp - 1]; if (v->t != MT_INT) FEHL("Minus nur bei Zahlen moeglich");
                v->i = (int64_t)((uint64_t)0 - (uint64_t)v->i); break;
            }
            case OP_NOT: case OP_TOBOOL: {
                if (m->sp < 1) FEHL("Stapel leer");
                int t = wahr(m, &m->stack[m->sp - 1]);
                m->stack[m->sp - 1].t = MT_INT; m->stack[m->sp - 1].i = (in->op == OP_NOT) ? !t : t; break;
            }
            case OP_EQ: case OP_NE: case OP_LT: case OP_LE: case OP_GT: case OP_GE: {
                if (m->sp < 2) FEHL("Stapel leer");
                v_t* b = &m->stack[m->sp - 1]; v_t* a = &m->stack[m->sp - 2]; int r;
                if (a->t == MT_INT && b->t == MT_INT) {
                    int64_t x = a->i, y = b->i;
                    r = in->op == OP_EQ ? x == y : in->op == OP_NE ? x != y : in->op == OP_LT ? x < y : in->op == OP_LE ? x <= y : in->op == OP_GT ? x > y : x >= y;
                } else if ((in->op == OP_EQ || in->op == OP_NE) && a->t == MT_ARR && b->t == MT_ARR) {
                    int g = a->i == b->i; r = in->op == OP_EQ ? g : !g;
                } else FEHL("Vergleich im Treiber nur zwischen Zahlen moeglich");
                m->sp--; m->stack[m->sp - 1].t = MT_INT; m->stack[m->sp - 1].i = r; break;
            }
            case OP_JMP: m->pc = in->a; break;
            case OP_JZ: { if (m->sp < 1) FEHL("Stapel leer"); int t = wahr(m, &m->stack[--m->sp]); if (!t) m->pc = in->a; break; }
            case OP_JFK: if (m->sp < 1) FEHL("Stapel leer"); if (!wahr(m, &m->stack[m->sp - 1])) m->pc = in->a; else m->sp--; break;
            case OP_JTK: if (m->sp < 1) FEHL("Stapel leer"); if (wahr(m, &m->stack[m->sp - 1])) m->pc = in->a; else m->sp--; break;
            case OP_ARRNEW: {
                if (m->sp < 1) FEHL("Stapel leer");
                v_t* n = &m->stack[m->sp - 1];
                if (n->t != MT_INT) FEHL("Feldgroesse muss eine Zahl sein");
                if (n->i < 0) FEHL("Feldgroesse darf nicht negativ sein");
                if (n->i > MCD_ARENA || m->arena_top + (uint32_t)n->i > MCD_ARENA || m->nar >= MCD_ARR_MAX) FEHL("Nicht genug Feldspeicher im Treiber");
                m->ar[m->nar].off = m->arena_top; m->ar[m->nar].n = (uint32_t)n->i;
                for (uint32_t k = 0; k < (uint32_t)n->i; k++) m->arena[m->arena_top + k] = 0;
                m->arena_top += (uint32_t)n->i;
                n->t = MT_ARR; n->i = m->nar++; break;
            }
            case OP_ALOAD: {
                if (m->sp < 2) FEHL("Stapel leer");
                v_t* ix = &m->stack[m->sp - 1]; v_t* base = &m->stack[m->sp - 2];
                if (ix->t != MT_INT) FEHL("Index muss eine Zahl sein");
                if (base->t != MT_ARR) FEHL("Nur Felder haben einen Index [ ]");
                if (base->i < 0 || base->i >= m->nar) FEHL("Feld ist nicht mehr gueltig");
                const arr_t* ar = &m->ar[base->i];
                if (ix->i < 0 || ix->i >= (int64_t)ar->n) FEHL("Index ausserhalb des Feldes");
                int64_t e = m->arena[ar->off + (uint32_t)ix->i];
                m->sp--; m->stack[m->sp - 1].t = MT_INT; m->stack[m->sp - 1].i = e; break;
            }
            case OP_ASTORE: {
                if (m->sp < 3) FEHL("Stapel leer");
                v_t v = m->stack[m->sp - 1]; v_t* ix = &m->stack[m->sp - 2]; v_t* base = &m->stack[m->sp - 3];
                if (base->t != MT_ARR) FEHL("Nur Felder koennen veraendert werden");
                if (ix->t != MT_INT) FEHL("Index muss eine Zahl sein");
                if (base->i < 0 || base->i >= m->nar) FEHL("Feld ist nicht mehr gueltig");
                const arr_t* ar = &m->ar[base->i];
                if (ix->i < 0 || ix->i >= (int64_t)ar->n) FEHL("Index ausserhalb des Feldes");
                if (v.t != MT_INT) FEHL("Typfehler: int erwartet");
                m->arena[ar->off + (uint32_t)ix->i] = v.i;
                m->sp -= 2; m->stack[m->sp - 1] = v; break;
            }
            case OP_CALL: {
                const mc_fn* f = &m->fn[in->a];
                if (in->b != f->nparams) FEHL("Falsche Anzahl Argumente beim Aufruf");
                if (m->nframes >= MCD_FRAMES) FEHL("Rekursion zu tief");
                if (m->sp < in->b) FEHL("Stapel leer");
                if (m->sp + f->nlocals + 100 > MCD_STACK) FEHL("Stapel voll");
                m->fret[m->nframes] = m->pc; m->fbase[m->nframes] = m->base; m->nframes++;
                m->base = m->sp - in->b; m->pc = f->entry; break;
            }
            case OP_CALLB: if (builtin(m, in->a, in->b) != 0) return -1; break;
            case OP_RET: {
                if (m->sp < 1 || m->nframes < 1) FEHL("Rueckkehr ohne Aufruf");
                v_t v = m->stack[m->sp - 1];
                const char* e = zwang(&v, in->b); if (e) FEHL(e);
                m->sp = m->base; m->stack[m->sp++] = v;
                m->nframes--; m->pc = m->fret[m->nframes]; m->base = m->fbase[m->nframes];
                break;
            }
            case OP_ENTER: {
                if (m->base + in->a + 100 > MCD_STACK || in->a < 0) FEHL("Stapel voll");
                int voll = m->base + in->a;
                for (int i = m->sp; i < voll; i++) { m->stack[i].t = MT_INT; m->stack[i].i = 0; }
                if (voll > m->sp) m->sp = voll;
                break;
            }
            case OP_HALT: return 0;
            default: FEHL("Interner Fehler: unbekannter Befehl");
        }
    }
}

int mcd_start(struct mcd* m, uint32_t budget) {
    m->err[0] = 0; m->err_line = 0;
    m->sp = 0; m->base = 0; m->pc = 0; m->nframes = 0;
    int r = laufen(m, budget);
    zeile_ende(m);
    m->nar_fest = m->nar; m->arena_fest = m->arena_top;        /* Felder des Hauptprogramms bleiben */
    return r;
}

int mcd_funktion(const struct mcd* m, const char* name, int nparams) {
    for (int i = 0; i < m->nfn; i++) {
        if (!m->fn[i].defined) continue;
        const char* a = m->fn[i].name; const char* b = name; int ok = 1;
        for (int k = 0; k < MC_NAME; k++) { if (a[k] != b[k]) { ok = 0; break; } if (!a[k]) break; }
        if (ok && (nparams < 0 || m->fn[i].nparams == nparams)) return i;
    }
    return -1;
}

void mcd_festlegen(struct mcd* m) { m->nar_fest = m->nar; m->arena_fest = m->arena_top; }

int mcd_aufruf(struct mcd* m, int fn, const int64_t* args, int nargs, uint8_t* feld, int feld_n, int feld_aus, uint32_t budget, int64_t* ret) {
    m->err[0] = 0; m->err_line = 0;
    if (fn < 0 || fn >= m->nfn || !m->fn[fn].defined) { scpy(m->err, "Funktion nicht vorhanden", sizeof(m->err)); return -1; }
    int total = nargs + (feld_n > 0 ? 1 : 0);
    if (m->fn[fn].nparams != total) { scpy(m->err, "Falsche Parameterzahl der Treiberfunktion", sizeof(m->err)); return -1; }
    /* Die Aufrufe laufen mit leerem Stapel; Globale/Felder aus dem Hauptprogramm bleiben erhalten. */
    m->nar = m->nar_fest; m->arena_top = m->arena_fest;
    m->sp = 0; m->base = 0; m->nframes = 0;
    for (int i = 0; i < nargs; i++) PUSHI(args[i]);
    int fh = -1;
    if (feld_n > 0) {
        if (feld_n > MCD_ARENA - (int)m->arena_top || m->nar >= MCD_ARR_MAX) { scpy(m->err, "Kein Feldspeicher", sizeof(m->err)); return -1; }
        m->ar[m->nar].off = m->arena_top; m->ar[m->nar].n = (uint32_t)feld_n;
        for (int k = 0; k < feld_n; k++) m->arena[m->arena_top + k] = feld_aus ? 0 : feld[k];
        m->arena_top += (uint32_t)feld_n;
        fh = m->nar++;
        m->stack[m->sp].t = MT_ARR; m->stack[m->sp].i = fh; m->sp++;
    }
    m->fret[0] = -1; m->fbase[0] = 0; m->nframes = 1;
    m->base = m->sp - total; m->pc = m->fn[fn].entry;
    int r = laufen(m, budget);
    zeile_ende(m);
    if (r == 0 && ret) {
        const v_t* v = &m->stack[m->sp - 1];
        *ret = (m->sp > 0 && v->t == MT_INT) ? v->i : 0;
    }
    if (r == 0 && fh >= 0 && feld_aus) for (int k = 0; k < feld_n; k++) feld[k] = (uint8_t)(m->arena[m->ar[fh].off + k] & 0xFF);
    return r;
}

const char* mcd_fehler(const struct mcd* m) { return m->err; }
int mcd_fehler_zeile(const struct mcd* m) { return m->err_line; }
const char* mcd_letzte_meldung(const struct mcd* m) { return m->last; }
