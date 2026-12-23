/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
/*
 * DOM-Dienste fuer JavaScript (siehe js_dn.h) und die Teile der jsd_*-Schnittstelle (js_dom.h), die keine Engine brauchen.
 * Die Anbindung an QuickJS steht in qjs_dom.c. Der Baum wird hier direkt bearbeitet; ein entfernter Teilbaum wird freigegeben
 * (ausser er enthaelt ein <img>: der Browser merkt sich Bildknoten), vorher bekommt qjs_dom.c Bescheid (dn_wrapper_frei).
 */
#include "js_dom.h"
struct dom_node* lay_flat_erstes(struct dom_node* p); struct dom_node* lay_flat_naechstes(struct dom_node* c);   /* flacher Baum: auch der Inhalt von <iframe> (layout.c) */
#include "render.h"
#include "csstf.h"
#include "serial.h"
#include "js_dn.h"
#include "clipboard.h"
#include "css.h"
#include "formular.h"
#include "heap.h"
#include "string.h"
#include "text.h"
#include "wfont.h"
#include "rtc.h"
#include "timer.h"
#include "font.h"
#include "wfont.h"

int jsd_erlaubt = 1;
const char* (*jsd_skript_lader)(const char* src) = 0;
const char* (*jsd_skript_grund)(const char* src) = 0;
const char* (*jsd_modul_holen)(const char* name) = 0;
void (*jsd_url_aufloesen)(const char* basis, const char* name, char* out, int max) = 0;
void (*jsd_viewport)(int* w, int* h, int* sx, int* sy) = 0;
void (*jsd_vp_scrollen)(int x, int y, int sanft) = 0;
int jsd_maus_pos[4];
int (*jsd_video_start)(struct dom_node* v) = 0;
int (*jsd_video_stat)(struct dom_node* v, int* z, unsigned* pos, unsigned* dauer) = 0;   /* Etappe 6: Zustand des Videos im Seitenfenster */
void (*jsd_video_steuern)(struct dom_node* v, int op, int wert) = 0;
int (*jsd_strom_oeffnen)(int art, const char* methode, const char* url, const char* kopf, const void* body, int body_len, const char* protokolle, int flags, char* fehler, int fmax) = 0;
int (*jsd_netz_start)(int id, const char* methode, const char* url, const char* kopf, const void* body, int body_len, int flags) = 0;

/* string.h des Kernels kennt diese nicht */
static int jd_strncmp(const char* a, const char* b, size_t n) { for (; n; n--, a++, b++) { if (*a != *b) return (unsigned char)*a - (unsigned char)*b; if (!*a) return 0; } return 0; }
static char* jd_strncpy(char* d, const char* s, size_t n) { size_t i = 0; for (; i < n && s[i]; i++) d[i] = s[i]; for (; i < n; i++) d[i] = 0; return d; }
#define strncmp jd_strncmp
#define strncpy jd_strncpy

struct dom_node* dn_dok = 0;
int dn_dirty = 0;
void (*dn_wrapper_frei)(struct dom_node*) = 0;
struct dom_node* dn_fokus_alt = 0;
char dn_fokus_wert[200];
struct dom_node* dn_treffer[DN_TREFFER_MAX];

struct dn_s {
    char anker_url[400]; char anker_id[200]; int anker_da;
    char url[400]; char nav[400]; int nav_da; struct dom_node* absenden;
};
static struct dn_s S;
static struct { int nerr; char msg[6144]; int msgn; } M;   /* Meldungen gelten fuer die ganze Seite (auch Frames) und wechseln nicht mit S */
const char* dn_msg_praefix = 0;                              /* gesetzt, solange die Umgebung eines Frames laeuft: "[Frame ...] " vor jeder Meldung */

/* ───────── kleine Helfer ───────── */
static char kl(char c) { return c >= 'A' && c <= 'Z' ? (char)(c + 32) : c; }
static int ci(const char* a, const char* b) { while (*a && *b) { if (kl(*a) != kl(*b)) return kl(*a) - kl(*b); a++; b++; } return kl(*a) - kl(*b); }
static int ist_ws(char c) { return c == ' ' || c == '\t' || c == '\n' || c == '\r' || c == '\f'; }
void dn_msg(const char* t) {
    serial_print(COM1, "[js] "); serial_print(COM1, t); serial_print(COM1, "\n");   /* nur serielle Schnittstelle (Entwicklung); im Browser unter "Details >>" */
    if (dn_msg_praefix) for (const char* q = dn_msg_praefix; *q && M.msgn < (int)sizeof M.msg - 2; q++) M.msg[M.msgn++] = *q;
    for (; *t && M.msgn < (int)sizeof M.msg - 2; t++) M.msg[M.msgn++] = (*t == '\n') ? ' ' : *t;
    if (M.msgn < (int)sizeof M.msg - 1) M.msg[M.msgn++] = '\n';
    M.msg[M.msgn] = 0;
}
void dn_fehler_zaehlen(void) { M.nerr++; }
void dn_frei(char* p) { if (p) kfree(p); }
unsigned long long dn_ms(void) { return timer_get_ticks() * 10ULL; }
const char* dn_url(void) { return S.url; }
void dn_url_setzen(const char* u) { strncpy(S.url, u, sizeof S.url - 1); S.url[sizeof S.url - 1] = 0; }
static long long tage_seit_1970(int y, int m, int d) {
    y -= m <= 2; long long era = (y >= 0 ? y : y - 399) / 400; long long yoe = y - era * 400;
    long long doy = (153 * (m + (m > 2 ? -3 : 9)) + 2) / 5 + d - 1; long long doe = yoe * 365 + yoe / 4 - yoe / 100 + doy;
    return era * 146097 + doe - 719468;
}
unsigned long long dn_wall_ms(void) {
    struct rtc_time t; rtc_read(&t);
    return (unsigned long long)((tage_seit_1970(t.year, t.month, t.day) * 86400LL + t.hours * 3600 + t.minutes * 60 + t.seconds) * 1000LL);
}
const char* dn_zw_lesen(void) { return clipboard_ist_text() ? clipboard_text_lesen_utf8() : 0; }   /* UTF-8 (Nov 2026) */
void dn_zw_setzen(const char* t) { clipboard_text_setzen_utf8(t); }
void* dn_jsobj(struct dom_node* n) { return n->jsobj; }
static void jsobj_rek(struct dom_node* n) { n->jsobj = 0; for (struct dom_node* k = n->erstes_kind; k; k = k->naechstes_geschwister) jsobj_rek(k); }
void dn_jsobj_reset(void) { if (dn_dok) jsobj_rek(dn_dok); }
void dn_jsobj_setzen(struct dom_node* n, void* p) { n->jsobj = p; }

typedef struct { char* p; int n, cap; } sb;
static void sb_add_n(sb* b, const char* s, int n) {
    if (b->n + n + 1 > b->cap) { int nc = b->cap ? b->cap * 2 : 256; while (nc < b->n + n + 1) nc *= 2; if (nc > (8 << 20)) return; char* np = (char*)kmalloc((size_t)nc); if (!np) return; if (b->p) { memcpy(np, b->p, (size_t)b->n); kfree(b->p); } b->p = np; b->cap = nc; }
    memcpy(b->p + b->n, s, (size_t)n); b->n += n; b->p[b->n] = 0;
}
static void sb_add(sb* b, const char* s) { sb_add_n(b, s, (int)strlen(s)); }
static char* kdup(const char* s) { size_t l = strlen(s); char* d = (char*)kmalloc(l + 1); if (d) memcpy(d, s, l + 1); return d; }
static char* sb_ergebnis(sb* b) { if (!b->p) return kdup(""); char* r = b->p; b->p = 0; b->n = b->cap = 0; return r; }

