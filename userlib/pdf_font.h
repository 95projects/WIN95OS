/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
#ifndef PDF_FONT_H
#define PDF_FONT_H
/*
 * pdf_font.h — PDF-Schriftobjekte: Kodierungen, Breiten, CMaps, eingebettete und Ersatzschriften.
 *   Simple Schriften (Type1/MMType1/TrueType), Type 3, zusammengesetzte Schriften (Type 0 / CID)
 *   Schriftprogramme: TrueType, OpenType/CFF, CFF, Type 1; nicht eingebettete Schriften werden durch
 *   eingebaute Ersatzschriften (Liberation Sans/Serif/Mono, DejaVu fuer Symbol/Dingbats) dargestellt.
 */
#include "pdf_obj.h"
#include "pdf_glyph.h"
#include "pdf_fontdata.h"

/* ───────── CMap ───────── */
typedef struct { uint32_t lo, hi, val; uint8_t nb, multi; } pcm_r;
typedef struct pdf_cmap {
    pcm_r* r; int n;                 /* sortiert nach (nb, lo) */
    pcm_r* cs; int ncs;              /* Codebereiche (lo/hi byteweise zu pruefen) */
    uint16_t* pool; int npool;       /* bf: Zielzeichenketten (Laenge, Zeichen...) */
    uint8_t wmode; uint8_t identity; /* identity: 2-Byte-Codes, cid = code */
    struct pdf_cmap* parent;
} pdf_cmap;

typedef struct { const uint8_t* p; size_t n, i; } pcm_lex;
enum { PCT_END = 0, PCT_HEX, PCT_NAME, PCT_NUM, PCT_KEY, PCT_ARR_ON, PCT_ARR_OFF };
typedef struct { int t; uint32_t v; uint8_t hex[64]; int hl; char s[40]; } pcm_tok;
static int pcm_next(pcm_lex* L, pcm_tok* k) {
    for (;;) {
        while (L->i < L->n && pdf_ws(L->p[L->i])) L->i++;
        if (L->i >= L->n) { k->t = PCT_END; return 0; }
        if (L->p[L->i] == '%') { while (L->i < L->n && L->p[L->i] != '\n' && L->p[L->i] != '\r') L->i++; continue; }
        break;
    }
    int c = L->p[L->i];
    if (c == '<' && L->i + 1 < L->n && L->p[L->i + 1] == '<') { L->i += 2; k->t = PCT_KEY; k->s[0] = '<'; k->s[1] = '<'; k->s[2] = 0; return 1; }
    if (c == '>' && L->i + 1 < L->n && L->p[L->i + 1] == '>') { L->i += 2; k->t = PCT_KEY; k->s[0] = '>'; k->s[1] = '>'; k->s[2] = 0; return 1; }
    if (c == '<') {
        L->i++; k->hl = 0; int hi = -1;
        while (L->i < L->n && L->p[L->i] != '>') {
            int h = pdf_hexval(L->p[L->i++]); if (h < 0) continue;
            if (hi < 0) hi = h; else { if (k->hl < 64) k->hex[k->hl++] = (uint8_t)(hi * 16 + h); hi = -1; }
        }
        if (hi >= 0 && k->hl < 64) k->hex[k->hl++] = (uint8_t)(hi * 16);
        L->i++; k->t = PCT_HEX; return 1;
    }
    if (c == '[') { L->i++; k->t = PCT_ARR_ON; return 1; }
    if (c == ']') { L->i++; k->t = PCT_ARR_OFF; return 1; }
    if (c == '(') { int d = 1; L->i++; while (L->i < L->n && d > 0) { if (L->p[L->i] == '\\') L->i++; else if (L->p[L->i] == '(') d++; else if (L->p[L->i] == ')') d--; L->i++; } k->t = PCT_KEY; k->s[0] = '('; k->s[1] = 0; return 1; }
    if (c == '/') {
        L->i++; int l = 0;
        while (L->i < L->n && pdf_regular(L->p[L->i])) { if (l < 39) k->s[l++] = (char)L->p[L->i]; L->i++; }
        k->s[l] = 0; k->t = PCT_NAME; return 1;
    }
    if (c == '{' || c == '}' || c == ')' || c == '>') { L->i++; k->t = PCT_KEY; k->s[0] = (char)c; k->s[1] = 0; return 1; }
    int l = 0; uint32_t v = 0; int isnum = 1;
    while (L->i < L->n && pdf_regular(L->p[L->i])) {
        int ch = L->p[L->i++]; if (l < 39) k->s[l++] = (char)ch;
        if (ch >= '0' && ch <= '9') v = v * 10 + (uint32_t)(ch - '0'); else isnum = 0;
    }
    k->s[l] = 0;
    if (isnum && l > 0) { k->t = PCT_NUM; k->v = v; } else k->t = PCT_KEY;
    return 1;
}
static uint32_t pcm_hexwert(const pcm_tok* k) { uint32_t v = 0; for (int i = 0; i < k->hl; i++) v = (v << 8) | k->hex[i]; return v; }

