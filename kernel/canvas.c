/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
/* Win95OS - <canvas> 2D: Zustand je Knoten und die Operationen von D.cv (siehe canvas.h). */
#include "canvas.h"
#include "vg.h"
#include "html.h"
#include "heap.h"
#include "string.h"
#include "browserbild.h"

struct cv_zustand {
    struct vg_flaeche* f;
    struct vg_ctx* c;
    int align, base;
    struct vg_quelle* pend;      /* Verlauf/Muster im Aufbau (q_lin ... q_stopp ... fillsrc) */
};

static int cv_gemalt;
static struct dom_node* cv_gl[8]; static int cv_gn;
int cv_neu_gemalt(void) { int g = cv_gemalt; cv_gemalt = 0; cv_gn = 0; return g; }
int cv_neu_gemalt_liste(struct dom_node** out, int max) {
    int g = cv_gemalt, k = cv_gn; cv_gemalt = 0; cv_gn = 0;
    if (!g) return 0;
    if (k > 8 || k > max) return -1;
    for (int i = 0; i < k; i++) out[i] = cv_gl[i];
    return k > 0 ? k : -1;
}

static int attr_zahl(struct dom_node* n, const char* name, int vorgabe) {
    const char* v = dom_attribut_holen(n, name);
    if (!v) return vorgabe;
    while (*v == ' ') v++;
    int z = 0, da = 0;
    while (*v >= '0' && *v <= '9') { if (z < 100000) z = z * 10 + (*v - '0'); v++; da = 1; }
    return da ? z : vorgabe;
}

static void zustand_leeren(struct cv_zustand* z) {
    if (z->pend) { vg_quelle_frei(z->pend); z->pend = 0; }
    if (z->c) { vg_ctx_frei(z->c); z->c = 0; }
    if (z->f) { vg_flaeche_frei(z->f); z->f = 0; }
}
void cv_knoten_frei(struct dom_node* n) {
    for (int i = 0; i < cv_gn && i < 8; i++) if (cv_gl[i] == n) { cv_gl[i] = cv_gl[--cv_gn]; i--; }
    if (!n->cvz) return;
    zustand_leeren(n->cvz); kfree(n->cvz); n->cvz = 0;
}

static struct cv_zustand* cv_hol(struct dom_node* n, int anlegen) {
    if (!n || strcmp(n->tag, "canvas")) return 0;
    if (n->cvz) return n->cvz->f ? n->cvz : 0;
    if (!anlegen) return 0;
    int w = attr_zahl(n, "width", 300), h = attr_zahl(n, "height", 150);
    if ((unsigned long)w * (unsigned long)h > VG_MAX_PIXEL) return 0;
    struct cv_zustand* z = (struct cv_zustand*)kmalloc(sizeof *z);
    if (!z) return 0;
    memset(z, 0, sizeof *z);
    z->f = vg_flaeche_neu(w, h);
    if (z->f) z->c = vg_ctx_neu(z->f);
    if (!z->f || !z->c) { zustand_leeren(z); kfree(z); return 0; }
    z->align = VG_ALIGN_START; z->base = VG_BASE_ALPHABETIC;
    n->cvz = z;
    return z;
}

/* WebGL-Anbindung: webgl.c malt in einen eigenen Puffer und kopiert ihn erst beim Lesen in die Flaeche */
static void (*cv_gl_praes)(struct dom_node*);
void cv_gl_hook(void (*fn)(struct dom_node*)) { cv_gl_praes = fn; }
uint32_t* cv_gl_flaeche(struct dom_node* n, int* w, int* h) {
    struct cv_zustand* z = cv_hol(n, 1);
    if (!z) return 0;
    if (*w > 0 && *h > 0 && (z->f->w != *w || z->f->h != *h)) {
        if ((unsigned long)*w * (unsigned long)*h > VG_MAX_PIXEL || !vg_flaeche_groesse(z->f, *w, *h)) return 0;
        vg_ctx_flaeche_neu(z->c);
    }
    *w = z->f->w; *h = z->f->h;
    return z->f->px;
}
static void cv_gl_lesen(const struct dom_node* n) { if (cv_gl_praes && n && n->cvz) cv_gl_praes((struct dom_node*)n); }
void cv_gl_gemalt(struct dom_node* n) { cv_gemalt = 1; for (int i = 0; i < cv_gn; i++) if (cv_gl[i] == n) return; if (cv_gn < 8) cv_gl[cv_gn++] = n; else cv_gn = 9; }