/* ───────── Zustand ───────── */
void dn_start(struct dom_node* doc, const char* url) {
    memset(&S, 0, sizeof S); memset(&M, 0, sizeof M); dn_msg_praefix = 0;
    dn_dok = doc; dn_dirty = 0; dn_fokus_alt = 0; dn_fokus_wert[0] = 0;
    if (url) dn_url_setzen(url);
}
/* Zustand einer Frame-Umgebung (eigenes Dokument, eigene Adresse): qjs_dom.c tauscht ihn beim Wechsel der Umgebung */
struct dn_zust { struct dn_s s; struct dom_node* dok; struct dom_node* fokus_alt; char fokus_wert[200]; };
int dn_zust_groesse(void) { return (int)sizeof(struct dn_zust); }
void dn_zust_sichern(void* p) { struct dn_zust* z = (struct dn_zust*)p; z->s = S; z->dok = dn_dok; z->fokus_alt = dn_fokus_alt; memcpy(z->fokus_wert, dn_fokus_wert, sizeof dn_fokus_wert); }
void dn_zust_laden(const void* p) { const struct dn_zust* z = (const struct dn_zust*)p; S = z->s; dn_dok = z->dok; dn_fokus_alt = z->fokus_alt; memcpy(dn_fokus_wert, z->fokus_wert, sizeof dn_fokus_wert); }
void dn_zust_neu(void* p, struct dom_node* doc, const char* url) {
    struct dn_zust* z = (struct dn_zust*)p; memset(z, 0, sizeof *z); z->dok = doc;
    if (url) { strncpy(z->s.url, url, sizeof z->s.url - 1); z->s.url[sizeof z->s.url - 1] = 0; }
}
void dn_zust_nav_setzen(void* p, const char* u) { struct dn_zust* z = (struct dn_zust*)p; strncpy(z->s.nav, u, sizeof z->s.nav - 1); z->s.nav[sizeof z->s.nav - 1] = 0; z->s.nav_da = 1; }
void dn_jsobj_reset_ab(struct dom_node* n) { if (n) jsobj_rek(n); }
/* oberster Vorfahr, wenn er eine Schattenwurzel ist (Inhalt eines <iframe>), sonst 0 */
struct dom_node* dn_wurzel_von(struct dom_node* n) { if (!n) return 0; while (n->eltern) n = n->eltern; return (n->sflag & SF_ROOT) ? n : 0; }
void dn_puffer_frei(void);
void dn_ende(void) { dn_puffer_frei(); dn_dok = 0; dn_fokus_alt = 0; S.nav_da = 0; S.anker_da = 0; S.absenden = 0; }

/* ───────── Knoten, Attribute ───────── */
static int ist_el(struct dom_node* n) { return n && n->typ == DOM_ELEMENT; }
static int hat_tag(struct dom_node* n, const char* t) { return ist_el(n) && !ci(n->tag, t); }
int dn_typ(struct dom_node* n) { switch (n->typ) { case DOM_ELEMENT: return n->tag[0] == '#' ? 11 : 1; case DOM_TEXT: return (n->sflag & SF_CDATA) ? 4 : 3; case DOM_KOMMENTAR: return (n->sflag & SF_PI) ? 7 : (n->sflag & SF_DOCTYPE) ? 10 : 8; default: return 9; } }
const char* dn_tag(struct dom_node* n) { return n->tag; }
struct dom_node* dn_eltern(struct dom_node* n) { return n->eltern; }
struct dom_node* dn_erstes(struct dom_node* n) { return n->erstes_kind; }
struct dom_node* dn_letztes(struct dom_node* n) { return n->letztes_kind; }
struct dom_node* dn_naechstes(struct dom_node* n) { return n->naechstes_geschwister; }
struct dom_node* dn_vorheriges(struct dom_node* n) { if (!n->eltern) return 0; struct dom_node* v = 0; for (struct dom_node* k = n->eltern->erstes_kind; k && k != n; k = k->naechstes_geschwister) v = k; return v; }
const char* dn_attr(struct dom_node* n, const char* name) { return n->typ == DOM_ELEMENT ? dom_attribut_holen(n, name) : 0; }
int dn_attr_nr(struct dom_node* n, int i, const char** name, const char** wert) {
    for (struct dom_attribut* a = n->attribute; a; a = a->naechstes) if (i-- == 0) { *name = a->name; *wert = a->wert; return 1; }
    return 0;
}
void dn_attr_set(struct dom_node* n, const char* name, const char* wert) {
    if (n->typ != DOM_ELEMENT) return;
    for (struct dom_attribut* a = n->attribute; a; a = a->naechstes) if (!ci(a->name, name)) { char* w = kdup(wert); if (w) { kfree(a->wert); a->wert = w; } dn_dirty = 1; return; }
    struct dom_attribut* a = (struct dom_attribut*)kmalloc(sizeof *a); if (!a) return;
    a->name = kdup(name); a->wert = kdup(wert); a->naechstes = 0;
    if (!a->name || !a->wert) { if (a->name) kfree(a->name); if (a->wert) kfree(a->wert); kfree(a); return; }
    for (char* p = a->name; *p; p++) *p = kl(*p);
    struct dom_attribut** pp = &n->attribute; while (*pp) pp = &(*pp)->naechstes; *pp = a; dn_dirty = 1;
}
void dn_attr_del(struct dom_node* n, const char* name) {
    for (struct dom_attribut** pp = &n->attribute; *pp; pp = &(*pp)->naechstes) if (!ci((*pp)->name, name)) { struct dom_attribut* a = *pp; *pp = a->naechstes; kfree(a->name); kfree(a->wert); kfree(a); dn_dirty = 1; return; }
}

static struct dom_node* knoten_neu(enum dom_node_typ typ) { struct dom_node* n = (struct dom_node*)kmalloc(sizeof *n); if (n) { memset(n, 0, sizeof *n); n->typ = typ; } return n; }
struct dom_node* dn_neu_el(const char* t) {
    struct dom_node* n = knoten_neu(DOM_ELEMENT); if (!n) return 0;
    int i = 0; while (t[i] && i < DOM_TAG_MAX - 1) { n->tag[i] = kl(t[i]); i++; } n->tag[i] = 0; return n;
}
struct dom_node* dn_neu_text(const char* s) { struct dom_node* n = knoten_neu(DOM_TEXT); if (!n) return 0; n->text = kdup(s); if (!n->text) { kfree(n); return 0; } return n; }
int dn_im_svg(struct dom_node* n) {
    for (struct dom_node* p = n; p && p->typ == DOM_ELEMENT; p = p->eltern) {
        if (!strcmp(p->tag, "svg")) return 1;
        if (!strcmp(p->tag, "foreignobject")) return p != n ? 0 : 1;
    }
    return 0;
}
struct dom_node* dn_neu_dok(const char* html, int xml) {
    html_xml_modus = xml;
    struct dom_node* d = html_dokument_parsen(html);
    html_xml_modus = 0;
    return d;
}
/* XML-Knoten (DOMParser "application/xml"): Gross/Kleinschreibung bleibt; kind 1 Element (data = Namensraum), 2 CDATA, 3 Verarbeitungsanweisung (name = Ziel), 4 DOCTYPE, 5 Dokument */
struct dom_node* dn_neu_xml(int kind, const char* name, const char* data) {
    struct dom_node* n = 0;
    switch (kind) {
    case 1: n = knoten_neu(DOM_ELEMENT); break;
    case 2: n = knoten_neu(DOM_TEXT); break;
    case 3: case 4: n = knoten_neu(DOM_KOMMENTAR); break;
    case 5: n = knoten_neu(DOM_DOKUMENT); break;
    default: return 0;
    }
    if (!n) return 0;
    n->sflag = (uint8_t)(kind == 1 ? SF_XML : kind == 2 ? SF_CDATA : kind == 3 ? SF_PI : kind == 4 ? SF_DOCTYPE : SF_XML);
    int i = 0; while (name && name[i] && i < DOM_TAG_MAX - 1) { n->tag[i] = name[i]; i++; } n->tag[i] = 0;
    if (data && (kind != 5) && (data[0] || kind != 1)) { n->text = kdup(data); if (!n->text) { kfree(n); return 0; } }
    return n;
}
/* Attribut mit genau diesem Namen (keine Kleinschreibung) */
void dn_attr_set_roh(struct dom_node* n, const char* name, const char* wert) {
    if (n->typ != DOM_ELEMENT) return;
    for (struct dom_attribut* a = n->attribute; a; a = a->naechstes) if (!strcmp(a->name, name)) { char* w = kdup(wert); if (w) { kfree(a->wert); a->wert = w; } dn_dirty = 1; return; }
    struct dom_attribut* a = (struct dom_attribut*)kmalloc(sizeof *a); if (!a) return;
    a->name = kdup(name); a->wert = kdup(wert); a->naechstes = 0;
    if (!a->name || !a->wert) { if (a->name) kfree(a->name); if (a->wert) kfree(a->wert); kfree(a); return; }
    struct dom_attribut** pp = &n->attribute; while (*pp) pp = &(*pp)->naechstes; *pp = a; dn_dirty = 1;
}
struct dom_node* dn_neu_komm(const char* s) { struct dom_node* n = knoten_neu(DOM_KOMMENTAR); if (!n) return 0; n->text = kdup(s); if (!n->text) { kfree(n); return 0; } return n; }