static void pcm_add(pdf_cmap* m, int* cnt, uint32_t lo, uint32_t hi, uint32_t val, int nb, int multi) {
    if (m->r) { pcm_r* e = &m->r[*cnt]; e->lo = lo; e->hi = hi; e->val = val; e->nb = (uint8_t)nb; e->multi = (uint8_t)multi; }
    (*cnt)++;
}
/* bf-Ziel (Hex als UTF-16BE) in den Pool; Rueckgabe val + multi */
static void pcm_bfdst(pdf_cmap* m, int* np, const pcm_tok* k, uint32_t* val, int* multi) {
    int units = k->hl / 2;
    if (units <= 1) { *val = units == 1 ? (uint32_t)((k->hex[0] << 8) | k->hex[1]) : (k->hl == 1 ? k->hex[0] : 0); *multi = 0; return; }
    *multi = 1; *val = (uint32_t)*np;
    if (m->pool) { m->pool[*np] = (uint16_t)units; for (int i = 0; i < units; i++) m->pool[*np + 1 + i] = (uint16_t)((k->hex[2 * i] << 8) | k->hex[2 * i + 1]); }
    *np += 1 + units;
}
static int pcm_parse_pass(pdf_cmap* m, const uint8_t* data, size_t n, int* cnt, int* ncs, int* np, int bf) {
    pcm_lex L; L.p = data; L.n = n; L.i = 0;
    pcm_tok k, a, b, c;
    char last_name[40]; last_name[0] = 0;
    uint8_t wm = 0;
    while (pcm_next(&L, &k)) {
        if (k.t == PCT_NAME) { int i = 0; while (k.s[i] && i < 39) { last_name[i] = k.s[i]; i++; } last_name[i] = 0; continue; }
        if (k.t != PCT_KEY) { continue; }
        if (pdf_seq(k.s, "def") && pdf_seq(last_name, "WMode")) { }
        if (pdf_seq(k.s, "begincodespacerange")) {
            while (pcm_next(&L, &a) && a.t == PCT_HEX) {
                if (!pcm_next(&L, &b) || b.t != PCT_HEX) break;
                if (m->cs) { m->cs[*ncs].lo = pcm_hexwert(&a); m->cs[*ncs].hi = pcm_hexwert(&b); m->cs[*ncs].nb = (uint8_t)a.hl; m->cs[*ncs].val = 0; }
                (*ncs)++;
            }
        } else if (pdf_seq(k.s, "begincidrange") || pdf_seq(k.s, "beginnotdefrange")) {
            int notdef = k.s[5] == 'o';
            while (pcm_next(&L, &a) && a.t == PCT_HEX) {
                if (!pcm_next(&L, &b) || b.t != PCT_HEX) break;
                if (!pcm_next(&L, &c) || c.t != PCT_NUM) break;
                if (!notdef) pcm_add(m, cnt, pcm_hexwert(&a), pcm_hexwert(&b), c.v, a.hl, 0);
            }
        } else if (pdf_seq(k.s, "begincidchar") || pdf_seq(k.s, "beginnotdefchar")) {
            int notdef = k.s[5] == 'o';
            while (pcm_next(&L, &a) && a.t == PCT_HEX) {
                if (!pcm_next(&L, &c) || c.t != PCT_NUM) break;
                if (!notdef) pcm_add(m, cnt, pcm_hexwert(&a), pcm_hexwert(&a), c.v, a.hl, 0);
            }
        } else if (pdf_seq(k.s, "beginbfchar")) {
            while (pcm_next(&L, &a) && a.t == PCT_HEX) {
                if (!pcm_next(&L, &c)) break;
                if (c.t != PCT_HEX) continue;
                uint32_t val; int multi; pcm_bfdst(m, np, &c, &val, &multi);
                pcm_add(m, cnt, pcm_hexwert(&a), pcm_hexwert(&a), val, a.hl, multi);
            }
        } else if (pdf_seq(k.s, "beginbfrange")) {
            while (pcm_next(&L, &a) && a.t == PCT_HEX) {
                if (!pcm_next(&L, &b) || b.t != PCT_HEX) break;
                if (!pcm_next(&L, &c)) break;
                uint32_t lo = pcm_hexwert(&a), hi = pcm_hexwert(&b);
                if (c.t == PCT_HEX) {
                    uint32_t val; int multi; pcm_bfdst(m, np, &c, &val, &multi);
                    if (!multi) pcm_add(m, cnt, lo, hi, val, a.hl, 0);
                    else {   /* mehrere Zeichen: letzte Einheit zaehlt hoch -> einzeln ausschreiben (kurze Bereiche) */
                        for (uint32_t x = lo; x <= hi && x - lo < 256; x++) {
                            pcm_tok t2 = c; if (t2.hl >= 2) { uint32_t u = (uint32_t)((t2.hex[t2.hl - 2] << 8) | t2.hex[t2.hl - 1]) + (x - lo); t2.hex[t2.hl - 2] = (uint8_t)(u >> 8); t2.hex[t2.hl - 1] = (uint8_t)u; }
                            uint32_t v2; int m2; pcm_bfdst(m, np, &t2, &v2, &m2);
                            pcm_add(m, cnt, x, x, v2, a.hl, m2);
                        }
                    }
                } else if (c.t == PCT_ARR_ON) {
                    uint32_t x = lo;
                    while (pcm_next(&L, &c) && c.t == PCT_HEX) {
                        uint32_t val; int multi; pcm_bfdst(m, np, &c, &val, &multi);
                        if (x <= hi) pcm_add(m, cnt, x, x, val, a.hl, multi);
                        x++;
                    }
                }
            }
        } else if (pdf_seq(k.s, "usecmap")) {
            /* nur Identity wird verstanden */
        }
    }
    (void)wm; (void)bf;
    return 0;
}
static void pcm_sortiere(pcm_r* r, int n) {
    for (int gap = n / 2; gap > 0; gap /= 2)
        for (int i = gap; i < n; i++) {
            pcm_r t = r[i]; int j = i;
            while (j >= gap && (r[j - gap].nb > t.nb || (r[j - gap].nb == t.nb && r[j - gap].lo > t.lo))) { r[j] = r[j - gap]; j -= gap; }
            r[j] = t;
        }
}
static pdf_cmap* pcm_aus_daten(pdf_doc* D, const uint8_t* data, size_t n, int bf) {
    pdf_cmap* m = (pdf_cmap*)pdf_dauer_alloc(&D->mem, sizeof(pdf_cmap)); if (!m) return 0;
    pdf_zero(m, sizeof *m);
    int cnt = 0, ncs = 0, np = 0;
    pcm_parse_pass(m, data, n, &cnt, &ncs, &np, bf);
    m->n = cnt; m->ncs = ncs; m->npool = np;
    if (cnt) { m->r = (pcm_r*)pdf_dauer_alloc(&D->mem, sizeof(pcm_r) * (size_t)cnt); if (!m->r) return 0; }
    if (ncs) { m->cs = (pcm_r*)pdf_dauer_alloc(&D->mem, sizeof(pcm_r) * (size_t)ncs); if (!m->cs) return 0; }
    if (np) { m->pool = (uint16_t*)pdf_dauer_alloc(&D->mem, sizeof(uint16_t) * (size_t)np); if (!m->pool) return 0; }
    cnt = 0; ncs = 0; np = 0;
    pcm_parse_pass(m, data, n, &cnt, &ncs, &np, bf);
    pcm_sortiere(m->r, m->n);
    /* WMode */
    { const char* w = "/WMode"; size_t wl = 6;
      for (size_t i = 0; i + wl + 2 < n; i++) {
          size_t k = 0; while (k < wl && data[i + k] == (uint8_t)w[k]) k++;
          if (k == wl) { size_t j = i + wl; while (j < n && pdf_ws(data[j])) j++; if (j < n && data[j] == '1') m->wmode = 1; break; }
      } }
    return m;
}
static pdf_cmap pcm_identity_h = { 0, 0, 0, 0, 0, 0, 0, 1, 0 };
static pdf_cmap pcm_identity_v = { 0, 0, 0, 0, 0, 0, 1, 1, 0 };

