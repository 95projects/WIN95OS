/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
#pragma GCC optimize("O2")
/*
 * CSS: Stylesheet-Parser, Selektoren, Kaskade. Siehe css.h.
 *
 * Aufbau eines Stylesheets: alle Regeln, Selektoren und Werte liegen in einem Speicherbereich (Arena), der
 * mit dem Stylesheet freigegeben wird. Die Selektoren hängen nach ihrem rechtesten Teil (ID, erste Klasse,
 * Tag, sonst "alle") in Hash-Tabellen; ein Element prüft so nur die Selektoren, die überhaupt passen können.
 */
#include "css.h"
#include "cssint.h"
#include "heap.h"
#include "string.h"
#include "formular.h"
#include "validierung.h"
#include "hoeflich.h"

extern const char css_ua_text[];

/* ─── Arena ─── */
struct ablk { struct ablk* next; int used, cap; };

static void* ar_alloc(struct ablk** head, int n) {
    n = (n + 7) & ~7;
    struct ablk* b = *head;
    if (!b || b->used + n > b->cap) {
        int gross = n > 8192;
        int cap = gross ? n : 32768 - (int)sizeof(struct ablk);
        struct ablk* nb = (struct ablk*)kmalloc(sizeof *nb + (size_t)cap);
        if (!nb) return 0;
        nb->cap = cap;
        if (gross) {
            nb->used = n;
            if (b) { nb->next = b->next; b->next = nb; } else { nb->next = 0; *head = nb; }
            return (char*)(nb + 1);
        }
        nb->used = 0; nb->next = b; *head = nb; b = nb;
    }
    void* p = (char*)(b + 1) + b->used;
    b->used += n;
    return p;
}

static void ar_frei(struct ablk** head) {
    struct ablk* b = *head;
    while (b) { struct ablk* n = b->next; kfree(b); b = n; }
    *head = 0;
}

static const char* ar_dup(struct ablk** h, const char* s, int len) {
    char* d = (char*)ar_alloc(h, len + 1);
    if (!d) return "";
    memcpy(d, s, (size_t)len);
    d[len] = 0;
    return d;
}

/* ─── Datenstrukturen ─── */
struct decl {
    uint16_t prop;
    uint8_t imp, hasvar, svg;         /* svg: auch fuer SVG-Elemente merken (svgcss) */
    const char* val; int vlen;
    const char* name; int nlen;       /* nur eigene Variablen (--x) */
};

struct rule { const struct decl* d; int nd; uint16_t layer; };   /* layer 0 = ohne @layer */

/* @container-Bedingung (verkettet bei Verschachtelung) */
struct cq { const char* q; int ql; uint32_t name; struct cq* parent; };

struct media { const char* q; int ql; struct media* parent; struct media* next; int8_t val; };

enum { CT_ID = 1, CT_CLASS, CT_ATTR, CT_PSEUDO, CT_NOT, CT_IS, CT_HAS, CT_NEVER };
enum {
    PC_FIRST_CHILD = 1, PC_LAST_CHILD, PC_ONLY_CHILD, PC_NTH_CHILD, PC_NTH_LAST_CHILD,
    PC_FIRST_OF_TYPE, PC_LAST_OF_TYPE, PC_ONLY_OF_TYPE, PC_NTH_OF_TYPE, PC_NTH_LAST_OF_TYPE,
    PC_EMPTY, PC_ROOT, PC_LINK, PC_CHECKED, PC_DISABLED, PC_ENABLED, PC_REQUIRED, PC_OPTIONAL,
    PC_PLACEHOLDER, PC_ALWAYS, PC_NEVER, PC_READ_WRITE, PC_READ_ONLY,
    PC_HOST, PC_HOST_FN, PC_HOST_CTX, PC_SLOTTED,
    PC_HOVER, PC_ACTIVE, PC_FOCUS, PC_FOCUS_WITHIN, PC_FOCUS_VISIBLE,
    PC_VISITED, PC_UNVISITED,
    PC_POPOVER, PC_MODAL, PC_FULLSCREEN, PC_OFFEN,
    PC_VALID, PC_INVALID, PC_IN_RANGE, PC_OUT_OF_RANGE, PC_USER_VALID, PC_USER_INVALID
};

struct cplx;
struct cond {
    uint8_t t, op, ci, pc;
    int a, b;
    const char* s; int sl;
    const char* s2; int sl2;
    struct cplx* sub;
};
struct comp {
    const char* tag; uint8_t taglen; uint8_t comb; uint16_t ncond;
    struct cond* conds;
};
struct cplx {
    struct comp* parts; int nparts;
    uint32_t spec;
    uint8_t pseudo;
    uint8_t hflag;                      /* 1 = enthaelt :host, 2 = ::slotted (nur in Schatten-Stylesheets) */
    struct cplx* next;                  /* Liste in :is()/:not() */
    const struct rule* rule;
    struct media* media;
    struct cq* cq;
    uint32_t order;
    struct cplx* bnext;                 /* Kette in der Hash-Tabelle */
};

#define BK 512
#define IMP_MAX 16
struct kfstop { int off; const struct decl* d; int nd; };
struct css_kf { const char* name; int nl; int nstops; struct kfstop* stops; struct css_kf* next; };
struct zsel { const struct cplx* c; struct zsel* next; };   /* Selektoren mit :hover/:active/:focus */
struct css_stylesheet {
    struct zsel* zsels;
    struct css_kf* kfs;
    struct ablk* arena;
    struct cplx* b_id[BK];
    struct cplx* b_cls[BK];
    struct cplx* b_tag[BK];
    struct cplx* b_all;
    struct media* medias;
    uint32_t order;
    uint32_t layer_h[64]; int nlayer;
    int nimp; const char* imp[IMP_MAX]; int impl[IMP_MAX];
};

/* ─── Zustand des Durchlaufs ─── */
static struct css_stylesheet* g_ua;
static struct css_stylesheet* g_ssheets[128]; static int g_nss;
static struct css_stylesheet* g_autor;
static struct ablk* g_pass;
static int g_vw = 1024, g_vh = 768;
int g_cqw, g_cqh;     /* Container-Groesse fuer cqw/cqh des gerade berechneten Elements (0 = keiner) */
static int g_root_px = 16;
static int g_budget;

void css_viewport_setzen(int w, int h) { g_vw = w < 1 ? 1 : w; g_vh = h < 1 ? 1 : h; }

const char* css_dup(const char* s, int len) { return ar_dup(&g_pass, s, len); }

/* ─── Hilfen ─── */
static inline int ist_ws(char c) { return c == ' ' || c == '\t' || c == '\n' || c == '\r' || c == '\f'; }
static inline char klein(char c) { return (c >= 'A' && c <= 'Z') ? (char)(c + 32) : c; }
static inline int ist_ident_z(char c) { return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '-' || c == '_' || (unsigned char)c >= 0x80 || c == '\\'; }

static uint32_t hash_bytes(const char* s, int n, int lower) {
    uint32_t h = 2166136261u;
    for (int i = 0; i < n; i++) { h ^= (unsigned char)(lower ? klein(s[i]) : s[i]); h *= 16777619u; }
    return h;
}

/* Leerraum und Kommentare ueberspringen (auch <!-- und -->) */
static const char* skip_ws(const char* p, const char* e) {
    for (;;) {
        while (p < e && ist_ws(*p)) p++;
        if (p + 1 < e && p[0] == '/' && p[1] == '*') {
            p += 2;
            while (p + 1 < e && !(p[0] == '*' && p[1] == '/')) p++;
            p = (p + 1 < e) ? p + 2 : e;
            continue;
        }
        if (p + 3 < e && p[0] == '<' && p[1] == '!' && p[2] == '-' && p[3] == '-') { p += 4; continue; }
        if (p + 2 < e && p[0] == '-' && p[1] == '-' && p[2] == '>') { p += 3; continue; }
        return p;
    }
}

/* p steht auf einem Anfuehrungszeichen: hinter das schliessende */
static const char* skip_str(const char* p, const char* e) {
    char q = *p++;
    while (p < e && *p != q) { if (*p == '\\' && p + 1 < e) p++; p++; }
    return p < e ? p + 1 : e;
}

/* p steht auf '{': hinter die passende '}' */
static const char* skip_block(const char* p, const char* e) {
    int t = 0;
    while (p < e) {
        char c = *p;
        if (c == '"' || c == '\'') { p = skip_str(p, e); continue; }
        if (c == '/' && p + 1 < e && p[1] == '*') { p = skip_ws(p, e); continue; }
        if (c == '\\' && p + 1 < e) { p += 2; continue; }
        if (c == '{') t++;
        else if (c == '}') { t--; if (t <= 0) return p + 1; }
        p++;
    }
    return e;
}

/* Vorspann bis '{' oder ';' auf oberster Ebene. *term = Zeichen oder 0 am Ende. */
static const char* prelude_ende(const char* p, const char* e, char* term) {
    int par = 0;
    while (p < e) {
        char c = *p;
        if (c == '"' || c == '\'') { p = skip_str(p, e); continue; }
        if (c == '/' && p + 1 < e && p[1] == '*') { p = skip_ws(p, e); continue; }
        if (c == '\\' && p + 1 < e) { p += 2; continue; }
        if (c == '(' || c == '[') par++;
        else if (c == ')' || c == ']') { if (par > 0) par--; }
        else if (par == 0 && (c == '{' || c == ';')) { *term = c; return p; }
        else if (par == 0 && c == '}') { *term = '}'; return p; }
        p++;
    }
    *term = 0;
    return e;
}

/* ─── Deklarationen ─── */
/* Eigenschaften, die svg.c aus dem Seitenstil braucht (Darstellungsattribute und einige CSS-Eigenschaften, die dort anders gelesen werden) */
static int svg_eigenschaft(const char* n, int l) {
    static const char* const L[] = { "fill", "fill-opacity", "fill-rule", "stroke", "stroke-width", "stroke-opacity", "stroke-linecap", "stroke-linejoin", "stroke-miterlimit",
        "stroke-dasharray", "stroke-dashoffset", "stop-color", "stop-opacity", "clip-rule", "clip-path", "mask", "marker", "marker-start", "marker-mid", "marker-end",
        "flood-color", "flood-opacity", "lighting-color", "color-interpolation-filters", "text-anchor", "dominant-baseline", "paint-order", "vector-effect",
        "transform", "opacity", "display", "visibility", "color", "font-size", "font-weight", "font-family", "filter", "letter-spacing", "shape-rendering",
        "animation", "animation-name", "animation-duration", "animation-delay", "animation-iteration-count", "animation-timing-function", "animation-direction", "animation-fill-mode",
        "transform-origin", "transform-box", "alignment-baseline", "stroke-dashoffset", 0 };
    for (int i = 0; L[i]; i++) { int k = 0; while (L[i][k]) k++; if (k == l && css_ci_gleich(n, l, L[i])) return 1; }
    return 0;
}

static struct decl* decls_parsen(struct ablk** ar, const char* p, const char* e, int* n_out, int kopieren) {
    int cap = 16, n = 0;
    struct decl* tmp = (struct decl*)kmalloc(sizeof(struct decl) * (size_t)cap);
    if (!tmp) { *n_out = 0; return 0; }
    while (p < e) {
        p = skip_ws(p, e);
        if (p >= e) break;
        if (*p == ';') { p++; continue; }
        if (*p == '}') { p++; continue; }
        const char* ns = p;
        while (p < e && *p != ':' && *p != ';' && *p != '{' && *p != '}') p++;
        if (p >= e || *p != ':') {
            if (p < e && *p == '{') p = skip_block(p, e);
            continue;
        }
        const char* ne = p;
        while (ne > ns && ist_ws(ne[-1])) ne--;
        p++;
        /* Wert bis ';' auf oberster Ebene */
        const char* vs = p; int par = 0;
        while (p < e) {
            char c = *p;
            if (c == '"' || c == '\'') { p = skip_str(p, e); continue; }
            if (c == '/' && p + 1 < e && p[1] == '*') { const char* q = skip_ws(p, e); if (q == p) p++; else p = q; continue; }
            if (c == '\\' && p + 1 < e) { p += 2; continue; }
            if (c == '(' || c == '[') par++;
            else if (c == ')' || c == ']') { if (par > 0) par--; }
            else if (par == 0 && c == ';') break;
            else if (par == 0 && c == '{') { /* verschachtelte Regel (CSS-Nesting): ueberspringen */ p = skip_block(p, e); vs = p; ns = p; goto weiter; }
            else if (par == 0 && c == '}') break;
            p++;
        }
        {
            const char* ve = p;
            while (vs < ve && ist_ws(*vs)) vs++;
            while (ve > vs && ist_ws(ve[-1])) ve--;
            int imp = 0;
            /* !important */
            {
                const char* q = ve;
                while (q > vs && ist_ws(q[-1])) q--;
                if (q - vs >= 9 && css_ci_gleich(q - 9, 9, "important")) {
                    const char* r = q - 9;
                    while (r > vs && ist_ws(r[-1])) r--;
                    if (r > vs && r[-1] == '!') { imp = 1; ve = r - 1; while (ve > vs && ist_ws(ve[-1])) ve--; }
                }
            }
            int nlen = (int)(ne - ns);
            int prop = css_prop_id(ns, nlen);
            int sv = (prop != P_CUSTOM && nlen < 40) ? svg_eigenschaft(ns, nlen) : 0;
            if (prop == P_NONE && sv) prop = P_SVG;
            if (prop != P_NONE && ve > vs && (ve - vs) <= 4096 && nlen < 120) {
                if (n >= cap) {
                    cap *= 2;
                    struct decl* t2 = (struct decl*)kmalloc(sizeof(struct decl) * (size_t)cap);
                    if (!t2) break;
                    memcpy(t2, tmp, sizeof(struct decl) * (size_t)n);
                    kfree(tmp); tmp = t2;
                }
                struct decl* d = &tmp[n++];
                d->prop = (uint16_t)prop; d->imp = (uint8_t)imp;
                int vl = (int)(ve - vs);
                d->val = kopieren ? ar_dup(ar, vs, vl) : vs; d->vlen = vl;
                d->hasvar = 0;
                for (int i = 0; i + 3 < vl; i++) {
                    if ((vs[i] == 'v' || vs[i] == 'V') && (vs[i + 1] == 'a' || vs[i + 1] == 'A') && (vs[i + 2] == 'r' || vs[i + 2] == 'R') && vs[i + 3] == '(') { d->hasvar = 1; break; }
                    if ((vs[i] == 'e' || vs[i] == 'E') && (vs[i + 1] == 'n' || vs[i + 1] == 'N') && (vs[i + 2] == 'v' || vs[i + 2] == 'V') && vs[i + 3] == '(') { d->hasvar = 1; break; }
                }
                d->svg = (uint8_t)sv;
                if (prop == P_CUSTOM || sv) {
                    d->name = kopieren ? ar_dup(ar, ns, nlen) : ns; d->nlen = nlen;
                } else { d->name = 0; d->nlen = 0; }
            }
        }
    weiter:;
    }
    struct decl* res = 0;
    if (n > 0) {
        res = (struct decl*)ar_alloc(ar, (int)(sizeof(struct decl) * (size_t)n));
        if (res) memcpy(res, tmp, sizeof(struct decl) * (size_t)n); else n = 0;
    }
    kfree(tmp);
    *n_out = n;
    return res;
}

/* ─── Selektoren ─── */
struct selparse { struct ablk** ar; const char* p; const char* e; int fail; int a, b, c; };

static const char* ident_lesen(struct selparse* sp, int* len) {
    const char* s = sp->p;
    while (sp->p < sp->e && ist_ident_z(*sp->p)) {
        if (*sp->p == '\\' && sp->p + 1 < sp->e) sp->p++;
        sp->p++;
    }
    *len = (int)(sp->p - s);
    return s;
}

static struct cplx* cplx_parsen(struct ablk** ar, const char* p, const char* e, int forgiving);

/* Argument einer Klammer (p steht hinter '(') bis zur passenden ')' */
static const char* klammer_ende(const char* p, const char* e) {
    int t = 1;
    while (p < e) {
        if (*p == '"' || *p == '\'') { p = skip_str(p, e); continue; }
        if (*p == '(') t++;
        else if (*p == ')') { t--; if (t == 0) return p; }
        p++;
    }
    return e;
}

/* Kommagetrennte Selektorliste -> verkettete Liste (next) */
static struct cplx* liste_parsen(struct ablk** ar, const char* p, const char* e, uint32_t* spec_max, uint32_t* spec_min) {
    struct cplx* kopf = 0; struct cplx** ende = &kopf;
    uint32_t mx = 0;
    const char* s = p; int par = 0;
    for (const char* q = p; q <= e; q++) {
        if (q < e) {
            if (*q == '"' || *q == '\'') { q = skip_str(q, e) - 1; continue; }
            if (*q == '(' || *q == '[') par++; else if (*q == ')' || *q == ']') par--;
        }
        if (q == e || (*q == ',' && par == 0)) {
            struct cplx* c = cplx_parsen(ar, s, q, 1);
            if (c) { *ende = c; ende = &c->next; if (c->spec > mx) mx = c->spec; }
            s = q + 1;
        }
    }
    *spec_max = mx; (void)spec_min;
    return kopf;
}