/* Shadow DOM: Schattenwurzel anlegen (0, wenn der Host schon eine hat), Wurzel/Host nachschlagen, adoptedStyleSheets-Text setzen */
struct dom_node* dn_schatten_neu(struct dom_node* host) {
    if (!host || host->typ != DOM_ELEMENT || (host->sflag & SF_HOST)) return 0;
    struct dom_node* r = dn_neu_el("#shadow-root"); if (!r) return 0;
    r->sflag = SF_ROOT; r->shadow = host; host->shadow = r; host->sflag |= SF_HOST; dn_dirty = 1; return r;
}
struct dom_node* dn_schatten_wurzel(struct dom_node* host) { return (host && (host->sflag & SF_HOST)) ? host->shadow : 0; }
struct dom_node* dn_schatten_host(struct dom_node* root) { return (root && (root->sflag & SF_ROOT)) ? root->shadow : 0; }
void dn_schatten_adopt(struct dom_node* root, const char* t) {
    if (!root || !(root->sflag & SF_ROOT)) return;
    if (root->sadopt) kfree(root->sadopt);
    root->sadopt = (t && t[0]) ? kdup(t) : 0; dn_dirty = 1;
}

void dn_loesen(struct dom_node* k) {
    struct dom_node* e = k->eltern; if (!e) return;
    struct dom_node* vor = 0; for (struct dom_node* x = e->erstes_kind; x; vor = x, x = x->naechstes_geschwister) if (x == k) break;
    if (vor) vor->naechstes_geschwister = k->naechstes_geschwister; else e->erstes_kind = k->naechstes_geschwister;
    if (e->letztes_kind == k) e->letztes_kind = vor;
    k->eltern = 0; k->naechstes_geschwister = 0; dn_dirty = 1;
}
int dn_vorfahr(struct dom_node* a, struct dom_node* n) { for (; n; n = n->eltern) if (n == a) return 1; return 0; }
static void kind_anhaengen(struct dom_node* e, struct dom_node* k) {
    dn_loesen(k); k->eltern = e; k->naechstes_geschwister = 0;
    if (e->letztes_kind) e->letztes_kind->naechstes_geschwister = k; else e->erstes_kind = k;
    e->letztes_kind = k; dn_dirty = 1;
}
int dn_anhaengen(struct dom_node* e, struct dom_node* k) {
    if (!e || !k || k->typ == DOM_DOKUMENT || dn_vorfahr(k, e) || e->typ == DOM_TEXT || e->typ == DOM_KOMMENTAR) return 0;
    if (dn_typ(k) == 11) { struct dom_node* c = k->erstes_kind; while (c) { struct dom_node* nx = c->naechstes_geschwister; kind_anhaengen(e, c); c = nx; } return 1; }
    kind_anhaengen(e, k); return 1;
}
int dn_vor(struct dom_node* e, struct dom_node* k, struct dom_node* ref) {
    if (!ref || ref->eltern != e) return dn_anhaengen(e, k);
    if (!e || !k || k->typ == DOM_DOKUMENT || dn_vorfahr(k, e) || k == ref) return 0;
    if (dn_typ(k) == 11) { struct dom_node* c = k->erstes_kind; while (c) { struct dom_node* nx = c->naechstes_geschwister; dn_vor(e, c, ref); c = nx; } return 1; }
    dn_loesen(k); struct dom_node* vor = 0; for (struct dom_node* x = e->erstes_kind; x; vor = x, x = x->naechstes_geschwister) if (x == ref) break;
    k->eltern = e; k->naechstes_geschwister = ref; if (vor) vor->naechstes_geschwister = k; else e->erstes_kind = k; dn_dirty = 1; return 1;
}

/* Teilbaum freigeben (nur wenn kein <img> darin: der Browser merkt sich Bildknoten) */
static int hat_bild(struct dom_node* n) { if (hat_tag(n, "img")) return 1; for (struct dom_node* k = n->erstes_kind; k; k = k->naechstes_geschwister) if (hat_bild(k)) return 1; return 0; }
static void drop_rek(struct dom_node* n) { if (dn_wrapper_frei) dn_wrapper_frei(n); for (struct dom_node* k = n->erstes_kind; k; k = k->naechstes_geschwister) drop_rek(k); }
static void kinder_entfernen(struct dom_node* e) {
    struct dom_node* k = e->erstes_kind;
    while (k) {
        struct dom_node* nx = k->naechstes_geschwister;
        k->eltern = 0; k->naechstes_geschwister = 0;
        if (!hat_bild(k)) {
            for (struct dom_node* f = form_fokus; f; f = f->eltern) if (f == k) { form_fokus_setzen(0); break; }
            if (dn_fokus_alt && dn_vorfahr(k, dn_fokus_alt)) dn_fokus_alt = 0;
            if (S.absenden && dn_vorfahr(k, S.absenden)) S.absenden = 0;
            drop_rek(k); html_baum_freigeben(k);
        }
        k = nx;
    }
    e->erstes_kind = e->letztes_kind = 0; dn_dirty = 1;
}

static struct dom_node* klonen(struct dom_node* n, int tief) {
    struct dom_node* k = knoten_neu(n->typ); if (!k) return 0;
    memcpy(k->tag, n->tag, sizeof k->tag); k->sflag = n->sflag & (SF_XML | SF_CDATA | SF_PI | SF_DOCTYPE);
    if (n->text) { k->text = kdup(n->text); if (!k->text) { kfree(k); return 0; } }
    struct dom_attribut** pp = &k->attribute;
    for (struct dom_attribut* a = n->attribute; a; a = a->naechstes) { struct dom_attribut* b = (struct dom_attribut*)kmalloc(sizeof *b); if (!b) break; b->name = kdup(a->name); b->wert = kdup(a->wert); b->naechstes = 0; *pp = b; pp = &b->naechstes; }
    if (tief) for (struct dom_node* c = n->erstes_kind; c; c = c->naechstes_geschwister) { struct dom_node* cc = klonen(c, 1); if (cc) { cc->eltern = k; if (k->letztes_kind) k->letztes_kind->naechstes_geschwister = cc; else k->erstes_kind = cc; k->letztes_kind = cc; } }
    return k;
}
struct dom_node* dn_klon(struct dom_node* n, int tief) { return klonen(n, tief); }

