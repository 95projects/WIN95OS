/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
/*
 * pdf_obj.h — PDF-Dokumentkern fuer Win95OS: Speicher, Objekte, Parser, Querverweise, Verschluesselung,
 * Filter (Flate/LZW/ASCII85/ASCIIHex/RunLength + Predictor), Seitenbaum.
 *
 * Header-only, nur <stdint.h>/<stddef.h>; laeuft im Programm PDF.ELF und im Host-Test (tools/pdf_test).
 *
 * Speicher: EIN Block, zwei Seiten. Von unten waechst der TEMP-Bereich (entschluesselte/entpackte
 * Datenstroeme, Inhaltsstroeme; mit pdf_temp_marke()/pdf_temp_zurueck() freigebbar). Von oben waechst der
 * DAUERHAFTE Bereich (Objekte, Querverweistabelle, Objekt-Cache). Stossen beide aufeinander, melden die
 * Funktionen "kein Speicher" (0/NULL) - nie ein Absturz. Regel: solange ein wachsender Temp-Puffer offen ist,
 * wird nichts Dauerhaftes angelegt.
 */
#ifndef PDF_OBJ_H
#define PDF_OBJ_H

#include <stdint.h>
#include <stddef.h>
#include "pdf_krypto.h"

#ifndef PDF_INLINE
#define PDF_INLINE static inline
#endif

/* ═══════════════════════════════════════════
 * Speicher
 * ═══════════════════════════════════════════ */
typedef struct {
    uint8_t* lo;      /* naechste freie Stelle (Temp, waechst nach oben) */
    uint8_t* hi;      /* Obergrenze des freien Bereichs (Dauerhaft, waechst nach unten) */
    uint8_t* base;
    uint8_t* end;
    int oom;          /* irgendwann ging der Speicher aus */
} pdf_mem;

static void pdf_mem_init(pdf_mem* m, void* block, size_t n) {
    m->base = (uint8_t*)block; m->end = m->base + n; m->lo = m->base; m->hi = m->end; m->oom = 0;
}
PDF_INLINE void* pdf_temp_alloc(pdf_mem* m, size_t n) {
    n = (n + 15) & ~(size_t)15;
    if (n > (size_t)(m->hi - m->lo)) { m->oom = 1; return 0; }
    void* p = m->lo; m->lo += n; return p;
}
PDF_INLINE void* pdf_dauer_alloc(pdf_mem* m, size_t n) {
    n = (n + 15) & ~(size_t)15;
    if (n > (size_t)(m->hi - m->lo)) { m->oom = 1; return 0; }
    m->hi -= n; return m->hi;
}
PDF_INLINE uint8_t* pdf_temp_marke(pdf_mem* m) { return m->lo; }
PDF_INLINE void pdf_temp_zurueck(pdf_mem* m, uint8_t* marke) { m->lo = marke; }
PDF_INLINE size_t pdf_mem_frei(const pdf_mem* m) { return (size_t)(m->hi - m->lo); }

static void pdf_zero(void* p, size_t n) { uint8_t* b = (uint8_t*)p; for (size_t i = 0; i < n; i++) b[i] = 0; }
static void pdf_copy(void* d, const void* s, size_t n) { uint8_t* a = (uint8_t*)d; const uint8_t* b = (const uint8_t*)s; for (size_t i = 0; i < n; i++) a[i] = b[i]; }
static size_t pdf_slen(const char* s) { size_t n = 0; while (s[n]) n++; return n; }
static int pdf_seq(const char* a, const char* b) { while (*a && *a == *b) { a++; b++; } return *a == *b; }

/* ═══════════════════════════════════════════
 * Objekte
 * ═══════════════════════════════════════════ */
enum { PO_NULL = 0, PO_BOOL, PO_INT, PO_REAL, PO_STR, PO_NAME, PO_ARR, PO_DICT, PO_STREAM, PO_REF, PO_KEY };

typedef struct pdf_o pdf_o;
struct pdf_o {
    uint8_t t;
    uint8_t hex;                 /* PO_STR: stammt aus <...> */
    uint32_t n;                  /* PO_STR/PO_NAME/PO_KEY: Laenge; PO_ARR/PO_DICT: Anzahl; PO_REF: Objektnummer */
    union {
        int64_t i;               /* PO_INT, PO_BOOL, PO_REF (gen) */
        double r;                /* PO_REAL */
        const uint8_t* s;        /* PO_STR (Bytes) / PO_NAME, PO_KEY (nullterminiert) */
        pdf_o** a;               /* PO_ARR: Elemente; PO_DICT/PO_STREAM: Werte */
    } u;
    const char** keys;           /* PO_DICT/PO_STREAM: Schluessel (nullterminiert, ohne '/') */
    /* PO_STREAM: */
    const uint8_t* sdata; uint32_t slen;   /* Rohdaten in der Datei */
    int32_t onum, ogen;          /* Objektnummer/Generation (fuer Entschluesselung), 0 = unbekannt */
    uint8_t krypto_aus;          /* Strom wird nicht entschluesselt (z.B. XRef-Strom) */
};

#define PDF_MAX_OBJ 4000000

typedef struct { uint8_t typ; uint32_t gen_oder_idx; uint64_t off; } pdf_xr;  /* typ 0 frei, 1 Datei, 2 Objektstrom (off=Strom, idx) */

typedef struct pdf_doc {
    pdf_mem mem;
    const uint8_t* d; size_t n;           /* ganze Datei */
    pdf_xr* xr; uint32_t xr_n;
    pdf_o** cache;                        /* je Objektnummer */
    pdf_o* trailer;
    pdf_o* root;
    int repariert;                        /* Querverweise neu aufgebaut */
    int reparatur_versucht;
    /* Verschluesselung */
    int krypto;                           /* 0 keine, 1 RC4, 2 AESV2, 3 AESV3 */
    int kryptolen;                        /* Schluessellaenge in Byte */
    uint8_t key[32];
    int krypto_ok;                        /* Kennwort (leer) akzeptiert */
    int enc_metadata;
    int32_t enc_num;                      /* Objektnummer des /Encrypt-Woerterbuchs (nicht entschluesseln) */
    int tiefe;                            /* Rekursionsschutz */
    const char* fehler;
    /* Seitenbaum */
    pdf_o* pages_root; int seitenzahl;
    int ladetiefe;
} pdf_doc;

static pdf_o pdf_null_obj = { PO_NULL, 0, 0, { 0 }, 0, 0, 0, 0, 0, 0 };

/* ───────── Zeichenklassen ───────── */
static inline int pdf_ws(int c) { return c == 0 || c == 9 || c == 10 || c == 12 || c == 13 || c == 32; }
static inline int pdf_delim(int c) { return c == '(' || c == ')' || c == '<' || c == '>' || c == '[' || c == ']' || c == '{' || c == '}' || c == '/' || c == '%'; }
static inline int pdf_regular(int c) { return !pdf_ws(c) && !pdf_delim(c); }
static inline int pdf_hexval(int c) { if (c >= '0' && c <= '9') return c - '0'; if (c >= 'a' && c <= 'f') return c - 'a' + 10; if (c >= 'A' && c <= 'F') return c - 'A' + 10; return -1; }

/* ═══════════════════════════════════════════
 * Lexer / Parser
 * ═══════════════════════════════════════════ */
typedef struct { const uint8_t* b; size_t n; size_t p; } pdf_lex;

static void pdf_skip_ws(pdf_lex* L) {
    while (L->p < L->n) {
        int c = L->b[L->p];
        if (pdf_ws(c)) L->p++;
        else if (c == '%') { while (L->p < L->n && L->b[L->p] != 10 && L->b[L->p] != 13) L->p++; }
        else break;
    }
}

typedef struct { pdf_doc* doc; int persist; pdf_mem* mem; } pdf_pctx;

static void* pdf_pa(pdf_pctx* c, size_t n) { return c->persist ? pdf_dauer_alloc(c->mem, n) : pdf_temp_alloc(c->mem, n); }

static pdf_o* pdf_neu(pdf_pctx* c, int t) {
    pdf_o* o = (pdf_o*)pdf_pa(c, sizeof(pdf_o));
    if (!o) return 0;
    pdf_zero(o, sizeof(*o)); o->t = (uint8_t)t;
    return o;
}

static int pdf_parse_zahl_lex(pdf_lex* L, pdf_o* out) {
    size_t p = L->p; int neg = 0, punkt = 0, ziffern = 0;
    int64_t iv = 0; double fr = 0, sc = 1;
    while (p < L->n && (L->b[p] == '+' || L->b[p] == '-')) { if (L->b[p] == '-') neg = 1; p++; }
    while (p < L->n) {
        int c = L->b[p];
        if (c >= '0' && c <= '9') {
            ziffern++;
            if (!punkt) { if (iv < 4000000000000000000LL / 10) iv = iv * 10 + (c - '0'); }
            else { if (sc < 1e15) { sc *= 10; fr += (c - '0') / sc; } }
        } else if (c == '.' && !punkt) punkt = 1;
        else if (c == '-') { /* "12-3": Fehler tolerant ignorieren */ }
        else break;
        p++;
    }
    if (!ziffern) return 0;
    if (p < L->n && pdf_regular(L->b[p]) ) {
        /* Buchstaben direkt hinter der Zahl: kein Zahlentoken */
        return 0;
    }
    L->p = p;
    if (punkt) { out->t = PO_REAL; out->u.r = ((double)iv + fr) * (neg ? -1.0 : 1.0); }
    else { out->t = PO_INT; out->u.i = neg ? -iv : iv; }
    return 1;
}

/* Stapelwaechter fuer Programme mit kleinem Stapel (Win95OS: 64 KB): 0 = keine Pruefung, sonst die niedrigste
 * Stapeladresse, bis zu der rekursive Funktionen noch weitermachen duerfen. */
static uintptr_t pdf_stack_min = 0;
#define PDF_STACK_KNAPP() (pdf_stack_min && (uintptr_t)__builtin_frame_address(0) < pdf_stack_min)
static pdf_o* pdf_parse_obj_rek(pdf_pctx* c, pdf_lex* L, int tiefe, int ref_ok);

static pdf_o* pdf_parse_string(pdf_pctx* c, pdf_lex* L) {
    /* L->p steht auf '(' */
    size_t p = L->p + 1; int depth = 1;
    /* erst Laenge schaetzen (Obergrenze = Rest bis zum schliessenden ')') */
    size_t q = p; int d2 = 1;
    while (q < L->n && d2 > 0) { int ch = L->b[q]; if (ch == '\\') q++; else if (ch == '(') d2++; else if (ch == ')') d2--; q++; }
    size_t cap = q > p ? q - p : 0;
    uint8_t* buf = (uint8_t*)pdf_pa(c, cap + 1);
    if (!buf) return 0;
    size_t n = 0;
    while (p < L->n) {
        int ch = L->b[p++];
        if (ch == '\\') {
            if (p >= L->n) break;
            int e = L->b[p++];
            switch (e) {
                case 'n': buf[n++] = 10; break; case 'r': buf[n++] = 13; break; case 't': buf[n++] = 9; break;
                case 'b': buf[n++] = 8; break; case 'f': buf[n++] = 12; break;
                case '(': case ')': case '\\': buf[n++] = (uint8_t)e; break;
                case 13: if (p < L->n && L->b[p] == 10) p++; break;
                case 10: break;
                default:
                    if (e >= '0' && e <= '7') {
                        int v = e - '0';
                        for (int k = 0; k < 2 && p < L->n && L->b[p] >= '0' && L->b[p] <= '7'; k++) v = v * 8 + (L->b[p++] - '0');
                        buf[n++] = (uint8_t)v;
                    } else buf[n++] = (uint8_t)e;
            }
        } else if (ch == '(') { depth++; buf[n++] = '('; }
        else if (ch == ')') { if (--depth == 0) break; buf[n++] = ')'; }
        else if (ch == 13) { buf[n++] = 10; if (p < L->n && L->b[p] == 10) p++; }
        else buf[n++] = (uint8_t)ch;
    }
    buf[n] = 0;
    L->p = p;
    pdf_o* o = pdf_neu(c, PO_STR); if (!o) return 0;
    o->u.s = buf; o->n = (uint32_t)n;
    return o;
}