/* Code-Bereich abtasten: liest ab s[*pos] einen Code; liefert Code und Byteanzahl */
static int pcm_lies_code(const pdf_cmap* m, const uint8_t* s, int n, int* pos, uint32_t* code, int* nbytes) {
    if (*pos >= n) return 0;
    if (!m || m->identity || m->ncs == 0) {
        if (m && m->identity) {
            if (*pos + 1 < n) { *code = ((uint32_t)s[*pos] << 8) | s[*pos + 1]; *pos += 2; *nbytes = 2; }
            else { *code = s[*pos]; *pos += 1; *nbytes = 1; }
        } else { *code = s[*pos]; *pos += 1; *nbytes = 1; }
        return 1;
    }
    for (int nb = 1; nb <= 4 && *pos + nb <= n; nb++) {
        uint32_t v = 0; for (int i = 0; i < nb; i++) v = (v << 8) | s[*pos + i];
        for (int k = 0; k < m->ncs; k++) {
            const pcm_r* c = &m->cs[k];
            if (c->nb != nb) continue;
            int ok = 1;
            for (int b = 0; b < nb; b++) {
                int sh = 8 * (nb - 1 - b);
                uint32_t lo = (c->lo >> sh) & 255, hi = (c->hi >> sh) & 255, x = (v >> sh) & 255;
                if (x < lo || x > hi) { ok = 0; break; }
            }
            if (ok) { *code = v; *pos += nb; *nbytes = nb; return 1; }
        }
    }
    /* kein Codebereich passt: kuerzeste Laenge verbrauchen */
    int nb = 1; if (m->ncs > 0) { nb = m->cs[0].nb; for (int k = 1; k < m->ncs; k++) if (m->cs[k].nb < nb) nb = m->cs[k].nb; }
    if (*pos + nb > n) nb = n - *pos;
    uint32_t v = 0; for (int i = 0; i < nb; i++) v = (v << 8) | s[*pos + i];
    *code = v; *pos += nb; *nbytes = nb; return 1;
}
/* Suche: liefert Eintrag oder 0 */
static const pcm_r* pcm_suche(const pdf_cmap* m, uint32_t code, int nb) {
    for (; m; m = m->parent) {
        int lo = 0, hi = m->n - 1, best = -1;
        while (lo <= hi) {
            int mid = (lo + hi) >> 1; const pcm_r* e = &m->r[mid];
            if (e->nb < nb || (e->nb == nb && e->lo <= code)) { if (e->nb == nb) best = mid; lo = mid + 1; } else hi = mid - 1;
        }
        /* mehrere ueberlappende Eintraege: rueckwaerts pruefen */
        for (int i = best; i >= 0 && i > best - 8; i--) { const pcm_r* e = &m->r[i]; if (e->nb != nb) break; if (code >= e->lo && code <= e->hi) return e; }
    }
    return 0;
}
static int pcm_cid(const pdf_cmap* m, uint32_t code, int nb) {
    if (!m || m->identity) return (int)code;
    const pcm_r* e = pcm_suche(m, code, nb);
    if (!e) return 0;
    return (int)(e->val + (code - e->lo));
}
/* ToUnicode: liefert Anzahl UTF-16-Einheiten (0 = keine Angabe) */
static int pcm_unicode(const pdf_cmap* m, uint32_t code, int nb, uint16_t* out, int max) {
    if (!m) return 0;
    const pcm_r* e = pcm_suche(m, code, nb);
    if (!e && nb == 1) { e = pcm_suche(m, code, 2); }
    if (!e && nb == 2) { e = pcm_suche(m, code, 1); }
    if (!e) return 0;
    if (e->multi) {
        int units = m->pool[e->val]; if (units > max) units = max;
        for (int i = 0; i < units; i++) out[i] = m->pool[e->val + 1 + i];
        if (code != e->lo && units > 0) out[units - 1] = (uint16_t)(out[units - 1] + (code - e->lo));
        return units;
    }
    out[0] = (uint16_t)(e->val + (code - e->lo)); return 1;
}

/* ───────── Schriftobjekt ───────── */
enum { PF_NONE = 0, PF_SIMPLE, PF_TYPE3, PF_CID };
enum { PP_NONE = 0, PP_TT, PP_CFF, PP_T1 };
typedef struct { uint32_t first, last; float w; } pdf_wrange;
typedef struct pdf_font {
    uint8_t typ, prog, subst, symbolic, wmode, ist_cffcid, hat_widths, cidtt;
    pg_tt* tt; pg_cff* cff; pg_t1* t1;
    pm_t fmat;                       /* Glyphraum -> Em (nicht fuer CFF-CID: dort pro Glyph) */
    uint16_t gid[256];
    float w[256];                    /* Breiten in 1/1000 Em (simple) */
    uint8_t hatw[256];
    const char* encname[256];        /* Glyphnamen je Code */
    float compress[256];             /* waagerechte Stauchung bei Ersatzschrift (1 = keine) */
    float defw;                      /* Standardbreite (CID: DW) */
    /* Type 3 */
    pdf_o* t3_proc[256]; pdf_o* t3_res; pm_t t3_mat; float t3_w[256];
    /* CID */
    pdf_cmap* cmap; uint16_t* cidgid; uint32_t ncidgid; pdf_wrange* wr; int nwr;
    float dw2_y, dw2_w; pdf_wrange* wr2; int nwr2; float* wr2_v;
    pdf_cmap* tounicode;
    pdf_o* dict;
    uint8_t scalex_ok;
    uint8_t sym_dv;                  /* Ersatzschrift ist DejaVu (Symbol/Dingbats) */
    const pg_tt* sub;                /* Ersatzschrift (TrueType) */
} pdf_font;

/* Ersatzschriften: parse einmal */
static pg_tt pdf_sub_tt[PDF_FD_N]; static int pdf_sub_ok[PDF_FD_N];
static const pg_tt* pdf_sub_hole(int idx) {
    if (idx < 0 || idx >= PDF_FD_N) return 0;
    if (!pdf_sub_ok[idx]) { if (!pg_tt_open(&pdf_sub_tt[idx], pdf_fd_liste[idx].d, pdf_fd_liste[idx].n)) return 0; pdf_sub_ok[idx] = 1; }
    return &pdf_sub_tt[idx];
}
static int pdf_sub_index(const char* name) { for (int i = 0; i < PDF_FD_N; i++) if (pdf_seq(pdf_fd_liste[i].name, name)) return i; return -1; }