/* ───────── Text, HTML ───────── */
static void tc_rek(struct dom_node* n, sb* b) {
    for (struct dom_node* k = n->erstes_kind; k; k = k->naechstes_geschwister) {
        if (k->typ == DOM_TEXT && k->text) sb_add(b, k->text);
        else if (k->typ == DOM_ELEMENT) tc_rek(k, b);
    }
}
char* dn_textcontent(struct dom_node* n) {
    sb b = { 0, 0, 0 };
    if (n->typ == DOM_TEXT || n->typ == DOM_KOMMENTAR) sb_add(&b, n->text ? n->text : ""); else tc_rek(n, &b);
    return sb_ergebnis(&b);
}
const char* dn_data(struct dom_node* n) { return n->text ? n->text : ""; }
void dn_data_set(struct dom_node* n, const char* s) { char* t = kdup(s); if (t) { if (n->text) kfree(n->text); n->text = t; dn_dirty = 1; } }
void dn_textcontent_set(struct dom_node* n, const char* t) {
    if (n->typ == DOM_TEXT || n->typ == DOM_KOMMENTAR) { dn_data_set(n, t); return; }
    kinder_entfernen(n);
    if (t[0]) { struct dom_node* x = dn_neu_text(t); if (x) kind_anhaengen(n, x); }
    dn_dirty = 1;
}
static const char* const VOIDS[] = { "area", "base", "br", "col", "embed", "hr", "img", "input", "link", "meta", "param", "source", "track", "wbr", 0 };
static void kind_aus(struct dom_node* n, struct dom_node* k, sb* b);
static void html_rek(struct dom_node* n, sb* b) { for (struct dom_node* k = n->erstes_kind; k; k = k->naechstes_geschwister) kind_aus(n, k, b); }
static void kind_aus(struct dom_node* n, struct dom_node* k, sb* b) {
    if (k->typ == DOM_TEXT && k->text) {
        int roh = n && (hat_tag(n, "script") || hat_tag(n, "style"));
        for (const char* s = k->text; *s; s++) { if (!roh && *s == '&') sb_add(b, "&amp;"); else if (!roh && *s == '<') sb_add(b, "&lt;"); else if (!roh && *s == '>') sb_add(b, "&gt;"); else sb_add_n(b, s, 1); }
    } else if (k->typ == DOM_KOMMENTAR) {
        sb_add(b, "<!--"); sb_add(b, k->text ? k->text : ""); sb_add(b, "-->");
    } else if (k->typ == DOM_ELEMENT) {
        sb_add(b, "<"); sb_add(b, k->tag);
        for (struct dom_attribut* a = k->attribute; a; a = a->naechstes) { sb_add(b, " "); sb_add(b, a->name); sb_add(b, "=\""); for (const char* s = a->wert; *s; s++) { if (*s == '"') sb_add(b, "&quot;"); else if (*s == '&') sb_add(b, "&amp;"); else sb_add_n(b, s, 1); } sb_add(b, "\""); }
        sb_add(b, ">");
        int v = 0; for (int i = 0; VOIDS[i]; i++) if (!ci(k->tag, VOIDS[i])) v = 1;
        if (!v) { html_rek(k, b); sb_add(b, "</"); sb_add(b, k->tag); sb_add(b, ">"); }
    }
}
char* dn_innerhtml(struct dom_node* n) { sb b = { 0, 0, 0 }; html_rek(n, &b); return sb_ergebnis(&b); }
char* dn_outerhtml(struct dom_node* n) {
    sb b = { 0, 0, 0 };
    if (n->typ == DOM_ELEMENT) kind_aus(n->eltern, n, &b); else return dn_textcontent(n);
    return sb_ergebnis(&b);
}
/* html_parsen kopiert den Text nicht (Namen/Werte zeigen hinein?) -> Puffer bleiben bis zum Seitenende erhalten */
static struct { char** puffer; int n, cap; uint32_t bytes; } HP;
#define HP_MAX_BYTES (24u << 20)   /* insgesamt hoechstens 24 MB an gemerkten innerHTML-Texten je Seite (vorher: feste Grenze von 64 Aufrufen -- YouTube u.a. brauchen Tausende) */
void dn_html_einfuegen(struct dom_node* e, struct dom_node* ref, const char* t) {
    char* p = kdup(t); if (!p) return;
    uint32_t tl = (uint32_t)strlen(p) + 1;
    if (HP.bytes + tl > HP_MAX_BYTES) { kfree(p); dn_msg("innerHTML: Speichergrenze fuer eingefuegte Texte erreicht (24 MB je Seite)"); return; }
    if (HP.n >= HP.cap) {   /* Liste waechst nach Bedarf */
        int nc = HP.cap ? HP.cap * 2 : 256;
        char** np = (char**)kmalloc((size_t)nc * sizeof(char*));
        if (!np) { kfree(p); dn_msg("innerHTML: zu wenig Arbeitsspeicher"); return; }
        if (HP.n) memcpy(np, HP.puffer, (size_t)HP.n * sizeof(char*));
        if (HP.puffer) kfree(HP.puffer);
        HP.puffer = np; HP.cap = nc;
    }
    struct dom_node* d = html_parsen(p); if (!d) { kfree(p); return; }
    HP.puffer[HP.n++] = p; HP.bytes += tl;
    struct dom_node* k = d->erstes_kind;
    while (k) { struct dom_node* nx = k->naechstes_geschwister; k->eltern = 0; k->naechstes_geschwister = 0; if (ref && ref->eltern == e) dn_vor(e, k, ref); else kind_anhaengen(e, k); k = nx; }
    d->erstes_kind = d->letztes_kind = 0; html_baum_freigeben(d); dn_dirty = 1;
}
void dn_kinder_leeren(struct dom_node* e) { if (e) kinder_entfernen(e); }
void dn_innerhtml_set(struct dom_node* e, const char* t) { kinder_entfernen(e); dn_html_einfuegen(e, 0, t); }
void dn_schreiben(const char* html) {
    struct dom_node* b = dn_dok_finden("body"); if (!b) return;
    dn_html_einfuegen(b, 0, html);
}
void dn_puffer_frei(void) { for (int i = 0; i < HP.n; i++) kfree(HP.puffer[i]); HP.n = 0; HP.bytes = 0; if (HP.puffer) { kfree(HP.puffer); HP.puffer = 0; HP.cap = 0; } }