static pdf_o* pdf_parse_hexstring(pdf_pctx* c, pdf_lex* L) {
    size_t p = L->p + 1; size_t q = p;
    while (q < L->n && L->b[q] != '>') q++;
    size_t cap = (q - p) / 2 + 2;
    uint8_t* buf = (uint8_t*)pdf_pa(c, cap);
    if (!buf) return 0;
    size_t n = 0; int hi = -1;
    for (; p < q; p++) {
        int v = pdf_hexval(L->b[p]); if (v < 0) continue;
        if (hi < 0) hi = v; else { buf[n++] = (uint8_t)(hi * 16 + v); hi = -1; }
    }
    if (hi >= 0) buf[n++] = (uint8_t)(hi * 16);
    buf[n] = 0;
    L->p = q < L->n ? q + 1 : q;
    pdf_o* o = pdf_neu(c, PO_STR); if (!o) return 0;
    o->u.s = buf; o->n = (uint32_t)n; o->hex = 1;
    return o;
}

static pdf_o* pdf_parse_name(pdf_pctx* c, pdf_lex* L, int typ) {
    size_t p = L->p + (typ == PO_NAME ? 1 : 0), q = p;
    while (q < L->n && pdf_regular(L->b[q])) q++;
    uint8_t* buf = (uint8_t*)pdf_pa(c, q - p + 1);
    if (!buf) return 0;
    size_t n = 0;
    for (size_t i = p; i < q; i++) {
        if (L->b[i] == '#' && typ == PO_NAME && i + 2 < q + 0 + 1 && i + 2 <= q - 0 && pdf_hexval(L->b[i + 1]) >= 0 && i + 2 < q + 1 && pdf_hexval(L->b[i + 2]) >= 0) {
            buf[n++] = (uint8_t)(pdf_hexval(L->b[i + 1]) * 16 + pdf_hexval(L->b[i + 2])); i += 2;
        } else buf[n++] = L->b[i];
    }
    buf[n] = 0;
    L->p = q;
    pdf_o* o = pdf_neu(c, typ); if (!o) return 0;
    o->u.s = buf; o->n = (uint32_t)n;
    return o;
}

/* Liste von Objekten einsammeln (Zwischenspeicher im Temp-Bereich ist unguenstig bei persist -> kleine Stapel) */
#define PDF_STAPEL 1024   /* Eintraege auf dem Stapel (je 8 Byte): klein halten, die Rekursion laeuft auf dem 64-KB-Stapel; mehr geht in Temp-Bloecke */

static pdf_o* pdf_parse_obj_rek(pdf_pctx* c, pdf_lex* L, int tiefe, int ref_ok) {
    if (tiefe > 64 || PDF_STACK_KNAPP()) return 0;
    pdf_skip_ws(L);
    if (L->p >= L->n) return 0;
    int ch = L->b[L->p];

    if (ch == '(') return pdf_parse_string(c, L);
    if (ch == '/') return pdf_parse_name(c, L, PO_NAME);
    if (ch == '<') {
        if (L->p + 1 < L->n && L->b[L->p + 1] == '<') {
            L->p += 2;
            /* Paare einsammeln: auf dem Stapel (Zeiger), dann kopieren */
            const char* ks[PDF_STAPEL / 16]; pdf_o* vs[PDF_STAPEL / 16]; int n = 0;
            const char** kg = 0; pdf_o** vg = 0; int dcap = 0;
            for (;;) {
                pdf_skip_ws(L);
                if (L->p >= L->n) break;
                if (L->b[L->p] == '>') { L->p++; if (L->p < L->n && L->b[L->p] == '>') L->p++; break; }
                if (L->b[L->p] != '/') {
                    /* kaputter Schluessel: Zeichen ueberspringen */
                    if (L->b[L->p] == 'e' || L->b[L->p] == 's') break;   /* endobj/stream ohne >> : abbrechen */
                    L->p++; continue;
                }
                pdf_o* k = pdf_parse_name(c, L, PO_NAME); if (!k) return 0;
                pdf_skip_ws(L);
                if (L->p < L->n && L->b[L->p] == '>') { /* Schluessel ohne Wert */ continue; }
                pdf_o* v = pdf_parse_obj_rek(c, L, tiefe + 1, ref_ok);
                if (!v) return 0;
                if (!kg && n < (int)(PDF_STAPEL / 16)) { ks[n] = (const char*)k->u.s; vs[n] = v; n++; }
                else {
                    if (!kg) {
                        dcap = 2 * n + 64;
                        kg = (const char**)pdf_temp_alloc(c->mem, sizeof(char*) * (size_t)dcap); vg = (pdf_o**)pdf_temp_alloc(c->mem, sizeof(pdf_o*) * (size_t)dcap);
                        if (!kg || !vg) return 0;
                        for (int i = 0; i < n; i++) { kg[i] = ks[i]; vg[i] = vs[i]; }
                    }
                    if (n >= dcap) {
                        const char** nk = (const char**)pdf_temp_alloc(c->mem, sizeof(char*) * (size_t)dcap * 2); pdf_o** nv = (pdf_o**)pdf_temp_alloc(c->mem, sizeof(pdf_o*) * (size_t)dcap * 2);
                        if (!nk || !nv) return 0;
                        for (int i = 0; i < n; i++) { nk[i] = kg[i]; nv[i] = vg[i]; }
                        kg = nk; vg = nv; dcap *= 2;
                    }
                    kg[n] = (const char*)k->u.s; vg[n] = v; n++;
                }
            }
            pdf_o* o = pdf_neu(c, PO_DICT); if (!o) return 0;
            o->n = (uint32_t)n;
            if (n) {
                o->keys = (const char**)pdf_pa(c, sizeof(char*) * (size_t)n);
                o->u.a = (pdf_o**)pdf_pa(c, sizeof(pdf_o*) * (size_t)n);
                if (!o->keys || !o->u.a) return 0;
                for (int i = 0; i < n; i++) { o->keys[i] = kg ? kg[i] : ks[i]; o->u.a[i] = kg ? vg[i] : vs[i]; }
            }
            return o;
        }
        return pdf_parse_hexstring(c, L);
    }
    if (ch == '[') {
        L->p++;
        pdf_o* vs[PDF_STAPEL / 8]; int n = 0;
        /* grosse Felder (z.B. /W, /Widths): Elemente zunaechst in einen Temp-Block, falls der Stapel nicht reicht */
        pdf_o** gross = 0; int cap = 0;
        for (;;) {
            pdf_skip_ws(L);
            if (L->p >= L->n) break;
            if (L->b[L->p] == ']') { L->p++; break; }
            pdf_o* v = pdf_parse_obj_rek(c, L, tiefe + 1, ref_ok);
            if (!v) { if (L->p < L->n && L->b[L->p] != ']') { L->p++; continue; } break; }
            if (v->t == PO_KEY) { if (pdf_seq((const char*)v->u.s, "endobj") || pdf_seq((const char*)v->u.s, "stream")) break; continue; }
            if (!gross && n < (int)(PDF_STAPEL / 8)) vs[n++] = v;
            else {
                if (!gross) {
                    cap = 2 * n + 64; gross = (pdf_o**)pdf_temp_alloc(c->mem, sizeof(pdf_o*) * (size_t)cap);
                    if (!gross) return 0;
                    for (int i = 0; i < n; i++) gross[i] = vs[i];
                }
                if (n >= cap) {
                    /* Block ist das letzte Temp-Stueck? Dann wachsen lassen */
                    pdf_o** neu = (pdf_o**)pdf_temp_alloc(c->mem, sizeof(pdf_o*) * (size_t)cap * 2);
                    if (!neu) return 0;
                    for (int i = 0; i < n; i++) neu[i] = gross[i];
                    gross = neu; cap *= 2;
                }
                gross[n++] = v;
            }
        }
        pdf_o* o = pdf_neu(c, PO_ARR); if (!o) return 0;
        o->n = (uint32_t)n;
        if (n) {
            o->u.a = (pdf_o**)pdf_pa(c, sizeof(pdf_o*) * (size_t)n);
            if (!o->u.a) return 0;
            for (int i = 0; i < n; i++) o->u.a[i] = gross ? gross[i] : vs[i];
        }
        return o;
    }
    if (ch == ']' || ch == '>' || ch == ')' || ch == '{' || ch == '}') { L->p++; return pdf_parse_obj_rek(c, L, tiefe, ref_ok); }

    /* Zahl? */
    if ((ch >= '0' && ch <= '9') || ch == '+' || ch == '-' || ch == '.') {
        pdf_o tmp; pdf_zero(&tmp, sizeof tmp);
        size_t save = L->p;
        if (pdf_parse_zahl_lex(L, &tmp)) {
            /* "N G R" ? */
            if (ref_ok && tmp.t == PO_INT && tmp.u.i >= 0 && tmp.u.i < PDF_MAX_OBJ) {
                size_t p2 = L->p;
                pdf_lex L2 = *L; pdf_skip_ws(&L2);
                if (L2.p > p2 && L2.p < L2.n && L2.b[L2.p] >= '0' && L2.b[L2.p] <= '9') {
                    pdf_o g; pdf_zero(&g, sizeof g);
                    if (pdf_parse_zahl_lex(&L2, &g) && g.t == PO_INT && g.u.i >= 0 && g.u.i < 65536) {
                        size_t p3 = L2.p; pdf_skip_ws(&L2);
                        if (L2.p > p3 && L2.p < L2.n && L2.b[L2.p] == 'R' && (L2.p + 1 >= L2.n || !pdf_regular(L2.b[L2.p + 1]))) {
                            L->p = L2.p + 1;
                            pdf_o* o = pdf_neu(c, PO_REF); if (!o) return 0;
                            o->n = (uint32_t)tmp.u.i; o->u.i = g.u.i;
                            return o;
                        }
                    }
                }
            }
            pdf_o* o = pdf_neu(c, tmp.t); if (!o) return 0;
            o->u = tmp.u;
            return o;
        }
        L->p = save;
    }
    /* Schluesselwort */
    {
        size_t q = L->p;
        while (q < L->n && pdf_regular(L->b[q])) q++;
        if (q == L->p) { L->p++; return pdf_parse_obj_rek(c, L, tiefe, ref_ok); }
        size_t len = q - L->p;
        const uint8_t* s = L->b + L->p;
        L->p = q;
        if (len == 4 && s[0] == 't' && s[1] == 'r' && s[2] == 'u' && s[3] == 'e') { pdf_o* o = pdf_neu(c, PO_BOOL); if (o) o->u.i = 1; return o; }
        if (len == 5 && s[0] == 'f' && s[1] == 'a' && s[2] == 'l' && s[3] == 's' && s[4] == 'e') { pdf_o* o = pdf_neu(c, PO_BOOL); return o; }
        if (len == 4 && s[0] == 'n' && s[1] == 'u' && s[2] == 'l' && s[3] == 'l') return pdf_neu(c, PO_NULL);
        uint8_t* buf = (uint8_t*)pdf_pa(c, len + 1); if (!buf) return 0;
        for (size_t i = 0; i < len; i++) buf[i] = s[i];
        buf[len] = 0;
        pdf_o* o = pdf_neu(c, PO_KEY); if (!o) return 0;
        o->u.s = buf; o->n = (uint32_t)len;
        return o;
    }
}