static int pdf_lc(int c) { return (c >= 'A' && c <= 'Z') ? c + 32 : c; }
static int pdf_enthaelt(const char* s, const char* w) {
    int wl = (int)pdf_slen(w);
    for (int i = 0; s[i]; i++) { int k = 0; while (k < wl && s[i + k] && pdf_lc((unsigned char)s[i + k]) == w[k]) k++; if (k == wl) return 1; }
    return 0;
}
/* Ersatzschrift waehlen. flags = FontDescriptor/Flags (oder 0) */
static int pdf_sub_waehlen(const char* base, int flags, int has_flags, double italic_angle, int weight, int* symbolfont) {
    *symbolfont = 0;
    const char* nm = base; const char* plus = nm;
    for (int i = 0; i < 7 && nm[i]; i++) {}
    if (nm[0] && nm[1] && nm[2] && nm[3] && nm[4] && nm[5] && nm[6] == '+') plus = nm + 7; else plus = nm;
    int mono = pdf_enthaelt(plus, "courier") || pdf_enthaelt(plus, "mono") || pdf_enthaelt(plus, "consolas") || pdf_enthaelt(plus, "typewriter") || pdf_enthaelt(plus, "lucidaconsole") || pdf_enthaelt(plus, "fixed");
    int serif = pdf_enthaelt(plus, "times") || pdf_enthaelt(plus, "serif") || pdf_enthaelt(plus, "georgia") || pdf_enthaelt(plus, "palatino") || pdf_enthaelt(plus, "garamond") || pdf_enthaelt(plus, "minion") || pdf_enthaelt(plus, "cambria") || pdf_enthaelt(plus, "bookman") || pdf_enthaelt(plus, "century") || pdf_enthaelt(plus, "roman") || pdf_enthaelt(plus, "didot") || pdf_enthaelt(plus, "bodoni") || pdf_enthaelt(plus, "baskerville") || pdf_enthaelt(plus, "caslon") || pdf_enthaelt(plus, "mincho") || pdf_enthaelt(plus, "song");
    if (pdf_enthaelt(plus, "sans") || pdf_enthaelt(plus, "arial") || pdf_enthaelt(plus, "helvetica") || pdf_enthaelt(plus, "verdana") || pdf_enthaelt(plus, "tahoma") || pdf_enthaelt(plus, "calibri") || pdf_enthaelt(plus, "gothic")) { if (!pdf_enthaelt(plus, "serif") || pdf_enthaelt(plus, "sans")) serif = 0; }
    if (has_flags && !mono && !serif && !pdf_enthaelt(plus, "arial") && !pdf_enthaelt(plus, "helvetica")) { if (flags & 1) mono = 1; else if (flags & 2) serif = 1; }
    int bold = pdf_enthaelt(plus, "bold") || pdf_enthaelt(plus, "black") || pdf_enthaelt(plus, "heavy") || pdf_enthaelt(plus, "demi") || weight >= 600 || (has_flags && (flags & (1 << 18)));
    int ital = pdf_enthaelt(plus, "italic") || pdf_enthaelt(plus, "oblique") || (has_flags && (flags & 64)) || italic_angle != 0;
    if (pdf_enthaelt(plus, "symbol") && !pdf_enthaelt(plus, "symbolmt-")) { *symbolfont = 1; return pdf_sub_index("DVSans"); }
    if (pdf_enthaelt(plus, "zapf") || pdf_enthaelt(plus, "dingbat")) { *symbolfont = 2; return pdf_sub_index("DVSans"); }
    const char* fam = mono ? "LMono" : serif ? "LSerif" : "LSans";
    const char* sty = bold ? (ital ? "BoldItalic" : "Bold") : (ital ? "Italic" : "Regular");
    char nmb[32]; int l = 0; for (const char* p = fam; *p; p++) nmb[l++] = *p; for (const char* p = sty; *p; p++) nmb[l++] = *p; nmb[l] = 0;
    return pdf_sub_index(nmb);
}

/* ───────── Kodierungen ───────── */
static const char* const* pdf_basisenc(const char* n) {
    if (pdf_seq(n, "WinAnsiEncoding")) return pdf_enc_winansi;
    if (pdf_seq(n, "MacRomanEncoding")) return pdf_enc_macroman;
    if (pdf_seq(n, "StandardEncoding")) return pdf_enc_standard;
    if (pdf_seq(n, "MacExpertEncoding")) return pdf_enc_standard;
    return 0;
}
static int pdf_mac_code(const char* name) {
    for (int i = 0; i < 256; i++) if (pdf_enc_macroman[i][0] && pdf_seq(pdf_enc_macroman[i], name)) return i;
    return -1;
}

/* Stromdaten dauerhaft kopieren */
static const uint8_t* pdf_stream_dauer(pdf_doc* D, pdf_o* st, uint32_t* len) {
    uint8_t* mk = pdf_temp_marke(&D->mem);
    size_t l = 0;
    const uint8_t* d = pdf_stream_decode(D, st, &l, 0, 0);
    if (!d || l == 0) { pdf_temp_zurueck(&D->mem, mk); return 0; }
    uint8_t* c = (uint8_t*)pdf_dauer_alloc(&D->mem, l + 8);
    if (!c) { pdf_temp_zurueck(&D->mem, mk); return 0; }
    pdf_copy(c, d, l); pdf_zero(c + l, 8);
    pdf_temp_zurueck(&D->mem, mk);
    *len = (uint32_t)l; return c;
}
static void* pdf_font_alloc_cb(void* ctx, size_t n) { void* p = pdf_dauer_alloc((pdf_mem*)ctx, n); if (p) pdf_zero(p, n); return p; }

/* Schriftprogramm laden und oeffnen */
static int pdf_font_programm(pdf_doc* D, pdf_font* F, pdf_o* desc, int* fontfile_kind) {
    *fontfile_kind = 0;
    if (!desc || desc->t != PO_DICT) return 0;
    pdf_o* ff = pdf_get(D, pdf_dget(D, desc, "FontFile")), *ff2 = pdf_get(D, pdf_dget(D, desc, "FontFile2")), *ff3 = pdf_get(D, pdf_dget(D, desc, "FontFile3"));
    pdf_o* st = (ff && ff->t == PO_STREAM) ? ff : (ff2 && ff2->t == PO_STREAM) ? ff2 : (ff3 && ff3->t == PO_STREAM) ? ff3 : 0;
    if (!st) return 0;
    uint32_t len; const uint8_t* d = pdf_stream_dauer(D, st, &len);
    if (!d || len < 4) return 0;
    pdf_mem* mm = &D->mem;
    /* Magie */
    if ((d[0] == 0 && d[1] == 1 && d[2] == 0 && d[3] == 0) || (d[0] == 't' && d[1] == 'r' && d[2] == 'u' && d[3] == 'e') ||
        (d[0] == 'O' && d[1] == 'T' && d[2] == 'T' && d[3] == 'O') || (d[0] == 't' && d[1] == 't' && d[2] == 'c' && d[3] == 'f')) {
        pg_tt* t = (pg_tt*)pdf_dauer_alloc(mm, sizeof(pg_tt)); if (!t) return 0;
        if (!pg_tt_open(t, d, len)) return 0;
        if (t->cff && !t->glyf) {
            pg_cff* c = (pg_cff*)pdf_dauer_alloc(mm, sizeof(pg_cff)); if (!c) return 0;
            if (!pg_cff_open(c, d + t->cff, t->cff_len, pdf_font_alloc_cb, mm)) return 0;
            F->tt = t; F->cff = c; F->prog = PP_CFF; return 1;
        }
        F->tt = t; F->prog = PP_TT; F->fmat = pm_make(1.0 / t->upem, 0, 0, 1.0 / t->upem, 0, 0); return 1;
    }
    if (d[0] == 1 && d[1] == 0 && d[2] >= 4) {
        pg_cff* c = (pg_cff*)pdf_dauer_alloc(mm, sizeof(pg_cff)); if (!c) return 0;
        if (!pg_cff_open(c, d, len, pdf_font_alloc_cb, mm)) return 0;
        F->cff = c; F->prog = PP_CFF; return 1;
    }
    if ((d[0] == '%' && d[1] == '!') || d[0] == 0x80) {
        pg_t1* t = (pg_t1*)pdf_dauer_alloc(mm, sizeof(pg_t1)); if (!t) return 0;
        if (!pg_t1_open(t, d, len, 0, pdf_font_alloc_cb, mm)) return 0;
        F->t1 = t; F->prog = PP_T1; F->fmat = t->fm; return 1;
    }
    return 0;
}