static void nth_parsen(const char* p, const char* e, int* a, int* b) {
    char buf[40]; int n = 0;
    for (; p < e && n < 39; p++) if (!ist_ws(*p)) buf[n++] = klein(*p);
    buf[n] = 0;
    /* " of S" ignorieren */
    if (css_ci_gleich(buf, n, "odd")) { *a = 2; *b = 1; return; }
    if (css_ci_gleich(buf, n, "even")) { *a = 2; *b = 0; return; }
    int i = 0, sign = 1, av = 0, bv = 0, hat_n = 0;
    if (buf[i] == '+') i++; else if (buf[i] == '-') { sign = -1; i++; }
    int ziff = 0, wert = 0;
    while (buf[i] >= '0' && buf[i] <= '9') { wert = wert * 10 + (buf[i] - '0'); i++; ziff = 1; }
    if (buf[i] == 'n') {
        hat_n = 1; i++;
        av = sign * (ziff ? wert : 1);
        if (buf[i] == '+' || buf[i] == '-') {
            int s2 = buf[i] == '-' ? -1 : 1; i++;
            int w2 = 0; while (buf[i] >= '0' && buf[i] <= '9') { w2 = w2 * 10 + (buf[i] - '0'); i++; }
            bv = s2 * w2;
        }
    } else { bv = sign * wert; }
    *a = hat_n ? av : 0; *b = bv;
}

/* ─── Zustand fuer :hover / :active / :focus (vom Browser gesetzt) ───
 * Die Zeiger werden beim Vergleich auch verfolgt (Elternkette): darum loescht css_zustand_vergessen sie,
 * sobald ein Knoten freigegeben wird. g_css_zregeln = es gibt (seit dem letzten Zuruecksetzen) Regeln,
 * die von diesem Zustand abhaengen: nur dann lohnt sich ein neues Layout bei Zustandswechsel. */
struct dom_node* css_z_hover = 0;
struct dom_node* css_z_active = 0;
static int g_css_zregeln = 0, g_css_z_dirty = 0;
void css_zustand_setzen(struct dom_node* hover, struct dom_node* active) {
    if (hover != css_z_hover || active != css_z_active) g_css_z_dirty = 1;
    css_z_hover = hover; css_z_active = active;
}
void css_zustand_melden(void) { g_css_z_dirty = 1; }
void (*css_knoten_vergessen_fn)(struct dom_node* n);   /* vom Browser gesetzt: eigene Zeiger auf den Knoten loeschen */
/* n wird freigegeben (z. B. Skript ersetzt den Inhalt unter der Maus): sonst liefe der Stildurchlauf in freigegebenen Speicher */
void css_zustand_vergessen(struct dom_node* n) {
    if (css_z_hover == n) css_z_hover = 0;
    if (css_z_active == n) css_z_active = 0;
    if (css_knoten_vergessen_fn) css_knoten_vergessen_fn(n);
}
int (*css_besucht_fn)(struct dom_node* a);      /* vom Browser gesetzt: wurde die Adresse des Links schon besucht? */
int css_zustandsregeln_da(void) { return g_css_zregeln; }
void css_zustandsregeln_loeschen(void) { g_css_zregeln = 0; g_css_z_dirty = 0; }
int css_zustand_geaendert_holen(void) { int d = g_css_z_dirty; g_css_z_dirty = 0; return d; }
/* liegt n gleich z oder darunter (ist z also n selbst oder ein Vorfahr von n)? */
static int ist_oder_unter(const struct dom_node* n, const struct dom_node* z) {
    if (!z || !n) return 0;
    for (int tiefe = 0; n && tiefe < 4096; tiefe++) {
        if (n == z) return 1;
        n = n->eltern;
    }
    return 0;
}

static int pseudo_klasse(const char* nm, int nl) {
    static const struct { const char* n; int pc; } T[] = {
        {"first-child", PC_FIRST_CHILD}, {"last-child", PC_LAST_CHILD}, {"only-child", PC_ONLY_CHILD},
        {"first-of-type", PC_FIRST_OF_TYPE}, {"last-of-type", PC_LAST_OF_TYPE}, {"only-of-type", PC_ONLY_OF_TYPE},
        {"empty", PC_EMPTY}, {"root", PC_ROOT}, {"scope", PC_ROOT}, {"link", PC_UNVISITED}, {"any-link", PC_LINK},
        {"checked", PC_CHECKED}, {"disabled", PC_DISABLED}, {"enabled", PC_ENABLED}, {"required", PC_REQUIRED},
        {"optional", PC_OPTIONAL}, {"placeholder-shown", PC_PLACEHOLDER}, {"defined", PC_ALWAYS}, {"read-write", PC_READ_WRITE},
        {"read-only", PC_READ_ONLY}, {"visited", PC_VISITED}, {"hover", PC_HOVER}, {"focus", PC_FOCUS}, {"active", PC_ACTIVE},
        {"focus-within", PC_FOCUS_WITHIN}, {"focus-visible", PC_FOCUS_VISIBLE}, {"target", PC_NEVER}, {"valid", PC_VALID}, {"invalid", PC_INVALID},
        {"indeterminate", PC_NEVER}, {"fullscreen", PC_FULLSCREEN}, {"autofill", PC_NEVER}, {"-webkit-autofill", PC_NEVER},
        {"in-range", PC_IN_RANGE}, {"out-of-range", PC_OUT_OF_RANGE}, {"default", PC_NEVER}, {"popover-open", PC_POPOVER}, {"modal", PC_MODAL}, {"open", PC_OFFEN},
        {"local-link", PC_NEVER}, {"current", PC_NEVER}, {"past", PC_NEVER}, {"future", PC_NEVER}, {"playing", PC_NEVER}, {"paused", PC_NEVER},
        {"user-invalid", PC_USER_INVALID}, {"user-valid", PC_USER_VALID}, {"target-within", PC_NEVER}, {"host", PC_NEVER}, {"blank", PC_EMPTY},
        {0, 0}
    };
    for (int i = 0; T[i].n; i++) if (css_ci_gleich(nm, nl, T[i].n)) return T[i].pc;
    return 0;
}

static int comp_parsen(struct selparse* sp, struct comp* c) {
    struct cond tmp[24]; int nt = 0;
    c->tag = 0; c->taglen = 0; c->conds = 0; c->ncond = 0;
    int vorhanden = 0;
    /* Tag oder * */
    if (sp->p < sp->e && *sp->p == '*') { sp->p++; vorhanden = 1; if (sp->p < sp->e && *sp->p == '|') sp->p++; }
    else if (sp->p < sp->e && (ist_ident_z(*sp->p) && *sp->p != '-' ? 1 : (*sp->p == '-' && sp->p + 1 < sp->e && ist_ident_z(sp->p[1])))) {
        int l; const char* s = ident_lesen(sp, &l);
        if (sp->p < sp->e && *sp->p == '|' && sp->p + 1 < sp->e && sp->p[1] != '=') { sp->p++; if (sp->p < sp->e && *sp->p == '*') sp->p++; else { s = ident_lesen(sp, &l); } }
        c->tag = ar_dup(sp->ar, s, l > 63 ? 63 : l);
        c->taglen = (uint8_t)(l > 63 ? 63 : l);
        sp->c++; vorhanden = 1;
    }
    while (sp->p < sp->e) {
        char ch = *sp->p;
        if (ch == '#') {
            sp->p++;
            int l; const char* s = ident_lesen(sp, &l);
            if (!l || nt >= 23) { sp->fail = 1; return 0; }
            tmp[nt].t = CT_ID; tmp[nt].s = ar_dup(sp->ar, s, l); tmp[nt].sl = l; nt++; sp->a++; vorhanden = 1;
        } else if (ch == '.') {
            sp->p++;
            int l; const char* s = ident_lesen(sp, &l);
            if (!l || nt >= 23) { sp->fail = 1; return 0; }
            tmp[nt].t = CT_CLASS; tmp[nt].s = ar_dup(sp->ar, s, l); tmp[nt].sl = l; nt++; sp->b++; vorhanden = 1;
        } else if (ch == '&') {
            sp->p++; vorhanden = 1;                 /* Verschachtelung: wie :root behandeln ist falsch, daher ignorieren */
        } else if (ch == '[') {
            sp->p++;
            while (sp->p < sp->e && ist_ws(*sp->p)) sp->p++;
            int l; const char* nm = ident_lesen(sp, &l);
            if (sp->p < sp->e && *sp->p == '|' && sp->p + 1 < sp->e && sp->p[1] != '=') { sp->p++; nm = ident_lesen(sp, &l); }
            while (sp->p < sp->e && ist_ws(*sp->p)) sp->p++;
            if (!l || nt >= 23) { sp->fail = 1; return 0; }
            struct cond* cd = &tmp[nt];
            memset(cd, 0, sizeof *cd);
            cd->t = CT_ATTR;
            char* nl = (char*)ar_alloc(sp->ar, l + 1);
            for (int i = 0; i < l; i++) nl[i] = klein(nm[i]);
            nl[l] = 0; cd->s = nl; cd->sl = l;
            cd->op = 0;
            if (sp->p < sp->e && *sp->p != ']') {
                char o = *sp->p;
                if (o == '=') { cd->op = 1; sp->p++; }
                else if (sp->p + 1 < sp->e && sp->p[1] == '=') {
                    cd->op = (uint8_t)(o == '~' ? 2 : o == '|' ? 3 : o == '^' ? 4 : o == '$' ? 5 : o == '*' ? 6 : 0);
                    sp->p += 2;
                    if (!cd->op) { sp->fail = 1; return 0; }
                } else { sp->fail = 1; return 0; }
                while (sp->p < sp->e && ist_ws(*sp->p)) sp->p++;
                const char* vs; int vl;
                if (sp->p < sp->e && (*sp->p == '"' || *sp->p == '\'')) {
                    char q = *sp->p++; vs = sp->p;
                    while (sp->p < sp->e && *sp->p != q) sp->p++;
                    vl = (int)(sp->p - vs);
                    if (sp->p < sp->e) sp->p++;
                } else { vs = sp->p; while (sp->p < sp->e && !ist_ws(*sp->p) && *sp->p != ']') sp->p++; vl = (int)(sp->p - vs); }
                cd->s2 = ar_dup(sp->ar, vs, vl); cd->sl2 = vl;
                while (sp->p < sp->e && ist_ws(*sp->p)) sp->p++;
                if (sp->p < sp->e && (*sp->p == 'i' || *sp->p == 'I')) { cd->ci = 1; sp->p++; while (sp->p < sp->e && ist_ws(*sp->p)) sp->p++; }
                else if (sp->p < sp->e && (*sp->p == 's' || *sp->p == 'S')) { sp->p++; while (sp->p < sp->e && ist_ws(*sp->p)) sp->p++; }
            }
            if (sp->p < sp->e && *sp->p == ']') sp->p++; else { sp->fail = 1; return 0; }
            nt++; sp->b++; vorhanden = 1;
        } else if (ch == ':') {
            sp->p++;
            int dop = 0;
            if (sp->p < sp->e && *sp->p == ':') { dop = 1; sp->p++; }
            int l; const char* nm = ident_lesen(sp, &l);
            const char* arg = 0; const char* arge = 0;
            if (sp->p < sp->e && *sp->p == '(') {
                sp->p++; arg = sp->p;
                arge = klammer_ende(sp->p, sp->e);
                sp->p = arge < sp->e ? arge + 1 : arge;
            }
            if (!l || nt >= 23) { sp->fail = 1; return 0; }
            vorhanden = 1;
            if (dop && arg && css_ci_gleich(nm, l, "slotted")) {
                struct cond* cd = &tmp[nt]; memset(cd, 0, sizeof *cd);
                uint32_t mx, mn; cd->t = CT_PSEUDO; cd->pc = PC_SLOTTED; cd->sub = liste_parsen(sp->ar, arg, arge, &mx, &mn);
                if (!cd->sub) cd->t = CT_NEVER;
                nt++; sp->c++;
                continue;
            }
            if (dop || css_ci_gleich(nm, l, "before") || css_ci_gleich(nm, l, "after") || css_ci_gleich(nm, l, "first-line") || css_ci_gleich(nm, l, "first-letter")) {
                /* Pseudo-Element: Kennzeichnung ueber cond.t = CT_PSEUDO mit pc = 0xF1/0xF2 */
                struct cond* cd = &tmp[nt]; memset(cd, 0, sizeof *cd);
                cd->t = CT_PSEUDO;
                if (css_ci_gleich(nm, l, "before")) cd->pc = 0xF1;
                else if (css_ci_gleich(nm, l, "after")) cd->pc = 0xF2;
                else cd->t = CT_NEVER;
                nt++; sp->c++;
                continue;
            }
            struct cond* cd = &tmp[nt];
            memset(cd, 0, sizeof *cd);
            if (arg && (css_ci_gleich(nm, l, "not") || css_ci_gleich(nm, l, "is") || css_ci_gleich(nm, l, "where") ||
                        css_ci_gleich(nm, l, "matches") || css_ci_gleich(nm, l, "-webkit-any") || css_ci_gleich(nm, l, "-moz-any") || css_ci_gleich(nm, l, "has"))) {
                uint32_t mx, mn;
                cd->t = css_ci_gleich(nm, l, "not") ? CT_NOT : css_ci_gleich(nm, l, "has") ? CT_HAS : CT_IS;
                cd->sub = liste_parsen(sp->ar, arg, arge, &mx, &mn);
                if (!cd->sub && cd->t != CT_NOT) cd->t = CT_NEVER;
                if (!css_ci_gleich(nm, l, "where")) {
                    sp->a += (int)((mx >> 20) & 1023); sp->b += (int)((mx >> 10) & 1023); sp->c += (int)(mx & 1023);
                }
                nt++;
                continue;
            }
            if (arg && (css_ci_gleich(nm, l, "nth-child") || css_ci_gleich(nm, l, "nth-last-child") || css_ci_gleich(nm, l, "nth-of-type") || css_ci_gleich(nm, l, "nth-last-of-type"))) {
                cd->t = CT_PSEUDO;
                cd->pc = (uint8_t)(css_ci_gleich(nm, l, "nth-child") ? PC_NTH_CHILD : css_ci_gleich(nm, l, "nth-last-child") ? PC_NTH_LAST_CHILD :
                                   css_ci_gleich(nm, l, "nth-of-type") ? PC_NTH_OF_TYPE : PC_NTH_LAST_OF_TYPE);
                const char* of = arg;
                for (; of + 3 < arge; of++) if (ist_ws(of[0]) && of[1] == 'o' && of[2] == 'f' && ist_ws(of[3])) break;
                nth_parsen(arg, of + 3 < arge ? of : arge, &cd->a, &cd->b);
                nt++; sp->b++;
                continue;
            }
            if (css_ci_gleich(nm, l, "host") || css_ci_gleich(nm, l, "host-context")) {
                uint32_t mx, mn; int ctx = css_ci_gleich(nm, l, "host-context");
                cd->t = CT_PSEUDO; cd->pc = (uint8_t)(arg ? (ctx ? PC_HOST_CTX : PC_HOST_FN) : PC_HOST);
                if (arg) { cd->sub = liste_parsen(sp->ar, arg, arge, &mx, &mn); if (!cd->sub) cd->t = CT_NEVER; }
                nt++; sp->b++;
                continue;
            }
            int pc = arg ? 0 : pseudo_klasse(nm, l);
            if (!pc && arg) {
                if (css_ci_gleich(nm, l, "dir")) pc = PC_ALWAYS;
                else if (css_ci_gleich(nm, l, "lang")) pc = PC_NEVER;
            }
            if (!pc) { cd->t = CT_NEVER; nt++; sp->b++; continue; }
            cd->t = CT_PSEUDO; cd->pc = (uint8_t)pc;
            if (pc == PC_HOVER || pc == PC_ACTIVE || pc == PC_FOCUS || pc == PC_FOCUS_WITHIN || pc == PC_FOCUS_VISIBLE || pc == PC_VALID || pc == PC_INVALID || pc == PC_IN_RANGE || pc == PC_OUT_OF_RANGE || pc == PC_USER_VALID || pc == PC_USER_INVALID) g_css_zregeln = 1;
            nt++; sp->b++;
        } else break;
    }
    if (!vorhanden) { sp->fail = 1; return 0; }
    if (nt) {
        c->conds = (struct cond*)ar_alloc(sp->ar, (int)(sizeof(struct cond) * (size_t)nt));
        if (!c->conds) { sp->fail = 1; return 0; }
        memcpy(c->conds, tmp, sizeof(struct cond) * (size_t)nt);
        c->ncond = (uint16_t)nt;
    }
    return 1;
}