/* ═══════════════════════════════════════════
 * Zugriff
 * ═══════════════════════════════════════════ */
static pdf_o* pdf_lade_obj(pdf_doc* D, uint32_t num);

/* Referenzen aufloesen (mehrstufig); nie NULL, sondern das Null-Objekt */
static pdf_o* pdf_get(pdf_doc* D, pdf_o* o) {
    int guard = 0;
    while (o && o->t == PO_REF && guard++ < 16) o = pdf_lade_obj(D, o->n);
    return o ? o : &pdf_null_obj;
}
static pdf_o* pdf_dget_roh(pdf_o* d, const char* key) {
    if (!d || (d->t != PO_DICT && d->t != PO_STREAM)) return 0;
    for (uint32_t i = 0; i < d->n; i++) if (pdf_seq(d->keys[i], key)) return d->u.a[i];
    return 0;
}
static pdf_o* pdf_dget(pdf_doc* D, pdf_o* d, const char* key) {
    pdf_o* v = pdf_dget_roh(d, key);
    return v ? pdf_get(D, v) : &pdf_null_obj;
}
static pdf_o* pdf_aget(pdf_doc* D, pdf_o* a, uint32_t i) {
    if (!a || a->t != PO_ARR || i >= a->n) return &pdf_null_obj;
    return pdf_get(D, a->u.a[i]);
}
static double pdf_zahl(pdf_o* o, double def) { if (!o) return def; if (o->t == PO_INT || o->t == PO_BOOL) return (double)o->u.i; if (o->t == PO_REAL) return o->u.r; return def; }
static int64_t pdf_int(pdf_o* o, int64_t def) { if (!o) return def; if (o->t == PO_INT) return o->u.i; if (o->t == PO_REAL) return (int64_t)o->u.r; return def; }
static int pdf_ist_zahl(pdf_o* o) { return o && (o->t == PO_INT || o->t == PO_REAL); }
static int pdf_name_ist(pdf_o* o, const char* n) { return o && o->t == PO_NAME && pdf_seq((const char*)o->u.s, n); }
static const char* pdf_name(pdf_o* o) { return (o && o->t == PO_NAME) ? (const char*)o->u.s : ""; }

/* ═══════════════════════════════════════════
 * Querverweise
 * ═══════════════════════════════════════════ */
static uint64_t pdf_suche_rueck(const uint8_t* d, size_t n, const char* wort, size_t von) {
    size_t wl = pdf_slen(wort);
    if (n < wl) return (uint64_t)-1;
    size_t i = von; if (i > n - wl) i = n - wl;
    for (;; i--) {
        size_t k = 0; while (k < wl && d[i + k] == (uint8_t)wort[k]) k++;
        if (k == wl) return i;
        if (i == 0) break;
    }
    return (uint64_t)-1;
}
static uint64_t pdf_suche_vor(const uint8_t* d, size_t n, const char* wort, size_t ab) {
    size_t wl = pdf_slen(wort);
    for (size_t i = ab; i + wl <= n; i++) {
        if (d[i] != (uint8_t)wort[0]) continue;
        size_t k = 1; while (k < wl && d[i + k] == (uint8_t)wort[k]) k++;
        if (k == wl) return i;
    }
    return (uint64_t)-1;
}

static int pdf_xr_reserviere(pdf_doc* D, uint32_t n) {
    if (n <= D->xr_n) return 1;
    if (n > PDF_MAX_OBJ) return 0;
    uint32_t neu = D->xr_n ? D->xr_n : 64;
    while (neu < n) neu *= 2;
    if (neu > PDF_MAX_OBJ) neu = PDF_MAX_OBJ;
    pdf_xr* x = (pdf_xr*)pdf_dauer_alloc(&D->mem, sizeof(pdf_xr) * neu);
    pdf_o** c = (pdf_o**)pdf_dauer_alloc(&D->mem, sizeof(pdf_o*) * neu);
    if (!x || !c) return 0;
    pdf_zero(x, sizeof(pdf_xr) * neu); pdf_zero(c, sizeof(pdf_o*) * neu);
    for (uint32_t i = 0; i < neu; i++) { if (i < D->xr_n) { x[i] = D->xr[i]; c[i] = D->cache[i]; } else x[i].typ = 0xFE; }
    D->xr = x; D->cache = c; D->xr_n = neu;
    return 1;
}

static pdf_o* pdf_parse_roh(pdf_doc* D, const uint8_t* b, size_t n, size_t* pos, int persist, int ref_ok) {
    pdf_pctx c; c.doc = D; c.persist = persist; c.mem = &D->mem;
    pdf_lex L; L.b = b; L.n = n; L.p = *pos;
    pdf_o* o = pdf_parse_obj_rek(&c, &L, 0, ref_ok);
    *pos = L.p;
    return o;
}

/* Entschluesselung ------------------------------------------------ */
static void pdf_obj_schluessel(pdf_doc* D, int32_t num, int32_t gen, uint8_t out[32], int* len) {
    if (D->krypto == 3) { for (int i = 0; i < 32; i++) out[i] = D->key[i]; *len = 32; return; }
    uint8_t buf[32 + 5 + 4]; int k = 0;
    for (int i = 0; i < D->kryptolen; i++) buf[k++] = D->key[i];
    buf[k++] = (uint8_t)num; buf[k++] = (uint8_t)(num >> 8); buf[k++] = (uint8_t)(num >> 16);
    buf[k++] = (uint8_t)gen; buf[k++] = (uint8_t)(gen >> 8);
    if (D->krypto == 2) { buf[k++] = 0x73; buf[k++] = 0x41; buf[k++] = 0x6C; buf[k++] = 0x54; }
    uint8_t h[16]; pk_md5(buf, (size_t)k, h);
    int l = D->kryptolen + 5; if (l > 16) l = 16;
    for (int i = 0; i < l; i++) out[i] = h[i];
    *len = l;
}

/* Bytes entschluesseln (RC4 in place; AES: Ergebnis im Temp/Dauer-Speicher oder in place gekuerzt). Rueckgabe neue Laenge. */
static size_t pdf_entschluessle(pdf_doc* D, int32_t num, int32_t gen, uint8_t* data, size_t n) {
    if (!D->krypto || !D->krypto_ok) return n;
    uint8_t key[32]; int kl;
    pdf_obj_schluessel(D, num, gen, key, &kl);
    if (D->krypto == 1) { pk_rc4(key, kl, data, data, n); return n; }
    if (n < 32) return n >= 16 ? 0 : n;   /* nur IV oder weniger */
    pk_aes_t a; pk_aes_key(&a, key, kl);
    size_t body = n - 16; body &= ~(size_t)15;
    uint8_t iv[16]; for (int i = 0; i < 16; i++) iv[i] = data[i];
    pk_aes_cbc_dec(&a, iv, data + 16, data, body);
    if (body == 0) return 0;
    int padn = data[body - 1];
    if (padn >= 1 && padn <= 16 && (size_t)padn <= body) body -= (size_t)padn;
    return body;
}

static void pdf_entschluessle_baum(pdf_doc* D, pdf_o* o, int32_t num, int32_t gen, int tiefe) {
    if (!o || tiefe > 40) return;
    if (o->t == PO_STR) {
        uint8_t* s = (uint8_t*)o->u.s;   /* im Dauer-Speicher, schreibbar */
        o->n = (uint32_t)pdf_entschluessle(D, num, gen, s, o->n);
        s[o->n] = 0;
    } else if (o->t == PO_ARR) {
        for (uint32_t i = 0; i < o->n; i++) pdf_entschluessle_baum(D, o->u.a[i], num, gen, tiefe + 1);
    } else if (o->t == PO_DICT || o->t == PO_STREAM) {
        for (uint32_t i = 0; i < o->n; i++) pdf_entschluessle_baum(D, o->u.a[i], num, gen, tiefe + 1);
    }
}

/* Objekt an Dateioffset lesen ("N G obj ... endobj"). expect_num < 0 = beliebig. */
static pdf_o* pdf_lies_obj_bei(pdf_doc* D, uint64_t off, int64_t expect_num, int32_t* onum, int32_t* ogen) {
    if (off >= D->n) return 0;
    size_t p = (size_t)off;
    pdf_lex L; L.b = D->d; L.n = D->n; L.p = p;
    pdf_skip_ws(&L);
    pdf_o a, b; pdf_zero(&a, sizeof a); pdf_zero(&b, sizeof b);
    if (!pdf_parse_zahl_lex(&L, &a) || a.t != PO_INT) return 0;
    pdf_skip_ws(&L);
    if (!pdf_parse_zahl_lex(&L, &b) || b.t != PO_INT) return 0;
    pdf_skip_ws(&L);
    if (!(L.p + 3 <= L.n && L.b[L.p] == 'o' && L.b[L.p + 1] == 'b' && L.b[L.p + 2] == 'j')) return 0;
    L.p += 3;
    if (expect_num >= 0 && a.u.i != expect_num) return 0;
    if (onum) *onum = (int32_t)a.u.i;
    if (ogen) *ogen = (int32_t)b.u.i;
    size_t pos = L.p;
    pdf_o* o = pdf_parse_roh(D, D->d, D->n, &pos, 1, 1);
    if (!o) return 0;
    /* Strom? */
    if (o->t == PO_DICT) {
        pdf_lex L2; L2.b = D->d; L2.n = D->n; L2.p = pos;
        pdf_skip_ws(&L2);
        if (L2.p + 6 <= L2.n && L2.b[L2.p] == 's' && L2.b[L2.p+1] == 't' && L2.b[L2.p+2] == 'r' && L2.b[L2.p+3] == 'e' && L2.b[L2.p+4] == 'a' && L2.b[L2.p+5] == 'm') {
            size_t sp = L2.p + 6;
            if (sp < D->n && D->d[sp] == 13) { sp++; if (sp < D->n && D->d[sp] == 10) sp++; }
            else if (sp < D->n && D->d[sp] == 10) sp++;
            o->t = PO_STREAM;
            o->sdata = D->d + sp;
            /* Laenge */
            int64_t len = -1;
            pdf_o* lo = pdf_dget_roh(o, "Length");
            if (lo) {
                if (lo->t == PO_INT) len = lo->u.i;
                else if (lo->t == PO_REF && (int32_t)lo->n != a.u.i) { pdf_o* r = pdf_get(D, lo); if (r->t == PO_INT) len = r->u.i; }
            }
            int ok = 0;
            if (len >= 0 && sp + (uint64_t)len <= D->n) {
                size_t e = sp + (size_t)len;
                /* "endstream" soll (nach Leerraum) folgen */
                size_t q = e; while (q < D->n && (D->d[q] == 10 || D->d[q] == 13 || D->d[q] == 32)) q++;
                if (q + 9 <= D->n && D->d[q] == 'e' && D->d[q+1] == 'n' && D->d[q+2] == 'd' && D->d[q+3] == 's') ok = 1;
            }
            if (!ok) {
                uint64_t e = pdf_suche_vor(D->d, D->n, "endstream", sp);
                if (e == (uint64_t)-1) e = D->n;
                /* Leerzeile vor endstream gehoert nicht zum Strom */
                size_t ee = (size_t)e;
                if (ee > sp && D->d[ee - 1] == 10) ee--;
                if (ee > sp && D->d[ee - 1] == 13) ee--;
                len = (int64_t)(ee - sp);
            }
            o->slen = (uint32_t)len;
            o->onum = (int32_t)a.u.i; o->ogen = (int32_t)b.u.i;
        }
    }
    return o;
}

/* Objekt aus Objektstrom: alle Objekte des Stroms in den Cache laden */
static const uint8_t* pdf_stream_decode(pdf_doc* D, pdf_o* st, size_t* len, const char** img_filter, pdf_o** img_parms);

