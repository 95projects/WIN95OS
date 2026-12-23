/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
/*
 * JavaScript im Browser: DOM-Anbindung -- siehe js_dom.h.
 *
 * Wirtsobjekte (js_obj mit cls JC_HOST): Art 1 = Knoten (Element/Text/Dokument), 2 = Fenster, 3 = Stil (element.style),
 * 4 = classList, 5 = location. Jeder Knoten hat hoechstens EIN Wrapper-Objekt (el === el gilt). Entfernte Knoten, die wir
 * freigeben, behalten ihren Wrapper mit host = 0; jede Operation darauf tut dann nichts.
 */
#include "js_dom.h"
#include "js.h"
#include "formular.h"
#include "heap.h"
#include "string.h"
#include "rtc.h"
#include "timer.h"
#include "font.h"

int jsd_erlaubt = 1;

/* string.h des Kernels kennt diese drei nicht */
static int jd_strncmp(const char* a, const char* b, size_t n) { for (; n; n--, a++, b++) { if (*a != *b) return (unsigned char)*a - (unsigned char)*b; if (!*a) return 0; } return 0; }
static char* jd_strncpy(char* d, const char* s, size_t n) { size_t i = 0; for (; i < n && s[i]; i++) d[i] = s[i]; for (; i < n; i++) d[i] = 0; return d; }
static char* jd_strcat(char* d, const char* s) { char* p = d + strlen(d); while ((*p++ = *s++)) {} return d; }
#define strncmp jd_strncmp
#define strncpy jd_strncpy
#define strcat jd_strcat

enum { A_KNOTEN = 1, A_FENSTER, A_STIL, A_KLASSEN, A_ORT };

typedef struct lis { void* key; char typ[16]; js_val fn; struct lis* next; } lis;
typedef struct { struct dom_node* n; js_obj* o; } wslot;

#define WC_N 16384
static struct {
    js_ctx* c; struct dom_node* doc; char url[400];
    int dirty; char nav[400]; int nav_da; struct dom_node* absenden;
    wslot* wc; int wcn;
    lis* lis; js_val ev_prevent, ev_stop;
    js_val methods[64];
    struct dom_node* fokus_alt; char fokus_wert[200];
    unsigned long long wall0_ms, tick0; int nerr; int aktiv;
    char msg[6144]; int msgn;
} S;

/* ───────── kleine Helfer ───────── */
static char kl(char c) { return c >= 'A' && c <= 'Z' ? (char)(c + 32) : c; }
static int ci(const char* a, const char* b) { while (*a && *b) { if (kl(*a) != kl(*b)) return kl(*a) - kl(*b); a++; b++; } return kl(*a) - kl(*b); }
static int ist_ws(char c) { return c == ' ' || c == '\t' || c == '\n' || c == '\r' || c == '\f'; }
static void msg_add(const char* t) {
    for (; *t && S.msgn < (int)sizeof S.msg - 2; t++) S.msg[S.msgn++] = *t;
    if (S.msgn < (int)sizeof S.msg - 1) S.msg[S.msgn++] = '\n';
    S.msg[S.msgn] = 0;
}
static void protokoll(const char* z) { msg_add(z); }
static void zeitgeber_fehler(const char* t) { S.nerr++; msg_add(t); }
static unsigned long long ms_jetzt(void) { return timer_get_ticks() * 10ULL; }

typedef struct { char* p; int n, cap; } sb;
static void sb_add_n(sb* b, const char* s, int n) {
    if (b->n + n + 1 > b->cap) { int nc = b->cap ? b->cap * 2 : 256; while (nc < b->n + n + 1) nc *= 2; if (nc > (1 << 20)) return; char* np = (char*)kmalloc((size_t)nc); if (!np) return; if (b->p) { memcpy(np, b->p, (size_t)b->n); kfree(b->p); } b->p = np; b->cap = nc; }
    memcpy(b->p + b->n, s, (size_t)n); b->n += n; b->p[b->n] = 0;
}
static void sb_add(sb* b, const char* s) { sb_add_n(b, s, (int)strlen(s)); }
static js_val sb_js(sb* b) { js_val v = js_str(S.c, b->p ? b->p : ""); if (b->p) kfree(b->p); b->p = 0; b->n = b->cap = 0; return v; }

/* ───────── Knoten, Attribute ───────── */
static struct dom_node* knoten_neu(enum dom_node_typ typ) { struct dom_node* n = (struct dom_node*)kmalloc(sizeof *n); if (n) { memset(n, 0, sizeof *n); n->typ = typ; } return n; }
static char* kdup(const char* s) { size_t l = strlen(s); char* d = (char*)kmalloc(l + 1); if (d) memcpy(d, s, l + 1); return d; }
static void attr_setzen(struct dom_node* n, const char* name, const char* wert) {
    for (struct dom_attribut* a = n->attribute; a; a = a->naechstes) if (!ci(a->name, name)) { char* w = kdup(wert); if (w) { kfree(a->wert); a->wert = w; } S.dirty = 1; return; }
    struct dom_attribut* a = (struct dom_attribut*)kmalloc(sizeof *a); if (!a) return;
    a->name = kdup(name); a->wert = kdup(wert); a->naechstes = 0;
    if (!a->name || !a->wert) { if (a->name) kfree(a->name); if (a->wert) kfree(a->wert); kfree(a); return; }
    for (char* p = a->name; *p; p++) *p = kl(*p);
    struct dom_attribut** pp = &n->attribute; while (*pp) pp = &(*pp)->naechstes; *pp = a; S.dirty = 1;
}
static void attr_loeschen(struct dom_node* n, const char* name) {
    for (struct dom_attribut** pp = &n->attribute; *pp; pp = &(*pp)->naechstes) if (!ci((*pp)->name, name)) { struct dom_attribut* a = *pp; *pp = a->naechstes; kfree(a->name); kfree(a->wert); kfree(a); S.dirty = 1; return; }
}
static int ist_el(struct dom_node* n) { return n && n->typ == DOM_ELEMENT; }
static int hat_tag(struct dom_node* n, const char* t) { return ist_el(n) && !ci(n->tag, t); }

static void kind_loesen(struct dom_node* k) {
    struct dom_node* e = k->eltern; if (!e) return;
    struct dom_node* vor = 0; for (struct dom_node* x = e->erstes_kind; x; vor = x, x = x->naechstes_geschwister) if (x == k) break;
    if (vor) vor->naechstes_geschwister = k->naechstes_geschwister; else e->erstes_kind = k->naechstes_geschwister;
    if (e->letztes_kind == k) e->letztes_kind = vor;
    k->eltern = 0; k->naechstes_geschwister = 0; S.dirty = 1;
}
static void kind_anhaengen(struct dom_node* e, struct dom_node* k) {
    kind_loesen(k); k->eltern = e; k->naechstes_geschwister = 0;
    if (e->letztes_kind) e->letztes_kind->naechstes_geschwister = k; else e->erstes_kind = k;
    e->letztes_kind = k; S.dirty = 1;
}
static void kind_vor(struct dom_node* e, struct dom_node* k, struct dom_node* ref) {
    if (!ref || ref->eltern != e) { kind_anhaengen(e, k); return; }
    kind_loesen(k); struct dom_node* vor = 0; for (struct dom_node* x = e->erstes_kind; x; vor = x, x = x->naechstes_geschwister) if (x == ref) break;
    k->eltern = e; k->naechstes_geschwister = ref; if (vor) vor->naechstes_geschwister = k; else e->erstes_kind = k; S.dirty = 1;
}
static int ist_vorfahr(struct dom_node* a, struct dom_node* n) { for (; n; n = n->eltern) if (n == a) return 1; return 0; }

/* ───────── Wrapper ───────── */
static void wc_drop(struct dom_node* n) {
    unsigned h = (unsigned)(((unsigned long long)n >> 4) % WC_N);
    for (int i = 0; i < WC_N; i++) { wslot* s = &S.wc[(h + (unsigned)i) % WC_N]; if (!s->n) return; if (s->n == n) { if (s->o) js_obj_host_setzen(s->o, 0); s->o = 0; s->n = (struct dom_node*)1; return; } }
}
static js_obj* wc_suchen(struct dom_node* n) {
    unsigned h = (unsigned)(((unsigned long long)n >> 4) % WC_N);
    for (int i = 0; i < WC_N; i++) { wslot* s = &S.wc[(h + (unsigned)i) % WC_N]; if (!s->n) return 0; if (s->n == n) return s->o; }
    return 0;
}
static js_val wrap(struct dom_node* n) {
    if (!n) return js_null();
    js_obj* o = wc_suchen(n); if (o) return js_objval(o);
    unsigned h = (unsigned)(((unsigned long long)n >> 4) % WC_N);
    if (S.wcn >= WC_N - 8) return js_null();
    for (int i = 0; i < WC_N; i++) { wslot* s = &S.wc[(h + (unsigned)i) % WC_N]; if (!s->n || s->n == (struct dom_node*)1) { o = js_wirt_neu(S.c, n, A_KNOTEN); s->n = n; s->o = o; S.wcn++; return js_objval(o); }
    }
    return js_null();
}
static struct dom_node* nd(js_val v) { int a; void* p = js_wirt_zeiger(v, &a); return p && a == A_KNOTEN ? (struct dom_node*)p : 0; }