const uint32_t* cv_pixel(const struct dom_node* n, int* w, int* h) {
    cv_gl_lesen(n);
    if (!n->cvz || !n->cvz->f || !n->cvz->f->px) return 0;
    *w = n->cvz->f->w; *h = n->cvz->f->h;
    return n->cvz->f->px;
}

struct vg_pfad* cv_pfad_neu(void) { return vg_pfad_neu(); }
void cv_pfad_frei(struct vg_pfad* p) { vg_pfad_frei(p); }
uint8_t* cv_png(struct dom_node* n, uint32_t* len) {
    struct cv_zustand* z = cv_hol(n, 1);
    if (!z) return 0;
    cv_gl_lesen(n);
    return vg_png(z->f, len);
}
void cv_frei(void* p) { vg_frei(p); }

#define A(i) ((i) < na ? a[i] : 0)
#define I(i) ((((i) < na ? a[i] : 0) + 32768) >> 16)

static void malen_(struct dom_node* n) {
    cv_gemalt = 1;
    for (int i = 0; i < cv_gn; i++) if (cv_gl[i] == n) return;
    if (cv_gn < 8) cv_gl[cv_gn++] = n; else cv_gn = 9;       /* 9 = zu viele: ganz neu zeichnen */
}
#define malen() malen_(n)

/* Bild als Quelle (fuer drawImage und Muster): Pixel, Groesse, Format */
static int quell_pixel(struct dom_node* q, const uint32_t** px, int* w, int* h, int* argb) {
    if (!q) return 0;
    if (!strcmp(q->tag, "canvas")) {
        struct cv_zustand* z = cv_hol(q, 1);
        if (!z || !z->f->px) return 0;
        cv_gl_lesen(q);
        *px = z->f->px; *w = z->f->w; *h = z->f->h; *argb = 1; return 1;
    }
    if (!strcmp(q->tag, "img") && q->bild && q->bild->px) { *px = q->bild->px; *w = q->bild->w; *h = q->bild->h; *argb = 0; return 1; }
    return 0;
}