static int pdf_lade_objstm(pdf_doc* D, uint32_t stmnum) {
    pdf_o* st = pdf_lade_obj(D, stmnum);
    if (!st || st->t != PO_STREAM) return 0;
    uint8_t* m = pdf_temp_marke(&D->mem);
    size_t len = 0;
    const uint8_t* data = pdf_stream_decode(D, st, &len, 0, 0);
    int ok = 0;
    if (data) {
        int64_t cnt = pdf_int(pdf_dget(D, st, "N"), 0), first = pdf_int(pdf_dget(D, st, "First"), 0);
        if (cnt > 0 && cnt < 200000 && first >= 0 && (size_t)first <= len) {
            /* Paare (num, offset) */
            pdf_lex L; L.b = data; L.n = len; L.p = 0;
            uint32_t* nums = (uint32_t*)pdf_temp_alloc(&D->mem, sizeof(uint32_t) * (size_t)cnt * 2);
            if (nums) {
                int64_t got = 0;
                for (int64_t i = 0; i < cnt; i++) {
                    pdf_o a, b; pdf_zero(&a, sizeof a); pdf_zero(&b, sizeof b);
                    pdf_skip_ws(&L);
                    if (!pdf_parse_zahl_lex(&L, &a)) break;
                    pdf_skip_ws(&L);
                    if (!pdf_parse_zahl_lex(&L, &b)) break;
                    nums[i * 2] = (uint32_t)a.u.i; nums[i * 2 + 1] = (uint32_t)b.u.i; got++;
                }
                for (int64_t i = 0; i < got; i++) {
                    uint32_t num = nums[i * 2];
                    size_t pos = (size_t)first + nums[i * 2 + 1];
                    if (pos >= len || num >= PDF_MAX_OBJ) continue;
                    if (!pdf_xr_reserviere(D, num + 1)) continue;
                    /* nur laden, wenn der Querverweis genau auf diesen Strom zeigt (sonst gilt eine neuere Fassung) */
                    if (D->xr[num].typ != 2 || D->xr[num].off != stmnum) continue;
                    if (D->cache[num]) continue;
                    size_t pp = pos;
                    pdf_o* o = pdf_parse_roh(D, data, len, &pp, 1, 1);
                    if (o) D->cache[num] = o;
                }
                ok = 1;
            }
        }
    }
    pdf_temp_zurueck(&D->mem, m);
    return ok;
}

static int pdf_baue_xref_neu(pdf_doc* D);

static pdf_o* pdf_lade_obj(pdf_doc* D, uint32_t num) {
    if (num >= D->xr_n || num >= PDF_MAX_OBJ) return &pdf_null_obj;
    if (D->cache[num]) return D->cache[num];
    if (D->tiefe > 24) return &pdf_null_obj;
    D->tiefe++;
    pdf_xr* x = &D->xr[num];
    pdf_o* o = 0;
    if (x->typ == 1) {
        int32_t on = 0, og = 0;
        o = pdf_lies_obj_bei(D, x->off, (int64_t)num, &on, &og);
        if (!o && !D->reparatur_versucht && !D->repariert) {
            /* Offset falsch: einmal alles neu aufbauen */
            D->reparatur_versucht = 1;
            if (pdf_baue_xref_neu(D)) { D->tiefe--; return pdf_lade_obj(D, num); }
        }
        if (o) {
            if (D->krypto && D->krypto_ok && (int32_t)num != D->enc_num) {
                if (o->t == PO_STREAM) {
                    /* Strom: Woerterbuchstrings jetzt, Daten spaeter */
                    for (uint32_t i = 0; i < o->n; i++) pdf_entschluessle_baum(D, o->u.a[i], on, og, 0);
                } else pdf_entschluessle_baum(D, o, on, og, 0);
            }
            D->cache[num] = o;
        }
    } else if (x->typ == 2) {
        D->tiefe--;   /* Rekursion in pdf_lade_objstm zaehlt selbst */
        D->tiefe++;
        pdf_lade_objstm(D, (uint32_t)x->off);
        o = D->cache[num];
    }
    D->tiefe--;
    return o ? o : &pdf_null_obj;
}

/* ───────── Querverweistabelle lesen ───────── */
static int pdf_lies_xref_abschnitt(pdf_doc* D, uint64_t off, pdf_o** trailer_out, int tiefe);

/* Hilfsmarkierung: 0xFE = "nie gesetzt". Wir initialisieren neue Eintraege mit 0xFE. */
static int pdf_xr_init_neu(pdf_doc* D) {
    D->xr_n = 0; D->xr = 0; D->cache = 0;
    if (!pdf_xr_reserviere(D, 64)) return 0;
    for (uint32_t i = 0; i < D->xr_n; i++) D->xr[i].typ = 0xFE;
    return 1;
}
static int pdf_xr_wachse(pdf_doc* D, uint32_t n) {
    uint32_t alt = D->xr_n;
    if (!pdf_xr_reserviere(D, n)) return 0;
    for (uint32_t i = alt; i < D->xr_n; i++) D->xr[i].typ = 0xFE;
    return 1;
}
static void pdf_xr_set(pdf_doc* D, uint32_t num, uint8_t typ, uint64_t off, uint32_t gen, int ueberschreiben) {
    if (num >= PDF_MAX_OBJ) return;
    if (!pdf_xr_wachse(D, num + 1)) return;
    pdf_xr* x = &D->xr[num];
    if (x->typ != 0xFE && !ueberschreiben) return;
    x->typ = typ; x->off = off; x->gen_oder_idx = gen;
}

static int pdf_lies_xref_abschnitt(pdf_doc* D, uint64_t off, pdf_o** trailer_out, int tiefe) {
    if (tiefe > 64 || off >= D->n) return 0;
    pdf_lex L; L.b = D->d; L.n = D->n; L.p = (size_t)off;
    pdf_skip_ws(&L);
    pdf_o* tr = 0;
    if (L.p + 4 <= L.n && L.b[L.p] == 'x' && L.b[L.p+1] == 'r' && L.b[L.p+2] == 'e' && L.b[L.p+3] == 'f') {
        L.p += 4;
        for (;;) {
            pdf_skip_ws(&L);
            if (L.p >= L.n) return 0;
            if (L.b[L.p] == 't') break;   /* trailer */
            pdf_o a, b; pdf_zero(&a, sizeof a); pdf_zero(&b, sizeof b);
            if (!pdf_parse_zahl_lex(&L, &a)) return 0;
            pdf_skip_ws(&L);
            if (!pdf_parse_zahl_lex(&L, &b)) return 0;
            int64_t first = a.u.i, cnt = b.u.i;
            if (cnt < 0 || cnt > PDF_MAX_OBJ || first < 0) return 0;
            for (int64_t i = 0; i < cnt; i++) {
                pdf_o o1, o2; pdf_zero(&o1, sizeof o1); pdf_zero(&o2, sizeof o2);
                pdf_skip_ws(&L);
                if (!pdf_parse_zahl_lex(&L, &o1)) return 0;
                pdf_skip_ws(&L);
                if (!pdf_parse_zahl_lex(&L, &o2)) return 0;
                pdf_skip_ws(&L);
                if (L.p >= L.n) return 0;
                int f = L.b[L.p++];
                if (f == 'n') pdf_xr_set(D, (uint32_t)(first + i), 1, (uint64_t)o1.u.i, (uint32_t)o2.u.i, 0);
                else if (f == 'f') pdf_xr_set(D, (uint32_t)(first + i), 0, 0, (uint32_t)o2.u.i, 0);
                else return 0;
            }
        }
        /* "trailer" */
        if (!(L.p + 7 <= L.n && L.b[L.p] == 't' && L.b[L.p+1] == 'r')) return 0;
        L.p += 7;
        tr = pdf_parse_roh(D, D->d, D->n, &L.p, 1, 1);
        if (!tr || tr->t != PO_DICT) return 0;
        pdf_o* xs = pdf_dget_roh(tr, "XRefStm");
        if (xs && pdf_ist_zahl(xs)) pdf_lies_xref_abschnitt(D, (uint64_t)pdf_int(xs, 0), 0, tiefe + 1);   /* Hybrid: Strom hat Vorrang ueber Prev */
    } else {
        /* Querverweisstrom */
        int32_t on = 0, og = 0;
        pdf_o* st = pdf_lies_obj_bei(D, off, -1, &on, &og);
        if (!st || st->t != PO_STREAM || !pdf_name_ist(pdf_dget(D, st, "Type"), "XRef")) return 0;
        st->krypto_aus = 1;
        uint8_t* m = pdf_temp_marke(&D->mem);
        size_t len = 0;
        const uint8_t* data = pdf_stream_decode(D, st, &len, 0, 0);
        if (!data) { pdf_temp_zurueck(&D->mem, m); return 0; }
        pdf_o* w = pdf_dget(D, st, "W");
        int w0 = (int)pdf_int(pdf_aget(D, w, 0), 0), w1 = (int)pdf_int(pdf_aget(D, w, 1), 0), w2 = (int)pdf_int(pdf_aget(D, w, 2), 0);
        int64_t size = pdf_int(pdf_dget(D, st, "Size"), 0);
        if (w0 < 0 || w1 < 0 || w2 < 0 || w0 > 8 || w1 > 8 || w2 > 8 || w0 + w1 + w2 == 0) { pdf_temp_zurueck(&D->mem, m); return 0; }
        pdf_o* idx = pdf_dget(D, st, "Index");
        int64_t secs[2 * 256]; int ns = 0;
        if (idx->t == PO_ARR && idx->n >= 2) {
            for (uint32_t i = 0; i + 1 < idx->n && ns < 256; i += 2) { secs[ns * 2] = pdf_int(pdf_aget(D, idx, i), 0); secs[ns * 2 + 1] = pdf_int(pdf_aget(D, idx, i + 1), 0); ns++; }
        } else { secs[0] = 0; secs[1] = size; ns = 1; }
        size_t zl = (size_t)(w0 + w1 + w2), p = 0;
        for (int s = 0; s < ns; s++) {
            for (int64_t i = 0; i < secs[s * 2 + 1]; i++) {
                if (p + zl > len) break;
                uint64_t f0 = 0, f1 = 0, f2 = 0;
                for (int k = 0; k < w0; k++) f0 = (f0 << 8) | data[p++];
                for (int k = 0; k < w1; k++) f1 = (f1 << 8) | data[p++];
                for (int k = 0; k < w2; k++) f2 = (f2 << 8) | data[p++];
                if (w0 == 0) f0 = 1;
                uint32_t num = (uint32_t)(secs[s * 2] + i);
                if (f0 == 1) pdf_xr_set(D, num, 1, f1, (uint32_t)f2, 0);
                else if (f0 == 2) pdf_xr_set(D, num, 2, f1, (uint32_t)f2, 0);
                else if (f0 == 0) pdf_xr_set(D, num, 0, 0, 0, 0);
            }
        }
        pdf_temp_zurueck(&D->mem, m);
        tr = st;
    }
    if (trailer_out && !*trailer_out) *trailer_out = tr;
    pdf_o* prev = pdf_dget_roh(tr, "Prev");
    if (prev && pdf_ist_zahl(prev)) {
        /* aeltere Abschnitte: schon gesetzte Eintraege bleiben */
        pdf_lies_xref_abschnitt(D, (uint64_t)pdf_int(prev, 0), trailer_out, tiefe + 1);
    }
    /* Fehlende Trailer-Schluessel (Root/Encrypt/ID) aus aelteren uebernehmen ist unnoetig: der neueste Trailer reicht meist */
    return 1;
}