/* Teilbaum freigeben (nur wenn kein <img> darin: der Browser merkt sich Bildknoten) */
static int hat_bild(struct dom_node* n) { if (hat_tag(n, "img")) return 1; for (struct dom_node* k = n->erstes_kind; k; k = k->naechstes_geschwister) if (hat_bild(k)) return 1; return 0; }
static void drop_rek(struct dom_node* n) { wc_drop(n); for (struct dom_node* k = n->erstes_kind; k; k = k->naechstes_geschwister) drop_rek(k); }
static void lis_drop_rek(struct dom_node* n) { for (lis* l = S.lis; l; l = l->next) if (l->key == n) l->key = 0; for (struct dom_node* k = n->erstes_kind; k; k = k->naechstes_geschwister) lis_drop_rek(k); }
static void kinder_entfernen(struct dom_node* e) {
    struct dom_node* k = e->erstes_kind;
    while (k) {
        struct dom_node* nx = k->naechstes_geschwister;
        k->eltern = 0; k->naechstes_geschwister = 0;
        if (!hat_bild(k)) {
            for (struct dom_node* f = form_fokus; f; f = f->eltern) if (f == k) { form_fokus_setzen(0); break; }
            if (S.fokus_alt && ist_vorfahr(k, S.fokus_alt)) S.fokus_alt = 0;
            if (S.absenden && ist_vorfahr(k, S.absenden)) S.absenden = 0;
            drop_rek(k); lis_drop_rek(k); html_baum_freigeben(k);
        }
        k = nx;
    }
    e->erstes_kind = e->letztes_kind = 0; S.dirty = 1;
}

/* ───────── Text, HTML ───────── */
static void tc_rek(struct dom_node* n, sb* b) {
    for (struct dom_node* k = n->erstes_kind; k; k = k->naechstes_geschwister) {
        if (k->typ == DOM_TEXT && k->text) sb_add(b, k->text);
        else if (k->typ == DOM_ELEMENT && ci(k->tag, "script") && ci(k->tag, "style")) tc_rek(k, b);
    }
}
static void tc_roh(struct dom_node* n, sb* b) { for (struct dom_node* k = n->erstes_kind; k; k = k->naechstes_geschwister) { if (k->typ == DOM_TEXT && k->text) sb_add(b, k->text); } }
static const char* const VOIDS[] = { "area", "base", "br", "col", "embed", "hr", "img", "input", "link", "meta", "param", "source", "track", "wbr", 0 };
static void html_rek(struct dom_node* n, sb* b) {
    for (struct dom_node* k = n->erstes_kind; k; k = k->naechstes_geschwister) {
        if (k->typ == DOM_TEXT && k->text) {
            int roh = hat_tag(n, "script") || hat_tag(n, "style");
            for (const char* s = k->text; *s; s++) { if (!roh && *s == '&') sb_add(b, "&amp;"); else if (!roh && *s == '<') sb_add(b, "&lt;"); else if (!roh && *s == '>') sb_add(b, "&gt;"); else sb_add_n(b, s, 1); }
        } else if (k->typ == DOM_ELEMENT) {
            sb_add(b, "<"); sb_add(b, k->tag);
            for (struct dom_attribut* a = k->attribute; a; a = a->naechstes) { sb_add(b, " "); sb_add(b, a->name); sb_add(b, "=\""); for (const char* s = a->wert; *s; s++) { if (*s == '"') sb_add(b, "&quot;"); else if (*s == '&') sb_add(b, "&amp;"); else sb_add_n(b, s, 1); } sb_add(b, "\""); }
            sb_add(b, ">");
            int v = 0; for (int i = 0; VOIDS[i]; i++) if (!ci(k->tag, VOIDS[i])) v = 1;
            if (!v) { html_rek(k, b); sb_add(b, "</"); sb_add(b, k->tag); sb_add(b, ">"); }
        }
    }
}
static void text_setzen(struct dom_node* e, const char* t) {
    kinder_entfernen(e);
    if (t[0]) { struct dom_node* x = knoten_neu(DOM_TEXT); if (x) { x->text = kdup(t); if (!x->text) { kfree(x); return; } kind_anhaengen(e, x); } }
    S.dirty = 1;
}
static struct { char* puffer[16]; int n; } HP;   /* Puffer fuer innerHTML (html_parsen kopiert nicht) */
static void html_setzen(struct dom_node* e, const char* t) {
    char* p = kdup(t); if (!p) return;
    if (HP.n >= 16) { /* aeltesten freigeben waere unsicher: Text bleibt, wir tauschen nur den letzten Platz */ kfree(p); return; }
    struct dom_node* d = html_parsen(p); if (!d) { kfree(p); return; }
    HP.puffer[HP.n++] = p;
    kinder_entfernen(e);
    struct dom_node* k = d->erstes_kind;
    while (k) { struct dom_node* nx = k->naechstes_geschwister; k->eltern = 0; k->naechstes_geschwister = 0; kind_anhaengen(e, k); k = nx; }
    d->erstes_kind = d->letztes_kind = 0; html_baum_freigeben(d); S.dirty = 1;
}

/* ───────── Selektoren ───────── */
typedef struct { char tag[16]; char id[40]; char cls[3][32]; int ncls; char an[2][24], av[2][60]; char ao[2]; int nattr; int bad; int comb; } comp;
static int ident_len(const char* s) { int n = 0; while (s[n] && (s[n] == '-' || s[n] == '_' || (s[n] >= '0' && s[n] <= '9') || (kl(s[n]) >= 'a' && kl(s[n]) <= 'z') || (unsigned char)s[n] >= 0x80)) n++; return n; }
static const char* comp_parse(const char* s, comp* c) {
    memset(c, 0, sizeof *c);
    for (;;) {
        if (*s == '*') { s++; continue; }
        if (*s == '#') { s++; int n = ident_len(s); if (n >= (int)sizeof c->id) n = (int)sizeof c->id - 1; memcpy(c->id, s, (size_t)n); s += ident_len(s); continue; }
        if (*s == '.') { s++; int n = ident_len(s); if (c->ncls < 3) { if (n > 31) n = 31; memcpy(c->cls[c->ncls++], s, (size_t)n); } else c->bad = 1; s += ident_len(s); continue; }
        if (*s == '[') {
            s++; int n = ident_len(s); int k = c->nattr < 2 ? c->nattr++ : 0; if (n > 23) n = 23; memcpy(c->an[k], s, (size_t)n); c->an[k][n] = 0; s += ident_len(s);
            if (*s == '=' || ((*s == '^' || *s == '$' || *s == '*' || *s == '~') && s[1] == '=')) {
                c->ao[k] = *s; if (*s != '=') s++; s++; char q = 0; if (*s == '"' || *s == '\'') q = *s++;
                int i = 0; while (*s && *s != ']' && *s != q && i < 59) c->av[k][i++] = *s++; c->av[k][i] = 0; if (q && *s == q) s++;
            }
            while (*s && *s != ']') s++; if (*s == ']') s++; continue;
        }
        if (*s == ':') { c->bad = 1; s++; while (*s && !ist_ws(*s) && *s != ',' && *s != '>' && *s != '.' && *s != '#') s++; continue; }
        int n = ident_len(s); if (n) { if (n > 15) n = 15; memcpy(c->tag, s, (size_t)n); c->tag[n] = 0; s += ident_len(s); continue; }
        break;
    }
    return s;
}
static int hat_klasse(const char* kl_, const char* name) {
    size_t n = strlen(name); if (!n) return 0;
    for (const char* p = kl_; *p;) { while (ist_ws(*p)) p++; const char* q = p; while (*q && !ist_ws(*q)) q++; if ((size_t)(q - p) == n && !strncmp(p, name, n)) return 1; p = q; }
    return 0;
}
static int comp_passt(struct dom_node* n, comp* c) {
    if (!ist_el(n) || c->bad) return 0;
    if (c->tag[0] && ci(c->tag, n->tag)) return 0;
    if (c->id[0]) { const char* v = dom_attribut_holen(n, "id"); if (!v || strcmp(v, c->id)) return 0; }
    for (int i = 0; i < c->ncls; i++) { const char* v = dom_attribut_holen(n, "class"); if (!v || !hat_klasse(v, c->cls[i])) return 0; }
    for (int i = 0; i < c->nattr; i++) {
        const char* v = dom_attribut_holen(n, c->an[i]); if (!v) return 0;
        size_t lv = strlen(v), la = strlen(c->av[i]);
        switch (c->ao[i]) {
        case 0: break;
        case '=': if (strcmp(v, c->av[i])) return 0; break;
        case '^': if (strncmp(v, c->av[i], la)) return 0; break;
        case '$': if (la > lv || strcmp(v + lv - la, c->av[i])) return 0; break;
        case '*': if (!strstr(v, c->av[i])) return 0; break;
        case '~': if (!hat_klasse(v, c->av[i])) return 0; break;
        }
    }
    return 1;
}
static int kette_passt(struct dom_node* n, comp* k, int i) {   /* k[i] muss auf n passen, davor die Vorfahren */
    if (!comp_passt(n, &k[i])) return 0;
    if (i == 0) return 1;
    if (k[i].comb == '>') return n->eltern && kette_passt(n->eltern, k, i - 1);
    for (struct dom_node* a = n->eltern; a; a = a->eltern) if (kette_passt(a, k, i - 1)) return 1;
    return 0;
}
static int sel_passt(struct dom_node* n, const char* sel) {
    const char* s = sel;
    for (;;) {
        comp k[8]; int nk = 0; int comb = ' ';
        while (*s && ist_ws(*s)) s++;
        while (*s && *s != ',' && nk < 8) {
            s = comp_parse(s, &k[nk]); k[nk].comb = comb; nk++; comb = ' ';
            while (*s && ist_ws(*s)) s++;
            if (*s == '>') { comb = '>'; s++; while (*s && ist_ws(*s)) s++; }
            else if (*s == '+' || *s == '~') return 0;
            else if (*s && *s != ',' && !ident_len(s) && *s != '.' && *s != '#' && *s != '[' && *s != ':' && *s != '*') return 0;
        }
        if (nk && kette_passt(n, k, nk - 1)) return 1;
        if (*s == ',') { s++; continue; }
        return 0;
    }
}
static void sammeln(struct dom_node* n, const char* sel, js_obj* out, int nur_erstes, struct dom_node** erstes) {
    for (struct dom_node* k = n->erstes_kind; k; k = k->naechstes_geschwister) {
        if (ist_el(k) && sel_passt(k, sel)) { if (out) js_array_push(S.c, out, wrap(k)); if (erstes && !*erstes) *erstes = k; if (nur_erstes && *erstes) return; }
        sammeln(k, sel, out, nur_erstes, erstes);
        if (nur_erstes && erstes && *erstes) return;
    }
}