static struct cplx* cplx_parsen(struct ablk** ar, const char* p, const char* e, int forgiving) {
    (void)forgiving;
    struct selparse sp; sp.ar = ar; sp.p = p; sp.e = e; sp.fail = 0; sp.a = sp.b = sp.c = 0;
    struct comp parts[20]; int np = 0;
    int comb = 0, ws = 0;
    uint8_t pseudo = 0;
    for (;;) {
        const char* q = sp.p;
        while (sp.p < sp.e && ist_ws(*sp.p)) sp.p++;
        if (sp.p < sp.e && sp.p[0] == '/' && sp.p + 1 < sp.e && sp.p[1] == '*') { sp.p = skip_ws(sp.p, sp.e); }
        ws = sp.p != q;
        if (sp.p >= sp.e) break;
        char ch = *sp.p;
        if (ch == '>' || ch == '+' || ch == '~') {
            comb = ch; sp.p++;
            while (sp.p < sp.e && ist_ws(*sp.p)) sp.p++;
        } else if (ws && np > 0 && !comb) comb = ' ';
        if (np >= 20) return 0;
        if (!comp_parsen(&sp, &parts[np])) return 0;
        if (np == 0) parts[np].comb = (uint8_t)(comb ? comb : 0); else parts[np].comb = (uint8_t)(comb ? comb : ' ');
        if (np > 0 && !comb) parts[np].comb = ' ';
        np++; comb = 0;
    }
    if (sp.fail || np == 0) return 0;
    /* Pseudo-Element aus der letzten Komponente herausziehen */
    {
        struct comp* last = &parts[np - 1];
        int w = 0;
        for (int i = 0; i < last->ncond; i++) {
            struct cond* cd = &last->conds[i];
            if (cd->t == CT_PSEUDO && (cd->pc == 0xF1 || cd->pc == 0xF2)) { pseudo = (uint8_t)(cd->pc == 0xF1 ? 1 : 2); continue; }
            last->conds[w++] = *cd;
        }
        last->ncond = (uint16_t)w;
        /* Pseudo-Element in einer anderen Komponente: ungueltig */
        for (int k = 0; k < np - 1; k++)
            for (int i = 0; i < parts[k].ncond; i++)
                if (parts[k].conds[i].t == CT_PSEUDO && (parts[k].conds[i].pc == 0xF1 || parts[k].conds[i].pc == 0xF2)) return 0;
    }
    uint8_t hflag = 0;
    for (int k = 0; k < np; k++) for (int i = 0; i < parts[k].ncond; i++) {
        const struct cond* cd = &parts[k].conds[i];
        if (cd->t == CT_PSEUDO && (cd->pc == PC_HOST || cd->pc == PC_HOST_FN || cd->pc == PC_HOST_CTX)) hflag |= 1;
        if (cd->t == CT_PSEUDO && cd->pc == PC_SLOTTED && k == np - 1) { hflag |= 2; parts[k].tag = 0; parts[k].taglen = 0; }
    }
    struct cplx* c = (struct cplx*)ar_alloc(ar, (int)sizeof *c);
    if (!c) return 0;
    memset(c, 0, sizeof *c);
    c->hflag = hflag;
    c->parts = (struct comp*)ar_alloc(ar, (int)(sizeof(struct comp) * (size_t)np));
    if (!c->parts) return 0;
    memcpy(c->parts, parts, sizeof(struct comp) * (size_t)np);
    c->nparts = np;
    c->pseudo = pseudo;
    if (sp.a > 1023) sp.a = 1023;
    if (sp.b > 1023) sp.b = 1023;
    if (sp.c > 1023) sp.c = 1023;
    c->spec = ((uint32_t)sp.a << 20) | ((uint32_t)sp.b << 10) | (uint32_t)sp.c;
    return c;
}

/* welche Zustaende (ZZ_*) kommen in der Bedingung bzw. im Selektor vor? */
static int cplx_zustaende(const struct cplx* c);
static int cond_zustaende(const struct cond* cd) {
    if (cd->t == CT_PSEUDO) {
        if (cd->pc == PC_HOVER) return ZZ_HOVER;
        if (cd->pc == PC_ACTIVE) return ZZ_ACTIVE;
        if (cd->pc == PC_FOCUS || cd->pc == PC_FOCUS_WITHIN || cd->pc == PC_FOCUS_VISIBLE) return ZZ_FOKUS;
        return 0;
    }
    if (cd->t == CT_NOT || cd->t == CT_IS || cd->t == CT_HAS) {
        int z = 0; for (const struct cplx* l = cd->sub; l; l = l->next) z |= cplx_zustaende(l);
        return z;
    }
    return 0;
}
static int comp_zustaende(const struct comp* k) { int z = 0; for (int i = 0; i < k->ncond; i++) z |= cond_zustaende(&k->conds[i]); return z; }
static int cplx_zustaende(const struct cplx* c) { int z = 0; for (int i = 0; i < c->nparts; i++) z |= comp_zustaende(&c->parts[i]); return z; }

/* ─── Einsortieren in die Hash-Tabellen ─── */
static void sel_einhaengen(struct css_stylesheet* sh, struct cplx* c) {
    if (cplx_zustaende(c)) {
        struct zsel* z = (struct zsel*)ar_alloc(&sh->arena, (int)sizeof *z);
        if (z) { z->c = c; z->next = sh->zsels; sh->zsels = z; }
    }
    struct comp* sub = &c->parts[c->nparts - 1];
    for (int i = 0; i < sub->ncond; i++) {
        if (sub->conds[i].t == CT_ID) {
            uint32_t h = hash_bytes(sub->conds[i].s, sub->conds[i].sl, 0) & (BK - 1);
            c->bnext = sh->b_id[h]; sh->b_id[h] = c; return;
        }
    }
    for (int i = 0; i < sub->ncond; i++) {
        if (sub->conds[i].t == CT_CLASS) {
            uint32_t h = hash_bytes(sub->conds[i].s, sub->conds[i].sl, 0) & (BK - 1);
            c->bnext = sh->b_cls[h]; sh->b_cls[h] = c; return;
        }
    }
    if (sub->taglen) {
        uint32_t h = hash_bytes(sub->tag, sub->taglen, 1) & (BK - 1);
        c->bnext = sh->b_tag[h]; sh->b_tag[h] = c; return;
    }
    c->bnext = sh->b_all; sh->b_all = c;
}

/* ─── Medienabfragen ─── */
static int mq_zahl(const char* s, const char* e, int* out1000) {
    struct vctx cx; cx.font_px = CSS_Z(16); cx.root_px = CSS_Z(16); cx.vw = g_vw; cx.vh = g_vh; cx.cqw = cx.cqh = 0; cx.vars = 0; cx.mono = 0;
    struct len l;
    s = css_ws(s, e);
    int c = css_laenge(s, e, &cx, &l);
    if (!c) {
        int x; c = css_zahl1000(s, e, &x);
        if (!c) return 0;
        *out1000 = x; return 1;
    }
    *out1000 = l.px * 1000;
    return 1;
}

static int vergleich(int a, int op, int b) {       /* op: 0 '=', 1 '<', 2 '<=', 3 '>', 4 '>=' */
    switch (op) { case 0: return a == b; case 1: return a < b; case 2: return a <= b; case 3: return a > b; default: return a >= b; }
}

static int mq_merkmal_wert(const char* nm, int nl, int* out1000, int* ist_ratio) {
    *ist_ratio = 0;
    if (css_ci_gleich(nm, nl, "width") || css_ci_gleich(nm, nl, "inline-size")) { *out1000 = g_vw * 1000; return 1; }
    if (css_ci_gleich(nm, nl, "height") || css_ci_gleich(nm, nl, "block-size")) { *out1000 = g_vh * 1000; return 1; }
    if (css_ci_gleich(nm, nl, "aspect-ratio")) { *out1000 = g_vw * 1000 / g_vh; *ist_ratio = 1; return 1; }
    return 0;
}

static int mq_merkmal(const char* p, const char* e) {
    while (p < e && ist_ws(*p)) p++;
    while (e > p && ist_ws(e[-1])) e--;
    if (p >= e) return 1;
    /* Bereichssyntax */
    int hat_op = 0;
    for (const char* q = p; q < e; q++) if (*q == '<' || *q == '>' || (*q == '=' )) hat_op = 1;
    if (hat_op) {
        /* [wert op] merkmal [op wert] */
        const char* s[3]; int sl[3]; int ops[2]; int ns = 0, no = 0;
        const char* q = p;
        while (q < e && ns < 3) {
            while (q < e && ist_ws(*q)) q++;
            const char* ts = q;
            while (q < e && !ist_ws(*q) && *q != '<' && *q != '>' && *q != '=') q++;
            if (q > ts) { s[ns] = ts; sl[ns] = (int)(q - ts); ns++; }
            while (q < e && ist_ws(*q)) q++;
            if (q < e && (*q == '<' || *q == '>' || *q == '=') && no < 2) {
                int o;
                if (*q == '=') { o = 0; q++; }
                else if (*q == '<') { q++; if (q < e && *q == '=') { o = 2; q++; } else o = 1; }
                else { q++; if (q < e && *q == '=') { o = 4; q++; } else o = 3; }
                ops[no++] = o;
            } else if (q < e && ns < 3 && no >= 2) break;
        }
        int fv, rat;
        if (ns == 2 && no == 1) {
            if (mq_merkmal_wert(s[0], sl[0], &fv, &rat)) { int v; if (!mq_zahl(s[1], s[1] + sl[1], &v)) return 0; return vergleich(fv, ops[0], v); }
            if (mq_merkmal_wert(s[1], sl[1], &fv, &rat)) { int v; if (!mq_zahl(s[0], s[0] + sl[0], &v)) return 0; int o = ops[0]; int inv = o == 1 ? 3 : o == 2 ? 4 : o == 3 ? 1 : o == 4 ? 2 : 0; return vergleich(fv, inv, v); }
            return 0;
        }
        if (ns == 3 && no == 2) {
            if (!mq_merkmal_wert(s[1], sl[1], &fv, &rat)) return 0;
            int a, b; if (!mq_zahl(s[0], s[0] + sl[0], &a) || !mq_zahl(s[2], s[2] + sl[2], &b)) return 0;
            int o1 = ops[0], o2 = ops[1];
            int inv1 = o1 == 1 ? 3 : o1 == 2 ? 4 : o1 == 3 ? 1 : o1 == 4 ? 2 : 0;
            return vergleich(fv, inv1, a) && vergleich(fv, o2, b);
        }
        return 0;
    }
    const char* dp = p;
    while (dp < e && *dp != ':') dp++;
    const char* ne = dp;
    while (ne > p && ist_ws(ne[-1])) ne--;
    int nl = (int)(ne - p);
    const char* vs = dp < e ? dp + 1 : e;
    while (vs < e && ist_ws(*vs)) vs++;
    int vl = (int)(e - vs);
    int hat_wert = dp < e;
    int pre_min = 0, pre_max = 0;
    const char* nm = p;
    if (nl > 4 && css_ci_praefix(nm, nl, "min-")) { pre_min = 1; nm += 4; nl -= 4; }
    else if (nl > 4 && css_ci_praefix(nm, nl, "max-")) { pre_max = 1; nm += 4; nl -= 4; }
    else if (nl > 12 && css_ci_praefix(nm, nl, "-webkit-min-")) { pre_min = 1; nm += 12; nl -= 12; }
    else if (nl > 12 && css_ci_praefix(nm, nl, "-webkit-max-")) { pre_max = 1; nm += 12; nl -= 12; }
    int fv, rat;
    if (mq_merkmal_wert(nm, nl, &fv, &rat)) {
        if (!hat_wert) return fv > 0;
        int v;
        if (rat) {
            int a = 0, b = 1000; int c1 = css_zahl1000(vs, e, &a);
            if (!c1) return 0;
            const char* q = css_ws(vs + c1, e);
            if (q < e && *q == '/') { q++; css_zahl1000(css_ws(q, e), e, &b); }
            v = a * 1000 / (b ? b : 1000);
        } else if (!mq_zahl(vs, e, &v)) return 0;
        return pre_min ? fv >= v : pre_max ? fv <= v : fv == v;
    }
    if (css_ci_gleich(nm, nl, "orientation")) {
        if (!hat_wert) return 1;
        int portrait = g_vh >= g_vw;
        return css_ci_gleich(vs, vl, "portrait") ? portrait : css_ci_gleich(vs, vl, "landscape") ? !portrait : 0;
    }
    if (css_ci_gleich(nm, nl, "prefers-color-scheme")) return hat_wert && css_ci_gleich(vs, vl, "light");
    if (css_ci_gleich(nm, nl, "prefers-reduced-motion") || css_ci_gleich(nm, nl, "prefers-contrast") || css_ci_gleich(nm, nl, "prefers-reduced-transparency") ||
        css_ci_gleich(nm, nl, "prefers-reduced-data"))
        return hat_wert && (css_ci_gleich(vs, vl, "no-preference") || (css_ci_gleich(vs, vl, "reduce") && css_ci_gleich(nm, nl, "prefers-reduced-motion")));
    if (css_ci_gleich(nm, nl, "hover") || css_ci_gleich(nm, nl, "any-hover")) return !hat_wert || css_ci_gleich(vs, vl, "hover");
    if (css_ci_gleich(nm, nl, "pointer") || css_ci_gleich(nm, nl, "any-pointer")) return !hat_wert || css_ci_gleich(vs, vl, "fine");
    if (css_ci_gleich(nm, nl, "resolution") || css_ci_gleich(nm, nl, "device-pixel-ratio")) {
        if (!hat_wert) return 1;
        int v;
        struct len l; struct vctx cx; cx.font_px = CSS_Z(16); cx.root_px = CSS_Z(16); cx.vw = g_vw; cx.vh = g_vh; cx.cqw = cx.cqh = 0; cx.vars = 0; cx.mono = 0;
        int c1 = css_zahl1000(vs, e, &v);
        if (!c1) return 0;
        int dppx = v;
        const char* u = vs + c1; int ul = (int)(e - u);
        if (css_ci_praefix(u, ul, "dpi")) dppx = v / 96;
        else if (css_ci_praefix(u, ul, "dpcm")) dppx = v * 254 / 96 / 100;
        (void)l; (void)cx;
        return pre_min ? 1000 >= dppx : pre_max ? 1000 <= dppx : dppx == 1000;
    }
    if (css_ci_gleich(nm, nl, "color") || css_ci_gleich(nm, nl, "color-index")) { if (!hat_wert) return 1; int v; return mq_zahl(vs, e, &v) ? (pre_min ? 8000 >= v : pre_max ? 8000 <= v : 8000 == v) : 0; }
    if (css_ci_gleich(nm, nl, "monochrome")) { if (!hat_wert) return 0; int v; return mq_zahl(vs, e, &v) ? (pre_min ? 0 >= v : 0 == v) : 0; }
    if (css_ci_gleich(nm, nl, "display-mode")) return hat_wert && css_ci_gleich(vs, vl, "browser");
    if (css_ci_gleich(nm, nl, "scripting")) return !hat_wert || css_ci_gleich(vs, vl, "enabled");
    if (css_ci_gleich(nm, nl, "update")) return !hat_wert || css_ci_gleich(vs, vl, "fast");
    if (css_ci_gleich(nm, nl, "forced-colors") || css_ci_gleich(nm, nl, "inverted-colors")) return hat_wert && css_ci_gleich(vs, vl, "none");
    if (css_ci_gleich(nm, nl, "overflow-block")) return !hat_wert || css_ci_gleich(vs, vl, "scroll");
    if (css_ci_gleich(nm, nl, "overflow-inline")) return !hat_wert || css_ci_gleich(vs, vl, "scroll");
    if (css_ci_gleich(nm, nl, "grid")) return hat_wert && css_ci_gleich(vs, vl, "0");
    return 0;
}

static int mq_eval(const char* p, const char* e) {
    int ergebnis_liste = 0, hat_eintrag = 0;
    const char* s = p; int par = 0;
    for (const char* q = p; q <= e; q++) {
        if (q < e) { if (*q == '(') par++; else if (*q == ')') par--; }
        if (q == e || (*q == ',' && par == 0)) {
            const char* a = s; const char* b = q; s = q + 1;
            while (a < b && ist_ws(*a)) a++;
            while (b > a && ist_ws(b[-1])) b--;
            if (a >= b) continue;
            hat_eintrag = 1;
            int res = 1, neg = 0;
            const char* t = a;
            while (t < b) {
                while (t < b && ist_ws(*t)) t++;
                if (t >= b) break;
                if (*t == '(') {
                    const char* in = t + 1; int d = 1; const char* u = in;
                    while (u < b && d > 0) { if (*u == '(') d++; else if (*u == ')') d--; if (d > 0) u++; }
                    /* (not (...)) / ((a) and (b)) */
                    const char* iv = in; while (iv < u && ist_ws(*iv)) iv++;
                    int r;
                    if (iv < u && (*iv == '(' || css_ci_praefix(iv, (int)(u - iv), "not "))) r = css_ci_praefix(iv, (int)(u - iv), "not ") ? !mq_eval(iv + 4, u) : mq_eval(iv, u);
                    else r = mq_merkmal(in, u);
                    if (!r) res = 0;
                    t = u < b ? u + 1 : b;
                    continue;
                }
                const char* w = t;
                while (t < b && !ist_ws(*t) && *t != '(') t++;
                int wl = (int)(t - w);
                if (css_ci_gleich(w, wl, "not")) neg = 1;
                else if (css_ci_gleich(w, wl, "only") || css_ci_gleich(w, wl, "and") || css_ci_gleich(w, wl, "or") || css_ci_gleich(w, wl, "all") || css_ci_gleich(w, wl, "screen")) { }
                else res = 0;       /* print, speech, ... */
            }
            if (neg) res = !res;
            if (res) ergebnis_liste = 1;
        }
    }
    return hat_eintrag ? ergebnis_liste : 1;
}