/* ───────── Neuaufbau durch Durchsuchen der Datei ───────── */
static int pdf_baue_xref_neu(pdf_doc* D) {
    D->repariert = 1;
    /* alles verwerfen, Cache neu */
    if (!pdf_xr_init_neu(D)) return 0;
    for (uint32_t i = 0; i < D->xr_n; i++) D->cache[i] = 0;
    pdf_o* best_trailer = 0;
    size_t n = D->n; const uint8_t* d = D->d;
    for (size_t i = 0; i + 3 < n; i++) {
        /* Zeilenanfang oder Leerraum davor */
        if (!(d[i] >= '0' && d[i] <= '9')) continue;
        if (i > 0 && !pdf_ws(d[i - 1]) ) continue;
        size_t p = i; uint64_t num = 0; int dg = 0;
        while (p < n && d[p] >= '0' && d[p] <= '9' && dg < 10) { num = num * 10 + (uint64_t)(d[p] - '0'); p++; dg++; }
        if (p >= n || !pdf_ws(d[p])) continue;
        while (p < n && pdf_ws(d[p])) p++;
        uint64_t gen = 0; int g2 = 0;
        while (p < n && d[p] >= '0' && d[p] <= '9' && g2 < 6) { gen = gen * 10 + (uint64_t)(d[p] - '0'); p++; g2++; }
        if (!g2) continue;
        while (p < n && pdf_ws(d[p])) p++;
        if (p + 3 <= n && d[p] == 'o' && d[p+1] == 'b' && d[p+2] == 'j' && (p + 3 == n || !pdf_regular(d[p+3]) )) {
            if (num < PDF_MAX_OBJ) pdf_xr_set(D, (uint32_t)num, 1, i, (uint32_t)gen, 1);   /* spaeteres ueberschreibt */
            i = p + 2;
        }
    }
    /* trailer-Woerterbuecher und XRef-Stroeme sammeln: der letzte mit /Root gewinnt */
    for (size_t i = 0; i + 7 < n; i++) {
        if (d[i] == 't' && d[i+1] == 'r' && d[i+2] == 'a' && d[i+3] == 'i' && d[i+4] == 'l' && d[i+5] == 'e' && d[i+6] == 'r') {
            size_t p = i + 7;
            pdf_o* t = pdf_parse_roh(D, d, n, &p, 1, 1);
            if (t && t->t == PO_DICT && pdf_dget_roh(t, "Root")) best_trailer = t;
        }
    }
    /* Objektstroeme registrieren + XRef-Stroeme als Trailer */
    for (uint32_t k = 1; k < D->xr_n; k++) {
        if (D->xr[k].typ != 1) continue;
        /* Kopf grob pruefen: enthaelt der Objektkopf "/Type /ObjStm" oder "/Type /XRef"? */
        size_t off = (size_t)D->xr[k].off;
        size_t lim = off + 400; if (lim > n) lim = n;
        int objstm = 0, xrefs = 0;
        for (size_t q = off; q + 6 < lim; q++) {
            if (d[q] == '/' && d[q+1] == 'T' && d[q+2] == 'y' && d[q+3] == 'p' && d[q+4] == 'e') {
                size_t r = q + 5; while (r < lim && pdf_ws(d[r])) r++;
                if (r + 7 <= lim && d[r] == '/' && d[r+1] == 'O' && d[r+2] == 'b' && d[r+3] == 'j' && d[r+4] == 'S' && d[r+5] == 't' && d[r+6] == 'm') objstm = 1;
                if (r + 5 <= lim && d[r] == '/' && d[r+1] == 'X' && d[r+2] == 'R' && d[r+3] == 'e' && d[r+4] == 'f') xrefs = 1;
            }
        }
        if (xrefs && !best_trailer) {
            int32_t on, og;
            pdf_o* st = pdf_lies_obj_bei(D, off, -1, &on, &og);
            if (st && st->t == PO_STREAM && pdf_dget_roh(st, "Root")) best_trailer = st;
        }
        if (objstm) {
            int32_t on, og;
            pdf_o* st = pdf_lies_obj_bei(D, off, -1, &on, &og);
            if (st && st->t == PO_STREAM) {
                /* Inhalt bei Verschluesselung erst nach Schluesselbildung moeglich; hier nur ohne Verschluesselung */
                st->krypto_aus = 0;
                D->cache[k] = st;
                uint8_t* m = pdf_temp_marke(&D->mem);
                size_t len = 0;
                const uint8_t* data = pdf_stream_decode(D, st, &len, 0, 0);
                if (data) {
                    int64_t cnt = pdf_int(pdf_dget(D, st, "N"), 0);
                    pdf_lex L; L.b = data; L.n = len; L.p = 0;
                    for (int64_t j = 0; j < cnt && j < 200000; j++) {
                        pdf_o a, b; pdf_zero(&a, sizeof a); pdf_zero(&b, sizeof b);
                        pdf_skip_ws(&L);
                        if (!pdf_parse_zahl_lex(&L, &a)) break;
                        pdf_skip_ws(&L);
                        if (!pdf_parse_zahl_lex(&L, &b)) break;
                        if (a.u.i >= 0 && a.u.i < PDF_MAX_OBJ) pdf_xr_set(D, (uint32_t)a.u.i, 2, k, (uint32_t)j, 0);
                    }
                }
                pdf_temp_zurueck(&D->mem, m);
            }
        }
    }
    if (best_trailer) D->trailer = best_trailer;
    return D->trailer != 0;
}

/* ═══════════════════════════════════════════
 * Filter
 * ═══════════════════════════════════════════ */
typedef struct { uint8_t* b; size_t len, cap; pdf_mem* m; int fehler; } pdf_ob;

static int pdf_ob_start(pdf_ob* o, pdf_mem* m, size_t erwartet) {
    o->m = m; o->len = 0; o->fehler = 0;
    size_t cap = erwartet < 1024 ? 1024 : erwartet;
    o->b = (uint8_t*)pdf_temp_alloc(m, cap);
    o->cap = o->b ? (size_t)((m->lo - o->b)) : 0;
    if (!o->b) { o->fehler = 1; return 0; }
    return 1;
}
/* wachsen: der Puffer ist das letzte Temp-Stueck -> Obergrenze anheben */
static int pdf_ob_wachse(pdf_ob* o, size_t min) {
    if (o->fehler) return 0;
    size_t add = o->cap < (1u << 20) ? o->cap : (1u << 20);
    if (add < min) add = min;
    if (add > (size_t)(o->m->hi - o->m->lo)) { add = (size_t)(o->m->hi - o->m->lo) & ~(size_t)15; if (add < min) { o->fehler = 1; o->m->oom = 1; return 0; } }
    o->m->lo += (add + 15) & ~(size_t)15; o->cap = (size_t)(o->m->lo - o->b);
    return 1;
}
static inline void pdf_ob_put(pdf_ob* o, uint8_t c) {
    if (o->len >= o->cap && !pdf_ob_wachse(o, 1)) return;
    o->b[o->len++] = c;
}
static void pdf_ob_fertig(pdf_ob* o) {
    /* ueberschuessigen Platz zurueckgeben */
    uint8_t* ende = o->b + ((o->len + 15) & ~(size_t)15);
    if (ende <= o->m->lo) o->m->lo = ende > o->b ? ende : o->b + 16;
}

/* ---- Inflate (RFC 1950/1951), tolerant: bei Fehlern bleibt das bisher Entpackte ---- */
typedef struct { const uint8_t* s; size_t n, p; uint32_t bits; int nb; } pdf_inf;
typedef struct { uint16_t cnt[16]; uint16_t sym[288]; } pdf_huff;

static inline int pdf_inf_bit(pdf_inf* I) {
    if (I->nb == 0) { if (I->p >= I->n) return -1; I->bits = I->s[I->p++]; I->nb = 8; }
    int b = (int)(I->bits & 1); I->bits >>= 1; I->nb--; return b;
}
static int pdf_inf_bits(pdf_inf* I, int n) {
    int v = 0;
    for (int i = 0; i < n; i++) { int b = pdf_inf_bit(I); if (b < 0) return -1; v |= b << i; }
    return v;
}
static void pdf_huff_bau(pdf_huff* h, const uint8_t* len, int n) {
    for (int i = 0; i < 16; i++) h->cnt[i] = 0;
    for (int i = 0; i < n; i++) h->cnt[len[i]]++;
    h->cnt[0] = 0;
    uint16_t off[16]; off[1] = 0;
    for (int i = 1; i < 15; i++) off[i + 1] = (uint16_t)(off[i] + h->cnt[i]);
    for (int i = 0; i < n; i++) if (len[i]) h->sym[off[len[i]]++] = (uint16_t)i;
}
static int pdf_huff_dek(pdf_inf* I, const pdf_huff* h) {
    int code = 0, first = 0, index = 0;
    for (int l = 1; l < 16; l++) {
        int b = pdf_inf_bit(I); if (b < 0) return -1;
        code |= b;
        int c = h->cnt[l];
        if (code - c < first) return h->sym[index + (code - first)];
        index += c; first += c; first <<= 1; code <<= 1;
    }
    return -1;
}
static const uint16_t pdf_lb[29] = {3,4,5,6,7,8,9,10,11,13,15,17,19,23,27,31,35,43,51,59,67,83,99,115,131,163,195,227,258};
static const uint8_t  pdf_le[29] = {0,0,0,0,0,0,0,0,1,1,1,1,2,2,2,2,3,3,3,3,4,4,4,4,5,5,5,5,0};
static const uint16_t pdf_db[30] = {1,2,3,4,5,7,9,13,17,25,33,49,65,97,129,193,257,385,513,769,1025,1537,2049,3073,4097,6145,8193,12289,16385,24577};
static const uint8_t  pdf_de[30] = {0,0,0,0,1,1,2,2,3,3,4,4,5,5,6,6,7,7,8,8,9,9,10,10,11,11,12,12,13,13};