/* ───────── Ereignisse ───────── */
#define ATTRFN_KEY(n) ((void*)((unsigned long long)(n) | 1ULL))
static js_val attr_funktion(struct dom_node* n, const char* typ) {
    char an[24]; an[0] = 'o'; an[1] = 'n'; int i = 0; while (typ[i] && i < 20) { an[2 + i] = typ[i]; i++; } an[2 + i] = 0;
    const char* code = dom_attribut_holen(n, an); if (!code) return js_undef();
    for (lis* l = S.lis; l; l = l->next) if (l->key == ATTRFN_KEY(n) && !strcmp(l->typ, typ)) return l->fn;
    sb b = { 0, 0, 0 }; sb_add(&b, "__h=function(event){"); sb_add(&b, code); sb_add(&b, "\n};");
    js_val f = js_undef();
    if (b.p && js_ausfuehren(S.c, b.p, js_undef())) f = js_global_holen(S.c, "__h");
    else { S.nerr++; msg_add(js_letzter_fehler(S.c)); }
    if (b.p) kfree(b.p);
    lis* l = (lis*)js_mem(S.c, sizeof *l); if (l) { l->key = ATTRFN_KEY(n); strncpy(l->typ, typ, 15); l->fn = f; l->next = S.lis; S.lis = l; }
    return f;
}
static void fehler_melden(void) { S.nerr++; msg_add(js_letzter_fehler(S.c)); }
static js_val f_prevent(js_ctx* c, js_val self, int argc, js_val* argv) { if (self.t == JT_OBJ) js_setzen(c, self.u.o, "defaultPrevented", js_bool(1)); return js_undef(); }
static js_val f_stop(js_ctx* c, js_val self, int argc, js_val* argv) { if (self.t == JT_OBJ) js_setzen(c, self.u.o, "__stop", js_bool(1)); return js_undef(); }
static int handler_rufen(js_val fn, js_val self, js_val ev, int* verhindert) {
    if (!js_ist_funktion(fn)) return 0;
    js_val r; if (!js_aufrufen(S.c, fn, self, 1, &ev, &r)) { fehler_melden(); return 1; }
    if (r.t == JT_BOOL && !r.u.n) *verhindert = 1;
    return 1;
}
static js_val ev_neu(const char* typ, js_val ziel, int taste) {
    js_obj* e = js_obj_neu(S.c, JC_OBJ);
    js_setzen(S.c, e, "type", js_str(S.c, typ)); js_setzen(S.c, e, "target", ziel); js_setzen(S.c, e, "currentTarget", ziel);
    js_setzen(S.c, e, "defaultPrevented", js_bool(0)); js_setzen(S.c, e, "bubbles", js_bool(1));
    js_setzen(S.c, e, "preventDefault", S.ev_prevent); js_setzen(S.c, e, "stopPropagation", S.ev_stop);
    js_setzen(S.c, e, "stopImmediatePropagation", S.ev_stop);
    if (taste) {
        char k[2] = { (char)taste, 0 }; const char* kn = k;
        if (taste == '\n' || taste == '\r') kn = "Enter"; else if (taste == '\b') kn = "Backspace"; else if (taste == '\t') kn = "Tab"; else if (taste == 27) kn = "Escape";
        js_setzen(S.c, e, "key", js_str(S.c, kn)); js_setzen(S.c, e, "keyCode", js_zahl(taste == '\n' ? 13 : (taste >= 'a' && taste <= 'z' ? taste - 32 : taste)));
        js_setzen(S.c, e, "which", js_zahl(taste == '\n' ? 13 : taste));
    }
    return js_objval(e);
}
static int dispatch_an(void* key, js_val selfw, const char* typ, js_val ev, int* verhindert) {
    for (lis* l = S.lis; l; l = l->next) {
        if (l->key != key || strcmp(l->typ, typ)) continue;
        handler_rufen(l->fn, selfw, ev, verhindert);
        if (ev.t == JT_OBJ && js_wahr(js_holen(S.c, ev.u.o, "__stop"))) return 1;
    }
    return 0;
}
static int ereignis_intern(struct dom_node* el, const char* typ, int taste) {
    if (!S.aktiv || !el) return 0;
    int verhindert = 0;
    js_val ziel = wrap(el); js_val ev = ev_neu(typ, ziel, taste);
    char onname[24]; onname[0] = 'o'; onname[1] = 'n'; strncpy(onname + 2, typ, 18); onname[21] = 0;
    for (struct dom_node* n = el; n; n = n->eltern) {
        js_val w = wrap(n); if (ev.t == JT_OBJ) js_setzen(S.c, ev.u.o, "currentTarget", w);
        if (ist_el(n)) handler_rufen(attr_funktion(n, typ), w, ev, &verhindert);
        js_obj* o = wc_suchen(n); if (o) handler_rufen(js_holen(S.c, o, onname), w, ev, &verhindert);
        if (dispatch_an(n, w, typ, ev, &verhindert)) goto fertig;
        if (ev.t == JT_OBJ && js_wahr(js_holen(S.c, ev.u.o, "__stop"))) goto fertig;
    }
    {   /* Fenster */
        js_val wf = js_global_holen(S.c, onname); js_val wv = js_global_holen(S.c, "window");
        if (js_ist_funktion(wf)) handler_rufen(wf, wv, ev, &verhindert);
        dispatch_an((void*)1, wv, typ, ev, &verhindert);
    }
fertig:
    if (ev.t == JT_OBJ && js_wahr(js_holen(S.c, ev.u.o, "defaultPrevented"))) verhindert = 1;
    return verhindert;
}
int jsd_ereignis(struct dom_node* el, const char* typ, int taste) { return ereignis_intern(el, typ, taste); }

/* ───────── Methoden ───────── */
#define ARG(i) ((i) < argc ? argv[i] : js_undef())
#define SELF_ND struct dom_node* n = nd(self); if (!n) return js_undef();
static js_val m_getattr(js_ctx* c, js_val self, int argc, js_val* argv) { SELF_ND const char* v = dom_attribut_holen(n, js_zu_str(c, ARG(0))); return v ? js_str(c, v) : js_null(); }
static js_val m_setattr(js_ctx* c, js_val self, int argc, js_val* argv) { SELF_ND const char* nm = js_zu_str(c, ARG(0)); const char* v = js_zu_str(c, ARG(1));
    if (ist_el(n)) { if (!ci(nm, "value") && form_wert_schreiben(n, v)) { S.dirty = 1; } attr_setzen(n, nm, v); } return js_undef(); }