/* gid fuer Namen im Programm */
static int pdf_gid_name(pdf_font* F, const char* nm) {
    if (!nm || !nm[0]) return -1;
    if (F->prog == PP_CFF) { int g = pg_cff_name_gid(F->cff, nm); return g; }
    if (F->prog == PP_T1) return pg_t1_name_gid(F->t1, nm);
    return -1;
}
static int pdf_tt_gid_fuer_name(pdf_font* F, const pg_tt* tt, const char* nm) {
    int u = pg_name_unicode(nm), g = 0;
    if (u >= 0) g = pg_tt_unicode_gid(tt, (uint32_t)u);
    if (!g && tt->cm_mac) { int mc = pdf_mac_code(nm); if (mc >= 0) g = pg_tt_cmap_suche(tt, tt->cm_mac, (uint32_t)mc); }
    if (!g && tt->post) g = pg_tt_name_gid(tt, nm);
    (void)F;
    return g;
}

static float pdf_num_f(pdf_doc* D, pdf_o* o, float def) { o = pdf_get(D, o); return o ? (float)pdf_zahl(o, def) : def; }

/* Breiten-Array /W (CID) */
static void pdf_lade_cidwidths(pdf_doc* D, pdf_font* F, pdf_o* w) {
    w = pdf_get(D, w);
    if (!w || w->t != PO_ARR) return;
    /* zaehlen */
    int cnt = 0;
    for (uint32_t i = 0; i < w->n;) {
        pdf_o* a = pdf_get(D, pdf_aget(D, w, i)); pdf_o* b = pdf_get(D, pdf_aget(D, w, i + 1));
        if (!a || !b) break;
        if (b->t == PO_ARR) { cnt += (int)b->n; i += 2; }
        else { cnt++; i += 3; }
    }
    if (cnt == 0) return;
    pdf_wrange* r = (pdf_wrange*)pdf_dauer_alloc(&D->mem, sizeof(pdf_wrange) * (size_t)cnt); if (!r) return;
    int k = 0;
    for (uint32_t i = 0; i < w->n && k < cnt;) {
        pdf_o* a = pdf_get(D, pdf_aget(D, w, i)); pdf_o* b = pdf_get(D, pdf_aget(D, w, i + 1));
        if (!a || !b) break;
        uint32_t c1 = (uint32_t)pdf_int(a, 0);
        if (b->t == PO_ARR) { for (uint32_t j = 0; j < b->n && k < cnt; j++) { r[k].first = r[k].last = c1 + j; r[k].w = (float)pdf_zahl(pdf_get(D, pdf_aget(D, b, j)), 0); k++; } i += 2; }
        else { pdf_o* c = pdf_get(D, pdf_aget(D, w, i + 2)); r[k].first = c1; r[k].last = (uint32_t)pdf_int(b, 0); r[k].w = (float)pdf_zahl(c, 0); k++; i += 3; }
    }
    /* sortieren nach first */
    for (int gap = k / 2; gap > 0; gap /= 2)
        for (int i = gap; i < k; i++) { pdf_wrange t = r[i]; int j = i; while (j >= gap && r[j - gap].first > t.first) { r[j] = r[j - gap]; j -= gap; } r[j] = t; }
    F->wr = r; F->nwr = k;
}
static float pdf_cid_width(const pdf_font* F, uint32_t cid) {
    int lo = 0, hi = F->nwr - 1, best = -1;
    while (lo <= hi) { int mid = (lo + hi) >> 1; if (F->wr[mid].first <= cid) { best = mid; lo = mid + 1; } else hi = mid - 1; }
    for (int i = best; i >= 0 && i > best - 16; i--) if (cid >= F->wr[i].first && cid <= F->wr[i].last) return F->wr[i].w;
    return F->defw;
}

static const char* pdf_dict_name(pdf_doc* D, pdf_o* d, const char* k) { pdf_o* o = pdf_get(D, pdf_dget(D, d, k)); return (o && o->t == PO_NAME) ? (const char*)o->u.s : ""; }

