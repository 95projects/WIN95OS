/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
/* Win95OS - SVG-Darstellung (siehe svg.h). Baut auf vg.c auf; liest den vom HTML-Parser erzeugten Baum (Fremdbereich svg). */
#include "svg.h"
#include "vg.h"
#include "html.h"
#include "heap.h"
#include "string.h"
#include "wfont.h"
#include "text.h"
#include "browserbild.h"
#include "svgfx.h"
#include "css.h"

#define SV_TIEFE   20
#define SV_KNOTEN  40000
#define SV_REGELN  256
#define SV_ANIM    96

typedef int64_t i64;

/* ───────── Hilfen ───────── */
static int ws(char c) { return c == ' ' || c == '\t' || c == '\n' || c == '\r' || c == '\f'; }
static char lc(char c) { return c >= 'A' && c <= 'Z' ? (char)(c + 32) : c; }
static int ceq(const char* a, const char* b) { while (*a && *b) { if (lc(*a) != lc(*b)) return 0; a++; b++; } return *a == *b; }
static int cneq(const char* a, const char* b, int n) { for (int i = 0; i < n; i++) { if (lc(a[i]) != lc(b[i])) return 0; if (!a[i]) return 1; } return 1; }
static int meq(const char* a, const char* b, int n) { for (int i = 0; i < n; i++) if (a[i] != b[i]) return 0; return 1; }
static const char* skipws(const char* p) { while (*p && ws(*p)) p++; return p; }
static const char* attr(struct dom_node* n, const char* name) { return dom_attribut_holen(n, name); }
static int ist_el(struct dom_node* n) { return n && n->typ == DOM_ELEMENT; }

/* Zahl lesen (16.16); Trennzeichen davor werden uebersprungen; 0 = keine Zahl */
static int zahl(const char** pp, vgf* out) {
    const char* p = *pp;
    while (*p && (ws(*p) || *p == ',')) p++;
    int neg = 0; if (*p == '-') { neg = 1; p++; } else if (*p == '+') p++;
    if (!((*p >= '0' && *p <= '9') || *p == '.')) return 0;
    i64 ip = 0, fr = 0, sc = 1; int any = 0;
    while (*p >= '0' && *p <= '9') { if (ip < 40000) ip = ip * 10 + (*p - '0'); p++; any = 1; }
    if (*p == '.') { p++; while (*p >= '0' && *p <= '9') { if (sc < 1000000) { fr = fr * 10 + (*p - '0'); sc *= 10; } p++; any = 1; } }
    if (!any) return 0;
    i64 v = (ip << 16) + ((fr << 16) / sc);
    if ((*p == 'e' || *p == 'E') && (p[1] == '-' || p[1] == '+' || (p[1] >= '0' && p[1] <= '9'))) {
        const char* q = p + 1; int en = 0; if (*q == '-') { en = 1; q++; } else if (*q == '+') q++;
        if (*q >= '0' && *q <= '9') {
            int e = 0; while (*q >= '0' && *q <= '9') { if (e < 20) e = e * 10 + (*q - '0'); q++; }
            while (e-- > 0) { if (en) v /= 10; else if (v < ((i64)1 << 46)) v *= 10; }
            p = q;
        }
    }
    if (v > 0x7FFFFFFF) v = 0x7FFFFFFF;
    *out = (vgf)(neg ? -v : v); *pp = p; return 1;
}
/* Laenge mit Einheit; ref = Bezug fuer Prozent, fs = Schriftgroesse; *prozent = 1 bei Prozentangabe */
static int laenge2(const char* s, vgf ref, vgf fs, vgf* out, int* prozent) {
    const char* p = skipws(s); vgf v;
    if (prozent) *prozent = 0;
    if (!zahl(&p, &v)) return 0;
    if (p[0] == '%') { if (prozent) *prozent = 1; v = (vgf)(((i64)v * ref) / (100 << 16)); }
    else if (cneq(p, "pt", 2)) v = (vgf)(((i64)v * 4) / 3);
    else if (cneq(p, "pc", 2)) v = v * 16;
    else if (cneq(p, "mm", 2)) v = (vgf)(((i64)v * 96 * 10) / 254);
    else if (cneq(p, "cm", 2)) v = (vgf)(((i64)v * 96 * 100) / 254);
    else if (cneq(p, "in", 2)) v = v * 96;
    else if (cneq(p, "em", 2)) v = (vgf)(((i64)v * fs) >> 16);
    else if (cneq(p, "ex", 2)) v = (vgf)(((i64)v * fs) >> 17);
    *out = v; return 1;
}
static int laenge(const char* s, vgf ref, vgf fs, vgf* out) { return laenge2(s, ref, fs, out, 0); }

/* ───────── Kontext ───────── */
struct sregel { struct css_sel* cs; const char* decl; int spec, ord; };
struct svk {
    struct vg_ctx* c; struct vg_flaeche* f; struct dom_node* wurzel;
    struct sregel* regeln; int nregeln; char* css[8]; int ncss;
    int budget; uint32_t cur; vgf vw, vh;
    int tiefe_fx;                  /* Verschachtelung von Muster/Markierung/Maske/Filter */
    uint32_t zeit; int zeit_an;    /* SMIL: Zeit in ms, Animation aktiv */
    struct { struct dom_node *a, *ziel; } anim[SV_ANIM]; int nanim;
    struct dom_node* pick; int innen;                  /* Treffertest: nur dieses Element (samt Nachfahren) zeichnen */
    struct dom_node* sm_a; int sm_k;                   /* Animation und Listeneintrag, die gerade ausgewertet werden (Ereignis-begin) */
};
struct svp {
    uint32_t fill, stroke, fillfb, strokefb; uint8_t fart, sart, fhatfb, shatfb;   /* 0 keine, 1 Farbe, 2 Verweis */
    struct dom_node *fref, *sref;
    vgf fo, so, sw, ml, doff, fs; vgf dash[16]; int ndash;
    int cap, join, frule, crule, anchor, sichtbar, fett; uint32_t color;
    struct dom_node *m_start, *m_mid, *m_ende;      /* marker-start/-mid/-end */
    char fam[64]; int kursiv;                       /* font-family, font-style */
};
static int g_ereignisse_da;
static struct { int px, fett, kursiv, mono; } g_html_schrift;   /* Schrift des HTML-Umfelds (Inline-<svg> erbt sie) */
static struct dom_node* g_pick;       /* Treffertest: nur dieses Element zeichnen (svg_ereignis) */
static int svg_zeichnen(struct dom_node* sv, struct vg_flaeche* f, uint32_t cur, int als_bild, vgf nat_w, vgf nat_h, uint32_t zeit);
static struct dom_node* svg_finden(struct dom_node* n);
static void eigengroesse(struct dom_node* sv, vgf* w, vgf* h);
static void viewport(struct svk* S, struct dom_node* sv, vgf x, vgf y, vgf w, vgf h, int standalone_scale, vgf nat_w, vgf nat_h);
static void kinder_zeichnen(struct svk* S, struct dom_node* n, const struct svp* sp, int tiefe);
static void svp_grund(struct svp* p, uint32_t color) {
    memset(p, 0, sizeof *p);
    p->fart = 1; p->fill = 0xFF000000u; p->fo = p->so = VG_EINS; p->sw = VG_EINS; p->ml = 4 * VG_EINS; p->fs = 16 * VG_EINS;
    p->sichtbar = 1; p->color = color;
}