static js_val m_remattr(js_ctx* c, js_val self, int argc, js_val* argv) { SELF_ND attr_loeschen(n, js_zu_str(c, ARG(0))); return js_undef(); }
static js_val m_hasattr(js_ctx* c, js_val self, int argc, js_val* argv) { SELF_ND return js_bool(dom_attribut_holen(n, js_zu_str(c, ARG(0))) != 0); }
static js_val m_append(js_ctx* c, js_val self, int argc, js_val* argv) {
    SELF_ND struct dom_node* k = nd(ARG(0)); if (!k || !n->typ || ist_vorfahr(k, n)) return js_undef();
    kind_anhaengen(n, k); return ARG(0);
}
static js_val m_appendmany(js_ctx* c, js_val self, int argc, js_val* argv) {
    SELF_ND for (int i = 0; i < argc; i++) { struct dom_node* k = nd(argv[i]); if (k && !ist_vorfahr(k, n)) kind_anhaengen(n, k); else if (!k) { struct dom_node* t = knoten_neu(DOM_TEXT); if (t) { t->text = kdup(js_zu_str(c, argv[i])); if (t->text) kind_anhaengen(n, t); else kfree(t); } } }
    return js_undef();
}
static js_val m_insertbefore(js_ctx* c, js_val self, int argc, js_val* argv) {
    SELF_ND struct dom_node* k = nd(ARG(0)); struct dom_node* r = nd(ARG(1)); if (!k || ist_vorfahr(k, n)) return js_undef();
    kind_vor(n, k, r); return ARG(0);
}
static js_val m_removechild(js_ctx* c, js_val self, int argc, js_val* argv) { SELF_ND struct dom_node* k = nd(ARG(0)); if (k && k->eltern == n) kind_loesen(k); return ARG(0); }
static js_val m_remove(js_ctx* c, js_val self, int argc, js_val* argv) { SELF_ND kind_loesen(n); return js_undef(); }
static js_val m_replacechild(js_ctx* c, js_val self, int argc, js_val* argv) {
    SELF_ND struct dom_node* neu = nd(ARG(0)); struct dom_node* alt = nd(ARG(1)); if (!neu || !alt || alt->eltern != n || ist_vorfahr(neu, n)) return js_undef();
    kind_vor(n, neu, alt); kind_loesen(alt); return ARG(1);
}
static struct dom_node* klonen(struct dom_node* n, int tief) {
    struct dom_node* k = knoten_neu(n->typ); if (!k) return 0;
    memcpy(k->tag, n->tag, sizeof k->tag);
    if (n->text) { k->text = kdup(n->text); if (!k->text) { kfree(k); return 0; } }
    struct dom_attribut** pp = &k->attribute;
    for (struct dom_attribut* a = n->attribute; a; a = a->naechstes) { struct dom_attribut* b = (struct dom_attribut*)kmalloc(sizeof *b); if (!b) break; b->name = kdup(a->name); b->wert = kdup(a->wert); b->naechstes = 0; *pp = b; pp = &b->naechstes; }
    if (tief) for (struct dom_node* c = n->erstes_kind; c; c = c->naechstes_geschwister) { struct dom_node* cc = klonen(c, 1); if (cc) { cc->eltern = k; if (k->letztes_kind) k->letztes_kind->naechstes_geschwister = cc; else k->erstes_kind = cc; k->letztes_kind = cc; } }
    return k;
}
static js_val m_clone(js_ctx* c, js_val self, int argc, js_val* argv) { SELF_ND return wrap(klonen(n, js_wahr(ARG(0)))); }
static js_val m_contains(js_ctx* c, js_val self, int argc, js_val* argv) { SELF_ND struct dom_node* k = nd(ARG(0)); return js_bool(k && ist_vorfahr(n, k)); }
static js_val m_qs(js_ctx* c, js_val self, int argc, js_val* argv) { SELF_ND struct dom_node* e = 0; sammeln(n, js_zu_str(c, ARG(0)), 0, 1, &e); return e ? wrap(e) : js_null(); }
static js_val m_qsa(js_ctx* c, js_val self, int argc, js_val* argv) { SELF_ND js_obj* a = js_array_neu(c); sammeln(n, js_zu_str(c, ARG(0)), a, 0, 0); return js_objval(a); }
static js_val m_matches(js_ctx* c, js_val self, int argc, js_val* argv) { SELF_ND return js_bool(sel_passt(n, js_zu_str(c, ARG(0)))); }
static js_val m_closest(js_ctx* c, js_val self, int argc, js_val* argv) { SELF_ND const char* s = js_zu_str(c, ARG(0)); for (; n; n = n->eltern) if (sel_passt(n, s)) return wrap(n); return js_null(); }
static struct dom_node* id_suchen(struct dom_node* n, const char* id) {
    for (struct dom_node* k = n->erstes_kind; k; k = k->naechstes_geschwister) {
        if (ist_el(k)) { const char* v = dom_attribut_holen(k, "id"); if (v && !strcmp(v, id)) return k; }
        struct dom_node* r = id_suchen(k, id); if (r) return r;
    }
    return 0;
}
static js_val m_byid(js_ctx* c, js_val self, int argc, js_val* argv) { SELF_ND struct dom_node* e = id_suchen(n, js_zu_str(c, ARG(0))); return e ? wrap(e) : js_null(); }
static js_val m_bytag(js_ctx* c, js_val self, int argc, js_val* argv) { SELF_ND const char* t = js_zu_str(c, ARG(0)); js_obj* a = js_array_neu(c); if (!strcmp(t, "*")) sammeln(n, "*", a, 0, 0); else { char sel[40]; strncpy(sel, t, 39); sel[39] = 0; sammeln(n, sel, a, 0, 0); } return js_objval(a); }
static js_val m_byclass(js_ctx* c, js_val self, int argc, js_val* argv) { SELF_ND char sel[48]; sel[0] = '.'; strncpy(sel + 1, js_zu_str(c, ARG(0)), 40); sel[41] = 0; js_obj* a = js_array_neu(c); sammeln(n, sel, a, 0, 0); return js_objval(a); }
static js_val m_byname(js_ctx* c, js_val self, int argc, js_val* argv) { SELF_ND char sel[80]; sel[0] = '['; strcpy(sel + 1, "name=\""); strncpy(sel + 7, js_zu_str(c, ARG(0)), 50); sel[57] = 0; strcat(sel, "\"]"); js_obj* a = js_array_neu(c); sammeln(n, sel, a, 0, 0); return js_objval(a); }
static js_val m_create(js_ctx* c, js_val self, int argc, js_val* argv) {
    const char* t = js_zu_str(c, ARG(0)); struct dom_node* n = knoten_neu(DOM_ELEMENT); if (!n) return js_null();
    int i = 0; while (t[i] && i < 15) { n->tag[i] = kl(t[i]); i++; } n->tag[i] = 0; return wrap(n);
}
static js_val m_createtext(js_ctx* c, js_val self, int argc, js_val* argv) { struct dom_node* n = knoten_neu(DOM_TEXT); if (!n) return js_null(); n->text = kdup(js_zu_str(c, ARG(0))); if (!n->text) { kfree(n); return js_null(); } return wrap(n); }
static void* lis_key(js_val self) { int a; void* p = js_wirt_zeiger(self, &a); if (a == A_KNOTEN) return p; if (a == A_FENSTER) return (void*)1; if (self.t == JT_OBJ || self.t == JT_UNDEF) return (void*)1; return 0; }
static js_val m_addlis(js_ctx* c, js_val self, int argc, js_val* argv) {
    void* k = lis_key(self); if (!k || !js_ist_funktion(ARG(1))) return js_undef();
    const char* t = js_zu_str(c, ARG(0));
    for (lis* l = S.lis; l; l = l->next) if (l->key == k && !strcmp(l->typ, t) && l->fn.u.o == argv[1].u.o) return js_undef();
    lis* l = (lis*)js_mem(c, sizeof *l); if (!l) return js_undef(); l->key = k; strncpy(l->typ, t, 15); l->fn = argv[1];
    lis** pp = &S.lis; while (*pp) pp = &(*pp)->next; *pp = l; return js_undef();
}
static js_val m_remlis(js_ctx* c, js_val self, int argc, js_val* argv) {
    void* k = lis_key(self); const char* t = js_zu_str(c, ARG(0)); if (!js_ist_funktion(ARG(1))) return js_undef();
    for (lis* l = S.lis; l; l = l->next) if (l->key == k && !strcmp(l->typ, t) && l->fn.u.o == argv[1].u.o) l->key = 0;
    return js_undef();
}
static js_val m_dispatch(js_ctx* c, js_val self, int argc, js_val* argv) {
    SELF_ND js_val ev = ARG(0); if (ev.t != JT_OBJ) return js_bool(1);
    const char* t = js_zu_str(c, js_holen(c, ev.u.o, "type")); return js_bool(!ereignis_intern(n, t, 0));
}
static struct dom_node* formular_von(struct dom_node* n) { for (; n; n = n->eltern) if (hat_tag(n, "form")) return n; return 0; }
static js_val m_click(js_ctx* c, js_val self, int argc, js_val* argv) {
    SELF_ND if (ereignis_intern(n, "click", 0)) return js_undef();
    if (form_ist_absenden(n)) { S.absenden = n; return js_undef(); }
    if (form_ist_feld(n) && (hat_tag(n, "input")) ) { const char* t = dom_attribut_holen(n, "type"); if (t && (!ci(t, "checkbox"))) { form_haken_schreiben(n, !form_haken_lesen(n)); ereignis_intern(n, "change", 0); S.dirty = 1; } else if (t && !ci(t, "radio")) { form_haken_schreiben(n, 1); ereignis_intern(n, "change", 0); S.dirty = 1; } }
    for (struct dom_node* a = n; a; a = a->eltern) if (hat_tag(a, "a")) { const char* h = dom_attribut_holen(a, "href"); if (h && h[0] && strncmp(h, "javascript:", 11)) { strncpy(S.nav, h, sizeof S.nav - 1); S.nav_da = 1; } break; }
    return js_undef();
}
static js_val m_submit(js_ctx* c, js_val self, int argc, js_val* argv) { SELF_ND if (hat_tag(n, "form")) S.absenden = n; return js_undef(); }
static js_val m_focus(js_ctx* c, js_val self, int argc, js_val* argv) { SELF_ND if (form_ist_steuerelement(n)) { form_fokus_setzen(n); S.dirty = 1; } return js_undef(); }
static js_val m_blur(js_ctx* c, js_val self, int argc, js_val* argv) { SELF_ND if (form_fokus == n) { form_fokus_setzen(0); S.dirty = 1; } return js_undef(); }
static js_val m_write(js_ctx* c, js_val self, int argc, js_val* argv) {
    struct dom_node* b = 0; sammeln(S.doc, "body", 0, 1, &b); if (!b) return js_undef();
    struct dom_node* tmp = knoten_neu(DOM_ELEMENT); if (!tmp) return js_undef(); strcpy(tmp->tag, "div");
    html_setzen(tmp, js_zu_str(c, ARG(0)));
    struct dom_node* k = tmp->erstes_kind; while (k) { struct dom_node* nx = k->naechstes_geschwister; kind_anhaengen(b, k); k = nx; }
    tmp->erstes_kind = tmp->letztes_kind = 0; kfree(tmp); return js_undef();
}
static js_val m_alert(js_ctx* c, js_val self, int argc, js_val* argv) { char t[200]; strcpy(t, "alert: "); strncpy(t + 7, js_zu_str(c, ARG(0)), 180); t[190] = 0; msg_add(t); return js_undef(); }
static js_val m_confirm(js_ctx* c, js_val self, int argc, js_val* argv) { char t[200]; strcpy(t, "confirm (ohne Fenster, Antwort: nein): "); strncpy(t + 39, js_zu_str(c, ARG(0)), 150); t[190] = 0; msg_add(t); return js_bool(0); }
static js_val m_prompt(js_ctx* c, js_val self, int argc, js_val* argv) { char t[200]; strcpy(t, "prompt (ohne Fenster, Antwort: abgebrochen): "); strncpy(t + 44, js_zu_str(c, ARG(0)), 140); t[190] = 0; msg_add(t); return js_null(); }
static js_val m_wall(js_ctx* c, js_val self, int argc, js_val* argv) { return js_zahl((long long)(S.wall0_ms + (ms_jetzt() - S.tick0))); }
static js_val m_nav(js_ctx* c, js_val self, int argc, js_val* argv) { const char* u = js_zu_str(c, ARG(0)); strncpy(S.nav, u, sizeof S.nav - 1); S.nav[sizeof S.nav - 1] = 0; S.nav_da = 1; return js_undef(); }
static js_val m_reload(js_ctx* c, js_val self, int argc, js_val* argv) { strncpy(S.nav, S.url, sizeof S.nav - 1); S.nav_da = 1; return js_undef(); }
static js_val m_noop(js_ctx* c, js_val self, int argc, js_val* argv) { return js_undef(); }