/* ───────── Selektoren ───────── */
typedef struct { char tag[64]; char id[40]; char cls[3][32]; int ncls; char an[2][24], av[2][60]; char ao[2]; int nattr; int bad; int comb; int pseudo; } comp;
enum { P_ERSTES = 1, P_LETZTES = 2, P_HAKEN = 4, P_AUS = 8, P_EIN = 16, P_LEER = 32, P_WURZEL = 64 };
static int ident_len(const char* s) { int n = 0; while (s[n] && (s[n] == '-' || s[n] == '_' || (s[n] >= '0' && s[n] <= '9') || (kl(s[n]) >= 'a' && kl(s[n]) <= 'z') || (unsigned char)s[n] >= 0x80)) n++; return n; }
static const char* comp_parse(const char* s, comp* c) {
    memset(c, 0, sizeof *c);
    for (;;) {
        if (*s == '*') { s++; continue; }
        if (*s == '#') { s++; int n = ident_len(s); if (n >= (int)sizeof c->id) n = (int)sizeof c->id - 1; memcpy(c->id, s, (size_t)n); s += ident_len(s); continue; }
        if (*s == '.') { s++; int n = ident_len(s); if (c->ncls < 3) { if (n > 31) n = 31; memcpy(c->cls[c->ncls++], s, (size_t)n); } else c->bad = 1; s += ident_len(s); continue; }
        if (*s == '[') {
            s++; int n = ident_len(s); int k = c->nattr < 2 ? c->nattr++ : 0; if (n > 23) n = 23; memcpy(c->an[k], s, (size_t)n); c->an[k][n] = 0; s += ident_len(s);
            if (*s == '=' || ((*s == '^' || *s == '$' || *s == '*' || *s == '~' || *s == '|') && s[1] == '=')) {
                c->ao[k] = *s; if (*s != '=') s++; s++; char q = 0; if (*s == '"' || *s == '\'') q = *s++;
                int i = 0; while (*s && *s != ']' && *s != q && i < 59) c->av[k][i++] = *s++; c->av[k][i] = 0; if (q && *s == q) s++;
            }
            while (*s && *s != ']') s++; if (*s == ']') s++; continue;
        }
        if (*s == ':') {
            s++; if (*s == ':') c->bad = 1;
            int n = ident_len(s);
            if (n == 11 && !strncmp(s, "first-child", 11)) c->pseudo |= P_ERSTES;
            else if (n == 10 && !strncmp(s, "last-child", 10)) c->pseudo |= P_LETZTES;
            else if (n == 7 && !strncmp(s, "checked", 7)) c->pseudo |= P_HAKEN;
            else if (n == 8 && !strncmp(s, "disabled", 8)) c->pseudo |= P_AUS;
            else if (n == 7 && !strncmp(s, "enabled", 7)) c->pseudo |= P_EIN;
            else if (n == 5 && !strncmp(s, "empty", 5)) c->pseudo |= P_LEER;
            else if (n == 4 && !strncmp(s, "root", 4)) c->pseudo |= P_WURZEL;
            else c->bad = 1;
            s += n; if (*s == '(') { while (*s && *s != ')') s++; if (*s) s++; }
            continue;
        }
        int n = ident_len(s); if (n) { if (n > 63) n = 63; memcpy(c->tag, s, (size_t)n); c->tag[n] = 0; s += ident_len(s); continue; }
        break;
    }
    return s;
}
static int hat_klasse(const char* kl_, const char* name) {
    size_t n = strlen(name); if (!n) return 0;
    for (const char* p = kl_; *p;) { while (ist_ws(*p)) p++; const char* q = p; while (*q && !ist_ws(*q)) q++; if ((size_t)(q - p) == n && !strncmp(p, name, n)) return 1; p = q; }
    return 0;
}
static struct dom_node* el_vorher(struct dom_node* n) { struct dom_node* v = 0; if (!n->eltern) return 0; for (struct dom_node* k = n->eltern->erstes_kind; k && k != n; k = k->naechstes_geschwister) if (ist_el(k)) v = k; return v; }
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
        case '|': if (strncmp(v, c->av[i], la) || (v[la] && v[la] != '-')) return 0; break;
        }
    }
    if (c->pseudo & P_ERSTES) { if (el_vorher(n)) return 0; }
    if (c->pseudo & P_LETZTES) { for (struct dom_node* k = n->naechstes_geschwister; k; k = k->naechstes_geschwister) if (ist_el(k)) return 0; }
    if (c->pseudo & P_HAKEN) { if (!form_ist_feld(n) || !form_haken_lesen(n)) return 0; }
    if (c->pseudo & P_AUS) { if (!dom_attribut_holen(n, "disabled")) return 0; }
    if (c->pseudo & P_EIN) { if (dom_attribut_holen(n, "disabled") || !form_ist_steuerelement(n)) return 0; }
    if (c->pseudo & P_LEER) { if (n->erstes_kind) return 0; }
    if (c->pseudo & P_WURZEL) { if (!n->eltern || n->eltern->typ != DOM_DOKUMENT) return 0; }
    return 1;
}
static int kette_passt(struct dom_node* n, comp* k, int i) {   /* k[i] muss auf n passen, davor die Vorfahren */
    if (!comp_passt(n, &k[i])) return 0;
    if (i == 0) return 1;
    if (k[i].comb == '>') return n->eltern && kette_passt(n->eltern, k, i - 1);
    if (k[i].comb == '+') { struct dom_node* v = el_vorher(n); return v && kette_passt(v, k, i - 1); }
    if (k[i].comb == '~') { for (struct dom_node* v = el_vorher(n); v; v = el_vorher(v)) if (kette_passt(v, k, i - 1)) return 1; return 0; }
    for (struct dom_node* a = n->eltern; a; a = a->eltern) if (kette_passt(a, k, i - 1)) return 1;
    return 0;
}
static int braucht_css(const char* s) {
    static const char* const k[] = { ":not(", ":is(", ":where(", ":has(", ":nth-", ":host", "::", ":matches(", ":-webkit-any(", ":lang(", ":dir(", ":only-", ":first-of", ":last-of", ":empty", ":root", ":checked", ":disabled", ":enabled", ":modal", ":open", ":popover-open", ":fullscreen", ":hover", ":focus", ":active", ":link", ":any-link", ":visited", ":required", ":optional", ":read-", ":placeholder-shown", ":defined", ":scope", ":target", ":valid", ":invalid", ":indeterminate", ":default", ":in-range", ":out-of-range", ":user-", ":autofill", ":-webkit-autofill", 0 };
    for (; *s; s++) if (*s == ':') for (int i = 0; k[i]; i++) { const char* a = s; const char* b = k[i]; while (*b && *a == *b) { a++; b++; } if (!*b) return 1; }
    return 0;
}
int dn_passt(struct dom_node* n, const char* sel) {
    if (braucht_css(sel)) { struct css_sel* cs = css_sel_parsen(sel); if (!cs) return 0; int r = css_sel_passt(cs, n); css_sel_frei(cs); return r; }
    const char* s = sel;
    for (;;) {
        comp k[8]; int nk = 0; int comb = ' ';
        while (*s && ist_ws(*s)) s++;
        while (*s && *s != ',' && nk < 8) {
            s = comp_parse(s, &k[nk]); k[nk].comb = comb; nk++; comb = ' ';
            while (*s && ist_ws(*s)) s++;
            if (*s == '>' || *s == '+' || *s == '~') { comb = *s; s++; while (*s && ist_ws(*s)) s++; }
            else if (*s && *s != ',' && !ident_len(s) && *s != '.' && *s != '#' && *s != '[' && *s != ':' && *s != '*') return 0;
        }
        if (nk && kette_passt(n, k, nk - 1)) return 1;
        if (*s == ',') { s++; continue; }
        return 0;
    }
}
static struct css_sel* g_css_sel;
static void sammeln(struct dom_node* n, const char* sel, int nur_erstes, int* anz) {
    for (struct dom_node* k = n->erstes_kind; k; k = k->naechstes_geschwister) {
        if (ist_el(k) && (g_css_sel ? css_sel_passt(g_css_sel, k) : dn_passt(k, sel))) { if (*anz < DN_TREFFER_MAX) dn_treffer[(*anz)++] = k; if (nur_erstes) return; }
        sammeln(k, sel, nur_erstes, anz);
        if (nur_erstes && *anz) return;
    }
}
int dn_suche(struct dom_node* wurzel, const char* sel, int nur_erstes) {
    int anz = 0;
    g_css_sel = braucht_css(sel) ? css_sel_parsen(sel) : 0;
    sammeln(wurzel, sel, nur_erstes, &anz);
    if (g_css_sel) { css_sel_frei(g_css_sel); g_css_sel = 0; }
    return anz;
}
struct dom_node* dn_id(struct dom_node* n, const char* id) {
    for (struct dom_node* k = n->erstes_kind; k; k = k->naechstes_geschwister) {
        if (ist_el(k)) { const char* v = dom_attribut_holen(k, "id"); if (v && !strcmp(v, id)) return k; }
        struct dom_node* r = dn_id(k, id); if (r) return r;
    }
    return 0;
}
struct dom_node* dn_dok_finden(const char* tag) { int a = 0; if (!dn_dok) return 0; sammeln(dn_dok, tag, 1, &a); return a ? dn_treffer[0] : 0; }

/* ───────── Formulare, Fokus, Navigation ───────── */
const char* dn_wert(struct dom_node* n) { return form_wert_lesen(n); }
int dn_wert_set(struct dom_node* n, const char* s) { if (form_wert_schreiben(n, s)) { dn_dirty = 1; return 1; } return 0; }
int dn_haken(struct dom_node* n) { return form_haken_lesen(n); }
void dn_haken_set(struct dom_node* n, int v) { form_haken_schreiben(n, v); dn_dirty = 1; }
int dn_sel(struct dom_node* n) { return form_auswahl_lesen(n); }
void dn_sel_set(struct dom_node* n, int i) { form_auswahl_schreiben(n, i); dn_dirty = 1; }
int dn_ist_feld(struct dom_node* n) { return form_ist_feld(n); }
int dn_ist_steuer(struct dom_node* n) { return form_ist_steuerelement(n); }
struct dom_node* dn_fokus(void) { return form_fokus; }
void dn_fokus_set(struct dom_node* n) { form_fokus_setzen(n); dn_dirty = 1; }
void dn_formular_reset(struct dom_node* f) { form_zuruecksetzen(f); dn_dirty = 1; }
/* FontFace: Schriftdaten (TrueType/WOFF/WOFF2) registrieren; 1 = ok. Danach neu layouten. */
int dn_schrift(const char* name, int stil, const uint8_t* d, uint32_t n) {
    if (!name || !name[0] || !d || n < 64 || n > 4u * 1024u * 1024u || wf_bytes() > 12u * 1024u * 1024u) return 0;
    if (wf_hat_schnitt(name, (int)strlen(name), stil)) return 1;
    uint8_t* c = (uint8_t*)kmalloc(n + 16); if (!c) return 0;
    memcpy(c, d, n);
    if (!wf_registrieren(name, (int)strlen(name), stil, c, n)) return 0;
    dn_dirty = 1; return 1;
}
void dn_anker(const char* u, const char* id) {
    strncpy(S.anker_url, u, sizeof S.anker_url - 1); S.anker_url[sizeof S.anker_url - 1] = 0;
    strncpy(S.anker_id, id ? id : "", sizeof S.anker_id - 1); S.anker_id[sizeof S.anker_id - 1] = 0; S.anker_da = 1;
}
static char g_tab_url[1024]; static int g_tab_da;
void dn_tab(const char* u) { strncpy(g_tab_url, u, sizeof g_tab_url - 1); g_tab_url[sizeof g_tab_url - 1] = 0; g_tab_da = 1; }
const char* jsd_neuer_tab(void) { if (!g_tab_da) return 0; g_tab_da = 0; return g_tab_url; }
void dn_nav(const char* u) { strncpy(S.nav, u, sizeof S.nav - 1); S.nav[sizeof S.nav - 1] = 0; S.nav_da = 1; }
void dn_submit(struct dom_node* n) { S.absenden = n; }
int dn_klick_std(struct dom_node* n) {
    if (form_ist_absenden(n)) { S.absenden = n; return 0; }
    if (form_ist_feld(n) && hat_tag(n, "input")) {
        const char* t = dom_attribut_holen(n, "type");
        if (t && !ci(t, "checkbox")) { form_haken_schreiben(n, !form_haken_lesen(n)); dn_dirty = 1; return 1; }
        if (t && !ci(t, "radio")) { form_haken_schreiben(n, 1); dn_dirty = 1; return 1; }
    }
    for (struct dom_node* a = n; a; a = a->eltern) if (hat_tag(a, "a")) { const char* h = dom_attribut_holen(a, "href"); if (h && h[0] && strncmp(h, "javascript:", 11)) dn_nav(h); break; }
    return 0;
}
/* Rechteck eines Elements; Transformationen (transform/translate/rotate/scale) des Elements und seiner Vorfahren werden eingerechnet (umschliessendes
 * Rechteck der abgebildeten Ecken). position:sticky und Animationen mitten im Bild sind nur soweit erfasst, wie sie schon in n->stil stehen. */