/* Hauptfunktion: Schrift aus dem Woerterbuch */
static pdf_font* pdf_font_laden(pdf_doc* D, pdf_o* fd) {
    if (!fd || fd->t != PO_DICT) return 0;
    pdf_font* F = (pdf_font*)pdf_dauer_alloc(&D->mem, sizeof(pdf_font)); if (!F) return 0;
    pdf_zero(F, sizeof *F);
    F->dict = fd;
    for (int i = 0; i < 256; i++) { F->gid[i] = 0xFFFF; F->compress[i] = 1.0f; }
    F->fmat = pm_make(0.001, 0, 0, 0.001, 0, 0);
    const char* sub = pdf_dict_name(D, fd, "Subtype");
    const char* base = pdf_dict_name(D, fd, "BaseFont");
    F->tounicode = 0;
    { pdf_o* tu = pdf_get(D, pdf_dget(D, fd, "ToUnicode")); if (tu && tu->t == PO_STREAM) { uint8_t* mk = pdf_temp_marke(&D->mem); size_t l; const uint8_t* dd = pdf_stream_decode(D, tu, &l, 0, 0); if (dd) { /* Daten bleiben bis zum Ende dieser Funktion im Temp */ F->tounicode = pcm_aus_daten(D, dd, l, 1); } pdf_temp_zurueck(&D->mem, mk); } }

    if (pdf_seq(sub, "Type3")) {
        F->typ = PF_TYPE3;
        pdf_o* fm = pdf_get(D, pdf_dget(D, fd, "FontMatrix"));
        F->t3_mat = pm_make(0.001, 0, 0, 0.001, 0, 0);
        if (fm && fm->t == PO_ARR && fm->n >= 6) { double v[6]; for (int i = 0; i < 6; i++) v[i] = pdf_zahl(pdf_get(D, pdf_aget(D, fm, (uint32_t)i)), 0); F->t3_mat = pm_make(v[0], v[1], v[2], v[3], v[4], v[5]); }
        F->t3_res = pdf_get(D, pdf_dget(D, fd, "Resources"));
        pdf_o* cp = pdf_get(D, pdf_dget(D, fd, "CharProcs"));
        pdf_o* enc = pdf_get(D, pdf_dget(D, fd, "Encoding"));
        pdf_o* df = enc && enc->t == PO_DICT ? pdf_get(D, pdf_dget(D, enc, "Differences")) : 0;
        if (df && df->t == PO_ARR && cp && cp->t == PO_DICT) {
            int code = 0;
            for (uint32_t i = 0; i < df->n; i++) {
                pdf_o* e = pdf_get(D, pdf_aget(D, df, i));
                if (!e) continue;
                if (e->t == PO_INT) code = (int)e->u.i;
                else if (e->t == PO_NAME) { if (code >= 0 && code < 256) { F->t3_proc[code] = pdf_get(D, pdf_dget(D, cp, (const char*)e->u.s)); F->encname[code] = (const char*)e->u.s; } code++; }
            }
        }
        int fc = (int)pdf_int(pdf_get(D, pdf_dget(D, fd, "FirstChar")), 0);
        pdf_o* ws = pdf_get(D, pdf_dget(D, fd, "Widths"));
        if (ws && ws->t == PO_ARR) for (uint32_t i = 0; i < ws->n; i++) { int c = fc + (int)i; if (c >= 0 && c < 256) { F->t3_w[c] = (float)pdf_zahl(pdf_get(D, pdf_aget(D, ws, i)), 0); F->w[c] = F->t3_w[c]; F->hatw[c] = 1; } }
        return F;
    }

    pdf_o* desc = 0; pdf_o* cidfont = 0;
    if (pdf_seq(sub, "Type0")) {
        F->typ = PF_CID;
        pdf_o* df = pdf_get(D, pdf_dget(D, fd, "DescendantFonts"));
        if (df && df->t == PO_ARR) cidfont = pdf_get(D, pdf_aget(D, df, 0));
        else if (df && df->t == PO_DICT) cidfont = df;
        if (!cidfont || cidfont->t != PO_DICT) return F;
        desc = pdf_get(D, pdf_dget(D, cidfont, "FontDescriptor"));
        const char* b2 = pdf_dict_name(D, cidfont, "BaseFont"); if (b2[0]) base = b2;
        F->defw = pdf_num_f(D, pdf_dget(D, cidfont, "DW"), 1000);
        pdf_lade_cidwidths(D, F, pdf_dget(D, cidfont, "W"));
        { pdf_o* d2 = pdf_get(D, pdf_dget(D, cidfont, "DW2")); F->dw2_y = 880; F->dw2_w = -1000; if (d2 && d2->t == PO_ARR && d2->n >= 2) { F->dw2_y = (float)pdf_zahl(pdf_get(D, pdf_aget(D, d2, 0)), 880); F->dw2_w = (float)pdf_zahl(pdf_get(D, pdf_aget(D, d2, 1)), -1000); } }
        /* Kodierung */
        pdf_o* en = pdf_get(D, pdf_dget(D, fd, "Encoding"));
        F->cmap = &pcm_identity_h;
        if (en && en->t == PO_NAME) {
            const char* n = (const char*)en->u.s;
            if (pdf_seq(n, "Identity-H")) F->cmap = &pcm_identity_h;
            else if (pdf_seq(n, "Identity-V")) F->cmap = &pcm_identity_v;
            else { F->cmap = 0; /* vordefinierte CJK-CMaps: siehe pdf_cmapdata.h (falls eingebunden) */
#ifdef PDF_HAT_VORDEFCMAP
                F->cmap = pdf_vordef_cmap(D, n);
#endif
                if (!F->cmap) F->cmap = (n[pdf_slen(n) - 1] == 'V') ? &pcm_identity_v : &pcm_identity_h;
            }
        } else if (en && en->t == PO_STREAM) {
            uint8_t* mk = pdf_temp_marke(&D->mem); size_t l; const uint8_t* dd = pdf_stream_decode(D, en, &l, 0, 0);
            pdf_cmap* cm = dd ? pcm_aus_daten(D, dd, l, 0) : 0;
            pdf_temp_zurueck(&D->mem, mk);
            F->cmap = cm;
            if (cm) {
                pdf_o* uc = pdf_get(D, pdf_dget(D, en, "UseCMap"));
                if (uc && uc->t == PO_NAME) { const char* n = (const char*)uc->u.s; if (pdf_seq(n, "Identity-H")) cm->parent = &pcm_identity_h; else if (pdf_seq(n, "Identity-V")) cm->parent = &pcm_identity_v; }
                pdf_o* wmo = pdf_get(D, pdf_dget(D, en, "WMode")); if (wmo) cm->wmode = (uint8_t)pdf_int(wmo, cm->wmode);
                if (cm->ncs == 0) cm->identity = 0;
            }
        }
        if (!F->cmap) F->cmap = &pcm_identity_h;
        F->wmode = F->cmap->wmode;
        /* CIDToGIDMap */
        pdf_o* c2g = pdf_get(D, pdf_dget(D, cidfont, "CIDToGIDMap"));
        if (c2g && c2g->t == PO_STREAM) {
            uint32_t l; const uint8_t* dd = pdf_stream_dauer(D, c2g, &l);
            if (dd) { F->cidgid = (uint16_t*)pdf_dauer_alloc(&D->mem, (size_t)(l / 2 + 1) * 2); if (F->cidgid) { F->ncidgid = l / 2; for (uint32_t i = 0; i < l / 2; i++) F->cidgid[i] = (uint16_t)((dd[2 * i] << 8) | dd[2 * i + 1]); } }
        }
        int kind;
        pdf_font_programm(D, F, desc, &kind);
        if (F->prog == PP_TT && !F->cff) F->cidtt = 1;
        if (F->prog == PP_CFF && F->cff->is_cid) F->ist_cffcid = 1;
        if (F->prog == PP_NONE) {
            /* nicht eingebettet: Ersatzschrift ueber Unicode */
            int fl = (int)pdf_int(pdf_get(D, pdf_dget(D, desc, "Flags")), 0), sf;
            double ia = pdf_zahl(pdf_get(D, pdf_dget(D, desc, "ItalicAngle")), 0); int wt = (int)pdf_int(pdf_get(D, pdf_dget(D, desc, "FontWeight")), 400);
            int idx = pdf_sub_waehlen(base, fl, desc != 0, ia, wt, &sf);
            F->sub = pdf_sub_hole(idx); F->subst = 1; if (F->sub) F->fmat = pm_make(1.0 / F->sub->upem, 0, 0, 1.0 / F->sub->upem, 0, 0);
        }
        return F;
    }

    /* einfache Schrift */
    F->typ = PF_SIMPLE;
    desc = pdf_get(D, pdf_dget(D, fd, "FontDescriptor"));
    int flags = desc ? (int)pdf_int(pdf_get(D, pdf_dget(D, desc, "Flags")), 0) : 0;
    int symbolic = desc ? ((flags & 4) != 0 && !(flags & 32)) : 0;
    F->symbolic = (uint8_t)symbolic;
    int kind; int embedded = pdf_font_programm(D, F, desc, &kind);
    int symfont = 0;
    pdf_o* enc = pdf_get(D, pdf_dget(D, fd, "Encoding"));
    const char* const* basenc = 0; int hat_basenc = 0;
    pdf_o* diffs = 0;
    if (enc && enc->t == PO_NAME) { basenc = pdf_basisenc((const char*)enc->u.s); hat_basenc = basenc != 0; }
    else if (enc && enc->t == PO_DICT) {
        const char* be = pdf_dict_name(D, enc, "BaseEncoding");
        if (be[0]) { basenc = pdf_basisenc(be); hat_basenc = basenc != 0; }
        diffs = pdf_get(D, pdf_dget(D, enc, "Differences"));
        if (diffs && diffs->t != PO_ARR) diffs = 0;
    }
    /* Ersatzschrift */
    if (!embedded) {
        int fl = flags, sf = 0;
        double ia = desc ? pdf_zahl(pdf_get(D, pdf_dget(D, desc, "ItalicAngle")), 0) : 0; int wt = desc ? (int)pdf_int(pdf_get(D, pdf_dget(D, desc, "FontWeight")), 400) : 400;
        int idx = pdf_sub_waehlen(base, fl, desc != 0, ia, wt, &sf);
        F->sub = pdf_sub_hole(idx); F->subst = 1; symfont = sf;
        if (F->sub) { F->fmat = pm_make(1.0 / F->sub->upem, 0, 0, 1.0 / F->sub->upem, 0, 0); F->prog = PP_TT; F->tt = (pg_tt*)F->sub; }
    }
    /* Namenstabelle */
    const char* const* grund = basenc;
    if (!grund) {
        if (symfont == 1) grund = pdf_enc_symbol; else if (symfont == 2) grund = pdf_enc_zapf;
        else if (!embedded) grund = pdf_enc_standard;
        else if (F->prog == PP_TT) grund = symbolic ? 0 : pdf_enc_standard;
        else grund = 0;   /* eingebaute Kodierung */
    }
    for (int c = 0; c < 256; c++) F->encname[c] = grund ? (grund[c][0] ? grund[c] : 0) : 0;
    if (diffs) {
        int code = 0;
        for (uint32_t i = 0; i < diffs->n; i++) {
            pdf_o* e = pdf_get(D, pdf_aget(D, diffs, i)); if (!e) continue;
            if (e->t == PO_INT) code = (int)e->u.i;
            else if (e->t == PO_NAME) { if (code >= 0 && code < 256) F->encname[code] = (const char*)e->u.s; code++; }
        }
    }
    int hat_namen = (grund != 0) || diffs != 0;
    /* Breiten */
    {
        int fc = (int)pdf_int(pdf_get(D, pdf_dget(D, fd, "FirstChar")), 0);
        pdf_o* ws = pdf_get(D, pdf_dget(D, fd, "Widths"));
        float mw = desc ? pdf_num_f(D, pdf_dget(D, desc, "MissingWidth"), 0) : 0;
        for (int c = 0; c < 256; c++) { F->w[c] = mw; F->hatw[c] = 0; }
        if (ws && ws->t == PO_ARR) for (uint32_t i = 0; i < ws->n; i++) { int c = fc + (int)i; if (c >= 0 && c < 256) { F->w[c] = (float)pdf_zahl(pdf_get(D, pdf_aget(D, ws, i)), 0); F->hatw[c] = 1; } }
        F->hat_widths = (ws && ws->t == PO_ARR);
    }
    /* Glyphen je Code */
    for (int c = 0; c < 256; c++) {
        int g = -1; const char* nm = F->encname[c];
        if (F->prog == PP_NONE) { F->gid[c] = 0xFFFF; continue; }
        if (F->subst) {
            const pg_tt* tt = F->sub; int u = -1;
            if (nm) u = pg_name_unicode(nm);
            if (u < 0 && !nm && c >= 32 && symfont == 0) u = c;
            if (u >= 0) { g = pg_tt_unicode_gid(tt, (uint32_t)u); if (!g) { if (u == 0xA0) g = pg_tt_unicode_gid(tt, 0x20); else if (u == 0xAD) g = pg_tt_unicode_gid(tt, 0x2D); } }
            if (g <= 0) g = -1;
        } else if (F->prog == PP_TT) {
            pg_tt* tt = F->tt;
            int g2 = 0;
            if (symbolic && tt->cm_win_sym) {
                g2 = pg_tt_cmap_suche(tt, tt->cm_win_sym, (uint32_t)c);
                if (!g2) g2 = pg_tt_cmap_suche(tt, tt->cm_win_sym, 0xF000u + (uint32_t)c);
                if (!g2) g2 = pg_tt_cmap_suche(tt, tt->cm_win_sym, 0xF100u + (uint32_t)c);
                if (!g2) g2 = pg_tt_cmap_suche(tt, tt->cm_win_sym, 0xF200u + (uint32_t)c);
            }
            if (!g2 && symbolic && tt->cm_mac && !hat_basenc && !diffs) g2 = pg_tt_cmap_suche(tt, tt->cm_mac, (uint32_t)c);
            if (!g2 && nm && hat_namen) g2 = pdf_tt_gid_fuer_name(F, tt, nm);
            if (!g2 && tt->cm_win_sym) {
                g2 = pg_tt_cmap_suche(tt, tt->cm_win_sym, (uint32_t)c);
                if (!g2) g2 = pg_tt_cmap_suche(tt, tt->cm_win_sym, 0xF000u + (uint32_t)c);
            }
            if (!g2 && tt->cm_mac) g2 = pg_tt_cmap_suche(tt, tt->cm_mac, (uint32_t)c);
            if (!g2 && tt->cm_win_uni) { g2 = pg_tt_cmap_suche(tt, tt->cm_win_uni, (uint32_t)c); }
            if (!g2 && tt->cm_uni) { g2 = pg_tt_cmap_suche(tt, tt->cm_uni, (uint32_t)c); }
            g = g2 ? g2 : -1;
        } else {
            /* Type 1 / CFF */
            if (nm) g = pdf_gid_name(F, nm);
            if (g < 0 && !nm) {   /* eingebaute Kodierung */
                if (F->prog == PP_CFF) {
                    g = pg_cff_enc_gid(F->cff, c);
                    if (g < 0 && F->cff->enc_off <= 1) g = pg_cff_std_gid(F->cff, c);
                } else if (F->prog == PP_T1) {
                    if (F->t1->enc_custom && F->t1->enc_names[c]) {
                        char tmp[64]; int l = F->t1->enc_len[c]; if (l > 63) l = 63; for (int i = 0; i < l; i++) tmp[i] = F->t1->enc_names[c][i]; tmp[l] = 0;
                        g = pg_t1_name_gid(F->t1, tmp);
                    } else if (pdf_enc_standard[c][0]) g = pg_t1_name_gid(F->t1, pdf_enc_standard[c]);
                }
            }
            if (g < 0 && nm) {   /* alternative Namen ueber Unicode */
                int u = pg_name_unicode(nm);
                if (u == 0xA0) g = pdf_gid_name(F, "space"); else if (u == 0xAD) g = pdf_gid_name(F, "hyphen");
            }
        }
        F->gid[c] = g >= 0 ? (uint16_t)g : 0xFFFF;
    }
    /* Breiten aus dem Programm, wenn /Widths fehlt */
    for (int c = 0; c < 256; c++) {
        if (F->hatw[c]) continue;
        if (F->gid[c] == 0xFFFF) continue;
        if (F->subst || F->prog == PP_TT) { F->w[c] = (float)pg_tt_adv(F->tt, F->gid[c]) * 1000.0f / (float)F->tt->upem; F->hatw[c] = 1; }
        else if (F->prog == PP_CFF) { static uint8_t ob[1]; (void)ob; }
    }
    /* Stauchung der Ersatzschrift auf die vorgegebene Breite */
    if (F->subst && F->hat_widths) {
        for (int c = 0; c < 256; c++) {
            if (F->gid[c] == 0xFFFF || !F->hatw[c] || F->w[c] <= 0) continue;
            float sw = (float)pg_tt_adv(F->sub, F->gid[c]) * 1000.0f / (float)F->sub->upem;
            if (sw > 0 && F->w[c] < sw * 0.98f) { float k = F->w[c] / sw; F->compress[c] = k < 0.55f ? 0.55f : k; }
        }
    }
    return F;
}