/* classList / style */
static void klassen_aendern(struct dom_node* n, const char* name, int modus /*0 add 1 remove 2 toggle*/, int* war) {
    const char* alt = dom_attribut_holen(n, "class"); if (!alt) alt = "";
    int hat = hat_klasse(alt, name); *war = hat;
    if ((modus == 0 && hat) || (modus == 1 && !hat)) return;
    sb b = { 0, 0, 0 }; int rem = modus == 1 || (modus == 2 && hat);
    if (rem) {
        for (const char* p = alt; *p;) { while (ist_ws(*p)) p++; const char* q = p; while (*q && !ist_ws(*q)) q++; if (q > p) { if (!((size_t)(q - p) == strlen(name) && !strncmp(p, name, (size_t)(q - p)))) { if (b.n) sb_add(&b, " "); sb_add_n(&b, p, (int)(q - p)); } } p = q; }
    } else { sb_add(&b, alt); if (b.n && !ist_ws(b.p[b.n - 1])) sb_add(&b, " "); sb_add(&b, name); }
    attr_setzen(n, "class", b.p ? b.p : ""); if (b.p) kfree(b.p);
}
static js_val cl_gen(js_val self, int argc, js_val* argv, int modus) {
    int a; struct dom_node* n = (struct dom_node*)js_wirt_zeiger(self, &a); if (!n || a != A_KLASSEN) return js_undef();
    int war; klassen_aendern(n, js_zu_str(S.c, ARG(0)), modus, &war);
    return modus == 2 ? js_bool(!war) : js_undef();
}
static js_val cl_add(js_ctx* c, js_val self, int argc, js_val* argv) { return cl_gen(self, argc, argv, 0); }
static js_val cl_remove(js_ctx* c, js_val self, int argc, js_val* argv) { return cl_gen(self, argc, argv, 1); }
static js_val cl_toggle(js_ctx* c, js_val self, int argc, js_val* argv) { return cl_gen(self, argc, argv, 2); }
static js_val cl_contains(js_ctx* c, js_val self, int argc, js_val* argv) { int a; struct dom_node* n = (struct dom_node*)js_wirt_zeiger(self, &a); if (!n || a != A_KLASSEN) return js_bool(0); const char* k = dom_attribut_holen(n, "class"); return js_bool(k && hat_klasse(k, js_zu_str(c, ARG(0)))); }

static void kebab(const char* in, char* out, int max) {
    int o = 0; for (; *in && o < max - 2; in++) { if (*in >= 'A' && *in <= 'Z') { out[o++] = '-'; out[o++] = (char)(*in + 32); } else out[o++] = *in; } out[o] = 0;
}
static void stil_aendern(struct dom_node* n, const char* prop, const char* wert) {
    const char* alt = dom_attribut_holen(n, "style"); if (!alt) alt = "";
    sb b = { 0, 0, 0 }; size_t pl = strlen(prop);
    for (const char* p = alt; *p;) {
        const char* q = p; while (*q && *q != ';') q++;
        const char* s = p; while (ist_ws(*s)) s++;
        const char* dp = s; while (dp < q && *dp != ':') dp++;
        size_t nl = (size_t)(dp - s); while (nl && ist_ws(s[nl - 1])) nl--;
        if (q > s && !(nl == pl && !strncmp(s, prop, nl))) { sb_add_n(&b, s, (int)(q - s)); sb_add(&b, ";"); }
        p = *q ? q + 1 : q;
    }
    if (wert[0]) { sb_add(&b, prop); sb_add(&b, ":"); sb_add(&b, wert); sb_add(&b, ";"); }
    attr_setzen(n, "style", b.p ? b.p : ""); if (b.p) kfree(b.p);
}
static js_val stil_lesen_prop(struct dom_node* n, const char* prop) {
    const char* alt = dom_attribut_holen(n, "style"); if (!alt) return js_str(S.c, ""); size_t pl = strlen(prop); js_val r = js_str(S.c, "");
    for (const char* p = alt; *p;) {
        const char* q = p; while (*q && *q != ';') q++;
        const char* s = p; while (ist_ws(*s)) s++;
        const char* dp = s; while (dp < q && *dp != ':') dp++;
        size_t nl = (size_t)(dp - s); while (nl && ist_ws(s[nl - 1])) nl--;
        if (dp < q && nl == pl && !strncmp(s, prop, nl)) { const char* v = dp + 1; while (v < q && ist_ws(*v)) v++; size_t vl = (size_t)(q - v); while (vl && ist_ws(v[vl - 1])) vl--; char tmp[160]; if (vl > 159) vl = 159; memcpy(tmp, v, vl); tmp[vl] = 0; r = js_str(S.c, tmp); }
        p = *q ? q + 1 : q;
    }
    return r;
}
static js_val st_setprop(js_ctx* c, js_val self, int argc, js_val* argv) { int a; struct dom_node* n = (struct dom_node*)js_wirt_zeiger(self, &a); if (n && a == A_STIL) stil_aendern(n, js_zu_str(c, ARG(0)), js_zu_str(c, ARG(1))); return js_undef(); }
static js_val st_getprop(js_ctx* c, js_val self, int argc, js_val* argv) { int a; struct dom_node* n = (struct dom_node*)js_wirt_zeiger(self, &a); if (n && a == A_STIL) return stil_lesen_prop(n, js_zu_str(c, ARG(0))); return js_str(c, ""); }
static js_val st_remprop(js_ctx* c, js_val self, int argc, js_val* argv) { int a; struct dom_node* n = (struct dom_node*)js_wirt_zeiger(self, &a); if (n && a == A_STIL) stil_aendern(n, js_zu_str(c, ARG(0)), ""); return js_undef(); }

/* Methodentabelle */
typedef struct { const char* name; js_native_fn f; } meth;
static const meth METH[] = {
    { "getAttribute", m_getattr }, { "setAttribute", m_setattr }, { "removeAttribute", m_remattr }, { "hasAttribute", m_hasattr },
    { "appendChild", m_append }, { "append", m_appendmany }, { "insertBefore", m_insertbefore }, { "removeChild", m_removechild }, { "remove", m_remove }, { "replaceChild", m_replacechild },
    { "cloneNode", m_clone }, { "contains", m_contains }, { "querySelector", m_qs }, { "querySelectorAll", m_qsa }, { "matches", m_matches }, { "closest", m_closest },
    { "getElementById", m_byid }, { "getElementsByTagName", m_bytag }, { "getElementsByClassName", m_byclass }, { "getElementsByName", m_byname },
    { "createElement", m_create }, { "createTextNode", m_createtext }, { "addEventListener", m_addlis }, { "removeEventListener", m_remlis }, { "dispatchEvent", m_dispatch },
    { "click", m_click }, { "submit", m_submit }, { "focus", m_focus }, { "blur", m_blur }, { "write", m_write }, { "writeln", m_write },
    { "alert", m_alert }, { "confirm", m_confirm }, { "prompt", m_prompt }, { "assign", m_nav }, { "replace", m_nav }, { "reload", m_reload },
    { "scrollTo", m_noop }, { "scrollIntoView", m_noop }, { "select", m_noop }, { "reset", m_noop },
    { 0, 0 }
};
static js_val methode_holen(const char* name) {
    for (int i = 0; METH[i].name; i++) if (!strcmp(METH[i].name, name)) { if (S.methods[i].t == 0) S.methods[i] = js_native(S.c, METH[i].f); return S.methods[i]; }
    return js_undef();
}

/* ───────── Eigenschaften ───────── */
static const struct { const char* js; const char* attr; } REFL[] = {
    { "id", "id" }, { "className", "class" }, { "title", "title" }, { "href", "href" }, { "src", "src" }, { "name", "name" }, { "placeholder", "placeholder" }, { "alt", "alt" },
    { "action", "action" }, { "method", "method" }, { "htmlFor", "for" }, { "target", "target" }, { "rel", "rel" }, { "lang", "lang" }, { "colSpan", "colspan" }, { "width", "width" }, { "height", "height" },
    { "maxLength", "maxlength" }, { "min", "min" }, { "max", "max" }, { "pattern", "pattern" }, { "role", "role" }, { 0, 0 }
};
static struct dom_node* dok_finden(const char* tag) { struct dom_node* e = 0; sammeln(S.doc, tag, 0, 1, &e); return e; }
static js_val kinder_liste(struct dom_node* n, int nur_el) { js_obj* a = js_array_neu(S.c); for (struct dom_node* k = n->erstes_kind; k; k = k->naechstes_geschwister) if (!nur_el || ist_el(k)) js_array_push(S.c, a, wrap(k)); return js_objval(a); }
static struct dom_node* naechster(struct dom_node* n, int el) { for (n = n->naechstes_geschwister; n; n = n->naechstes_geschwister) if (!el || ist_el(n)) return n; return 0; }
static struct dom_node* vorheriger(struct dom_node* n, int el) { if (!n->eltern) return 0; struct dom_node* v = 0; for (struct dom_node* k = n->eltern->erstes_kind; k && k != n; k = k->naechstes_geschwister) if (!el || ist_el(k)) v = k; return v; }
static struct dom_node* titel_el(void) { return dok_finden("title"); }
static void aufwaerts(struct dom_node* n, char* out) { int i = 0; for (const char* t = n->tag; *t && i < 15; t++) out[i++] = (char)(*t >= 'a' && *t <= 'z' ? *t - 32 : *t); out[i] = 0; }