int dn_scroll_get(struct dom_node* n, int* v) { if (!n || !render_scroll_masse(n, &v[0], &v[1], &v[2], &v[3], &v[4], &v[5])) return 0; v[6] = n->stil.scroll_smooth; return 1; }
void dn_scroll_set(struct dom_node* n, int x, int y, int sanft) { if (sanft) render_scroll_animieren(n, x, y); else render_scroll_setzen_xy(n, x, y); }
void dn_scroll_sichtbar(struct dom_node* n) { render_scroll_sichtbar(n); }
void dn_geom(struct dom_node* n, int* x, int* y, int* w, int* h) {
    *x = n->x; *y = n->y; *w = n->w; *h = n->h;
    if (n->typ != DOM_ELEMENT) return;
    int hat = 0;
    for (struct dom_node* a = n; a; a = a->eltern) if (a->typ == DOM_ELEMENT && (a->stil.transform || a->stil.tr_translate || a->stil.tr_rotate || a->stil.tr_scale)) { hat = 1; break; }
    if (!hat) return;
    int64_t px[4] = { n->x, n->x + n->w, n->x, n->x + n->w }, py[4] = { n->y, n->y, n->y + n->h, n->y + n->h };
    for (struct dom_node* a = n; a; a = a->eltern) {
        if (a->typ != DOM_ELEMENT) continue;
        struct mat M;
        if (!tf_stil(&a->stil, a->w, a->h, &M)) continue;
        for (int i = 0; i < 4; i++) { int64_t ox, oy; tf_punkt(&M, (px[i] - a->x) * FP, (py[i] - a->y) * FP, &ox, &oy); px[i] = a->x + ((ox + FP / 2) >> 16); py[i] = a->y + ((oy + FP / 2) >> 16); }
    }
    int64_t x0 = px[0], x1 = px[0], y0 = py[0], y1 = py[0];
    for (int i = 1; i < 4; i++) { if (px[i] < x0) x0 = px[i]; if (px[i] > x1) x1 = px[i]; if (py[i] < y0) y0 = py[i]; if (py[i] > y1) y1 = py[i]; }
    *x = (int)x0; *y = (int)y0; *w = (int)(x1 - x0); *h = (int)(y1 - y0);
}