static int supports_eval(const char* p, const char* e) {
    while (p < e && ist_ws(*p)) p++;
    while (e > p && ist_ws(e[-1])) e--;
    if (p >= e) return 1;
    if (css_ci_praefix(p, (int)(e - p), "not")) {
        const char* q = p + 3;
        if (q < e && (ist_ws(*q) || *q == '(')) return !supports_eval(q, e);
    }
    /* oberste Ebene nach and/or trennen */
    int par = 0;
    for (const char* q = p; q < e; q++) {
        if (*q == '(') par++; else if (*q == ')') par--;
        else if (par == 0 && ist_ws(*q)) {
            const char* r = q; while (r < e && ist_ws(*r)) r++;
            if (css_ci_praefix(r, (int)(e - r), "and") && r + 3 < e && ist_ws(r[3])) return supports_eval(p, q) && supports_eval(r + 3, e);
            if (css_ci_praefix(r, (int)(e - r), "or") && r + 2 < e && ist_ws(r[2])) return supports_eval(p, q) || supports_eval(r + 2, e);
        }
    }
    if (*p == '(') {
        const char* in = p + 1; const char* u = e;
        if (u > in && u[-1] == ')') u--;
        const char* iv = in; while (iv < u && ist_ws(*iv)) iv++;
        if (iv < u && (*iv == '(' || css_ci_praefix(iv, (int)(u - iv), "not"))) return supports_eval(iv, u);
        /* Eigenschaft: Wert */
        const char* c = iv; while (c < u && *c != ':') c++;
        if (c >= u) return 0;
        const char* ne = c; while (ne > iv && ist_ws(ne[-1])) ne--;
        const char* vs = c + 1; while (vs < u && ist_ws(*vs)) vs++;
        int id = css_prop_id(iv, (int)(ne - iv));
        if (id == P_NONE) return 0;
        if (vs >= u) return 0;
        return 1;
    }
    if (css_ci_praefix(p, (int)(e - p), "selector(")) return 1;
    if (css_ci_praefix(p, (int)(e - p), "font-tech(") || css_ci_praefix(p, (int)(e - p), "font-format(")) return 0;
    return 0;
}

/* ─── Regeln einlesen ─── */
static void regeln_parsen(struct css_stylesheet* sh, const char* p, const char* e, struct media* media, int tiefe);

static void kf_anlegen(struct css_stylesheet* sh, const char* pre, const char* pe, const char* in, const char* ine);
/* Zustand beim Einlesen: aktuelle @container-Bedingung und @layer (Rang je Stylesheet, 0 = keine) */
static struct cq* p_cq;
static uint16_t p_layer;
static char p_layer_name[96];
int g_cq_regeln;     /* irgendein Stylesheet enthaelt @container */

static int layer_rang(struct css_stylesheet* sh, const char* name, int nl) {
    char voll[96]; int fl = 0;
    if (p_layer_name[0]) { fl = (int)strlen(p_layer_name); if (fl > 60) fl = 60; memcpy(voll, p_layer_name, (size_t)fl); if (nl > 0) voll[fl++] = '.'; }
    if (nl > 90 - fl) nl = 90 - fl;
    if (nl > 0) { memcpy(voll + fl, name, (size_t)nl); fl += nl; }
    uint32_t h = 2166136261u; for (int i = 0; i < fl; i++) { h ^= (unsigned char)voll[i]; h *= 16777619u; }
    if (nl <= 0 || fl == 0) h = 0x9E3779B9u + (uint32_t)sh->nlayer * 7919u;   /* anonyme Ebene: jedes Mal neu */
    for (int i = 0; i < sh->nlayer; i++) if (sh->layer_h[i] == h) return i + 1;
    if (sh->nlayer >= 64) return 64;
    sh->layer_h[sh->nlayer++] = h;
    return sh->nlayer;
}

static void regel_anlegen(struct css_stylesheet* sh, const char* sel, const char* sel_e, const char* body, const char* body_e, struct media* media) {
    int nd = 0;
    struct decl* d = decls_parsen(&sh->arena, body, body_e, &nd, 1);
    if (!nd) return;
    struct rule* r = (struct rule*)ar_alloc(&sh->arena, (int)sizeof *r);
    if (!r) return;
    r->d = d; r->nd = nd; r->layer = p_layer;
    /* Selektorliste */
    const char* s = sel; int par = 0;
    for (const char* q = sel; q <= sel_e; q++) {
        if (q < sel_e) {
            if (*q == '"' || *q == '\'') { q = skip_str(q, sel_e) - 1; continue; }
            if (*q == '(' || *q == '[') par++; else if (*q == ')' || *q == ']') par--;
        }
        if (q == sel_e || (*q == ',' && par == 0)) {
            struct cplx* c = cplx_parsen(&sh->arena, s, q, 0);
            if (c) {
                c->rule = r; c->media = media; c->cq = p_cq; c->order = ++sh->order;
                sel_einhaengen(sh, c);
            }
            s = q + 1;
        }
    }
}


/* @property --name { syntax: "<color>"; inherits: false; initial-value: red } */
static void property_regel(const char* pre, const char* pe, const char* in, const char* ine) {
    const char* a = pre; while (a < pe && ist_ws(*a)) a++;
    const char* b = pe; while (b > a && ist_ws(b[-1])) b--;
    if (b - a < 3 || a[0] != '-' || a[1] != '-') return;
    char syn[96]; int sl = 0, inh = -1; char init[128]; int il = 0, hat_init = 0, hat_syn = 0;
    const char* p = in;
    while (p < ine) {
        while (p < ine && (ist_ws(*p) || *p == ';')) p++;
        const char* ds = p; while (p < ine && *p != ':' && *p != ';') p++;
        if (p >= ine || *p != ':') break;
        const char* de = p; while (de > ds && ist_ws(de[-1])) de--;
        p++; while (p < ine && ist_ws(*p)) p++;
        const char* vs = p; int kl = 0; char q = 0;
        while (p < ine && (kl > 0 || q || *p != ';')) { if (q) { if (*p == q) q = 0; } else if (*p == '"' || *p == '\'') q = *p; else if (*p == '(') kl++; else if (*p == ')') kl--; p++; }
        const char* ve = p; while (ve > vs && ist_ws(ve[-1])) ve--;
        int dl = (int)(de - ds), vl = (int)(ve - vs);
        if (css_ci_gleich(ds, dl, "syntax")) { if (vl >= 2 && (vs[0] == '"' || vs[0] == '\'')) { vs++; vl -= 2; } if (vl >= 0 && vl < (int)sizeof syn) { memcpy(syn, vs, (size_t)vl); sl = vl; hat_syn = 1; } }
        else if (css_ci_gleich(ds, dl, "inherits")) inh = css_ci_gleich(vs, vl, "true") ? 1 : css_ci_gleich(vs, vl, "false") ? 0 : -1;
        else if (css_ci_gleich(ds, dl, "initial-value")) { if (vl >= 0 && vl < (int)sizeof init) { memcpy(init, vs, (size_t)vl); il = vl; hat_init = 1; } }
    }
    if (!hat_syn || inh < 0) return;                                  /* syntax und inherits sind Pflicht */
    int univ = css_syntax_passt("*", 1, "", 0) && sl == 1 && syn[0] == '*';
    if (!univ && !hat_init) return;                                   /* ohne Vorgabewert nur bei syntax "*" gueltig */
    if (hat_init && !css_syntax_passt(syn, sl, init, il)) return;     /* Vorgabewert passt nicht zur Syntax */
    css_prop_registrieren(a, (int)(b - a), syn, sl, inh, init, il);
}

/* @keyframes name { from { ... } 50% { ... } to { ... } } */
static void kf_anlegen(struct css_stylesheet* sh, const char* pre, const char* pe, const char* in, const char* ine) {
    const char* n0 = skip_ws(pre, pe); const char* n1 = pe;
    while (n1 > n0 && ist_ws(n1[-1])) n1--;
    if (n0 < n1 && (*n0 == '"' || *n0 == '\'')) { n0++; if (n1 > n0 && (n1[-1] == '"' || n1[-1] == '\'')) n1--; }
    if (n1 <= n0) return;
    struct css_kf* k = (struct css_kf*)ar_alloc(&sh->arena, (int)sizeof *k);
    struct kfstop* st = (struct kfstop*)ar_alloc(&sh->arena, (int)(sizeof(struct kfstop) * 64));
    if (!k || !st) return;
    k->name = ar_dup(&sh->arena, n0, (int)(n1 - n0)); k->nl = (int)(n1 - n0); k->nstops = 0; k->stops = st;
    const char* p = in;
    while (p < ine) {
        p = skip_ws(p, ine); if (p >= ine) break;
        char term; const char* pe2 = prelude_ende(p, ine, &term);
        if (term != '{') break;
        const char* be = skip_block(pe2, ine);
        const char* bi = pe2 + 1; const char* bie = (be > pe2 + 1 && be[-1] == '}') ? be - 1 : be;
        int nd = 0; struct decl* d = decls_parsen(&sh->arena, bi, bie, &nd, 1);
        /* Schluessel: Liste aus from / to / Prozent */
        const char* q = p;
        while (q < pe2) {
            q = skip_ws(q, pe2); if (q >= pe2) break;
            const char* te = q; while (te < pe2 && *te != ',' && !ist_ws(*te)) te++;
            int off = -1;
            if (css_ci_gleich(q, (int)(te - q), "from")) off = 0; else if (css_ci_gleich(q, (int)(te - q), "to")) off = 1000;
            else { int z; int g = css_zahl1000(q, te, &z); if (g && q[g] == '%') off = z / 100; }
            if (off >= 0 && off <= 1000 && k->nstops < 64 && nd > 0) { k->stops[k->nstops].off = off; k->stops[k->nstops].d = d; k->stops[k->nstops].nd = nd; k->nstops++; }
            q = te; while (q < pe2 && (*q == ',' || ist_ws(*q))) q++;
        }
        p = be;
    }
    /* nach Offset sortieren (stabil) */
    for (int i = 1; i < k->nstops; i++) { struct kfstop t = k->stops[i]; int j = i - 1; while (j >= 0 && k->stops[j].off > t.off) { k->stops[j + 1] = k->stops[j]; j--; } k->stops[j + 1] = t; }
    if (k->nstops) { k->next = sh->kfs; sh->kfs = k; }
}

/* CSS-Nesting: verschachtelte Regeln und @-Regeln im Rumpf werden zu flachen Regeln mit :is(Eltern)-Selektor. */
static void regeln_parsen(struct css_stylesheet* sh, const char* p, const char* e, struct media* media, int tiefe);

static const char* nest_selektor(struct css_stylesheet* sh, const char* par, int pl, const char* s, const char* se, int* outl) {
    while (s < se && ist_ws(*s)) s++;
    while (se > s && ist_ws(se[-1])) se--;
    int n = (int)(se - s);
    int amp = 0; for (int i = 0; i < n; i++) if (s[i] == '&') amp++;
    int cap = n + (amp ? amp : 1) * (pl + 6) + 8;
    char* buf = (char*)kmalloc((size_t)cap);
    if (!buf) return 0;
    int k = 0;
    if (!amp) {
        int rel = n > 0 && (s[0] == '>' || s[0] == '+' || s[0] == '~');
        memcpy(buf + k, ":is(", 4); k += 4; memcpy(buf + k, par, (size_t)pl); k += pl; buf[k++] = ')';
        if (!rel || 1) buf[k++] = ' ';
        memcpy(buf + k, s, (size_t)n); k += n;
    } else {
        for (int i = 0; i < n; i++) {
            if (s[i] == '&') { memcpy(buf + k, ":is(", 4); k += 4; memcpy(buf + k, par, (size_t)pl); k += pl; buf[k++] = ')'; }
            else buf[k++] = s[i];
        }
    }
    buf[k] = 0;
    const char* d = ar_dup(&sh->arena, buf, k);
    kfree(buf);
    *outl = k;
    return d;
}

static void regel_mit_nesting(struct css_stylesheet* sh, const char* sel, const char* sel_e, const char* body, const char* body_e, struct media* media, int tiefe) {
    regel_anlegen(sh, sel, sel_e, body, body_e, media);
    if (tiefe > 6) return;
    int hat = 0;
    for (const char* q = body; q < body_e; q++) if (*q == '{') { hat = 1; break; }
    if (!hat) return;
    int pl = (int)(sel_e - sel);
    const char* p = body;
    while (p < body_e) {
        p = skip_ws(p, body_e); if (p >= body_e) break;
        if (*p == ';' || *p == '}') { p++; continue; }
        char term; const char* pe = prelude_ende(p, body_e, &term);
        if (term != '{') { p = pe < body_e ? pe + 1 : body_e; continue; }
        const char* be = skip_block(pe, body_e);
        const char* in = pe + 1; const char* ine = (be > pe + 1 && be[-1] == '}') ? be - 1 : be;
        const char* pre_e = pe; while (pre_e > p && ist_ws(pre_e[-1])) pre_e--;
        if (*p == '@') {
            const char* ns = p + 1; const char* q = ns; while (q < pre_e && ist_ws(*q) == 0 && *q != '(') q++;
            int nl = (int)(q - ns);
            /* @media/@supports/@container/@layer: Deklarationen darin gelten fuer den Elternselektor */
            struct media* m2 = media; struct cq* sv_cq = p_cq; uint16_t sv_l = p_layer; char sv_n[96]; memcpy(sv_n, p_layer_name, sizeof sv_n);
            int ok = 1;
            if (css_ci_gleich(ns, nl, "media")) {
                struct media* m = (struct media*)ar_alloc(&sh->arena, (int)sizeof *m);
                if (m) { m->q = ar_dup(&sh->arena, q, (int)(pre_e - q)); m->ql = (int)(pre_e - q); m->parent = media; m->val = 1; m->next = sh->medias; sh->medias = m; m2 = m; }
            } else if (css_ci_gleich(ns, nl, "supports")) { ok = supports_eval(q, pre_e); }
            else if (css_ci_gleich(ns, nl, "container")) {
                struct cq* c = (struct cq*)ar_alloc(&sh->arena, (int)sizeof *c);
                if (c) {
                    const char* a = q; while (a < pre_e && ist_ws(*a)) a++;
                    c->name = 0;
                    if (a < pre_e && *a != '(' && !css_ci_praefix(a, (int)(pre_e - a), "not")) { const char* b = a; while (b < pre_e && !ist_ws(*b) && *b != '(') b++; if (!(b < pre_e && *b == '(')) { c->name = css_namenhash(a, (int)(b - a)); a = b; } }
                    c->q = ar_dup(&sh->arena, a, (int)(pre_e - a)); c->ql = (int)(pre_e - a); c->parent = p_cq; p_cq = c; g_cq_regeln = 1;
                }
            } else if (css_ci_gleich(ns, nl, "layer")) {
                const char* a = q; while (a < pre_e && ist_ws(*a)) a++;
                p_layer = (uint16_t)layer_rang(sh, a, (int)(pre_e - a));
                if (pre_e > a) { int ln = (int)(pre_e - a); int fl = (int)strlen(p_layer_name); if (fl + ln + 2 < (int)sizeof p_layer_name) { if (fl) p_layer_name[fl++] = '.'; memcpy(p_layer_name + fl, a, (size_t)ln); p_layer_name[fl + ln] = 0; } }
            } else ok = 0;
            if (ok) regel_mit_nesting(sh, sel, sel_e, in, ine, m2, tiefe + 1);
            p_cq = sv_cq; p_layer = sv_l; memcpy(p_layer_name, sv_n, sizeof sv_n);
        } else {
            /* Selektorliste des Kindes: jeder Teil einzeln */
            const char* s = p; int par = 0;
            for (const char* q = p; q <= pre_e; q++) {
                if (q < pre_e) { if (*q == '(' || *q == '[') par++; else if (*q == ')' || *q == ']') par--; }
                if (q == pre_e || (*q == ',' && par == 0)) {
                    int nl; const char* ns = nest_selektor(sh, sel, pl, s, q, &nl);
                    if (ns) regel_mit_nesting(sh, ns, ns + nl, in, ine, media, tiefe + 1);
                    s = q + 1;
                }
            }
        }
        p = be;
    }
}