static int lesen_knoten(js_ctx* c, js_obj* o, struct dom_node* n, const char* name, js_val* out) {
    js_val m = methode_holen(name);
    if (m.t != 0 && m.t != JT_UNDEF) { *out = m; return 1; }
    int dok = n->typ == DOM_DOKUMENT;
    if (!strcmp(name, "nodeType")) { *out = js_zahl(dok ? 9 : n->typ == DOM_TEXT ? 3 : n->typ == DOM_KOMMENTAR ? 8 : 1); return 1; }
    if (!strcmp(name, "nodeName") || !strcmp(name, "tagName")) { char t[20]; if (dok) strcpy(t, "#document"); else if (n->typ == DOM_TEXT) strcpy(t, "#text"); else aufwaerts(n, t); *out = js_str(c, t); return 1; }
    if (!strcmp(name, "textContent") || !strcmp(name, "innerText")) { sb b = { 0, 0, 0 }; if (n->typ == DOM_TEXT) sb_add(&b, n->text ? n->text : ""); else tc_rek(n, &b); *out = sb_js(&b); return 1; }
    if (n->typ == DOM_TEXT && (!strcmp(name, "data") || !strcmp(name, "nodeValue"))) { *out = js_str(c, n->text ? n->text : ""); return 1; }
    if (!strcmp(name, "innerHTML")) { sb b = { 0, 0, 0 }; html_rek(n, &b); *out = sb_js(&b); return 1; }
    if (!strcmp(name, "parentNode") || !strcmp(name, "parentElement")) { *out = n->eltern && (strcmp(name, "parentElement") || n->eltern->typ == DOM_ELEMENT) ? wrap(n->eltern) : js_null(); return 1; }
    if (!strcmp(name, "children")) { *out = kinder_liste(n, 1); return 1; }
    if (!strcmp(name, "childNodes")) { *out = kinder_liste(n, 0); return 1; }
    if (!strcmp(name, "childElementCount")) { int k = 0; for (struct dom_node* x = n->erstes_kind; x; x = x->naechstes_geschwister) k += ist_el(x); *out = js_zahl(k); return 1; }
    if (!strcmp(name, "firstChild")) { *out = wrap(n->erstes_kind); return 1; }
    if (!strcmp(name, "lastChild")) { *out = wrap(n->letztes_kind); return 1; }
    if (!strcmp(name, "firstElementChild")) { struct dom_node* k = n->erstes_kind; while (k && !ist_el(k)) k = k->naechstes_geschwister; *out = wrap(k); return 1; }
    if (!strcmp(name, "lastElementChild")) { struct dom_node* r = 0; for (struct dom_node* k = n->erstes_kind; k; k = k->naechstes_geschwister) if (ist_el(k)) r = k; *out = wrap(r); return 1; }
    if (!strcmp(name, "nextSibling")) { *out = wrap(naechster(n, 0)); return 1; }
    if (!strcmp(name, "nextElementSibling")) { *out = wrap(naechster(n, 1)); return 1; }
    if (!strcmp(name, "previousSibling")) { *out = wrap(vorheriger(n, 0)); return 1; }
    if (!strcmp(name, "previousElementSibling")) { *out = wrap(vorheriger(n, 1)); return 1; }
    if (!strcmp(name, "ownerDocument")) { *out = wrap(S.doc); return 1; }
    if (!strcmp(name, "style") && ist_el(n)) { js_val s = js_holen(c, o, "__style"); if (s.t != JT_OBJ) { js_obj* so = js_wirt_neu(c, n, A_STIL); s = js_objval(so); js_setzen(c, o, "__style", s); } *out = s; return 1; }
    if (!strcmp(name, "classList") && ist_el(n)) { js_val s = js_holen(c, o, "__cl"); if (s.t != JT_OBJ) { js_obj* so = js_wirt_neu(c, n, A_KLASSEN); s = js_objval(so); js_setzen(c, o, "__cl", s); } *out = s; return 1; }
    if (!strcmp(name, "dataset") && ist_el(n)) { js_obj* d = js_obj_neu(c, JC_OBJ); for (struct dom_attribut* a = n->attribute; a; a = a->naechstes) if (!strncmp(a->name, "data-", 5)) { char k[40]; int j = 0; for (const char* p = a->name + 5; *p && j < 38; p++) { if (*p == '-' && p[1]) { p++; k[j++] = (char)(*p >= 'a' && *p <= 'z' ? *p - 32 : *p); } else k[j++] = *p; } k[j] = 0; js_setzen(c, d, k, js_str(c, a->wert)); } *out = js_objval(d); return 1; }
    if (!strcmp(name, "offsetWidth") || !strcmp(name, "clientWidth") || !strcmp(name, "scrollWidth")) { *out = js_zahl(n->w); return 1; }
    if (!strcmp(name, "offsetHeight") || !strcmp(name, "clientHeight") || !strcmp(name, "scrollHeight")) { *out = js_zahl(n->h); return 1; }
    if (!strcmp(name, "offsetTop")) { *out = js_zahl(n->y); return 1; }
    if (!strcmp(name, "offsetLeft")) { *out = js_zahl(n->x); return 1; }
    if (!strcmp(name, "scrollTop") || !strcmp(name, "scrollLeft")) { *out = js_zahl(0); return 1; }
    if (dok) {
        if (!strcmp(name, "body")) { *out = wrap(dok_finden("body")); return 1; }
        if (!strcmp(name, "head")) { *out = wrap(dok_finden("head")); return 1; }
        if (!strcmp(name, "documentElement")) { *out = wrap(dok_finden("html")); return 1; }
        if (!strcmp(name, "title")) { struct dom_node* t = titel_el(); sb b = { 0, 0, 0 }; if (t) tc_roh(t, &b); *out = sb_js(&b); return 1; }
        if (!strcmp(name, "URL") || !strcmp(name, "documentURI")) { *out = js_str(c, S.url); return 1; }
        if (!strcmp(name, "location")) { *out = js_global_holen(c, "location"); return 1; }
        if (!strcmp(name, "cookie") || !strcmp(name, "referrer") || !strcmp(name, "domain")) { *out = js_str(c, ""); return 1; }
        if (!strcmp(name, "readyState")) { *out = js_str(c, "complete"); return 1; }
        if (!strcmp(name, "forms")) { js_obj* a = js_array_neu(c); sammeln(S.doc, "form", a, 0, 0); *out = js_objval(a); return 1; }
        return 0;
    }
    if (!ist_el(n)) return 0;
    if (!strcmp(name, "value")) { const char* v = form_wert_lesen(n); if (!v) { v = dom_attribut_holen(n, "value"); if (!v && hat_tag(n, "option")) { sb b = { 0, 0, 0 }; tc_roh(n, &b); *out = sb_js(&b); return 1; } if (!v) v = ""; } *out = js_str(c, v); return 1; }
    if (!strcmp(name, "checked")) { *out = js_bool(form_haken_lesen(n)); return 1; }
    if (!strcmp(name, "selectedIndex")) { *out = js_zahl(form_auswahl_lesen(n)); return 1; }
    if (!strcmp(name, "selected") && hat_tag(n, "option")) { struct dom_node* s = n->eltern; while (s && !hat_tag(s, "select")) s = s->eltern; int idx = 0, i = 0; if (s) { struct dom_node* st[32]; int sp = 0; st[sp++] = s; (void)st; for (struct dom_node* k = s->erstes_kind; k; k = k->naechstes_geschwister) { if (hat_tag(k, "option")) { if (k == n) idx = i; i++; } } *out = js_bool(form_auswahl_lesen(s) == idx); } else *out = js_bool(0); return 1; }
    if (!strcmp(name, "disabled") || !strcmp(name, "hidden") || !strcmp(name, "readOnly") || !strcmp(name, "required") || !strcmp(name, "multiple")) { char a[12]; kebab(name, a, sizeof a); *out = js_bool(dom_attribut_holen(n, !strcmp(name, "readOnly") ? "readonly" : a) != 0); return 1; }
    if (!strcmp(name, "type") && hat_tag(n, "input")) { const char* t = dom_attribut_holen(n, "type"); *out = js_str(c, t ? t : "text"); return 1; }
    if (!strcmp(name, "options") && hat_tag(n, "select")) { js_obj* a = js_array_neu(c); sammeln(n, "option", a, 0, 0); *out = js_objval(a); return 1; }
    if (!strcmp(name, "elements") && hat_tag(n, "form")) { js_obj* a = js_array_neu(c); sammeln(n, "input, select, textarea, button", a, 0, 0); *out = js_objval(a); return 1; }
    if (!strcmp(name, "form")) { *out = wrap(formular_von(n)); return 1; }
    for (int i = 0; REFL[i].js; i++) if (!strcmp(name, REFL[i].js)) { const char* v = dom_attribut_holen(n, REFL[i].attr); *out = js_str(c, v ? v : ""); return 1; }
    return 0;
}
static int schreiben_knoten(js_ctx* c, js_obj* o, struct dom_node* n, const char* name, js_val v) {
    const char* s;
    if (!strcmp(name, "textContent") || !strcmp(name, "innerText")) { s = js_zu_str(c, v); if (n->typ == DOM_TEXT) { char* t = kdup(s); if (t) { if (n->text) kfree(n->text); n->text = t; S.dirty = 1; } } else text_setzen(n, s); return 1; }
    if (n->typ == DOM_TEXT && (!strcmp(name, "data") || !strcmp(name, "nodeValue"))) { char* t = kdup(js_zu_str(c, v)); if (t) { if (n->text) kfree(n->text); n->text = t; S.dirty = 1; } return 1; }
    if (!strcmp(name, "innerHTML")) { if (ist_el(n)) html_setzen(n, js_zu_str(c, v)); return 1; }
    if (n->typ == DOM_DOKUMENT) {
        if (!strcmp(name, "title")) { struct dom_node* t = titel_el(); if (t) text_setzen(t, js_zu_str(c, v)); return 1; }
        if (!strcmp(name, "cookie")) return 1;
        if (!strcmp(name, "location")) { strncpy(S.nav, js_zu_str(c, v), sizeof S.nav - 1); S.nav_da = 1; return 1; }
        return 0;
    }
    if (!ist_el(n)) return 0;
    if (!strcmp(name, "value")) { s = js_zu_str(c, v); if (form_wert_schreiben(n, s)) { S.dirty = 1; return 1; } attr_setzen(n, "value", s); return 1; }
    if (!strcmp(name, "checked")) { form_haken_schreiben(n, js_wahr(v)); S.dirty = 1; return 1; }
    if (!strcmp(name, "selectedIndex")) { int ok; long long i = js_zu_zahl(c, v, &ok); if (ok) { form_auswahl_schreiben(n, (int)i); S.dirty = 1; } return 1; }
    if (!strcmp(name, "disabled") || !strcmp(name, "hidden") || !strcmp(name, "readOnly") || !strcmp(name, "required") || !strcmp(name, "multiple")) { char a[12]; kebab(name, a, sizeof a); const char* an = !strcmp(name, "readOnly") ? "readonly" : a; if (js_wahr(v)) attr_setzen(n, an, ""); else attr_loeschen(n, an); return 1; }
    for (int i = 0; REFL[i].js; i++) if (!strcmp(name, REFL[i].js)) { attr_setzen(n, REFL[i].attr, js_zu_str(c, v)); return 1; }
    return 0;
}
static int lesen_ort(js_ctx* c, const char* name, js_val* out) {
    const char* u = S.url; const char* sch = strstr(u, "://");
    char t[400];
    if (!strcmp(name, "href")) { *out = js_str(c, u); return 1; }
    if (!strcmp(name, "protocol")) { size_t l = sch ? (size_t)(sch - u) : 4; memcpy(t, sch ? u : "file", l); t[l] = ':'; t[l + 1] = 0; *out = js_str(c, t); return 1; }
    const char* h = sch ? sch + 3 : u; const char* pf = h; while (*pf && *pf != '/' && *pf != '?' && *pf != '#') pf++;
    if (!strcmp(name, "host") || !strcmp(name, "hostname") || !strcmp(name, "origin")) { size_t l = sch ? (size_t)(pf - h) : 0; memcpy(t, h, l); t[l] = 0; if (!strcmp(name, "hostname")) { char* p = strchr(t, ':'); if (p) *p = 0; } if (!strcmp(name, "origin")) { char o[420]; size_t sl = sch ? (size_t)(sch - u) : 0; memcpy(o, u, sl); strcpy(o + sl, "://"); strcpy(o + sl + 3, t); *out = js_str(c, o); return 1; } *out = js_str(c, t); return 1; }
    if (!strcmp(name, "pathname")) { size_t l = 0; const char* p = pf; while (p[l] && p[l] != '?' && p[l] != '#') l++; memcpy(t, p, l); t[l] = 0; *out = js_str(c, l ? t : "/"); return 1; }
    if (!strcmp(name, "search")) { const char* q = strchr(u, '?'); if (!q) { *out = js_str(c, ""); return 1; } size_t l = 0; while (q[l] && q[l] != '#') l++; memcpy(t, q, l); t[l] = 0; *out = js_str(c, t); return 1; }
    if (!strcmp(name, "hash")) { const char* q = strchr(u, '#'); *out = js_str(c, q ? q : ""); return 1; }
    js_val m = methode_holen(name); if (m.t != JT_UNDEF && m.t != 0) { *out = m; return 1; }
    return 0;
}
static int hook_lesen(js_ctx* c, js_obj* o, const char* name, js_val* out) {
    if (!strncmp(name, "__", 2)) return 0;
    switch (js_obj_art(o)) {
    case A_KNOTEN: if (!js_obj_host(o)) { *out = js_undef(); return 1; } return lesen_knoten(c, o, (struct dom_node*)js_obj_host(o), name, out);
    case A_STIL: {
        struct dom_node* n = (struct dom_node*)js_obj_host(o); if (!n) { *out = js_undef(); return 1; }
        if (!strcmp(name, "setProperty")) { *out = js_native(c, st_setprop); return 1; }
        if (!strcmp(name, "getPropertyValue")) { *out = js_native(c, st_getprop); return 1; }
        if (!strcmp(name, "removeProperty")) { *out = js_native(c, st_remprop); return 1; }
        if (!strcmp(name, "cssText")) { const char* v = dom_attribut_holen(n, "style"); *out = js_str(c, v ? v : ""); return 1; }
        char k[64]; kebab(name, k, sizeof k); *out = stil_lesen_prop(n, k); return 1;
    }
    case A_KLASSEN: {
        struct dom_node* n = (struct dom_node*)js_obj_host(o); if (!n) { *out = js_undef(); return 1; }
        if (!strcmp(name, "add")) { *out = js_native(c, cl_add); return 1; } if (!strcmp(name, "remove")) { *out = js_native(c, cl_remove); return 1; }
        if (!strcmp(name, "toggle")) { *out = js_native(c, cl_toggle); return 1; } if (!strcmp(name, "contains")) { *out = js_native(c, cl_contains); return 1; }
        if (!strcmp(name, "value") || !strcmp(name, "toString")) { const char* v = dom_attribut_holen(n, "class"); *out = js_str(c, v ? v : ""); return 1; }
        return 0;
    }
    case A_FENSTER: {
        if (!strcmp(name, "innerWidth") || !strcmp(name, "outerWidth")) { *out = js_zahl(640); return 1; }
        if (!strcmp(name, "innerHeight") || !strcmp(name, "outerHeight")) { *out = js_zahl(400); return 1; }
        if (!strcmp(name, "devicePixelRatio")) { *out = js_zahl(1); return 1; }
        if (!strcmp(name, "scrollY") || !strcmp(name, "scrollX") || !strcmp(name, "pageYOffset")) { *out = js_zahl(0); return 1; }
        if (!strcmp(name, "window") || !strcmp(name, "self") || !strcmp(name, "globalThis") || !strcmp(name, "top") || !strcmp(name, "parent")) { *out = js_global_holen(c, "window"); return 1; }
        js_val m = methode_holen(name); if (m.t != 0 && m.t != JT_UNDEF) { *out = m; return 1; }
        js_val g = js_global_holen(c, name); if (g.t != JT_UNDEF) { *out = g; return 1; }
        *out = js_undef(); return 1;
    }
    case A_ORT: return lesen_ort(c, name, out);
    }
    return 0;
}
static int hook_schreiben(js_ctx* c, js_obj* o, const char* name, js_val v) {
    if (!strncmp(name, "__", 2)) return 0;
    switch (js_obj_art(o)) {
    case A_KNOTEN: if (!js_obj_host(o)) return 1; return schreiben_knoten(c, o, (struct dom_node*)js_obj_host(o), name, v);
    case A_STIL: {
        struct dom_node* n = (struct dom_node*)js_obj_host(o); if (!n) return 1;
        if (!strcmp(name, "cssText")) { attr_setzen(n, "style", js_zu_str(c, v)); return 1; }
        char k[64]; kebab(name, k, sizeof k); stil_aendern(n, k, js_zu_str(c, v)); return 1;
    }
    case A_KLASSEN: return 1;
    case A_FENSTER:
        if (!strcmp(name, "location")) { strncpy(S.nav, js_zu_str(c, v), sizeof S.nav - 1); S.nav_da = 1; return 1; }
        js_global_setzen(c, name, v); return 1;
    case A_ORT: if (!strcmp(name, "href")) { strncpy(S.nav, js_zu_str(c, v), sizeof S.nav - 1); S.nav[sizeof S.nav - 1] = 0; S.nav_da = 1; } return 1;
    }
    return 0;
}