long cv_op(struct dom_node* n, struct vg_pfad* ziel, int op, const int* a, int na, const char* s,
           struct dom_node* quelle, const void* buf, unsigned buflen, void* aus, unsigned auslen, int* res) {
    /* Pfad-Aufbau darf ohne Flaeche laufen (Path2D) */
    struct cv_zustand* z = cv_hol(n, op == CV_init || op == CV_resize || op == CV_groesse ? 1 : 1);
    struct vg_ctx* c = z ? z->c : 0;
    struct vg_pfad* P = ziel ? ziel : (c ? vg_ctx_pfad(c) : 0);
    const struct vg_matrix* M = ziel ? 0 : (c ? vg_ctx_matrix(c) : 0);

    switch (op) {
    case CV_init: return z != 0;
    case CV_resize: {
        if (!n) return 0;
        int w = I(0), h = I(1);
        if (w < 0 || h < 0 || (unsigned long)w * (unsigned long)h > VG_MAX_PIXEL) return 0;
        if (!z) return 0;
        if (!vg_flaeche_groesse(z->f, w, h)) return 0;
        vg_ctx_flaeche_neu(z->c);
        z->align = VG_ALIGN_START; z->base = VG_BASE_ALPHABETIC;
        if (z->pend) { vg_quelle_frei(z->pend); z->pend = 0; }
        malen(); return 1;
    }
    case CV_groesse: {
        if (!n) return 0;
        if (!strcmp(n->tag, "canvas") && z) { res[0] = z->f->w; res[1] = z->f->h; return 1; }
        if (n->bild && n->bild->px) { res[0] = n->bild->w; res[1] = n->bild->h; return 1; }
        return 0;
    }
    case CV_pnew: case CV_png: return 0;
    case CV_farbe: { uint32_t col; if (!s || !vg_farbe_lesen(s, &col)) return 0; res[0] = (int)col; return 1; }
    }

    /* Pfadoperationen: Path2D (ziel) oder Kontext */
    switch (op) {
    case CV_begin: if (c && !ziel) vg_ctx_pfad_neu(c); return 1;
    case CV_move: if (!P) return 0; vg_pfad_move(P, A(0), A(1), M); return 1;
    case CV_lineto: if (!P) return 0; vg_pfad_line(P, A(0), A(1), M); return 1;
    case CV_bezier: if (!P) return 0; vg_pfad_kubik(P, A(0), A(1), A(2), A(3), A(4), A(5), M); return 1;
    case CV_quad: if (!P) return 0; vg_pfad_quad(P, A(0), A(1), A(2), A(3), M); return 1;
    case CV_arc: if (!P) return 0; return vg_pfad_arc(P, A(0), A(1), A(2), A(3), A(4), I(5), M) == 0;
    case CV_ellipse: if (!P) return 0; return vg_pfad_ellipse(P, A(0), A(1), A(2), A(3), A(4), A(5), A(6), I(7), M) == 0;
    case CV_arcto: if (!P) return 0; return vg_pfad_arcto(P, A(0), A(1), A(2), A(3), A(4), M) == 0;
    case CV_rect: if (!P) return 0; vg_pfad_rect(P, A(0), A(1), A(2), A(3), M); return 1;
    case CV_rrect: {
        if (!P) return 0;
        vgf r[8]; for (int i = 0; i < 8; i++) r[i] = A(4 + i);
        vg_pfad_rrect(P, A(0), A(1), A(2), A(3), r, M); return 1;
    }
    case CV_close: if (P) vg_pfad_zu(P); return 1;
    case CV_svgpfad: if (!P || !s) return 0; return vg_pfad_svg(P, s, M);
    case CV_addpfad: {
        /* a[0..5] Matrix; quelle-Pfad steht in buf (struct vg_pfad*) */
        if (!P || !buf) return 0;
        struct vg_matrix m; m.a = A(0); m.b = A(1); m.c = A(2); m.d = A(3); m.e = A(4); m.f = A(5);
        vg_pfad_anhaengen(P, (const struct vg_pfad*)buf, &m); return 1;
    }
    }

    if (!c) return 0;
    switch (op) {
    case CV_fillcol: { uint32_t col; if (!s || !vg_farbe_lesen(s, &col)) return 0; vg_ctx_fill_farbe(c, col); return 1; }
    case CV_strokecol: { uint32_t col; if (!s || !vg_farbe_lesen(s, &col)) return 0; vg_ctx_stroke_farbe(c, col); return 1; }
    case CV_fillsrc: if (!z->pend) return 0; vg_ctx_fill_quelle(c, z->pend); vg_quelle_frei(z->pend); z->pend = 0; return 1;
    case CV_strokesrc: if (!z->pend) return 0; vg_ctx_stroke_quelle(c, z->pend); vg_quelle_frei(z->pend); z->pend = 0; return 1;
    case CV_q_lin: if (z->pend) vg_quelle_frei(z->pend); z->pend = vg_verlauf_linear(A(0), A(1), A(2), A(3)); return z->pend != 0;
    case CV_q_rad: if (z->pend) vg_quelle_frei(z->pend); z->pend = vg_verlauf_radial(A(0), A(1), A(2), A(3), A(4), A(5)); return z->pend != 0;
    case CV_q_kegel: if (z->pend) vg_quelle_frei(z->pend); z->pend = vg_verlauf_kegel(A(0), A(1), A(2)); return z->pend != 0;
    case CV_q_stopp: { uint32_t col; if (!z->pend || !s || !vg_farbe_lesen(s, &col)) return 0; vg_verlauf_stopp(z->pend, A(0), col); return 1; }
    case CV_q_muster: {
        const uint32_t* px; int w, h, argb;
        if (!quell_pixel(quelle, &px, &w, &h, &argb)) return 0;
        if (z->pend) vg_quelle_frei(z->pend);
        z->pend = vg_muster_neu(px, w, h, argb, I(0));
        return z->pend != 0;
    }
    case CV_linew: { vgf w, m, v; int cap, join; vg_ctx_lese_linie(c, &w, &cap, &join, &m, &v); vg_ctx_linie(c, A(0), cap, join, m); return 1; }
    case CV_cap: { vgf w, m, v; int cap, join; vg_ctx_lese_linie(c, &w, &cap, &join, &m, &v); vg_ctx_linie(c, w, I(0), join, m); return 1; }
    case CV_join: { vgf w, m, v; int cap, join; vg_ctx_lese_linie(c, &w, &cap, &join, &m, &v); vg_ctx_linie(c, w, cap, I(0), m); return 1; }
    case CV_miter: { vgf w, m, v; int cap, join; vg_ctx_lese_linie(c, &w, &cap, &join, &m, &v); vg_ctx_linie(c, w, cap, join, A(0)); return 1; }
    case CV_dash: {
        vgf w, m, v; int cap, join; vg_ctx_lese_linie(c, &w, &cap, &join, &m, &v);
        vgf d[16]; int k = na > 16 ? 16 : na; for (int i = 0; i < k; i++) d[i] = a[i];
        vg_ctx_strichel(c, d, k, v); return 1;
    }
    case CV_dashoff: {
        vgf d[16]; int k = vg_ctx_lese_strichel(c, d, 16);
        vg_ctx_strichel(c, d, k, A(0)); return 1;
    }
    case CV_alpha: vg_ctx_alpha(c, A(0)); return 1;
    case CV_comp: vg_ctx_op(c, I(0)); return 1;
    case CV_font: if (!s) return 0; return vg_ctx_font(c, s);
    case CV_align: z->align = I(0); vg_ctx_text_ausrichtung(c, z->align, z->base); return 1;
    case CV_baseline: z->base = I(0); vg_ctx_text_ausrichtung(c, z->align, z->base); return 1;
    case CV_smooth: vg_ctx_glaetten(c, I(0)); return 1;
    case CV_shadowcol: { uint32_t col, o; vgf b, x, y; if (!s || !vg_farbe_lesen(s, &col)) return 0; vg_ctx_lese_schatten(c, &o, &b, &x, &y); vg_ctx_schatten(c, col, b, x, y); return 1; }
    case CV_shadowblur: { uint32_t o; vgf b, x, y; vg_ctx_lese_schatten(c, &o, &b, &x, &y); vg_ctx_schatten(c, o, A(0), x, y); return 1; }
    case CV_shadowoff: { uint32_t o; vgf b, x, y; vg_ctx_lese_schatten(c, &o, &b, &x, &y); vg_ctx_schatten(c, o, b, A(0), A(1)); return 1; }
    case CV_filter: if (!s) return 0; return vg_ctx_filter(c, s);
    case CV_save: return vg_ctx_save(c);
    case CV_restore: vg_ctx_restore(c); return 1;
    case CV_reset: vg_ctx_zuruecksetzen(c); z->align = VG_ALIGN_START; z->base = VG_BASE_ALPHABETIC; malen(); return 1;
    case CV_translate: { struct vg_matrix m; vg_matrix_eins(&m); m.e = A(0); m.f = A(1); vg_ctx_transform(c, &m); return 1; }
    case CV_scale: { struct vg_matrix m; vg_matrix_eins(&m); m.a = A(0); m.d = A(1); vg_ctx_transform(c, &m); return 1; }
    case CV_rotate: {
        struct vg_matrix m; vgf s_, c_; vg_sincos(A(0), &s_, &c_);
        m.a = c_; m.b = s_; m.c = -s_; m.d = c_; m.e = 0; m.f = 0; vg_ctx_transform(c, &m); return 1;
    }
    case CV_transform: { struct vg_matrix m; m.a = A(0); m.b = A(1); m.c = A(2); m.d = A(3); m.e = A(4); m.f = A(5); vg_ctx_transform(c, &m); return 1; }
    case CV_settransform: { struct vg_matrix m; m.a = A(0); m.b = A(1); m.c = A(2); m.d = A(3); m.e = A(4); m.f = A(5); vg_ctx_matrix_setzen(c, &m); return 1; }
    case CV_gettransform: {
        const struct vg_matrix* m = vg_ctx_matrix(c);
        res[0] = m->a; res[1] = m->b; res[2] = m->c; res[3] = m->d; res[4] = m->e; res[5] = m->f; return 1;
    }
    case CV_fill: if (!P) return 0; vg_ctx_fuellen(c, P, ziel != 0, I(0)); malen(); return 1;
    case CV_stroke: if (!P) return 0; vg_ctx_strich(c, P, ziel != 0); malen(); return 1;
    case CV_clip: if (!P) return 0; vg_ctx_clip(c, P, ziel != 0, I(0)); return 1;
    case CV_inpfad: if (!P) return 0; return vg_ctx_punkt_im_pfad(c, P, ziel != 0, A(0), A(1), I(2));
    case CV_fillrect: vg_ctx_rect_fuellen(c, A(0), A(1), A(2), A(3)); malen(); return 1;
    case CV_strokerect: vg_ctx_rect_strich(c, A(0), A(1), A(2), A(3)); malen(); return 1;
    case CV_clearrect: vg_ctx_rect_loeschen(c, A(0), A(1), A(2), A(3)); malen(); return 1;
    case CV_filltext: if (!s) return 0; vg_ctx_text(c, s, A(0), A(1), na > 2 ? A(2) : 0, 0); malen(); return 1;
    case CV_stroketext: if (!s) return 0; vg_ctx_text(c, s, A(0), A(1), na > 2 ? A(2) : 0, 1); malen(); return 1;
    case CV_messen: if (!s) return 0; res[0] = vg_ctx_text_breite(c, s); return 1;
    case CV_drawimg: {
        const uint32_t* px; int w, h, argb;
        if (!quell_pixel(quelle, &px, &w, &h, &argb)) return 0;
        uint32_t* kopie = 0;
        if (px == z->f->px) {          /* auf sich selbst: Quelle vorher sichern */
            kopie = (uint32_t*)kmalloc((unsigned long)w * h * 4);
            if (!kopie) return 0;
            memcpy(kopie, px, (unsigned long)w * h * 4); px = kopie;
        }
        vg_ctx_bild(c, px, w, h, argb, A(0), A(1), A(2), A(3), A(4), A(5), A(6), A(7));
        if (kopie) kfree(kopie);
        malen(); return 1;
    }
    case CV_getimg: { cv_gl_lesen(n);
        int x = I(0), y = I(1), w = I(2), h = I(3);
        if (w <= 0 || h <= 0 || !aus || (unsigned long)w * h * 4 > auslen) return 0;
        vg_flaeche_lesen(z->f, x, y, w, h, (uint8_t*)aus); return 1;
    }
    case CV_putimg: {
        int x = I(0), y = I(1), w = I(2), h = I(3), dx = I(4), dy = I(5), dw = I(6), dh = I(7);
        if (w <= 0 || h <= 0 || !buf || (unsigned long)w * h * 4 > buflen) return 0;
        vg_flaeche_schreiben(z->f, x, y, w, h, (const uint8_t*)buf, dx, dy, dw, dh);
        malen(); return 1;
    }
    }
    return 0;
}