static void regeln_parsen(struct css_stylesheet* sh, const char* p, const char* e, struct media* media, int tiefe) {
    if (tiefe > 8) return;
    while (p < e) {
        bg_hoeflich();
        p = skip_ws(p, e);
        if (p >= e) break;
        if (*p == '}') { p++; continue; }
        if (*p == '@') {
            const char* ns = ++p;
            while (p < e && ist_ident_z(*p)) p++;
            int nl = (int)(p - ns);
            char term;
            const char* pe = prelude_ende(p, e, &term);
            const char* pre = p;
            if (term == '{') {
                const char* be = skip_block(pe, e);
                const char* in = pe + 1; const char* ine = (be > pe + 1 && be[-1] == '}') ? be - 1 : be;
                if (css_ci_gleich(ns, nl, "media")) {
                    struct media* m = (struct media*)ar_alloc(&sh->arena, (int)sizeof *m);
                    if (m) {
                        m->q = ar_dup(&sh->arena, pre, (int)(pe - pre)); m->ql = (int)(pe - pre);
                        m->parent = media; m->val = 1; m->next = sh->medias; sh->medias = m;
                        regeln_parsen(sh, in, ine, m, tiefe + 1);
                    }
                } else if (css_ci_gleich(ns, nl, "property")) {
                    property_regel(pre, pe, in, ine);
                } else if (css_ci_gleich(ns, nl, "keyframes") || css_ci_gleich(ns, nl, "-webkit-keyframes")) {
                    kf_anlegen(sh, pre, pe, in, ine);
                } else if (css_ci_gleich(ns, nl, "supports")) {
                    if (supports_eval(pre, pe)) regeln_parsen(sh, in, ine, media, tiefe + 1);
                } else if (css_ci_gleich(ns, nl, "layer")) {
                    struct cq* sv_cq = p_cq; uint16_t sv_l = p_layer; char sv_n[96]; memcpy(sv_n, p_layer_name, sizeof sv_n);
                    const char* a = pre; while (a < pe && ist_ws(*a)) a++;
                    const char* b = pe; while (b > a && ist_ws(b[-1])) b--;
                    p_layer = (uint16_t)layer_rang(sh, a, (int)(b - a));
                    if (b > a) { int ln = (int)(b - a); int fl = (int)strlen(p_layer_name); if (fl + ln + 2 < (int)sizeof p_layer_name) { if (fl) p_layer_name[fl++] = '.'; memcpy(p_layer_name + fl, a, (size_t)ln); p_layer_name[fl + ln] = 0; } }
                    regeln_parsen(sh, in, ine, media, tiefe + 1);
                    p_cq = sv_cq; p_layer = sv_l; memcpy(p_layer_name, sv_n, sizeof sv_n);
                } else if (css_ci_gleich(ns, nl, "container")) {
                    struct cq* c = (struct cq*)ar_alloc(&sh->arena, (int)sizeof *c);
                    struct cq* sv_cq = p_cq;
                    if (c) {
                        const char* a = pre; while (a < pe && ist_ws(*a)) a++;
                        const char* b = pe; while (b > a && ist_ws(b[-1])) b--;
                        c->name = 0;
                        if (a < b && *a != '(' && !css_ci_praefix(a, (int)(b - a), "not")) { const char* t = a; while (t < b && !ist_ws(*t) && *t != '(') t++; if (!(t < b && *t == '(')) { c->name = css_namenhash(a, (int)(t - a)); a = t; } }
                        c->q = ar_dup(&sh->arena, a, (int)(b - a)); c->ql = (int)(b - a); c->parent = p_cq; p_cq = c; g_cq_regeln = 1;
                    }
                    regeln_parsen(sh, in, ine, media, tiefe + 1);
                    p_cq = sv_cq;
                } else if (css_ci_gleich(ns, nl, "document") || css_ci_gleich(ns, nl, "-moz-document")) {
                    regeln_parsen(sh, in, ine, media, tiefe + 1);
                }
                p = be;
            } else {
                if (css_ci_gleich(ns, nl, "layer")) {   /* @layer a, b, c;  legt nur die Reihenfolge fest */
                    const char* q = pre;
                    while (q < pe) {
                        q = skip_ws(q, pe); if (q >= pe) break;
                        const char* t = q; while (t < pe && *t != ',' && !ist_ws(*t)) t++;
                        if (t > q) layer_rang(sh, q, (int)(t - q));
                        q = t; while (q < pe && (*q == ',' || ist_ws(*q))) q++;
                    }
                }
                if (css_ci_gleich(ns, nl, "import") && sh->nimp < IMP_MAX) {
                    const char* q = css_ws(pre, pe);
                    const char* us = 0; int ul = 0;
                    if (css_ci_praefix(q, (int)(pe - q), "url(")) {
                        q += 4; q = css_ws(q, pe);
                        if (q < pe && (*q == '"' || *q == '\'')) { char qq = *q++; us = q; while (q < pe && *q != qq) q++; ul = (int)(q - us); }
                        else { us = q; while (q < pe && *q != ')' && !ist_ws(*q)) q++; ul = (int)(q - us); }
                    } else if (q < pe && (*q == '"' || *q == '\'')) { char qq = *q++; us = q; while (q < pe && *q != qq) q++; ul = (int)(q - us); }
                    if (us && ul > 0) {
                        sh->imp[sh->nimp] = ar_dup(&sh->arena, us, ul); sh->impl[sh->nimp] = ul; sh->nimp++;
                    }
                }
                p = pe < e ? pe + 1 : e;
            }
            continue;
        }
        char term;
        const char* pe = prelude_ende(p, e, &term);
        if (term == '{') {
            const char* be = skip_block(pe, e);
            const char* ine = (be > pe + 1 && be[-1] == '}') ? be - 1 : be;
            const char* se = pe;
            while (se > p && ist_ws(se[-1])) se--;
            regel_mit_nesting(sh, p, se, pe + 1, ine, media, 0);
            p = be;
        } else {
            p = pe < e ? pe + 1 : e;
        }
    }
}

struct css_stylesheet* css_parsen(const char* text) {
    struct css_stylesheet* sh = (struct css_stylesheet*)kmalloc(sizeof *sh);
    if (!sh) return 0;
    memset(sh, 0, sizeof *sh);
    p_cq = 0; p_layer = 0; p_layer_name[0] = 0;
    if (text) regeln_parsen(sh, text, text + strlen(text), 0, 0);
    return sh;
}

void css_stylesheet_freigeben(struct css_stylesheet* sh) {
    if (!sh) return;
    if (sh == g_autor) g_autor = 0;
    for (int i = 0; i < g_nss; i++) if (g_ssheets[i] == sh) { g_ssheets[i] = g_ssheets[--g_nss]; break; }
    ar_frei(&sh->arena);
    kfree(sh);
}

int css_import_holen(struct css_stylesheet* sh, int i, const char** url) {
    if (!sh || i < 0 || i >= sh->nimp) return 0;
    *url = sh->imp[i];
    return sh->impl[i];
}

static void medien_auswerten(struct css_stylesheet* sh) {
    if (!sh) return;
    /* Liste ist vom neuesten zum aeltesten; Eltern sind aelter -> von hinten auswerten ist noetig */
    int n = 0; for (struct media* m = sh->medias; m; m = m->next) n++;
    if (!n) return;
    struct media** arr = (struct media**)kmalloc(sizeof(struct media*) * (size_t)n);
    if (!arr) return;
    int i = 0; for (struct media* m = sh->medias; m; m = m->next) arr[i++] = m;
    for (i = n - 1; i >= 0; i--) {
        struct media* m = arr[i];
        int pv = m->parent ? m->parent->val : 1;
        m->val = (int8_t)(pv && mq_eval(m->q, m->q + m->ql));
    }
    kfree(arr);
}

void css_durchlauf_beginnen(struct css_stylesheet* autor) {
    if (!g_ua) g_ua = css_parsen(css_ua_text);
    g_autor = autor;
    ar_frei(&g_pass);
    g_root_px = CSS_Z(16);
    medien_auswerten(autor);
    for (int i = 0; i < g_nss; i++) medien_auswerten(g_ssheets[i]);
}

/* ─── Abgleich ─── */
static const char* attr_holen(struct dom_node* n, const char* name) {
    for (struct dom_attribut* a = n->attribute; a; a = a->naechstes) {
        const char* x = a->name; const char* y = name;
        while (*x && *x == *y) { x++; y++; }
        if (!*x && !*y) return a->wert;
    }
    return 0;
}

static int klasse_enthalten(const char* kl, const char* s, int sl) {
    while (*kl) {
        while (*kl && ist_ws(*kl)) kl++;
        const char* t = kl;
        while (*kl && !ist_ws(*kl)) kl++;
        if ((int)(kl - t) == sl && memcmp(t, s, (size_t)sl) == 0) return 1;
    }
    return 0;
}

static int str_gleich_ci(const char* a, int al, const char* b, int bl, int ci) {
    if (al != bl) return 0;
    for (int i = 0; i < al; i++) { char x = a[i], y = b[i]; if (ci) { x = klein(x); y = klein(y); } if (x != y) return 0; }
    return 1;
}

static struct dom_node* vorheriges_element(struct dom_node* n) {
    struct dom_node* p = n->eltern;
    if (!p) return 0;
    struct dom_node* last = 0;
    for (struct dom_node* c = p->erstes_kind; c && c != n; c = c->naechstes_geschwister) if (c->typ == DOM_ELEMENT) last = c;
    return last;
}

static struct dom_node* naechstes_element(struct dom_node* n) {
    for (struct dom_node* c = n->naechstes_geschwister; c; c = c->naechstes_geschwister) if (c->typ == DOM_ELEMENT) return c;
    return 0;
}

static int tag_gleich(struct dom_node* a, struct dom_node* b) { return strcmp(a->tag, b->tag) == 0; }

static int nth_passt(int a, int b, int idx) {
    if (a == 0) return idx == b;
    int d = idx - b;
    if (d % a != 0) return 0;
    return d / a >= 0;
}

static int cplx_match(const struct cplx* s, struct dom_node* n);

static int liste_passt(const struct cplx* l, struct dom_node* n) {
    for (; l; l = l->next) if (cplx_match(l, n)) return 1;
    return 0;
}

static int hat_passenden_nachfahren(const struct cplx* l, struct dom_node* n, int tiefe) {
    if (tiefe > 40) return 0;
    for (struct dom_node* c = n->erstes_kind; c; c = c->naechstes_geschwister) {
        if (c->typ != DOM_ELEMENT) continue;
        if (--g_budget < 0) return 0;
        if (liste_passt(l, c)) return 1;
        if (hat_passenden_nachfahren(l, c, tiefe + 1)) return 1;
    }
    return 0;
}

static int has_passt(const struct cplx* l, struct dom_node* n) {
    for (; l; l = l->next) {
        int comb = l->parts[0].comb;
        if (comb == '>') {
            for (struct dom_node* c = n->erstes_kind; c; c = c->naechstes_geschwister) if (c->typ == DOM_ELEMENT && cplx_match(l, c)) return 1;
        } else if (comb == '+') {
            struct dom_node* c = naechstes_element(n); if (c && cplx_match(l, c)) return 1;
        } else if (comb == '~') {
            for (struct dom_node* c = naechstes_element(n); c; c = naechstes_element(c)) if (cplx_match(l, c)) return 1;
        } else {
            struct cplx one = *l; one.next = 0;
            if (hat_passenden_nachfahren(&one, n, 0)) return 1;
        }
    }
    return 0;
}

static int ist_formfeld_tag(struct dom_node* n) {
    return !strcmp(n->tag, "input") || !strcmp(n->tag, "button") || !strcmp(n->tag, "select") || !strcmp(n->tag, "textarea") ||
           !strcmp(n->tag, "fieldset") || !strcmp(n->tag, "optgroup") || !strcmp(n->tag, "option");
}

static struct dom_node* g_host_ziel;   /* Schattenwurzel-Durchlauf: der Host, dessen Stylesheet gerade ausgewertet wird */
static int g_pass_art;                  /* 0 normal, 1 nur :host-Regeln, 2 nur ::slotted-Regeln */
static int liste_passt(const struct cplx* l, struct dom_node* n);
static int pseudo_passt(const struct cond* cd, struct dom_node* n) {
    switch (cd->pc) {
    case PC_HOST: return g_host_ziel == n;
    case PC_HOST_FN: return g_host_ziel == n && liste_passt(cd->sub, n);
    case PC_HOST_CTX: {
        if (g_host_ziel != n) return 0;
        for (struct dom_node* p = n; p; ) {
            if (p->typ == DOM_ELEMENT && !(p->sflag & SF_ROOT) && liste_passt(cd->sub, p)) return 1;
            struct dom_node* q = p->eltern; if (q && (q->sflag & SF_ROOT)) q = q->shadow; p = q;
        }
        return 0; }
    case PC_SLOTTED: return (n->sflag & SF_FLAT) && n->fparent && !strcmp(n->fparent->tag, "slot") && liste_passt(cd->sub, n);
    case PC_FIRST_CHILD: return vorheriges_element(n) == 0;
    case PC_LAST_CHILD: return naechstes_element(n) == 0;
    case PC_ONLY_CHILD: return vorheriges_element(n) == 0 && naechstes_element(n) == 0;
    case PC_NTH_CHILD: case PC_NTH_LAST_CHILD: case PC_NTH_OF_TYPE: case PC_NTH_LAST_OF_TYPE: {
        int of_type = cd->pc == PC_NTH_OF_TYPE || cd->pc == PC_NTH_LAST_OF_TYPE;
        int rev = cd->pc == PC_NTH_LAST_CHILD || cd->pc == PC_NTH_LAST_OF_TYPE;
        int idx = 1;
        if (!rev) { for (struct dom_node* c = n->eltern ? n->eltern->erstes_kind : 0; c && c != n; c = c->naechstes_geschwister) if (c->typ == DOM_ELEMENT && (!of_type || tag_gleich(c, n))) idx++; }
        else { for (struct dom_node* c = n->naechstes_geschwister; c; c = c->naechstes_geschwister) if (c->typ == DOM_ELEMENT && (!of_type || tag_gleich(c, n))) idx++; }
        return nth_passt(cd->a, cd->b, idx);
    }
    case PC_FIRST_OF_TYPE: case PC_LAST_OF_TYPE: case PC_ONLY_OF_TYPE: {
        int vor = 0, nach = 0;
        for (struct dom_node* c = n->eltern ? n->eltern->erstes_kind : 0; c && c != n; c = c->naechstes_geschwister) if (c->typ == DOM_ELEMENT && tag_gleich(c, n)) { vor = 1; break; }
        for (struct dom_node* c = n->naechstes_geschwister; c; c = c->naechstes_geschwister) if (c->typ == DOM_ELEMENT && tag_gleich(c, n)) { nach = 1; break; }
        return cd->pc == PC_FIRST_OF_TYPE ? !vor : cd->pc == PC_LAST_OF_TYPE ? !nach : (!vor && !nach);
    }
    case PC_EMPTY:
        for (struct dom_node* c = n->erstes_kind; c; c = c->naechstes_geschwister) {
            if (c->typ == DOM_ELEMENT) return 0;
            if (c->typ == DOM_TEXT && c->text && c->text[0]) return 0;
        }
        return 1;
    case PC_ROOT: return n->eltern && n->eltern->typ == DOM_DOKUMENT;
    case PC_LINK: return (!strcmp(n->tag, "a") || !strcmp(n->tag, "area")) && attr_holen(n, "href");
    case PC_VISITED: return (!strcmp(n->tag, "a") || !strcmp(n->tag, "area")) && attr_holen(n, "href") && css_besucht_fn && css_besucht_fn(n);
    case PC_UNVISITED: return (!strcmp(n->tag, "a") || !strcmp(n->tag, "area")) && attr_holen(n, "href") && !(css_besucht_fn && css_besucht_fn(n));
    case PC_CHECKED: {
        if (!strcmp(n->tag, "input")) {
            const char* t = attr_holen(n, "type");
            if (t && (css_ci_gleich(t, (int)strlen(t), "checkbox") || css_ci_gleich(t, (int)strlen(t), "radio")))
                return n->form ? form_haken_lesen(n) : attr_holen(n, "checked") != 0;
            return 0;
        }
        if (!strcmp(n->tag, "option")) return attr_holen(n, "selected") != 0;
        return 0;
    }
    case PC_POPOVER: return attr_holen(n, "data-w95-po") != 0;
    case PC_MODAL: return attr_holen(n, "data-w95-modal") != 0;
    case PC_FULLSCREEN: return attr_holen(n, "data-w95-fs") != 0;
    case PC_OFFEN: return (!strcmp(n->tag, "dialog") || !strcmp(n->tag, "details")) && attr_holen(n, "open") != 0;
    case PC_DISABLED: return ist_formfeld_tag(n) && attr_holen(n, "disabled");
    case PC_ENABLED: return ist_formfeld_tag(n) && !attr_holen(n, "disabled");
    case PC_REQUIRED: return ist_formfeld_tag(n) && attr_holen(n, "required");
    case PC_OPTIONAL: return (!strcmp(n->tag, "input") || !strcmp(n->tag, "select") || !strcmp(n->tag, "textarea")) && !attr_holen(n, "required");
    case PC_PLACEHOLDER: {
        if (strcmp(n->tag, "input") && strcmp(n->tag, "textarea")) return 0;
        if (!attr_holen(n, "placeholder")) return 0;
        const char* v = n->form ? form_wert_lesen(n) : attr_holen(n, "value");
        return !v || !v[0];
    }
    case PC_ALWAYS: return 1;
    case PC_VALID: case PC_INVALID: case PC_USER_VALID: case PC_USER_INVALID: {
        int ok;
        if (!strcmp(n->tag, "form")) { struct dom_node* l[1]; ok = val_formular(n, 0, l, 1) == 0; }
        else if (val_pruefbar(n)) { ok = val_flags(n, 0, 0) == 0; if ((cd->pc == PC_USER_VALID || cd->pc == PC_USER_INVALID) && !form_nutzer_geaendert(n)) return 0; }
        else return 0;
        return (cd->pc == PC_VALID || cd->pc == PC_USER_VALID) ? ok : !ok;
    }
    case PC_IN_RANGE: case PC_OUT_OF_RANGE: {
        if (!val_hat_bereich(n)) return 0;
        unsigned fl = val_flags(n, 0, 0); int aus = (fl & (VAL_UNTER | VAL_UEBER)) != 0;
        return cd->pc == PC_OUT_OF_RANGE ? aus : !aus;
    }
    case PC_HOVER: return ist_oder_unter(css_z_hover, n);     /* n ist das Ziel selbst oder ein Vorfahr des Ziels */
    case PC_ACTIVE: return ist_oder_unter(css_z_active, n);
    case PC_FOCUS: case PC_FOCUS_VISIBLE: return form_fokus && n == form_fokus;
    case PC_FOCUS_WITHIN: return form_fokus && ist_oder_unter(form_fokus, n);
    case PC_READ_WRITE: return (!strcmp(n->tag, "input") || !strcmp(n->tag, "textarea")) && !attr_holen(n, "readonly") && !attr_holen(n, "disabled");
    case PC_READ_ONLY: return !((!strcmp(n->tag, "input") || !strcmp(n->tag, "textarea")) && !attr_holen(n, "readonly") && !attr_holen(n, "disabled"));
    default: return 0;
    }
}