/* ───────── Seite starten/beenden ───────── */
static const char PRELUDE[] =
    "var navigator={userAgent:'Win95OS-Browser',language:'de',platform:'Win95OS',cookieEnabled:false,onLine:true};\n"
    "function __speicher(){var d={};return {getItem:function(k){return d.hasOwnProperty(k)?d[k]:null;},setItem:function(k,v){d[k]=String(v);},removeItem:function(k){delete d[k];},clear:function(){d={};},key:function(i){return Object.keys(d)[i]||null;}};}\n"
    "var localStorage=__speicher(), sessionStorage=__speicher();\n"
    "var requestAnimationFrame=function(f){return setTimeout(f,16);}, cancelAnimationFrame=clearTimeout;\n"
    "var __D=Date; Date=function(t){ if(!(this instanceof Date)) return 'Date'; this._t=(t===undefined)?__wall():t; };\n"
    "Date.now=__wall;\n"
    "Date.prototype.getTime=function(){return this._t;}; Date.prototype.valueOf=function(){return this._t;};\n"
    "Date.prototype.__z=function(){var d=Math.floor(this._t/86400000),s=Math.floor((this._t%86400000)/1000);var z=d+719468,e=Math.floor(z/146097),de=z-e*146097,ye=Math.floor((de-Math.floor(de/1460)+Math.floor(de/36524)-Math.floor(de/146096))/365),y=ye+e*400,doy=de-(365*ye+Math.floor(ye/4)-Math.floor(ye/100)),mp=Math.floor((5*doy+2)/153),dd=doy-Math.floor((153*mp+2)/5)+1,m=mp<10?mp+3:mp-9;if(m<=2)y++;return {y:y,m:m,d:dd,wd:((d%7)+11)%7,h:Math.floor(s/3600),mi:Math.floor((s%3600)/60),s:s%60};};\n"
    "Date.prototype.getFullYear=function(){return this.__z().y;}; Date.prototype.getMonth=function(){return this.__z().m-1;}; Date.prototype.getDate=function(){return this.__z().d;}; Date.prototype.getDay=function(){return this.__z().wd;};\n"
    "Date.prototype.getHours=function(){return this.__z().h;}; Date.prototype.getMinutes=function(){return this.__z().mi;}; Date.prototype.getSeconds=function(){return this.__z().s;}; Date.prototype.getMilliseconds=function(){return this._t%1000;};\n"
    "Date.prototype.toLocaleTimeString=function(){var z=this.__z();return String(z.h).padStart(2,'0')+':'+String(z.mi).padStart(2,'0')+':'+String(z.s).padStart(2,'0');};\n"
    "Date.prototype.toLocaleDateString=function(){var z=this.__z();return z.d+'.'+z.m+'.'+z.y;};\n"
    "Date.prototype.toString=function(){return this.toLocaleDateString()+' '+this.toLocaleTimeString();}; Date.prototype.toLocaleString=Date.prototype.toString;\n";