/* ───────── berechnete Stile (getComputedStyle): aus dem Stil des letzten Durchlaufs ───────── */
struct sb { char* p; int n, max; };
static void sb_s(struct sb* b, const char* s) { while (*s && b->n < b->max - 1) b->p[b->n++] = *s++; b->p[b->n] = 0; }
static void sb_i(struct sb* b, long v) { char t[24]; int k = 0; if (v < 0) { sb_s(b, "-"); v = -v; } if (!v) t[k++] = '0'; while (v) { t[k++] = (char)('0' + v % 10); v /= 10; } while (k) { char c[2] = { t[--k], 0 }; sb_s(b, c); } }
static void sb_dez(struct sb* b, long tausendstel) {   /* 0.xxx ohne ueberfluessige Nullen */
    if (tausendstel < 0) { sb_s(b, "-"); tausendstel = -tausendstel; }
    sb_i(b, tausendstel / 1000); long r = tausendstel % 1000; if (!r) return;
    char t[4] = { (char)('0' + r / 100), (char)('0' + r / 10 % 10), (char)('0' + r % 10), 0 }; int e = 3; while (e > 0 && t[e - 1] == '0') e--; t[e] = 0; sb_s(b, "."); sb_s(b, t);
}
extern int g_css_zoom_pm;   /* Seitenzoom: Werte fuer JavaScript in CSS-Pixeln (Geraetepixel / Zoom) */
static void sb_px(struct sb* b, long v) { if (g_css_zoom_pm != 1000) v = (v * 1000 + (v >= 0 ? g_css_zoom_pm / 2 : -g_css_zoom_pm / 2)) / g_css_zoom_pm; sb_i(b, v); sb_s(b, "px"); }
static void sb_farbe(struct sb* b, uint32_t c, uint32_t aktuell) {
    if (c == COL_CURRENT) c = aktuell; unsigned a = (c >> 24) & 255, r = (c >> 16) & 255, g = (c >> 8) & 255, bl = c & 255;
    if (a == 255) sb_s(b, "rgb("); else sb_s(b, "rgba(");
    sb_i(b, r); sb_s(b, ", "); sb_i(b, g); sb_s(b, ", "); sb_i(b, bl);
    if (a != 255) { sb_s(b, ", "); sb_dez(b, (long)(a * 1000 + 127) / 255); }
    sb_s(b, ")");
}
static void sb_len(struct sb* b, const struct len* l, int dflt_auto) {
    switch (l->k) {
    case LEN_AUTO: sb_s(b, dflt_auto ? "auto" : "0px"); break;
    case LEN_NONE: sb_s(b, "none"); break;
    case LEN_MINC: sb_s(b, "min-content"); break;
    case LEN_MAXC: sb_s(b, "max-content"); break;
    case LEN_FIT: sb_s(b, "fit-content"); break;
    default:
        if (l->pct && !l->px) { sb_dez(b, l->pct * 100L); sb_s(b, "%"); }
        else if (l->pct) { sb_s(b, "calc("); sb_dez(b, l->pct * 100L); sb_s(b, "% + "); sb_px(b, l->px); sb_s(b, ")"); }
        else sb_px(b, l->px);
    }
}
static int sn_ist(const char* a, const char* b) { return !strcmp(a, b); }
static int sn_pre(const char* a, const char* pre) { while (*pre) { if (*a++ != *pre++) return 0; } return 1; }
static int sn_ende(const char* a, const char* suf) { int la = (int)strlen(a), ls = (int)strlen(suf); return la >= ls && !strcmp(a + la - ls, suf); }
static const char* const BSTIL[] = { "none", "solid", "dashed", "dotted", "double", "groove", "ridge", "inset", "outset" };
int dn_cstil(struct dom_node* n, const char* p, char* out, int max) {
    if (!n || max < 2) return 0; out[0] = 0;
    if (n->typ != DOM_ELEMENT) { if (n->eltern && n->eltern->typ == DOM_ELEMENT) n = n->eltern; else return 0; }
    const struct style* s = dom_stil(n); if (!s) return 0; struct sb b = { out, 0, max };
    if (p[0] == '-' && p[1] == '-') {
        int pl = (int)strlen(p);
        for (const struct css_var* v = s->vars; v; v = v->next) if (v->name_len == pl && !memcmp(v->name, p, pl)) { int k = v->val_len; while (k > 0 && v->val[k - 1] == ' ') k--; const char* q = v->val; while (k > 0 && *q == ' ') { q++; k--; } for (int i = 0; i < k && b.n < max - 1; i++) out[b.n++] = q[i]; out[b.n] = 0; return 1; }
        return 0;
    }
    static const char* const DISP[] = { "block", "inline", "none", "inline-block", "flex", "inline-flex", "grid", "inline-grid", "table", "inline-table", "table-row", "table-cell", "table-row-group", "list-item", "contents" };
    static const char* const POS[] = { "static", "relative", "absolute", "fixed", "sticky" };
    static const char* const OVF[] = { "visible", "hidden", "scroll", "auto" };
    static const char* const ALN[] = { "left", "center", "right", "justify" };
    static const char* const WS[] = { "normal", "nowrap", "pre", "pre-wrap", "pre-line" };
    static const char* const TT[] = { "none", "uppercase", "lowercase", "capitalize" };
    static const char* const VA[] = { "baseline", "middle", "top", "bottom", "sub", "super", "text-top", "text-bottom" };
    static const char* const FDIR[] = { "row", "row-reverse", "column", "column-reverse" };
    static const char* const FWRAP[] = { "nowrap", "wrap", "wrap-reverse" };
    static const char* const JUST[] = { "normal", "flex-start", "flex-end", "center", "stretch", "baseline", "space-between", "space-around", "space-evenly", "normal", "start", "end", "left", "right" };
    static const char* const SEITE[] = { "top", "right", "bottom", "left" };
    char nm[48]; int pl = (int)strlen(p); if (pl >= (int)sizeof nm) return 0; for (int i = 0; i <= pl; i++) nm[i] = (p[i] >= 'A' && p[i] <= 'Z') ? (char)(p[i] + 32) : p[i];
    int px_aus = n->w > 0 || n->h > 0;
    if (sn_ist(nm, "display")) sb_s(&b, s->display < 15 ? DISP[s->display] : "block");
    else if (sn_ist(nm, "position")) sb_s(&b, s->position < 5 ? POS[s->position] : "static");
    else if (sn_ist(nm, "visibility")) sb_s(&b, s->visibility ? "visible" : "hidden");
    else if (sn_ist(nm, "cursor")) {
        static const char* const CN[] = {"auto","default","ew-resize","ns-resize","nwse-resize","nesw-resize","help","progress","wait","crosshair","text","not-allowed","move","alias","pointer","none"};
        sb_s(&b, CN[s->cursor < 16 ? s->cursor : 0]);
    }
    else if (sn_ist(nm, "opacity")) sb_dez(&b, (long)(s->opacity * 100 / 255) * 10);
    else if (sn_ist(nm, "color")) sb_farbe(&b, s->color, s->color);
    else if (sn_ist(nm, "background-color")) sb_farbe(&b, s->bg, s->color);
    else if (sn_ist(nm, "z-index")) { if (s->z_auto) sb_s(&b, "auto"); else sb_i(&b, s->z_index); }
    else if (sn_ist(nm, "float") || sn_ist(nm, "css-float")) sb_s(&b, s->floating == FLT_LEFT ? "left" : s->floating == FLT_RIGHT ? "right" : "none");
    else if (sn_ist(nm, "clear")) sb_s(&b, s->clear == CLR_LEFT ? "left" : s->clear == CLR_RIGHT ? "right" : s->clear == CLR_BOTH ? "both" : "none");
    else if (sn_ist(nm, "overflow-x")) sb_s(&b, OVF[s->overflow_x & 3]);
    else if (sn_ist(nm, "overflow-y")) sb_s(&b, OVF[s->overflow_y & 3]);
    else if (sn_ist(nm, "overflow")) { sb_s(&b, OVF[s->overflow_x & 3]); if (s->overflow_x != s->overflow_y) { sb_s(&b, " "); sb_s(&b, OVF[s->overflow_y & 3]); } }
    else if (sn_ist(nm, "box-sizing")) sb_s(&b, s->box_sizing == BX_BORDER ? "border-box" : "content-box");
    else if (sn_ist(nm, "text-align")) sb_s(&b, ALN[s->text_align & 3]);
    else if (sn_ist(nm, "white-space")) sb_s(&b, s->white_space < 5 ? WS[s->white_space] : "normal");
    else if (sn_ist(nm, "text-transform")) sb_s(&b, TT[s->text_transform & 3]);
    else if (sn_ist(nm, "vertical-align")) sb_s(&b, s->valign < 8 ? VA[s->valign] : "baseline");
    else if (sn_ist(nm, "font-size")) sb_px(&b, s->font_px);
    else if (sn_ist(nm, "font-weight")) sb_i(&b, s->weight ? s->weight : 400);
    else if (sn_ist(nm, "font-style")) sb_s(&b, s->italic ? "italic" : "normal");
    else if (sn_ist(nm, "font-family")) {   /* tatsaechlich benutzte Familie (Nov 2026: Systemschriften) */
        int f = txt_schrift(s->mono); const char* fn = f >= 2 ? wf_familie_name(f) : 0;
        if (fn) { sb_s(&b, "\""); sb_s(&b, fn); sb_s(&b, "\""); } else sb_s(&b, txt_ist_mono(s->mono) ? "monospace" : "serif");
    }
    else if (sn_ist(nm, "line-height")) { if (s->lh_kind == 0) sb_s(&b, "normal"); else if (s->lh_kind == 1) sb_px(&b, (long)s->font_px * s->lh_val / 100); else sb_px(&b, s->lh_val); }
    else if (sn_ist(nm, "letter-spacing")) { if (!s->letter_spacing) sb_s(&b, "normal"); else sb_px(&b, s->letter_spacing); }
    else if (sn_ist(nm, "text-decoration-line") || sn_ist(nm, "text-decoration")) { if (!s->decoration) sb_s(&b, "none"); else { int e = 0; if (s->decoration & DEC_UNDERLINE) { sb_s(&b, "underline"); e = 1; } if (s->decoration & DEC_LINETHROUGH) { sb_s(&b, e ? " line-through" : "line-through"); e = 1; } if (s->decoration & DEC_OVERLINE) sb_s(&b, e ? " overline" : "overline"); } }
    else if (sn_ist(nm, "width") || sn_ist(nm, "height")) {
        int w = nm[0] == 'w';
        if (s->display == STYLE_DISPLAY_NONE || (!px_aus && (w ? s->width.k : s->height.k) == LEN_AUTO)) sb_s(&b, "auto");
        else { long v = w ? n->w : n->h; if (s->box_sizing != BX_BORDER) { int a = w ? 1 : 0; long pad = (w ? s->padding[1].px + s->padding[3].px : s->padding[0].px + s->padding[2].px); long bw = w ? s->border_w[1] + s->border_w[3] : s->border_w[0] + s->border_w[2]; (void)a; v -= pad + bw; if (v < 0) v = 0; } sb_px(&b, v); }
    }
    else if (sn_ist(nm, "min-width")) sb_len(&b, &s->min_w, 1); else if (sn_ist(nm, "max-width")) sb_len(&b, &s->max_w, 1);
    else if (sn_ist(nm, "min-height")) sb_len(&b, &s->min_h, 1); else if (sn_ist(nm, "max-height")) sb_len(&b, &s->max_h, 1);
    else if (sn_pre(nm, "margin-") || sn_pre(nm, "padding-") || (sn_pre(nm, "border-") && !sn_ist(nm, "border-radius")) || sn_ist(nm, "top") || sn_ist(nm, "right") || sn_ist(nm, "bottom") || sn_ist(nm, "left")) {
        int i = -1; for (int k = 0; k < 4; k++) if (sn_pre(nm, "margin-") ? sn_ist(nm + 7, SEITE[k]) : sn_pre(nm, "padding-") ? sn_ist(nm + 8, SEITE[k]) : sn_ist(nm, SEITE[k]) ? 1 : (sn_pre(nm, "border-") && sn_pre(nm + 7, SEITE[k]))) i = k;
        if (i < 0) return 0;
        if (sn_pre(nm, "margin-")) sb_len(&b, &s->margin[i], 0);
        else if (sn_pre(nm, "padding-")) sb_len(&b, &s->padding[i], 0);
        else if (!sn_pre(nm, "border-")) sb_len(&b, &s->inset[i], 1);
        else if (sn_ende(nm, "-width")) sb_px(&b, s->border_w[i]);
        else if (sn_ende(nm, "-style")) sb_s(&b, s->border_style[i] < 9 ? BSTIL[s->border_style[i]] : "none");
        else if (sn_ende(nm, "-color")) sb_farbe(&b, s->border_color[i], s->color);
        else return 0;
    }
    else if (sn_ist(nm, "border-radius")) { for (int k = 0; k < 4; k++) { if (k) sb_s(&b, " "); if (s->radius[k] >= 0) sb_px(&b, s->radius[k]); else { sb_i(&b, -s->radius[k]); sb_s(&b, "%"); } } }
    else if (sn_ist(nm, "flex-direction")) sb_s(&b, FDIR[s->flex_dir & 3]);
    else if (sn_ist(nm, "flex-wrap")) sb_s(&b, s->flex_wrap < 3 ? FWRAP[s->flex_wrap] : "nowrap");
    else if (sn_ist(nm, "flex-grow")) sb_dez(&b, s->flex_grow * 10L); else if (sn_ist(nm, "flex-shrink")) sb_dez(&b, s->flex_shrink * 10L);
    else if (sn_ist(nm, "order")) sb_i(&b, s->order);
    else if (sn_ist(nm, "justify-content")) sb_s(&b, JUST[s->justify % 14]);
    else if (sn_ist(nm, "align-items")) sb_s(&b, JUST[s->align_items % 14]);
    else if (sn_ist(nm, "transform")) sb_s(&b, s->transform ? s->transform : "none");
    else if (sn_ist(nm, "content")) sb_s(&b, s->content ? s->content : "normal");
    else if (sn_ist(nm, "list-style-type")) { static const char* const L[] = { "disc", "circle", "square", "decimal", "lower-alpha", "upper-alpha", "lower-roman", "upper-roman", "none", "decimal-leading-zero" }; sb_s(&b, s->list_type < 10 ? L[s->list_type] : "disc"); }
    else if (sn_ist(nm, "background-image")) sb_s(&b, s->bg_image ? s->bg_image : "none");
    else if (sn_ist(nm, "box-shadow")) sb_s(&b, s->box_shadow ? s->box_shadow : "none");
    else if (sn_ist(nm, "filter")) sb_s(&b, s->filter ? s->filter : "none");
    /* weitere Eigenschaften (cssmehr.c) */
    else if (sn_ist(nm, "outline-style")) sb_s(&b, s->outline_style < 9 ? BSTIL[s->outline_style] : "none");
    else if (sn_ist(nm, "outline-width")) sb_px(&b, s->outline_w);
    else if (sn_ist(nm, "outline-color")) sb_farbe(&b, s->outline_color, s->color);
    else if (sn_ist(nm, "outline-offset")) sb_px(&b, s->outline_offset);
    else if (sn_ist(nm, "text-decoration-color")) sb_farbe(&b, s->deco_farbe ? s->deco_farbe : s->color, s->color);
    else if (sn_ist(nm, "text-decoration-style")) { static const char* const DSN[] = { "solid", "double", "dotted", "dashed", "wavy" }; sb_s(&b, DSN[s->deco_stil % 5]); }
    else if (sn_ist(nm, "text-shadow")) sb_s(&b, s->text_shadow ? s->text_shadow : "none");
    else if (sn_ist(nm, "word-spacing")) sb_px(&b, s->word_spacing);
    else if (sn_ist(nm, "pointer-events")) sb_s(&b, s->pointer_none ? "none" : "auto");
    else if (sn_ist(nm, "user-select")) sb_s(&b, s->select_none ? "none" : "auto");
    else if (sn_ist(nm, "direction")) sb_s(&b, s->rtl ? "rtl" : "ltr");
    else if (sn_ist(nm, "table-layout")) sb_s(&b, s->table_fixed ? "fixed" : "auto");
    else if (sn_ist(nm, "caption-side")) sb_s(&b, s->caption_unten ? "bottom" : "top");
    else if (sn_ist(nm, "empty-cells")) sb_s(&b, s->empty_hide ? "hide" : "show");
    else if (sn_ist(nm, "isolation")) sb_s(&b, s->isolate ? "isolate" : "auto");
    else if (sn_ist(nm, "tab-size")) sb_i(&b, s->tab_size);
    else if (sn_ist(nm, "font-variant") || sn_ist(nm, "font-variant-caps")) sb_s(&b, s->small_caps ? "small-caps" : "normal");
    else if (sn_ist(nm, "background-clip")) { static const char* const BC[] = { "border-box", "padding-box", "content-box", "text" }; sb_s(&b, BC[s->bg_clip & 3]); }
    else if (sn_ist(nm, "background-origin")) { static const char* const BO[] = { "padding-box", "border-box", "content-box", "padding-box" }; sb_s(&b, BO[s->bg_origin & 3]); }
    else if (sn_ist(nm, "background-attachment")) sb_s(&b, s->bg_fixed ? "fixed" : "scroll");
    else if (sn_ist(nm, "-webkit-line-clamp") || sn_ist(nm, "line-clamp")) { if (s->line_clamp) sb_i(&b, s->line_clamp); else sb_s(&b, "none"); }
    else if (sn_ist(nm, "counter-reset")) sb_s(&b, s->counter_reset ? s->counter_reset : "none");
    else if (sn_ist(nm, "counter-increment")) sb_s(&b, s->counter_inc ? s->counter_inc : "none");
    else if (sn_ist(nm, "quotes")) sb_s(&b, s->quotes ? (s->quotes[0] ? s->quotes : "none") : "auto");
    else return 0;
    return 1;
}