/* ───────── Zugriff fuer den Interpreter ───────── */
/* Naechstes Zeichen: code (fuer Type 3 / einfache Schrift), cid, Breite (1/1000), Anzahl Bytes */
typedef struct { uint32_t code; int nbytes; int cid; int gid; double w; int istspace; double vx, vy, w1; } pdf_gz;
static int pdf_font_naechstes(pdf_font* F, const uint8_t* s, int n, int* pos, pdf_gz* z) {
    z->istspace = 0; z->vx = z->vy = 0; z->w1 = 0;
    if (F->typ != PF_CID) {
        if (*pos >= n) return 0;
        int c = s[(*pos)++];
        z->code = (uint32_t)c; z->nbytes = 1; z->cid = c; z->gid = F->gid[c]; z->w = F->w[c]; z->istspace = (c == 32);
        return 1;
    }
    uint32_t code; int nb;
    if (!pcm_lies_code(F->cmap, s, n, pos, &code, &nb)) return 0;
    z->code = code; z->nbytes = nb;
    int cid = pcm_cid(F->cmap, code, nb);
    z->cid = cid; z->istspace = (nb == 1 && code == 32);
    z->w = pdf_cid_width(F, (uint32_t)cid);
    int gid = -1;
    if (F->prog == PP_TT && F->cidtt) { gid = F->cidgid ? ((uint32_t)cid < F->ncidgid ? F->cidgid[cid] : 0) : cid; }
    else if (F->prog == PP_CFF) {
        if (F->cff->is_cid) { gid = (F->cff->cid2gid && cid <= F->cff->cid_max) ? F->cff->cid2gid[cid] : 0; if (cid && gid == 0) gid = -1; }
        else gid = F->cidgid ? ((uint32_t)cid < F->ncidgid ? F->cidgid[cid] : 0) : cid;
    } else if (F->subst && F->sub) {
        uint16_t u[4]; int k = pcm_unicode(F->tounicode, code, nb, u, 4);
        if (k < 1 && !F->tounicode && F->cmap && F->cmap->identity == 0) k = 0;
        if (k >= 1) { int g = pg_tt_unicode_gid(F->sub, u[0]); gid = g ? g : -1; }
    }
    z->gid = gid;
    if (F->wmode) { z->vx = z->w / 2; z->vy = F->dw2_y; z->w1 = F->dw2_w; }
    return 1;
}
/* Umriss eines Glyphs in Schrifteinheiten; m = Matrix Glyphraum -> Em */
static int pdf_font_umriss(pdf_font* F, int gid, rpath* out, pm_t* m) {
    if (gid < 0) return 0;
    if (F->prog == PP_TT && F->tt && F->tt->glyf) {
        pm_t id = pm_ident(); *m = F->fmat;
        return pg_tt_glyph(F->tt, gid, &id, out, 0);
    }
    if (F->prog == PP_CFF && F->cff) {
        double w; *m = pg_cff_matrix(F->cff, gid);
        return pg_cff_glyph(F->cff, gid, out, &w);
    }
    if (F->prog == PP_T1 && F->t1) { double w; *m = F->fmat; return pg_t1_glyph(F->t1, gid, out, &w); }
    return 0;
}
/* Unicode eines Zeichens (Textauszug). Rueckgabe: Anzahl UTF-16-Einheiten */
static int pdf_font_unicode(pdf_font* F, uint32_t code, int nbytes, uint16_t* out, int max) {
    int k = pcm_unicode(F->tounicode, code, nbytes, out, max);
    if (k > 0) return k;
    if (F->typ == PF_CID) {
        if (F->cmap && F->cmap->identity == 0 && F->cmap->n == 0) return 0;
        return 0;
    }
    if (F->typ != PF_NONE && code < 256 && F->encname[code]) { int u = pg_name_unicode(F->encname[code]); if (u > 0 && u < 0x10000) { out[0] = (uint16_t)u; return 1; } }
    if (F->typ == PF_SIMPLE && code >= 32 && code < 127) { out[0] = (uint16_t)code; return 1; }
    return 0;
}

#endif