static long long tage_seit_1970(int y, int m, int d) {
    y -= m <= 2; long long era = (y >= 0 ? y : y - 399) / 400; long long yoe = y - era * 400;
    long long doy = (153 * (m + (m > 2 ? -3 : 9)) + 2) / 5 + d - 1; long long doe = yoe * 365 + yoe / 4 - yoe / 100 + doy;
    return era * 146097 + doe - 719468;
}
const char* (*jsd_skript_lader)(const char* src) = 0;
static void skripte_ausfuehren(struct dom_node* n) {
    for (struct dom_node* k = n->erstes_kind; k; k = k->naechstes_geschwister) {
        if (hat_tag(k, "noscript")) { attr_setzen(k, "style", "display:none"); continue; }
        if (hat_tag(k, "script")) {
            const char* typ = dom_attribut_holen(k, "type"); const char* src = dom_attribut_holen(k, "src");
            int js_typ = !typ || !typ[0] || !ci(typ, "text/javascript") || !ci(typ, "application/javascript") || !ci(typ, "text/ecmascript");
            if (!js_typ) { if (!ci(typ, "module")) msg_add("Skript vom Typ module wird nicht unterstuetzt."); continue; }
            if (src && src[0]) {
                const char* q = jsd_skript_lader ? jsd_skript_lader(src) : 0;
                if (!q) { char t[300]; strcpy(t, "Externes Skript nicht geladen: "); strncpy(t + 31, src, 250); t[290] = 0; msg_add(t); S.nerr++; continue; }
                if (q[0] && !js_ausfuehren(S.c, q, js_global_holen(S.c, "window"))) fehler_melden();
                continue;
            }
            sb b = { 0, 0, 0 }; tc_roh(k, &b);
            if (b.p && b.p[0]) { if (!js_ausfuehren(S.c, b.p, js_global_holen(S.c, "window"))) fehler_melden(); }
            if (b.p) kfree(b.p);
            continue;
        }
        skripte_ausfuehren(k);
    }
}
void jsd_start(struct dom_node* dokument, const char* url) {
    jsd_ende();
    if (!jsd_erlaubt || !dokument) return;
    static const js_wirt W = { hook_lesen, hook_schreiben, protokoll, ms_jetzt, zeitgeber_fehler };
    memset(&S, 0, sizeof S);
    S.c = js_neu(&W); if (!S.c) return;
    S.doc = dokument; strncpy(S.url, url ? url : "", sizeof S.url - 1);
    S.wc = (wslot*)js_mem(S.c, sizeof(wslot) * WC_N); if (!S.wc) { js_frei(S.c); S.c = 0; return; }
    struct rtc_time t; rtc_read(&t);
    S.wall0_ms = (unsigned long long)((tage_seit_1970(t.year, t.month, t.day) * 86400LL + t.hours * 3600 + t.minutes * 60 + t.seconds) * 1000LL); S.tick0 = ms_jetzt();
    S.aktiv = 1;
    S.ev_prevent = js_native(S.c, f_prevent); S.ev_stop = js_native(S.c, f_stop);
    js_obj* win = js_wirt_neu(S.c, (void*)1, A_FENSTER);
    js_obj* ort = js_wirt_neu(S.c, (void*)1, A_ORT);
    js_global_setzen(S.c, "window", js_objval(win)); js_global_setzen(S.c, "self", js_objval(win)); js_global_setzen(S.c, "globalThis", js_objval(win));
    js_global_setzen(S.c, "top", js_objval(win)); js_global_setzen(S.c, "parent", js_objval(win));
    js_global_setzen(S.c, "location", js_objval(ort)); js_global_setzen(S.c, "document", wrap(dokument));
    js_global_setzen(S.c, "alert", js_native(S.c, m_alert)); js_global_setzen(S.c, "confirm", js_native(S.c, m_confirm)); js_global_setzen(S.c, "prompt", js_native(S.c, m_prompt));
    js_global_setzen(S.c, "__wall", js_native(S.c, m_wall));
    js_global_setzen(S.c, "addEventListener", methode_holen("addEventListener")); js_global_setzen(S.c, "removeEventListener", methode_holen("removeEventListener"));
    js_global_setzen(S.c, "scrollTo", methode_holen("scrollTo"));
    if (!js_ausfuehren(S.c, PRELUDE, js_objval(win))) fehler_melden();
    skripte_ausfuehren(dokument);
    /* DOMContentLoaded / load */
    ereignis_intern(dokument, "DOMContentLoaded", 0);
    { struct dom_node* body = dok_finden("body"); js_val wv = js_objval(win); js_val ev = ev_neu("load", wrap(dokument), 0); int vh = 0;
      if (body) handler_rufen(attr_funktion(body, "load"), wv, ev, &vh);
      handler_rufen(js_global_holen(S.c, "onload"), wv, ev, &vh); dispatch_an((void*)1, wv, "load", ev, &vh); }
}
void jsd_ende(void) {
    if (S.c) { js_frei(S.c); S.c = 0; }
    for (int i = 0; i < HP.n; i++) kfree(HP.puffer[i]);
    HP.n = 0;
    S.aktiv = 0; S.doc = 0; S.lis = 0; S.wc = 0; S.nav_da = 0; S.absenden = 0; S.fokus_alt = 0;
}
int jsd_aktiv(void) { return S.aktiv && S.c; }
int jsd_tick(unsigned long long ms) {
    if (!jsd_aktiv() || !js_zeitgeber_offen(S.c)) return 0;
    return js_zeitgeber_faellig(S.c, ms);
}
int jsd_veraendert(void) { int d = S.dirty; S.dirty = 0; return d; }
const char* jsd_navigation(void) { if (!S.nav_da) return 0; S.nav_da = 0; return S.nav; }
struct dom_node* jsd_absenden(void) { struct dom_node* n = S.absenden; S.absenden = 0; return n; }
int jsd_fehler_anzahl(void) { return S.nerr; }
const char* jsd_meldungen(void) { return S.msg; }

struct dom_node* jsd_element_an(struct dom_node* n, int x, int y) {
    struct dom_node* best = 0;
    if (!n) return 0;
    if (n->typ == DOM_ELEMENT && n->w > 0 && n->h > 0 && x >= n->x && x < n->x + n->w && y >= n->y && y < n->y + n->h) best = n;
    if (n->typ == DOM_TEXT) {
        int sk = n->stil.schriftgroesse > 0 ? n->stil.schriftgroesse : 1; (void)sk;
        for (struct text_fragment* f = n->fragmente; f; f = f->naechstes) { int bw = f->len * FONT_WIDTH * sk, bh = FONT_HEIGHT * sk; if (x >= f->x && x < f->x + bw && y >= f->y && y < f->y + bh) return n->eltern; }
        return 0;
    }
    for (struct dom_node* k = n->erstes_kind; k; k = k->naechstes_geschwister) { struct dom_node* r = jsd_element_an(k, x, y); if (r) best = r; }
    return best;
}
void jsd_fokus_pruefen(struct dom_node* fokus) {
    if (!jsd_aktiv() || fokus == S.fokus_alt) return;
    struct dom_node* alt = S.fokus_alt; S.fokus_alt = fokus;
    if (alt) {
        const char* v = form_wert_lesen(alt);
        if (v && strcmp(v, S.fokus_wert) && form_ist_feld(alt) && !form_haken_lesen(alt)) ereignis_intern(alt, "change", 0);
        ereignis_intern(alt, "blur", 0);
    }
    if (fokus) { const char* v = form_wert_lesen(fokus); strncpy(S.fokus_wert, v ? v : "", sizeof S.fokus_wert - 1); S.fokus_wert[sizeof S.fokus_wert - 1] = 0; ereignis_intern(fokus, "focus", 0); }
}
void jsd_feld_geaendert(struct dom_node* f) {
    if (!jsd_aktiv() || !f) return;
    const char* t = dom_attribut_holen(f, "type");
    int ok = hat_tag(f, "select") || (hat_tag(f, "input") && t && (!ci(t, "checkbox") || !ci(t, "radio")));
    if (!ok) return;
    ereignis_intern(f, "input", 0); ereignis_intern(f, "change", 0);
}