static int pdf_inf_block(pdf_inf* I, pdf_ob* o, const pdf_huff* lh, const pdf_huff* dh) {
    for (;;) {
        int s = pdf_huff_dek(I, lh);
        if (s < 0) return -1;
        if (s < 256) { pdf_ob_put(o, (uint8_t)s); if (o->fehler) return -2; }
        else if (s == 256) return 0;
        else {
            s -= 257; if (s >= 29) return -1;
            int e = pdf_inf_bits(I, pdf_le[s]); if (e < 0) return -1;
            int len = pdf_lb[s] + e;
            int ds = pdf_huff_dek(I, dh); if (ds < 0 || ds >= 30) return -1;
            e = pdf_inf_bits(I, pdf_de[ds]); if (e < 0) return -1;
            size_t dist = (size_t)(pdf_db[ds] + e);
            if (dist > o->len) return -1;
            for (int k = 0; k < len; k++) {
                if (o->len >= o->cap && !pdf_ob_wachse(o, 1)) return -2;
                o->b[o->len] = o->b[o->len - dist]; o->len++;
            }
        }
    }
}
static void pdf_inflate(const uint8_t* src, size_t n, pdf_ob* o, int zlib_kopf) {
    pdf_inf I; I.s = src; I.n = n; I.p = 0; I.bits = 0; I.nb = 0;
    if (zlib_kopf && n >= 2 && ((src[0] & 0x0F) == 8) && (((src[0] << 8) | src[1]) % 31 == 0)) {
        I.p = 2; if (src[1] & 0x20) I.p += 4;
    }
    static pdf_huff fl, fd; static int fix_ok;
    if (!fix_ok) {
        uint8_t l[288];
        for (int i = 0; i < 144; i++) l[i] = 8; for (int i = 144; i < 256; i++) l[i] = 9;
        for (int i = 256; i < 280; i++) l[i] = 7; for (int i = 280; i < 288; i++) l[i] = 8;
        pdf_huff_bau(&fl, l, 288);
        for (int i = 0; i < 30; i++) l[i] = 5;
        pdf_huff_bau(&fd, l, 30);
        fix_ok = 1;
    }
    for (;;) {
        int last = pdf_inf_bit(&I); if (last < 0) return;
        int typ = pdf_inf_bits(&I, 2); if (typ < 0) return;
        if (typ == 0) {
            I.nb = 0;
            if (I.p + 4 > I.n) return;
            size_t len = (size_t)I.s[I.p] | ((size_t)I.s[I.p + 1] << 8);
            I.p += 4;
            if (I.p + len > I.n) len = I.n - I.p;
            for (size_t k = 0; k < len; k++) pdf_ob_put(o, I.s[I.p + k]);
            I.p += len;
            if (o->fehler) return;
        } else if (typ == 1) {
            if (pdf_inf_block(&I, o, &fl, &fd) != 0) return;
        } else if (typ == 2) {
            int nlen = pdf_inf_bits(&I, 5), ndist = pdf_inf_bits(&I, 5), ncode = pdf_inf_bits(&I, 4);
            if (nlen < 0 || ndist < 0 || ncode < 0) return;
            nlen += 257; ndist += 1; ncode += 4;
            if (nlen > 286 || ndist > 30) return;
            static const uint8_t ord[19] = {16,17,18,0,8,7,9,6,10,5,11,4,12,3,13,2,14,1,15};
            uint8_t lens[320]; for (int i = 0; i < 19; i++) lens[i] = 0;
            for (int i = 0; i < ncode; i++) { int v = pdf_inf_bits(&I, 3); if (v < 0) return; lens[ord[i]] = (uint8_t)v; }
            pdf_huff ch; pdf_huff_bau(&ch, lens, 19);
            uint8_t all[320]; int idx = 0;
            while (idx < nlen + ndist) {
                int sym = pdf_huff_dek(&I, &ch); if (sym < 0) return;
                if (sym < 16) all[idx++] = (uint8_t)sym;
                else {
                    int rep, val = 0;
                    if (sym == 16) { if (idx == 0) return; val = all[idx - 1]; int e = pdf_inf_bits(&I, 2); if (e < 0) return; rep = 3 + e; }
                    else if (sym == 17) { int e = pdf_inf_bits(&I, 3); if (e < 0) return; rep = 3 + e; }
                    else { int e = pdf_inf_bits(&I, 7); if (e < 0) return; rep = 11 + e; }
                    if (idx + rep > nlen + ndist) return;
                    while (rep--) all[idx++] = (uint8_t)val;
                }
            }
            pdf_huff lh, dh;
            pdf_huff_bau(&lh, all, nlen); pdf_huff_bau(&dh, all + nlen, ndist);
            if (pdf_inf_block(&I, o, &lh, &dh) != 0) return;
        } else return;
        if (last) return;
    }
}

/* ---- LZW ---- */
static void pdf_lzw(const uint8_t* src, size_t n, pdf_ob* o, int early) {
    /* Tabelle: Praefix + Zeichen */
    static uint16_t pre[4096]; static uint8_t chr[4096], lenv[4096]; /* lenv: Laenge min(255) */
    uint32_t buf = 0; int nb = 0; size_t p = 0;
    int next = 258, bits = 9; int prev = -1;
    uint8_t tmp[4100];
    for (;;) {
        while (nb < bits && p < n) { buf = (buf << 8) | src[p++]; nb += 8; }
        if (nb < bits) break;
        int code = (int)((buf >> (nb - bits)) & ((1u << bits) - 1)); nb -= bits;
        if (code == 256) { next = 258; bits = 9; prev = -1; continue; }
        if (code == 257) break;
        int len = 0;
        if (code < 256) { tmp[0] = (uint8_t)code; len = 1; }
        else if (code < next) {
            int c = code; int l = 0;
            while (c >= 258 && l < 4096) { tmp[l++] = chr[c]; c = pre[c]; }
            tmp[l++] = (uint8_t)c;
            for (int i = 0; i < l / 2; i++) { uint8_t t = tmp[i]; tmp[i] = tmp[l - 1 - i]; tmp[l - 1 - i] = t; }
            len = l;
        } else if (code == next && prev >= 0) {
            int c = prev; int l = 0;
            while (c >= 258 && l < 4090) { tmp[l++] = chr[c]; c = pre[c]; }
            tmp[l++] = (uint8_t)c;
            for (int i = 0; i < l / 2; i++) { uint8_t t = tmp[i]; tmp[i] = tmp[l - 1 - i]; tmp[l - 1 - i] = t; }
            tmp[l] = tmp[0]; len = l + 1;
        } else break;
        for (int i = 0; i < len; i++) pdf_ob_put(o, tmp[i]);
        if (o->fehler) return;
        if (prev >= 0 && next < 4096) { pre[next] = (uint16_t)prev; chr[next] = tmp[0]; lenv[next] = 0; next++; }
        prev = code;
        int lim = next + (early ? 1 : 0);
        if (lim >= 2048) bits = 12; else if (lim >= 1024) bits = 11; else if (lim >= 512) bits = 10; else bits = 9;
    }
}

static void pdf_ascii85(const uint8_t* s, size_t n, pdf_ob* o) {
    uint32_t t[5]; int k = 0;
    for (size_t i = 0; i < n; i++) {
        int c = s[i];
        if (pdf_ws(c)) continue;
        if (c == '~') break;
        if (c == 'z' && k == 0) { pdf_ob_put(o, 0); pdf_ob_put(o, 0); pdf_ob_put(o, 0); pdf_ob_put(o, 0); continue; }
        if (c < '!' || c > 'u') continue;
        t[k++] = (uint32_t)(c - '!');
        if (k == 5) {
            uint32_t v = ((((t[0] * 85 + t[1]) * 85 + t[2]) * 85 + t[3]) * 85 + t[4]);
            pdf_ob_put(o, (uint8_t)(v >> 24)); pdf_ob_put(o, (uint8_t)(v >> 16)); pdf_ob_put(o, (uint8_t)(v >> 8)); pdf_ob_put(o, (uint8_t)v);
            k = 0;
        }
    }
    if (k > 1) {
        for (int i = k; i < 5; i++) t[i] = 84;
        uint32_t v = ((((t[0] * 85 + t[1]) * 85 + t[2]) * 85 + t[3]) * 85 + t[4]);
        for (int i = 0; i < k - 1; i++) pdf_ob_put(o, (uint8_t)(v >> (24 - 8 * i)));
    }
}
static void pdf_asciihex(const uint8_t* s, size_t n, pdf_ob* o) {
    int hi = -1;
    for (size_t i = 0; i < n; i++) {
        if (s[i] == '>') break;
        int v = pdf_hexval(s[i]); if (v < 0) continue;
        if (hi < 0) hi = v; else { pdf_ob_put(o, (uint8_t)(hi * 16 + v)); hi = -1; }
    }
    if (hi >= 0) pdf_ob_put(o, (uint8_t)(hi * 16));
}
static void pdf_runlength(const uint8_t* s, size_t n, pdf_ob* o) {
    size_t i = 0;
    while (i < n) {
        int l = s[i++];
        if (l == 128) break;
        if (l < 128) { for (int k = 0; k <= l && i < n; k++) pdf_ob_put(o, s[i++]); }
        else { if (i >= n) break; uint8_t c = s[i++]; for (int k = 0; k < 257 - l; k++) pdf_ob_put(o, c); }
    }
}

/* Predictor (PNG 10-15, TIFF 2), in place; Rueckgabe neue Laenge */
static size_t pdf_predictor(uint8_t* b, size_t n, int pred, int colors, int bpc, int cols) {
    if (pred < 2) return n;
    if (colors < 1) colors = 1; if (bpc < 1) bpc = 8; if (cols < 1) cols = 1;
    size_t bpp = (size_t)((colors * bpc + 7) / 8);
    size_t rowb = ((size_t)cols * (size_t)colors * (size_t)bpc + 7) / 8;
    if (pred == 2) {
        if (bpc == 8) {
            for (size_t r = 0; r + rowb <= n; r += rowb)
                for (size_t i = (size_t)colors; i < rowb; i++) b[r + i] = (uint8_t)(b[r + i] + b[r + i - (size_t)colors]);
        } else if (bpc == 16) {
            for (size_t r = 0; r + rowb <= n; r += rowb)
                for (size_t i = (size_t)colors * 2; i + 1 < rowb; i += 2) {
                    uint32_t v = (uint32_t)((b[r + i] << 8) | b[r + i + 1]) + (uint32_t)((b[r + i - (size_t)colors * 2] << 8) | b[r + i + 1 - (size_t)colors * 2]);
                    b[r + i] = (uint8_t)(v >> 8); b[r + i + 1] = (uint8_t)v;
                }
        }
        return n;
    }
    /* PNG: jede Zeile hat 1 Byte Filtertyp */
    size_t in = 0, out = 0;
    uint8_t* prev = 0;
    while (in + 1 + rowb <= n || (in + 1 < n && n - in - 1 > 0)) {
        size_t have = n - in - 1; size_t rl = have < rowb ? have : rowb;
        int ft = b[in++];
        uint8_t* cur = b + out;
        /* Zeilendaten an die Ausgabestelle schieben (out <= in) */
        for (size_t i = 0; i < rl; i++) cur[i] = b[in + i];
        for (size_t i = rl; i < rowb; i++) cur[i] = 0;
        in += rl;
        switch (ft) {
            case 1: for (size_t i = bpp; i < rowb; i++) cur[i] = (uint8_t)(cur[i] + cur[i - bpp]); break;
            case 2: if (prev) for (size_t i = 0; i < rowb; i++) cur[i] = (uint8_t)(cur[i] + prev[i]); break;
            case 3:
                for (size_t i = 0; i < rowb; i++) {
                    int a = i >= bpp ? cur[i - bpp] : 0, up = prev ? prev[i] : 0;
                    cur[i] = (uint8_t)(cur[i] + ((a + up) >> 1));
                }
                break;
            case 4:
                for (size_t i = 0; i < rowb; i++) {
                    int a = i >= bpp ? cur[i - bpp] : 0, up = prev ? prev[i] : 0, c = (prev && i >= bpp) ? prev[i - bpp] : 0;
                    int p = a + up - c, pa = p > a ? p - a : a - p, pb = p > up ? p - up : up - p, pc = p > c ? p - c : c - p;
                    int pr = (pa <= pb && pa <= pc) ? a : (pb <= pc ? up : c);
                    cur[i] = (uint8_t)(cur[i] + pr);
                }
                break;
            default: break;
        }
        prev = cur; out += rowb;
        if (rl < rowb) break;
    }
    return out;
}

static int pdf_filter_ist_bild(const char* f) {
    return pdf_seq(f, "DCTDecode") || pdf_seq(f, "DCT") || pdf_seq(f, "JPXDecode") || pdf_seq(f, "CCITTFaxDecode") || pdf_seq(f, "CCF") || pdf_seq(f, "JBIG2Decode");
}

/*
 * Datenstrom entschluesseln + entpacken. Ergebnis liegt im Temp-Bereich (oder direkt in der Datei, wenn weder
 * verschluesselt noch gefiltert). Stoesst die Kette auf einen Bildfilter (DCT/JPX/CCITT/JBIG2) und ist img_filter
 * gesetzt, wird dort angehalten: *img_filter = Name, *img_parms = DecodeParms, Daten = Eingabe dieses Filters.
 * Ist img_filter NULL, wird ein Bildfilter nicht ausgefuehrt (Rueckgabe NULL).
 */