static int comp_match(const struct comp* c, struct dom_node* n) {
    if (c->taglen) {
        int tl = (int)strlen(n->tag);
        if (tl != c->taglen) return 0;
        for (int i = 0; i < tl; i++) if (n->tag[i] != klein(c->tag[i])) return 0;
    }
    for (int i = 0; i < c->ncond; i++) {
        const struct cond* cd = &c->conds[i];
        switch (cd->t) {
        case CT_ID: { const char* v = attr_holen(n, "id"); if (!v || (int)strlen(v) != cd->sl || memcmp(v, cd->s, (size_t)cd->sl)) return 0; break; }
        case CT_CLASS: { const char* v = attr_holen(n, "class"); if (!v || !klasse_enthalten(v, cd->s, cd->sl)) return 0; break; }
        case CT_ATTR: {
            const char* v = attr_holen(n, cd->s);
            if (!v) return 0;
            if (cd->op == 0) break;
            int vl = (int)strlen(v);
            switch (cd->op) {
            case 1: if (!str_gleich_ci(v, vl, cd->s2, cd->sl2, cd->ci)) return 0; break;
            case 2: {
                int ok = 0; const char* q = v;
                while (*q) { while (*q && ist_ws(*q)) q++; const char* t = q; while (*q && !ist_ws(*q)) q++; if (q > t && str_gleich_ci(t, (int)(q - t), cd->s2, cd->sl2, cd->ci)) { ok = 1; break; } }
                if (!ok || cd->sl2 == 0) { return 0; }
                break;
            }
            case 3: if (!(str_gleich_ci(v, vl, cd->s2, cd->sl2, cd->ci) || (vl > cd->sl2 && v[cd->sl2] == '-' && str_gleich_ci(v, cd->sl2, cd->s2, cd->sl2, cd->ci)))) return 0; break;
            case 4: if (cd->sl2 == 0 || vl < cd->sl2 || !str_gleich_ci(v, cd->sl2, cd->s2, cd->sl2, cd->ci)) return 0; break;
            case 5: if (cd->sl2 == 0 || vl < cd->sl2 || !str_gleich_ci(v + vl - cd->sl2, cd->sl2, cd->s2, cd->sl2, cd->ci)) return 0; break;
            case 6: {
                if (cd->sl2 == 0) return 0;
                int ok = 0;
                for (int k = 0; k + cd->sl2 <= vl; k++) if (str_gleich_ci(v + k, cd->sl2, cd->s2, cd->sl2, cd->ci)) { ok = 1; break; }
                if (!ok) { return 0; }
                break;
            }
            }
            break;
        }
        case CT_PSEUDO: if (!pseudo_passt(cd, n)) return 0; break;
        case CT_NOT: if (liste_passt(cd->sub, n)) return 0; break;
        case CT_IS: if (!liste_passt(cd->sub, n)) return 0; break;
        case CT_HAS: if (!has_passt(cd->sub, n)) return 0; break;
        default: return 0;
        }
    }
    return 1;
}

static int comp_hat_host(const struct comp* c) { for (int i = 0; i < c->ncond; i++) if (c->conds[i].t == CT_PSEUDO && (c->conds[i].pc == PC_HOST || c->conds[i].pc == PC_HOST_FN || c->conds[i].pc == PC_HOST_CTX)) return 1; return 0; }
static int match_links(const struct cplx* s, int i, struct dom_node* n) {
    if (--g_budget < 0) return 0;
    if (!comp_match(&s->parts[i], n)) return 0;
    if (i == 0) return 1;
    switch (s->parts[i].comb) {
    case '>': { struct dom_node* p = n->eltern; if (p && (p->sflag & SF_ROOT)) return comp_hat_host(&s->parts[i - 1]) && p->shadow && match_links(s, i - 1, p->shadow); return p && p->typ == DOM_ELEMENT && match_links(s, i - 1, p); }
    case '+': { struct dom_node* p = vorheriges_element(n); return p && match_links(s, i - 1, p); }
    case '~': {
        struct dom_node* par = n->eltern; if (!par) return 0;
        for (struct dom_node* c = par->erstes_kind; c && c != n; c = c->naechstes_geschwister) if (c->typ == DOM_ELEMENT && match_links(s, i - 1, c)) return 1;
        return 0;
    }
    default:
        for (struct dom_node* p = n->eltern; p && p->typ == DOM_ELEMENT; p = p->eltern) {
            if (g_budget < 0) return 0;
            if (p->sflag & SF_ROOT) { return comp_hat_host(&s->parts[i - 1]) && p->shadow && match_links(s, i - 1, p->shadow); }
            if (match_links(s, i - 1, p)) return 1;
        }
        return 0;
    }
}

static int cplx_match(const struct cplx* s, struct dom_node* n) {
    return match_links(s, s->nparts - 1, n);
}

/* passt e zu allen Bedingungen der Komponente, die NICHT vom Zustand abhaengen? (bewusst grosszuegig) */
static int comp_locker(const struct comp* k, struct dom_node* n) {
    if (k->taglen) {
        struct comp t = *k; t.ncond = 0;
        if (!comp_match(&t, n)) return 0;
    }
    for (int i = 0; i < k->ncond; i++) {
        if (cond_zustaende(&k->conds[i])) continue;
        struct comp t; t.tag = 0; t.taglen = 0; t.comb = 0; t.ncond = 1; t.conds = &k->conds[i];
        g_budget = 2000;
        if (!comp_match(&t, n)) return 0;
    }
    return 1;
}
static int blatt_art(const struct css_stylesheet* sh, struct dom_node* e, int zustaende) {
    int art = 0;
    for (const struct zsel* z = sh ? sh->zsels : 0; z; z = z->next) {
        const struct cplx* c = z->c;
        for (int k = 0; k < c->nparts; k++) {
            const struct comp* p = &c->parts[k];
            if (!(comp_zustaende(p) & zustaende)) continue;
            /* :has(...:hover) -- betroffen ist ein Vorfahr, nicht e selbst */
            for (int i = 0; i < p->ncond; i++) if (p->conds[i].t == CT_HAS && (cond_zustaende(&p->conds[i]) & zustaende)) {
                for (const struct cplx* l = p->conds[i].sub; l; l = l->next)
                    if (comp_locker(&l->parts[l->nparts - 1], e)) art |= ZA_VOLL;
            }
            if (!comp_locker(p, e)) continue;
            if (k == c->nparts - 1) art |= ZA_SELBST;
            else if (c->parts[k + 1].comb == '+' || c->parts[k + 1].comb == '~') art |= ZA_GESCHW;
            else art |= ZA_UNTER;
        }
    }
    return art;
}
int css_zustand_art(struct css_stylesheet* autor, struct dom_node* e, int zustaende) {
    return blatt_art(g_ua, e, zustaende) | blatt_art(autor, e, zustaende);
}

/* ─── Treffer sammeln ─── */
struct mt { const struct rule* r; uint64_t key; uint32_t rank; };
#define MT_MAX 320

/* @container style(--x: wert): Abfrage gegen die berechneten eigenen Eigenschaften des Containers (Elternelement bzw. naechster benannter Vorfahre).
 * Grammatik: [not] Term {and|or Term}; Term = style( Bedingung ) | ( Bedingung ) | --name[: wert]. Gleichheit nach Abschneiden von Leerraum und "!important". */
static const char* sq_zu(const char* p, const char* e) {       /* p zeigt hinter "(" -> hinter die schliessende Klammer */
    int d = 1; while (p < e && d) { if (*p == '(') d++; else if (*p == ')') d--; p++; } return p;
}
static int sq_cond(const char* s, const char* e, const struct css_var* vars, int tiefe);
static int sq_deklaration(const char* s, const char* e, const struct css_var* vars) {
    while (s < e && ist_ws(*s)) s++; while (e > s && ist_ws(e[-1])) e--;
    const char* k = s; while (k < e && *k != ':') k++;
    const char* ne = k; while (ne > s && ist_ws(ne[-1])) ne--;
    const struct css_var* v = vars; int nl = (int)(ne - s);
    for (; v; v = v->next) if (v->name_len == nl && memcmp(v->name, s, (size_t)nl) == 0) break;
    if (k >= e) return v && v->val_len > 0;                      /* style(--x): gesetzt */
    const char* w = k + 1; while (w < e && ist_ws(*w)) w++;
    if (!v) return 0;
    const char* a = v->val; int al = v->val_len;
    while (al > 0 && ist_ws(*a)) { a++; al--; } while (al > 0 && ist_ws(a[al - 1])) al--;
    int bl = (int)(e - w);
    for (int i = 0; i + 10 <= bl; i++) if (w[i] == '!' && css_ci_praefix(w + i, bl - i, "!important")) { bl = i; break; }
    while (bl > 0 && ist_ws(w[bl - 1])) bl--;
    return al == bl && memcmp(a, w, (size_t)al) == 0;
}
static int sq_term(const char** pp, const char* e, const struct css_var* vars, int tiefe) {
    const char* p = *pp; while (p < e && ist_ws(*p)) p++;
    int r = 0;
    if (tiefe > 6) { *pp = e; return 0; }
    if (css_ci_praefix(p, (int)(e - p), "not") && p + 3 < e && (ist_ws(p[3]) || p[3] == '(')) { p += 3; *pp = p; return !sq_term(pp, e, vars, tiefe + 1); }
    if (css_ci_praefix(p, (int)(e - p), "style(")) { const char* in = p + 6; const char* z = sq_zu(in, e); r = sq_cond(in, z - 1, vars, tiefe + 1); p = z; }
    else if (p < e && *p == '(') { const char* in = p + 1; const char* z = sq_zu(in, e); r = sq_cond(in, z - 1, vars, tiefe + 1); p = z; }
    else { const char* q = p; while (q < e && !(ist_ws(*q) && 0)) q++; r = sq_deklaration(p, q, vars); p = q; }
    *pp = p; return r;
}
static int sq_cond(const char* s, const char* e, const struct css_var* vars, int tiefe) {
    while (s < e && ist_ws(*s)) s++;
    if (s < e && s[0] == '-' && s[1] == '-') return sq_deklaration(s, e, vars);
    const char* p = s; int r = sq_term(&p, e, vars, tiefe);
    for (;;) {
        while (p < e && ist_ws(*p)) p++;
        if (p >= e) break;
        int und = css_ci_praefix(p, (int)(e - p), "and"), oder = css_ci_praefix(p, (int)(e - p), "or");
        if (!und && !oder) break;
        p += und ? 3 : 2;
        int t = sq_term(&p, e, vars, tiefe);
        r = und ? (r && t) : (r || t);
    }
    return r;
}
static int sq_ist(const char* a, int l) { return css_ci_praefix(a, l, "style(") || (css_ci_praefix(a, l, "not") && l > 4 && css_ci_praefix(a + 3 + (ist_ws(a[3]) ? 1 : 0), l - 4, "style(")); }

/* @container: naechster Vorfahre mit passendem container-type/-name, Abfrage gegen seine zuletzt gemessene Groesse */
static int cq_passt(const struct cq* q, struct dom_node* n) {
    for (; q; q = q->parent) {
        const char* a = q->q; int l = q->ql;
        while (l > 0 && ist_ws(*a)) { a++; l--; }
        int stilq = l > 0 && sq_ist(a, l);
        struct dom_node* c = 0;
        for (struct dom_node* p = n->eltern; p; p = p->eltern) {
            if (p->typ != DOM_ELEMENT) continue;
            if (stilq) { if (q->name && p->stil.cq_name[0] != q->name && p->stil.cq_name[1] != q->name) continue; c = p; break; }
            if (!p->stil.cq_typ) continue;
            if (q->name && p->stil.cq_name[0] != q->name && p->stil.cq_name[1] != q->name) continue;
            c = p; break;
        }
        if (!c) return 0;
        int r = 0;
        if (stilq) { const char* pp = a; r = sq_term(&pp, a + l, c->stil.vars, 0); { while (pp < a + l && ist_ws(*pp)) pp++; if (pp < a + l) r = sq_cond(a, a + l, c->stil.vars, 0); } }
        else {
            c->cq_used = 1; c->cq_uw = c->cq_mw; c->cq_uh = c->cq_mh;
            int sw = g_vw, sh2 = g_vh;
            g_vw = c->cq_mw > 0 ? c->cq_mw : 1; g_vh = c->cq_mh > 0 ? c->cq_mh : 1;
            if (l > 0) r = mq_eval(a, a + l);
            g_vw = sw; g_vh = sh2;
        }
        if (!r) return 0;
    }
    return 1;
}

static int sammeln(struct css_stylesheet* sh, struct dom_node* n, int pseudo, struct mt* out, int cnt) {
    if (!sh) return cnt;
    #define PRUEFEN(KETTE) for (struct cplx* c = (KETTE); c; c = c->bnext) { \
        if (c->pseudo != pseudo) continue; \
        if (g_pass_art == 0 ? c->hflag != 0 : (c->hflag & g_pass_art) == 0) continue; \
        if (c->media && !c->media->val) continue; \
        if (cnt >= MT_MAX) return cnt; \
        g_budget = 3000; \
        if (cplx_match(c, n) && (!c->cq || cq_passt(c->cq, n))) { out[cnt].r = c->rule; out[cnt].key = ((uint64_t)c->spec << 32) | c->order; out[cnt].rank = c->rule->layer ? c->rule->layer : 0xFFFFu; cnt++; } }
    const char* id = attr_holen(n, "id");
    if (id && id[0]) { PRUEFEN(sh->b_id[hash_bytes(id, (int)strlen(id), 0) & (BK - 1)]) }
    const char* kl = attr_holen(n, "class");
    if (kl) {
        const char* q = kl;
        while (*q) {
            while (*q && ist_ws(*q)) q++;
            const char* t = q; while (*q && !ist_ws(*q)) q++;
            if (q > t) { PRUEFEN(sh->b_cls[hash_bytes(t, (int)(q - t), 0) & (BK - 1)]) }
        }
    }
    { int tl = (int)strlen(n->tag); if (tl) { PRUEFEN(sh->b_tag[hash_bytes(n->tag, tl, 1) & (BK - 1)]) } }
    PRUEFEN(sh->b_all)
    #undef PRUEFEN
    return cnt;
}

static void mt_sortieren(struct mt* a, int n) {
    for (int i = 1; i < n; i++) {
        struct mt x = a[i]; int j = i - 1;
        while (j >= 0 && (a[j].rank > x.rank || (a[j].rank == x.rank && a[j].key > x.key))) { a[j + 1] = a[j]; j--; }
        a[j + 1] = x;
    }
}

/* ─── Darstellungsattribute (bgcolor, width, align, ...) ─── */
struct hint { struct decl d[28]; int n; char buf[900]; int bo; };