/* ───────── CSS (nur <style> im SVG und style-Attribut) ───────── */
/* Letzte Deklaration "name" im Text (CSS: spaeter gewinnt). want: -1 egal, 1 nur "!important", 0 nur ohne */
static int decl_suche_w(const char* d, const char* name, char* out, int max, int want) {
    int nl = (int)strlen(name), gefunden = 0;
    while (*d) {
        d = skipws(d);
        const char* k = d; while (*d && *d != ':' && *d != ';') d++;
        const char* ke = d; while (ke > k && ws(ke[-1])) ke--;
        if (*d == ':') {
            d++; const char* v = skipws(d); const char* ve = v; int par = 0;
            while (*ve && (par > 0 || *ve != ';')) { if (*ve == '(') par++; else if (*ve == ')' && par > 0) par--; ve++; }
            d = ve; while (ve > v && ws(ve[-1])) ve--;
            if ((int)(ke - k) == nl && cneq(k, name, nl)) {
                int l = (int)(ve - v), imp = 0;
                if (l >= 10 && cneq(ve - 10, "!important", 10)) { l -= 10; imp = 1; while (l > 0 && ws(v[l - 1])) l--; }
                if (want < 0 || want == imp) {
                    if (l >= max) l = max - 1;
                    memcpy(out, v, (size_t)l); out[l] = 0; gefunden = 1;
                }
            }
        }
        if (*d == ';') d++;
    }
    return gefunden;
}
static int decl_suche(const char* d, const char* name, char* out, int max) { return decl_suche_w(d, name, out, max, -1); }
/* Spezifitaet eines einzelnen Selektors (ohne Komma): ids*10000 + klassen/attribute/pseudoklassen*100 + typen */
static int sel_spez(const char* s, int len) {
    int sp = 0, neu = 1;
    for (int i = 0; i < len; i++) {
        char c = s[i];
        if (c == '#') { sp += 10000; neu = 0; }
        else if (c == '.') { sp += 100; neu = 0; }
        else if (c == '[') { sp += 100; neu = 0; int d = 0; while (i < len) { if (s[i] == '[') d++; else if (s[i] == ']' && --d == 0) break; i++; } }
        else if (c == ':') {
            if (i + 1 < len && s[i + 1] == ':') { sp += 1; i++; neu = 0; continue; }
            int j = i + 1; while (j < len && (s[j] == '-' || (s[j] >= 'a' && s[j] <= 'z') || (s[j] >= 'A' && s[j] <= 'Z'))) j++;
            int whr = (j - i - 1 == 5 && cneq(s + i + 1, "where", 5));
            if (!whr) sp += 100;
            if (j < len && s[j] == '(') { int d = 0; while (j < len) { if (s[j] == '(') d++; else if (s[j] == ')' && --d == 0) break; j++; } }
            i = j; neu = 0;
        }
        else if (ws(c) || c == '>' || c == '+' || c == '~') neu = 1;
        else if (c == '*') neu = 0;
        else if (neu && ((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z'))) { sp += 1; neu = 0; }
    }
    return sp;
}
static void css_sammeln(struct svk* S, struct dom_node* n) {
    for (; n; n = n->naechstes_geschwister) {
        if (!ist_el(n)) continue;
        if (!strcmp(n->tag, "style")) {
            size_t tot = 0; for (struct dom_node* t = n->erstes_kind; t; t = t->naechstes_geschwister) if (t->text) tot += strlen(t->text) + 1;
            if (!tot || tot > 200000) continue;
            char* b = (char*)kmalloc(tot + 1); if (!b) continue;
            size_t o = 0; for (struct dom_node* t = n->erstes_kind; t; t = t->naechstes_geschwister) if (t->text) { size_t l = strlen(t->text); memcpy(b + o, t->text, l); o += l; b[o++] = '\n'; }
            b[o] = 0;
            /* Kommentare entfernen */
            for (size_t i = 0; b[i]; i++) if (b[i] == '/' && b[i + 1] == '*') { size_t j = i + 2; while (b[j] && !(b[j] == '*' && b[j + 1] == '/')) j++; size_t e = b[j] ? j + 2 : j; for (size_t k = i; k < e; k++) b[k] = ' '; i = e - 1; }
            if (S->ncss < 8) S->css[S->ncss++] = b; else { kfree(b); continue; }
            char* p = b;
            while (*p && S->nregeln < SV_REGELN) {
                p = (char*)skipws(p); if (!*p) break;
                if (*p == '@') { int d = 0; while (*p) { if (*p == '{') d++; else if (*p == '}') { d--; if (d <= 0) { p++; break; } } else if (*p == ';' && d == 0) { p++; break; } p++; } continue; }
                char* sel = p; while (*p && *p != '{') p++; if (!*p) break;
                char* se = p; *p++ = 0; char* decl = p; while (*p && *p != '}') p++; if (*p) *p++ = 0;
                (void)se;
                char* q = sel;
                while (*q && S->nregeln < SV_REGELN) {
                    char* e = q; int par = 0;
                    while (*e && (par > 0 || *e != ',')) { if (*e == '(' || *e == '[') par++; else if ((*e == ')' || *e == ']') && par > 0) par--; e++; }
                    char sv = *e; int sl = (int)(e - q); while (sl > 0 && ws(q[sl - 1])) sl--;
                    const char* s0 = skipws(q); sl -= (int)(s0 - q);
                    if (sl > 0) {
                        char* ende = (char*)s0 + sl; char kept = *ende; *ende = 0;
                        struct css_sel* cs = css_sel_parsen(s0);
                        if (cs) { struct sregel* r = &S->regeln[S->nregeln]; r->cs = cs; r->decl = decl; r->spec = sel_spez(s0, sl); r->ord = S->nregeln; S->nregeln++; }
                        *ende = kept;
                    }
                    if (!sv) break;
                    q = e + 1;
                }
            }
        }
        css_sammeln(S, n->erstes_kind);
    }
}
/* Wert einer Eigenschaft ohne var()-Aufloesung: wichtige Seitenregeln und style="" des Seitenstils > style-Attribut > <style>-Regeln im SVG > Seitenregeln > Praesentationsattribut. */
static int anim_suche(struct svk* S, struct dom_node* n, const char* name, char* out, int max);
static int roh_suche(struct svk* S, struct dom_node* n, const char* name, char* buf, int bsz) {
    if (S->zeit_an && anim_suche(S, n, name, buf, bsz)) return 1;
    if (n->svgcss && decl_suche_w(n->svgcss, name, buf, bsz, 1)) return 1;
    const char* st = attr(n, "style");
    if (st && decl_suche(st, name, buf, bsz)) return 1;
    int bs = -1, bo = -1; const struct sregel* br = 0;
    for (int i = 0; i < S->nregeln; i++) {
        const struct sregel* r = &S->regeln[i];
        char t[8];
        if (!decl_suche(r->decl, name, t, sizeof t) && !decl_suche(r->decl, name, buf, bsz)) continue;
        if (!css_sel_passt(r->cs, n)) continue;
        if (r->spec > bs || (r->spec == bs && r->ord > bo)) { bs = r->spec; bo = r->ord; br = r; }
    }
    if (br && decl_suche(br->decl, name, buf, bsz)) return 1;
    if (n->svgcss && decl_suche_w(n->svgcss, name, buf, bsz, 0)) return 1;
    const char* a = attr(n, name);
    if (a) { size_t l = strlen(a); if ((int)l >= bsz) l = (size_t)bsz - 1; memcpy(buf, a, l); buf[l] = 0; return 1; }
    return 0;
}
/* eigene Eigenschaft (--x) am Knoten oder einem Vorfahren */
static int var_suche(struct svk* S, struct dom_node* n, const char* name, char* buf, int bsz) {
    for (struct dom_node* a = n; a && ist_el(a); a = a->eltern) {
        const char* st = attr(a, "style");
        if (st && decl_suche(st, name, buf, bsz)) return 1;
        int bs = -1, bo = -1; const struct sregel* br = 0;
        for (int i = 0; i < S->nregeln; i++) {
            const struct sregel* r = &S->regeln[i]; char t[4];
            if (!decl_suche(r->decl, name, t, sizeof t) && !decl_suche(r->decl, name, buf, bsz)) continue;
            if (!css_sel_passt(r->cs, a)) continue;
            if (r->spec > bs || (r->spec == bs && r->ord > bo)) { bs = r->spec; bo = r->ord; br = r; }
        }
        if (br && decl_suche(br->decl, name, buf, bsz)) return 1;
    }
    return 0;
}
static const char* prop(struct svk* S, struct dom_node* n, const char* name) {
    static char buf[300];
    if (!roh_suche(S, n, name, buf, sizeof buf)) return 0;
    for (int runde = 0; runde < 3; runde++) {
        char* v = strstr(buf, "var(");
        if (!v) return buf;
        char tmp[300]; size_t l = strlen(buf); memcpy(tmp, buf, l + 1);
        int o = 0, i = 0;
        while (tmp[i] && o < (int)sizeof buf - 2) {
            if (cneq(tmp + i, "var(", 4)) {
                int j = i + 4; while (ws(tmp[j])) j++;
                int ns = j; while (tmp[j] && tmp[j] != ',' && tmp[j] != ')' && !ws(tmp[j])) j++;
                char vn[64]; int vl = j - ns; if (vl > 63) vl = 63; memcpy(vn, tmp + ns, (size_t)vl); vn[vl] = 0;
                while (ws(tmp[j])) j++;
                const char* fb = 0; int fl = 0;
                if (tmp[j] == ',') { j++; while (ws(tmp[j])) j++; fb = tmp + j; int par = 0; while (tmp[j] && (par > 0 || tmp[j] != ')')) { if (tmp[j] == '(') par++; else if (tmp[j] == ')') par--; j++; } fl = (int)(tmp + j - fb); while (fl > 0 && ws(fb[fl - 1])) fl--; }
                char cv[200]; int hat = var_suche(S, n, vn, cv, sizeof cv);
                const char* ins = hat ? cv : fb; int il = hat ? (int)strlen(cv) : fl;
                if (!ins) return 0;
                if (o + il >= (int)sizeof buf - 1) il = (int)sizeof buf - 2 - o;
                memcpy(buf + o, ins, (size_t)il); o += il;
                while (tmp[j] && tmp[j] != ')') j++;
                i = tmp[j] ? j + 1 : j;
            } else buf[o++] = tmp[i++];
        }
        buf[o] = 0;
    }
    return buf;
}

/* ───────── Farben, Verweise ───────── */
static struct dom_node* finde_id(struct dom_node* n, const char* id, int il) {
    for (; n; n = n->naechstes_geschwister) {
        if (!ist_el(n)) continue;
        const char* a = attr(n, "id");
        if (a && (int)strlen(a) == il && meq(a, id, il)) return n;
        struct dom_node* r = finde_id(n->erstes_kind, id, il);
        if (r) return r;
    }
    return 0;
}
static struct dom_node* verweis(struct svk* S, const char* v) {      /* "url(#id)" oder "#id" */
    v = skipws(v);
    if (cneq(v, "url(", 4)) { v += 4; v = skipws(v); if (*v == '\'' || *v == '"') v++; }
    if (*v != '#') return 0;
    v++; const char* e = v; while (*e && *e != ')' && *e != '\'' && *e != '"' && !ws(*e)) e++;
    if (e == v) return 0;
    struct dom_node* r = finde_id(S->wurzel, v, (int)(e - v));
    if (r) return r;
    /* Verweis in ein anderes <svg> derselben Seite (Symbolsammlungen, Verlaeufe/Filter in einer Hilfsgrafik) */
    struct dom_node* top = S->wurzel; while (top->eltern) top = top->eltern;
    return top != S->wurzel ? finde_id(ist_el(top) ? top : top->erstes_kind, v, (int)(e - v)) : 0;
}
static const char* verweis_ende(const char* v) { const char* p = strchr(v, ')'); return p ? p + 1 : v + strlen(v); }
/* Farbe; 1 = Farbe, 0 = ungueltig; "currentColor" -> cur */
static int farbe(struct svk* S, const char* v, uint32_t cur, uint32_t* out) {
    v = skipws(v);
    if (ceq(v, "currentcolor")) { *out = cur; return 1; }
    if (ceq(v, "transparent")) { *out = 0; return 1; }
    return vg_farbe_lesen(v, out);
}
static uint32_t mit_alpha(uint32_t c, vgf a) {
    if (a >= VG_EINS) return c;
    if (a < 0) a = 0;
    uint32_t al = (uint32_t)(((i64)(c >> 24) * a + 32768) >> 16);
    return (al << 24) | (c & 0xFFFFFF);
}

/* ───────── Eigenschaften erben/lesen ───────── */
static vgf zahl_prop(const char* v, vgf vorgabe) {
    vgf x; const char* p = skipws(v);
    if (!zahl(&p, &x)) return vorgabe;
    if (*p == '%') x /= 100;
    if (x < 0) x = 0; if (x > VG_EINS) x = VG_EINS;
    return x;
}
static void paint_lesen(struct svk* S, struct dom_node* n, const char* name, struct svp* p, int fill) {
    const char* v = prop(S, n, name); if (!v) return;
    v = skipws(v);
    uint8_t* art = fill ? &p->fart : &p->sart; uint32_t* col = fill ? &p->fill : &p->stroke;
    uint32_t* fb = fill ? &p->fillfb : &p->strokefb; uint8_t* hfb = fill ? &p->fhatfb : &p->shatfb;
    struct dom_node** ref = fill ? &p->fref : &p->sref;
    if (ceq(v, "none")) { *art = 0; return; }
    if (cneq(v, "url(", 4)) {
        struct dom_node* r = verweis(S, v);
        const char* rest = skipws(verweis_ende(v)); uint32_t c2;
        *hfb = 0;
        if (*rest && !ceq(rest, "none") && farbe(S, rest, p->color, &c2)) { *fb = c2; *hfb = 1; }
        if (r) { *art = 2; *ref = r; } else *art = *hfb ? 1 : 0, *col = *fb;
        return;
    }
    if (ceq(v, "inherit")) return;
    uint32_t c; if (farbe(S, v, p->color, &c)) { *art = 1; *col = c; *ref = 0; }
}
static void props_lesen(struct svk* S, struct dom_node* n, struct svp* p) {
    const char* v;
    if ((v = prop(S, n, "color"))) { uint32_t c; if (farbe(S, v, p->color, &c)) p->color = c; }
    if ((v = prop(S, n, "font-size"))) { vgf x; if (laenge(v, p->fs, p->fs, &x) && x > 0) p->fs = x; }
    if ((v = prop(S, n, "font-weight"))) { p->fett = ceq(v, "bold") || ceq(v, "bolder") || (v[0] >= '6' && v[0] <= '9' && v[1] == '0' && v[2] == '0'); }
    if ((v = prop(S, n, "font-family"))) { size_t l = strlen(v); if (l > 63) l = 63; memcpy(p->fam, v, l); p->fam[l] = 0; }
    if ((v = prop(S, n, "font-style"))) p->kursiv = ceq(v, "italic") || ceq(v, "oblique");
    if ((v = prop(S, n, "text-anchor"))) { p->anchor = ceq(v, "middle") ? 1 : ceq(v, "end") ? 2 : 0; }
    paint_lesen(S, n, "fill", p, 1);
    paint_lesen(S, n, "stroke", p, 0);
    if ((v = prop(S, n, "fill-opacity"))) p->fo = zahl_prop(v, p->fo);
    if ((v = prop(S, n, "stroke-opacity"))) p->so = zahl_prop(v, p->so);
    if ((v = prop(S, n, "stroke-width"))) { vgf x; if (laenge(v, (vgf)(((i64)S->vw + S->vh) / 2), p->fs, &x) && x >= 0) p->sw = x; }
    if ((v = prop(S, n, "stroke-linecap"))) p->cap = ceq(v, "round") ? VG_CAP_ROUND : ceq(v, "square") ? VG_CAP_SQUARE : VG_CAP_BUTT;
    if ((v = prop(S, n, "stroke-linejoin"))) p->join = ceq(v, "round") ? VG_JOIN_ROUND : ceq(v, "bevel") ? VG_JOIN_BEVEL : VG_JOIN_MITER;
    if ((v = prop(S, n, "stroke-miterlimit"))) { vgf x; const char* q = v; if (zahl(&q, &x) && x >= VG_EINS) p->ml = x; }
    if ((v = prop(S, n, "fill-rule"))) p->frule = ceq(v, "evenodd") ? VG_EVENODD : VG_NONZERO;
    if ((v = prop(S, n, "clip-rule"))) p->crule = ceq(v, "evenodd") ? VG_EVENODD : VG_NONZERO;
    if ((v = prop(S, n, "stroke-dashoffset"))) { vgf x; if (laenge(v, S->vw, p->fs, &x)) p->doff = x; }
    if ((v = prop(S, n, "stroke-dasharray"))) {
        if (ceq(skipws(v), "none")) p->ndash = 0;
        else {
            vgf d[16]; int k = 0; const char* q = v; vgf x; int bad = 0, sum = 0;
            while (k < 16) { q = skipws(q); if (*q == ',') q++; if (!*skipws(q)) break; if (!laenge(q, S->vw, p->fs, &x) || x < 0) { bad = 1; break; } d[k++] = x; sum += x > 0;
                while (*q && !ws(*q) && *q != ',') q++; }
            if (!bad && k > 0 && sum) { for (int i = 0; i < k; i++) p->dash[i] = d[i]; p->ndash = k; } else p->ndash = 0;
        }
    }
    if ((v = prop(S, n, "visibility"))) p->sichtbar = !(ceq(v, "hidden") || ceq(v, "collapse"));
    if ((v = prop(S, n, "marker"))) { struct dom_node* r = ceq(skipws(v), "none") ? 0 : verweis(S, v); p->m_start = p->m_mid = p->m_ende = r; }
    if ((v = prop(S, n, "marker-start"))) p->m_start = ceq(skipws(v), "none") ? 0 : verweis(S, v);
    if ((v = prop(S, n, "marker-mid"))) p->m_mid = ceq(skipws(v), "none") ? 0 : verweis(S, v);
    if ((v = prop(S, n, "marker-end"))) p->m_ende = ceq(skipws(v), "none") ? 0 : verweis(S, v);
}

/* ───────── Transformationen ───────── */
static void m_eins(struct vg_matrix* m) { vg_matrix_eins(m); }
static int transform_lesen(const char* s, struct vg_matrix* out) {
    struct vg_matrix m; m_eins(&m); const char* p = s;
    while (1) {
        p = skipws(p); if (*p == ',') p++; p = skipws(p);
        if (!*p) break;
        const char* nm = p; while (*p && *p != '(' && !ws(*p)) p++;
        int nl = (int)(p - nm); p = skipws(p); if (*p != '(') return 0; p++;
        vgf a[6]; int k = 0; vgf x;
        while (k < 6) { p = skipws(p); if (*p == ')') break; const char* q = p; if (!zahl(&q, &x)) return 0; a[k++] = x; p = q; p = skipws(p); if (*p == ',') p++; }
        p = skipws(p); if (*p != ')') return 0; p++;
        struct vg_matrix t; m_eins(&t);
        if (nl == 6 && cneq(nm, "matrix", 6) && k == 6) { t.a = a[0]; t.b = a[1]; t.c = a[2]; t.d = a[3]; t.e = a[4]; t.f = a[5]; }
        else if (nl == 9 && cneq(nm, "translate", 9) && k >= 1) { t.e = a[0]; t.f = k > 1 ? a[1] : 0; }
        else if (nl == 5 && cneq(nm, "scale", 5) && k >= 1) { t.a = a[0]; t.d = k > 1 ? a[1] : a[0]; }
        else if (nl == 6 && cneq(nm, "rotate", 6) && k >= 1) {
            vgf s_, c_; vg_sincos((vgf)(((i64)a[0] * 205887) / (180 << 16)), &s_, &c_);
            t.a = c_; t.b = s_; t.c = -s_; t.d = c_;
            if (k >= 3) { struct vg_matrix t1, t2, r; m_eins(&t1); t1.e = a[1]; t1.f = a[2]; m_eins(&t2); t2.e = -a[1]; t2.f = -a[2]; vg_matrix_mul(&r, &t1, &t); vg_matrix_mul(&t, &r, &t2); }
        }
        else if (nl == 5 && cneq(nm, "skewx", 5) && k >= 1) { vgf s_, c_; vg_sincos((vgf)(((i64)a[0] * 205887) / (180 << 16)), &s_, &c_); if (c_ == 0) return 0; t.c = vg_div(s_, c_); }
        else if (nl == 5 && cneq(nm, "skewy", 5) && k >= 1) { vgf s_, c_; vg_sincos((vgf)(((i64)a[0] * 205887) / (180 << 16)), &s_, &c_); if (c_ == 0) return 0; t.b = vg_div(s_, c_); }
        else return 0;
        vg_matrix_mul(&m, &m, &t);
    }
    *out = m; return 1;
}
static void transform_anwenden(struct svk* S, struct dom_node* n) {
    const char* v = prop(S, n, "transform"); struct vg_matrix m;
    if (v && transform_lesen(v, &m)) vg_ctx_transform(S->c, &m);
}

/* ───────── Verlaeufe ───────── */
static const char* href_von(struct dom_node* n) { const char* h = attr(n, "href"); if (!h) h = attr(n, "xlink:href"); return h; }
static const char* kette_attr(struct svk* S, struct dom_node* g, const char* name) {
    for (int i = 0; i < 8 && g; i++) {
        const char* v = attr(g, name); if (v) return v;
        const char* h = href_von(g); g = h ? verweis(S, h) : 0;
    }
    return 0;
}
static struct dom_node* kette_stops(struct svk* S, struct dom_node* g) {
    for (int i = 0; i < 8 && g; i++) {
        for (struct dom_node* k = g->erstes_kind; k; k = k->naechstes_geschwister) if (ist_el(k) && !strcmp(k->tag, "stop")) return g;
        const char* h = href_von(g); g = h ? verweis(S, h) : 0;
    }
    return 0;
}
/* Verlaufswert: Anteil (OBB) bzw. Laenge (Benutzerraum) */
static vgf vw_lesen(struct svk* S, struct dom_node* g, const char* name, const char* vorgabe, int obb, vgf ref) {
    const char* v = kette_attr(S, g, name); if (!v) v = vorgabe;
    vgf x = 0; const char* p = skipws(v);
    if (obb) { if (!zahl(&p, &x)) return 0; if (*p == '%') x /= 100; return x; }
    laenge(v, ref, 16 * VG_EINS, &x); return x;
}
static struct vg_quelle* verlauf_bauen(struct svk* S, struct dom_node* g, const struct svp* sp, vgf bx, vgf by, vgf bw, vgf bh) {
    int lin = !strcmp(g->tag, "lineargradient"), rad = !strcmp(g->tag, "radialgradient");
    if (!lin && !rad) return 0;
    const char* gu = kette_attr(S, g, "gradientUnits");
    int obb = !(gu && ceq(gu, "userSpaceOnUse"));
    if (obb && (bw <= 0 || bh <= 0)) return 0;
    struct vg_quelle* q;
    if (lin) {
        vgf x1 = vw_lesen(S, g, "x1", "0%", obb, S->vw), y1 = vw_lesen(S, g, "y1", "0%", obb, S->vh);
        vgf x2 = vw_lesen(S, g, "x2", "100%", obb, S->vw), y2 = vw_lesen(S, g, "y2", "0%", obb, S->vh);
        q = vg_verlauf_linear(x1, y1, x2, y2);
    } else {
        vgf ref = (vgf)(((i64)S->vw + S->vh) / 2);
        vgf cx = vw_lesen(S, g, "cx", "50%", obb, S->vw), cy = vw_lesen(S, g, "cy", "50%", obb, S->vh), r = vw_lesen(S, g, "r", "50%", obb, ref);
        const char* fxs = kette_attr(S, g, "fx"); const char* fys = kette_attr(S, g, "fy");
        vgf fx = fxs ? vw_lesen(S, g, "fx", "50%", obb, S->vw) : cx, fy = fys ? vw_lesen(S, g, "fy", "50%", obb, S->vh) : cy;
        if (r < 0) r = 0;
        q = vg_verlauf_radial(fx, fy, 0, cx, cy, r);
    }
    if (!q) return 0;
    struct dom_node* sg = kette_stops(S, g);
    vgf letzter = 0; int n = 0;
    if (sg) for (struct dom_node* k = sg->erstes_kind; k; k = k->naechstes_geschwister) {
        if (!ist_el(k) || strcmp(k->tag, "stop")) continue;
        vgf off = 0; const char* ov = prop(S, k, "offset");
        if (ov) { const char* p = skipws(ov); if (zahl(&p, &off)) { if (*p == '%') off /= 100; } }
        if (off < 0) off = 0; if (off > VG_EINS) off = VG_EINS; if (off < letzter) off = letzter; letzter = off;
        uint32_t col = 0xFF000000u; const char* cv = prop(S, k, "stop-color");
        if (cv) { uint32_t c; if (farbe(S, cv, sp->color, &c)) col = c; }
        const char* ao = prop(S, k, "stop-opacity"); if (ao) col = mit_alpha(col, zahl_prop(ao, VG_EINS));
        vg_verlauf_stopp(q, off, col); n++;
    }
    if (n == 0) { vg_quelle_frei(q); return 0; }
    const char* sm = kette_attr(S, g, "spreadMethod");
    if (sm) vg_quelle_spread(q, ceq(sm, "reflect") ? 1 : ceq(sm, "repeat") ? 2 : 0);
    struct vg_matrix m; m_eins(&m);
    if (obb) { m.a = bw; m.d = bh; m.e = bx; m.f = by; }
    const char* gt = kette_attr(S, g, "gradientTransform");
    if (gt) { struct vg_matrix t; if (transform_lesen(gt, &t)) vg_matrix_mul(&m, &m, &t); }
    vg_quelle_matrix(q, &m);
    return q;
}
static struct vg_quelle* muster_bauen(struct svk* S, struct dom_node* pt, const struct svp* sp, vgf bx, vgf by, vgf bw, vgf bh);
/* Farbquelle der Fuellung/des Strichs setzen; 0 = nichts zu malen */
static int paint_setzen(struct svk* S, const struct svp* p, int fill, int hat_bb, vgf bx, vgf by, vgf bw, vgf bh) {
    uint8_t art = fill ? p->fart : p->sart; uint32_t col = fill ? p->fill : p->stroke;
    uint32_t fb = fill ? p->fillfb : p->strokefb; int hfb = fill ? p->fhatfb : p->shatfb;
    struct dom_node* ref = fill ? p->fref : p->sref; vgf op = fill ? p->fo : p->so;
    if (art == 0) return 0;
    if (art == 2) {
        struct vg_quelle* q = !hat_bb ? 0 : !strcmp(ref->tag, "pattern") ? muster_bauen(S, ref, p, bx, by, bw, bh) : verlauf_bauen(S, ref, p, bx, by, bw, bh);
        if (q) { if (fill) vg_ctx_fill_quelle(S->c, q); else vg_ctx_stroke_quelle(S->c, q); vg_quelle_frei(q); vg_ctx_alpha(S->c, op); return 1; }
        if (!hfb) return 0;
        col = fb;
    }
    if (fill) vg_ctx_fill_farbe(S->c, mit_alpha(col, op)); else vg_ctx_stroke_farbe(S->c, mit_alpha(col, op));
    vg_ctx_alpha(S->c, VG_EINS);
    return 1;
}

/* ───────── Formen ───────── */
static void rechteck_pfad(struct svk* S, struct dom_node* n, struct svp* sp, struct vg_pfad* P) {
    vgf x = 0, y = 0, w = 0, h = 0, rx = -1, ry = -1; const char* v;
    if ((v = prop(S, n, "x"))) laenge(v, S->vw, sp->fs, &x);
    if ((v = prop(S, n, "y"))) laenge(v, S->vh, sp->fs, &y);
    if ((v = prop(S, n, "width"))) laenge(v, S->vw, sp->fs, &w);
    if ((v = prop(S, n, "height"))) laenge(v, S->vh, sp->fs, &h);
    if ((v = prop(S, n, "rx"))) { if (!laenge(v, S->vw, sp->fs, &rx)) rx = -1; }
    if ((v = prop(S, n, "ry"))) { if (!laenge(v, S->vh, sp->fs, &ry)) ry = -1; }
    if (w <= 0 || h <= 0) return;
    if (rx < 0 && ry >= 0) rx = ry; if (ry < 0 && rx >= 0) ry = rx;
    if (rx > 0 && ry > 0) {
        if (rx > w / 2) rx = w / 2; if (ry > h / 2) ry = h / 2;
        vgf r[8] = { rx, ry, rx, ry, rx, ry, rx, ry };
        vg_pfad_rrect(P, x, y, w, h, r, 0);
    } else vg_pfad_rect(P, x, y, w, h, 0);
}
static void punkte_pfad(struct dom_node* n, struct vg_pfad* P, int schliessen) {
    const char* v = attr(n, "points"); if (!v) return;
    vgf x, y; int k = 0;
    while (1) {
        if (!zahl(&v, &x) || !zahl(&v, &y)) break;
        if (k++ == 0) vg_pfad_move(P, x, y, 0); else vg_pfad_line(P, x, y, 0);
    }
    if (k > 1 && schliessen) vg_pfad_zu(P);
}
/* Geometrie des Elements im Benutzerraum; 0 = keine Form. *offen = 1 bei Linien (nur Strich) */
static struct vg_pfad* form_pfad(struct svk* S, struct dom_node* n, struct svp* sp, int* offen) {
    const char* t = n->tag; *offen = 0;
    struct vg_pfad* P = vg_pfad_neu(); if (!P) return 0;
    const char* v; vgf a, b, c, d;
    if (!strcmp(t, "rect")) rechteck_pfad(S, n, sp, P);
    else if (!strcmp(t, "circle")) {
        a = b = c = 0;
        if ((v = prop(S, n, "cx"))) laenge(v, S->vw, sp->fs, &a);
        if ((v = prop(S, n, "cy"))) laenge(v, S->vh, sp->fs, &b);
        if ((v = prop(S, n, "r"))) laenge(v, (vgf)(((i64)S->vw + S->vh) / 2), sp->fs, &c);
        if (c > 0) { vg_pfad_arc(P, a, b, c, 0, 411775, 0, 0); vg_pfad_zu(P); }
    } else if (!strcmp(t, "ellipse")) {
        a = b = c = d = 0;
        if ((v = prop(S, n, "cx"))) laenge(v, S->vw, sp->fs, &a);
        if ((v = prop(S, n, "cy"))) laenge(v, S->vh, sp->fs, &b);
        if ((v = prop(S, n, "rx"))) laenge(v, S->vw, sp->fs, &c);
        if ((v = prop(S, n, "ry"))) laenge(v, S->vh, sp->fs, &d);
        if (c > 0 && d > 0) { vg_pfad_ellipse(P, a, b, c, d, 0, 0, 411775, 0, 0); vg_pfad_zu(P); }
    } else if (!strcmp(t, "line")) {
        vgf x1 = 0, y1 = 0, x2 = 0, y2 = 0;
        if ((v = prop(S, n, "x1"))) laenge(v, S->vw, sp->fs, &x1);
        if ((v = prop(S, n, "y1"))) laenge(v, S->vh, sp->fs, &y1);
        if ((v = prop(S, n, "x2"))) laenge(v, S->vw, sp->fs, &x2);
        if ((v = prop(S, n, "y2"))) laenge(v, S->vh, sp->fs, &y2);
        vg_pfad_move(P, x1, y1, 0); vg_pfad_line(P, x2, y2, 0); *offen = 1;
    } else if (!strcmp(t, "polyline")) { punkte_pfad(n, P, 0); *offen = 0; }
    else if (!strcmp(t, "polygon")) punkte_pfad(n, P, 1);
    else if (!strcmp(t, "path")) { v = attr(n, "d"); if (v) vg_pfad_svg(P, v, 0); }
    else { vg_pfad_frei(P); return 0; }
    if (vg_pfad_leer(P)) { vg_pfad_frei(P); return 0; }
    return P;
}
static void strich_einstellen(struct svk* S, const struct svp* p) {
    vg_ctx_linie(S->c, p->sw, p->cap, p->join, p->ml);
    if (p->ndash) { vgf d[16]; int k = p->ndash; for (int i = 0; i < k; i++) d[i] = p->dash[i]; vg_ctx_strichel(S->c, d, k, p->doff); } else vg_ctx_strichel(S->c, 0, 0, 0);
}
static void form_malen(struct svk* S, struct vg_pfad* P, const struct svp* sp, int offen) {
    vgf x0 = 0, y0 = 0, x1 = 0, y1 = 0; int bb = vg_pfad_grenzen(P, &x0, &y0, &x1, &y1);
    if (!sp->sichtbar) return;
    if (!offen && paint_setzen(S, sp, 1, bb, x0, y0, x1 - x0, y1 - y0)) vg_ctx_fuellen(S->c, P, 1, sp->frule);
    if (sp->sart && sp->sw > 0 && paint_setzen(S, sp, 0, bb, x0, y0, x1 - x0, y1 - y0)) { strich_einstellen(S, sp); vg_ctx_strich(S->c, P, 1); }
    vg_ctx_alpha(S->c, VG_EINS);
}

/* ───────── Clip ───────── */
static void clip_pfad_sammeln(struct svk* S, struct dom_node* cp, struct svp* sp, int tiefe) {
    for (struct dom_node* k = cp->erstes_kind; k; k = k->naechstes_geschwister) {
        if (!ist_el(k)) continue;
        const char* d = prop(S, k, "display"); if (d && ceq(d, "none")) continue;
        vg_ctx_save(S->c);
        transform_anwenden(S, k);
        struct svp kp = *sp; props_lesen(S, k, &kp);
        if (!strcmp(k->tag, "use") && tiefe < 4) {
            const char* h = href_von(k); struct dom_node* t = h ? verweis(S, h) : 0;
            if (t) { vgf ux = 0, uy = 0; const char* v; if ((v = prop(S, k, "x"))) laenge(v, S->vw, kp.fs, &ux); if ((v = prop(S, k, "y"))) laenge(v, S->vh, kp.fs, &uy);
                struct vg_matrix m; m_eins(&m); m.e = ux; m.f = uy; vg_ctx_transform(S->c, &m);
                transform_anwenden(S, t);
                int off; struct vg_pfad* P = form_pfad(S, t, &kp, &off);
                if (P) { vg_pfad_anhaengen(vg_ctx_pfad(S->c), P, vg_ctx_matrix(S->c)); vg_pfad_frei(P); } }
        } else {
            int off; struct vg_pfad* P = form_pfad(S, k, &kp, &off);
            if (P) { vg_pfad_anhaengen(vg_ctx_pfad(S->c), P, vg_ctx_matrix(S->c)); vg_pfad_frei(P); }
        }
        vg_ctx_restore(S->c);       /* der laufende Pfad bleibt: er ist nicht Teil des gespeicherten Zustands */
    }
}
static void clip_anwenden(struct svk* S, struct dom_node* cp, struct svp* sp) {
    struct vg_matrix m;
    vg_ctx_save(S->c);
    const char* t = attr(cp, "transform"); if (t && transform_lesen(t, &m)) vg_ctx_transform(S->c, &m);
    vg_ctx_pfad_neu(S->c);
    clip_pfad_sammeln(S, cp, sp, 0);
    vg_ctx_restore(S->c);
    /* clipPathUnits=objectBoundingBox wird wie userSpaceOnUse behandelt (Grenze, siehe BROWSER_STATUS.md) */
    vg_ctx_clip(S->c, vg_ctx_pfad(S->c), 0, sp->crule);
    vg_ctx_pfad_neu(S->c);
}

/* ───────── Zeichnen ───────── */
static void knoten_zeichnen(struct svk* S, struct dom_node* n, const struct svp* eltern, int tiefe);
static void kinder_zeichnen(struct svk* S, struct dom_node* n, const struct svp* sp, int tiefe) {
    for (struct dom_node* k = n->erstes_kind; k; k = k->naechstes_geschwister) if (ist_el(k)) knoten_zeichnen(S, k, sp, tiefe + 1);
}
static void viewport(struct svk* S, struct dom_node* sv, vgf x, vgf y, vgf w, vgf h, int standalone_scale, vgf nat_w, vgf nat_h) {
    /* viewBox + preserveAspectRatio auf das Rechteck (x,y,w,h) abbilden */
    const char* vb = attr(sv, "viewBox"); vgf v[4]; int k = 0;
    if (vb) { const char* p = vb; while (k < 4 && zahl(&p, &v[k])) k++; }
    if (k == 4 && v[2] > 0 && v[3] > 0) {
        int meet = 1, ax = 1, ay = 1, none = 0;
        const char* pa = attr(sv, "preserveAspectRatio");
        if (pa) {
            pa = skipws(pa); if (cneq(pa, "defer", 5)) { pa += 5; pa = skipws(pa); }
            if (cneq(pa, "none", 4)) none = 1;
            else {
                if (cneq(pa, "xmin", 4)) ax = 0; else if (cneq(pa, "xmax", 4)) ax = 2;
                if (cneq(pa + 4, "ymin", 4)) ay = 0; else if (cneq(pa + 4, "ymax", 4)) ay = 2;
                const char* q = pa; while (*q && !ws(*q)) q++; q = skipws(q); if (cneq(q, "slice", 5)) meet = 0;
            }
        }
        vgf sx = vg_div(w, v[2]), sy = vg_div(h, v[3]);
        if (!none) { vgf s = meet ? (sx < sy ? sx : sy) : (sx > sy ? sx : sy); sx = sy = s; }
        vgf tx = x - vg_mul(v[0], sx), ty = y - vg_mul(v[1], sy);
        if (!none) { tx += (vgf)(((i64)(w - vg_mul(v[2], sx)) * ax) / 2); ty += (vgf)(((i64)(h - vg_mul(v[3], sy)) * ay) / 2); }
        struct vg_matrix m; m_eins(&m); m.a = sx; m.d = sy; m.e = tx; m.f = ty; vg_ctx_transform(S->c, &m);
        S->vw = v[2]; S->vh = v[3];
    } else {
        struct vg_matrix m; m_eins(&m);
        if (standalone_scale && nat_w > 0 && nat_h > 0) { m.a = vg_div(w, nat_w); m.d = vg_div(h, nat_h); m.e = x; m.f = y; vg_ctx_transform(S->c, &m); S->vw = nat_w; S->vh = nat_h; }
        else { m.e = x; m.f = y; vg_ctx_transform(S->c, &m); S->vw = w; S->vh = h; }
    }
}
static int schreibe_zeile(const char* t, char* o, int max) {   /* Leerraum zusammenfassen */
    int n = 0, sp = 0; t = skipws(t);
    for (; *t && n < max - 1; t++) { if (ws(*t)) { sp = 1; continue; } if (sp && n) o[n++] = ' '; sp = 0; o[n++] = *t; }
    o[n] = 0; return n;
}
struct seg { char t[160]; int hx, hy; vgf x, y, dx, dy; uint32_t col; int hatcol; };
static void seg_sammeln(struct svk* S, struct dom_node* n, const struct svp* sp, struct seg* sg, int* ns, int max, int tiefe) {
    for (struct dom_node* k = n->erstes_kind; k && *ns < max; k = k->naechstes_geschwister) {
        if (k->typ == DOM_TEXT && k->text) {
            struct seg* s = &sg[*ns]; memset(s, 0, sizeof *s);
            s->hatcol = sp->fart == 1; s->col = mit_alpha(sp->fill, sp->fo);
            int l = 0; const char* t = k->text; int lead = ws(t[0]); (void)lead;
            l = schreibe_zeile(t, s->t, (int)sizeof s->t);
            if (l == 0) continue;
            if (ws(t[0]) && *ns > 0) { memmove(s->t + 1, s->t, (size_t)l + 1); s->t[0] = ' '; }
            if (ws(t[strlen(t) - 1]) && l < (int)sizeof s->t - 2) { s->t[l + (ws(t[0]) && *ns > 0 ? 1 : 0)] = ' '; s->t[l + 1 + (ws(t[0]) && *ns > 0 ? 1 : 0)] = 0; }
            (*ns)++;
        } else if (ist_el(k) && (!strcmp(k->tag, "tspan") || !strcmp(k->tag, "a")) && tiefe < 6) {
            int first = *ns; const char* v; vgf x;
            struct seg* s = &sg[*ns]; memset(s, 0, sizeof *s);
            /* Marker-Segment mit Positionsangaben (leerer Text) */
            if ((v = attr(k, "x"))) { const char* q = v; if (zahl(&q, &x)) { s->hx = 1; s->x = x; } }
            if ((v = attr(k, "y"))) { const char* q = v; if (zahl(&q, &x)) { s->hy = 1; s->y = x; } }
            if ((v = attr(k, "dx"))) { const char* q = v; if (zahl(&q, &x)) s->dx = x; }
            if ((v = attr(k, "dy"))) { const char* q = v; if (zahl(&q, &x)) s->dy = x; }
            (*ns)++; (void)first;
            struct svp tp = *sp; props_lesen(S, k, &tp);
            seg_sammeln(S, k, &tp, sg, ns, max, tiefe + 1);
        }
    }
}
static void schrift_setzen(struct svk* S, const struct svp* sp) {
    char fnt[160]; int l = 0; int px = (int)((sp->fs + 32768) >> 16); if (px < 1) px = 1; if (px > 400) px = 400;
    if (sp->kursiv) { memcpy(fnt, "italic ", 7); l = 7; }
    if (sp->fett) { memcpy(fnt + l, "bold ", 5); l += 5; }
    char d[12]; int dl = 0; int t = px; do { d[dl++] = (char)('0' + t % 10); t /= 10; } while (t); while (dl) fnt[l++] = d[--dl];
    memcpy(fnt + l, "px ", 3); l += 3;
    if (sp->fam[0]) { size_t fl = strlen(sp->fam); if (l + fl > 150) fl = (size_t)(150 - l); memcpy(fnt + l, sp->fam, fl); l += (int)fl; memcpy(fnt + l, ", sans-serif", 13); }
    else memcpy(fnt + l, "sans-serif", 11);
    vg_ctx_font(S->c, fnt);
}
static i64 isqrt64(i64 v) { if (v <= 0) return 0; i64 x = v, y = (x + 1) / 2; while (y < x) { x = y; y = (x + v / x) / 2; } return x; }
/* Zeichen entlang eines Pfades (<textPath>) */
static void textpfad_malen(struct svk* S, struct dom_node* tp, struct svp* sp0) {
    const char* h = href_von(tp); struct dom_node* ziel = h ? verweis(S, h) : 0; if (!ziel) return;
    struct svp sp = *sp0; props_lesen(S, tp, &sp);
    if (!sp.sichtbar) return;
    int off; struct vg_pfad* P = form_pfad(S, ziel, &sp, &off); if (!P) return;
    vgf* pt = (vgf*)kmalloc(sizeof(vgf) * 2 * 1024); i64* cum = (i64*)kmalloc(sizeof(i64) * 1024); char* txt = (char*)kmalloc(1024);
    if (!pt || !cum || !txt) { vg_pfad_frei(P); if (pt) kfree(pt); if (cum) kfree(cum); if (txt) kfree(txt); return; }
    int n = vg_pfad_linienzug(P, pt, 1024); vg_pfad_frei(P);
    { const char* tf = attr(ziel, "transform"); struct vg_matrix m; if (tf && transform_lesen(tf, &m)) for (int i = 0; i < n; i++) vg_punkt(&m, pt[i * 2], pt[i * 2 + 1], &pt[i * 2], &pt[i * 2 + 1]); }
    cum[0] = 0;
    for (int i = 1; i < n; i++) { i64 dx = pt[i * 2] - pt[(i - 1) * 2], dy = pt[i * 2 + 1] - pt[(i - 1) * 2 + 1]; cum[i] = cum[i - 1] + isqrt64(dx * dx + dy * dy); }
    i64 total = n > 1 ? cum[n - 1] : 0;
    int tl = 0;       /* Text einsammeln (Leerraum zusammenfassen) */
    { struct dom_node* st[8]; int sd = 0; struct dom_node* k = tp->erstes_kind; int sp_ = 0;
      while (1) {
        if (!k) { if (sd == 0) break; k = st[--sd]->naechstes_geschwister; continue; }
        if (k->typ == DOM_TEXT && k->text) { for (const char* c = k->text; *c && tl < 1020; c++) { if (ws(*c)) { sp_ = 1; continue; } if (sp_ && tl) txt[tl++] = ' '; sp_ = 0; txt[tl++] = *c; } k = k->naechstes_geschwister; }
        else if (ist_el(k) && k->erstes_kind && sd < 8 && !strcmp(k->tag, "tspan")) { st[sd++] = k; k = k->erstes_kind; }
        else k = k->naechstes_geschwister;
      } }
    txt[tl] = 0;
    if (n < 2 || total <= 0 || !tl) { kfree(pt); kfree(cum); kfree(txt); return; }
    schrift_setzen(S, &sp);
    if (!paint_setzen(S, &sp, 1, 0, 0, 0, 0, 0)) { if (!(sp.sart && paint_setzen(S, &sp, 0, 0, 0, 0, 0, 0))) { kfree(pt); kfree(cum); kfree(txt); return; } }
    vg_ctx_text_ausrichtung(S->c, VG_ALIGN_LEFT, VG_BASE_ALPHABETIC);
    vgf so = 0; { const char* v = attr(tp, "startOffset"); if (v) { int pr = 0; if (laenge2(v, 0, sp.fs, &so, &pr)) { if (pr) { const char* q = skipws(v); vgf pc = 0; zahl(&q, &pc); so = (vgf)(((i64)pc * total) / (100 << 16)); } } } }
    vgf bw = vg_ctx_text_breite(S->c, txt);
    i64 pos = so - (sp.anchor == 1 ? bw / 2 : sp.anchor == 2 ? bw : 0);
    for (int i = 0; i < tl; i++) {
        char one[2] = { txt[i], 0 };
        vgf adv = vg_ctx_text_breite(S->c, one);
        i64 mid = pos + adv / 2; pos += adv;
        if (mid < 0 || mid > total) continue;
        int j = 1; while (j < n - 1 && cum[j] < mid) j++;
        i64 seg = cum[j] - cum[j - 1]; if (seg <= 0) continue;
        i64 fr = ((mid - cum[j - 1]) << 16) / seg;
        vgf x0 = pt[(j - 1) * 2], y0 = pt[(j - 1) * 2 + 1], x1 = pt[j * 2], y1 = pt[j * 2 + 1];
        vgf px_ = x0 + (vgf)(((i64)(x1 - x0) * fr) >> 16), py_ = y0 + (vgf)(((i64)(y1 - y0) * fr) >> 16);
        vgf ang = vg_atan2(y1 - y0, x1 - x0), sn, cs; vg_sincos(ang, &sn, &cs);
        if (txt[i] == ' ') continue;
        vg_ctx_save(S->c);
        struct vg_matrix t; m_eins(&t); t.a = cs; t.b = sn; t.c = -sn; t.d = cs; t.e = px_; t.f = py_; vg_ctx_transform(S->c, &t);
        vg_ctx_text(S->c, one, -adv / 2, 0, 0, 0);
        vg_ctx_restore(S->c);
    }
    vg_ctx_alpha(S->c, VG_EINS);
    kfree(pt); kfree(cum); kfree(txt);
}
static void text_malen(struct svk* S, struct dom_node* n, struct svp* sp) {
    for (struct dom_node* k = n->erstes_kind; k; k = k->naechstes_geschwister) if (ist_el(k) && !strcmp(k->tag, "textpath")) { textpfad_malen(S, k, sp); return; }
    if (!sp->sichtbar) return;
    static struct seg sg[48]; int ns = 0;
    vgf x = 0, y = 0, dx = 0, dy = 0; const char* v; const char* q;
    if ((v = attr(n, "x"))) { q = v; zahl(&q, &x); }
    if ((v = attr(n, "y"))) { q = v; zahl(&q, &y); }
    if ((v = attr(n, "dx"))) { q = v; zahl(&q, &dx); }
    if ((v = attr(n, "dy"))) { q = v; zahl(&q, &dy); }
    seg_sammeln(S, n, sp, sg, &ns, 48, 0);
    char fnt[128]; schrift_setzen(S, sp);
    vg_ctx_text_ausrichtung(S->c, VG_ALIGN_LEFT, VG_BASE_ALPHABETIC);
    if (!paint_setzen(S, sp, 1, 0, 0, 0, 0, 0)) { if (!(sp->sart && paint_setzen(S, sp, 0, 0, 0, 0, 0, 0))) return; }
    /* Stuecke (Chunks): ein neues beginnt bei einer absoluten x-Angabe */
    vgf penx = x + dx, peny = y + dy; int i = 0;
    int zuerst = 1;
    while (i < ns) {
        int j = i + 1; vgf w = 0;
        if (sg[i].hx && !zuerst) { penx = sg[i].x + sg[i].dx; } else if (!zuerst) penx += sg[i].dx;
        if (sg[i].hy) peny = sg[i].y; peny += sg[i].dy;
        if (sg[i].hx && zuerst) { penx = sg[i].x + sg[i].dx; }
        w = sg[i].t[0] ? vg_ctx_text_breite(S->c, sg[i].t) : 0;
        while (j < ns && !sg[j].hx) { w += sg[j].t[0] ? vg_ctx_text_breite(S->c, sg[j].t) : 0; j++; }
        vgf start = penx - (sp->anchor == 1 ? w / 2 : sp->anchor == 2 ? w : 0);
        vgf px_ = start;
        for (int k = i; k < j; k++) {
            if (k > i) { px_ += sg[k].dx; if (sg[k].hy) peny = sg[k].y; peny += sg[k].dy; }
            if (sg[k].t[0]) { if (sg[k].hatcol) vg_ctx_fill_farbe(S->c, sg[k].col); vg_ctx_text(S->c, sg[k].t, px_, peny, 0, 0); px_ += vg_ctx_text_breite(S->c, sg[k].t); }
        }
        penx = px_ + (sp->anchor == 1 ? w / 2 : sp->anchor == 2 ? w : 0) - (sp->anchor == 1 ? w / 2 : sp->anchor == 2 ? w : 0);
        penx = px_; i = j; zuerst = 0;
        if (i < ns) { /* naechstes Stueck hat absolutes x */ }
    }
    vg_ctx_alpha(S->c, VG_EINS);
}

/* ───────── Muster (<pattern>) ───────── */
static struct dom_node* kette_knoten(struct svk* S, struct dom_node* g, const char* name) {
    for (int i = 0; i < 8 && g; i++) {
        if (attr(g, name)) return g;
        const char* h = href_von(g); g = h ? verweis(S, h) : 0;
    }
    return 0;
}
static struct dom_node* kette_kinder(struct svk* S, struct dom_node* g) {
    for (int i = 0; i < 8 && g; i++) {
        for (struct dom_node* k = g->erstes_kind; k; k = k->naechstes_geschwister) if (ist_el(k) && strcmp(k->tag, "title") && strcmp(k->tag, "desc")) return g;
        const char* h = href_von(g); g = h ? verweis(S, h) : 0;
    }
    return 0;
}
static vgf skala_von(vgf a, vgf b) { return vg_wurzel(vg_mul(a, a) + vg_mul(b, b)); }
static struct vg_quelle* muster_bauen(struct svk* S, struct dom_node* pt, const struct svp* sp, vgf bx, vgf by, vgf bw, vgf bh) {
    if (S->tiefe_fx >= 3 || S->budget < 200) return 0;
    const char* pu = kette_attr(S, pt, "patternUnits"); int obb = !(pu && ceq(pu, "userSpaceOnUse"));
    const char* cu = kette_attr(S, pt, "patternContentUnits"); int cobb = cu && ceq(cu, "objectBoundingBox");
    if ((obb || cobb) && (bw <= 0 || bh <= 0)) return 0;
    vgf x = vw_lesen(S, pt, "x", "0", obb, S->vw), y = vw_lesen(S, pt, "y", "0", obb, S->vh);
    vgf w = vw_lesen(S, pt, "width", "0", obb, S->vw), h = vw_lesen(S, pt, "height", "0", obb, S->vh);
    if (obb) { x = bx + vg_mul(x, bw); y = by + vg_mul(y, bh); w = vg_mul(w, bw); h = vg_mul(h, bh); }
    if (w <= 0 || h <= 0) return 0;
    struct vg_matrix pm; m_eins(&pm);
    { const char* ptf = kette_attr(S, pt, "patternTransform"); if (ptf) { struct vg_matrix t; if (transform_lesen(ptf, &t)) pm = t; } }
    struct vg_matrix tot; vg_matrix_mul(&tot, vg_ctx_matrix(S->c), &pm);
    vgf sx = skala_von(tot.a, tot.b), sy = skala_von(tot.c, tot.d);
    i64 twl = ((i64)vg_mul(w, sx) + 65535) >> 16, thl = ((i64)vg_mul(h, sy) + 65535) >> 16;
    if (twl < 1) twl = 1; if (thl < 1) thl = 1; if (twl > 1024) twl = 1024; if (thl > 1024) thl = 1024;
    int tw = (int)twl, th = (int)thl;
    struct dom_node* kk = kette_kinder(S, pt); if (!kk) return 0;
    struct vg_flaeche* tf = vg_flaeche_neu(tw, th); if (!tf) return 0;
    struct vg_ctx* tc = vg_ctx_neu(tf); if (!tc) { vg_flaeche_frei(tf); return 0; }
    struct vg_ctx* altc = S->c; struct vg_flaeche* altf = S->f; vgf svw = S->vw, svh = S->vh;
    S->c = tc; S->f = tf;
    { struct vg_matrix b; m_eins(&b); b.a = vg_div(tw * VG_EINS, w); b.d = vg_div(th * VG_EINS, h); vg_ctx_matrix_setzen(tc, &b); }
    struct dom_node* vn = kette_knoten(S, pt, "viewBox");
    if (vn) viewport(S, vn, 0, 0, w, h, 0, 0, 0);
    else if (cobb) { struct vg_matrix t; m_eins(&t); t.a = bw; t.d = bh; vg_ctx_transform(tc, &t); }
    struct svp pp; svp_grund(&pp, sp->color); props_lesen(S, pt, &pp);
    S->tiefe_fx++;
    kinder_zeichnen(S, kk, &pp, 1);
    S->tiefe_fx--;
    S->c = altc; S->f = altf; S->vw = svw; S->vh = svh;
    struct vg_quelle* q = vg_muster_neu(tf->px, tw, th, 1, VG_REP_BEIDE);
    vg_ctx_frei(tc); vg_flaeche_frei(tf);
    if (!q) return 0;
    struct vg_matrix t1, m; m_eins(&t1); t1.e = x; t1.f = y; t1.a = vg_div(w, tw * VG_EINS); t1.d = vg_div(h, th * VG_EINS);
    vg_matrix_mul(&m, &pm, &t1);
    vg_quelle_matrix(q, &m);
    return q;
}

/* ───────── Markierungen (<marker>) ───────── */
#define SV_ECKEN 512
#define PI16 205887
static vgf winkel_norm(vgf d) { while (d > PI16) d -= 2 * PI16; while (d < -PI16) d += 2 * PI16; return d; }
static vgf ecke_winkel(const struct vg_ecke* e) {
    if (e->hat_ein && e->hat_aus) { vgf a = vg_atan2(e->iy, e->ix), b = vg_atan2(e->oy, e->ox); return a + winkel_norm(b - a) / 2; }
    if (e->hat_aus) return vg_atan2(e->oy, e->ox);
    if (e->hat_ein) return vg_atan2(e->iy, e->ix);
    return 0;
}
static void marker_eins(struct svk* S, struct dom_node* mk, const struct svp* sp, vgf px, vgf py, vgf winkel, int anfang) {
    vgf mw = 3 * VG_EINS, mh = 3 * VG_EINS, rx = 0, ry = 0; const char* v;
    if ((v = attr(mk, "markerWidth"))) laenge(v, S->vw, sp->fs, &mw);
    if ((v = attr(mk, "markerHeight"))) laenge(v, S->vh, sp->fs, &mh);
    if ((v = attr(mk, "refX"))) laenge(v, S->vw, sp->fs, &rx);
    if ((v = attr(mk, "refY"))) laenge(v, S->vh, sp->fs, &ry);
    if (mw <= 0 || mh <= 0) return;
    int user = (v = attr(mk, "markerUnits")) && ceq(v, "userSpaceOnUse");
    vgf sc = user ? VG_EINS : sp->sw;
    if (sc <= 0) return;
    vgf wk = winkel;
    if ((v = attr(mk, "orient"))) {
        if (ceq(v, "auto")) wk = winkel;
        else if (ceq(v, "auto-start-reverse")) wk = anfang ? winkel + PI16 : winkel;
        else { vgf d = 0; const char* q = v; if (zahl(&q, &d)) wk = (vgf)(((i64)d * PI16) / (180 << 16)); else wk = 0; }
    } else wk = 0;
    vg_ctx_save(S->c);
    struct vg_matrix t; m_eins(&t); t.e = px; t.f = py; vg_ctx_transform(S->c, &t);
    { vgf sn, cs; vg_sincos(wk, &sn, &cs); m_eins(&t); t.a = cs; t.b = sn; t.c = -sn; t.d = cs; vg_ctx_transform(S->c, &t); }
    m_eins(&t); t.a = t.d = sc; vg_ctx_transform(S->c, &t);
    struct vg_matrix M0 = *vg_ctx_matrix(S->c), M1, inv, V;
    vgf svw = S->vw, svh = S->vh;
    viewport(S, mk, 0, 0, mw, mh, 0, 0, 0);
    M1 = *vg_ctx_matrix(S->c);
    if (!vg_matrix_inv(&inv, &M0)) { S->vw = svw; S->vh = svh; vg_ctx_restore(S->c); return; }
    vg_matrix_mul(&V, &inv, &M1);
    vgf rrx, rry; vg_punkt(&V, rx, ry, &rrx, &rry);
    vg_ctx_matrix_setzen(S->c, &M0);
    m_eins(&t); t.e = -rrx; t.f = -rry; vg_ctx_transform(S->c, &t);
    const char* ov = prop(S, mk, "overflow");
    if (!(ov && (ceq(ov, "visible") || ceq(ov, "auto")))) {
        vg_ctx_pfad_neu(S->c); vg_pfad_rect(vg_ctx_pfad(S->c), 0, 0, mw, mh, vg_ctx_matrix(S->c)); vg_ctx_clip(S->c, vg_ctx_pfad(S->c), 0, VG_NONZERO); vg_ctx_pfad_neu(S->c);
    }
    vg_ctx_transform(S->c, &V);
    struct svp mp; svp_grund(&mp, sp->color); props_lesen(S, mk, &mp); mp.m_start = mp.m_mid = mp.m_ende = 0;
    S->tiefe_fx++;
    kinder_zeichnen(S, mk, &mp, 1);
    S->tiefe_fx--;
    S->vw = svw; S->vh = svh;
    vg_ctx_restore(S->c);
}
static void marker_alle(struct svk* S, struct vg_pfad* P, const struct svp* sp) {
    if (!sp->m_start && !sp->m_mid && !sp->m_ende) return;
    if (S->tiefe_fx >= 2 || S->budget < 200) return;
    struct vg_ecke* ec = (struct vg_ecke*)kmalloc(sizeof *ec * SV_ECKEN); if (!ec) return;
    int n = vg_pfad_ecken(P, ec, SV_ECKEN);
    for (int i = 0; i < n; i++) {
        struct dom_node* mk = i == 0 ? sp->m_start : i == n - 1 ? sp->m_ende : sp->m_mid;
        if (!mk || strcmp(mk->tag, "marker")) continue;
        marker_eins(S, mk, sp, ec[i].x, ec[i].y, ecke_winkel(&ec[i]), i == 0);
    }
    kfree(ec);
}

/* ───────── Bilder (<image>) ───────── */
static int b64wert(char c) { if (c >= 'A' && c <= 'Z') return c - 'A'; if (c >= 'a' && c <= 'z') return c - 'a' + 26; if (c >= '0' && c <= '9') return c - '0' + 52; if (c == '+' || c == '-') return 62; if (c == '/' || c == '_') return 63; return -1; }
static int hexwert(char c) { if (c >= '0' && c <= '9') return c - '0'; if (c >= 'a' && c <= 'f') return c - 'a' + 10; if (c >= 'A' && c <= 'F') return c - 'A' + 10; return -1; }
/* data:-Adresse -> kmalloc-Puffer; 0 = nicht lesbar */
static uint8_t* daten_uri(const char* u, uint32_t* n) {
    u = skipws(u);
    if (!cneq(u, "data:", 5)) return 0;
    const char* komma = strchr(u, ','); if (!komma) return 0;
    int b64 = 0; for (const char* p = u + 5; p + 7 <= komma; p++) if (cneq(p, ";base64", 7)) b64 = 1;
    const char* d = komma + 1; size_t len = strlen(d);
    if (len > (6u << 20)) return 0;
    uint8_t* out = (uint8_t*)kmalloc(len + 4); if (!out) return 0;
    uint32_t o = 0;
    if (b64) {
        uint32_t acc = 0; int bits = 0;
        for (size_t i = 0; i < len; i++) {
            char c = d[i];
            if (c == '%' && i + 2 < len && hexwert(d[i + 1]) >= 0 && hexwert(d[i + 2]) >= 0) { c = (char)(hexwert(d[i + 1]) * 16 + hexwert(d[i + 2])); i += 2; }
            int v = b64wert(c); if (v < 0) continue;
            acc = (acc << 6) | (uint32_t)v; bits += 6;
            if (bits >= 8) { bits -= 8; out[o++] = (uint8_t)(acc >> bits); }
        }
    } else {
        for (size_t i = 0; i < len; i++) {
            if (d[i] == '%' && i + 2 < len && hexwert(d[i + 1]) >= 0 && hexwert(d[i + 2]) >= 0) { out[o++] = (uint8_t)(hexwert(d[i + 1]) * 16 + hexwert(d[i + 2])); i += 2; }
            else out[o++] = (uint8_t)d[i];
        }
    }
    out[o] = 0; *n = o; return out;
}
/* preserveAspectRatio: Bild (iw x ih) in das Rechteck (x,y,w,h); ergibt das Zielrechteck des Bildes. *slice = 1: Ueberstand abschneiden */
static void par_rect(const char* pa, vgf iw, vgf ih, vgf x, vgf y, vgf w, vgf h, vgf* ox, vgf* oy, vgf* ow, vgf* oh, int* slice) {
    int meet = 1, ax = 1, ay = 1, none = 0;
    if (pa) {
        pa = skipws(pa); if (cneq(pa, "defer", 5)) { pa += 5; pa = skipws(pa); }
        if (cneq(pa, "none", 4)) none = 1;
        else {
            if (cneq(pa, "xmin", 4)) ax = 0; else if (cneq(pa, "xmax", 4)) ax = 2;
            if (cneq(pa + 4, "ymin", 4)) ay = 0; else if (cneq(pa + 4, "ymax", 4)) ay = 2;
            const char* q = pa; while (*q && !ws(*q)) q++; q = skipws(q); if (cneq(q, "slice", 5)) meet = 0;
        }
    }
    *slice = !meet && !none;
    if (none || iw <= 0 || ih <= 0) { *ox = x; *oy = y; *ow = w; *oh = h; return; }
    vgf sx = vg_div(w, iw), sy = vg_div(h, ih), s = meet ? (sx < sy ? sx : sy) : (sx > sy ? sx : sy);
    vgf rw = vg_mul(iw, s), rh = vg_mul(ih, s);
    *ow = rw; *oh = rh; *ox = x + (vgf)(((i64)(w - rw) * ax) / 2); *oy = y + (vgf)(((i64)(h - rh) * ay) / 2);
}
static int svg_tiefe_bild;
static int g_fi_an; static vgf g_fi_x, g_fi_y, g_fi_w, g_fi_h;      /* feImage: Vorgabe fuer fehlende x/y/width/height = Filterbereich */
static void bild_malen(struct svk* S, struct dom_node* n, const struct svp* sp) {
    if (!sp->sichtbar || S->tiefe_fx >= 3) return;
    vgf x = 0, y = 0, w = 0, h = 0; const char* v;
    if (g_fi_an) { x = g_fi_x; y = g_fi_y; w = g_fi_w; h = g_fi_h; }
    if ((v = prop(S, n, "x"))) laenge(v, S->vw, sp->fs, &x);
    if ((v = prop(S, n, "y"))) laenge(v, S->vh, sp->fs, &y);
    if ((v = prop(S, n, "width"))) laenge(v, S->vw, sp->fs, &w);
    if ((v = prop(S, n, "height"))) laenge(v, S->vh, sp->fs, &h);
    const char* href = href_von(n);
    uint32_t* px = 0; uint64_t seiten = 0; int iw = 0, ih = 0, opak = 0; vgf nat_w = 0, nat_h = 0;
    uint8_t* roh = 0; uint32_t rn = 0; struct dom_node* sdoc = 0; struct dom_node* ssv = 0; struct vg_flaeche* sf = 0;
    if (href && cneq(skipws(href), "data:", 5)) {
        roh = daten_uri(href, &rn); if (!roh) return;
        if (svg_erkennen(roh, rn)) {
            if (svg_tiefe_bild >= 2) { kfree(roh); return; }
            sdoc = html_dokument_parsen((char*)roh); kfree(roh); roh = 0;
            ssv = sdoc ? svg_finden(sdoc->erstes_kind ? sdoc->erstes_kind : sdoc) : 0;
            if (!ssv) { if (sdoc) html_baum_freigeben(sdoc); return; }
            eigengroesse(ssv, &nat_w, &nat_h);
        } else {
            const char* fe = 0; int rw_ = 0, rh_ = 0;
            px = browserbild_argb(roh, rn, &rw_, &rh_, &seiten, &fe); kfree(roh); roh = 0;
            if (!px) return;
            iw = rw_; ih = rh_; nat_w = iw * VG_EINS; nat_h = ih * VG_EINS;
            for (long i = 0; i < (long)iw * ih; i++) {            /* gerade -> vormultipliziert */
                uint32_t c = px[i], a = c >> 24;
                if (a != 255) px[i] = (a << 24) | ((((c >> 16) & 255) * a / 255) << 16) | ((((c >> 8) & 255) * a / 255) << 8) | ((c & 255) * a / 255);
            }
        }
    } else if (n->bild && n->bild->px) {
        iw = n->bild->w; ih = n->bild->h; nat_w = iw * VG_EINS; nat_h = ih * VG_EINS; opak = 1; px = n->bild->px; seiten = 0;
    } else return;
    if (w <= 0) w = nat_w; if (h <= 0) h = nat_h;
    if (w <= 0 || h <= 0) { if (px && !opak) browserbild_puffer_frei(px, seiten); if (sdoc) html_baum_freigeben(sdoc); return; }
    vgf dx, dy, dw, dh; int slice;
    par_rect(attr(n, "preserveAspectRatio"), nat_w, nat_h, x, y, w, h, &dx, &dy, &dw, &dh, &slice);
    vg_ctx_save(S->c);
    if (slice) { vg_ctx_pfad_neu(S->c); vg_pfad_rect(vg_ctx_pfad(S->c), x, y, w, h, vg_ctx_matrix(S->c)); vg_ctx_clip(S->c, vg_ctx_pfad(S->c), 0, VG_NONZERO); vg_ctx_pfad_neu(S->c); }
    if (ssv) {
        const struct vg_matrix* M = vg_ctx_matrix(S->c);
        i64 pw = ((i64)vg_mul(dw, skala_von(M->a, M->b)) + 65535) >> 16, ph = ((i64)vg_mul(dh, skala_von(M->c, M->d)) + 65535) >> 16;
        if (pw < 1) pw = 1; if (ph < 1) ph = 1; if (pw > 2048) pw = 2048; if (ph > 2048) ph = 2048;
        sf = vg_flaeche_neu((int)pw, (int)ph);
        if (sf) { svg_tiefe_bild++; svg_zeichnen(ssv, sf, sp->color, 1, nat_w, nat_h, 0); svg_tiefe_bild--;
            vg_ctx_bild(S->c, sf->px, sf->w, sf->h, 1, 0, 0, sf->w * VG_EINS, sf->h * VG_EINS, dx, dy, dw, dh); vg_flaeche_frei(sf); }
        html_baum_freigeben(sdoc);
    } else {
        vg_ctx_alpha(S->c, VG_EINS);
        vg_ctx_bild(S->c, px, iw, ih, opak ? 0 : 1, 0, 0, iw * VG_EINS, ih * VG_EINS, dx, dy, dw, dh);
        if (!opak) browserbild_puffer_frei(px, seiten);
    }
    vg_ctx_restore(S->c);
}

/* ───────── Ebenen, Masken, Filter ───────── */
struct ebene { struct vg_flaeche* lf; struct vg_ctx *lc, *alt; };
static void ebene_start(struct svk* S, struct ebene* e) {
    e->lf = vg_flaeche_neu(S->f->w, S->f->h); e->lc = 0; e->alt = S->c;
    if (!e->lf) return;
    e->lc = vg_ctx_neu(e->lf);
    if (!e->lc) { vg_flaeche_frei(e->lf); e->lf = 0; return; }
    vg_ctx_matrix_setzen(e->lc, vg_ctx_matrix(S->c));
    S->c = e->lc;
}
/* Pixelrahmen der nicht durchsichtigen Pixel; 0 = leer */
static int ebene_rahmen(const struct vg_flaeche* f, int* x0, int* y0, int* x1, int* y1) {
    int ax = f->w, ay = f->h, bx = -1, by = -1;
    for (int y = 0; y < f->h; y++) {
        const uint32_t* r = f->px + (long)y * f->w; int l = -1, rr = -1;
        for (int x = 0; x < f->w; x++) if (r[x] >> 24) { l = x; break; }
        if (l < 0) continue;
        for (int x = f->w - 1; x >= 0; x--) if (r[x] >> 24) { rr = x; break; }
        if (l < ax) ax = l; if (rr > bx) bx = rr; if (y < ay) ay = y; by = y;
    }
    if (bx < 0) return 0;
    *x0 = ax; *y0 = ay; *x1 = bx + 1; *y1 = by + 1; return 1;
}
/* Pixelrahmen -> Benutzerraum (Umkehrung der Matrix, Ecken) */
static int rahmen_benutzer(const struct vg_matrix* M, int x0, int y0, int x1, int y1, vgf* bx, vgf* by, vgf* bw, vgf* bh) {
    struct vg_matrix inv; if (!vg_matrix_inv(&inv, M)) return 0;
    vgf xs[4] = { x0 * VG_EINS, x1 * VG_EINS, x0 * VG_EINS, x1 * VG_EINS }, ys[4] = { y0 * VG_EINS, y0 * VG_EINS, y1 * VG_EINS, y1 * VG_EINS };
    vgf mnx = 0, mny = 0, mxx = 0, mxy = 0;
    for (int i = 0; i < 4; i++) {
        vgf ux, uy; vg_punkt(&inv, xs[i], ys[i], &ux, &uy);
        if (i == 0) { mnx = mxx = ux; mny = mxy = uy; } else { if (ux < mnx) mnx = ux; if (ux > mxx) mxx = ux; if (uy < mny) mny = uy; if (uy > mxy) mxy = uy; }
    }
    *bx = mnx; *by = mny; *bw = mxx - mnx; *bh = mxy - mny; return 1;
}
static void maske_anwenden(struct svk* S, struct dom_node* mk, struct vg_flaeche* lf, const struct vg_matrix* M, int hat_bb, vgf bx, vgf by, vgf bw, vgf bh, const struct svp* sp, int tiefe) {
    if (S->tiefe_fx >= 3) return;
    const char* mu = attr(mk, "maskUnits"); int obb = !(mu && ceq(mu, "userSpaceOnUse"));
    const char* cu = attr(mk, "maskContentUnits"); int cobb = cu && ceq(cu, "objectBoundingBox");
    if ((obb || cobb) && !hat_bb) { memset(lf->px, 0, (size_t)lf->w * lf->h * 4); return; }
    vgf x, y, w, h;
    if (obb) {
        x = vw_lesen(S, mk, "x", "-10%", 1, 0); y = vw_lesen(S, mk, "y", "-10%", 1, 0); w = vw_lesen(S, mk, "width", "120%", 1, 0); h = vw_lesen(S, mk, "height", "120%", 1, 0);
        x = bx + vg_mul(x, bw); y = by + vg_mul(y, bh); w = vg_mul(w, bw); h = vg_mul(h, bh);
    } else {
        x = vw_lesen(S, mk, "x", "-10%", 0, S->vw); y = vw_lesen(S, mk, "y", "-10%", 0, S->vh); w = vw_lesen(S, mk, "width", "120%", 0, S->vw); h = vw_lesen(S, mk, "height", "120%", 0, S->vh);
    }
    struct vg_flaeche* mf = vg_flaeche_neu(lf->w, lf->h); struct vg_ctx* mc = mf ? vg_ctx_neu(mf) : 0;
    if (!mf || !mc) { if (mf) vg_flaeche_frei(mf); return; }
    struct vg_ctx* altc = S->c; S->c = mc;
    vg_ctx_matrix_setzen(mc, M);
    if (w > 0 && h > 0) {
        vg_ctx_pfad_neu(mc); vg_pfad_rect(vg_ctx_pfad(mc), x, y, w, h, vg_ctx_matrix(mc)); vg_ctx_clip(mc, vg_ctx_pfad(mc), 0, VG_NONZERO); vg_ctx_pfad_neu(mc);
        if (cobb) { struct vg_matrix t; m_eins(&t); t.a = bw; t.d = bh; t.e = bx; t.f = by; vg_ctx_transform(mc, &t); }
        struct svp mp; svp_grund(&mp, sp->color); props_lesen(S, mk, &mp);
        S->tiefe_fx++; kinder_zeichnen(S, mk, &mp, tiefe); S->tiefe_fx--;
    } else memset(mf->px, 0, (size_t)mf->w * mf->h * 4);
    S->c = altc;
    for (long i = 0; i < (long)lf->w * lf->h; i++) {
        uint32_t p = lf->px[i]; if (!(p >> 24)) continue;
        uint32_t m = mf->px[i];
        uint32_t lum = (54 * ((m >> 16) & 255) + 183 * ((m >> 8) & 255) + 18 * (m & 255)) >> 8; if (lum > 255) lum = 255;
        uint32_t a = ((p >> 24) * lum + 127) / 255, r = (((p >> 16) & 255) * lum + 127) / 255, g = (((p >> 8) & 255) * lum + 127) / 255, b = ((p & 255) * lum + 127) / 255;
        lf->px[i] = (a << 24) | (r << 16) | (g << 8) | b;
    }
    vg_ctx_frei(mc); vg_flaeche_frei(mf);
}

/* ── Filter ── */
#define FX_ERG 12
struct fxst {
    struct fx* e[FX_ERG]; char name[FX_ERG][32]; int sub[FX_ERG][4]; int n;
    struct fx *quelle, *qalpha, *leer; int qsub[4];
    int linear; const struct vg_matrix* M; vgf dsx, dsy; int rx0, ry0;     /* Skalierung Benutzer -> Geraet, Ursprung der Filterflaeche */
    vgf bx, by, bw, bh; int hat_bb; int pobb;                              /* Rahmen des Elements, primitiveUnits */
    vgf rux, ruy, ruw, ruh;                                                /* Filterbereich im Benutzerraum */
};
static uint32_t vormult_argb(uint32_t c) {
    uint32_t a = c >> 24; if (a == 255) return c;
    return (a << 24) | ((((c >> 16) & 255) * a / 255) << 16) | ((((c >> 8) & 255) * a / 255) << 8) | ((c & 255) * a / 255);
}
static struct fx* fx_eingang(struct fxst* T, const char* nm, struct fx* vor, const int** sub) {
    if (nm) {
        nm = skipws(nm);
        if (!strcmp(nm, "SourceGraphic")) { *sub = T->qsub; return T->quelle; }
        if (!strcmp(nm, "SourceAlpha")) { *sub = T->qsub; return T->qalpha; }
        if (!strcmp(nm, "BackgroundImage") || !strcmp(nm, "BackgroundAlpha") || !strcmp(nm, "FillPaint") || !strcmp(nm, "StrokePaint")) { *sub = T->qsub; return T->leer; }
        for (int i = T->n - 1; i >= 0; i--) if (T->name[i][0] && !strcmp(T->name[i], nm)) { *sub = T->sub[i]; return T->e[i]; }
    }
    if (vor) { for (int i = T->n - 1; i >= 0; i--) if (T->e[i] == vor) { *sub = T->sub[i]; return vor; } }
    *sub = T->qsub; return T->quelle;
}
static int zahlen(const char* v, vgf* o, int max) { int k = 0; const char* p = v; vgf x; while (k < max && zahl(&p, &x)) o[k++] = x; return k; }
static vgf zahl_attr(struct dom_node* n, const char* name, vgf vor) { const char* v = attr(n, name); vgf x; if (v) { const char* p = v; if (zahl(&p, &x)) return x; } return vor; }
/* Benutzer-Laenge in Geraetepixel (Faktor der Matrix; primitiveUnits=objectBoundingBox skaliert zuerst mit dem Rahmen) */
static vgf dev_x(struct fxst* T, vgf v) { if (T->pobb) v = vg_mul(v, T->bw); return vg_mul(v, T->dsx); }
static vgf dev_y(struct fxst* T, vgf v) { if (T->pobb) v = vg_mul(v, T->bh); return vg_mul(v, T->dsy); }
/* pow fuer 0..1 (16.16): x^e */
static i64 ln16(i64 x) {          /* ln(x) fuer 0 < x <= 1 (16.16), Ergebnis <= 0 */
    if (x <= 0) return -(i64)12 * 65536;
    int k = 0; while (x < 32768) { x <<= 1; k++; }
    i64 u = ((x - 65536) << 16) / (x + 65536), u2 = (u * u) >> 16, t = u, sum = u;
    t = (t * u2) >> 16; sum += t / 3; t = (t * u2) >> 16; sum += t / 5; t = (t * u2) >> 16; sum += t / 7; t = (t * u2) >> 16; sum += t / 9;
    return 2 * sum - (i64)k * 45426;          /* ln2 = 0.693147 */
}
static i64 pot16(i64 x, i64 e) {
    if (x <= 0) return e == 0 ? 65536 : 0;
    if (x >= 65536) return 65536;
    i64 t = (-ln16(x) * (e < 0 ? -e : e)) >> 16;      /* >= 0 */
    int k = 0; i64 tt = t; while (tt > 65536 && k < 24) { tt >>= 1; k++; }
    i64 t2 = (tt * tt) >> 16, t3 = (t2 * tt) >> 16, t4 = (t3 * tt) >> 16;
    i64 v = 65536 - tt + t2 / 2 - t3 / 6 + t4 / 24; if (v < 0) v = 0;
    while (k-- > 0) v = (v * v) >> 16;
    if (e < 0) { if (v < 64) return 65536; return (65536LL * 65536) / v; }
    return v;
}
static void fx_funk_lut(struct dom_node* fn, uint8_t* lut) {
    for (int i = 0; i < 256; i++) lut[i] = (uint8_t)i;
    if (!fn) return;
    const char* ty = attr(fn, "type"); if (!ty) return;
    vgf tv[64]; int nt = 0; const char* tvs = attr(fn, "tableValues"); if (tvs) nt = zahlen(tvs, tv, 64);
    for (int i = 0; i < 256; i++) {
        i64 c = (i * 65536) / 255, r = c;
        if (ceq(ty, "table") && nt > 0) {
            if (nt == 1) r = tv[0]; else { i64 pos = c * (nt - 1); int k = (int)(pos >> 16); if (k >= nt - 1) { k = nt - 2; } i64 fr = pos - ((i64)k << 16); if (fr > 65536) fr = 65536; r = tv[k] + (((i64)(tv[k + 1] - tv[k]) * fr) >> 16); }
        } else if (ceq(ty, "discrete") && nt > 0) { int k = (int)((c * nt) >> 16); if (k >= nt) k = nt - 1; r = tv[k]; }
        else if (ceq(ty, "linear")) { i64 sl = zahl_attr(fn, "slope", VG_EINS), ic = zahl_attr(fn, "intercept", 0); r = ((sl * c) >> 16) + ic; }
        else if (ceq(ty, "gamma")) { i64 am = zahl_attr(fn, "amplitude", VG_EINS), ex = zahl_attr(fn, "exponent", VG_EINS), of = zahl_attr(fn, "offset", 0); r = ((am * pot16(c, ex)) >> 16) + of; }
        if (r < 0) r = 0; if (r > 65536) r = 65536;
        lut[i] = (uint8_t)((r * 255 + 32768) >> 16);
    }
}
/* Unterbereich der Primitive (relativ zur Filterflaeche): x0,y0,x1,y1 */
static void prim_bereich(struct svk* S, struct fxst* T, struct dom_node* p, int rw, int rh, int* r) {
    r[0] = 0; r[1] = 0; r[2] = rw; r[3] = rh;
    const char* sx = attr(p, "x"); const char* sy = attr(p, "y"); const char* sw = attr(p, "width"); const char* sh = attr(p, "height");
    if (!sx && !sy && !sw && !sh) return;
    vgf x = T->rux, y = T->ruy, w = T->ruw, h = T->ruh, v;
    if (T->pobb) {
        if (sx) { v = vw_lesen(S, p, "x", "0", 1, 0); x = T->bx + vg_mul(v, T->bw); } if (sy) { v = vw_lesen(S, p, "y", "0", 1, 0); y = T->by + vg_mul(v, T->bh); }
        if (sw) { v = vw_lesen(S, p, "width", "0", 1, 0); w = vg_mul(v, T->bw); } if (sh) { v = vw_lesen(S, p, "height", "0", 1, 0); h = vg_mul(v, T->bh); }
    } else {
        if (sx && laenge(sx, 0, 16 * VG_EINS, &v)) x = v; if (sy && laenge(sy, 0, 16 * VG_EINS, &v)) y = v;
        if (sw && laenge(sw, 0, 16 * VG_EINS, &v)) w = v; if (sh && laenge(sh, 0, 16 * VG_EINS, &v)) h = v;
    }
    vgf xs[4] = { x, x + w, x, x + w }, ys[4] = { y, y, y + h, y + h }, mnx = 0, mny = 0, mxx = 0, mxy = 0;
    for (int i = 0; i < 4; i++) { vgf dx, dy; vg_punkt(T->M, xs[i], ys[i], &dx, &dy); if (i == 0) { mnx = mxx = dx; mny = mxy = dy; } else { if (dx < mnx) mnx = dx; if (dx > mxx) mxx = dx; if (dy < mny) mny = dy; if (dy > mxy) mxy = dy; } }
    int x0 = (int)((mnx + 32768) >> 16) - T->rx0, y0 = (int)((mny + 32768) >> 16) - T->ry0, x1 = (int)((mxx + 32768) >> 16) - T->rx0, y1 = (int)((mxy + 32768) >> 16) - T->ry0;
    if (sx) r[0] = x0 < 0 ? 0 : x0; if (sy) r[1] = y0 < 0 ? 0 : y0; if (sw) r[2] = x1 > rw ? rw : x1; if (sh) r[3] = y1 > rh ? rh : y1;
}
static uint32_t flood_farbe(struct svk* S, struct fxst* T, struct dom_node* p, const struct svp* sp, const char* cname, const char* oname, uint32_t vorgabe) {
    uint32_t c = vorgabe; const char* v;
    if ((v = prop(S, p, cname))) { uint32_t cc; if (farbe(S, v, sp->color, &cc)) c = cc; }
    if ((v = prop(S, p, oname))) c = mit_alpha(c, zahl_prop(v, VG_EINS));
    c = vormult_argb(c);
    return T->linear ? fx_farbe_linear(c) : c;
}
static int ist_prim(const char* t) { return t[0] == 'f' && t[1] == 'e' && strcmp(t, "fefunca") && strcmp(t, "fefuncr") && strcmp(t, "fefuncg") && strcmp(t, "fefuncb") && strcmp(t, "femergenode") && strcmp(t, "fedistantlight") && strcmp(t, "fepointlight") && strcmp(t, "fespotlight"); }
static void fx_sichern(struct fxst* T, struct fx* out, const char* res, const int* sub) {
    for (int i = 0; i < T->n; ) {                      /* unbenannte Zwischenergebnisse gehen weg */
        if (!T->name[i][0]) { fx_frei(T->e[i]); for (int j = i; j < T->n - 1; j++) { T->e[j] = T->e[j + 1]; memcpy(T->name[j], T->name[j + 1], 32); memcpy(T->sub[j], T->sub[j + 1], sizeof T->sub[j]); } T->n--; }
        else i++;
    }
    if (T->n >= FX_ERG) { fx_frei(T->e[0]); for (int j = 0; j < T->n - 1; j++) { T->e[j] = T->e[j + 1]; memcpy(T->name[j], T->name[j + 1], 32); memcpy(T->sub[j], T->sub[j + 1], sizeof T->sub[j]); } T->n--; }
    int k = T->n++; T->e[k] = out; T->name[k][0] = 0;
    if (res) { res = skipws(res); int l = 0; while (res[l] && !ws(res[l]) && l < 31) { T->name[k][l] = res[l]; l++; } T->name[k][l] = 0; }
    memcpy(T->sub[k], sub, 4 * sizeof(int));
}
static struct dom_node* kette_kinder_prim(struct svk* S, struct dom_node* g) {
    for (int i = 0; i < 8 && g; i++) {
        for (struct dom_node* k = g->erstes_kind; k; k = k->naechstes_geschwister) if (ist_el(k) && ist_prim(k->tag)) return g;
        const char* h = href_von(g); g = h ? verweis(S, h) : 0;
    }
    return 0;
}
/* Wendet den Filter auf die Ebene an; 0 = Fehler (Ebene bleibt unveraendert) */
static int filter_anwenden(struct svk* S, struct dom_node* fl, struct vg_flaeche* lf, const struct vg_matrix* M, int hat_bb, vgf bx, vgf by, vgf bw, vgf bh, const struct svp* sp) {
    if (S->tiefe_fx >= 3) return 0;
    const char* fu = kette_attr(S, fl, "filterUnits"); int obb = !(fu && ceq(fu, "userSpaceOnUse"));
    const char* pu = kette_attr(S, fl, "primitiveUnits"); int pobb = pu && ceq(pu, "objectBoundingBox");
    if ((obb || pobb) && !hat_bb) return 0;
    vgf x, y, w, h;
    if (obb) {
        x = vw_lesen(S, fl, "x", "-10%", 1, 0); y = vw_lesen(S, fl, "y", "-10%", 1, 0); w = vw_lesen(S, fl, "width", "120%", 1, 0); h = vw_lesen(S, fl, "height", "120%", 1, 0);
        x = bx + vg_mul(x, bw); y = by + vg_mul(y, bh); w = vg_mul(w, bw); h = vg_mul(h, bh);
    } else {
        x = vw_lesen(S, fl, "x", "-10%", 0, S->vw); y = vw_lesen(S, fl, "y", "-10%", 0, S->vh); w = vw_lesen(S, fl, "width", "120%", 0, S->vw); h = vw_lesen(S, fl, "height", "120%", 0, S->vh);
    }
    if (w <= 0 || h <= 0) { memset(lf->px, 0, (size_t)lf->w * lf->h * 4); return 1; }
    vgf xs[4] = { x, x + w, x, x + w }, ys[4] = { y, y, y + h, y + h }, mnx = 0, mny = 0, mxx = 0, mxy = 0;
    for (int i = 0; i < 4; i++) { vgf dx, dy; vg_punkt(M, xs[i], ys[i], &dx, &dy); if (i == 0) { mnx = mxx = dx; mny = mxy = dy; } else { if (dx < mnx) mnx = dx; if (dx > mxx) mxx = dx; if (dy < mny) mny = dy; if (dy > mxy) mxy = dy; } }
    int rx0 = (int)(mnx >> 16), ry0 = (int)(mny >> 16), rx1 = (int)((mxx + 65535) >> 16), ry1 = (int)((mxy + 65535) >> 16);
    if (rx0 < 0) rx0 = 0; if (ry0 < 0) ry0 = 0; if (rx1 > lf->w) rx1 = lf->w; if (ry1 > lf->h) ry1 = lf->h;
    int rw = rx1 - rx0, rh = ry1 - ry0;
    if (rw < 1 || rh < 1) { memset(lf->px, 0, (size_t)lf->w * lf->h * 4); return 1; }
    struct dom_node* pn = kette_kinder_prim(S, fl); if (!pn) return 0;
    struct fxst* T = (struct fxst*)kmalloc(sizeof *T); if (!T) return 0;
    memset(T, 0, sizeof *T);
    T->M = M; T->dsx = skala_von(M->a, M->b); T->dsy = skala_von(M->c, M->d); T->rx0 = rx0; T->ry0 = ry0;
    T->bx = bx; T->by = by; T->bw = bw; T->bh = bh; T->hat_bb = hat_bb; T->pobb = pobb; T->rux = x; T->ruy = y; T->ruw = w; T->ruh = h;
    { const char* ci = prop(S, fl, "color-interpolation-filters"); T->linear = !(ci && ceq(ci, "srgb")); }
    T->quelle = fx_neu(rw, rh); T->qalpha = fx_neu(rw, rh); T->leer = fx_neu(rw, rh);
    int ok = T->quelle && T->qalpha && T->leer;
    if (ok) {
        for (int j = 0; j < rh; j++) memcpy(T->quelle->p + (long)j * rw, lf->px + (long)(ry0 + j) * lf->w + rx0, (size_t)rw * 4);
        memcpy(T->qalpha->p, T->quelle->p, (size_t)rw * rh * 4); fx_decke(T->qalpha, 1);
        if (T->linear) fx_nach_linear(T->quelle);
        T->qsub[0] = 0; T->qsub[1] = 0; T->qsub[2] = rw; T->qsub[3] = rh;
    }
    struct fx* letzt = 0; S->tiefe_fx++;
    for (struct dom_node* p = pn->erstes_kind; ok && p; p = p->naechstes_geschwister) {
        if (!ist_el(p) || !ist_prim(p->tag)) continue;
        const int *s1 = 0, *s2 = 0; struct fx* a = fx_eingang(T, attr(p, "in"), letzt, &s1); struct fx* b = 0; const char* t = p->tag; struct fx* out = 0;
        struct svp pp = *sp; props_lesen(S, p, &pp);
        int psub[4]; prim_bereich(S, T, p, rw, rh, psub);
        if (!strcmp(t, "fegaussianblur")) {
            vgf sd[2] = { 0, 0 }; int k = 0; const char* v = attr(p, "stdDeviation"); if (v) k = zahlen(v, sd, 2);
            if (k == 1) sd[1] = sd[0];
            if (sd[0] < 0 || sd[1] < 0) { out = fx_neu(rw, rh); }
            else { out = fx_kopie(a); if (out) fx_weich(out, dev_x(T, sd[0]), dev_y(T, sd[1])); }
        } else if (!strcmp(t, "feoffset")) {
            vgf dx = zahl_attr(p, "dx", 0), dy = zahl_attr(p, "dy", 0); if (T->pobb) { dx = vg_mul(dx, bw); dy = vg_mul(dy, bh); }
            vgf ox = vg_mul(M->a, dx) + vg_mul(M->c, dy), oy = vg_mul(M->b, dx) + vg_mul(M->d, dy);
            out = fx_versatz(a, (int)((ox + 32768) >> 16), (int)((oy + 32768) >> 16));
        } else if (!strcmp(t, "feflood")) {
            out = fx_neu(rw, rh); if (out) fx_fuellen(out, flood_farbe(S, T, p, sp, "flood-color", "flood-opacity", 0xFF000000u));
        } else if (!strcmp(t, "fecolormatrix")) {
            const char* ty = attr(p, "type"); const char* vs = attr(p, "values"); vgf m[20] = { VG_EINS,0,0,0,0, 0,VG_EINS,0,0,0, 0,0,VG_EINS,0,0, 0,0,0,VG_EINS,0 }; vgf vv[20]; int nv = vs ? zahlen(vs, vv, 20) : 0;
            if (!ty || ceq(ty, "matrix")) { if (nv == 20) memcpy(m, vv, sizeof m); }
            else if (ceq(ty, "saturate")) {
                vgf s = nv >= 1 ? vv[0] : VG_EINS; if (!vs) s = VG_EINS;
                vgf is = VG_EINS - s;
                m[0] = vg_mul(13959, is) + s; m[1] = vg_mul(46858, is); m[2] = vg_mul(4719, is);
                m[5] = vg_mul(13959, is); m[6] = vg_mul(46858, is) + s; m[7] = vg_mul(4719, is);
                m[10] = vg_mul(13959, is); m[11] = vg_mul(46858, is); m[12] = vg_mul(4719, is) + s;
            } else if (ceq(ty, "huerotate")) {
                vgf ang = nv >= 1 ? vv[0] : 0; vgf rad = (vgf)(((i64)ang * PI16) / (180 << 16)), sn, cs; vg_sincos(rad, &sn, &cs);
                m[0] = 13959 + vg_mul(cs, 51577) - vg_mul(sn, 13959);
                m[1] = 46858 - vg_mul(cs, 46858) - vg_mul(sn, 46858);
                m[2] = 4719 - vg_mul(cs, 4719) + vg_mul(sn, 60817);
                m[5] = 13959 - vg_mul(cs, 13959) + vg_mul(sn, 9372);
                m[6] = 46858 + vg_mul(cs, 18678) + vg_mul(sn, 9175);
                m[7] = 4719 - vg_mul(cs, 4719) - vg_mul(sn, 18547);
                m[10] = 13959 - vg_mul(cs, 13959) - vg_mul(sn, 51577);
                m[11] = 46858 - vg_mul(cs, 46858) + vg_mul(sn, 46858);
                m[12] = 4719 + vg_mul(cs, 60817) + vg_mul(sn, 4719);
            } else if (ceq(ty, "luminancetoalpha")) {
                memset(m, 0, sizeof m); m[15] = 13930; m[16] = 46871; m[17] = 4732;
            }
            out = fx_kopie(a); if (out) fx_farbmatrix(out, m);
        } else if (!strcmp(t, "fecomponenttransfer")) {
            uint8_t lut[4][256]; struct dom_node *fr = 0, *fg = 0, *fb = 0, *fa = 0;
            for (struct dom_node* c = p->erstes_kind; c; c = c->naechstes_geschwister) if (ist_el(c)) { if (!strcmp(c->tag, "fefuncr")) fr = c; else if (!strcmp(c->tag, "fefuncg")) fg = c; else if (!strcmp(c->tag, "fefuncb")) fb = c; else if (!strcmp(c->tag, "fefunca")) fa = c; }
            fx_funk_lut(fr, lut[0]); fx_funk_lut(fg, lut[1]); fx_funk_lut(fb, lut[2]); fx_funk_lut(fa, lut[3]);
            out = fx_kopie(a); if (out) fx_uebertragung(out, (const uint8_t(*)[256])lut);
        } else if (!strcmp(t, "femerge")) {
            out = fx_neu(rw, rh);
            for (struct dom_node* c = p->erstes_kind; out && c; c = c->naechstes_geschwister) if (ist_el(c) && !strcmp(c->tag, "femergenode")) {
                const int* ss; struct fx* ein = fx_eingang(T, attr(c, "in"), letzt, &ss);
                struct fx* n2 = fx_komposit(ein, out, FXC_OVER, 0, 0, 0, 0); fx_frei(out); out = n2;
            }
        } else if (!strcmp(t, "feblend")) {
            b = fx_eingang(T, attr(p, "in2"), 0, &s2); const char* md = attr(p, "mode"); int mo = FXB_NORMAL;
            if (md) { if (ceq(md, "multiply")) mo = FXB_MULTIPLY; else if (ceq(md, "screen")) mo = FXB_SCREEN; else if (ceq(md, "darken")) mo = FXB_DARKEN; else if (ceq(md, "lighten")) mo = FXB_LIGHTEN; else if (ceq(md, "difference")) mo = FXB_DIFFERENCE; else if (ceq(md, "exclusion")) mo = FXB_EXCLUSION; else if (ceq(md, "overlay")) mo = FXB_OVERLAY; else if (ceq(md, "hard-light")) mo = FXB_HARDLIGHT; }
            out = fx_mischen(a, b, mo);
        } else if (!strcmp(t, "fecomposite")) {
            b = fx_eingang(T, attr(p, "in2"), 0, &s2); const char* op = attr(p, "operator"); int o = FXC_OVER;
            if (op) { if (ceq(op, "in")) o = FXC_IN; else if (ceq(op, "out")) o = FXC_OUT; else if (ceq(op, "atop")) o = FXC_ATOP; else if (ceq(op, "xor")) o = FXC_XOR; else if (ceq(op, "arithmetic")) o = FXC_ARITH; }
            out = fx_komposit(a, b, o, zahl_attr(p, "k1", 0), zahl_attr(p, "k2", 0), zahl_attr(p, "k3", 0), zahl_attr(p, "k4", 0));
        } else if (!strcmp(t, "femorphology")) {
            vgf rd[2] = { 0, 0 }; int k = 0; const char* v = attr(p, "radius"); if (v) k = zahlen(v, rd, 2); if (k == 1) rd[1] = rd[0];
            const char* op = attr(p, "operator");
            if (rd[0] < 0 || rd[1] < 0 || (rd[0] == 0 && rd[1] == 0)) out = fx_neu(rw, rh);
            else out = fx_morph(a, (int)((dev_x(T, rd[0]) + 32768) >> 16), (int)((dev_y(T, rd[1]) + 32768) >> 16), !(op && ceq(op, "erode")));
        } else if (!strcmp(t, "fetile")) {
            out = fx_neu(rw, rh); if (out) fx_kachel(out, a, s1[0], s1[1], s1[2] - s1[0], s1[3] - s1[1]);
        } else if (!strcmp(t, "fedisplacementmap")) {
            b = fx_eingang(T, attr(p, "in2"), 0, &s2);
            int xk = 3, yk = 3; const char* xs_ = attr(p, "xChannelSelector"); const char* ys_ = attr(p, "yChannelSelector");
            if (xs_) xk = xs_[0] == 'R' || xs_[0] == 'r' ? 0 : xs_[0] == 'G' || xs_[0] == 'g' ? 1 : xs_[0] == 'B' || xs_[0] == 'b' ? 2 : 3;
            if (ys_) yk = ys_[0] == 'R' || ys_[0] == 'r' ? 0 : ys_[0] == 'G' || ys_[0] == 'g' ? 1 : ys_[0] == 'B' || ys_[0] == 'b' ? 2 : 3;
            vgf sc = zahl_attr(p, "scale", 0);
            out = fx_verschieben(a, b, dev_x(T, sc), dev_y(T, sc), xk, yk);
        } else if (!strcmp(t, "feconvolvematrix")) {
            vgf od[2] = { 3 * VG_EINS, 3 * VG_EINS }; const char* v = attr(p, "order"); int k = v ? zahlen(v, od, 2) : 0; if (k == 1) od[1] = od[0];
            int ox = (int)(od[0] >> 16), oy = (int)(od[1] >> 16);
            vgf km[49]; const char* ks = attr(p, "kernelMatrix"); int nk = ks ? zahlen(ks, km, 49) : 0;
            if (ox < 1 || oy < 1 || ox > 7 || oy > 7 || nk != ox * oy) out = fx_neu(rw, rh);
            else {
                vgf dv = zahl_attr(p, "divisor", 0); if (dv == 0) { for (int i = 0; i < nk; i++) dv += km[i]; if (dv == 0) dv = VG_EINS; }
                int tx = (int)(zahl_attr(p, "targetX", (ox / 2) * VG_EINS) >> 16), ty = (int)(zahl_attr(p, "targetY", (oy / 2) * VG_EINS) >> 16);
                const char* em = attr(p, "edgeMode"); int rd2 = em && ceq(em, "wrap") ? 1 : em && ceq(em, "none") ? 2 : 0; const char* pa = attr(p, "preserveAlpha");
                out = fx_faltung(a, ox, oy, km, dv, zahl_attr(p, "bias", 0), tx, ty, rd2, pa && ceq(pa, "true"));
            }
        } else if (!strcmp(t, "feturbulence")) {
            vgf bf[2] = { 0, 0 }; const char* v = attr(p, "baseFrequency"); int k = v ? zahlen(v, bf, 2) : 0; if (k == 1) bf[1] = bf[0];
            const char* ty = attr(p, "type"); struct vg_matrix inv; out = fx_neu(rw, rh);
            if (out && vg_matrix_inv(&inv, M) && bf[0] >= 0 && bf[1] >= 0) {
                fx_turbulenz(out, &inv, rx0, ry0, bf[0], bf[1], (int)(zahl_attr(p, "numOctaves", VG_EINS) >> 16), (int)(zahl_attr(p, "seed", 0) >> 16), ty && ceq(ty, "fractalnoise"));
                if (T->linear) fx_nach_linear(out);
            }
        } else if (!strcmp(t, "fedropshadow")) {
            vgf sd[2] = { 2 * VG_EINS, 2 * VG_EINS }; int k = 0; const char* v = attr(p, "stdDeviation"); if (v) k = zahlen(v, sd, 2); if (k == 1) sd[1] = sd[0];
            vgf dx = zahl_attr(p, "dx", 2 * VG_EINS), dy = zahl_attr(p, "dy", 2 * VG_EINS); if (T->pobb) { dx = vg_mul(dx, bw); dy = vg_mul(dy, bh); }
            vgf ox = vg_mul(M->a, dx) + vg_mul(M->c, dy), oy = vg_mul(M->b, dx) + vg_mul(M->d, dy);
            struct fx* sh = fx_kopie(a);
            if (sh) {
                fx_decke(sh, 1); fx_weich(sh, dev_x(T, sd[0]), dev_y(T, sd[1]));
                struct fx* vs = fx_versatz(sh, (int)((ox + 32768) >> 16), (int)((oy + 32768) >> 16)); fx_frei(sh);
                if (vs) {
                    uint32_t fc = flood_farbe(S, T, p, sp, "flood-color", "flood-opacity", 0xFF000000u);
                    struct fx* fl2 = fx_neu(rw, rh); if (fl2) { fx_fuellen(fl2, fc); struct fx* col = fx_komposit(fl2, vs, FXC_IN, 0, 0, 0, 0); fx_frei(fl2); fx_frei(vs);
                        if (col) { out = fx_komposit(a, col, FXC_OVER, 0, 0, 0, 0); fx_frei(col); } } else fx_frei(vs);
                }
            }
        } else if (!strcmp(t, "fediffuselighting") || !strcmp(t, "fespecularlighting")) {
            int sp_ = t[2] == 's';
            struct fx_licht L; memset(&L, 0, sizeof L); struct dom_node* ln = 0;
            for (struct dom_node* c = p->erstes_kind; c; c = c->naechstes_geschwister) if (ist_el(c) && (!strcmp(c->tag, "fedistantlight") || !strcmp(c->tag, "fepointlight") || !strcmp(c->tag, "fespotlight"))) { ln = c; break; }
            if (ln) {
                vgf ss = zahl_attr(p, "surfaceScale", VG_EINS);
                if (!strcmp(ln->tag, "fedistantlight")) { L.art = 0; L.azim = (vgf)(((i64)zahl_attr(ln, "azimuth", 0) * PI16) / (180 << 16)); L.elev = (vgf)(((i64)zahl_attr(ln, "elevation", 0) * PI16) / (180 << 16)); }
                else {
                    L.art = strcmp(ln->tag, "fespotlight") ? 1 : 2;
                    vgf lx = zahl_attr(ln, "x", 0), ly = zahl_attr(ln, "y", 0), lz = zahl_attr(ln, "z", 0), dx, dy;
                    vg_punkt(M, lx, ly, &dx, &dy); L.x = dx - rx0 * VG_EINS; L.y = dy - ry0 * VG_EINS; L.z = vg_mul(lz, T->dsx);
                    if (L.art == 2) {
                        vgf px = zahl_attr(ln, "pointsAtX", 0), py = zahl_attr(ln, "pointsAtY", 0), pz = zahl_attr(ln, "pointsAtZ", 0); vg_punkt(M, px, py, &dx, &dy);
                        L.px = dx - rx0 * VG_EINS; L.py = dy - ry0 * VG_EINS; L.pz = vg_mul(pz, T->dsx); L.ex = zahl_attr(ln, "specularExponent", VG_EINS);
                        const char* lc_ = attr(ln, "limitingConeAngle"); if (lc_) { vgf ca; const char* q = lc_; if (zahl(&q, &ca)) { if (ca < 0) ca = -ca; vgf s_, c_; vg_sincos((vgf)(((i64)ca * PI16) / (180 << 16)), &s_, &c_); L.kegel = c_; } }
                    }
                }
                uint32_t lcol = 0xFFFFFFFFu; { const char* v = prop(S, p, "lighting-color"); uint32_t cc; if (v && farbe(S, v, sp->color, &cc)) lcol = cc; }
                if (T->linear) lcol = fx_farbe_linear(vormult_argb(lcol | 0xFF000000u)) | 0xFF000000u;
                vgf kd = sp_ ? zahl_attr(p, "specularConstant", VG_EINS) : zahl_attr(p, "diffuseConstant", VG_EINS);
                out = fx_beleuchtung(a, &L, sp_, vg_mul(ss, T->dsx), kd, zahl_attr(p, "specularExponent", VG_EINS), 0, 0, lcol);
            } else out = fx_neu(rw, rh);
        } else if (!strcmp(t, "feimage")) {
            /* href="#id": Element wie <use> zeichnen (Benutzerraum des Filters, bei x/y um diese verschoben); sonst Bild (data: oder extern) in den Primitivbereich */
            out = fx_neu(rw, rh);
            const char* hr = href_von(p);
            if (out && hr) {
                struct ebene eb; ebene_start(S, &eb);
                if (eb.lf) {
                    vg_ctx_matrix_setzen(eb.lc, M);
                    if (skipws(hr)[0] == '#') {
                        struct dom_node* el = verweis(S, hr);
                        if (el && !T->pobb) {
                            const char* ax = attr(p, "x"); const char* ay = attr(p, "y"); vgf tx = 0, ty = 0, vv;
                            if (ax && laenge(ax, 0, 16 * VG_EINS, &vv)) tx = vv; if (ay && laenge(ay, 0, 16 * VG_EINS, &vv)) ty = vv;
                            if (tx || ty) { struct vg_matrix tm; m_eins(&tm); tm.e = tx; tm.f = ty; vg_ctx_transform(eb.lc, &tm); }
                        }
                        if (el) knoten_zeichnen(S, el, &pp, 1);
                    } else {
                        g_fi_an = 1; g_fi_x = T->rux; g_fi_y = T->ruy; g_fi_w = T->ruw; g_fi_h = T->ruh;
                        bild_malen(S, p, &pp);
                        g_fi_an = 0;
                    }
                    S->c = eb.alt;
                    for (int j = 0; j < rh; j++) memcpy(out->p + (long)j * rw, eb.lf->px + (long)(ry0 + j) * eb.lf->w + rx0, (size_t)rw * 4);
                    if (T->linear) fx_nach_linear(out);
                    vg_ctx_frei(eb.lc); vg_flaeche_frei(eb.lf);
                }
            }
        } else { out = fx_kopie(a); }
        if (!out) { ok = 0; break; }
        if (psub[0] > 0 || psub[1] > 0 || psub[2] < rw || psub[3] < rh) fx_beschneiden(out, psub[0], psub[1], psub[2], psub[3]);
        fx_sichern(T, out, attr(p, "result"), psub); letzt = out;
    }
    S->tiefe_fx--;
    if (ok && letzt) {
        if (T->linear) fx_nach_srgb(letzt);
        memset(lf->px, 0, (size_t)lf->w * lf->h * 4);
        for (int j = 0; j < rh; j++) memcpy(lf->px + (long)(ry0 + j) * lf->w + rx0, letzt->p + (long)j * rw, (size_t)rw * 4);
    } else ok = 0;
    for (int i = 0; i < T->n; i++) fx_frei(T->e[i]);
    fx_frei(T->quelle); fx_frei(T->qalpha); fx_frei(T->leer); kfree(T);
    return ok;
}
static void ebene_ende(struct svk* S, struct ebene* e, vgf opa, struct dom_node* filt, struct dom_node* mask, const struct svp* sp, int tiefe) {
    if (!e->lf) return;
    S->c = e->alt;
    struct vg_matrix M = *vg_ctx_matrix(e->lc), id; m_eins(&id);
    if (filt || mask) {
        int x0, y0, x1, y1, hat = ebene_rahmen(e->lf, &x0, &y0, &x1, &y1);
        vgf bx = 0, by = 0, bw = 0, bh = 0; if (hat) hat = rahmen_benutzer(&M, x0, y0, x1, y1, &bx, &by, &bw, &bh);
        if (filt) filter_anwenden(S, filt, e->lf, &M, hat, bx, by, bw, bh, sp);
        if (mask) {
            if (filt) { hat = ebene_rahmen(e->lf, &x0, &y0, &x1, &y1); if (hat) hat = rahmen_benutzer(&M, x0, y0, x1, y1, &bx, &by, &bw, &bh); }
            maske_anwenden(S, mask, e->lf, &M, hat, bx, by, bw, bh, sp, tiefe);
        }
    }
    vg_ctx_save(S->c);
    vg_ctx_matrix_setzen(S->c, &id); vg_ctx_alpha(S->c, opa);
    vg_ctx_bild(S->c, e->lf->px, e->lf->w, e->lf->h, 1, 0, 0, e->lf->w << 16, e->lf->h << 16, 0, 0, e->lf->w << 16, e->lf->h << 16);
    vg_ctx_restore(S->c);
    vg_ctx_frei(e->lc); vg_flaeche_frei(e->lf);
}

/* ───────── SMIL-Animation (<animate>, <set>, <animateTransform>, <animateMotion>) ─────────
 * Zeit in ms seit Seitenbeginn des <svg> (svg_pixel). Unterstuetzt: begin (Versatz, id.begin/id.end +- Versatz; keine Ereignisse),
 * dur, end, repeatCount, repeatDur, fill=freeze, values/keyTimes/keySplines/calcMode, from/to/by, additive=sum, Farben, Zahlenlisten, Pfade gleicher Bauart,
 * animateMotion (path/mpath, rotate). */
static int ziffer(char c) { return c >= '0' && c <= '9'; }
/* Zeitangabe: 1 = ok (ms), 2 = indefinite, 0 = ungueltig */
static int zeit_wert(const char* v, i64* ms) {
    v = skipws(v);
    if (cneq(v, "indefinite", 10)) return 2;
    vgf x; const char* p = v; if (!zahl(&p, &x)) return 0;
    if (cneq(p, "ms", 2)) *ms = ((i64)x + 32768) >> 16;
    else if (cneq(p, "min", 3)) *ms = ((i64)x * 60000) >> 16;
    else if (p[0] == 'h' || p[0] == 'H') *ms = ((i64)x * 3600000) >> 16;
    else *ms = ((i64)x * 1000) >> 16;
    return 1;
}
struct stz { i64 b, dur, ad; };
static int sm_zeiten(struct svk* S, struct dom_node* a, i64 t, int tiefe, struct stz* z);
/* ── Ereignisse als Beginn/Ende: click, mousedown, mouseup, mouseover, mouseout (optional "id." davor, Versatz danach) ──
 * svg_ereignis() haelt Zeitpunkte je (Animation, Listeneintrag) fest; sm_ereignis() liest sie. Eintraege der end-Liste haben k >= 100. */
#define SV_REC 64
static struct svrec { struct dom_node* a; int k; i64 t[4]; int n; } g_rec[SV_REC];
static struct svrec* rec_suchen(struct dom_node* a, int k, int neu) {
    for (int i = 0; i < SV_REC; i++) if (g_rec[i].a == a && g_rec[i].k == k) return &g_rec[i];
    if (!neu) return 0;
    for (int i = 0; i < SV_REC; i++) if (!g_rec[i].a) { g_rec[i].a = a; g_rec[i].k = k; g_rec[i].n = 0; return &g_rec[i]; }
    return 0;
}
static void rec_hinzu(struct dom_node* a, int k, i64 t) {
    struct svrec* r = rec_suchen(a, k, 1); if (!r) return;
    if (r->n < 4) r->t[r->n++] = t; else { for (int i = 0; i < 3; i++) r->t[i] = r->t[i + 1]; r->t[3] = t; }
}
/* Ereigniswort im Eintrag ("id.click+2s" -> "click"); Laenge, 0 = kein bekanntes Ereignis */
static int ev_wort(const char* p, const char** w) {
    const char* d = strchr(p, '.'); const char* q = d ? d + 1 : p; *w = q;
    static const char* N[] = { "click", "mousedown", "mouseup", "mouseover", "mouseout", 0 };
    for (int i = 0; N[i]; i++) { int l = (int)strlen(N[i]); if (cneq(q, N[i], l) && !(q[l] >= 'a' && q[l] <= 'z') && !(q[l] >= 'A' && q[l] <= 'Z')) return l; }
    return 0;
}
static int sm_ereignis(struct svk* S, const char* p, i64 t, i64* out) {
    const char* w; int l = ev_wort(p, &w); if (!l) return 0;
    struct svrec* r = rec_suchen(S->sm_a, S->sm_k, 0); if (!r || !r->n) return 0;
    const char* q = skipws(w + l); i64 off = 0;
    if (*q == '+' || *q == '-') { int neg = *q == '-'; q = skipws(q + 1); i64 ms = 0; if (zeit_wert(q, &ms) == 1) off = neg ? -ms : ms; }
    int hat = 0; i64 best = 0;
    for (int i = 0; i < r->n; i++) {
        i64 v = r->t[i] + off;
        int besser = t >= (1 << 30) ? (!hat || v < best) : (v <= t && (!hat || v > best));
        if (besser) { best = v; hat = 1; }
    }
    if (!hat) return 0;
    *out = best; return 1;
}
/* Zeitpunkt eines Eintrags der begin-/end-Liste; 1 = ok */
static int sm_item(struct svk* S, const char* it, int il, i64 t, int tiefe, i64* out) {
    char b[80]; if (il > 79) il = 79; memcpy(b, it, (size_t)il); b[il] = 0;
    const char* p = skipws(b); if (!*p) return 0;
    if (ziffer(*p) || *p == '+' || *p == '-' || *p == '.') { i64 ms; if (zeit_wert(p, &ms) == 1) { *out = ms; return 1; } return 0; }
    /* Synchronisation: id.begin / id.end [+-Versatz] */
    const char* d = strchr(p, '.'); if (!d || tiefe > 3) return sm_ereignis(S, p, t, out);
    int idl = (int)(d - p); struct dom_node* o = finde_id(S->wurzel, p, idl); if (!o) return 0;
    const char* w = d + 1; int istende = cneq(w, "end", 3), istbeg = cneq(w, "begin", 5);
    if (!istende && !istbeg) return sm_ereignis(S, p, t, out);
    w += istende ? 3 : 5; w = skipws(w);
    i64 off = 0; if (*w == '+' || *w == '-') { int neg = *w == '-'; w = skipws(w + 1); i64 ms = 0; if (zeit_wert(w, &ms) == 1) off = neg ? -ms : ms; }
    struct stz oz; if (!sm_zeiten(S, o, 1 << 30, tiefe + 1, &oz)) return 0;     /* erster Durchlauf: Beginn aus der Liste, Ende = Beginn + aktive Dauer */
    if (istbeg) { *out = oz.b + off; return 1; }
    if (oz.ad < 0) return 0;
    *out = oz.b + oz.ad + off; return 1;
}
/* Beginn (spaetester Beginn <= t), einfache Dauer, aktive Dauer; 0 = (noch) nicht begonnen. Bei t = 1<<30: fruehester Beginn */
static int sm_zeiten(struct svk* S, struct dom_node* a, i64 t, int tiefe, struct stz* z) {
    const char* bg = attr(a, "begin"); if (!bg) bg = "0s";
    i64 best = -1; int hat = 0; const char* p = bg; int bk = 0;
    while (*p) {
        const char* e = p; while (*e && *e != ';') e++;
        i64 v; S->sm_a = a; S->sm_k = bk++; if (sm_item(S, p, (int)(e - p), t, tiefe, &v)) { int besser = t >= (1 << 30) ? (!hat || v < best) : (v <= t && (!hat || v > best)); if (besser) { best = v; hat = 1; } }
        p = *e ? e + 1 : e;
    }
    if (!hat || best < 0) return 0;
    i64 d = -1; { const char* dv = attr(a, "dur"); i64 ms; if (dv && zeit_wert(dv, &ms) == 1 && ms > 0) d = ms; }
    i64 ad = -1;
    if (d > 0) {
        const char* rc = attr(a, "repeatCount"); vgf cnt = VG_EINS; int inf = 0;
        if (rc) { if (cneq(skipws(rc), "indefinite", 10)) inf = 1; else { const char* q = rc; vgf x; if (zahl(&q, &x) && x > 0) cnt = x; } }
        ad = inf ? -1 : (d * cnt) >> 16;
        const char* rd = attr(a, "repeatDur"); i64 ms; if (rd && zeit_wert(rd, &ms) == 1 && (ad < 0 || ms < ad)) ad = ms;
    }
    const char* en = attr(a, "end");
    if (en && tiefe < 3) {
        const char* q = en; i64 emin = -1; int he = 0;
        int ek = 100;
        while (*q) { const char* e2 = q; while (*e2 && *e2 != ';') e2++; i64 v; S->sm_a = a; S->sm_k = ek++; if (sm_item(S, q, (int)(e2 - q), t, tiefe + 1, &v) && v > best && (!he || v < emin)) { emin = v; he = 1; } q = *e2 ? e2 + 1 : e2; }
        if (he && (ad < 0 || emin - best < ad)) ad = emin - best;
    }
    z->b = best; z->dur = d; z->ad = ad; return 1;
}
/* Phase: 0 = wirkungslos, 1 = wirkt (iter, frac Q16) */
static int sm_phase(const struct stz* z, i64 t, int freeze, i64* iter, vgf* frac) {
    i64 lt = t - z->b; int ende = 0;
    if (lt < 0) return 0;
    if (z->ad >= 0 && lt >= z->ad) { if (!freeze) return 0; lt = z->ad; ende = 1; }
    if (z->dur <= 0) { *iter = 0; *frac = ende ? VG_EINS : 0; return 1; }
    *iter = lt / z->dur; i64 rem = lt % z->dur;
    if (ende && rem == 0 && lt > 0) { *iter = lt / z->dur - 1; *frac = VG_EINS; }
    else *frac = (vgf)((rem << 16) / z->dur);
    return 1;
}
/* Zahl nach Text (16.16, max. 4 Nachkommastellen) */
static void kopie_str(char* o, const char* s, int max) { size_t l = strlen(s); if ((int)l >= max) l = (size_t)max - 1; memcpy(o, s, l); o[l] = 0; }
static int zahl_text(vgf v, char* o) {
    int n = 0; i64 x = v; if (x < 0) { o[n++] = '-'; x = -x; }
    i64 ip = x >> 16, fr = ((x & 0xFFFF) * 10000 + 32768) >> 16; if (fr >= 10000) { ip++; fr -= 10000; }
    char d[24]; int dl = 0; do { d[dl++] = (char)('0' + ip % 10); ip /= 10; } while (ip); while (dl) o[n++] = d[--dl];
    if (fr) { o[n++] = '.'; char f[4] = { (char)('0' + fr / 1000), (char)('0' + fr / 100 % 10), (char)('0' + fr / 10 % 10), (char)('0' + fr % 10) }; int fl = 4; while (fl > 1 && f[fl - 1] == '0') fl--; for (int i = 0; i < fl; i++) o[n++] = f[i]; }
    o[n] = 0; return n;
}
static int ist_zahlstart(const char* p) { return ziffer(*p) || ((*p == '-' || *p == '+' || *p == '.') && (ziffer(p[1]) || (p[0] != '.' && p[1] == '.' && ziffer(p[2])))); }
/* Zeichenweise mischen: Zahlen werden gemischt (mode 0: lerp, 1: Summe), der Rest muss gleich sein. 0 = Bauart verschieden */
static int str_misch(const char* a, const char* b, vgf t, int mode, char* o, int max) {
    int n = 0;
    while (*a && *b) {
        if (ist_zahlstart(a) && ist_zahlstart(b)) {
            vgf x, y; const char* qa = a; const char* qb = b;
            if (!zahl(&qa, &x) || !zahl(&qb, &y)) return 0;
            vgf r = mode ? x + y : x + (vgf)(((i64)(y - x) * t) >> 16);
            if (n + 24 >= max) return 0; n += zahl_text(r, o + n); a = qa; b = qb;
        } else { if (lc(*a) != lc(*b)) return 0; if (n + 1 >= max) return 0; o[n++] = *a; a++; b++; }
    }
    if (*a || *b) return 0;
    o[n] = 0; return 1;
}
static int farb_misch(struct svk* S, const char* a, const char* b, vgf t, char* o, int max) {
    uint32_t ca, cb; if (ist_zahlstart(skipws(a)) || ist_zahlstart(skipws(b))) return 0;
    if (!farbe(S, a, S->cur, &ca) || !farbe(S, b, S->cur, &cb)) return 0;
    int c[4]; for (int i = 0; i < 4; i++) { int sh = 24 - 8 * i; int x = (int)((ca >> sh) & 255), y = (int)((cb >> sh) & 255); c[i] = x + (int)(((i64)(y - x) * t) >> 16); if (c[i] < 0) c[i] = 0; if (c[i] > 255) c[i] = 255; }
    if (max < 40) return 0;
    if (c[0] == 255) { static const char* hx = "0123456789abcdef"; o[0] = '#'; for (int i = 0; i < 3; i++) { o[1 + 2 * i] = hx[c[i + 1] >> 4]; o[2 + 2 * i] = hx[c[i + 1] & 15]; } o[7] = 0; return 1; }
    int n = 0; memcpy(o, "rgba(", 5); n = 5;
    for (int i = 1; i < 4; i++) { n += zahl_text(c[i] * VG_EINS, o + n); o[n++] = ','; }
    n += zahl_text((vgf)(((i64)c[0] << 16) / 255), o + n); o[n++] = ')'; o[n] = 0; return 1;
}
static void wert_misch(struct svk* S, const char* a, const char* b, vgf t, int mode, char* o, int max) {
    if (mode == 0 && t <= 0) { kopie_str(o, a, max); return; }
    if (farb_misch(S, a, b, t, o, max) && mode == 0) return;
    if (str_misch(a, b, t, mode, o, max)) return;
    kopie_str(o, t < 32768 ? a : b, max);
}

/* Beschleunigung keySplines: y(x) der kubischen Bezierkurve (0,0) (x1,y1) (x2,y2) (1,1) */
static vgf spline_y(vgf x1, vgf y1, vgf x2, vgf y2, vgf x) {
    i64 lo = 0, hi = 65536, s = 32768;
    for (int i = 0; i < 18; i++) {
        s = (lo + hi) / 2; i64 u = 65536 - s;
        i64 bx = 3 * ((((u * u) >> 16) * s) >> 16) * x1 / 65536 + 3 * ((((s * s) >> 16) * u) >> 16) * x2 / 65536 + ((((s * s) >> 16) * s) >> 16);
        if (bx < x) lo = s; else hi = s;
    }
    s = (lo + hi) / 2; i64 u = 65536 - s;
    return (vgf)(3 * ((((u * u) >> 16) * s) >> 16) * y1 / 65536 + 3 * ((((s * s) >> 16) * u) >> 16) * y2 / 65536 + ((((s * s) >> 16) * s) >> 16));
}
/* Wert einer <animate>/<set>-Anweisung; 0 = keiner */
static int animate_wert(struct svk* S, struct dom_node* a, int ist_set, vgf frac, i64 iter, const char* base, char* out, int max) {
    if (ist_set) { const char* to = attr(a, "to"); if (!to) return 0; kopie_str(out, to, max); return 1; }
    char buf[1024], fb[300], tb[300]; const char* vs[24]; int nv = 0;
    const char* values = attr(a, "values");
    if (values) {
        size_t l = strlen(values); if (l > 1000) l = 1000; memcpy(buf, values, l); buf[l] = 0;
        char* p = buf;
        while (*p && nv < 24) { char* e = p; while (*e && *e != ';') e++; char sv = *e; *e = 0; char* t = (char*)skipws(p); char* te = t + strlen(t); while (te > t && ws(te[-1])) *--te = 0; if (*t || sv) vs[nv++] = t; if (!sv) break; p = e + 1; }
        if (nv > 1 && !*vs[nv - 1]) nv--;
    } else {
        const char* from = attr(a, "from"), *to = attr(a, "to"), *by = attr(a, "by");
        const char* f0 = from ? from : base; if (!f0) f0 = "";
        if (to) { kopie_str(fb, f0, sizeof fb); kopie_str(tb, to, sizeof tb); vs[0] = fb; vs[1] = tb; nv = 2; }
        else if (by) { kopie_str(fb, f0, sizeof fb); if (!str_misch(fb, by, 0, 1, tb, sizeof tb)) return 0; vs[0] = fb; vs[1] = tb; nv = 2; }
        else return 0;
    }
    if (nv == 0) return 0;
    if (nv == 1) { kopie_str(out, vs[0], max); return 1; }
    const char* cm = attr(a, "calcMode"); int diskret = cm && ceq(cm, "discrete"), spl = cm && ceq(cm, "spline");
    vgf kt[24]; int hk = 0;
    const char* kts = attr(a, "keyTimes");
    if (kts) { vgf tmp[24]; int k = 0; const char* q = kts; vgf x; while (k < 24 && zahl(&q, &x)) { tmp[k++] = x; while (*q == ';' || ws(*q)) q++; } if (k == nv && tmp[0] == 0) { memcpy(kt, tmp, sizeof(vgf) * (size_t)k); hk = 1; } }
    if (!hk) for (int i = 0; i < nv; i++) kt[i] = diskret ? (vgf)(((i64)i << 16) / nv) : (vgf)(((i64)i << 16) / (nv - 1));
    if (diskret) {
        int i = 0; for (int k = 0; k < nv; k++) if (kt[k] <= frac) i = k;
        if (frac >= VG_EINS) i = nv - 1;
        kopie_str(out, vs[i], max);
    } else if (frac >= VG_EINS || frac >= kt[nv - 1]) kopie_str(out, vs[nv - 1], max);
    else {
        int i = 0; for (int k = 0; k < nv - 1; k++) if (kt[k] <= frac) i = k;
        vgf d = kt[i + 1] - kt[i]; vgf lo = d > 0 ? (vgf)(((i64)(frac - kt[i]) << 16) / d) : 0;
        if (spl) {
            const char* ks = attr(a, "keySplines"); vgf q4[4]; int found = 0;
            if (ks) { const char* q = ks; for (int seg = 0; seg <= i; seg++) { int k = 0; vgf x; while (k < 4 && zahl(&q, &x)) { q4[k++] = x; } if (k < 4) break; while (*q == ';' || ws(*q)) q++; if (seg == i) found = 1; } }
            if (found) lo = spline_y(q4[0], q4[1], q4[2], q4[3], lo);
        }
        wert_misch(S, vs[i], vs[i + 1], lo, 0, out, max);
    }
    const char* ac = attr(a, "accumulate");
    if (ac && ceq(ac, "sum") && iter > 0) { for (int k = 0; k < iter && k < 64; k++) { char t2[300]; wert_misch(S, out, vs[nv - 1], 0, 1, t2, sizeof t2); kopie_str(out, t2, max); } }
    return 1;
}
/* Position/Richtung auf einem Linienzug */
static int pfad_punkt(const vgf* pt, const i64* cum, int n, i64 dist, vgf* ox, vgf* oy, vgf* ang) {
    if (n < 2) return 0;
    i64 total = cum[n - 1]; if (total <= 0) return 0;
    if (dist < 0) dist = 0; if (dist > total) dist = total;
    int j = 1; while (j < n - 1 && cum[j] < dist) j++;
    i64 seg = cum[j] - cum[j - 1]; i64 fr = seg > 0 ? ((dist - cum[j - 1]) << 16) / seg : 0;
    vgf x0 = pt[(j - 1) * 2], y0 = pt[(j - 1) * 2 + 1], x1 = pt[j * 2], y1 = pt[j * 2 + 1];
    *ox = x0 + (vgf)(((i64)(x1 - x0) * fr) >> 16); *oy = y0 + (vgf)(((i64)(y1 - y0) * fr) >> 16); *ang = vg_atan2(y1 - y0, x1 - x0);
    return 1;
}
static int motion_stueck(struct svk* S, struct dom_node* a, vgf frac, char* out, int max) {
    const char* d = attr(a, "path");
    if (!d) for (struct dom_node* k = a->erstes_kind; k; k = k->naechstes_geschwister) if (ist_el(k) && !strcmp(k->tag, "mpath")) { const char* h = href_von(k); struct dom_node* t = h ? verweis(S, h) : 0; if (t) d = attr(t, "d"); break; }
    if (!d) return 0;
    struct vg_pfad* P = vg_pfad_neu(); if (!P) return 0;
    vg_pfad_svg(P, d, 0);
    vgf* pt = (vgf*)kmalloc(sizeof(vgf) * 2 * 512); i64* cum = (i64*)kmalloc(sizeof(i64) * 512);
    int ok = 0;
    if (pt && cum) {
        int n = vg_pfad_linienzug(P, pt, 512);
        cum[0] = 0; for (int i = 1; i < n; i++) { i64 dx = pt[i * 2] - pt[(i - 1) * 2], dy = pt[i * 2 + 1] - pt[(i - 1) * 2 + 1]; cum[i] = cum[i - 1] + isqrt64(dx * dx + dy * dy); }
        vgf x, y, ang;
        if (n > 1 && pfad_punkt(pt, cum, n, (cum[n - 1] * frac) >> 16, &x, &y, &ang)) {
            int o = 0; memcpy(out, "translate(", 10); o = 10; o += zahl_text(x, out + o); out[o++] = ' '; o += zahl_text(y, out + o); out[o++] = ')';
            const char* ro = attr(a, "rotate");
            if (ro && (ceq(ro, "auto") || ceq(ro, "auto-reverse"))) { vgf dg = (vgf)(((i64)ang * 180 * 65536) / PI16); if (ceq(ro, "auto-reverse")) dg += 180 * VG_EINS; memcpy(out + o, " rotate(", 8); o += 8; o += zahl_text(dg, out + o); out[o++] = ')'; }
            else if (ro) { vgf dg; const char* q = ro; if (zahl(&q, &dg)) { memcpy(out + o, " rotate(", 8); o += 8; o += zahl_text(dg, out + o); out[o++] = ')'; } }
            out[o] = 0; ok = 1; (void)max;
        }
    }
    if (pt) kfree(pt); if (cum) kfree(cum); vg_pfad_frei(P);
    return ok;
}
/* Animierter Wert der Eigenschaft name am Element n; 1 = es gibt einen */
static int anim_suche(struct svk* S, struct dom_node* n, const char* name, char* out, int max) {
    int hat = 0; int tf = !strcmp(name, "transform");
    char cur[300], base[300]; int hatbase = -1;
    for (int i = 0; i < S->nanim; i++) {
        struct dom_node* a = S->anim[i].a; if (S->anim[i].ziel != n) continue;
        const char* tg = a->tag;
        int ist_set = !strcmp(tg, "set"), ist_at = !strcmp(tg, "animatetransform"), ist_am = !strcmp(tg, "animatemotion");
        if (ist_at || ist_am) { if (!tf) continue; }
        else { const char* an = attr(a, "attributeName"); if (!an || strcmp(skipws(an), name)) continue; }
        struct stz z; if (!sm_zeiten(S, a, S->zeit, 0, &z)) continue;
        const char* fl = attr(a, "fill"); i64 iter; vgf frac;
        if (!sm_phase(&z, S->zeit, fl && ceq(fl, "freeze"), &iter, &frac)) continue;
        if (hatbase < 0) { S->zeit_an = 0; hatbase = roh_suche(S, n, name, base, sizeof base); S->zeit_an = 1; if (!hatbase) base[0] = 0; }
        char val[300]; const char* ad = attr(a, "additive"); int summe = ad && ceq(ad, "sum");
        if (ist_am) { if (!motion_stueck(S, a, frac, val, sizeof val)) continue; summe = 1; }
        else if (ist_at) {
            char w[200]; const char* ty = attr(a, "type"); if (!ty) ty = "translate";
            if (!animate_wert(S, a, 0, frac, iter, "", w, sizeof w)) continue;
            int o = 0; const char* tn = ceq(ty, "rotate") ? "rotate" : ceq(ty, "scale") ? "scale" : ceq(ty, "skewx") ? "skewX" : ceq(ty, "skewy") ? "skewY" : "translate";
            o = (int)strlen(tn); memcpy(val, tn, (size_t)o); val[o++] = '('; size_t wl = strlen(w); if (o + wl > 280) continue; memcpy(val + o, w, wl); o += (int)wl; val[o++] = ')'; val[o] = 0;
        } else {
            if (!animate_wert(S, a, ist_set, frac, iter, hatbase ? base : 0, val, sizeof val)) continue;
        }
        if (tf) {
            if (summe) { const char* st = hat ? cur : (hatbase ? base : ""); size_t l1 = strlen(st), l2 = strlen(val); if (l1 + l2 + 2 > sizeof cur) continue; char t[300]; memcpy(t, st, l1); t[l1] = ' '; memcpy(t + l1 + 1, val, l2 + 1); memcpy(cur, t, l1 + l2 + 2); }
            else kopie_str(cur, val, sizeof cur);
        } else if (summe) { char t[300]; wert_misch(S, hat ? cur : (hatbase ? base : ""), val, 0, 1, t, sizeof t); kopie_str(cur, t, sizeof cur); }
        else kopie_str(cur, val, sizeof cur);
        hat = 1;
    }
    if (hat) kopie_str(out, cur, max);
    return hat;
}
static void anim_sammeln(struct svk* S, struct dom_node* n, int tiefe) {
    for (; n && S->nanim < SV_ANIM; n = n->naechstes_geschwister) {
        if (!ist_el(n)) continue;
        const char* t = n->tag;
        if (!strcmp(t, "animate") || !strcmp(t, "set") || !strcmp(t, "animatetransform") || !strcmp(t, "animatemotion")) {
            const char* h = href_von(n); struct dom_node* z = h ? verweis(S, h) : n->eltern;
            if (z) { S->anim[S->nanim].a = n; S->anim[S->nanim].ziel = z; S->nanim++; }
        }
        if (tiefe < 40) anim_sammeln(S, n->erstes_kind, tiefe + 1);
    }
}
static int hat_animation(struct dom_node* n) {
    for (; n; n = n->naechstes_geschwister) {
        if (!ist_el(n)) continue;
        const char* t = n->tag;
        if (!strcmp(t, "animate") || !strcmp(t, "set") || !strcmp(t, "animatetransform") || !strcmp(t, "animatemotion")) {
            const char* bg = attr(n, "begin"), *en = attr(n, "end"); const char* w;
            if ((bg && (ev_wort(skipws(bg), &w) || strstr(bg, ".click") || strstr(bg, "click") || strstr(bg, "mouse"))) || (en && (strstr(en, "click") || strstr(en, "mouse")))) g_ereignisse_da = 1;
            return 1;
        }
        if (n->erstes_kind && hat_animation(n->erstes_kind)) return 1;
    }
    return 0;
}

static void knoten_zeichnen(struct svk* S, struct dom_node* n, const struct svp* eltern, int tiefe) {
    if (tiefe > SV_TIEFE || --S->budget <= 0) return;
    const char* t = n->tag;
    if (!strcmp(t, "defs") || !strcmp(t, "clippath") || !strcmp(t, "mask") || !strcmp(t, "lineargradient") || !strcmp(t, "radialgradient") ||
        !strcmp(t, "pattern") || !strcmp(t, "style") || !strcmp(t, "title") || !strcmp(t, "desc") || !strcmp(t, "metadata") || !strcmp(t, "marker") ||
        !strcmp(t, "filter") || !strcmp(t, "symbol") || !strcmp(t, "script") || !strcmp(t, "foreignobject") || !strcmp(t, "stop")) return;
    int shape = !strcmp(t, "rect") || !strcmp(t, "circle") || !strcmp(t, "ellipse") || !strcmp(t, "line") || !strcmp(t, "polyline") || !strcmp(t, "polygon") || !strcmp(t, "path");
    int grp = !strcmp(t, "g") || !strcmp(t, "a") || !strcmp(t, "svg") || !strcmp(t, "switch");
    int isuse = !strcmp(t, "use"), istext = !strcmp(t, "text"), isimg = !strcmp(t, "image");
    if (!shape && !grp && !isuse && !istext && !isimg) return;
    const char* v = prop(S, n, "display"); if (v && ceq(v, "none")) return;
    struct svp sp = *eltern; props_lesen(S, n, &sp);
    vgf opa = VG_EINS; if ((v = prop(S, n, "opacity"))) opa = zahl_prop(v, VG_EINS);
    struct dom_node* clip = 0; if ((v = prop(S, n, "clip-path")) && cneq(skipws(v), "url(", 4)) clip = verweis(S, v);
    int sv_innen = S->innen; if (S->pick && n == S->pick) S->innen = 1;
    int zeichnen_ok = !S->pick || S->innen;
    vg_ctx_save(S->c);
    transform_anwenden(S, n);
    vgf svw = S->vw, svh = S->vh;
    if (clip && !strcmp(clip->tag, "clippath")) clip_anwenden(S, clip, &sp);
    /* Ebene bei Deckkraft < 1 fuer Gruppen und Formen mit Fuellung und Strich */
    struct dom_node* filt = 0; if ((v = prop(S, n, "filter")) && cneq(skipws(v), "url(", 4)) { filt = verweis(S, v); if (filt && strcmp(filt->tag, "filter")) filt = 0; }
    struct dom_node* mask = 0; if ((v = prop(S, n, "mask")) && cneq(skipws(v), "url(", 4)) { mask = verweis(S, v); if (mask && strcmp(mask->tag, "mask")) mask = 0; }
    int ebene = (opa < VG_EINS && (grp || isuse || istext || isimg || (shape && sp.fart && sp.sart && sp.sw > 0))) || filt || mask;
    struct ebene eb; eb.lf = 0; eb.lc = eb.alt = 0;
    if (ebene) ebene_start(S, &eb);
    if (ebene && !eb.lf) ebene = 0;
    if (opa < VG_EINS && !ebene) { sp.fo = vg_mul(sp.fo, opa); sp.so = vg_mul(sp.so, opa); }
    if (shape) {
        int off; struct vg_pfad* P = zeichnen_ok ? form_pfad(S, n, &sp, &off) : 0;
        if (P) { form_malen(S, P, &sp, off); if (sp.sichtbar) marker_alle(S, P, &sp); vg_pfad_frei(P); }
    } else if (isimg) { if (zeichnen_ok) bild_malen(S, n, &sp); }
    else if (istext) { if (zeichnen_ok) text_malen(S, n, &sp); }
    else if (isuse) {
        const char* h = href_von(n); struct dom_node* tg = h ? verweis(S, h) : 0;
        if (tg && tg != n && tiefe < SV_TIEFE) {
            vgf ux = 0, uy = 0; if ((v = prop(S, n, "x"))) laenge(v, S->vw, sp.fs, &ux); if ((v = prop(S, n, "y"))) laenge(v, S->vh, sp.fs, &uy);
            struct vg_matrix m; m_eins(&m); m.e = ux; m.f = uy; vg_ctx_transform(S->c, &m);
            if (!strcmp(tg->tag, "symbol") || !strcmp(tg->tag, "svg")) {
                vgf w = S->vw, h2 = S->vh; vgf vx = 0, vy = 0;
                if ((v = attr(n, "width"))) laenge(v, S->vw, sp.fs, &w); else if ((v = attr(tg, "width"))) laenge(v, S->vw, sp.fs, &w);
                if ((v = attr(n, "height"))) laenge(v, S->vh, sp.fs, &h2); else if ((v = attr(tg, "height"))) laenge(v, S->vh, sp.fs, &h2);
                vg_ctx_save(S->c);
                viewport(S, tg, vx, vy, w, h2, 0, 0, 0);
                struct svp ip = sp; props_lesen(S, tg, &ip);
                kinder_zeichnen(S, tg, &ip, tiefe);
                vg_ctx_restore(S->c);
            } else knoten_zeichnen(S, tg, &sp, tiefe + 1);
        }
    } else if (grp) {
        if (!strcmp(t, "svg") && tiefe > 0) {          /* verschachteltes <svg>: eigener Viewport, beschnitten */
            vgf x = 0, y = 0, w = S->vw, h = S->vh;
            if ((v = attr(n, "x"))) laenge(v, S->vw, sp.fs, &x);
            if ((v = attr(n, "y"))) laenge(v, S->vh, sp.fs, &y);
            if ((v = attr(n, "width"))) laenge(v, S->vw, sp.fs, &w);
            if ((v = attr(n, "height"))) laenge(v, S->vh, sp.fs, &h);
            vg_ctx_pfad_neu(S->c); vg_pfad_rect(vg_ctx_pfad(S->c), x, y, w, h, vg_ctx_matrix(S->c)); vg_ctx_clip(S->c, vg_ctx_pfad(S->c), 0, VG_NONZERO); vg_ctx_pfad_neu(S->c);
            viewport(S, n, x, y, w, h, 0, 0, 0);
        }
        if (!strcmp(t, "switch")) {
            for (struct dom_node* k = n->erstes_kind; k; k = k->naechstes_geschwister) if (ist_el(k)) {
                const char* sl = attr(k, "systemLanguage"); if (sl && !cneq(sl, "en", 2) && !cneq(sl, "de", 2)) continue;
                if (attr(k, "requiredExtensions")) continue;
                knoten_zeichnen(S, k, &sp, tiefe + 1); break;
            }
        } else kinder_zeichnen(S, n, &sp, tiefe);
    }
    if (ebene) ebene_ende(S, &eb, ebene && opa < VG_EINS ? opa : VG_EINS, filt, mask, &sp, tiefe);
    S->vw = svw; S->vh = svh;
    vg_ctx_restore(S->c);
    S->innen = sv_innen;
}

/* ───────── Wurzel ───────── */
static void svk_frei(struct svk* S) { for (int i = 0; i < S->nregeln; i++) css_sel_frei(S->regeln[i].cs); if (S->regeln) kfree(S->regeln); }
/* Zeichnet das <svg> in f. als_bild: Standalone-Bild (ohne viewBox wird die Eigengroesse auf die Flaeche skaliert) */
static int svg_zeichnen(struct dom_node* sv, struct vg_flaeche* f, uint32_t cur, int als_bild, vgf nat_w, vgf nat_h, uint32_t zeit) {
    struct svk S; memset(&S, 0, sizeof S); S.zeit = zeit; S.pick = g_pick;
    S.f = f; S.wurzel = sv; S.budget = SV_KNOTEN; S.cur = cur;
    S.c = vg_ctx_neu(f); if (!S.c) return 0;
    S.regeln = (struct sregel*)kmalloc(sizeof(struct sregel) * SV_REGELN);
    if (S.regeln) css_sammeln(&S, sv->erstes_kind);
    anim_sammeln(&S, sv->erstes_kind, 0); S.zeit_an = S.nanim > 0;
    S.vw = f->w * VG_EINS; S.vh = f->h * VG_EINS;
    struct svp sp; svp_grund(&sp, cur);
    if (!als_bild && g_html_schrift.px > 0) { sp.fs = g_html_schrift.px * VG_EINS; sp.fett = g_html_schrift.fett; sp.kursiv = g_html_schrift.kursiv; if (txt_ist_mono(g_html_schrift.mono)) strcpy(sp.fam, "monospace"); else if (g_html_schrift.mono >= 2 && wf_familie_name(g_html_schrift.mono)) { const char* fn = wf_familie_name(g_html_schrift.mono); int k = 0; while (fn[k] && k < (int)sizeof sp.fam - 1) { sp.fam[k] = fn[k]; k++; } sp.fam[k] = 0; } }
    vg_ctx_save(S.c);
    viewport(&S, sv, 0, 0, f->w * VG_EINS, f->h * VG_EINS, als_bild, nat_w, nat_h);
    props_lesen(&S, sv, &sp);
    kinder_zeichnen(&S, sv, &sp, 0);
    vg_ctx_restore(S.c);
    vg_ctx_frei(S.c);
    svk_frei(&S);
    for (int i = 0; i < S.ncss; i++) kfree(S.css[i]);
    return 1;
}

/* ───────── Eigengroesse ───────── */
static void eigengroesse(struct dom_node* sv, vgf* w, vgf* h) {
    vgf ww = 0, hh = 0, v[4]; int k = 0; const char* a; int pw = 0, ph = 0;
    if ((a = attr(sv, "width"))) { if (!laenge2(a, 0, 16 * VG_EINS, &ww, &pw) || pw) ww = 0; }
    if ((a = attr(sv, "height"))) { if (!laenge2(a, 0, 16 * VG_EINS, &hh, &ph) || ph) hh = 0; }
    if ((a = attr(sv, "viewBox"))) { const char* p = a; while (k < 4 && zahl(&p, &v[k])) k++; }
    if (k == 4 && v[2] > 0 && v[3] > 0) {
        if (ww > 0 && hh <= 0) hh = (vgf)(((i64)ww * v[3]) / v[2]);
        else if (hh > 0 && ww <= 0) ww = (vgf)(((i64)hh * v[2]) / v[3]);
        else if (ww <= 0 && hh <= 0) { ww = v[2]; hh = v[3]; }
    }
    if (ww <= 0) ww = 300 * VG_EINS; if (hh <= 0) hh = 150 * VG_EINS;
    *w = ww; *h = hh;
}
static struct dom_node* svg_finden(struct dom_node* n) {
    for (; n; n = n->naechstes_geschwister) {
        if (!ist_el(n)) continue;
        if (!strcmp(n->tag, "svg")) return n;
        struct dom_node* r = svg_finden(n->erstes_kind); if (r) return r;
    }
    return 0;
}

/* ───────── Erkennen, Bild ───────── */
int svg_erkennen(const uint8_t* d, uint32_t n) {
    uint32_t i = 0;
    if (n >= 3 && d[0] == 0xEF && d[1] == 0xBB && d[2] == 0xBF) i = 3;
    while (i < n && ws((char)d[i])) i++;
    if (i >= n || d[i] != '<') return 0;
    uint32_t lim = n < i + 2048 ? n : i + 2048;
    for (uint32_t j = i; j + 4 <= lim; j++) if (d[j] == '<' && lc((char)d[j + 1]) == 's' && lc((char)d[j + 2]) == 'v' && lc((char)d[j + 3]) == 'g' && (j + 4 == lim || ws((char)d[j + 4]) || d[j + 4] == '>' || d[j + 4] == '/')) return 1;
    return 0;
}
struct browser_bild* svg_bild(const uint8_t* daten, uint32_t n, int zw, int zh, int max_w, const char** fehler) {
    static const char* leer; if (!fehler) fehler = &leer; *fehler = 0;
    if (n > (4u << 20)) { *fehler = "SVG zu gross"; return 0; }
    char* txt = (char*)kmalloc(n + 1); if (!txt) { *fehler = "Zu wenig Speicher"; return 0; }
    memcpy(txt, daten, n); txt[n] = 0;
    struct dom_node* doc = html_dokument_parsen(txt); kfree(txt);
    struct dom_node* sv = doc ? svg_finden(doc->erstes_kind ? doc->erstes_kind : doc) : 0;
    if (doc && !sv) sv = svg_finden(doc);
    if (!sv) { if (doc) html_baum_freigeben(doc); *fehler = "Kein SVG-Dokument"; return 0; }
    vgf nw, nh; eigengroesse(sv, &nw, &nh);
    int cw = (int)((nw + 32768) >> 16), ch = (int)((nh + 32768) >> 16); if (cw < 1) cw = 1; if (ch < 1) ch = 1;
    int dw = cw, dh = ch;
    if (zw > 0 && zh > 0) { dw = zw; dh = zh; }
    else if (zw > 0) { dw = zw; dh = (int)(((i64)ch * zw + cw / 2) / cw); }
    else if (zh > 0) { dh = zh; dw = (int)(((i64)cw * zh + ch / 2) / ch); }
    if (max_w > 0 && dw > max_w) { dh = (int)((i64)dh * max_w / dw); dw = max_w; }
    if (dw < 1) dw = 1; if (dh < 1) dh = 1; if (dw > 4096) dw = 4096; if (dh > 8192) dh = 8192;
    struct vg_flaeche* f = vg_flaeche_neu(dw, dh);
    struct browser_bild* b = (struct browser_bild*)kmalloc(sizeof *b);
    uint64_t seiten = 0; uint32_t* aus = b ? (uint32_t*)browserbild_puffer((uint64_t)dw * dh * 4, &seiten) : 0;
    if (!f || !b || !aus) { if (f) vg_flaeche_frei(f); if (b) kfree(b); if (aus) browserbild_puffer_frei(aus, seiten); html_baum_freigeben(doc); *fehler = "Zu wenig Speicher fuer das Bild"; return 0; }
    svg_zeichnen(sv, f, 0xFF000000u, 1, nw, nh, 0);
    for (long i = 0; i < (long)dw * dh; i++) {
        uint32_t c = f->px[i], a = c >> 24, ia = 255 - a;
        uint32_t r = ((c >> 16) & 255) + ia, g = ((c >> 8) & 255) + ia, bl = (c & 255) + ia;
        if (r > 255) r = 255; if (g > 255) g = 255; if (bl > 255) bl = 255;
        aus[i] = (r << 16) | (g << 8) | bl;
    }
    vg_flaeche_frei(f); html_baum_freigeben(doc);
    b->w = dw; b->h = dh; b->px = aus; b->seiten = seiten;
    return b;
}

/* ───────── Inline-<svg> ───────── */
struct svg_cache { struct vg_flaeche* f; uint32_t key; uint64_t t0, t_letzt; int animiert; uint32_t farbe; };
extern uint64_t timer_get_ticks(void);
static uint32_t svg_zeit_test = 0xFFFFFFFFu;
void svg_zeit_setzen(uint32_t ms) { svg_zeit_test = ms; }
#define SV_AKT 16
static struct dom_node* g_svg_akt[SV_AKT]; static int g_svg_nakt;
static void svg_akt_weg(struct dom_node* n) { for (int i = 0; i < g_svg_nakt; i++) if (g_svg_akt[i] == n) { g_svg_akt[i] = g_svg_akt[--g_svg_nakt]; return; } }
static void svg_akt_ein(struct dom_node* n) { for (int i = 0; i < g_svg_nakt; i++) if (g_svg_akt[i] == n) return; if (g_svg_nakt < SV_AKT) g_svg_akt[g_svg_nakt++] = n; }
/* Hauptschleife: 1 = ein sichtbares animiertes SVG braucht ein neues Bild (hoechstens alle 50 ms) */
int svg_animierte(struct dom_node** out, int max) {
    uint64_t jetzt = timer_get_ticks() * 10ULL; int k = 0;
    for (int i = 0; i < g_svg_nakt; i++) { struct svg_cache* c = (struct svg_cache*)g_svg_akt[i]->svgz; if (c && jetzt - c->t_letzt < 400) { if (k >= max) return -1; out[k++] = g_svg_akt[i]; } }
    return k;
}
int svg_animiert(void) {
    uint64_t jetzt = timer_get_ticks() * 10ULL;
    for (int i = 0; i < g_svg_nakt; i++) { struct svg_cache* c = (struct svg_cache*)g_svg_akt[i]->svgz; if (c && jetzt - c->t_letzt < 400) return 1; }
    return 0;
}
static uint32_t hash_baum(struct dom_node* n, uint32_t h) {
    for (; n; n = n->naechstes_geschwister) {
        if (n->typ == DOM_TEXT && n->text) { for (const char* p = n->text; *p; p++) h = (h ^ (uint8_t)*p) * 16777619u; continue; }
        if (!ist_el(n)) continue;
        for (const char* p = n->tag; *p; p++) h = (h ^ (uint8_t)*p) * 16777619u;
        for (struct dom_attribut* a = n->attribute; a; a = a->naechstes) {
            for (const char* p = a->name; p && *p; p++) h = (h ^ (uint8_t)*p) * 16777619u;
            h = (h ^ '=') * 16777619u;
            for (const char* p = a->wert; p && *p; p++) h = (h ^ (uint8_t)*p) * 16777619u;
        }
        if (n->svgcss) for (const char* p = n->svgcss; *p; p++) h = (h ^ (uint8_t)*p) * 16777619u;
        if (!strcmp(n->tag, "image")) h = (h ^ (uint32_t)(uintptr_t)n->bild) * 16777619u;
        h = hash_baum(n->erstes_kind, h * 31u + 7u);
    }
    return h;
}
const uint32_t* svg_pixel(struct dom_node* sv, int w, int h, uint32_t farbe, int* sw, int* sh) {
    if (w < 1 || h < 1 || (unsigned long)w * (unsigned long)h > VG_MAX_PIXEL) return 0;
    uint32_t key = hash_baum(sv, 2166136261u);
    key = (key ^ (uint32_t)w) * 16777619u; key = (key ^ (uint32_t)h) * 16777619u; key = (key ^ farbe) * 16777619u;
    key = (key ^ (uint32_t)(sv->stil.font_px | (sv->stil.weight >= 600 ? 0x10000 : 0) | (sv->stil.italic ? 0x20000 : 0) | (sv->stil.mono ? 0x40000 : 0))) * 16777619u;
    struct svg_cache* c = (struct svg_cache*)sv->svgz;
    if (!c) { c = (struct svg_cache*)kmalloc(sizeof *c); if (!c) return 0; memset(c, 0, sizeof *c); sv->svgz = c; c->t0 = timer_get_ticks() * 10ULL; c->animiert = -1; }
    uint64_t jetzt = timer_get_ticks() * 10ULL; c->t_letzt = jetzt; c->farbe = farbe;
    if (c->animiert < 0) c->animiert = hat_animation(sv->erstes_kind);
    uint32_t zeit = 0;
    if (c->animiert) { zeit = svg_zeit_test != 0xFFFFFFFFu ? svg_zeit_test : (uint32_t)(jetzt - c->t0); key = (key ^ (zeit / 40u)) * 16777619u; svg_akt_ein(sv); }
    if (c->f && c->key == key) { *sw = c->f->w; *sh = c->f->h; return c->f->px; }
    if (c->f) { vg_flaeche_frei(c->f); c->f = 0; }
    c->f = vg_flaeche_neu(w, h); if (!c->f) return 0;
    g_html_schrift.px = sv->stil.font_px; g_html_schrift.fett = sv->stil.weight >= 600; g_html_schrift.kursiv = sv->stil.italic; g_html_schrift.mono = sv->stil.mono;
    svg_zeichnen(sv, c->f, farbe, 0, 0, 0, (zeit / 40u) * 40u);
    g_html_schrift.px = 0;
    c->key = key;
    *sw = w; *sh = h; return c->f->px;
}

/* ───────── Ereignisse fuer SMIL (begin/end="click" usw.) ───────── */
int svg_ereignisse_da(void) { return g_ereignisse_da; }
struct evq { struct dom_node *anim, *basis; int k; int wort; };       /* wort: 0 click 1 mousedown 2 mouseup 3 mouseover 4 mouseout */
#define EVQ_MAX 48
static int ev_nummer(const char* w, int l) { static const char* N[] = { "click", "mousedown", "mouseup", "mouseover", "mouseout" }; for (int i = 0; i < 5; i++) if ((int)strlen(N[i]) == l && cneq(w, N[i], l)) return i; return -1; }
static void ev_sammeln(struct svk* S, struct dom_node* n, struct evq* q, int* nq) {
    for (; n; n = n->naechstes_geschwister) {
        if (!ist_el(n)) continue;
        const char* t = n->tag;
        if (!strcmp(t, "animate") || !strcmp(t, "set") || !strcmp(t, "animatetransform") || !strcmp(t, "animatemotion")) {
            for (int liste = 0; liste < 2; liste++) {
                const char* l = attr(n, liste ? "end" : "begin"); if (!l) continue;
                int idx = liste ? 100 : 0; const char* p = l;
                while (*p) {
                    const char* e = p; while (*e && *e != ';') e++;
                    char b[80]; int il = (int)(e - p); if (il > 79) il = 79; memcpy(b, p, (size_t)il); b[il] = 0;
                    const char* it = skipws(b); const char* w;
                    int wl = ev_wort(it, &w);
                    if (wl && *nq < EVQ_MAX) {
                        struct dom_node* basis = 0; const char* d = strchr(it, '.');
                        if (d) basis = finde_id(S->wurzel, it, (int)(d - it));
                        else { const char* h = href_von(n); basis = h ? verweis(S, h) : 0; if (!basis) basis = n->eltern; }
                        if (basis) { q[*nq].anim = n; q[*nq].basis = basis; q[*nq].k = idx; q[*nq].wort = ev_nummer(w, wl); (*nq)++; }
                    }
                    idx++; p = *e ? e + 1 : e;
                }
            }
        }
        if (n->erstes_kind) ev_sammeln(S, n->erstes_kind, q, nq);
    }
}
static int pick_treffer(struct dom_node* sv, struct svg_cache* c, struct dom_node* basis, int px, int py, uint32_t zeit) {
    if (px < 0 || py < 0 || px >= c->f->w || py >= c->f->h) return 0;
    struct vg_flaeche* f = vg_flaeche_neu(c->f->w, c->f->h); if (!f) return 0;
    g_pick = basis; svg_zeichnen(sv, f, c->farbe, 0, 0, 0, zeit); g_pick = 0;
    int r = (f->px[(long)py * f->w + px] >> 24) != 0;
    vg_flaeche_frei(f); return r;
}
static struct { struct dom_node* b; int in; } g_hov[24];
/* ev: "click", "mousedown", "mouseup" oder "mousemove" (erzeugt mouseover/mouseout aus dem Wechsel). px,py in Pixeln der <svg>-Box; ausserhalb (<0) = Zeiger verlassen.
 * Rueckgabe 1, wenn eine Animation ausgeloest wurde (Seite neu zeichnen). */
int svg_ereignis(struct dom_node* sv, const char* ev, int px, int py) {
    struct svg_cache* c = (struct svg_cache*)sv->svgz; if (!c || !c->f || !c->animiert) return 0;
    uint32_t zeit = svg_zeit_test != 0xFFFFFFFFu ? svg_zeit_test : (uint32_t)(timer_get_ticks() * 10ULL - c->t0);
    struct svk S; memset(&S, 0, sizeof S); S.wurzel = sv;
    struct evq q[EVQ_MAX]; int nq = 0;
    ev_sammeln(&S, sv->erstes_kind, q, &nq);
    if (!nq) return 0;
    int mm = !strcmp(ev, "mousemove");
    int gew = mm ? -1 : ev_nummer(ev, (int)strlen(ev));
    if (!mm && gew < 0) return 0;
    struct dom_node* bs[EVQ_MAX]; int bt[EVQ_MAX]; int nb = 0; int geaendert = 0;
    for (int i = 0; i < nq; i++) {
        int w = q[i].wort;
        if (mm ? !(w == 3 || w == 4) : w != gew) continue;
        int j = 0; while (j < nb && bs[j] != q[i].basis) j++;
        if (j == nb) { bs[nb] = q[i].basis; bt[nb] = pick_treffer(sv, c, q[i].basis, px, py, (zeit / 40u) * 40u); nb++; }
        int treffer = bt[j];
        if (mm) {
            int was = 0; for (int h = 0; h < 24; h++) if (g_hov[h].b == q[i].basis) was = g_hov[h].in;
            if (w == 3 && treffer && !was) { rec_hinzu(q[i].anim, q[i].k, zeit); geaendert = 1; }
            if (w == 4 && !treffer && was) { rec_hinzu(q[i].anim, q[i].k, zeit); geaendert = 1; }
        } else if (treffer) { rec_hinzu(q[i].anim, q[i].k, zeit); geaendert = 1; }
    }
    if (mm) for (int j = 0; j < nb; j++) {
        int h = 0; while (h < 24 && g_hov[h].b != bs[j]) h++;
        if (h == 24) { h = 0; while (h < 24 && g_hov[h].b) h++; if (h == 24) continue; g_hov[h].b = bs[j]; }
        g_hov[h].in = bt[j];
    }
    if (geaendert) c->key = 0;
    return geaendert;
}
static struct dom_node* g_ev_svg;      /* <svg> unter dem Zeiger beim letzten Aufruf von svg_zeiger */
int svg_zeiger(struct dom_node* sv, int px, int py) {
    int r = 0;
    if (g_ev_svg && g_ev_svg != sv) r = svg_ereignis(g_ev_svg, "mousemove", -100000, -100000);
    g_ev_svg = (sv && sv->svgz) ? sv : 0;
    if (g_ev_svg) r |= svg_ereignis(g_ev_svg, "mousemove", px, py);
    return r;
}
void svg_knoten_frei(struct dom_node* n) {
    if (g_ev_svg == n) g_ev_svg = 0;
    memset(g_rec, 0, sizeof g_rec); memset(g_hov, 0, sizeof g_hov);
    svg_akt_weg(n);
    struct svg_cache* c = (struct svg_cache*)n->svgz; if (!c) return;
    if (c->f) vg_flaeche_frei(c->f);
    kfree(c); n->svgz = 0;
}