static const uint8_t* pdf_stream_decode(pdf_doc* D, pdf_o* st, size_t* len, const char** img_filter, pdf_o** img_parms) {
    if (!st || st->t != PO_STREAM) { *len = 0; return 0; }
    const uint8_t* data = st->sdata; size_t n = st->slen;
    if (img_filter) *img_filter = 0;
    if (img_parms) *img_parms = 0;
    /* Entschluesseln */
    if (D->krypto && D->krypto_ok && !st->krypto_aus && st->onum > 0) {
        int identity = 0;
        pdf_o* fl = pdf_dget(D, st, "Filter");
        pdf_o* f0 = fl->t == PO_ARR ? pdf_aget(D, fl, 0) : fl;
        if (pdf_name_ist(f0, "Crypt")) {
            pdf_o* dp = pdf_dget(D, st, "DecodeParms"); if (dp->t == PO_ARR) dp = pdf_aget(D, dp, 0);
            pdf_o* nm = pdf_dget(D, dp, "Name");
            if (nm->t == PO_NULL || pdf_name_ist(nm, "Identity")) identity = 1;
        }
        if (pdf_name_ist(pdf_dget(D, st, "Type"), "XRef")) identity = 1;
        if (pdf_name_ist(pdf_dget(D, st, "Type"), "Metadata") && !D->enc_metadata) identity = 1;
        if (!identity) {
            uint8_t* cp = (uint8_t*)pdf_temp_alloc(&D->mem, n + 16);
            if (!cp) { *len = 0; return 0; }
            pdf_copy(cp, data, n);
            n = pdf_entschluessle(D, st->onum, st->ogen, cp, n);
            data = cp;
        }
    }
    pdf_o* fl = pdf_dget(D, st, "Filter");
    if (fl->t == PO_NULL) fl = pdf_dget(D, st, "F");
    pdf_o* dp = pdf_dget(D, st, "DecodeParms");
    if (dp->t == PO_NULL) dp = pdf_dget(D, st, "DP");
    uint32_t nf = fl->t == PO_ARR ? fl->n : (fl->t == PO_NAME ? 1 : 0);
    for (uint32_t fi = 0; fi < nf; fi++) {
        pdf_o* f = fl->t == PO_ARR ? pdf_aget(D, fl, fi) : fl;
        pdf_o* p = dp->t == PO_ARR ? pdf_aget(D, dp, fi) : (nf == 1 ? dp : &pdf_null_obj);
        const char* fn = pdf_name(f);
        if (pdf_filter_ist_bild(fn)) {
            if (!img_filter) { *len = 0; return 0; }
            *img_filter = fn; if (img_parms) *img_parms = p;
            *len = n; return data;
        }
        if (pdf_seq(fn, "Crypt")) continue;
        pdf_ob o;
        size_t guess = n * 4; if (guess > pdf_mem_frei(&D->mem) / 2) guess = pdf_mem_frei(&D->mem) / 2;
        if (!pdf_ob_start(&o, &D->mem, guess)) { *len = 0; return 0; }
        if (pdf_seq(fn, "FlateDecode") || pdf_seq(fn, "Fl")) pdf_inflate(data, n, &o, 1);
        else if (pdf_seq(fn, "LZWDecode") || pdf_seq(fn, "LZW")) {
            int early = (int)pdf_int(pdf_dget(D, p, "EarlyChange"), 1);
            pdf_lzw(data, n, &o, early);
        }
        else if (pdf_seq(fn, "ASCII85Decode") || pdf_seq(fn, "A85")) pdf_ascii85(data, n, &o);
        else if (pdf_seq(fn, "ASCIIHexDecode") || pdf_seq(fn, "AHx")) pdf_asciihex(data, n, &o);
        else if (pdf_seq(fn, "RunLengthDecode") || pdf_seq(fn, "RL")) pdf_runlength(data, n, &o);
        else { /* unbekannt: unveraendert weiter */ o.len = 0; pdf_ob_fertig(&o); continue; }
        if (o.fehler && o.len == 0) { *len = 0; return 0; }
        size_t outn = o.len;
        if (pdf_seq(fn, "FlateDecode") || pdf_seq(fn, "Fl") || pdf_seq(fn, "LZWDecode") || pdf_seq(fn, "LZW")) {
            int pred = (int)pdf_int(pdf_dget(D, p, "Predictor"), 1);
            if (pred > 1) outn = pdf_predictor(o.b, outn, pred, (int)pdf_int(pdf_dget(D, p, "Colors"), 1),
                                               (int)pdf_int(pdf_dget(D, p, "BitsPerComponent"), 8), (int)pdf_int(pdf_dget(D, p, "Columns"), 1));
        }
        o.len = outn; pdf_ob_fertig(&o);
        data = o.b; n = outn;
    }
    *len = n;
    return data;
}

/* ═══════════════════════════════════════════
 * Verschluesselung (Standard-Sicherheitsverfahren, leeres Benutzerkennwort)
 * ═══════════════════════════════════════════ */
static const uint8_t pdf_pad32[32] = {
    0x28,0xBF,0x4E,0x5E,0x4E,0x75,0x8A,0x41,0x64,0x00,0x4E,0x56,0xFF,0xFA,0x01,0x08,
    0x2E,0x2E,0x00,0xB6,0xD0,0x68,0x3E,0x80,0x2F,0x0C,0xA9,0xFE,0x64,0x53,0x69,0x7A };

/* Revision 6: aufwendiger Hash (ISO 32000-2) */
static void pdf_hash_r6(const uint8_t* pw, size_t pwlen, const uint8_t* salt, const uint8_t* udata, uint8_t out[32]) {
    uint8_t K[64]; int klen = 32;
    {   /* Start: SHA-256(pw + salt + udata) */
        pk_sha256_t s; pk_sha256_init(&s);
        pk_sha256_add(&s, pw, pwlen); pk_sha256_add(&s, salt, 8); if (udata) pk_sha256_add(&s, udata, 48);
        pk_sha256_end(&s, K);
    }
    static uint8_t K1[(127 + 64 + 48) * 64];
    for (int round = 0; ; round++) {
        size_t unit = pwlen + (size_t)klen + (udata ? 48 : 0), k1 = 0;
        for (size_t i = 0; i < unit; i++) {} /* nur Laenge */
        uint8_t one[127 + 64 + 48]; size_t o = 0;
        for (size_t i = 0; i < pwlen; i++) one[o++] = pw[i];
        for (int i = 0; i < klen; i++) one[o++] = K[i];
        if (udata) for (int i = 0; i < 48; i++) one[o++] = udata[i];
        for (int r = 0; r < 64; r++) for (size_t i = 0; i < o; i++) K1[k1++] = one[i];
        pk_aes_t a; pk_aes_key(&a, K, 16);
        pk_aes_cbc_enc(&a, K + 16, K1, K1, k1);
        int mod = 0; for (int i = 0; i < 16; i++) mod += K1[i];
        mod %= 3;
        if (mod == 0) { pk_sha256_t s; pk_sha256_init(&s); pk_sha256_add(&s, K1, k1); pk_sha256_end(&s, K); klen = 32; }
        else if (mod == 1) { pk_sha512_t s; pk_sha512_init(&s, 1); pk_sha512_add(&s, K1, k1); pk_sha512_end(&s, K); klen = 48; }
        else { pk_sha512_t s; pk_sha512_init(&s, 0); pk_sha512_add(&s, K1, k1); pk_sha512_end(&s, K); klen = 64; }
        if (round >= 63 && K1[k1 - 1] <= round - 32) break;
    }
    for (int i = 0; i < 32; i++) out[i] = K[i];
}

/* Benutzerkennwort (vor pdf_oeffnen setzen; leer = leeres Kennwort) */
static const uint8_t* pdf_pw = 0; static size_t pdf_pwlen = 0;
static void pdf_krypto_einrichten(pdf_doc* D) {
    D->krypto = 0; D->krypto_ok = 0; D->enc_metadata = 1; D->enc_num = -1;
    pdf_o* er = pdf_dget_roh(D->trailer, "Encrypt");
    if (!er) return;
    if (er->t == PO_REF) D->enc_num = (int32_t)er->n;
    pdf_o* enc = pdf_get(D, er);
    if (enc->t != PO_DICT) return;
    if (!pdf_name_ist(pdf_dget(D, enc, "Filter"), "Standard")) { D->fehler = "Unbekanntes Sicherheitsverfahren"; D->krypto = -1; return; }
    int V = (int)pdf_int(pdf_dget(D, enc, "V"), 0), R = (int)pdf_int(pdf_dget(D, enc, "R"), 2);
    int bits = (int)pdf_int(pdf_dget(D, enc, "Length"), 40);
    pdf_o* em = pdf_dget(D, enc, "EncryptMetadata"); D->enc_metadata = !(em->t == PO_BOOL && em->u.i == 0);
    int mode = 1;   /* 1 RC4, 2 AESV2, 3 AESV3 */
    if (V >= 4) {
        pdf_o* cf = pdf_dget(D, enc, "CF");
        pdf_o* stmf = pdf_dget(D, enc, "StmF");
        const char* nm = pdf_name(stmf);
        pdf_o* f = pdf_dget(D, cf, nm);
        const char* cfm = pdf_name(pdf_dget(D, f, "CFM"));
        if (pdf_seq(cfm, "AESV2")) { mode = 2; bits = 128; }
        else if (pdf_seq(cfm, "AESV3")) { mode = 3; bits = 256; }
        else if (pdf_seq(cfm, "V2")) { mode = 1; int l = (int)pdf_int(pdf_dget(D, f, "Length"), 0); if (l) bits = l < 40 ? l * 8 : l; else bits = 128; }
        else if (pdf_seq(cfm, "None") || !*cfm) { D->krypto = 0; return; }
        if (V == 4 && mode == 1 && bits < 40) bits = 128;
    }
    if (V == 1) bits = 40;
    int kl = bits / 8; if (kl < 5) kl = 5; if (kl > 32) kl = 32;
    pdf_o* O = pdf_dget(D, enc, "O"); pdf_o* U = pdf_dget(D, enc, "U");
    int64_t P = pdf_int(pdf_dget(D, enc, "P"), 0);
    pdf_o* id = pdf_dget(D, D->trailer, "ID");
    pdf_o* id0 = pdf_aget(D, id, 0);
    if (O->t != PO_STR || U->t != PO_STR) { D->krypto = -1; return; }
    D->krypto = mode; D->kryptolen = kl;
    if (mode == 3 || R >= 5) {
        /* AES-256: Dateischluessel aus UE (leeres Kennwort) */
        pdf_o* UE = pdf_dget(D, enc, "UE");
        if (U->n < 48 || UE->t != PO_STR || UE->n < 32) { D->krypto = -1; return; }
        const uint8_t* u = U->u.s;
        uint8_t h[32], ik[32];
        size_t pl = pdf_pw ? (pdf_pwlen > 127 ? 127 : pdf_pwlen) : 0;
        if (R == 5) { pk_sha256_t s; pk_sha256_init(&s); if (pl) pk_sha256_add(&s, pdf_pw, pl); pk_sha256_add(&s, u + 40, 8); pk_sha256_end(&s, ik); }
        else pdf_hash_r6(pdf_pw, pl, u + 40, 0, ik);
        pk_aes_t a; pk_aes_key(&a, ik, 32);
        uint8_t iv[16]; for (int i = 0; i < 16; i++) iv[i] = 0;
        pk_aes_cbc_dec(&a, iv, UE->u.s, D->key, 32);
        /* Pruefen: Hash des Validierungs-Salts */
        if (R == 5) { pk_sha256_t s; pk_sha256_init(&s); if (pl) pk_sha256_add(&s, pdf_pw, pl); pk_sha256_add(&s, u + 32, 8); pk_sha256_end(&s, h); }
        else pdf_hash_r6(pdf_pw, pl, u + 32, 0, h);
        D->krypto_ok = 1;
        for (int i = 0; i < 32; i++) if (h[i] != u[i]) { D->krypto_ok = 0; break; }
        D->kryptolen = 32; D->krypto = 3;
        if (!D->krypto_ok) { D->fehler = "Das Dokument verlangt ein Kennwort"; }
        return;
    }
    /* Revision 2-4: Algorithmus 2 */
    uint8_t buf[32 + 32 + 4 + 256 + 4];
    size_t k = 0;
    { size_t pl = pdf_pw ? (pdf_pwlen > 32 ? 32 : pdf_pwlen) : 0; for (size_t i = 0; i < pl; i++) buf[k++] = pdf_pw[i]; for (size_t i = pl; i < 32; i++) buf[k++] = pdf_pad32[i - pl]; }
    for (uint32_t i = 0; i < O->n && i < 32; i++) buf[k++] = O->u.s[i];
    uint32_t p32 = (uint32_t)P;
    buf[k++] = (uint8_t)p32; buf[k++] = (uint8_t)(p32 >> 8); buf[k++] = (uint8_t)(p32 >> 16); buf[k++] = (uint8_t)(p32 >> 24);
    pk_md5_t m; pk_md5_init(&m);
    pk_md5_add(&m, buf, k);
    if (id0->t == PO_STR) pk_md5_add(&m, id0->u.s, id0->n);
    if (R >= 4 && !D->enc_metadata) { uint8_t ff[4] = {255,255,255,255}; pk_md5_add(&m, ff, 4); }
    uint8_t h[16]; pk_md5_end(&m, h);
    if (R >= 3) for (int i = 0; i < 50; i++) { uint8_t t[16]; pk_md5(h, (size_t)kl, t); for (int j = 0; j < 16; j++) h[j] = t[j]; }
    for (int i = 0; i < kl; i++) D->key[i] = h[i];
    /* Kennwort pruefen (Algorithmus 6) */
    uint8_t chk[32];
    if (R == 2) {
        pk_rc4(D->key, kl, pdf_pad32, chk, 32);
        D->krypto_ok = 1; for (int i = 0; i < 32; i++) if (U->n < 32 || chk[i] != U->u.s[i]) { D->krypto_ok = 0; break; }
    } else {
        pk_md5_t m2; pk_md5_init(&m2); pk_md5_add(&m2, pdf_pad32, 32);
        if (id0->t == PO_STR) pk_md5_add(&m2, id0->u.s, id0->n);
        uint8_t h2[16]; pk_md5_end(&m2, h2);
        uint8_t x[16];
        pk_rc4(D->key, kl, h2, x, 16);
        for (int i = 1; i <= 19; i++) {
            uint8_t kk[32]; for (int j = 0; j < kl; j++) kk[j] = (uint8_t)(D->key[j] ^ i);
            uint8_t y[16]; pk_rc4(kk, kl, x, y, 16); for (int j = 0; j < 16; j++) x[j] = y[j];
        }
        D->krypto_ok = 1; for (int i = 0; i < 16; i++) if (U->n < 16 || x[i] != U->u.s[i]) { D->krypto_ok = 0; break; }
    }
    if (!D->krypto_ok) D->fehler = "Das Dokument verlangt ein Kennwort";
}