static void hint_add(struct hint* h, const char* prop, const char* val, int vl) {
    if (h->n >= 28 || h->bo + vl + 1 > (int)sizeof h->buf) return;
    int id = css_prop_id(prop, (int)strlen(prop));
    if (id == P_NONE) return;
    struct decl* d = &h->d[h->n++];
    memset(d, 0, sizeof *d);
    d->prop = (uint16_t)id;
    memcpy(h->buf + h->bo, val, (size_t)vl);
    d->val = h->buf + h->bo; d->vlen = vl;
    h->bo += vl;
    h->buf[h->bo++] = 0;
}
static void hint_s(struct hint* h, const char* prop, const char* val) { hint_add(h, prop, val, (int)strlen(val)); }

/* Zahl oder Prozent -> Laenge */
static void hint_laenge(struct hint* h, const char* prop, const char* v) {
    while (*v && ist_ws(*v)) v++;
    if (!(*v >= '0' && *v <= '9') && *v != '.') return;
    char t[24]; int n = 0;
    while (v[n] && ((v[n] >= '0' && v[n] <= '9') || v[n] == '.') && n < 14) { t[n] = v[n]; n++; }
    if (v[n] == '%') { t[n++] = '%'; }
    else { t[n++] = 'p'; t[n++] = 'x'; }
    hint_add(h, prop, t, n);
}

static void hint_farbe(struct hint* h, const char* prop, const char* v) {
    while (*v && ist_ws(*v)) v++;
    int l = (int)strlen(v);
    uint32_t c;
    if (css_farbe(v, v + l, &c) == l) { hint_add(h, prop, v, l); return; }
    /* "ffffff" ohne # */
    int hex = (l == 6 || l == 3);
    for (int i = 0; i < l && hex; i++) { char x = v[i]; if (!((x >= '0' && x <= '9') || (x >= 'a' && x <= 'f') || (x >= 'A' && x <= 'F'))) hex = 0; }
    if (hex) { char t[10]; t[0] = '#'; memcpy(t + 1, v, (size_t)l); hint_add(h, prop, t, l + 1); }
}

static int zahl_attr(const char* v) {
    while (*v && ist_ws(*v)) v++;
    int neg = 0, x = 0, any = 0;
    if (*v == '-') { neg = 1; v++; } else if (*v == '+') v++;
    while (*v >= '0' && *v <= '9') { x = x * 10 + (*v - '0'); v++; any = 1; if (x > 100000) break; }
    return any ? (neg ? -x : x) : 0;
}

static struct dom_node* tabelle_von(struct dom_node* n) {
    for (struct dom_node* p = n->eltern; p; p = p->eltern) {
        if (p->typ != DOM_ELEMENT) return 0;
        if (!strcmp(p->tag, "table")) return p;
    }
    return 0;
}

static void hints_erzeugen(struct dom_node* n, struct hint* h) {
    h->n = 0; h->bo = 0;
    if (!n->attribute) return;
    const char* t = n->tag;
    const char* v;
    int is_table = !strcmp(t, "table"), is_cell = !strcmp(t, "td") || !strcmp(t, "th");
    int is_img = !strcmp(t, "img") || !strcmp(t, "video") || !strcmp(t, "canvas") || !strcmp(t, "iframe") || !strcmp(t, "embed") || !strcmp(t, "object") || !strcmp(t, "svg");
    if ((v = attr_holen(n, "hidden")) && strcmp(t, "input")) { /* UA-Regel [hidden] */ }
    if ((v = attr_holen(n, "bgcolor")) && (is_table || is_cell || !strcmp(t, "tr") || !strcmp(t, "body") || !strcmp(t, "tbody") || !strcmp(t, "thead") || !strcmp(t, "tfoot") || !strcmp(t, "div") || !strcmp(t, "font")))
        hint_farbe(h, "background-color", v);
    if (!strcmp(t, "body")) {
        if ((v = attr_holen(n, "text"))) hint_farbe(h, "color", v);
        const char* a;
        if ((a = attr_holen(n, "leftmargin")) || (a = attr_holen(n, "marginwidth"))) { char b[16]; int k = zahl_attr(a); int l = 0; b[l++] = 0; (void)b; char tt[16]; int tl = 0; int x = k; if (x < 0) x = 0; char dg[12]; int dn = 0; do { dg[dn++] = (char)('0' + x % 10); x /= 10; } while (x); while (dn) tt[tl++] = dg[--dn]; tt[tl++] = 'p'; tt[tl++] = 'x'; hint_add(h, "margin-left", tt, tl); hint_add(h, "margin-right", tt, tl); }
        if ((a = attr_holen(n, "topmargin")) || (a = attr_holen(n, "marginheight"))) { char tt[16]; int tl = 0; int x = zahl_attr(a); if (x < 0) x = 0; char dg[12]; int dn = 0; do { dg[dn++] = (char)('0' + x % 10); x /= 10; } while (x); while (dn) tt[tl++] = dg[--dn]; tt[tl++] = 'p'; tt[tl++] = 'x'; hint_add(h, "margin-top", tt, tl); hint_add(h, "margin-bottom", tt, tl); }
    }
    if ((v = attr_holen(n, "width")) && (is_table || is_cell || is_img || !strcmp(t, "col") || !strcmp(t, "hr") || !strcmp(t, "td") || !strcmp(t, "input") || !strcmp(t, "colgroup"))) {
        if (strcmp(t, "input") || 1) hint_laenge(h, "width", v);
    }
    if ((v = attr_holen(n, "height")) && (is_table || is_cell || is_img || !strcmp(t, "tr"))) hint_laenge(h, "height", v);
    if ((v = attr_holen(n, "align"))) {
        int l = (int)strlen(v);
        if (is_img && !strcmp(t, "img")) {
            if (css_ci_gleich(v, l, "left")) hint_s(h, "float", "left");
            else if (css_ci_gleich(v, l, "right")) hint_s(h, "float", "right");
            else if (css_ci_gleich(v, l, "middle")) hint_s(h, "vertical-align", "middle");
            else if (css_ci_gleich(v, l, "top")) hint_s(h, "vertical-align", "top");
            else if (css_ci_gleich(v, l, "bottom")) hint_s(h, "vertical-align", "bottom");
        } else if (is_table) {
            if (css_ci_gleich(v, l, "center")) { hint_s(h, "margin-left", "auto"); hint_s(h, "margin-right", "auto"); }
            else if (css_ci_gleich(v, l, "left")) hint_s(h, "float", "left");
            else if (css_ci_gleich(v, l, "right")) hint_s(h, "float", "right");
        } else if (!strcmp(t, "hr")) {
            if (css_ci_gleich(v, l, "left")) { hint_s(h, "margin-left", "0"); hint_s(h, "margin-right", "auto"); }
            else if (css_ci_gleich(v, l, "right")) { hint_s(h, "margin-left", "auto"); hint_s(h, "margin-right", "0"); }
        } else if (!is_img) {
            if (css_ci_gleich(v, l, "center") || css_ci_gleich(v, l, "middle")) hint_s(h, "text-align", "center");
            else if (css_ci_gleich(v, l, "left")) hint_s(h, "text-align", "left");
            else if (css_ci_gleich(v, l, "right")) hint_s(h, "text-align", "right");
            else if (css_ci_gleich(v, l, "justify")) hint_s(h, "text-align", "justify");
        }
    }
    if ((v = attr_holen(n, "valign")) && (is_cell || !strcmp(t, "tr") || !strcmp(t, "tbody") || !strcmp(t, "thead") || !strcmp(t, "tfoot"))) {
        int l = (int)strlen(v);
        if (css_ci_gleich(v, l, "top")) hint_s(h, "vertical-align", "top");
        else if (css_ci_gleich(v, l, "bottom")) hint_s(h, "vertical-align", "bottom");
        else if (css_ci_gleich(v, l, "middle")) hint_s(h, "vertical-align", "middle");
        else if (css_ci_gleich(v, l, "baseline")) hint_s(h, "vertical-align", "baseline");
    }
    if (is_cell && attr_holen(n, "nowrap")) hint_s(h, "white-space", "nowrap");
    if (is_cell) {
        if ((v = attr_holen(n, "colspan"))) { char tt[12]; int x = zahl_attr(v); if (x < 1) x = 1; int l = 0; char dg[12]; int dn = 0; do { dg[dn++] = (char)('0' + x % 10); x /= 10; } while (x); while (dn) tt[l++] = dg[--dn]; hint_add(h, "-colspan", tt, l); }
        if ((v = attr_holen(n, "rowspan"))) { char tt[12]; int x = zahl_attr(v); if (x < 1) x = 1; int l = 0; char dg[12]; int dn = 0; do { dg[dn++] = (char)('0' + x % 10); x /= 10; } while (x); while (dn) tt[l++] = dg[--dn]; hint_add(h, "-rowspan", tt, l); }
        struct dom_node* tb = tabelle_von(n);
        if (tb) {
            const char* cp = attr_holen(tb, "cellpadding");
            if (cp) { char tt[16]; int x = zahl_attr(cp); if (x < 0) x = 0; int l = 0; char dg[12]; int dn = 0; do { dg[dn++] = (char)('0' + x % 10); x /= 10; } while (x); while (dn) tt[l++] = dg[--dn]; tt[l++] = 'p'; tt[l++] = 'x'; hint_add(h, "padding", tt, l); }
            const char* bd = attr_holen(tb, "border");
            if (bd && zahl_attr(bd) > 0) hint_s(h, "border", "1px inset #808080");
        }
    }
    if (is_table) {
        if ((v = attr_holen(n, "cellspacing"))) { char tt[16]; int x = zahl_attr(v); if (x < 0) x = 0; int l = 0; char dg[12]; int dn = 0; do { dg[dn++] = (char)('0' + x % 10); x /= 10; } while (x); while (dn) tt[l++] = dg[--dn]; tt[l++] = 'p'; tt[l++] = 'x'; hint_add(h, "border-spacing", tt, l); }
        if ((v = attr_holen(n, "border"))) { int x = zahl_attr(v); if (x > 0) { char tt[40]; int l = 0; char dg[12]; int dn = 0; int y = x; do { dg[dn++] = (char)('0' + y % 10); y /= 10; } while (y); while (dn) tt[l++] = dg[--dn]; memcpy(tt + l, "px outset #808080", 17); l += 17; hint_add(h, "border", tt, l); } }
    }
    if (!strcmp(t, "img") || is_img) {
        if ((v = attr_holen(n, "hspace"))) { char tt[16]; int x = zahl_attr(v); if (x < 0) x = 0; int l = 0; char dg[12]; int dn = 0; do { dg[dn++] = (char)('0' + x % 10); x /= 10; } while (x); while (dn) tt[l++] = dg[--dn]; tt[l++] = 'p'; tt[l++] = 'x'; hint_add(h, "margin-left", tt, l); hint_add(h, "margin-right", tt, l); }
        if ((v = attr_holen(n, "vspace"))) { char tt[16]; int x = zahl_attr(v); if (x < 0) x = 0; int l = 0; char dg[12]; int dn = 0; do { dg[dn++] = (char)('0' + x % 10); x /= 10; } while (x); while (dn) tt[l++] = dg[--dn]; tt[l++] = 'p'; tt[l++] = 'x'; hint_add(h, "margin-top", tt, l); hint_add(h, "margin-bottom", tt, l); }
        if (!strcmp(t, "img") && (v = attr_holen(n, "border"))) { int x = zahl_attr(v); if (x > 0) { char tt[24]; int l = 0; char dg[12]; int dn = 0; do { dg[dn++] = (char)('0' + x % 10); x /= 10; } while (x); while (dn) tt[l++] = dg[--dn]; memcpy(tt + l, "px solid", 8); l += 8; hint_add(h, "border", tt, l); } }
    }
    if (!strcmp(t, "font")) {
        if ((v = attr_holen(n, "color"))) hint_farbe(h, "color", v);
        if ((v = attr_holen(n, "face"))) hint_add(h, "font-family", v, (int)strlen(v));
        if ((v = attr_holen(n, "size"))) {
            static const char* const S[] = { "x-small", "small", "medium", "large", "x-large", "xx-large", "xxx-large" };
            int x = zahl_attr(v);
            if (v[0] == '+' || v[0] == '-') x += 3;
            if (x < 1) x = 1;
            if (x > 7) x = 7;
            hint_s(h, "font-size", S[x - 1]);
        }
    }
    if (!strcmp(t, "hr")) {
        if (attr_holen(n, "noshade")) hint_s(h, "border-style", "solid");
        if ((v = attr_holen(n, "size"))) { int x = zahl_attr(v); if (x > 1) { char tt[16]; int l = 0; char dg[12]; int dn = 0; x -= 2; if (x < 0) x = 0; do { dg[dn++] = (char)('0' + x % 10); x /= 10; } while (x); while (dn) tt[l++] = dg[--dn]; tt[l++] = 'p'; tt[l++] = 'x'; hint_add(h, "height", tt, l); } }
        if ((v = attr_holen(n, "color"))) hint_farbe(h, "border-color", v);
    }
    if (!strcmp(t, "br") && (v = attr_holen(n, "clear"))) { int l = (int)strlen(v); hint_s(h, "clear", css_ci_gleich(v, l, "all") ? "both" : v); }
    if ((!strcmp(t, "ul") || !strcmp(t, "ol") || !strcmp(t, "li")) && (v = attr_holen(n, "type"))) {
        int l = (int)strlen(v);
        if (l == 1) {
            const char* ty = v[0] == '1' ? "decimal" : v[0] == 'a' ? "lower-alpha" : v[0] == 'A' ? "upper-alpha" : v[0] == 'i' ? "lower-roman" : v[0] == 'I' ? "upper-roman" : 0;
            if (ty) hint_s(h, "list-style-type", ty);
        } else if (css_ci_gleich(v, l, "disc") || css_ci_gleich(v, l, "circle") || css_ci_gleich(v, l, "square")) hint_add(h, "list-style-type", v, l);
    }
    if (!strcmp(t, "center")) { /* UA */ }
}

/* ─── Berechnung ─── */
static void bloecke_machen(struct style* st) {
    switch (st->display) {
    case STYLE_DISPLAY_INLINE: case STYLE_DISPLAY_INLINE_BLOCK: case STYLE_DISPLAY_TABLE_ROW: case STYLE_DISPLAY_TABLE_CELL:
    case STYLE_DISPLAY_TABLE_ROWGROUP: st->display = STYLE_DISPLAY_BLOCK; break;
    case STYLE_DISPLAY_INLINE_FLEX: st->display = STYLE_DISPLAY_FLEX; break;
    case STYLE_DISPLAY_INLINE_GRID: st->display = STYLE_DISPLAY_GRID; break;
    case STYLE_DISPLAY_INLINE_TABLE: st->display = STYLE_DISPLAY_TABLE; break;
    default: break;
    }
}

struct lauf { const struct decl* d; int n; };

static void deklaration_anwenden(struct style* st, const struct decl* d, const struct style* parent, const struct vctx* cx, const struct vctx* cxp) {
    if (d->prop == P_CUSTOM || d->prop == P_SVG) return;
    const char* v = d->val; int vl = d->vlen;
    char buf[2048];
    if (d->hasvar) {
        vl = css_var_expandieren(d->val, d->vlen, buf, (int)sizeof buf, st->vars);
        if (vl < 0) return;
        v = buf;
    }
    const struct vctx* c = (d->prop == P_FONT_SIZE || d->prop == P_FONT) ? cxp : cx;
    css_prop_anwenden(st, d->prop, v, vl, c, parent);
}

/* Fuehrt alle Laeufe aus. modus 0: nur eigene Variablen, 1: nur font/font-size, 2: alles andere */
static void laeufe_ausfuehren(struct style* st, const struct style* parent, const struct lauf* l0, int nl, int modus, const struct lauf* l1) {
    struct vctx cx, cxp;
    cx.font_px = st->font_px; cx.root_px = g_root_px; cx.vw = g_vw; cx.vh = g_vh; cx.cqw = g_cqw; cx.cqh = g_cqh; cx.vars = st->vars; cx.mono = st->mono;
    cxp = cx; cxp.font_px = parent ? parent->font_px : 16; cxp.mono = parent ? parent->mono : 0;
    for (int phase = 0; phase < 2; phase++) {
        const struct lauf* l = (phase == 1 && l1) ? l1 : l0;
        for (int i = 0; i < nl; i++) {
            for (int k = 0; k < l[i].n; k++) {
                const struct decl* d = &l[i].d[k];
                if (d->imp != phase) continue;
                if (modus == 0) {
                    if (d->prop != P_CUSTOM) continue;
                    if (!css_prop_pruefen(d->name, d->nlen, d->val, d->vlen)) continue;      /* registrierte Eigenschaft, Wert passt nicht zur Syntax: ignorieren */
                    struct css_var* cv = (struct css_var*)ar_alloc(&g_pass, (int)sizeof *cv);
                    if (!cv) continue;
                    cv->name = d->name; cv->name_len = d->nlen; cv->val = d->val; cv->val_len = d->vlen; cv->next = st->vars;
                    st->vars = cv;
                } else if (modus == 1) {
                    if (d->prop != P_FONT_SIZE && d->prop != P_FONT) continue;
                    cxp.vars = st->vars;
                    deklaration_anwenden(st, d, parent, &cx, &cxp);
                    cx.font_px = st->font_px;
                } else {
                    cx.vars = st->vars; cxp.vars = st->vars;
                    deklaration_anwenden(st, d, parent, &cx, &cxp);
                }
            }
        }
    }
}