/* ───────── jsd_*-Teile ohne Engine ───────── */
int jsd_veraendert(void) { int d = dn_dirty; dn_dirty = 0; return d; }
const char* jsd_anker(const char** id) { if (!S.anker_da) return 0; S.anker_da = 0; if (id) *id = S.anker_id; return S.anker_url; }
const char* jsd_navigation(void) { if (!S.nav_da) return 0; S.nav_da = 0; return S.nav; }
struct dom_node* jsd_absenden(void) { struct dom_node* n = S.absenden; S.absenden = 0; return n; }
int jsd_fehler_anzahl(void) { return M.nerr; }
const char* jsd_meldungen(void) { return M.msg; }

struct dom_node* jsd_element_an(struct dom_node* n, int x, int y) {
    struct dom_node* best = 0;
    if (!n) return 0;
    if (n->typ == DOM_ELEMENT && n->w > 0 && n->h > 0 && x >= n->x && x < n->x + n->w && y >= n->y && y < n->y + n->h &&
        !n->stil.pointer_none && n->stil.visibility) best = n;     /* pointer-events: none / visibility: hidden -> nie Ziel (Kinder koennen es sein) */
    if (n->typ == DOM_TEXT) {
        if (dom_stil(n)->pointer_none) return 0;
        int fp = n->eltern ? dom_stil(n)->font_px : 16; if (fp < 1) fp = 16;
        for (struct text_fragment* f = n->fragmente; f; f = f->naechstes) { int bw = f->w, bh = fp * 3 / 2; if (x >= f->x && x < f->x + bw && y >= f->y && y < f->y + bh) return n->eltern; }
        return 0;
    }
    int sx = 0, sy = 0;
    if (n->typ == DOM_ELEMENT && (n->scr_flags & 3)) {
        if (!(x >= n->x && x < n->x + n->w && y >= n->y && y < n->y + n->h)) return 0;
        render_scroll_stand(n, &sx, &sy);
    }
    for (struct dom_node* k = lay_flat_erstes(n); k; k = lay_flat_naechstes(k)) { struct dom_node* r = jsd_element_an(k, x + sx, y + sy); if (r) best = r; }
    return best;
}

/* ─── Bearbeitung (contenteditable, Nov 2026) ─── */
void dn_edit_auswahl(struct dom_node* an, int ab, struct dom_node* fn, int fb) {
    if (!dn_dok) return;
    if (!an || !fn) render_auswahl_loeschen(dn_dok); else render_auswahl_setzen(dn_dok, an, ab, fn, fb);
    dn_dirty = 1;
}
int dn_edit_zeile(struct dom_node* n, int byte, int art, struct dom_node** zn, int* zb) {
    int32_t x, y, h;
    if (!dn_dok || !render_caret_ort(n, byte, &x, &y, &h)) return 0;
    int32_t ty = y + h / 2, tx = x;
    if (art == -1) ty = y - h / 2 - 2; else if (art == 1) ty = y + h + h / 2 + 2; else if (art == 2) tx = -1000000; else tx = 1000000;
    struct dom_node* tn = 0; int ti = 0;
    if (!render_text_stelle(dn_dok, tx, ty, &tn, &ti)) return 0;
    int32_t x2, y2, h2;
    if (render_caret_ort(tn, ti, &x2, &y2, &h2)) {
        if (art == -1 && y2 >= y) return 0;
        if (art == 1 && y2 <= y) return 0;
    }
    *zn = tn; *zb = ti; return 1;
}