/* ═══════════════════════════════════════════
 * Dokument oeffnen
 * ═══════════════════════════════════════════ */
static int pdf_oeffnen(pdf_doc* D, const uint8_t* data, size_t n, void* mem, size_t memn) {
    pdf_zero(D, sizeof(*D));
    pdf_mem_init(&D->mem, mem, memn);
    D->d = data; D->n = n;
    if (n < 16) { D->fehler = "Datei zu klein fuer ein PDF"; return 0; }
    /* Kopf irgendwo in den ersten 1024 Bytes? Vorspann abschneiden */
    size_t kopf = 0; int gefunden = 0;
    for (size_t i = 0; i + 5 < n && i < 1024; i++) if (data[i] == '%' && data[i+1] == 'P' && data[i+2] == 'D' && data[i+3] == 'F' && data[i+4] == '-') { kopf = i; gefunden = 1; break; }
    if (!gefunden) { D->fehler = "Keine PDF-Datei (Kennung %PDF- fehlt)"; return 0; }
    if (kopf) { D->d = data + kopf; D->n = n - kopf; }
    if (!pdf_xr_init_neu(D)) { D->fehler = "Zu wenig Speicher"; return 0; }
    int ok = 0;
    uint64_t sx = pdf_suche_rueck(D->d, D->n, "startxref", D->n > 2048 ? D->n - 9 : D->n);
    if (sx != (uint64_t)-1) {
        pdf_lex L; L.b = D->d; L.n = D->n; L.p = (size_t)sx + 9;
        pdf_skip_ws(&L);
        pdf_o a; pdf_zero(&a, sizeof a);
        if (pdf_parse_zahl_lex(&L, &a) && a.t == PO_INT) {
            pdf_o* tr = 0;
            if (pdf_lies_xref_abschnitt(D, (uint64_t)a.u.i, &tr, 0)) { D->trailer = tr; ok = 1; }
        }
    }
    if (ok) {
        D->root = pdf_dget(D, D->trailer, "Root");
        if (D->root->t != PO_DICT) ok = 0;
    }
    if (ok) {
        /* Verschluesselung (vor dem Lesen weiterer Objekte; bereits gelesene Strings waeren verschluesselt) */
        for (uint32_t i = 0; i < D->xr_n; i++) D->cache[i] = 0;
        pdf_o* er = pdf_dget_roh(D->trailer, "Encrypt");
        if (er) { D->krypto = 0; pdf_krypto_einrichten(D); for (uint32_t i = 0; i < D->xr_n; i++) D->cache[i] = 0; }
        D->root = pdf_dget(D, D->trailer, "Root");
        if (D->root->t != PO_DICT) ok = 0;
    }
    if (!ok) {
        D->reparatur_versucht = 1;
        if (!pdf_baue_xref_neu(D)) { D->fehler = "Das PDF ist beschaedigt (kein Dokumentkatalog gefunden)"; return 0; }
        for (uint32_t i = 0; i < D->xr_n; i++) D->cache[i] = D->cache[i];   /* ObjStm-Eintraege bleiben */
        pdf_o* er = pdf_dget_roh(D->trailer, "Encrypt");
        if (er) { pdf_krypto_einrichten(D); }
        D->root = pdf_dget(D, D->trailer, "Root");
        if (D->root->t != PO_DICT) { D->fehler = "Das PDF ist beschaedigt (kein Dokumentkatalog)"; return 0; }
    }
    if (D->krypto < 0) { D->fehler = D->fehler ? D->fehler : "Nicht unterstuetzte Verschluesselung"; return 0; }
    if (D->krypto && !D->krypto_ok) return 0;
    D->pages_root = pdf_dget(D, D->root, "Pages");
    if (D->pages_root->t != PO_DICT) { D->fehler = "Das PDF enthaelt keinen Seitenbaum"; return 0; }
    D->seitenzahl = (int)pdf_int(pdf_dget(D, D->pages_root, "Count"), 0);
    return 1;
}

/* ═══════════════════════════════════════════
 * Seitenbaum
 * ═══════════════════════════════════════════ */
typedef struct { pdf_o* page; pdf_o* resources; double box[4]; double rot; } pdf_seite;

static int pdf_box_lesen(pdf_doc* D, pdf_o* b, double out[4]) {
    if (b->t != PO_ARR || b->n < 4) return 0;
    for (int i = 0; i < 4; i++) out[i] = pdf_zahl(pdf_aget(D, b, (uint32_t)i), 0);
    if (out[0] > out[2]) { double t = out[0]; out[0] = out[2]; out[2] = t; }
    if (out[1] > out[3]) { double t = out[1]; out[1] = out[3]; out[3] = t; }
    return 1;
}

static int pdf_seite_rek(pdf_doc* D, pdf_o* node, int* idx, int ziel, pdf_seite* out, int tiefe,
                         pdf_o* inh_res, pdf_o* inh_mb, pdf_o* inh_cb, pdf_o* inh_rot) {
    if (tiefe > 40 || node->t != PO_DICT) return 0;
    pdf_o* r = pdf_dget_roh(node, "Resources"); if (r) inh_res = r;
    pdf_o* m = pdf_dget_roh(node, "MediaBox"); if (m) inh_mb = m;
    pdf_o* c = pdf_dget_roh(node, "CropBox"); if (c) inh_cb = c;
    pdf_o* ro = pdf_dget_roh(node, "Rotate"); if (ro) inh_rot = ro;
    pdf_o* kids = pdf_dget(D, node, "Kids");
    int ist_baum = kids->t == PO_ARR && !pdf_name_ist(pdf_dget(D, node, "Type"), "Page");
    if (!ist_baum) {
        if (*idx == ziel) {
            out->page = node;
            out->resources = inh_res ? pdf_get(D, inh_res) : &pdf_null_obj;
            double mb[4] = {0, 0, 612, 792}, cb[4];
            if (inh_mb) pdf_box_lesen(D, pdf_get(D, inh_mb), mb);
            for (int i = 0; i < 4; i++) cb[i] = mb[i];
            if (inh_cb && pdf_box_lesen(D, pdf_get(D, inh_cb), cb)) {
                /* auf MediaBox begrenzen */
                if (cb[0] < mb[0]) cb[0] = mb[0]; if (cb[1] < mb[1]) cb[1] = mb[1];
                if (cb[2] > mb[2]) cb[2] = mb[2]; if (cb[3] > mb[3]) cb[3] = mb[3];
                if (cb[2] <= cb[0] || cb[3] <= cb[1]) for (int i = 0; i < 4; i++) cb[i] = mb[i];
            }
            for (int i = 0; i < 4; i++) out->box[i] = cb[i];
            if (out->box[2] - out->box[0] < 1 || out->box[3] - out->box[1] < 1) { out->box[0] = 0; out->box[1] = 0; out->box[2] = 612; out->box[3] = 792; }
            double rot = inh_rot ? pdf_zahl(pdf_get(D, inh_rot), 0) : 0;
            int ri = ((int)rot % 360 + 360) % 360; out->rot = (double)((ri / 90) * 90);
            return 1;
        }
        (*idx)++;
        return 0;
    }
    for (uint32_t i = 0; i < kids->n; i++) {
        pdf_o* k = pdf_aget(D, kids, i);
        /* Teilbaeume ueberspringen, wenn Count sie komplett vor dem Ziel einordnet */
        pdf_o* cnt = pdf_dget_roh(k, "Count");
        pdf_o* kk = pdf_dget_roh(k, "Kids");
        if (kk && cnt) {
            int cn = (int)pdf_int(pdf_get(D, cnt), 0);
            if (cn >= 0 && *idx + cn <= ziel) { *idx += cn; continue; }
        }
        if (pdf_seite_rek(D, k, idx, ziel, out, tiefe + 1, inh_res, inh_mb, inh_cb, inh_rot)) return 1;
    }
    return 0;
}

static int pdf_seite_holen(pdf_doc* D, int nr, pdf_seite* out) {
    int idx = 0;
    pdf_zero(out, sizeof *out);
    return pdf_seite_rek(D, D->pages_root, &idx, nr, out, 0, 0, 0, 0, 0);
}

/* Anzahl exakt zaehlen, wenn /Count fehlt oder offensichtlich falsch ist */
static int pdf_seiten_zaehlen(pdf_doc* D, pdf_o* node, int tiefe) {
    if (tiefe > 40 || node->t != PO_DICT) return 0;
    pdf_o* kids = pdf_dget(D, node, "Kids");
    if (!(kids->t == PO_ARR && !pdf_name_ist(pdf_dget(D, node, "Type"), "Page"))) return 1;
    int n = 0;
    for (uint32_t i = 0; i < kids->n; i++) n += pdf_seiten_zaehlen(D, pdf_aget(D, kids, i), tiefe + 1);
    return n;
}

#endif /* PDF_OBJ_H */