static void endbearbeitung(struct style* st, const struct style* parent) {
    for (int i = 0; i < 4; i++) if (st->border_style[i] == BS_NONE) st->border_w[i] = 0;
    if (st->display != STYLE_DISPLAY_NONE) {
        if (st->position == POS_ABSOLUTE || st->position == POS_FIXED || st->floating != FLT_NONE) bloecke_machen(st);
    }
    if (parent) {
        int stop = st->display == STYLE_DISPLAY_INLINE_BLOCK || st->display == STYLE_DISPLAY_INLINE_FLEX || st->display == STYLE_DISPLAY_INLINE_GRID ||
                   st->display == STYLE_DISPLAY_INLINE_TABLE || st->floating != FLT_NONE || st->position == POS_ABSOLUTE || st->position == POS_FIXED;
        if (!stop) st->decoration |= parent->decoration;
        css_mehr_ende(st, parent, !stop);
    } else css_mehr_ende(st, 0, 0);
    if (st->font_px < 0) st->font_px = 0;
}

static int hat_inhalt(const struct style* st) { return st->content != 0; }

/* Waehlt die fuer SVG-Elemente gedachten Deklarationen (Reihenfolge der Kaskade; Wichtiges und style="" zuletzt, mit "!important") */
static int in_svg(struct dom_node* n) { for (struct dom_node* p = n; p; p = p->eltern) if (p->typ == DOM_ELEMENT && p->tag[0] == 's' && !strcmp(p->tag, "svg")) return 1; return 0; }
static void svg_deklarationen(struct dom_node* n, const struct style* st, const struct lauf* L, int nl, int a1) {
    char* b = (char*)kmalloc(4096); if (!b) return;
    int o = 0;
    for (int pass = 0; pass < 2; pass++) {
        for (int i = 0; i < nl; i++) for (int k = 0; k < L[i].n; k++) {
            const struct decl* d = &L[i].d[k];
            if (!d->svg || !d->name) continue;
            int spaet = d->imp || i >= a1;
            if ((pass == 1) != (spaet != 0)) continue;
            char tmp[2048]; const char* v = d->val; int vl = d->vlen;
            if (d->hasvar) { vl = css_var_expandieren(d->val, d->vlen, tmp, (int)sizeof tmp, st->vars); if (vl < 0) continue; v = tmp; }
            if (o + d->nlen + vl + 16 > 4095) continue;
            memcpy(b + o, d->name, (size_t)d->nlen); o += d->nlen; b[o++] = ':';
            memcpy(b + o, v, (size_t)vl); o += vl;
            if (pass == 1) { memcpy(b + o, " !important", 11); o += 11; }
            b[o++] = ';';
        }
    }
    if (o == 0) { kfree(b); return; }
    b[o] = 0; n->svgcss = b;
}

static int css_stil_berechnen_i(struct dom_node* n, const struct style* parent, struct style* out, int pseudo) {
    css_stil_grundwerte(out);
    css_stil_erben(out, parent);
    if (css_prop_nein_anzahl()) {         /* inherits: false -> geerbten Wert zuruecksetzen (Vorgabewert oder "ungesetzt") */
        const char* nn; int nl2, il2; const char* ii;
        for (int i = 0; css_prop_nicht_erbend(i, &nn, &nl2, &ii, &il2); i++) {
            struct css_var* cv = (struct css_var*)ar_alloc(&g_pass, (int)sizeof *cv); if (!cv) break;
            cv->name = nn; cv->name_len = nl2; cv->val = ii; cv->val_len = ii ? il2 : -1; cv->next = out->vars; out->vars = cv;
        }
    }
    if (pseudo == 0 && n->typ != DOM_ELEMENT) {
        if (n->typ == DOM_DOKUMENT) out->display = STYLE_DISPLAY_BLOCK;
        return 1;
    }
    if (n->typ != DOM_ELEMENT) return 0;

    struct mt ua[MT_MAX / 2], au[MT_MAX], hs[MT_MAX / 4], sl[MT_MAX / 4];
    int nu = sammeln(g_ua, n, pseudo, ua, 0);
    /* Gueltigkeitsbereich: Elemente in einem Schatten-DOM sehen nur das Stylesheet ihrer Schattenwurzel, alle anderen das des Dokuments */
    struct dom_node* sw = 0; for (struct dom_node* p = n; p; p = p->eltern) if (p->sflag & SF_ROOT) { sw = p; break; }
    int na = sammeln(sw ? (struct css_stylesheet*)sw->ssheet : g_autor, n, pseudo, au, 0);
    int nh = 0, ns = 0;
    if (n->sflag & SF_HOST) {   /* :host-Regeln aus dem eigenen Schatten-Stylesheet (schwaecher als Regeln des Dokuments) */
        struct dom_node* r = n->shadow;
        if (r && r->ssheet) { g_host_ziel = n; g_pass_art = 1; struct mt tmp[MT_MAX / 4]; nh = sammeln((struct css_stylesheet*)r->ssheet, n, pseudo, tmp, 0); g_pass_art = 0; g_host_ziel = 0; if (nh > MT_MAX / 4) nh = MT_MAX / 4; for (int i = 0; i < nh; i++) hs[i] = tmp[i]; }
    }
    if ((n->sflag & SF_FLAT) && n->fparent && !strcmp(n->fparent->tag, "slot")) {   /* ::slotted()-Regeln des Schatten-DOMs, in dem der Slot steht */
        struct dom_node* r = 0; for (struct dom_node* p = n->fparent; p; p = p->eltern) if (p->sflag & SF_ROOT) { r = p; break; }
        if (r && r->ssheet) { g_pass_art = 2; struct mt tmp[MT_MAX / 4]; ns = sammeln((struct css_stylesheet*)r->ssheet, n, pseudo, tmp, 0); g_pass_art = 0; if (ns > MT_MAX / 4) ns = MT_MAX / 4; for (int i = 0; i < ns; i++) sl[i] = tmp[i]; }
    }
    struct lauf laeufe[40 + 4 + 16];
    int nl = 0;
    if (pseudo && !nu && !na) return 0;

    mt_sortieren(ua, nu);
    mt_sortieren(au, na);
    mt_sortieren(hs, nh);
    mt_sortieren(sl, ns);

    struct hint* h = 0;
    struct decl* inl = 0; int ninl = 0;
    int cap_l = (int)(sizeof laeufe / sizeof laeufe[0]);
    /* Laeufe dynamisch, wenn viele Treffer */
    struct lauf* L = laeufe;
    int need = nu + na + nh + ns + 2;
    if (need > cap_l) L = (struct lauf*)ar_alloc(&g_pass, (int)(sizeof(struct lauf) * (size_t)need));
    if (!L) return 0;
    for (int i = 0; i < nu; i++) { L[nl].d = ua[i].r->d; L[nl].n = ua[i].r->nd; nl++; }
    if (!pseudo) {
        h = (struct hint*)ar_alloc(&g_pass, (int)sizeof *h);
        if (h) {
            hints_erzeugen(n, h);
            if (h->n) { L[nl].d = h->d; L[nl].n = h->n; nl++; }
        }
    }
    for (int i = 0; i < ns; i++) { L[nl].d = sl[i].r->d; L[nl].n = sl[i].r->nd; nl++; }
    for (int i = 0; i < nh; i++) { L[nl].d = hs[i].r->d; L[nl].n = hs[i].r->nd; nl++; }
    int a0 = nl;
    for (int i = 0; i < na; i++) { L[nl].d = au[i].r->d; L[nl].n = au[i].r->nd; nl++; }
    int a1 = nl;
    if (!pseudo) {
        const char* sa = attr_holen(n, "style");
        if (sa && sa[0]) {
            inl = decls_parsen(&g_pass, sa, sa + strlen(sa), &ninl, 1);
            if (ninl) { L[nl].d = inl; L[nl].n = ninl; nl++; }
        }
    }

    /* @layer: bei !important gewinnt die FRUEHERE Ebene, Regeln ohne Ebene sind am schwaechsten */
    struct lauf* L2 = 0;
    {
        int schicht = 0; for (int i = 0; i < na; i++) if (au[i].rank != 0xFFFFu) { schicht = 1; break; }
        if (schicht) {
            L2 = (struct lauf*)ar_alloc(&g_pass, (int)(sizeof(struct lauf) * (size_t)(nl + 1)));
            if (L2) {
                memcpy(L2, L, sizeof(struct lauf) * (size_t)nl);
                int ord[MT_MAX];
                for (int i = 0; i < na; i++) ord[i] = i;
                for (int i = 1; i < na; i++) {
                    int x = ord[i], j = i - 1;
                    while (j >= 0 && (au[ord[j]].rank < au[x].rank || (au[ord[j]].rank == au[x].rank && au[ord[j]].key > au[x].key))) { ord[j + 1] = ord[j]; j--; }
                    ord[j + 1] = x;
                }
                for (int i = 0; i < na && a0 + i < a1; i++) { L2[a0 + i].d = au[ord[i]].r->d; L2[a0 + i].n = au[ord[i]].r->nd; }
            }
        }
    }
    laeufe_ausfuehren(out, parent, L, nl, 0, L2);
    laeufe_ausfuehren(out, parent, L, nl, 1, L2);
    laeufe_ausfuehren(out, parent, L, nl, 2, L2);
    endbearbeitung(out, parent);
    if (!pseudo) {
        if (n->svgcss) { kfree(n->svgcss); n->svgcss = 0; }
        int hat = 0; for (int i = 0; i < nl && !hat; i++) for (int k = 0; k < L[i].n; k++) if (L[i].d[k].svg) { hat = 1; break; }
        if (hat && in_svg(n)) svg_deklarationen(n, out, L, nl, a1);
    }
    if (!pseudo && n->eltern && n->eltern->typ == DOM_DOKUMENT && !strcmp(n->tag, "html")) g_root_px = out->font_px > 0 ? out->font_px : CSS_Z(16);
    if (pseudo && !hat_inhalt(out)) return 0;
    return 1;
}

void css_inline_anwenden(const char* text, struct style* st) {
    if (!text) return;
    int n = 0;
    struct decl* d = decls_parsen(&g_pass, text, text + strlen(text), &n, 1);
    if (!n) return;
    struct lauf l = { d, n };
    laeufe_ausfuehren(st, 0, &l, 1, 0, 0);
    laeufe_ausfuehren(st, 0, &l, 1, 1, 0);
    laeufe_ausfuehren(st, 0, &l, 1, 2, 0);
    endbearbeitung(st, 0);
}

/* Selektor gegen Knoten pruefen (fuer querySelector / matches in JavaScript) */
int css_selektor_passt(struct dom_node* n, const char* selektor) {
    if (!n || n->typ != DOM_ELEMENT || !selektor) return 0;
    struct ablk* ar = 0;
    uint32_t mx, mn;
    struct cplx* l = liste_parsen(&ar, selektor, selektor + strlen(selektor), &mx, &mn);
    g_budget = 5000;
    int r = 0;
    for (struct cplx* c = l; c; c = c->next) if (!c->pseudo && cplx_match(c, n)) { r = 1; break; }
    ar_frei(&ar);
    return r;
}

/* ─── Schluesselbilder (@keyframes) fuer die Animationsverwaltung ─── */
#define SS_MAX 128
const struct css_kf* css_kf_finden(const char* name, int nl) {
    if (g_autor) for (const struct css_kf* k = g_autor->kfs; k; k = k->next) if (k->nl == nl && !memcmp(k->name, name, (size_t)nl)) return k;
    for (int i = 0; i < g_nss; i++) for (const struct css_kf* k = g_ssheets[i]->kfs; k; k = k->next) if (k->nl == nl && !memcmp(k->name, name, (size_t)nl)) return k;
    return 0;
}
/* Stylesheet einer Schattenwurzel (ersetzt das alte); text 0/leer = keins */
void css_schatten_sheet(struct dom_node* root, const char* text) {
    struct css_stylesheet* alt = (struct css_stylesheet*)root->ssheet;
    if (alt) { for (int i = 0; i < g_nss; i++) if (g_ssheets[i] == alt) { g_ssheets[i] = g_ssheets[--g_nss]; break; } css_stylesheet_freigeben(alt); root->ssheet = 0; }
    if (!text || !text[0]) return;
    struct css_stylesheet* n = css_parsen(text);
    root->ssheet = n;
    if (n && g_nss < SS_MAX) g_ssheets[g_nss++] = n;
}
int css_kf_anzahl(const struct css_kf* k) { return k ? k->nstops : 0; }
int css_kf_offset(const struct css_kf* k, int i) { return k->stops[i].off; }
/* Anweisungen der Stufe i auf st anwenden; props = Eigenschaftsnummern, die gesetzt wurden */
int css_kf_stufe_anwenden(const struct css_kf* k, int i, struct style* st, const struct style* parent, int* props, int maxp) {
    struct vctx cx, cxp;
    cx.font_px = st->font_px; cx.root_px = g_root_px; cx.vw = g_vw; cx.vh = g_vh; cx.cqw = g_cqw; cx.cqh = g_cqh; cx.vars = st->vars; cx.mono = st->mono;
    cxp = cx; cxp.font_px = parent ? parent->font_px : 16; cxp.mono = parent ? parent->mono : 0;
    int np = 0;
    const struct kfstop* s = &k->stops[i];
    for (int j = 0; j < s->nd; j++) {
        const struct decl* d = &s->d[j];
        if (d->prop == P_CUSTOM || d->prop == P_NONE || d->prop == P_SVG) continue;
        deklaration_anwenden(st, d, parent, &cx, &cxp);
        if (np < maxp) props[np++] = d->prop;
    }
    return np;
}
/* Einzelne Eigenschaft "name: wert" auf st anwenden (Web Animations, getComputedStyle-Hilfen). Rueckgabe Eigenschaftsnummer oder 0 */
int css_wert_anwenden(struct style* st, const struct style* parent, const char* name, int nlen, const char* val, int vlen) {
    int prop = css_prop_id(name, nlen);
    if (prop == P_NONE || prop == P_CUSTOM) return 0;
    struct vctx cx; cx.font_px = st->font_px; cx.root_px = g_root_px; cx.vw = g_vw; cx.vh = g_vh; cx.cqw = g_cqw; cx.cqh = g_cqh; cx.vars = st->vars; cx.mono = st->mono;
    css_prop_anwenden(st, prop, val, vlen, &cx, parent);
    return prop;
}

/* Vorab uebersetzter Selektor fuer querySelector(All)/matches/closest (voller Selektor-Umfang: :not(), :is(), :where(), :has(), :nth-*, ...) */
struct css_sel { struct ablk* ar; struct cplx* l; };
struct css_sel* css_sel_parsen(const char* selektor) {
    struct css_sel* s = (struct css_sel*)kmalloc(sizeof *s); if (!s) return 0;
    s->ar = 0; uint32_t mx, mn;
    s->l = liste_parsen(&s->ar, selektor, selektor + strlen(selektor), &mx, &mn);
    if (!s->l) { ar_frei(&s->ar); kfree(s); return 0; }
    return s;
}
int css_sel_passt(const struct css_sel* s, struct dom_node* n) {
    if (!s || !n || n->typ != DOM_ELEMENT) return 0;
    g_budget = 5000;
    for (struct cplx* c = s->l; c; c = c->next) if (!c->pseudo && cplx_match(c, n)) return 1;
    return 0;
}
void css_sel_frei(struct css_sel* s) { if (!s) return; ar_frei(&s->ar); kfree(s); }

/* Container-Einheiten (cqw, cqh, cqi, cqb, cqmin, cqmax): Groesse des naechsten Vorfahren mit container-type (letztes Layout). Ohne Container gelten vw/vh. */
int css_stil_berechnen(struct dom_node* n, const struct style* parent, struct style* out, int pseudo) {
    struct dom_node* ctr = 0;
    if (n->typ == DOM_ELEMENT) for (struct dom_node* p = n->eltern; p; p = p->eltern) if (p->typ == DOM_ELEMENT && p->stil.cq_typ) { ctr = p; break; }
    g_cqw = ctr && ctr->cq_mw > 0 ? ctr->cq_mw : 0;
    g_cqh = ctr && ctr->stil.cq_typ == 2 && ctr->cq_mh > 0 ? ctr->cq_mh : 0;
    g_cq_benutzt = 0;
    int r = css_stil_berechnen_i(n, parent, out, pseudo);
    if (g_cq_benutzt) {
        g_cq_regeln = 1;
        if (ctr) { ctr->cq_used = 1; ctr->cq_uw = ctr->cq_mw; ctr->cq_uh = ctr->cq_mh; }
    }
    g_cqw = g_cqh = 0;
    return r;
}
