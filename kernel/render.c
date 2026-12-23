/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
#include "render.h"
#include "renderint.h"
#include "pixsimd.h"
#include "par.h"
#include "layoutint.h"
#include "browserbild.h"
#include "canvas.h"
#include "svg.h"
#include "framebuffer.h"
#include "formular.h"
#include "heap.h"
#include "string.h"
#include "utf8.h"
#include "csstf.h"
#include "cssfilter.h"
#include "cssclip.h"

/*
 * Painter: siehe render.h. Aufbau:
 *   render_in_puffer -> Seitenhintergrund, dann stapel_malen(<html>)
 *   stapel_malen     -> ein Stapelkontext (eigene Box, Deckkraft-Gruppe, Beschnitt, Inhalt)
 *   kontext_inhalt   -> sammelt positionierte Nachkommen, malt negative z, Bloecke, Floats, Inline-Inhalt, dann z >= 0
 *   walk             -> ein Durchlauf des Baums fuer eine Phase (0 = sammeln, 1 = Hintergruende, 2 = Floats, 3 = Inline)
 * Floats und Inline-Bloecke werden unteilbar (atomar) gemalt.
 */

const uint32_t* (*render_video_quelle)(struct dom_node* video, int* w, int* h) = 0;
int (*render_video_status)(struct dom_node* video, uint32_t* pos, uint32_t* dauer, int* zustand) = 0;

struct klemme { int x0, y0, x1, y1, ox, oy; };
struct sk_e { struct dom_node* n; struct klemme vor; };
#define SK_MAX 24

struct rc {
    struct canvas cv;
    int ox, oy;                  /* Seite -> Puffer */
    struct dom_node* bg_skip;    /* Knoten, dessen Hintergrund schon auf den Seitenhintergrund uebertragen wurde */
    int tiefe;
    struct dom_node* tf_skip;    /* Knoten, dessen Transformation/Filter/Deckkraft gerade als Gruppe behandelt wird (nicht noch einmal anwenden) */
    int fx, fy;                  /* Versatz fuer position:fixed (sonst 0) */
    int vw, vh;                  /* sichtbarer Bereich (fuer position:sticky) */
    struct sk_e stk[SK_MAX];     /* Kette der gerade offenen overflow-Elemente (Zustand davor) */
    int stk_n;
    int in_gr;                   /* innerhalb eines Gruppenpuffers (mix-blend-mode wirkt dort nicht) */
    struct dom_node* p3d;        /* preserve-3d-Knoten, dessen Kind-Boxen einzeln im Raum gezeichnet werden (hier ausgelassen) */
};

static int g_scroll_x, g_scroll_y;   /* fuer Treffertests (position:fixed) */
static int g_vw_hit = 1024, g_vh_hit = 768;      /* Sichtbereich fuer Treffertests (position:sticky) */
static int g_hit_ox, g_hit_oy;                     /* Seite -> Fenster im aktuellen Zweig (Bildlauf + Verschiebungen der Vorfahren) */

/* ─── Bildlaufbereiche (overflow:auto/scroll) ─── */
#define SB_B 14
static int g_aus_scroll;

static void ausdehnung(struct dom_node* n, int* x0, int* y0, int* x1, int* y1, int tiefe);

static void scroll_masse(struct dom_node* n) {
    if (n->scr_flags & 4) return;
    const struct style* st = &n->stil;
    int px0 = n->x + st->border_w[3], py0 = n->y + st->border_w[0];
    int px1 = n->x + n->w - st->border_w[1], py1 = n->y + n->h - st->border_w[2];
    int x0 = px0, y0 = py0, x1 = px1, y1 = py1;
    g_aus_scroll++;
    for (struct dom_node* c = lay_kind_erstes(n); c; c = lay_kind_naechstes(c)) {
        if (c->typ == DOM_ELEMENT && (c->lflags & LF_FIXED)) continue;
        ausdehnung(c, &x0, &y0, &x1, &y1, 0);
    }
    g_aus_scroll--;
    n->scr_w = x1 - px0; n->scr_h = y1 - py0;
    n->scr_flags |= 4;
}

/* Hoechststand je Achse (0, wenn die Achse nicht scrollt oder nichts uebersteht) */
static void scroll_max(struct dom_node* n, int* mx, int* my) {
    *mx = *my = 0;
    if (!(n->scr_flags & 3)) return;
    scroll_masse(n);
    const struct style* st = &n->stil;
    int vw = n->w - st->border_w[1] - st->border_w[3], vh = n->h - st->border_w[0] - st->border_w[2];
    if (n->scr_flags & 2) { int m = n->scr_w - vw; if (m > 2) *mx = m; }
    if (n->scr_flags & 1) { int m = n->scr_h - vh; if (m > 2) *my = m; }
}

/* Stand begrenzen und liefern */
static void scroll_stand(struct dom_node* n, int* sx, int* sy) {
    *sx = *sy = 0;
    if (!(n->scr_flags & 3)) return;
    int mx, my; scroll_max(n, &mx, &my);
    if (n->scr_x > mx) n->scr_x = mx;
    if (n->scr_y > my) n->scr_y = my;
    if (n->scr_x < 0) n->scr_x = 0;
    if (n->scr_y < 0) n->scr_y = 0;
    *sx = n->scr_x; *sy = n->scr_y;
}
void render_scroll_stand(struct dom_node* n, int* sx, int* sy) { scroll_stand(n, sx, sy); }
int render_ist_scroller(struct dom_node* n) { return n && n->typ == DOM_ELEMENT && (n->scr_flags & 3) && (n->lflags & LF_BESCHNITT); }

struct sb_g { int x, y, w, h, t0, tl, d0, dl, an; };
static int sb_zeigen(struct dom_node* n, int achse, int mx, int my) {
    if (achse == 0) return (n->scr_flags & 1) && (my > 0 || n->stil.overflow_y == OVF_SCROLL);
    return (n->scr_flags & 2) && (mx > 0 || n->stil.overflow_x == OVF_SCROLL);
}
/* Geometrie in Seitenkoordinaten (ohne eigenen Bildlauf); achse 0 = senkrecht, 1 = waagerecht */
static int sb_geom(struct dom_node* n, int achse, struct sb_g* g) {
    int mx, my; scroll_max(n, &mx, &my);
    if (!sb_zeigen(n, achse, mx, my)) return 0;
    const struct style* st = &n->stil;
    int px0 = n->x + st->border_w[3], py0 = n->y + st->border_w[0];
    int px1 = n->x + n->w - st->border_w[1], py1 = n->y + n->h - st->border_w[2];
    int andere = sb_zeigen(n, 1 - achse, mx, my);
    if (achse == 0) {
        g->x = px1 - SB_B; g->y = py0; g->w = SB_B; g->h = (py1 - py0) - (andere ? SB_B : 0);
    } else {
        g->x = px0; g->y = py1 - SB_B; g->h = SB_B; g->w = (px1 - px0) - (andere ? SB_B : 0);
    }
    int len = achse == 0 ? g->h : g->w;
    int pos0 = achse == 0 ? g->y : g->x;
    int sicht = achse == 0 ? (py1 - py0) : (px1 - px0);
    int inh = achse == 0 ? n->scr_h : n->scr_w;
    int max = achse == 0 ? my : mx;
    int stand = achse == 0 ? n->scr_y : n->scr_x;
    g->an = len > 3 * SB_B;
    g->t0 = pos0 + SB_B; g->tl = len - 2 * SB_B; if (g->tl < 0) g->tl = 0;
    g->dl = (inh > 0 && max > 0) ? (int)((long)g->tl * sicht / inh) : g->tl;
    if (g->dl < SB_B) g->dl = SB_B;
    if (g->dl > g->tl) g->dl = g->tl;
    g->d0 = g->t0 + (max > 0 ? (int)((long)(g->tl - g->dl) * stand / max) : 0);
    return 1;
}


static int clip_ein(struct rc* R, struct dom_node* c, struct klemme* sv) {
    struct canvas* cv = &R->cv;
    sv->x0 = cv->cx0; sv->y0 = cv->cy0; sv->x1 = cv->cx1; sv->y1 = cv->cy1; sv->ox = R->ox; sv->oy = R->oy;
    if (R->stk_n < SK_MAX) { R->stk[R->stk_n].n = c; R->stk[R->stk_n].vor = *sv; }
    R->stk_n++;
    const struct style* st = &c->stil;
    int x0 = c->x + st->border_w[3] + R->ox, y0 = c->y + st->border_w[0] + R->oy;
    int x1 = c->x + c->w - st->border_w[1] + R->ox, y1 = c->y + c->h - st->border_w[2] + R->oy;
    if (x0 > cv->cx0) cv->cx0 = x0;
    if (y0 > cv->cy0) cv->cy0 = y0;
    if (x1 < cv->cx1) cv->cx1 = x1;
    if (y1 < cv->cy1) cv->cy1 = y1;
    if (c->scr_flags & 3) { int sx, sy; scroll_stand(c, &sx, &sy); R->ox -= sx; R->oy -= sy; }
    return cv->cx0 < cv->cx1 && cv->cy0 < cv->cy1;
}
static void clip_aus(struct rc* R, const struct klemme* sv) {
    R->cv.cx0 = sv->x0; R->cv.cy0 = sv->y0; R->cv.cx1 = sv->x1; R->cv.cy1 = sv->y1; R->ox = sv->ox; R->oy = sv->oy;
    if (R->stk_n > 0) R->stk_n--;
}

/* Rollbalken (ueberlagert, rechts/unten im Innenrand); sv = Zustand vor dem Eintritt (ohne Bildlauf) */
static void sb_pfeil(struct canvas* cv, int x, int y, int richtung) {
    /* 7x4-Dreieck, Mitte bei (x,y) ; richtung 0 oben, 1 unten, 2 links, 3 rechts */
    for (int i = 0; i < 4; i++) {
        int b = i * 2 + 1;
        if (richtung == 0) gx_rect(cv, x - b / 2, y - 2 + i, x - b / 2 + b, y - 1 + i, 0xFF000000);
        else if (richtung == 1) gx_rect(cv, x - b / 2, y + 1 - i, x - b / 2 + b, y + 2 - i, 0xFF000000);
        else if (richtung == 2) gx_rect(cv, x - 2 + i, y - b / 2, x - 1 + i, y - b / 2 + b, 0xFF000000);
        else gx_rect(cv, x + 1 - i, y - b / 2, x + 2 - i, y - b / 2 + b, 0xFF000000);
    }
}
static void sb_knopf(struct canvas* cv, int x0, int y0, int x1, int y1) {
    gx_rect(cv, x0, y0, x1, y1, 0xFF808080);
    gx_rect(cv, x0, y0, x1 - 1, y1 - 1, 0xFFFFFFFF);
    gx_rect(cv, x0 + 1, y0 + 1, x1 - 1, y1 - 1, 0xFF404040 & 0xFFFFFFFF);
    gx_rect(cv, x0 + 1, y0 + 1, x1 - 2, y1 - 2, 0xFFDFDFDF);
    gx_rect(cv, x0 + 2, y0 + 2, x1 - 2, y1 - 2, 0xFFC0C0C0);
}
static void leisten_malen(struct rc* R, struct dom_node* c, const struct klemme* sv) {
    if (!(c->scr_flags & 3)) return;
    struct canvas* cv = &R->cv;
    int ox = sv->ox, oy = sv->oy;
    int mx, my; scroll_max(c, &mx, &my);
    for (int a = 0; a < 2; a++) {
        struct sb_g g;
        if (!sb_geom(c, a, &g)) continue;
        int x0 = g.x + ox, y0 = g.y + oy, x1 = x0 + g.w, y1 = y0 + g.h;
        gx_rect(cv, x0, y0, x1, y1, 0xFFE8E8E8);
        if (a == 0) {
            sb_knopf(cv, x0, y0, x1, y0 + SB_B);
            sb_knopf(cv, x0, y1 - SB_B, x1, y1);
            sb_pfeil(cv, x0 + SB_B / 2, y0 + SB_B / 2, 0);
            sb_pfeil(cv, x0 + SB_B / 2, y1 - SB_B / 2 - 1, 1);
            if (g.an && my > 0) sb_knopf(cv, x0, g.d0 + oy, x1, g.d0 + oy + g.dl);
        } else {
            sb_knopf(cv, x0, y0, x0 + SB_B, y1);
            sb_knopf(cv, x1 - SB_B, y0, x1, y1);
            sb_pfeil(cv, x0 + SB_B / 2, y0 + SB_B / 2, 2);
            sb_pfeil(cv, x1 - SB_B / 2 - 1, y0 + SB_B / 2, 3);
            if (g.an && mx > 0) sb_knopf(cv, g.d0 + ox, y0, g.d0 + ox + g.dl, y1);
        }
    }
    if ((c->scr_flags & 3) == 3) {   /* Ecke */
        struct sb_g g0, g1;
        if (sb_geom(c, 0, &g0) && sb_geom(c, 1, &g1)) gx_rect(cv, g0.x + ox, g1.y + oy, g0.x + ox + SB_B, g1.y + oy + SB_B, 0xFFC0C0C0);
    }
}


/* ─── Boxen ─── */

static void bild_blit(struct canvas* cv, int dx0, int dy0, int dw, int dh, int kx0, int ky0, int kx1, int ky1,
                      const uint32_t* src, int sw, int sh, const int* r, int rund, int bx, int by, int bw, int bh);

/* ─── CSS-Hintergrundbild (url) ─── */
static int bg_mass(const struct len* l, int basis) { return l->k == LEN_PX ? l->px + (int)((long)basis * l->pct / 1000) : -1; }

/* Bild kachelweise in die Box (x,y,w,h) mit Rundung r; Bezugsbereich = Innenkante des Rahmens */
static void bg_bild_malen(struct rc* R, struct dom_node* n, int x, int y, int w, int h, const int* r, int rund) {
    const struct style* st = &n->stil;
    const struct browser_bild* b = n->bgbild;
    if (!b || !b->px || b->w <= 0 || b->h <= 0 || w <= 0 || h <= 0) return;
    struct canvas* cv = &R->cv;
    int px0 = x + st->border_w[3], py0 = y + st->border_w[0];
    int pw = w - st->border_w[1] - st->border_w[3], ph = h - st->border_w[0] - st->border_w[2];
    if (pw <= 0 || ph <= 0) return;
    int cx0 = px0, cy0 = py0, cx1 = px0 + pw, cy1 = py0 + ph;      /* Zeichenbereich (Box) */
    if (st->bg_fixed && R->vw > 0 && R->vh > 0) { px0 = R->fx; py0 = R->fy; pw = R->vw; ph = R->vh; }   /* background-attachment: fixed -> Bezug ist der Sichtbereich */
    int tw = b->w, th = b->h;
    if (st->bg_size_k == 1 || st->bg_size_k == 2) {
        int breite_begr = (long)pw * b->h < (long)ph * b->w;     /* 1: die Breite ist der engere Wert */
        int cover = st->bg_size_k == 1;
        if (breite_begr != cover) { tw = pw; th = (int)((long)b->h * pw / b->w); } else { th = ph; tw = (int)((long)b->w * ph / b->h); }
    } else if (st->bg_size_k == 3) {
        int a = bg_mass(&st->bg_w, pw), c = bg_mass(&st->bg_h, ph);
        if (a >= 0 && c >= 0) { tw = a; th = c; }
        else if (a >= 0) { tw = a; th = (int)((long)b->h * a / b->w); }
        else if (c >= 0) { th = c; tw = (int)((long)b->w * c / b->h); }
    }
    if (tw < 1) tw = 1;
    if (th < 1) th = 1;
    int ox = px0 + (int)((long)(pw - tw) * st->bg_x.pct / 1000) + st->bg_x.px;
    int oy = py0 + (int)((long)(ph - th) * st->bg_y.pct / 1000) + st->bg_y.px;
    int wx = !(st->bg_norep & 1), wy = !(st->bg_norep & 2);
    /* Kachelstart: so weit zurueck, bis die Kachel den Zeichenbereich nicht mehr verlaesst */
    int sx = ox, sy = oy;
    if (wx && tw > 0) { int d = (px0 - ox) / tw; sx = ox + d * tw; if (sx > px0) sx -= tw; }
    if (wy && th > 0) { int d = (py0 - oy) / th; sy = oy + d * th; if (sy > py0) sy -= th; }
    int ex = wx ? (cx1 > px0 + pw ? cx1 : px0 + pw) : sx + tw, ey = wy ? (cy1 > py0 + ph ? cy1 : py0 + ph) : sy + th;
    int kx0 = cx0, ky0 = cy0, kx1 = cx1, ky1 = cy1;
    if (st->bg_fixed) {   /* Kachelstart relativ zum Zeichenbereich neu bestimmen */
        if (wx && tw > 0) { int d = (cx0 - ox) / tw; sx = ox + d * tw; if (sx > cx0) sx -= tw; ex = cx1; }
        if (wy && th > 0) { int d = (cy0 - oy) / th; sy = oy + d * th; if (sy > cy0) sy -= th; ey = cy1; }
    }
    long kacheln = 0;
    for (int ty = sy; ty < ey; ty += th) {
        for (int tx = sx; tx < ex; tx += tw) {
            if (++kacheln > 6000) return;
            if (tx + tw <= kx0 || tx >= kx1 || ty + th <= ky0 || ty >= ky1) { if (!wx) break; continue; }
            bild_blit(cv, tx, ty, tw, th, kx0, ky0, kx1, ky1, b->px, b->w, b->h, r, rund, x, y, w, h);
            if (!wx) break;
        }
        if (!wy) break;
    }
}


/* backdrop-filter: das, was schon hinter der Box gezeichnet ist, filtern (Unschaerfe, Helligkeit ...) und innerhalb der Box zurueckschreiben */
static void backdrop_malen(struct rc* R, const struct style* st, int x, int y, int w, int h, const int* r, int rund) {
    struct canvas* cv = &R->cv;
    int pad = filter_rand(st->backdrop_filter, st->font_px);
    int bx0 = x > cv->cx0 ? x : cv->cx0, by0 = y > cv->cy0 ? y : cv->cy0, bx1 = x + w < cv->cx1 ? x + w : cv->cx1, by1 = y + h < cv->cy1 ? y + h : cv->cy1;
    if (bx0 >= bx1 || by0 >= by1) return;
    int ex0 = bx0 - pad > 0 ? bx0 - pad : 0, ey0 = by0 - pad > 0 ? by0 - pad : 0, ex1 = bx1 + pad < cv->w ? bx1 + pad : cv->w, ey1 = by1 + pad < cv->h ? by1 + pad : cv->h;
    int sw = ex1 - ex0, sh = ey1 - ey0;
    if ((long)sw * sh > 3000000L || sw <= 0 || sh <= 0) return;
    uint64_t bytes = (uint64_t)sw * (uint64_t)sh * 4, s1 = 0, s2 = 0;
    uint32_t* buf = (uint32_t*)browserbild_puffer(bytes, &s1);
    uint32_t* tmp = (uint32_t*)browserbild_puffer(bytes * 2, &s2);
    if (!buf || !tmp) { if (buf) browserbild_puffer_frei(buf, s1); if (tmp) browserbild_puffer_frei(tmp, s2); return; }
    for (int yy = 0; yy < sh; yy++) for (int xx = 0; xx < sw; xx++) buf[(long)yy * sw + xx] = 0xFF000000u | (cv->px[(long)(ey0 + yy) * cv->w + ex0 + xx] & 0xFFFFFF);
    filter_anwenden(buf, sw, sh, st->backdrop_filter, st->font_px, tmp);
    for (int yy = by0; yy < by1; yy++) for (int xx = bx0; xx < bx1; xx++) {
        int cov = rund ? gx_cov(w, h, r, xx - x, yy - y) : 255;
        if (cov <= 0) continue;
        uint32_t p = buf[(long)(yy - ey0) * sw + (xx - ex0)], a = p >> 24;
        uint32_t cr = (p >> 16) & 255, cg = (p >> 8) & 255, cb = p & 255;
        if (a && a < 255) { cr = cr * 255 / a; cg = cg * 255 / a; cb = cb * 255 / a; if (cr > 255) cr = 255; if (cg > 255) cg = 255; if (cb > 255) cb = 255; }
        uint32_t nv = (cr << 16) | (cg << 8) | cb;
        uint32_t* d = &cv->px[(long)yy * cv->w + xx];
        if (cov >= 255) *d = nv;
        else { uint32_t o = *d; *d = ((((o >> 16) & 255) * (255 - cov) + cr * cov) / 255 << 16) | ((((o >> 8) & 255) * (255 - cov) + cg * cov) / 255 << 8) | (((o & 255) * (255 - cov) + cb * cov) / 255); }
    }
    browserbild_puffer_frei(buf, s1); browserbild_puffer_frei(tmp, s2);
}

/* outline: Ring ausserhalb der Rahmenkante (Abstand outline-offset), folgt den Eckenradien wie in Chromium */
static void umriss_malen(struct canvas* cv, const struct style* st, int x, int y, int w, int h, const int* r, int rund) {
    static struct style o;   /* nur Rahmenart/-farbe werden gelesen */
    int ow = st->outline_auto ? 2 : st->outline_w, d = st->outline_innen ? 0 : st->outline_offset + ow;   /* auto: Fokusring 2 px wie Chromium */
    int X = x - d, Y = y - d, W = w + 2 * d, H = h + 2 * d;
    if (W <= 0 || H <= 0) return;
    o.color = st->color;
    uint32_t oc = st->outline_color;
    if (st->outline_auto && oc == COL_CURRENT) oc = 0xFF101010u;   /* Fokusring dunkel (Chromium) */
    for (int i = 0; i < 4; i++) { o.border_style[i] = st->outline_style; o.border_color[i] = oc; }
    int rr[4] = { 0, 0, 0, 0 };
    if (rund) for (int i = 0; i < 4; i++) rr[i] = r[i] ? r[i] + d : 0;
    int bw[4] = { ow, ow, ow, ow };
    gx_rahmen(cv, &o, X, Y, W, H, rr, bw);
}

/* empty-cells: hide - Zelle ohne sichtbaren Inhalt (nur Leerraum) */
static int zelle_leer(struct dom_node* n) {
    for (struct dom_node* k = n->erstes_kind; k; k = k->naechstes_geschwister) {
        if (k->typ == DOM_ELEMENT) return 0;
        if (k->typ == DOM_TEXT && k->text) for (const char* p = k->text; *p; p++) if (*p != ' ' && *p != '\t' && *p != '\n' && *p != '\r') return 0;
    }
    return 1;
}

/* Bildebenen (Verlauf/url) einer Box zeichnen */
static void bg_ebenen_malen(struct rc* R, struct dom_node* n, int x, int y, int w, int h, const int* r, int rund) {
    const struct style* st = &n->stil;
    struct canvas* cv = &R->cv;
    int url_oben = st->bg_image && ((st->bg_image[0] | 32) == 'u' && (st->bg_image[1] | 32) == 'r' && (st->bg_image[2] | 32) == 'l' && st->bg_image[3] == '(');
    if (st->bg_image && url_oben) gx_verlauf(cv, st, x, y, w, h, r);
    if (st->bg_image && n->bgbild) bg_bild_malen(R, n, x, y, w, h, r, rund);
    if (st->bg_image && !url_oben) gx_verlauf(cv, st, x, y, w, h, r);
}

/* background-blend-mode: Die Ebenen werden je einmal auf Schwarz und auf Weiss gezeichnet; aus beiden Ergebnissen folgen Deckkraft und
 * (vormultiplizierte) Farbe der Ebene, die dann mit blend_misch() auf den schon gezeichneten Hintergrund gemischt wird. */
static void bg_ebenen_gemischt(struct rc* R, struct dom_node* n, int x, int y, int w, int h, const int* r, int rund, int modus) {
    struct canvas* cv = &R->cv;
    int x0 = cv->cx0 > 0 ? cv->cx0 : 0, y0 = cv->cy0 > 0 ? cv->cy0 : 0, x1 = cv->cx1 < cv->w ? cv->cx1 : cv->w, y1 = cv->cy1 < cv->h ? cv->cy1 : cv->h;
    int bw = x1 - x0, bh = y1 - y0;
    if (bw <= 0 || bh <= 0 || (long)bw * bh > 1500000L) { bg_ebenen_malen(R, n, x, y, w, h, r, rund); return; }
    uint64_t g1 = 0, g2 = 0, g3 = 0;
    uint32_t* vor = (uint32_t*)browserbild_puffer((uint64_t)bw * bh * 4, &g1);
    uint32_t* sw = (uint32_t*)browserbild_puffer((uint64_t)bw * bh * 4, &g2);
    if (!vor || !sw) { if (vor) browserbild_puffer_frei(vor, g1); if (sw) browserbild_puffer_frei(sw, g2); bg_ebenen_malen(R, n, x, y, w, h, r, rund); return; }
    (void)g3;
    for (int yy = 0; yy < bh; yy++) memcpy(vor + (long)yy * bw, cv->px + (long)(y0 + yy) * cv->w + x0, (size_t)bw * 4);
    for (int pass = 0; pass < 2; pass++) {
        uint32_t f = pass ? 0xFFFFFFu : 0;
        for (int yy = 0; yy < bh; yy++) for (int xx = 0; xx < bw; xx++) cv->px[(long)(y0 + yy) * cv->w + x0 + xx] = f;
        bg_ebenen_malen(R, n, x, y, w, h, r, rund);
        if (!pass) for (int yy = 0; yy < bh; yy++) memcpy(sw + (long)yy * bw, cv->px + (long)(y0 + yy) * cv->w + x0, (size_t)bw * 4);
    }
    for (int yy = 0; yy < bh; yy++) for (int xx = 0; xx < bw; xx++) {
        uint32_t A = sw[(long)yy * bw + xx] & 0xFFFFFF, B = cv->px[(long)(y0 + yy) * cv->w + x0 + xx] & 0xFFFFFF, V = vor[(long)yy * bw + xx] & 0xFFFFFF;
        int dr = (int)((B >> 16) & 255) - (int)((A >> 16) & 255), dg = (int)((B >> 8) & 255) - (int)((A >> 8) & 255), db = (int)(B & 255) - (int)(A & 255);
        int d = (dr + dg + db) / 3, a = 255 - d;
        uint32_t o;
        if (a <= 0) o = V;
        else { if (a > 255) a = 255; o = blend_misch(modus, V, (uint32_t)a, (A >> 16) & 255, (A >> 8) & 255, A & 255); }
        cv->px[(long)(y0 + yy) * cv->w + x0 + xx] = o;
    }
    browserbild_puffer_frei(vor, g1); browserbild_puffer_frei(sw, g2);
}

static void box_malen_eins(struct rc* R, struct dom_node* n) {
    const struct style* st = &n->stil;
    if (!st->visibility) return;
    if (st->empty_hide && st->display == STYLE_DISPLAY_TABLE_CELL && !(st->collapse & 1) && zelle_leer(n)) return;
    int w = n->w, h = n->h;
    if (w <= 0 || h <= 0) return;
    struct canvas* cv = &R->cv;
    int x = n->x + R->ox, y = n->y + R->oy;
    if (!st->box_shadow && (x >= cv->cx1 || y >= cv->cy1 || x + w <= cv->cx0 || y + h <= cv->cy0)) return;
    int r[4] = { 0, 0, 0, 0 };
    int rund = gx_radien(st, w, h, r);
    if (st->backdrop_filter) backdrop_malen(R, st, x, y, w, h, r, rund);
    if (st->box_shadow) gx_schatten_aussen(cv, st, x, y, w, h, r);
    if (n != R->bg_skip && st->bg_clip != 3) {
        /* background-clip: padding-box/content-box -> Zeichenbereich auf die innere Box begrenzen */
        int k0 = cv->cx0, k1 = cv->cy0, k2 = cv->cx1, k3 = cv->cy1;
        if (st->bg_clip == 1 || st->bg_clip == 2) {
            int l = st->border_w[3], t = st->border_w[0], rr = st->border_w[1], b = st->border_w[2];
            if (st->bg_clip == 2) { l = n->cox; t = n->coy; rr = w - n->cox - n->cw; b = h - n->coy - n->ch; if (rr < 0) rr = 0; if (b < 0) b = 0; }
            if (cv->cx0 < x + l) cv->cx0 = x + l;
            if (cv->cy0 < y + t) cv->cy0 = y + t;
            if (cv->cx1 > x + w - rr) cv->cx1 = x + w - rr;
            if (cv->cy1 > y + h - b) cv->cy1 = y + h - b;
        }
        if (cv->cx0 < cv->cx1 && cv->cy0 < cv->cy1) {
        if (st->bg >> 24) { if (rund) gx_rrect(cv, x, y, w, h, r, st->bg); else gx_rect(cv, x, y, x + w, y + h, st->bg); }
        /* Ebenenreihenfolge: steht url() vor dem Verlauf, liegt das Bild oben */
        if (st->bg_image && st->bg_blend) bg_ebenen_gemischt(R, n, x, y, w, h, r, rund, st->bg_blend);
        else bg_ebenen_malen(R, n, x, y, w, h, r, rund);
        }
        cv->cx0 = k0; cv->cy0 = k1; cv->cx1 = k2; cv->cy1 = k3;
    }
    if (st->box_shadow) gx_schatten_innen(cv, st, x, y, w, h, r);
    int bw[4] = { st->border_w[0], st->border_w[1], st->border_w[2], st->border_w[3] };
    gx_rahmen(cv, st, x, y, w, h, r, bw);
    if (st->outline_w && st->outline_style != BS_NONE) umriss_malen(cv, st, x, y, w, h, r, rund);
    if (n->sp_n > 1 && st->col_rule_style != BS_NONE && st->col_rule_w > 0) {      /* column-rule zwischen den Spalten */
        uint32_t fc = st->col_rule_color == COL_CURRENT ? st->color : st->col_rule_color;
        int x0 = x + n->cox, y0 = y + n->coy, rw = st->col_rule_w;
        for (int i = 1; i < n->sp_n; i++) {
            int xr = x0 + i * (n->sp_w + n->sp_g) - n->sp_g / 2 - rw / 2;
            if (st->col_rule_style == BS_DASHED || st->col_rule_style == BS_DOTTED) {
                int seg = st->col_rule_style == BS_DOTTED ? rw : rw * 3;
                for (int yy = 0; yy < n->ch; yy += seg * 2) gx_rect(cv, xr, y0 + yy, xr + rw, y0 + (yy + seg < n->ch ? yy + seg : n->ch), fc);
            } else gx_rect(cv, xr, y0, xr + rw, y0 + n->ch, fc);
        }
    }
}

/* Block, der ueber Spaltenwechsel reicht: erst die Box der ersten Spalte, dann jede Fortsetzung (obere/untere Rahmenkante nur an den echten Enden) */
static void box_malen(struct rc* R, struct dom_node* n) {
    if (!n->br_n || !n->br) { box_malen_eins(R, n); return; }
    struct style* st = (struct style*)&n->stil;
    int32_t sx = n->x, sy = n->y, sw = n->w, sh = n->h; int sb0 = st->border_w[0], sb2 = st->border_w[2]; int sc = n->sp_n;
    st->border_w[2] = 0; box_malen_eins(R, n); st->border_w[2] = sb2;
    n->sp_n = 0;
    for (int i = 0; i < n->br_n; i++) {
        n->x = n->br[i].x; n->y = n->br[i].y; n->w = n->br[i].w; n->h = n->br[i].h;
        st->border_w[0] = 0; if (i + 1 < n->br_n) st->border_w[2] = 0;
        box_malen_eins(R, n);
        st->border_w[2] = sb2;
    }
    st->border_w[0] = sb0; n->sp_n = (uint8_t)sc;
    n->x = sx; n->y = sy; n->w = sw; n->h = sh;
}

static void ibox_malen(struct rc* R, struct dom_node* n) {
    const struct style* st = &n->stil;
    if (!st->visibility) return;
    struct canvas* cv = &R->cv;
    for (struct ibox* b = n->ibox; b; b = b->naechstes) {
        if (b->w <= 0 || b->h <= 0) continue;
        int x = b->x + R->ox, y = b->y + R->oy;
        if (x >= cv->cx1 || y >= cv->cy1 || x + b->w <= cv->cx0 || y + b->h <= cv->cy0) continue;
        int r[4]; int rund = gx_radien(st, b->w, b->h, r);
        if (!b->erste) { r[0] = 0; r[3] = 0; }
        if (!b->letzte) { r[1] = 0; r[2] = 0; }
        if (st->bg >> 24) { if (rund) gx_rrect(cv, x, y, b->w, b->h, r, st->bg); else gx_rect(cv, x, y, x + b->w, y + b->h, st->bg); }
        if (st->bg_image) gx_verlauf(cv, st, x, y, b->w, b->h, r);
        int bw[4] = { st->border_w[0], b->letzte ? st->border_w[1] : 0, st->border_w[2], b->erste ? st->border_w[3] : 0 };
        gx_rahmen(cv, st, x, y, b->w, b->h, r, bw);
        if (st->outline_w && st->outline_style != BS_NONE) umriss_malen(cv, st, x, y, b->w, b->h, r, rund);
    }
}

/* ─── Text ─── */

/* Blockcontainer, dessen text-overflow: ellipsis fuer diesen Text gilt (nowrap/hidden-Kette), sonst 0 */
static struct dom_node* ellipsis_behaelter(struct dom_node* t) {
    for (struct dom_node* p = lay_flat_eltern(t); p; p = lay_flat_eltern(p)) {
        if (p->typ != DOM_ELEMENT) continue;
        if (p->stil.display == STYLE_DISPLAY_INLINE || p->stil.display == STYLE_DISPLAY_CONTENTS) continue;
        return (p->stil.text_overflow && p->stil.overflow_x != OVF_VISIBLE) ? p : 0;
    }
    return 0;
}

/* Linie der Textdekoration [x0,x1) ab Oberkante y, Dicke th, Art DS_* */
static void deko_linie(struct canvas* cv, int x0, int x1, int y, int th, int art, uint32_t c) {
    if (x1 <= x0 || th <= 0) return;
    switch (art) {
    case DS_DOUBLE: gx_rect(cv, x0, y, x1, y + th, c); gx_rect(cv, x0, y + 2 * th, x1, y + 3 * th, c); break;
    case DS_DOTTED: for (int x = x0; x < x1; x += 2 * th) gx_rect(cv, x, y, x + th < x1 ? x + th : x1, y + th, c); break;
    case DS_DASHED: for (int x = x0; x < x1; x += 5 * th) gx_rect(cv, x, y, x + 3 * th < x1 ? x + 3 * th : x1, y + th, c); break;
    case DS_WAVY: {   /* Dreieckswelle: Hoehe 2*th, Periode 4*th */
        int p = 4 * th; if (p < 4) p = 4;
        for (int x = x0; x < x1; x++) { int ph = (x - x0) % p; int dy = ph < p / 2 ? ph : p - ph; dy = dy * 2 * th / (p / 2 > 0 ? p / 2 : 1); gx_rect(cv, x, y + 2 * th - dy - th / 2, x + 1, y + 2 * th - dy - th / 2 + th, c); }
        break;
    }
    default: gx_rect(cv, x0, y, x1, y + th, c); break;
    }
}

/* text-shadow: "Farbe? x y Unschaerfe? Farbe?", kommagetrennt; die erste Angabe liegt oben */
int css_farbe(const char* s, const char* e, uint32_t* out);
struct tschatten { int x, y, b; uint32_t c; };
static int schatten_lesen(const char* s, int px, uint32_t textfarbe, struct tschatten* o, int max) {
    int n = 0;
    while (*s && n < max) {
        int zahl[3], nz = 0; uint32_t c = textfarbe; int hat_c = 0;
        while (*s && *s != ',') {
            while (*s == ' ' || *s == '\t' || *s == '\n') s++;
            if (!*s || *s == ',') break;
            const char* t = s; int tiefe = 0;
            while (*t && (tiefe || (*t != ' ' && *t != ',' && *t != '\t' && *t != '\n'))) { if (*t == '(') tiefe++; else if (*t == ')') tiefe--; t++; }
            if ((*s >= '0' && *s <= '9') || *s == '-' || *s == '.' || *s == '+') {
                int neg = *s == '-'; const char* q = s + (neg || *s == '+'); long v = 0, f = 0, fd = 1;
                while (q < t && *q >= '0' && *q <= '9') v = v * 10 + (*q++ - '0');
                if (q < t && *q == '.') { q++; while (q < t && *q >= '0' && *q <= '9') { if (fd < 1000) { f = f * 10 + (*q - '0'); fd *= 10; } q++; } }
                long mal = 1000;   /* Tausendstel Pixel */
                if (t - q >= 2 && (q[0] | 32) == 'e' && (q[1] | 32) == 'm') mal = 1000L * px;
                else if (t - q >= 3 && (q[0] | 32) == 'r' && (q[1] | 32) == 'e' && (q[2] | 32) == 'm') mal = 16000;
                long w = (v * mal + f * mal / fd) / 1000; if (neg) w = -w;
                if (nz < 3) zahl[nz++] = (int)w;
            } else { uint32_t cc; if (css_farbe(s, t, &cc)) { c = cc == COL_CURRENT ? textfarbe : cc; hat_c = 1; } }
            s = t;
        }
        if (nz >= 2) { o[n].x = zahl[0]; o[n].y = zahl[1]; o[n].b = nz > 2 ? zahl[2] : 0; o[n].c = c; n++; }
        (void)hat_c;
        if (*s == ',') s++;
    }
    return n;
}

/* ─── CSS Custom Highlight API ─── */
int css_farbe(const char* s, const char* e, uint32_t* out);
#define HL_MAX 1024
static struct hlspan { struct dom_node* n; int von, bis, deko; uint32_t bg, fg; } g_hl[HL_MAX];
static int g_hl_n;
void render_highlight_loeschen(void) { g_hl_n = 0; }
void render_highlight_knoten_frei(struct dom_node* t) { int j = 0; for (int i = 0; i < g_hl_n; i++) if (g_hl[i].n != t) g_hl[j++] = g_hl[i]; g_hl_n = j; }
int render_highlight_add(struct dom_node* t, int von, int bis, const char* bg, const char* fg, int deko) {
    if (!t || bis <= von || g_hl_n >= HL_MAX) return g_hl_n < HL_MAX;
    struct hlspan* s = &g_hl[g_hl_n++]; s->n = t; s->von = von; s->bis = bis; s->deko = deko; s->bg = s->fg = 0;
    uint32_t c;
    if (bg && bg[0] && css_farbe(bg, bg + strlen(bg), &c) > 0) s->bg = c;
    if (fg && fg[0] && css_farbe(fg, fg + strlen(fg), &c) > 0) s->fg = c;
    return 1;
}
/* pass 0: Hintergruende (vor dem Text), pass 1: Vordergrundfarbe und Dekoration (nach dem Text) */
static void hl_malen(struct rc* R, struct dom_node* t, const struct text_fragment* f, int len, int sx, int sy, int px, const struct style* st, int pass, int pre, int bold) {
    struct canvas* cv = &R->cv;
    for (int i = 0; i < g_hl_n; i++) {
        const struct hlspan* s = &g_hl[i]; if (s->n != t) continue;
        int ma = s->von > f->start ? s->von : f->start, mb = s->bis < f->start + len ? s->bis : f->start + len;
        if (mb <= ma) continue;
        int x0 = sx + txt_breite(t->text, f->start, ma - f->start, px, st->mono, TXT_STIL(st), st->letter_spacing, st->text_transform);
        int x1 = sx + txt_breite(t->text, f->start, mb - f->start, px, st->mono, TXT_STIL(st), st->letter_spacing, st->text_transform);
        if (pass == 0) { if (s->bg >> 24) gx_rect(cv, x0, sy, x1, sy + px * 6 / 5, s->bg); }
        else {
            if (s->fg >> 24) (f->rtl ? txt_zeichnen_rtl : txt_zeichnen)(cv, x0, sy, t->text, ma, mb - ma, px, st->mono, bold, st->italic, st->letter_spacing, st->text_transform, pre, s->fg);
            uint32_t dc = (s->fg >> 24) ? s->fg : (st->color == COL_CURRENT ? 0xFF000000u : st->color);
            int th = px >= 28 ? px / 14 : 1, base = sy + TXT_A(st);
            if (s->deko & DEC_UNDERLINE) deko_linie(cv, x0, x1, base + 1 + px / 16, th, 0, dc);
            if (s->deko & DEC_OVERLINE) deko_linie(cv, x0, x1, sy, th, 0, dc);
            if (s->deko & DEC_LINETHROUGH) deko_linie(cv, x0, x1, base - px * 3 / 10, th, 0, dc);
        }
    }
}

static void text_malen(struct rc* R, struct dom_node* t) {
    if (!t->fragmente || !t->text) return;
    const struct style* st = dom_stil(t);
    if (!st->visibility) return;
    uint32_t col = st->color;
    if (col == COL_CURRENT) col = 0xFF000000u;
    int a = (int)(col >> 24);
    if (!a) return;
    struct canvas* cv = &R->cv;
    int px = st->font_px > 0 ? st->font_px : 16;
    int pre = st->white_space == WS_PRE || st->white_space == WS_PRE_WRAP;
    int bold = st->weight >= 600;
    struct dom_node* eb = ellipsis_behaelter(t);
    int rand = 0;
    if (eb) rand = eb->x + eb->cox + eb->cw + R->ox;
    for (struct text_fragment* f = t->fragmente; f; f = f->naechstes) {
        int sx = f->x + R->ox, sy = f->y + R->oy;
        if (sy >= cv->cy1 || sy + px * 3 / 2 + 2 < cv->cy0 || sx >= cv->cx1 || sx + f->w + px < cv->cx0) continue;
        if (a < 255) txt_alpha_setzen(a);
        int len = f->len, mit_punkte = 0;
        if (eb && sx >= rand) { if (a < 255) txt_alpha_setzen(255); continue; }
        if (f->ell_rand) {   /* line-clamp: "..." hinter der letzten sichtbaren Zeile, Text notfalls kuerzen */
            int pw = txt_breite("...", 0, 3, px, st->mono, TXT_STIL(st), st->letter_spacing, 0);
            int lr = f->ell_rand + R->ox;
            mit_punkte = 1;
            if (sx + f->w + pw > lr) {
                int ziel = lr - sx - pw; len = 0;
                while (len < f->len && txt_breite(t->text, f->start, len + 1, px, st->mono, TXT_STIL(st), st->letter_spacing, st->text_transform) <= ziel) len++;
                len = utf8_anfang(t->text, f->start + len) - f->start;      /* nicht mitten in einem Zeichen (UTF-8) */
                while (len > 0 && t->text[f->start + len - 1] == ' ') len--;
            }
        } else if (eb && sx + f->w > rand) {      /* text-overflow: ellipsis - so viele Zeichen, wie samt "..." hineinpassen */
            int pw = txt_breite("...", 0, 3, px, st->mono, TXT_STIL(st), st->letter_spacing, 0);
            int ziel = rand - sx - pw; len = 0;
            while (len < f->len && txt_breite(t->text, f->start, len + 1, px, st->mono, TXT_STIL(st), st->letter_spacing, st->text_transform) <= ziel) len++;
            len = utf8_anfang(t->text, f->start + len) - f->start;
            mit_punkte = 1;
        }
        int ma = 0, mb = 0;
        if (t->sel_bis > t->sel_von && !st->select_none) {   /* Textauswahl: dunkelblau hinterlegt, weisse Schrift */
            ma = t->sel_von > f->start ? t->sel_von : f->start;
            mb = t->sel_bis < f->start + len ? t->sel_bis : f->start + len;
            if (mb > ma) {
                int x0 = sx + txt_breite(t->text, f->start, ma - f->start, px, st->mono, TXT_STIL(st), st->letter_spacing, st->text_transform);
                int x1 = sx + txt_breite(t->text, f->start, mb - f->start, px, st->mono, TXT_STIL(st), st->letter_spacing, st->text_transform);
                if (mb == f->start + f->len && t->sel_bis > f->start + f->len) x1 += px / 3;   /* Zeilenende: Zwischenraum mitmarkieren */
                gx_rect(cv, x0, sy, x1, sy + px * 6 / 5, 0xFF000080u);
            } else ma = mb = 0;
        }
        if (g_hl_n) hl_malen(R, t, f, len, sx, sy, px, st, 0, pre, bold);
        if (st->text_shadow) {
            struct tschatten sh[4]; int ns = schatten_lesen(st->text_shadow, px, col, sh, 4);
            for (int i = ns - 1; i >= 0; i--) {
                uint32_t sc = sh[i].c; int sa = (int)(sc >> 24) * a / 255; if (!sa) continue;
                if (sh[i].b <= 1) { txt_alpha_setzen(sa); (f->rtl ? txt_zeichnen_rtl : txt_zeichnen)(cv, sx + sh[i].x, sy + sh[i].y, t->text, f->start, len, px, st->mono, bold, st->italic, st->letter_spacing, st->text_transform, pre, sc | 0xFF000000u); }
                else {   /* Unschaerfe angenaehert: 3x3 versetzte Abzuege mit geringer Deckkraft */
                    int d = sh[i].b / 2; if (d < 1) d = 1;
                    txt_alpha_setzen(sa / 4 > 0 ? sa / 4 : 1);
                    for (int dy = -1; dy <= 1; dy++) for (int dx = -1; dx <= 1; dx++)
                        (f->rtl ? txt_zeichnen_rtl : txt_zeichnen)(cv, sx + sh[i].x + dx * d, sy + sh[i].y + dy * d, t->text, f->start, len, px, st->mono, bold, st->italic, st->letter_spacing, st->text_transform, pre, sc | 0xFF000000u);
                }
            }
            txt_alpha_setzen(a);
        }
        if (st->decoration & (DEC_UNDERLINE | DEC_OVERLINE)) {
            int th = st->deco_dicke >= 0 ? st->deco_dicke : (px >= 28 ? px / 14 : 1);
            int dw = f->w; if (eb && sx + dw > rand) dw = rand - sx;
            int base = sy + TXT_A(st);
            uint32_t dc = st->deco_farbe ? st->deco_farbe : col;
            int ul = st->underline_off != -32768 ? base + st->underline_off : base + 1 + px / 16;
            if (st->decoration & DEC_UNDERLINE) deko_linie(cv, sx, sx + dw, ul, th, st->deco_stil, dc);
            if (st->decoration & DEC_OVERLINE) deko_linie(cv, sx, sx + dw, sy, th, st->deco_stil, dc);
        }
        (f->rtl ? txt_zeichnen_rtl : txt_zeichnen)(cv, sx, sy, t->text, f->start, len, px, st->mono, bold, st->italic, st->letter_spacing,
                     st->text_transform, pre, col);
        if (mb > ma) {
            int x0 = sx + txt_breite(t->text, f->start, ma - f->start, px, st->mono, TXT_STIL(st), st->letter_spacing, st->text_transform);
            (f->rtl ? txt_zeichnen_rtl : txt_zeichnen)(cv, x0, sy, t->text, ma, mb - ma, px, st->mono, bold, st->italic, st->letter_spacing, st->text_transform, pre, 0xFFFFFFFFu);
        }
        if (g_hl_n) hl_malen(R, t, f, len, sx, sy, px, st, 1, pre, bold);
        if (mit_punkte) {
            int bw = txt_breite(t->text, f->start, len, px, st->mono, TXT_STIL(st), st->letter_spacing, st->text_transform);
            txt_zeichnen(cv, sx + bw, sy, "...", 0, 3, px, st->mono, bold, st->italic, st->letter_spacing, 0, 0, col);
        }
        if (a < 255) txt_alpha_setzen(255);
        if (st->decoration & DEC_LINETHROUGH) {
            int th = st->deco_dicke >= 0 ? st->deco_dicke : (px >= 28 ? px / 14 : 1);
            int dw = f->w; if (eb && sx + dw > rand) dw = rand - sx;
            int base = sy + TXT_A(st);
            uint32_t dc = st->deco_farbe ? st->deco_farbe : col;
            int ul = st->underline_off != -32768 ? base + st->underline_off : base + 1 + px / 16;
            if (st->decoration & DEC_LINETHROUGH) deko_linie(cv, sx, sx + dw, base - px * 3 / 10, th, st->deco_stil, dc);
        }
    }
}

/* ─── Aufzaehlungszeichen ─── */

static int zahl_text(char* out, int wert, int art) {
    int p = 0;
    if (art == LST_DECIMAL || art == LST_DECIMAL_ZERO) {
        char tmp[12]; int n = 0; unsigned v = wert < 0 ? (unsigned)(-wert) : (unsigned)wert;
        do { tmp[n++] = (char)('0' + v % 10); v /= 10; } while (v);
        if (wert < 0) out[p++] = '-';
        if (art == LST_DECIMAL_ZERO && n < 2) out[p++] = '0';
        while (n) out[p++] = tmp[--n];
    } else if (art == LST_LOWER_ALPHA || art == LST_UPPER_ALPHA) {
        char tmp[12]; int n = 0; int v = wert;
        if (v < 1) v = 1;
        while (v > 0 && n < 11) { v--; tmp[n++] = (char)((art == LST_LOWER_ALPHA ? 'a' : 'A') + v % 26); v /= 26; }
        while (n) out[p++] = tmp[--n];
    } else {
        static const int wv[13] = { 1000, 900, 500, 400, 100, 90, 50, 40, 10, 9, 5, 4, 1 };
        static const char* ws[13] = { "m", "cm", "d", "cd", "c", "xc", "l", "xl", "x", "ix", "v", "iv", "i" };
        int v = wert < 1 ? 1 : wert > 3999 ? 3999 : wert;
        for (int i = 0; i < 13; i++) while (v >= wv[i]) {
            v -= wv[i];
            for (const char* q = ws[i]; *q; q++) out[p++] = art == LST_UPPER_ROMAN ? (char)(*q - 32) : *q;
        }
    }
    out[p++] = '.';
    out[p] = 0;
    return p;
}

static int attr_ganz(struct dom_node* n, const char* name, int vorgabe) {
    const char* v = dom_attribut_holen(n, name);
    if (!v) return vorgabe;
    int s = 1, x = 0;
    while (*v == ' ') v++;
    if (*v == '-') { s = -1; v++; }
    if (*v < '0' || *v > '9') return vorgabe;
    while (*v >= '0' && *v <= '9') { x = x * 10 + (*v - '0'); v++; }
    return s * x;
}

static void marker_malen(struct rc* R, struct dom_node* n) {
    const struct style* st = &n->stil;
    if (st->list_type == LST_NONE || !st->visibility) return;
    struct canvas* cv = &R->cv;
    int px = st->font_px > 0 ? st->font_px : 16;
    uint32_t col = st->color;
    int base = n->y + (n->bl >= 0 ? n->bl : n->coy + TXT_A(st)) + R->oy;
    int left = n->x + n->cox + R->ox;
    if (base < cv->cy0 - px * 2 || base > cv->cy1 + px * 2) return;
    if (st->list_type == LST_DISC || st->list_type == LST_CIRCLE) {
        int rad4 = px * 7 / 10; if (rad4 < 6) rad4 = 6;
        int cx4 = (4 * left * 10 - 29 * px) / 10;
        int cy4 = (4 * base * 100 - 144 * px) / 100;
        gx_kreis(cv, cx4, cy4, rad4, st->list_type == LST_CIRCLE ? 4 : 0, col);
    } else if (st->list_type == LST_SQUARE) {
        int s = px * 3 / 10; if (s < 3) s = 3;
        int x1 = left - px * 55 / 100, yc = base - px * 36 / 100;
        gx_rect(cv, x1 - s, yc - s / 2, x1, yc - s / 2 + s, col);
    } else {
        struct dom_node* p = n->eltern;
        int num = 1, rueck = 0, gesamt = 0;
        if (p && p->typ == DOM_ELEMENT) {
            num = attr_ganz(p, "start", 1);
            rueck = dom_attribut_holen(p, "reversed") != 0;
        }
        if (p) {
            if (rueck) {
                for (struct dom_node* c = p->erstes_kind; c; c = c->naechstes_geschwister)
                    if (c->typ == DOM_ELEMENT && c->stil.display == STYLE_DISPLAY_LIST_ITEM) gesamt++;
                if (!dom_attribut_holen(p, "start")) num = gesamt;
            }
            for (struct dom_node* c = p->erstes_kind; c; c = c->naechstes_geschwister) {
                if (c->typ != DOM_ELEMENT || c->stil.display != STYLE_DISPLAY_LIST_ITEM) continue;
                int v = attr_ganz(c, "value", 0x7FFFFFFF);
                if (v != 0x7FFFFFFF) num = v;
                if (c == n) break;
                num += rueck ? -1 : 1;
            }
        }
        char buf[24]; int len = zahl_text(buf, num, st->list_type);
        int bw = txt_breite(buf, 0, len, px, st->mono, TXT_STIL(st), 0, 0);
        int x = left - px / 4 - bw;
        txt_zeichnen(cv, x, base - TXT_A(st), buf, 0, len, px, st->mono, st->weight >= 600, st->italic, 0, 0, 1, col);
    }
}

/* Aufklapp-Dreieck von <summary> */
static void summary_marker(struct rc* R, struct dom_node* n) {
    const struct style* st = &n->stil;
    if (!st->visibility) return;
    int px = st->font_px > 0 ? st->font_px : 16;
    int offen = dom_attribut_holen(n->eltern, "open") != 0;
    int s = px * 55 / 100; if (s < 5) s = 5;
    int x = n->x + n->cox + R->ox - 14, y = n->y + n->coy + R->oy + (style_zeilenhoehe(st) - s) / 2;
    if (offen) {
        for (int j = 0; j < (s + 1) / 2; j++) gx_rect(&R->cv, x + j, y + j + s / 4, x + s - j, y + j + s / 4 + 1, st->color);
    } else {
        for (int j = 0; j < s; j++) { int w = (j < s - 1 - j ? j : s - 1 - j) + 1; gx_rect(&R->cv, x + s / 4, y + j, x + s / 4 + w, y + j + 1, st->color); }
    }
}

/* ─── Bilder ─── */

/* Bilder skalieren: Zeilen auf alle Kerne verteilt (par.h). Jede Zeile schreibt nur ihre eigenen Zielpixel. */
struct blit_job { struct canvas* cv; int dx0, dy0, dw, dh, x0, x1, y0; const uint32_t* src; int sw, sh; const int* r; int rund, bx, by, bw, bh; long stepx, stepy; int gleich; };
static void bild_blit_zeilen(void* ctx, int von, int bis);
static void bild_blit(struct canvas* cv, int dx0, int dy0, int dw, int dh, int kx0, int ky0, int kx1, int ky1,
                      const uint32_t* src, int sw, int sh, const int* r, int rund, int bx, int by, int bw, int bh) {
    if (dw <= 0 || dh <= 0 || sw <= 0 || sh <= 0) return;
    int y0 = imax(imax(dy0, ky0), cv->cy0), y1 = imin(imin(dy0 + dh, ky1), cv->cy1);
    int x0 = imax(imax(dx0, kx0), cv->cx0), x1 = imin(imin(dx0 + dw, kx1), cv->cx1);
    if (x0 >= x1 || y0 >= y1) return;
    struct blit_job j = { cv, dx0, dy0, dw, dh, x0, x1, y0, src, sw, sh, r, rund, bx, by, bw, bh,
                          (long)sw * 65536 / dw, (long)sh * 65536 / dh, dw == sw && dh == sh };
    par_fuer(y1 - y0, 16, (long)(x1 - x0) * (y1 - y0) * (j.gleich ? 1 : 8), bild_blit_zeilen, &j);
}
static void bild_blit_zeilen(void* ctx, int von, int bis) {
    struct blit_job* J = (struct blit_job*)ctx;
    struct canvas* cv = J->cv; int dx0 = J->dx0, dy0 = J->dy0, x0 = J->x0, x1 = J->x1;
    const uint32_t* src = J->src; int sw = J->sw, sh = J->sh; const int* r = J->r; int rund = J->rund, bx = J->bx, by = J->by, bw = J->bw, bh = J->bh;
    long stepx = J->stepx, stepy = J->stepy; int gleich = J->gleich;
    for (int y = J->y0 + von; y < J->y0 + bis; y++) {
        long v = stepy / 2 - 32768 + (long)(y - dy0) * stepy;
        int iy = 0, fy = 0;
        if (v > 0) { iy = (int)(v >> 16); fy = (int)((v >> 8) & 255); }
        if (iy >= sh) { iy = sh - 1; fy = 0; }
        int iy1 = iy + 1 < sh ? iy + 1 : iy;
        const uint32_t* row0 = src + (long)iy * sw;
        const uint32_t* row1 = src + (long)iy1 * sw;
        uint32_t* d = cv->px + (long)y * cv->w;
        for (int x = x0; x < x1; x++) {
            uint32_t c;
            if (gleich) c = row0[x - dx0];
            else {
                long u = stepx / 2 - 32768 + (long)(x - dx0) * stepx;
                int ix = 0, fx = 0;
                if (u > 0) { ix = (int)(u >> 16); fx = (int)((u >> 8) & 255); }
                if (ix >= sw) { ix = sw - 1; fx = 0; }
                int ix1 = ix + 1 < sw ? ix + 1 : ix;
                uint32_t p00 = row0[ix], p10 = row0[ix1], p01 = row1[ix], p11 = row1[ix1];
                uint32_t out = 0;
                for (int k = 16; k >= 0; k -= 8) {
                    int a = (int)((p00 >> k) & 255), b = (int)((p10 >> k) & 255), cc = (int)((p01 >> k) & 255), dd = (int)((p11 >> k) & 255);
                    int top = a * (256 - fx) + b * fx, bot = cc * (256 - fx) + dd * fx;
                    int val = (top * (256 - fy) + bot * fy) >> 16;
                    out |= (uint32_t)val << k;
                }
                c = out;
            }
            if (rund) {
                int cov = gx_cov(bw, bh, r, x - bx, y - by);
                if (cov < 255) { if (cov) cv_misch(cv, x, y, c, cov); continue; }
            }
            d[x] = c & 0xFFFFFF;
        }
    }
}

static void bild_zeichnen_box(struct rc* R, struct dom_node* n, const uint32_t* px, int sw, int sh, int fit) {
    struct canvas* cv = &R->cv;
    int cx = n->x + n->cox + R->ox, cy = n->y + n->coy + R->oy, cw = n->cw, ch = n->ch;
    if (cw <= 0 || ch <= 0) return;
    int dw = cw, dh = ch, dx = cx, dy = cy;
    if (fit != OF_FILL) {
        int skal_min = (long)cw * sh < (long)ch * sw;   /* 1: Breite begrenzt */
        if (fit == OF_SCALE_DOWN) fit = (sw > cw || sh > ch) ? OF_CONTAIN : OF_NONE;
        if (fit == OF_NONE) { dw = sw; dh = sh; }
        else if (fit == OF_CONTAIN) {
            if (skal_min) { dw = cw; dh = (int)((long)sh * cw / sw); } else { dh = ch; dw = (int)((long)sw * ch / sh); }
        } else {   /* cover */
            if (skal_min) { dh = ch; dw = (int)((long)sw * ch / sh); } else { dw = cw; dh = (int)((long)sh * cw / sw); }
        }
        dx = cx + (cw - dw) / 2; dy = cy + (ch - dh) / 2;
    }
    int r[4]; int rund = gx_radien(&n->stil, n->w, n->h, r);
    int bx = n->x + R->ox, by = n->y + R->oy;
    if (rund) {   /* Radien beziehen sich auf die Rahmenbox; das Bild liegt in der Inhaltsbox */
        int bwid[4] = { n->stil.border_w[0], n->stil.border_w[1], n->stil.border_w[2], n->stil.border_w[3] };
        (void)bwid;
        bild_blit(cv, dx, dy, dw, dh, cx, cy, cx + cw, cy + ch, px, sw, sh, r, 1, bx, by, n->w, n->h);
    } else bild_blit(cv, dx, dy, dw, dh, cx, cy, cx + cw, cy + ch, px, sw, sh, r, 0, 0, 0, 0, 0);
}


/* <canvas>: vormultipliziertes ARGB (Flaeche aus canvas.c) mit Alpha auf die Seite mischen, bei anderer Groesse bilinear skaliert */
static void argb_box_malen(struct rc* R, struct dom_node* n, const uint32_t* src, int sw, int sh) {
    if (!src || sw <= 0 || sh <= 0) return;
    struct canvas* cv = &R->cv;
    int dx0 = n->x + n->cox + R->ox, dy0 = n->y + n->coy + R->oy, dw = n->cw, dh = n->ch;
    if (dw <= 0 || dh <= 0) return;
    int y0 = imax(dy0, cv->cy0), y1 = imin(dy0 + dh, cv->cy1), x0 = imax(dx0, cv->cx0), x1 = imin(dx0 + dw, cv->cx1);
    if (x0 >= x1 || y0 >= y1) return;
    int r[4]; int rund = gx_radien(&n->stil, n->w, n->h, r);
    int bx = n->x + R->ox, by = n->y + R->oy;
    long stepx = (long)sw * 65536 / dw, stepy = (long)sh * 65536 / dh;
    int gleich = dw == sw && dh == sh;
    for (int y = y0; y < y1; y++) {
        long v = stepy / 2 - 32768 + (long)(y - dy0) * stepy;
        int iy = 0, fy = 0;
        if (v > 0) { iy = (int)(v >> 16); fy = (int)((v >> 8) & 255); }
        if (iy >= sh) { iy = sh - 1; fy = 0; }
        int iy1 = iy + 1 < sh ? iy + 1 : iy;
        const uint32_t* row0 = src + (long)iy * sw; const uint32_t* row1 = src + (long)iy1 * sw;
        uint32_t* d = cv->px + (long)y * cv->w;
        for (int x = x0; x < x1; x++) {
            uint32_t c;
            if (gleich) c = row0[x - dx0];
            else {
                long u = stepx / 2 - 32768 + (long)(x - dx0) * stepx;
                int ix = 0, fx = 0;
                if (u > 0) { ix = (int)(u >> 16); fx = (int)((u >> 8) & 255); }
                if (ix >= sw) { ix = sw - 1; fx = 0; }
                int ix1 = ix + 1 < sw ? ix + 1 : ix;
                uint32_t p00 = row0[ix], p10 = row0[ix1], p01 = row1[ix], p11 = row1[ix1];
                uint32_t out = 0;
                for (int k = 24; k >= 0; k -= 8) {
                    int a = (int)((p00 >> k) & 255), b = (int)((p10 >> k) & 255), cc = (int)((p01 >> k) & 255), dd = (int)((p11 >> k) & 255);
                    int top = a * (256 - fx) + b * fx, bot = cc * (256 - fx) + dd * fx;
                    out |= (uint32_t)((top * (256 - fy) + bot * fy) >> 16) << k;
                }
                c = out;
            }
            uint32_t sa = c >> 24;
            if (!sa) continue;
            if (rund) {
                int cov = gx_cov(n->w, n->h, r, x - bx, y - by);
                if (cov < 255) { if (!cov) continue; uint32_t k2 = (uint32_t)cov;
                    c = (((c >> 24) * k2 / 255) << 24) | (((c >> 16 & 255) * k2 / 255) << 16) | (((c >> 8 & 255) * k2 / 255) << 8) | ((c & 255) * k2 / 255); sa = c >> 24; if (!sa) continue; }
            }
            if (sa == 255) { d[x] = c & 0xFFFFFF; continue; }
            uint32_t dp = d[x], ia = 255 - sa;
            uint32_t rr = ((c >> 16) & 255) + ((dp >> 16 & 255) * ia + 127) / 255;
            uint32_t gg = ((c >> 8) & 255) + ((dp >> 8 & 255) * ia + 127) / 255;
            uint32_t bb = (c & 255) + ((dp & 255) * ia + 127) / 255;
            if (rr > 255) rr = 255; if (gg > 255) gg = 255; if (bb > 255) bb = 255;
            d[x] = (rr << 16) | (gg << 8) | bb;
        }
    }
}

static void canvas_malen(struct rc* R, struct dom_node* n) { int sw, sh; const uint32_t* src = cv_pixel(n, &sw, &sh); argb_box_malen(R, n, src, sw, sh); }
static void atomar_malen(struct rc* R, struct dom_node* c);
static void svg_malen(struct rc* R, struct dom_node* n) {
    if (n->cw <= 0 || n->ch <= 0 || !n->stil.visibility) return;
    int sw, sh; const uint32_t* src = svg_pixel(n, n->cw, n->ch, n->stil.color, &sw, &sh); argb_box_malen(R, n, src, sw, sh);
    /* <foreignObject>: HTML-Inhalt ueber die Vektorgrafik malen (Layout: layout.c svg_fremdobjekte) */
    struct dom_node* fo[64]; int nf = lay_svg_fremdobjekte(n, fo, 64);
    for (int i = 0; i < nf; i++) { if (!fo[i]->gelegt || fo[i]->stil.display == STYLE_DISPLAY_NONE) continue; R->tiefe++; atomar_malen(R, fo[i]); R->tiefe--; }
}

static void platzhalter_malen(struct rc* R, struct dom_node* n, const char* text, uint32_t fuell, uint32_t rahmen) {
    struct canvas* cv = &R->cv;
    int cx = n->x + n->cox + R->ox, cy = n->y + n->coy + R->oy, cw = n->cw, ch = n->ch;
    if (cw <= 0 || ch <= 0) return;
    if (fuell >> 24) gx_rect(cv, cx, cy, cx + cw, cy + ch, fuell);
    if (rahmen >> 24) {
        gx_rect(cv, cx, cy, cx + cw, cy + 1, rahmen);
        gx_rect(cv, cx, cy + ch - 1, cx + cw, cy + ch, rahmen);
        gx_rect(cv, cx, cy + 1, cx + 1, cy + ch - 1, rahmen);
        gx_rect(cv, cx + cw - 1, cy + 1, cx + cw, cy + ch - 1, rahmen);
    }
    if (text && text[0] && ch >= 16 && cw >= 24) {
        int len = (int)strlen(text);
        int px = 12;
        while (len > 0 && txt_breite(text, 0, len, px, 0, 0, 0, 0) > cw - 8) len--;
        if (len > 0) txt_zeichnen(cv, cx + 4, cy + (ch - px) / 2, text, 0, len, px, 0, 0, 0, 0, 0, 0, 0xFF707070u);
    }
}

static void video_malen(struct rc* R, struct dom_node* n) {
    struct canvas* cv = &R->cv;
    int cx = n->x + n->cox + R->ox, cy = n->y + n->coy + R->oy, cw = n->cw, ch = n->ch;
    if (cw <= 0 || ch <= 0) return;
    int fw = 0, fh = 0;
    const uint32_t* frame = render_video_quelle ? render_video_quelle(n, &fw, &fh) : 0;
    gx_rect(cv, cx, cy, cx + cw, cy + ch, 0xFF000000u);
    if (frame && fw > 0 && fh > 0) {
        int fit = n->stil.object_fit == OF_FILL ? OF_CONTAIN : n->stil.object_fit;
        bild_zeichnen_box(R, n, frame, fw, fh, fit);
        uint32_t pos = 0, dauer = 0; int zu = 0;
        if (render_video_status && render_video_status(n, &pos, &dauer, &zu)) {
            int mx = cx + cw / 2, my = cy + ch / 2;
            if (zu) {   /* angehalten: Pause-Zeichen, zu Ende: Play-Dreieck, jeweils auf halbdunklem Kreis */
                int rr = (ch < cw ? ch : cw) / 7; if (rr < 10) rr = 10;
                for (int dy = -rr; dy <= rr; dy++) {
                    int hw = gx_isqrt((uint32_t)(rr * rr - dy * dy));
                    gx_rect(cv, mx - hw, my + dy, mx + hw, my + dy + 1, 0x99000000u);
                }
                if (zu == 1) {
                    int b = rr / 4 > 2 ? rr / 4 : 2;
                    gx_rect(cv, mx - b * 2, my - rr / 2, mx - b, my + rr / 2, 0xFFFFFFFFu);
                    gx_rect(cv, mx + b, my - rr / 2, mx + b * 2, my + rr / 2, 0xFFFFFFFFu);
                } else {
                    for (int dy = -rr / 2; dy <= rr / 2; dy++) {
                        int ad = dy < 0 ? -dy : dy;
                        gx_rect(cv, mx - rr / 3, my + dy, mx - rr / 3 + (rr / 2 - ad) * 3 / 2, my + dy + 1, 0xFFFFFFFFu);
                    }
                }
            }
            if (dauer > 0 && ch > 24) {   /* Fortschrittsleiste unten */
                int bh = 4, by = cy + ch - bh - 2, bx = cx + 4, bw = cw - 8;
                if (bw > 0) {
                    uint32_t p = pos > dauer ? dauer : pos;
                    int f = (int)((uint64_t)bw * p / dauer);
                    gx_rect(cv, bx, by, bx + bw, by + bh, 0x88000000u);
                    gx_rect(cv, bx, by, bx + f, by + bh, 0xFFE02020u);
                }
            }
        }
        return;
    }
    gx_rect(cv, cx, cy, cx + cw, cy + ch, 0xFF181818u);
    int mx = cx + cw / 2, my = cy + ch / 2, rr = (ch < cw ? ch : cw) / 6;
    if (rr < 8) rr = 8;
    for (int dy = -rr; dy <= rr; dy++) {
        int ad = dy < 0 ? -dy : dy;
        int len = (rr - ad) * 4 / 3;
        gx_rect(cv, mx - rr / 2, my + dy, mx - rr / 2 + len, my + dy + 1, 0xFFF0F0F0u);
    }
}

static void ersatz_malen(struct rc* R, struct dom_node* n) {
    const struct style* st = &n->stil;
    if (!st->visibility || n->cw <= 0 || n->ch <= 0) return;
    const char* t = n->tag;
    if (!strcmp(t, "img")) {
        if (n->bild_status == 3) return;
        if (n->bild && n->bild->px) { bild_zeichnen_box(R, n, n->bild->px, n->bild->w, n->bild->h, st->object_fit); return; }
        if (n->bild_status == 2) {
            const char* alt = dom_attribut_holen(n, "alt");
            platzhalter_malen(R, n, alt, 0xFFFFFFFFu, 0xFFA0A0A0u);
        } else platzhalter_malen(R, n, 0, 0xFFF2F2F2u, 0);
        return;
    }
    if (!strcmp(t, "video")) { video_malen(R, n); return; }
    if (!strcmp(t, "canvas")) { canvas_malen(R, n); return; }
    if (!strcmp(t, "svg")) { svg_malen(R, n); return; }
    if (!strcmp(t, "iframe") || !strcmp(t, "embed") || !strcmp(t, "object")) {
        platzhalter_malen(R, n, "Eingebetteter Inhalt", 0xFFF4F4F4u, 0xFFC0C0C0u);
        return;
    }
    if (!strcmp(t, "audio")) { platzhalter_malen(R, n, "Audio", 0xFFF1F3F4u, 0); return; }
    if (form_ist_steuerelement(n)) {
        form_zeichnen(n, &R->cv, n->x + n->cox + R->ox, n->y + n->coy + R->oy, n->cw, n->ch);
        return;
    }
}

/* ─── Stapelreihenfolge ─── */

struct eintrag { struct dom_node* n; int z; int ord; struct klemme k; };
struct liste { struct eintrag* e; int n, cap; struct klemme basis; };

static void liste_add(struct liste* L, struct rc* R, struct dom_node* n, int z) {
    if (L->n == L->cap) {
        int nc = L->cap ? L->cap * 2 : 16;
        struct eintrag* ne = (struct eintrag*)kmalloc((size_t)nc * sizeof *ne);
        if (!ne) return;
        if (L->e) { memcpy(ne, L->e, (size_t)L->n * sizeof *ne); kfree(L->e); }
        L->e = ne; L->cap = nc;
    }
    L->e[L->n].n = n; L->e[L->n].z = z; L->e[L->n].ord = L->n;
    /* Zustand (Beschnitt, Bildlaufversatz), in dem das Element gezeichnet wird: der des Elternbeschnitts, in dem sein Bezugsblock liegt */
    struct klemme* k = &L->e[L->n].k;
    k->x0 = R->cv.cx0; k->y0 = R->cv.cy0; k->x1 = R->cv.cx1; k->y1 = R->cv.cy1; k->ox = R->ox; k->oy = R->oy;
    int tief = R->stk_n < SK_MAX ? R->stk_n : SK_MAX;
    if (tief > 0) {
        if (n->lflags & LF_FIXED) *k = L->basis;
        else if (n->stil.position == POS_ABSOLUTE) {
            struct dom_node* cb = n->eltern;
            while (cb && !(cb->typ == DOM_ELEMENT && cb->stil.position != POS_STATIC)) cb = cb->eltern;
            int idx = -1;
            if (cb) for (int i = tief - 1; i >= 0 && idx < 0; i--)
                for (struct dom_node* a = cb; a; a = a->eltern) if (a == R->stk[i].n) { idx = i; break; }
            if (idx < 0) *k = R->stk[0].vor;
            else if (idx + 1 < tief) *k = R->stk[idx + 1].vor;
        }
    }
    L->n++;
}

static int ist_stapel(struct dom_node* c) {
    if (c->lflags & LF_STAPEL) return 1;
    if (!c->stil.z_auto && c->eltern && c->eltern->typ == DOM_ELEMENT) {
        int d = c->eltern->stil.display;
        if (d == STYLE_DISPLAY_FLEX || d == STYLE_DISPLAY_INLINE_FLEX || d == STYLE_DISPLAY_GRID || d == STYLE_DISPLAY_INLINE_GRID) return 1;
    }
    return 0;
}

static void kontext_inhalt(struct rc* R, struct dom_node* n);
static void stapel_malen(struct rc* R, struct dom_node* n);
static void stapel_mit_zustand(struct rc* R, const struct klemme* k, struct dom_node* n) {
    struct canvas* cv = &R->cv;
    struct klemme sv = { cv->cx0, cv->cy0, cv->cx1, cv->cy1, R->ox, R->oy };
    cv->cx0 = k->x0; cv->cy0 = k->y0; cv->cx1 = k->x1; cv->cy1 = k->y1; R->ox = k->ox; R->oy = k->oy;
    stapel_malen(R, n);
    cv->cx0 = sv.x0; cv->cy0 = sv.y0; cv->cx1 = sv.x1; cv->cy1 = sv.y1; R->ox = sv.ox; R->oy = sv.oy;
}

static void atomar_malen(struct rc* R, struct dom_node* c) {
    box_malen(R, c);
    if (c->lflags & LF_ERSATZ) { ersatz_malen(R, c); return; }
    if (c->stil.display == STYLE_DISPLAY_LIST_ITEM) marker_malen(R, c);
    struct klemme sv; int sicht = 1;
    if (c->lflags & LF_BESCHNITT) sicht = clip_ein(R, c, &sv);
    if (sicht) kontext_inhalt(R, c);
    if ((c->lflags & LF_BESCHNITT) && sicht) leisten_malen(R, c, &sv);
    if (c->lflags & LF_BESCHNITT) clip_aus(R, &sv);
}

static int p3d_blatt(struct dom_node* c);
static void walk(struct rc* R, struct dom_node* p, int phase, struct liste* L) {
    if (R->tiefe > 400) return;
    R->tiefe++;
    for (struct dom_node* c = lay_kind_erstes(p); c; c = lay_kind_naechstes(c)) {
        if (c->typ == DOM_TEXT) { if (phase == 3) text_malen(R, c); continue; }
        if (c->typ != DOM_ELEMENT) continue;
        const struct style* st = &c->stil;
        if (st->display == STYLE_DISPLAY_NONE) continue;
        if (R->p3d == p && p3d_blatt(c)) continue;      /* preserve-3d: diese Kind-Box wird einzeln im Raum gezeichnet */
        if (st->display == STYLE_DISPLAY_CONTENTS) { walk(R, c, phase, L); continue; }
        if (ist_stapel(c)) {
            if (phase == 0) liste_add(L, R, c, st->z_auto ? 0 : st->z_index);
            continue;
        }
        int flt = st->floating != FLT_NONE;
        if (flt || (c->lflags & LF_ATOM)) {
            if (phase == (flt ? 2 : 3)) atomar_malen(R, c);
            continue;
        }
        if (phase == 0) {
            if (!(c->lflags & LF_ERSATZ)) {
                struct klemme sv; int sicht = 1;
                if (c->lflags & LF_BESCHNITT) sicht = clip_ein(R, c, &sv);
                if (sicht) walk(R, c, 0, L);
                if (c->lflags & LF_BESCHNITT) clip_aus(R, &sv);
            }
            continue;
        }
        if (phase == 1 && !(c->lflags & LF_FLIESSEND)) box_malen(R, c);
        if (phase == 3) {
            if (c->lflags & LF_FLIESSEND) ibox_malen(R, c);
            if (st->display == STYLE_DISPLAY_LIST_ITEM) marker_malen(R, c);
            if (c->eltern && !strcmp(c->tag, "summary") && !strcmp(c->eltern->tag, "details")) summary_marker(R, c);
            if (c->lflags & LF_ERSATZ) ersatz_malen(R, c);
        }
        if (c->lflags & LF_ERSATZ) continue;
        struct klemme sv; int sicht = 1;
        if (c->lflags & LF_BESCHNITT) sicht = clip_ein(R, c, &sv);
        if (sicht) walk(R, c, phase, L);
        if (phase == 3 && sicht && (c->lflags & LF_BESCHNITT)) leisten_malen(R, c, &sv);
        if (c->lflags & LF_BESCHNITT) clip_aus(R, &sv);
    }
    R->tiefe--;
}

static void kontext_inhalt(struct rc* R, struct dom_node* n) {
    if (R->tiefe > 400) return;
    struct liste L; L.e = 0; L.n = L.cap = 0;
    L.basis.x0 = R->cv.cx0; L.basis.y0 = R->cv.cy0; L.basis.x1 = R->cv.cx1; L.basis.y1 = R->cv.cy1; L.basis.ox = R->ox; L.basis.oy = R->oy;
    walk(R, n, 0, &L);
    /* stabil nach z sortieren (Einfuegen: meist schon geordnet) */
    for (int i = 1; i < L.n; i++) {
        struct eintrag t = L.e[i]; int j = i - 1;
        while (j >= 0 && L.e[j].z > t.z) { L.e[j + 1] = L.e[j]; j--; }
        L.e[j + 1] = t;
    }
    int i = 0;
    while (i < L.n && L.e[i].z < 0) { stapel_mit_zustand(R, &L.e[i].k, L.e[i].n); i++; }
    walk(R, n, 1, 0);
    walk(R, n, 2, 0);
    walk(R, n, 3, 0);
    while (i < L.n) { stapel_mit_zustand(R, &L.e[i].k, L.e[i].n); i++; }
    if (L.e) kfree(L.e);
}

/* Umschliessendes Rechteck von Box, Textfragmenten und Nachkommen (Seitenkoordinaten) */
static void ausdehnung(struct dom_node* n, int* x0, int* y0, int* x1, int* y1, int tiefe) {
    if (tiefe > 60) return;
    if (n->typ == DOM_TEXT) {
        int px = dom_stil(n)->font_px; if (px < 1) px = 16;
        int th = g_aus_scroll ? px * 6 / 5 : px * 3 / 2;
        for (struct text_fragment* f = n->fragmente; f; f = f->naechstes) {
            if (f->x < *x0) *x0 = f->x;
            if (f->y < *y0) *y0 = f->y;
            if (f->x + f->w > *x1) *x1 = f->x + f->w;
            if (f->y + th > *y1) *y1 = f->y + th;
        }
        return;
    }
    if (n->typ != DOM_ELEMENT) return;
    if (n->stil.display == STYLE_DISPLAY_NONE) return;
    if (n->stil.display != STYLE_DISPLAY_CONTENTS && n->w > 0 && n->h > 0) {
        if (n->x < *x0) *x0 = n->x;
        if (n->y < *y0) *y0 = n->y;
        if (n->x + n->w > *x1) *x1 = n->x + n->w;
        if (n->y + n->h > *y1) *y1 = n->y + n->h;
    }
    if (n->stil.box_shadow && !g_aus_scroll) {   /* grob: Schatten ragt hoechstens 60 Pixel hinaus */
        if (n->x - 60 < *x0) *x0 = n->x - 60;
        if (n->y - 60 < *y0) *y0 = n->y - 60;
        if (n->x + n->w + 60 > *x1) *x1 = n->x + n->w + 60;
        if (n->y + n->h + 60 > *y1) *y1 = n->y + n->h + 60;
    }
    if (n->lflags & LF_ERSATZ) return;
    for (struct dom_node* c = lay_kind_erstes(n); c; c = lay_kind_naechstes(c)) {
        if (c->typ == DOM_ELEMENT && (c->lflags & LF_FIXED)) continue;
        if (g_aus_scroll && c->typ == DOM_ELEMENT && (c->lflags & LF_BESCHNITT)) {   /* eigener Beschnitt: nur die Box zaehlt */
            if (c->stil.display != STYLE_DISPLAY_NONE && c->w > 0 && c->h > 0) {
                if (c->x + c->w > *x1) *x1 = c->x + c->w;
                if (c->y + c->h > *y1) *y1 = c->y + c->h;
            }
            continue;
        }
        ausdehnung(c, x0, y0, x1, y1, tiefe + 1);
    }
}


/* ─── position:sticky ───
 * Das Element bleibt im Fluss; beim Zeichnen wird es gegen den sichtbaren Bereich (Fenster) verschoben, solange es in seinem Elternelement bleibt.
 * ox/oy = Versatz Seite -> Zeichenflaeche am Elternelement (Bildlauf und Verschiebungen der Vorfahren eingerechnet). Hat ein Vorfahre overflow
 * (hier ohne eigenen Bildlauf), haftet nichts. Gilt nur fuer das Fenster als Bildlaufbereich. */
static void sticky_versatz(struct dom_node* n, int ox, int oy, int vw, int vh, int* pdx, int* pdy) {
    *pdx = *pdy = 0;
    const struct style* st = &n->stil;
    if (st->position != POS_STICKY || !n->eltern) return;
    struct dom_node* par = lay_flat_eltern(n);
    while (par && (par->typ != DOM_ELEMENT || par->stil.display == STYLE_DISPLAY_CONTENTS)) par = lay_flat_eltern(par);
    if (!par) return;
    /* Bezugsbereich: naechster Vorfahre mit overflow. Ein Bildlaufbereich ist der Bereich, sonst (overflow:hidden) haftet nichts; ohne Vorfahre das Fenster. */
    int vt = 0, vb = vh, vl = 0, vr = vw;
    for (struct dom_node* a = n->eltern; a; a = a->eltern) {
        if (a->typ != DOM_ELEMENT || !(a->lflags & LF_BESCHNITT)) continue;
        if (!(a->scr_flags & 3)) return;
        int sx, sy; scroll_stand(a, &sx, &sy);
        const struct style* as = &a->stil;
        vt = a->y + as->border_w[0] + oy + sy; vb = a->y + a->h - as->border_w[2] + oy + sy;
        vl = a->x + as->border_w[3] + ox + sx; vr = a->x + a->w - as->border_w[1] + ox + sx;
        if (!(a->scr_flags & 1)) { vt = -0x3FFFFFFF; vb = 0x3FFFFFFF; }
        if (!(a->scr_flags & 2)) { vl = -0x3FFFFFFF; vr = 0x3FFFFFFF; }
        break;
    }
    int pt = par->y + par->coy + oy, pb = pt + par->ch, pl = par->x + par->cox + ox, pr = pl + par->cw;
    int ny = n->y + oy, nx = n->x + ox;
    int hh = vb - vt, ww = vr - vl;
    if (hh > 0x1FFFFFFF || hh < 0) hh = vh;
    if (ww > 0x1FFFFFFF || ww < 0) ww = vw;
    int dx = 0, dy = 0;
    if (lay_definit(&st->inset[0], hh)) {
        int t = vt + lu_px(lay_len(&st->inset[0], hh * LU));
        if (ny < t) { int d = t - ny, mx = pb - (ny + n->h); if (d > mx) d = mx; if (d > 0) dy = d; }
    }
    if (!dy && lay_definit(&st->inset[2], hh)) {
        int lim = vb - lu_px(lay_len(&st->inset[2], hh * LU));
        if (ny + n->h > lim) { int d = lim - (ny + n->h), mn = pt - ny; if (d < mn) d = mn; if (d < 0) dy = d; }
    }
    if (lay_definit(&st->inset[3], ww)) {
        int l = vl + lu_px(lay_len(&st->inset[3], ww * LU));
        if (nx < l) { int d = l - nx, mx = pr - (nx + n->w); if (d > mx) d = mx; if (d > 0) dx = d; }
    }
    if (!dx && lay_definit(&st->inset[1], ww)) {
        int lim = vr - lu_px(lay_len(&st->inset[1], ww * LU));
        if (nx + n->w > lim) { int d = lim - (nx + n->w), mn = pl - nx; if (d < mn) d = mn; if (d < 0) dx = d; }
    }
    *pdx = dx; *pdy = dy;
}

static void stapel_innen(struct rc* R, struct dom_node* n, int op);

/* ─── Transformation und Filter: Teilbaum in einen eigenen Puffer zeichnen (zweimal, auf Weiss und auf Schwarz, daraus ergibt sich die
 * Deckkraft je Pixel), Filter anwenden und mit der Matrix (bilineare Abtastung) in die Zeichenflaeche mischen. ─── */
#define GRUPPE_MAX_PIXEL 6000000L

static int g_blend;     /* mix-blend-mode der gerade zusammengesetzten Gruppe */
struct komp_ctx { int dy0; struct canvas* cv; const uint32_t* src; int sw, sh, sx0, sy0; const struct mat *M, *inv; int bx, by, op, proj, dx0, dx1; };
static void gruppe_komposit_zeilen(void* c_, int y0, int y1) {
    struct komp_ctx* k = (struct komp_ctx*)c_;
    struct canvas* cv = k->cv; const uint32_t* src = k->src; int sw = k->sw, sh = k->sh, sx0 = k->sx0, sy0 = k->sy0;
    const struct mat* M = k->M; const struct mat* inv = k->inv; int bx = k->bx, by = k->by, op = k->op, proj = k->proj, dx0 = k->dx0, dx1 = k->dx1;
    /* achsparallele Abbildung (Drehung um Vielfache von 90 Grad, Spiegelung, Verschiebung): Pixel genau uebernehmen statt bilinear zu mischen */
    #define ACHS(x) ((x) > -8 && (x) < 8 ? 1 : ((x) > FP - 8 && (x) < FP + 8) || ((x) < -FP + 8 && (x) > -FP - 8))
    int achs = M && !proj && ACHS(inv->a) && ACHS(inv->b) && ACHS(inv->c) && ACHS(inv->d) && (inv->a > -8 && inv->a < 8) == (inv->d > -8 && inv->d < 8);
    #undef ACHS
    for (int y = y0; y < y1; y++) {
        uint32_t* d = cv->px + (long)y * cv->w;
        int64_t u = 0, v = 0, du = 0, dv = 0;
        if (M && !proj) {
            int64_t rx = (int64_t)(dx0 - bx) * FP + FP / 2, ry = (int64_t)(y - by) * FP + FP / 2;
            u = ((int64_t)inv->a * rx + (int64_t)inv->c * ry) / FP + inv->e + (int64_t)(bx - sx0) * FP - FP / 2;
            v = ((int64_t)inv->b * rx + (int64_t)inv->d * ry) / FP + inv->f + (int64_t)(by - sy0) * FP - FP / 2;
            du = inv->a; dv = inv->b;
        }
        for (int x = dx0; x < dx1; x++, u += du, v += dv) {
            uint32_t pa, pr, pg, pb;
            if (!M) {
                uint32_t p = src[(long)(y - sy0) * sw + (x - sx0)];
                pa = p >> 24; if (!pa) continue; pr = (p >> 16) & 255; pg = (p >> 8) & 255; pb = p & 255;
            } else {
                if (proj) {
                    int64_t rx = (int64_t)(x - bx) * FP + FP / 2, ry = (int64_t)(y - by) * FP + FP / 2;
                    int64_t w = FP + ((int64_t)inv->g * rx + (int64_t)inv->h * ry) / ((int64_t)1 << TF_GS);
                    if (w <= 16) continue;
                    int64_t nu = ((int64_t)inv->a * rx + (int64_t)inv->c * ry) / FP + inv->e, nv = ((int64_t)inv->b * rx + (int64_t)inv->d * ry) / FP + inv->f;
                    u = nu * FP / w + (int64_t)(bx - sx0) * FP - FP / 2; v = nv * FP / w + (int64_t)(by - sy0) * FP - FP / 2;
                }
                int ix = (int)(u >> 16), iy = (int)(v >> 16); int fx = (int)((u >> 8) & 255), fy = (int)((v >> 8) & 255);
                if (achs) { ix = (int)((u + FP / 2) >> 16); iy = (int)((v + FP / 2) >> 16); fx = fy = 0; }
                uint32_t acc_a = 0, acc_r = 0, acc_g = 0, acc_b = 0;
                for (int k = 0; k < 4; k++) {
                    int tx = ix + (k & 1), ty = iy + (k >> 1);
                    if (tx < 0 || ty < 0 || tx >= sw || ty >= sh) continue;
                    uint32_t wgt = ((k & 1) ? (uint32_t)fx : 256u - (uint32_t)fx) * ((k >> 1) ? (uint32_t)fy : 256u - (uint32_t)fy);
                    uint32_t p = src[(long)ty * sw + tx];
                    acc_a += (p >> 24) * wgt; acc_r += ((p >> 16) & 255) * wgt; acc_g += ((p >> 8) & 255) * wgt; acc_b += (p & 255) * wgt;
                }
                pa = acc_a >> 16; if (!pa) continue; pr = acc_r >> 16; pg = acc_g >> 16; pb = acc_b >> 16;
            }
            if (op < 255) { pa = pa * (uint32_t)op / 255; pr = pr * (uint32_t)op / 255; pg = pg * (uint32_t)op / 255; pb = pb * (uint32_t)op / 255; }
            if (g_blend) { d[x] = blend_misch(g_blend, d[x], pa, pr, pg, pb); continue; }
            uint32_t o = d[x]; uint32_t inva = 255 - pa;
            uint32_t r = pr + ((o >> 16) & 255) * inva / 255, g = pg + ((o >> 8) & 255) * inva / 255, b = pb + (o & 255) * inva / 255;
            if (r > 255) r = 255; if (g > 255) g = 255; if (b > 255) b = 255;
            d[x] = (r << 16) | (g << 8) | b;
        }
    }
}
static void gruppe_komposit_par(void* c_, int von, int bis) { struct komp_ctx* k = (struct komp_ctx*)c_; gruppe_komposit_zeilen(c_, k->dy0 + von, k->dy0 + bis); }
static void gruppe_komposit(struct rc* R, const uint32_t* src, int sw, int sh, int sx0, int sy0, const struct mat* M, const struct mat* inv, int bx, int by, int op) {
    struct canvas* cv = &R->cv;
    int dx0, dy0, dx1, dy1;
    int proj = M && tf_projektiv(M);
    if (!M) { dx0 = sx0; dy0 = sy0; dx1 = sx0 + sw; dy1 = sy0 + sh; }
    else {
        int64_t mnx = 0x3FFFFFFFFFFFLL, mny = mnx, mxx = -mnx, mxy = -mnx;
        for (int i = 0; i < 4; i++) {
            int64_t qx = ((i & 1) ? sx0 + sw : sx0) - bx, qy = ((i & 2) ? sy0 + sh : sy0) - by, ox, oy;
            if (proj) { if (!tf_punkt_w(M, qx * FP, qy * FP, &ox, &oy)) return; }       /* Ecke hinter der Kamera: nichts zeichnen */
            else tf_punkt(M, qx * FP, qy * FP, &ox, &oy);
            if (ox < mnx) mnx = ox; if (ox > mxx) mxx = ox; if (oy < mny) mny = oy; if (oy > mxy) mxy = oy;
        }
        dx0 = bx + (int)(mnx >> 16) - 1; dy0 = by + (int)(mny >> 16) - 1; dx1 = bx + (int)(mxx >> 16) + 2; dy1 = by + (int)(mxy >> 16) + 2;
    }
    if (dx0 < cv->cx0) dx0 = cv->cx0; if (dy0 < cv->cy0) dy0 = cv->cy0; if (dx1 > cv->cx1) dx1 = cv->cx1; if (dy1 > cv->cy1) dy1 = cv->cy1;
    if (dx0 >= dx1 || dy0 >= dy1) return;
    struct komp_ctx kc = { dy0, cv, src, sw, sh, sx0, sy0, M, inv, bx, by, op, proj, dx0, dx1 };
    par_fuer(dy1 - dy0, 8, (long)(dx1 - dx0) * (dy1 - dy0) * (M ? 12 : 3), gruppe_komposit_par, &kc);
}

static struct dom_node* g_p3d_knoten;    /* Knoten, dessen Kind-Boxen gerade einzeln gezeichnet werden */
static void gruppe_malen(struct rc* R, struct dom_node* n, const struct mat* M) {
    const struct style* st = &n->stil; struct canvas* cv = &R->cv;
    int op = st->opacity; if (op == 0) return;
    int ex0 = 0x3FFFFFFF, ey0 = 0x3FFFFFFF, ex1 = -0x3FFFFFFF, ey1 = -0x3FFFFFFF;
    ausdehnung(n, &ex0, &ey0, &ex1, &ey1, 0);
    if (ex0 >= ex1 || ey0 >= ey1) return;
    int pad = st->filter ? filter_rand(st->filter, st->font_px) : 0;
    int gx0 = ex0 + R->ox - pad, gy0 = ey0 + R->oy - pad, gx1 = ex1 + R->ox + pad, gy1 = ey1 + R->oy + pad;
    int bx = n->x + R->ox, by = n->y + R->oy;
    struct mat inv; int sx0, sy0, sx1, sy1;
    if (M && tf_projektiv(M)) {
        if (!tf_invers(M, &inv)) return;
        sx0 = gx0; sy0 = gy0; sx1 = gx1; sy1 = gy1;      /* perspektivisch: ganzer Teilbaum (die Vorlage der Bildschirmecken waere unbeschraenkt) */
    } else if (M) {
        if (!tf_invers(M, &inv)) return;
        int64_t mnx = 0x3FFFFFFFFFFFLL, mny = mnx, mxx = -mnx, mxy = -mnx;
        for (int i = 0; i < 4; i++) {
            int64_t qx = ((i & 1) ? cv->cx1 : cv->cx0) - bx, qy = ((i & 2) ? cv->cy1 : cv->cy0) - by, ox, oy;
            tf_punkt(&inv, qx * FP, qy * FP, &ox, &oy);
            if (ox < mnx) mnx = ox; if (ox > mxx) mxx = ox; if (oy < mny) mny = oy; if (oy > mxy) mxy = oy;
        }
        sx0 = bx + (int)(mnx >> 16) - 2 - pad; sy0 = by + (int)(mny >> 16) - 2 - pad; sx1 = bx + (int)(mxx >> 16) + 3 + pad; sy1 = by + (int)(mxy >> 16) + 3 + pad;
        if (sx0 < gx0) sx0 = gx0; if (sy0 < gy0) sy0 = gy0; if (sx1 > gx1) sx1 = gx1; if (sy1 > gy1) sy1 = gy1;
    } else {
        sx0 = gx0 > cv->cx0 - pad ? gx0 : cv->cx0 - pad; sy0 = gy0 > cv->cy0 - pad ? gy0 : cv->cy0 - pad;
        sx1 = gx1 < cv->cx1 + pad ? gx1 : cv->cx1 + pad; sy1 = gy1 < cv->cy1 + pad ? gy1 : cv->cy1 + pad;
    }
    if (sx0 >= sx1 || sy0 >= sy1) return;
    int sw = sx1 - sx0, sh = sy1 - sy0;
    if ((long)sw * sh > GRUPPE_MAX_PIXEL) { R->tf_skip = n; stapel_malen(R, n); return; }     /* zu gross: ohne Transformation zeichnen */
    uint64_t bytes = (uint64_t)sw * (uint64_t)sh * 4, s1 = 0, s2 = 0, s3 = 0;
    uint32_t* wb = (uint32_t*)browserbild_puffer(bytes, &s1);
    uint32_t* kb = (uint32_t*)browserbild_puffer(bytes, &s2);
    if (!wb || !kb) { if (wb) browserbild_puffer_frei(wb, s1); if (kb) browserbild_puffer_frei(kb, s2); R->tf_skip = n; stapel_malen(R, n); return; }
    long np = (long)sw * sh;
    for (int pass = 0; pass < 2; pass++) {
        uint32_t* buf = pass ? kb : wb;
        for (long i = 0; i < np; i++) buf[i] = pass ? 0x000000 : 0xFFFFFF;
        struct rc R2; memset(&R2, 0, sizeof R2);
        R2.cv.px = buf; R2.cv.w = sw; R2.cv.h = sh; R2.cv.cx0 = 0; R2.cv.cy0 = 0; R2.cv.cx1 = sw; R2.cv.cy1 = sh;
        R2.ox = R->ox - sx0; R2.oy = R->oy - sy0; R2.fx = R->fx - sx0; R2.fy = R->fy - sy0; R2.vw = R->vw; R2.vh = R->vh; R2.tiefe = R->tiefe + 1;
        R2.tf_skip = n; R2.in_gr = 1; R2.p3d = g_p3d_knoten == n ? n : 0;
        stapel_malen(&R2, n);
    }
    for (long i = 0; i < np; i++) {   /* Deckkraft aus dem Unterschied Weiss/Schwarz; Farbe vormultipliziert = Schwarz-Fassung */
        uint32_t W = wb[i], K = kb[i];
        int d = (int)(((W >> 16) & 255) - ((K >> 16) & 255)) + (int)(((W >> 8) & 255) - ((K >> 8) & 255)) + (int)((W & 255) - (K & 255));
        int a = 255 - d / 3; if (a < 0) a = 0; if (a > 255) a = 255;
        wb[i] = ((uint32_t)a << 24) | (K & 0xFFFFFF);
    }
    browserbild_puffer_frei(kb, s2);
    if (st->filter) {
        uint32_t* tmp = (uint32_t*)browserbild_puffer(bytes * 2, &s3);
        if (tmp) { filter_anwenden(wb, sw, sh, st->filter, st->font_px, tmp); browserbild_puffer_frei(tmp, s3); }
    }
    if (st->clip_path) {
        struct clipform* cf = (struct clipform*)kmalloc((size_t)clipform_groesse());
        if (cf) {
            int bd[4] = { st->border_w[0], st->border_w[1], st->border_w[2], st->border_w[3] };
            if (clip_lesen(cf, st->clip_path, n->w, n->h, bd, st->font_px, R->vw, R->vh)) clip_maske(cf, wb, sw, sh, bx - sx0, by - sy0);
            kfree(cf);
        }
    }
    g_blend = (st->blend && !R->in_gr) ? st->blend : 0;
    gruppe_komposit(R, wb, sw, sh, sx0, sy0, M, M ? &inv : 0, bx, by, op);
    g_blend = 0;
    browserbild_puffer_frei(wb, s1);
}

/* ─── 3D: Transformation eines Elements samt perspective des Elternelements; preserve-3d-Ebenen ─── */
static struct dom_node* box_eltern(struct dom_node* n) {
    struct dom_node* p = lay_flat_eltern(n);
    while (p && (p->typ != DOM_ELEMENT || p->stil.display == STYLE_DISPLAY_CONTENTS)) p = lay_flat_eltern(p);
    return p;
}
static int tf_knoten(struct dom_node* n, struct mat* M) {
    const struct style* st = &n->stil;
    if (tf_hat_3d(st)) { struct dom_node* p = box_eltern(n); return tf_stil_eltern(st, p ? &p->stil : 0, n->w, n->h, p ? p->w : 0, p ? p->h : 0, p ? p->x - n->x : 0, p ? p->y - n->y : 0, M); }
    return tf_stil(st, n->w, n->h, M);
}
/* Rueckseite sichtbar? (Ecken abbilden, Umlaufsinn) */
static int rueckseite(const struct mat* M, int w, int h) {
    int64_t x0, y0, x1, y1, x2, y2;
    if (!tf_punkt_w(M, 0, 0, &x0, &y0) || !tf_punkt_w(M, (int64_t)w * FP, 0, &x1, &y1) || !tf_punkt_w(M, 0, (int64_t)h * FP, &x2, &y2)) return 0;
    int64_t c = ((x1 - x0) >> 8) * ((y2 - y0) >> 8) - ((y1 - y0) >> 8) * ((x2 - x0) >> 8);
    return c < 0;
}
static int ebene3d_moeglich(const struct style* st) { return st->preserve3d && !st->filter && !st->clip_path && st->opacity == 255; }
static int p3d_blatt(struct dom_node* c) {
    if (c->typ != DOM_ELEMENT) return 0;
    const struct style* st = &c->stil;
    if (st->display == STYLE_DISPLAY_NONE || st->display == STYLE_DISPLAY_CONTENTS || st->display == STYLE_DISPLAY_INLINE) return 0;
    if (st->position == POS_FIXED || st->position == POS_STICKY || (c->lflags & LF_FIXED)) return 0;
    return c->w > 0 && c->h > 0;
}
#define P3D_MAX 200
struct blatt3 { struct dom_node* n; struct mat4 F; int64_t z; };
/* Sammelt alle Kind-Boxen einer preserve-3d-Ebene mit ihrer Gesamtmatrix (Rahmen -> Bildschirm). p hat die Matrix Fp. */
static void p3d_sammeln(struct dom_node* p, const struct mat4* Fp, struct blatt3* L, int* nl, int tiefe) {
    if (tiefe > 12) return;
    for (struct dom_node* c = lay_kind_erstes(p); c; c = lay_kind_naechstes(c)) {
        if (c->typ == DOM_ELEMENT && c->stil.display == STYLE_DISPLAY_CONTENTS) { p3d_sammeln(c, Fp, L, nl, tiefe + 1); continue; }
        if (!p3d_blatt(c) || *nl >= P3D_MAX) continue;
        struct mat4 T, Lc, Fc;
        tf4_verschiebung(&T, (c->x - p->x) * FP, (c->y - p->y) * FP, 0);
        tf4_mul(&Fc, Fp, &T);
        if (tf4_stil(&c->stil, c->w, c->h, &Lc)) tf4_mul(&Fc, &Fc, &Lc);
        L[*nl].n = c; L[*nl].F = Fc; L[*nl].z = tf4_tiefe(&Fc, (int64_t)c->w * FP / 2, (int64_t)c->h * FP / 2); (*nl)++;
        if (ebene3d_moeglich(&c->stil)) p3d_sammeln(c, &Fc, L, nl, tiefe + 1);
    }
}
/* Wurzelmatrix der Ebene (Rahmen von n -> Bildschirm); bx/by = Bildschirmlage von n, pbx/pby = Bildschirmlage des Eltern */
static void p3d_wurzel(struct dom_node* n, int bx, int by, int ox, int oy, struct mat4* F) {
    struct mat4 L0, P;
    tf4_verschiebung(F, bx * FP, by * FP, 0);
    if (tf4_stil(&n->stil, n->w, n->h, &L0)) tf4_mul(F, F, &L0);
    struct dom_node* p = box_eltern(n);
    if (p && tf4_perspektive(&p->stil, p->w, p->h, p->x + ox, p->y + oy, &P)) tf4_mul(F, &P, F);
}
static int p3d_blatt_ordnen(struct blatt3* L, int n) {      /* Wurzel (0) bleibt vorn in der Liste; Rest stabil nach z aufsteigend */
    for (int i = 2; i < n; i++) { struct blatt3 t = L[i]; int j = i - 1; while (j >= 1 && L[j].z > t.z) { L[j + 1] = L[j]; j--; } L[j + 1] = t; }
    return n;
}
static void ebene3d_malen(struct rc* R, struct dom_node* n) {
    struct blatt3* L = (struct blatt3*)kmalloc(sizeof(struct blatt3) * P3D_MAX);
    if (!L) { R->tf_skip = n; stapel_malen(R, n); return; }
    int bx = n->x + R->ox, by = n->y + R->oy, nl = 0;
    L[0].n = n; p3d_wurzel(n, bx, by, R->ox, R->oy, &L[0].F); L[0].z = 0; nl = 1;
    p3d_sammeln(n, &L[0].F, L, &nl, 0);
    p3d_blatt_ordnen(L, nl);
    for (int i = 0; i < nl; i++) {
        struct dom_node* c = L[i].n;
        int cx = c->x + R->ox, cy = c->y + R->oy;
        struct mat4 T; tf4_verschiebung(&T, -cx * FP, -cy * FP, 0); tf4_mul(&T, &T, &L[i].F);
        struct mat M;
        if (!tf4_zu_mat(&T, &M)) continue;
        if (c->stil.backface_hidden && rueckseite(&M, c->w, c->h)) continue;
        g_p3d_knoten = ebene3d_moeglich(&c->stil) ? c : 0;
        gruppe_malen(R, c, &M);
        g_p3d_knoten = 0;
    }
    kfree(L);
}

static void stapel_malen(struct rc* R, struct dom_node* n) {
    if (R->tiefe > 400) return;
    const struct style* st = &n->stil;
    if (st->display == STYLE_DISPLAY_NONE) return;
    int sox = R->ox, soy = R->oy;
    int als_gruppe = R->tf_skip == n;
    R->tf_skip = 0;
    if (!als_gruppe) {
        if (n->lflags & LF_FIXED) { R->ox = R->fx; R->oy = R->fy; }
        if (st->position == POS_STICKY) { int dx, dy; sticky_versatz(n, R->ox, R->oy, R->vw, R->vh, &dx, &dy); R->ox += dx; R->oy += dy; }
        if (ebene3d_moeglich(st) && R->p3d != n) { ebene3d_malen(R, n); R->ox = sox; R->oy = soy; return; }
        int gr = st->filter || st->clip_path || (st->blend && !R->in_gr);
        if (st->transform || st->tr_translate || st->tr_rotate || st->tr_scale || gr) {
            struct mat M; int hat = tf_knoten(n, &M);
            if (hat && st->backface_hidden && rueckseite(&M, n->w, n->h)) { R->ox = sox; R->oy = soy; return; }
            if (hat && tf_ist_verschiebung(&M) && !gr) { R->ox += (M.e + FP / 2) >> 16; R->oy += (M.f + FP / 2) >> 16; hat = 0; }
            if (hat || gr) { gruppe_malen(R, n, hat ? &M : 0); R->ox = sox; R->oy = soy; return; }
        }
    }
    stapel_innen(R, n, als_gruppe ? 255 : st->opacity);
    R->ox = sox; R->oy = soy;
}

struct mischz_ctx { uint32_t* px; int w; const uint32_t* sicher; int bw, bx0, by0, ws; };
static void mischz_zeilen(void* c_, int von, int bis) {
    struct mischz_ctx* m = (struct mischz_ctx*)c_;
    for (int y = von; y < bis; y++) px_mische_puffer(m->px + (long)(m->by0 + y) * m->w + m->bx0, m->sicher + (long)y * m->bw, m->bw, m->ws);   /* alter Stand mit Gewicht 255-op */
}
static void stapel_innen(struct rc* R, struct dom_node* n, int op) {
    const struct style* st = &n->stil; (void)st;
    int sox = R->ox, soy = R->oy;
    struct canvas* cv = &R->cv;
    uint32_t* sicher = 0; uint64_t sicher_seiten = 0;
    int bx0 = 0, by0 = 0, bx1 = 0, by1 = 0;
    if (op == 0) { R->ox = sox; R->oy = soy; return; }
    if (op < 255) {
        int ex0 = 0x3FFFFFFF, ey0 = 0x3FFFFFFF, ex1 = -0x3FFFFFFF, ey1 = -0x3FFFFFFF;
        ausdehnung(n, &ex0, &ey0, &ex1, &ey1, 0);
        bx0 = imax(ex0 + R->ox, cv->cx0); by0 = imax(ey0 + R->oy, cv->cy0);
        bx1 = imin(ex1 + R->ox, cv->cx1); by1 = imin(ey1 + R->oy, cv->cy1);
        if (bx0 >= bx1 || by0 >= by1) { R->ox = sox; R->oy = soy; return; }
        uint64_t bytes = (uint64_t)(bx1 - bx0) * (uint64_t)(by1 - by0) * 4;
        sicher = (uint32_t*)browserbild_puffer(bytes, &sicher_seiten);
        if (sicher) {
            int bw = bx1 - bx0;
            for (int y = by0; y < by1; y++) memcpy(sicher + (long)(y - by0) * bw, cv->px + (long)y * cv->w + bx0, (size_t)bw * 4);
        }
    }
    R->tiefe++;
    atomar_malen(R, n);
    R->tiefe--;
    if (sicher) {
        struct mischz_ctx mc = { cv->px, cv->w, sicher, bx1 - bx0, bx0, by0, 255 - op };
        par_fuer(by1 - by0, 16, (long)(bx1 - bx0) * (by1 - by0) * 2, mischz_zeilen, &mc);
        browserbild_puffer_frei(sicher, sicher_seiten);
    }
    R->ox = sox; R->oy = soy;
}

/* ─── Einstieg ─── */

static struct dom_node* kind_mit_tag(struct dom_node* p, const char* tag) {
    for (struct dom_node* c = p->erstes_kind; c; c = c->naechstes_geschwister)
        if (c->typ == DOM_ELEMENT && !strcmp(c->tag, tag)) return c;
    return 0;
}

/* Hintergrundbild/-verlauf von html oder body (weitergereicht) fuellt die ganze Zeichenflaeche: Bezugsbereich ist die Box von html,
 * Verlaeufe wiederholen sich ueber die Flaeche (background-repeat), Bilder kacheln durchgehend ab dem Ursprung von html. */
static void wurzel_bild_malen(struct rc* R, struct dom_node* S, struct dom_node* html) {
    const struct style* st = &S->stil; struct canvas* cv = &R->cv;
    int hx = html->x + R->ox, hy = html->y + R->oy, hw = html->w, hh = html->h;
    if (hw < 1) hw = cv->cx1 - hx;
    if (hh < 1) hh = 1;
    if (hw < 1) hw = 1;
    int r[4] = { 0, 0, 0, 0 };
    int url_oben = (st->bg_image[0] | 32) == 'u' && (st->bg_image[1] | 32) == 'r' && (st->bg_image[2] | 32) == 'l' && st->bg_image[3] == '(';
    struct style tmp = *st; memset(tmp.border_w, 0, sizeof tmp.border_w);
    int wx = !(st->bg_norep & 1), wy = !(st->bg_norep & 2);
    for (int pass = 0; pass < 2; pass++) {
        int bild_pass = url_oben ? pass == 1 : pass == 0;     /* Reihenfolge: das Bild liegt oben, wenn url() vorn steht */
        if (bild_pass) {
            if (!S->bgbild) continue;
            int bw = hw, bh = hh;
            if (wx && cv->cx1 - hx > bw) bw = cv->cx1 - hx;
            if (wy && cv->cy1 - hy > bh) bh = cv->cy1 - hy;
            bg_bild_malen(R, S, hx, hy, bw, bh, r, 0);
        } else {
            int tx0 = hx, ty0 = hy;
            if (wx && hx > cv->cx0) tx0 = hx - ((hx - cv->cx0 + hw - 1) / hw) * hw;
            if (wy && hy > cv->cy0) ty0 = hy - ((hy - cv->cy0 + hh - 1) / hh) * hh;
            int n = 0;
            for (int y = ty0; y < cv->cy1; y += hh) {
                for (int x = tx0; x < cv->cx1; x += hw) {
                    if (++n > 400) return;
                    if (x + hw > cv->cx0 && y + hh > cv->cy0) gx_verlauf(cv, &tmp, x, y, hw, hh, r);
                    if (!wx) break;
                }
                if (!wy) break;
            }
        }
    }
}

static void render_in_puffer_impl(struct dom_node* wurzel, uint32_t* px, int32_t bildlauf_x, int32_t bildlauf_y,
                      int32_t sichtbreite, int32_t sichthoehe, int sy0, int sy1, int sx0, int sx1) {
    if (!px || sichtbreite <= 0 || sichthoehe <= 0) return;
    txt_init();
    g_scroll_x = bildlauf_x; g_scroll_y = bildlauf_y;
    struct rc R;
    memset(&R, 0, sizeof R);
    R.cv.px = px; R.cv.w = sichtbreite; R.cv.h = sichthoehe;
    R.cv.cx0 = sx0; R.cv.cy0 = sy0; R.cv.cx1 = sx1; R.cv.cy1 = sy1;       /* Streifen sy0..sy1 (ganze Hoehe, ausser beim Verschieben) */
    R.ox = -bildlauf_x; R.oy = -bildlauf_y; R.vw = sichtbreite; R.vh = sichthoehe;
    g_vw_hit = sichtbreite; g_vh_hit = sichthoehe;
    for (int yy = sy0; yy < sy1; yy++) for (int xx = sx0; xx < sx1; xx++) px[(long)yy * sichtbreite + xx] = 0xFFFFFF;
    if (!wurzel) return;
    struct dom_node* html = wurzel->typ == DOM_ELEMENT ? wurzel : kind_mit_tag(wurzel, "html");
    struct dom_node* body = html ? kind_mit_tag(html, "body") : 0;
    if (html) {
        uint32_t bg = html->stil.bg;
        struct dom_node* quelle = html;
        int bild = html->stil.bg_image != 0;
        if (!(bg >> 24) && !bild && body) { bg = body->stil.bg; quelle = body; bild = body->stil.bg_image != 0; }
        if ((bg >> 24) || bild) {
            if (bg >> 24) gx_rect(&R.cv, 0, 0, sichtbreite, sichthoehe, bg);
            R.bg_skip = quelle;
            if (bild) wurzel_bild_malen(&R, quelle, html);
        }
        stapel_malen(&R, html);
    } else kontext_inhalt(&R, wurzel);
}

struct rp_args { struct dom_node* w; uint32_t* px; int32_t bx, by, sw, sh; int sy0, sy1, sx0, sx1; };
static void* rp_lauf(void* p) { struct rp_args* a = (struct rp_args*)p; render_in_puffer_impl(a->w, a->px, a->bx, a->by, a->sw, a->sh, a->sy0, a->sy1, a->sx0, a->sx1); return 0; }
/* Der Baum kann tief verschachtelt sein: auf dem grossen Layout-Stapel zeichnen, nicht auf dem Task-Stapel */
void render_in_puffer(struct dom_node* wurzel, uint32_t* px, int32_t bildlauf_x, int32_t bildlauf_y,
                      int32_t sichtbreite, int32_t sichthoehe) {
    struct rp_args a = { wurzel, px, bildlauf_x, bildlauf_y, sichtbreite, sichthoehe, 0, sichthoehe, 0, sichtbreite };
    lay_auf_stapel(rp_lauf, &a);
}
static void render_streifen(struct dom_node* wurzel, uint32_t* px, int32_t bx, int32_t by, int32_t sw, int32_t sh, int sy0, int sy1) {
    struct rp_args a = { wurzel, px, bx, by, sw, sh, sy0, sy1, 0, sw };
    lay_auf_stapel(rp_lauf, &a);
}
static void render_rechteck(struct dom_node* wurzel, uint32_t* px, int32_t bx, int32_t by, int32_t sw, int32_t sh, int x0, int y0, int x1, int y1) {
    struct rp_args a = { wurzel, px, bx, by, sw, sh, y0, y1, x0, x1 };
    lay_auf_stapel(rp_lauf, &a);
}

static uint32_t* g_puffer; static uint64_t g_puffer_seiten; static uint64_t g_puffer_bytes;

/* ─── Zeichen-Zwischenspeicher ───
 * Der zuletzt gezeichnete Ausschnitt bleibt im Puffer. Aendert sich seit dem letzten Zeichnen nichts am Inhalt (render_ungueltig() wird
 * von browser.c bei jeder moeglichen Aenderung gerufen), wird nur noch auf den Schirm kopiert. Aendert sich nur der Bildlauf in Y,
 * wird der Puffer verschoben und nur der neu sichtbare Streifen gezeichnet. Nicht bei position:fixed/sticky und backdrop-filter. */
int layout_generation(void);
static uint32_t g_gen = 1;
void render_ungueltig(void) { g_gen++; }
static struct { struct dom_node* w; uint32_t gen; int lgen; int sw, sh, bx, by, ok; uint32_t fest_gen; int fest; } g_rk;
static int g_zeichnungen_voll, g_zeichnungen_streifen, g_zeichnungen_kopie, g_zeichnungen_teil;
static struct { int da; int x0, y0, x1, y1; } g_dr;       /* Schadensbereich in Seitenkoordinaten (Vereinigung) */
void render_statistik(int* voll, int* streifen, int* kopie) { *voll = g_zeichnungen_voll; *streifen = g_zeichnungen_streifen; *kopie = g_zeichnungen_kopie; }
int render_statistik_teil(void) { return g_zeichnungen_teil; }
int render_bereich_holen(int* x0, int* y0, int* x1, int* y1) { if (!g_dr.da) return 0; *x0 = g_dr.x0; *y0 = g_dr.y0; *x1 = g_dr.x1; *y1 = g_dr.y1; return 1; }
void render_ungueltig_bereich(int x0, int y0, int x1, int y1) {
    if (x1 <= x0 || y1 <= y0) return;
    if (!g_dr.da) { g_dr.da = 1; g_dr.x0 = x0; g_dr.y0 = y0; g_dr.x1 = x1; g_dr.y1 = y1; return; }
    if (x0 < g_dr.x0) g_dr.x0 = x0; if (y0 < g_dr.y0) g_dr.y0 = y0; if (x1 > g_dr.x1) g_dr.x1 = x1; if (y1 > g_dr.y1) g_dr.y1 = y1;
}

/* ─── Bereich eines Elements (fuer teilweises Neuzeichnen) ───
 * Vereinigung aus Box (mit Schatten-/Filterrand), Fragmenten und Nachkommen, mit der eigenen Transformation abgebildet. Nicht moeglich (0), wenn das
 * Element oder ein Vorfahr fixiert/klebend ist, ein Vorfahr einen Bildlaufbereich bildet oder transformiert/filtert (dann liegt der Bereich nicht
 * in Seitenkoordinaten bzw. waere unbekannt gross): dann muss das Aufrufer neu ganz zeichnen. */
static int rand_zahlen(const char* s) {       /* groesste Summe der Zahlen je Schatten (ausserhalb von Klammern) */
    int best = 0, sum = 0, d = 0;
    for (; *s; s++) {
        if (*s == '(') d++; else if (*s == ')') { if (d) d--; }
        else if (*s == ',' && !d) { if (sum > best) best = sum; sum = 0; }
        else if (!d && ((*s >= '0' && *s <= '9') || *s == '.')) {
            int v = 0; while (*s >= '0' && *s <= '9') { if (v < 10000) v = v * 10 + (*s - '0'); s++; }
            if (*s == '.') { s++; while (*s >= '0' && *s <= '9') s++; }
            sum += v; s--;
        }
    }
    return sum > best ? sum : best;
}
static int bereich_pad(const struct style* st) {
    int pad = 6;
    if (st->box_shadow) { int z = rand_zahlen(st->box_shadow); pad += (z > 300 ? 300 : z) + 16; }
    if (st->filter) pad += 130;
    return pad;
}
static int bereich_rek(struct dom_node* n, int* x0, int* y0, int* x1, int* y1, int tiefe) {
    *x0 = *y0 = 0x3FFFFFFF; *x1 = *y1 = -0x3FFFFFFF;
    if (tiefe > 80) return 0;
    if (n->typ == DOM_TEXT) {
        int px = dom_stil(n)->font_px > 0 ? dom_stil(n)->font_px : 16;
        for (struct text_fragment* f = n->fragmente; f; f = f->naechstes) {
            if (f->x - 2 < *x0) *x0 = f->x - 2; if (f->y - 2 < *y0) *y0 = f->y - 2;
            if (f->x + f->w + 2 > *x1) *x1 = f->x + f->w + 2; if (f->y + px * 3 / 2 + 2 > *y1) *y1 = f->y + px * 3 / 2 + 2;
        }
        return 1;
    }
    if (n->typ != DOM_ELEMENT) return 1;
    const struct style* st = &n->stil;
    if (st->display == STYLE_DISPLAY_NONE) return 1;
    if (st->position == POS_FIXED || st->position == POS_STICKY || (n->lflags & LF_FIXED)) return 0;
    if (st->bg_fixed && st->bg_image) return 0;   /* background-attachment: fixed: Bild bleibt am Sichtbereich */
    if (st->preserve3d || st->perspective) return 0;
    int pad = bereich_pad(st);
    if ((n->lflags & LF_FLIESSEND) && n->ibox) {
        for (struct ibox* b = n->ibox; b; b = b->naechstes) {
            if (b->x - pad < *x0) *x0 = b->x - pad; if (b->y - pad < *y0) *y0 = b->y - pad;
            if (b->x + b->w + pad > *x1) *x1 = b->x + b->w + pad; if (b->y + b->h + pad > *y1) *y1 = b->y + b->h + pad;
        }
    } else { *x0 = n->x - pad; *y0 = n->y - pad; *x1 = n->x + n->w + pad; *y1 = n->y + n->h + pad; }
    if (!(n->lflags & LF_BESCHNITT) && !(n->scr_flags & 3) && strcmp(n->tag, "svg")) {
        for (struct dom_node* c = lay_kind_erstes(n); c; c = lay_kind_naechstes(c)) {
            int a0, b0, a1, b1;
            if (!bereich_rek(c, &a0, &b0, &a1, &b1, tiefe + 1)) return 0;
            if (a1 <= a0) continue;
            if (a0 < *x0) *x0 = a0; if (b0 < *y0) *y0 = b0; if (a1 > *x1) *x1 = a1; if (b1 > *y1) *y1 = b1;
        }
    }
    if (st->transform || st->tr_translate || st->tr_rotate || st->tr_scale) {
        struct mat M;
        if (tf_knoten(n, &M) && !tf_ist_einheit(&M)) {
            if (tf_projektiv(&M)) return 0;
            int64_t mx0 = 0x3FFFFFFFFFLL, my0 = mx0, mx1 = -mx0, my1 = -mx0;
            for (int i = 0; i < 4; i++) {
                int64_t ox, oy;
                tf_punkt(&M, (int64_t)((i & 1 ? *x1 : *x0) - n->x) * FP, (int64_t)((i & 2 ? *y1 : *y0) - n->y) * FP, &ox, &oy);
                if (ox < mx0) mx0 = ox; if (ox > mx1) mx1 = ox; if (oy < my0) my0 = oy; if (oy > my1) my1 = oy;
            }
            *x0 = n->x + (int)(mx0 >> 16) - 2; *y0 = n->y + (int)(my0 >> 16) - 2; *x1 = n->x + (int)((mx1 + FP - 1) >> 16) + 2; *y1 = n->y + (int)((my1 + FP - 1) >> 16) + 2;
        }
    }
    return 1;
}
int render_knoten_bereich(struct dom_node* n, int* x0, int* y0, int* x1, int* y1) {
    for (struct dom_node* p = lay_flat_eltern(n); p; p = lay_flat_eltern(p)) {
        if (p->typ != DOM_ELEMENT) continue;
        const struct style* st = &p->stil;
        if (st->position == POS_FIXED || st->position == POS_STICKY || (p->lflags & LF_FIXED) || (p->scr_flags & 3)) return 0;
        if (st->transform || st->tr_translate || st->tr_rotate || st->tr_scale || st->filter || st->backdrop_filter || st->perspective || st->preserve3d) return 0;
    }
    int ok = bereich_rek(n, x0, y0, x1, y1, 0);
    return ok && *x1 > *x0;
}

static int hat_ortsfestes_rek(struct dom_node* n, int tiefe) {
    if (tiefe > 200) return 1;
    for (; n; n = n->naechstes_geschwister) {
        if (n->typ == DOM_ELEMENT) {
            const struct style* st = &n->stil;
            if (st->display == STYLE_DISPLAY_NONE) continue;
            if (st->position == POS_FIXED || st->position == POS_STICKY || st->backdrop_filter) return 1;
        }
        if (n->erstes_kind && hat_ortsfestes_rek(n->erstes_kind, tiefe + 1)) return 1;
    }
    return 0;
}
static int hat_ortsfestes(struct dom_node* w) {
    if (g_rk.fest_gen != g_gen || g_rk.w != w) { g_rk.fest = hat_ortsfestes_rek(w, 0); g_rk.fest_gen = g_gen; }
    return g_rk.fest;
}

void render_baum(struct dom_node* wurzel, int32_t fenster_x, int32_t fenster_y,
                 int32_t bildlauf_x, int32_t bildlauf_y, int32_t sichtbreite, int32_t sichthoehe) {
    if (sichtbreite <= 0 || sichthoehe <= 0) return;
    uint64_t bytes = (uint64_t)sichtbreite * (uint64_t)sichthoehe * 4;
    if (!g_puffer || bytes > g_puffer_bytes) {
        if (g_puffer) { browserbild_puffer_frei(g_puffer, g_puffer_seiten); g_puffer = 0; }
        g_puffer = (uint32_t*)browserbild_puffer(bytes, &g_puffer_seiten);
        g_puffer_bytes = g_puffer ? g_puffer_seiten * 4096 : 0;
        g_rk.ok = 0;
        if (!g_puffer) return;
    }
    int fertig = 0;
    if (g_rk.ok && g_rk.w == wurzel && g_rk.gen == g_gen && g_rk.lgen == layout_generation() && g_rk.sw == sichtbreite && g_rk.sh == sichthoehe) {
        if (g_rk.bx == bildlauf_x && g_rk.by == bildlauf_y) {
            fertig = 1;
            if (g_dr.da) {
                int x0 = g_dr.x0 - bildlauf_x, y0 = g_dr.y0 - bildlauf_y, x1 = g_dr.x1 - bildlauf_x, y1 = g_dr.y1 - bildlauf_y;
                if (x0 < 0) x0 = 0; if (y0 < 0) y0 = 0; if (x1 > sichtbreite) x1 = sichtbreite; if (y1 > sichthoehe) y1 = sichthoehe;
                if (x1 > x0 && y1 > y0) { render_rechteck(wurzel, g_puffer, bildlauf_x, bildlauf_y, sichtbreite, sichthoehe, x0, y0, x1, y1); g_zeichnungen_teil++; }
                else g_zeichnungen_kopie++;
            } else g_zeichnungen_kopie++;
        }
        else if (g_rk.bx == bildlauf_x && !g_dr.da && !hat_ortsfestes(wurzel)) {
            int dy = bildlauf_y - g_rk.by;
            if (dy != 0 && dy > -sichthoehe && dy < sichthoehe) {
                uint32_t* p = g_puffer; long zb = sichtbreite;
                int y0, y1;
                if (dy > 0) { memmove(p, p + (long)dy * zb, (size_t)(sichthoehe - dy) * (size_t)zb * 4); y0 = sichthoehe - dy; y1 = sichthoehe; }
                else { memmove(p + (long)(-dy) * zb, p, (size_t)(sichthoehe + dy) * (size_t)zb * 4); y0 = 0; y1 = -dy; }
                render_streifen(wurzel, p, bildlauf_x, bildlauf_y, sichtbreite, sichthoehe, y0, y1);
                fertig = 1; g_zeichnungen_streifen++;
            }
        }
    }
    if (!fertig) { render_in_puffer(wurzel, g_puffer, bildlauf_x, bildlauf_y, sichtbreite, sichthoehe); g_zeichnungen_voll++; }
    g_dr.da = 0;
    g_rk.w = wurzel; g_rk.gen = g_gen; g_rk.lgen = layout_generation(); g_rk.sw = sichtbreite; g_rk.sh = sichthoehe; g_rk.bx = bildlauf_x; g_rk.by = bildlauf_y; g_rk.ok = 1;
    fb_blit_rgb(fenster_x, fenster_y, g_puffer, (uint32_t)sichtbreite, (uint32_t)sichthoehe);
}

/* ─── Treffertests ─── */

static struct dom_node* umschliessender_link(struct dom_node* n) {
    for (struct dom_node* p = n; p; p = lay_flat_eltern(p))
        if (p->typ == DOM_ELEMENT && !strcmp(p->tag, "a") && dom_attribut_holen(p, "href")) return p;
    return 0;
}

static struct dom_node* treffer(struct dom_node* p, int x, int y, int* got, int tiefe);

static int klasse_von(struct dom_node* c) {
    if (!ist_stapel(c)) return 1;
    if (c->stil.z_auto || c->stil.z_index == 0) return 2;
    return c->stil.z_index > 0 ? 3 : 0;
}

static struct dom_node* treffer_knoten_innen(struct dom_node* c, int x, int y, int* got, int tiefe);
static struct dom_node* g_hit_nur_eigen;     /* preserve-3d-Knoten: Kind-Boxen werden einzeln getestet, nicht noch einmal als Nachkommen */
static struct dom_node* treffer_ebene3d(struct dom_node* c, int x, int y, int* got, int tiefe) {
    *got = 0;
    struct blatt3* L = (struct blatt3*)kmalloc(sizeof(struct blatt3) * P3D_MAX);
    if (!L) return 0;
    int nl = 1;
    L[0].n = c; p3d_wurzel(c, c->x, c->y, 0, 0, &L[0].F); L[0].z = 0;
    p3d_sammeln(c, &L[0].F, L, &nl, 0);
    p3d_blatt_ordnen(L, nl);
    struct dom_node* res = 0;
    for (int i = nl - 1; i >= 0 && !*got; i--) {
        struct dom_node* k = L[i].n;
        struct mat4 T; tf4_verschiebung(&T, -k->x * FP, -k->y * FP, 0); tf4_mul(&T, &T, &L[i].F);
        struct mat M, inv;
        if (!tf4_zu_mat(&T, &M) || !tf_invers(&M, &inv)) continue;
        if (k->stil.backface_hidden && rueckseite(&M, k->w, k->h)) continue;
        int64_t lx, ly;
        if (!tf_punkt_w(&inv, (int64_t)(x - k->x) * FP + FP / 2, (int64_t)(y - k->y) * FP + FP / 2, &lx, &ly)) continue;
        int ix = (int)(lx >> 16), iy = (int)(ly >> 16);
        if (ix < 0 || iy < 0 || ix >= k->w || iy >= k->h) continue;
        struct dom_node* sv = g_hit_nur_eigen;
        g_hit_nur_eigen = ebene3d_moeglich(&k->stil) ? k : 0;
        int g = 0; struct dom_node* r = treffer_knoten_innen(k, k->x + ix, k->y + iy, &g, tiefe);
        g_hit_nur_eigen = sv;
        if (g) { *got = 1; res = r; }
    }
    kfree(L);
    return res;
}
static struct dom_node* treffer_knoten(struct dom_node* c, int x, int y, int* got, int tiefe) {
    if (c->typ != DOM_ELEMENT || c->stil.display == STYLE_DISPLAY_NONE) return treffer_knoten_innen(c, x, y, got, tiefe);
    const struct style* st = &c->stil;
    int sox = g_hit_ox, soy = g_hit_oy;
    if (c->lflags & LF_FIXED) { x -= g_scroll_x; y -= g_scroll_y; g_hit_ox = 0; g_hit_oy = 0; }
    if (st->position == POS_STICKY) { int dx, dy; sticky_versatz(c, g_hit_ox, g_hit_oy, g_vw_hit, g_vh_hit, &dx, &dy); x -= dx; y -= dy; g_hit_ox += dx; g_hit_oy += dy; }
    if (ebene3d_moeglich(st) && g_hit_nur_eigen != c) {
        struct dom_node* r = treffer_ebene3d(c, x, y, got, tiefe);
        g_hit_ox = sox; g_hit_oy = soy;
        return r;
    }
    if (st->transform || st->tr_translate || st->tr_rotate || st->tr_scale) {
        struct mat M;
        if (tf_knoten(c, &M)) {
            if (tf_ist_verschiebung(&M)) { int ex = (M.e + FP / 2) >> 16, ey = (M.f + FP / 2) >> 16; x -= ex; y -= ey; g_hit_ox += ex; g_hit_oy += ey; }
            else {
                struct mat inv;
                if (!tf_invers(&M, &inv)) { g_hit_ox = sox; g_hit_oy = soy; *got = 0; return 0; }
                if (st->backface_hidden && rueckseite(&M, c->w, c->h)) { g_hit_ox = sox; g_hit_oy = soy; *got = 0; return 0; }
                int64_t ox, oy;
                if (!tf_punkt_w(&inv, (int64_t)(x - c->x) * FP + FP / 2, (int64_t)(y - c->y) * FP + FP / 2, &ox, &oy)) { g_hit_ox = sox; g_hit_oy = soy; *got = 0; return 0; }
                x = c->x + (int)(ox >> 16); y = c->y + (int)(oy >> 16);
            }
        }
    }
    struct dom_node* r = treffer_knoten_innen(c, x, y, got, tiefe);
    g_hit_ox = sox; g_hit_oy = soy;
    return r;
}
static struct dom_node* treffer_knoten_innen(struct dom_node* c, int x, int y, int* got, int tiefe) {
    *got = 0;
    if (c->typ == DOM_TEXT) {
        if (!c->text) return 0;
        const struct style* st = dom_stil(c);
        if (!st->visibility || st->pointer_none) return 0;
        int px = st->font_px > 0 ? st->font_px : 16;
        for (struct text_fragment* f = c->fragmente; f; f = f->naechstes)
            if (x >= f->x && x < f->x + f->w && y >= f->y && y < f->y + px * 3 / 2) { *got = 1; return umschliessender_link(c); }
        return 0;
    }
    if (c->typ != DOM_ELEMENT) return 0;
    const struct style* st = &c->stil;
    if (st->display == STYLE_DISPLAY_NONE) return 0;
    int in_box = x >= c->x && x < c->x + c->w && y >= c->y && y < c->y + c->h;
    if ((c->lflags & LF_BESCHNITT) && !in_box) return 0;
    if (c->lflags & LF_BESCHNITT) {
        if (x < c->x + st->border_w[3] || x >= c->x + c->w - st->border_w[1] || y < c->y + st->border_w[0] || y >= c->y + c->h - st->border_w[2]) return 0;
    }
    if (!(c->lflags & LF_ERSATZ)) {
        int g = 0, sx = 0, sy = 0;
        int sgx = g_hit_ox, sgy = g_hit_oy;
        if (c->scr_flags & 3) { scroll_stand(c, &sx, &sy); g_hit_ox -= sx; g_hit_oy -= sy; }
        struct dom_node* r = treffer(c, x + sx, y + sy, &g, tiefe + 1);
        g_hit_ox = sgx; g_hit_oy = sgy;
        if (g) { *got = 1; return r; }
    }
    if (st->visibility && !st->pointer_none) {
        if (c->lflags & LF_FLIESSEND) {
            for (struct ibox* b = c->ibox; b; b = b->naechstes)
                if (x >= b->x && x < b->x + b->w && y >= b->y && y < b->y + b->h) { *got = (st->bg >> 24) != 0 || !strcmp(c->tag, "a"); return *got ? umschliessender_link(c) : 0; }
        } else if (in_box) {
            int deckend = (st->bg >> 24) != 0 || st->bg_image || (c->lflags & LF_ERSATZ) || !strcmp(c->tag, "a");
            if (deckend) { *got = 1; return umschliessender_link(c); }
        }
    }
    return 0;
}

static struct dom_node* treffer(struct dom_node* p, int x, int y, int* got, int tiefe) {
    *got = 0;
    if (tiefe > 200) return 0;
    struct dom_node* best = 0; int best_k = -1, best_got = 0;
    for (struct dom_node* c = lay_kind_erstes(p); c; c = lay_kind_naechstes(c)) {
        if (g_hit_nur_eigen == p && p3d_blatt(c)) continue;
        if (c->typ == DOM_ELEMENT && c->stil.display == STYLE_DISPLAY_CONTENTS) {
            int g; struct dom_node* r = treffer(c, x, y, &g, tiefe + 1);
            if (g && 1 >= best_k) { best = r; best_k = 1; best_got = 1; }
            continue;
        }
        int k = c->typ == DOM_ELEMENT ? klasse_von(c) : 1;
        if (k < best_k) continue;
        int g; struct dom_node* r = treffer_knoten(c, x, y, &g, tiefe);
        if (g) { best = r; best_k = k; best_got = 1; }
    }
    *got = best_got;
    return best;
}

struct tf_args { struct dom_node* w; int32_t x, y; };
static void* tf_lauf(void* p) {
    struct tf_args* a = (struct tf_args*)p;
    int g;
    struct dom_node* r = treffer(a->w, a->x, a->y, &g, 0);
    return g ? r : 0;
}
struct dom_node* render_treffer_finden(struct dom_node* wurzel, int32_t x, int32_t y) {
    if (!wurzel) return 0;
    struct tf_args a = { wurzel, x, y };
    g_hit_ox = -g_scroll_x; g_hit_oy = -g_scroll_y;
    return (struct dom_node*)lay_auf_stapel(tf_lauf, &a);
}

struct dom_node* render_video_finden(struct dom_node* wurzel, int32_t x, int32_t y) {
    if (!wurzel || (wurzel->typ == DOM_ELEMENT && wurzel->stil.display == STYLE_DISPLAY_NONE)) return 0;
    if (wurzel->typ == DOM_ELEMENT && !strcmp(wurzel->tag, "video")) {
        if (x >= wurzel->x && x < wurzel->x + wurzel->w && y >= wurzel->y && y < wurzel->y + wurzel->h) return wurzel;
        return 0;
    }
    int sx = 0, sy = 0;
    if (wurzel->typ == DOM_ELEMENT && (wurzel->scr_flags & 3)) {
        if (x < wurzel->x || x >= wurzel->x + wurzel->w || y < wurzel->y || y >= wurzel->y + wurzel->h) return 0;
        scroll_stand(wurzel, &sx, &sy);
    }
    for (struct dom_node* k = lay_flat_erstes(wurzel); k; k = lay_flat_naechstes(k)) {
        struct dom_node* t = render_video_finden(k, x + sx, y + sy);
        if (t) return t;
    }
    return 0;
}

struct dom_node* render_zusammenfassung_finden(struct dom_node* wurzel, int32_t x, int32_t y) {
    if (!wurzel || (wurzel->typ == DOM_ELEMENT && wurzel->stil.display == STYLE_DISPLAY_NONE)) return 0;
    if (wurzel->typ == DOM_ELEMENT && !strcmp(wurzel->tag, "summary") && wurzel->eltern && !strcmp(wurzel->eltern->tag, "details") &&
        x >= wurzel->x && x < wurzel->x + wurzel->w && y >= wurzel->y && y < wurzel->y + wurzel->h) return wurzel;
    int sx = 0, sy = 0;
    if (wurzel->typ == DOM_ELEMENT && (wurzel->scr_flags & 3)) {
        if (x < wurzel->x || x >= wurzel->x + wurzel->w || y < wurzel->y || y >= wurzel->y + wurzel->h) return 0;
        scroll_stand(wurzel, &sx, &sy);
    }
    for (struct dom_node* k = lay_flat_erstes(wurzel); k; k = lay_flat_naechstes(k)) {
        struct dom_node* t = render_zusammenfassung_finden(k, x + sx, y + sy);
        if (t) return t;
    }
    return 0;
}


/* ─── Bildlaufbereiche: Suche, Rollbalken-Treffer, Mausrad, Ziehen ─── */
struct sp_e { struct dom_node* n; int fx, fy; };   /* fx/fy: Punkt im Rahmen des Bereichs (Bildlauf der aeusseren eingerechnet) */
#define SP_MAX 16
static struct sp_e sp_cur[SP_MAX], sp_best[SP_MAX];
static int sp_cur_n, sp_best_n;

static void sp_suche(struct dom_node* p, int x, int y, int tiefe) {
    if (tiefe > 120) return;
    for (struct dom_node* c = lay_kind_erstes(p); c; c = lay_kind_naechstes(c)) {
        if (c->typ != DOM_ELEMENT || c->stil.display == STYLE_DISPLAY_NONE || (c->lflags & (LF_FIXED | LF_ERSATZ))) continue;
        int innen = x >= c->x && x < c->x + c->w && y >= c->y && y < c->y + c->h;
        if ((c->lflags & LF_BESCHNITT) && !innen) continue;
        if (render_ist_scroller(c) && innen && sp_cur_n < SP_MAX) {
            int sx, sy; scroll_stand(c, &sx, &sy);
            sp_cur[sp_cur_n].n = c; sp_cur[sp_cur_n].fx = x; sp_cur[sp_cur_n].fy = y; sp_cur_n++;
            if (sp_cur_n >= sp_best_n) { memcpy(sp_best, sp_cur, sizeof(struct sp_e) * (size_t)sp_cur_n); sp_best_n = sp_cur_n; }
            sp_suche(c, x + sx, y + sy, tiefe + 1);
            sp_cur_n--;
        } else sp_suche(c, x, y, tiefe + 1);
    }
}
struct sp_args { struct dom_node* w; int x, y; };
static void* sp_lauf(void* a) {
    struct sp_args* A = (struct sp_args*)a;
    sp_cur_n = sp_best_n = 0;
    sp_suche(A->w, A->x, A->y, 0);
    return 0;
}
static int sp_finden(struct dom_node* wurzel, int x, int y) {
    if (!wurzel) return 0;
    struct sp_args a = { wurzel, x, y };
    lay_auf_stapel(sp_lauf, &a);
    return sp_best_n;
}

struct dom_node* render_scroller_an(struct dom_node* wurzel, int x, int y) {
    int n = sp_finden(wurzel, x, y);
    return n ? sp_best[n - 1].n : 0;
}

/* Rollbalken unter dem Punkt? teil: 1 Pfeil zurueck, 2 Seite zurueck, 3 Griff, 4 Seite vor, 5 Pfeil vor */
int render_scroll_leiste(struct dom_node* wurzel, int x, int y, struct dom_node** pn, int* pachse, int* pteil) {
    int n = sp_finden(wurzel, x, y);
    for (int i = n - 1; i >= 0; i--) {
        struct dom_node* c = sp_best[i].n; int fx = sp_best[i].fx, fy = sp_best[i].fy;
        for (int a = 0; a < 2; a++) {
            struct sb_g g;
            if (!sb_geom(c, a, &g)) continue;
            if (fx < g.x || fx >= g.x + g.w || fy < g.y || fy >= g.y + g.h) continue;
            int p = a == 0 ? fy : fx, teil;
            int mx, my; scroll_max(c, &mx, &my);
            int max = a == 0 ? my : mx;
            if (p < g.t0) teil = 1;
            else if (p >= g.t0 + g.tl) teil = 5;
            else if (!g.an || max <= 0) teil = 0;
            else if (p < g.d0) teil = 2;
            else if (p >= g.d0 + g.dl) teil = 4;
            else teil = 3;
            *pn = c; *pachse = a; *pteil = teil;
            return teil != 0;
        }
    }
    return 0;
}

static struct dom_node* g_scroll_geaendert;
static int scroll_setzen(struct dom_node* c, int achse, int wert) {
    int mx, my; scroll_max(c, &mx, &my);
    int max = achse == 0 ? my : mx;
    if (wert > max) wert = max;
    if (wert < 0) wert = 0;
    int* z = achse == 0 ? &c->scr_y : &c->scr_x;
    if (*z == wert) return 0;
    *z = wert; g_scroll_geaendert = c; return 1;
}
int render_scroll_schritt(struct dom_node* c, int achse, int delta) {
    int sx, sy; scroll_stand(c, &sx, &sy);
    return scroll_setzen(c, achse, (achse == 0 ? sy : sx) + delta);
}
/* Seite weiter/zurueck (richtung -1/+1) */
int render_scroll_seite(struct dom_node* c, int achse, int richtung) {
    const struct style* st = &c->stil;
    int sicht = achse == 0 ? c->h - st->border_w[0] - st->border_w[2] : c->w - st->border_w[1] - st->border_w[3];
    return render_scroll_schritt(c, achse, richtung * (sicht > 20 ? sicht - 16 : sicht));
}
/* Griff ziehen: start = Stand beim Anfassen, dpx = Mausweg seitdem */
int render_scroll_ziehen(struct dom_node* c, int achse, int start, int dpx) {
    struct sb_g g;
    if (!sb_geom(c, achse, &g)) return 0;
    int mx, my; scroll_max(c, &mx, &my);
    int max = achse == 0 ? my : mx;
    int frei = g.tl - g.dl;
    if (frei <= 0 || max <= 0) return 0;
    return scroll_setzen(c, achse, start + (int)((long)dpx * max / frei));
}
int render_scroll_stand_achse(struct dom_node* c, int achse) { int sx, sy; scroll_stand(c, &sx, &sy); return achse == 0 ? sy : sx; }

/* Mausrad: tiefster Bereich unter dem Punkt, der in der Richtung noch scrollen kann (dy/dx in Pixeln). 1 = verbraucht. */
int render_scroll_rad(struct dom_node* wurzel, int x, int y, int dx, int dy) {
    int n = sp_finden(wurzel, x, y);
    for (int i = n - 1; i >= 0; i--) {
        struct dom_node* c = sp_best[i].n;
        int mx, my, sx, sy; scroll_max(c, &mx, &my); scroll_stand(c, &sx, &sy);
        if (dy && my > 0 && ((dy > 0 && sy < my) || (dy < 0 && sy > 0))) { scroll_setzen(c, 0, sy + dy); return 1; }
        if (dx && mx > 0 && ((dx > 0 && sx < mx) || (dx < 0 && sx > 0))) { scroll_setzen(c, 1, sx + dx); return 1; }
    }
    return 0;
}

/* ─── Fuer JavaScript: scrollTop & Co., scrollIntoView ─── */
struct dom_node* render_scroll_geaendert(void) { struct dom_node* n = g_scroll_geaendert; g_scroll_geaendert = 0; return n; }
void render_scroll_vergessen(struct dom_node* n) { if (g_scroll_geaendert == n) g_scroll_geaendert = 0; }

/* 1, wenn n ein Bildlaufbereich ist; Stand, Inhaltsgroesse und sichtbare Groesse (Innenrand) */
int render_scroll_masse(struct dom_node* n, int* sx, int* sy, int* sw, int* sh, int* cw, int* ch) {
    if (!render_ist_scroller(n)) return 0;
    scroll_stand(n, sx, sy);
    const struct style* st = &n->stil;
    *cw = n->w - st->border_w[1] - st->border_w[3]; *ch = n->h - st->border_w[0] - st->border_w[2];
    *sw = n->scr_w > *cw ? n->scr_w : *cw; *sh = n->scr_h > *ch ? n->scr_h : *ch;
    return 1;
}
void render_scroll_setzen_xy(struct dom_node* n, int x, int y) {
    if (!render_ist_scroller(n)) return;
    if (n->scr_flags & 2) scroll_setzen(n, 1, x);
    if (n->scr_flags & 1) scroll_setzen(n, 0, y);
}
/* Element in allen Bildlaufbereichen darueber sichtbar machen (von innen nach aussen) */
void render_scroll_sichtbar(struct dom_node* n) {
    if (!n || n->typ != DOM_ELEMENT) return;
    int ax = 0, ay = 0;
    for (struct dom_node* a = lay_flat_eltern(n); a; a = lay_flat_eltern(a)) {
        if (!render_ist_scroller(a)) continue;
        int sx, sy; scroll_stand(a, &sx, &sy);
        const struct style* st = &a->stil;
        int pl = a->x + st->border_w[3], pt = a->y + st->border_w[0];
        int pr = a->x + a->w - st->border_w[1], pb = a->y + a->h - st->border_w[2];
        int l = n->x - ax, t = n->y - ay, r = l + n->w, b = t + n->h;
        if (a->scr_flags & 1) {
            if (t < pt + sy) scroll_setzen(a, 0, t - pt);
            else if (b > pb + sy) scroll_setzen(a, 0, b - pb);
        }
        if (a->scr_flags & 2) {
            if (l < pl + sx) scroll_setzen(a, 1, l - pl);
            else if (r > pr + sx) scroll_setzen(a, 1, r - pr);
        }
        scroll_stand(a, &sx, &sy);
        ax += sx; ay += sy;
    }
}

/* ─── sanftes Scrollen (behavior:smooth / scroll-behavior:smooth) von Elementen ─── */
#define SA_MAX 8
#define SA_DAUER_MS 220
static struct { struct dom_node* n; int sx, sy, tx, ty; unsigned long long t0; int aktiv; } g_sa[SA_MAX];
static struct dom_node* g_sa_ende;
void render_scroll_animieren(struct dom_node* n, int x, int y) {
    if (!render_ist_scroller(n)) return;
    int sx, sy; scroll_stand(n, &sx, &sy);
    int slot = -1;
    for (int i = 0; i < SA_MAX; i++) if (g_sa[i].aktiv && g_sa[i].n == n) { slot = i; break; }
    if (slot < 0) for (int i = 0; i < SA_MAX; i++) if (!g_sa[i].aktiv) { slot = i; break; }
    if (slot < 0) { render_scroll_setzen_xy(n, x, y); return; }
    g_sa[slot].n = n; g_sa[slot].sx = sx; g_sa[slot].sy = sy; g_sa[slot].tx = (n->scr_flags & 2) ? x : sx; g_sa[slot].ty = (n->scr_flags & 1) ? y : sy;
    g_sa[slot].t0 = 0; g_sa[slot].aktiv = 1;
}
/* ms = laufende Zeit; 1, solange noch etwas animiert wird */
int render_scroll_tick(unsigned long long ms) {
    int any = 0;
    for (int i = 0; i < SA_MAX; i++) {
        if (!g_sa[i].aktiv) continue;
        if (!g_sa[i].t0) g_sa[i].t0 = ms ? ms : 1;
        unsigned long long dt = ms - g_sa[i].t0;
        int t = dt >= SA_DAUER_MS ? 1000 : (int)(dt * 1000 / SA_DAUER_MS);
        int e = 1000 - (1000 - t) * (1000 - t) / 1000;      /* ease-out */
        int x = g_sa[i].sx + (int)((long)(g_sa[i].tx - g_sa[i].sx) * e / 1000), y = g_sa[i].sy + (int)((long)(g_sa[i].ty - g_sa[i].sy) * e / 1000);
        render_scroll_setzen_xy(g_sa[i].n, x, y);
        if (t >= 1000) { g_sa[i].aktiv = 0; g_sa_ende = g_sa[i].n; } else any = 1;
    }
    return any;
}
struct dom_node* render_scroll_ende_holen(void) { struct dom_node* n = g_sa_ende; g_sa_ende = 0; return n; }
void render_scroll_anim_verwerfen(void) { for (int i = 0; i < SA_MAX; i++) g_sa[i].aktiv = 0; g_sa_ende = 0; }


/* ─── Textauswahl auf der Seite ───
 * Reihenfolge = Dokumentreihenfolge im flachen Baum. Textknoten tragen ihren markierten Bereich (sel_von/sel_bis); text_malen malt ihn.
 * Ehrlich: Texte in eigenen Bildlaufbereichen werden an ihrer Layoutposition gesucht (nicht um den Bildlauf versetzt). */
static struct dom_node* sel_weiter(struct dom_node* n, struct dom_node* wurzel) {
    struct dom_node* k = lay_flat_erstes(n);
    if (k) return k;
    while (n && n != wurzel) {
        struct dom_node* s = lay_flat_naechstes(n);
        if (s) return s;
        n = lay_flat_eltern(n);
    }
    return 0;
}
static int sel_sichtbar(struct dom_node* t) { return t->typ == DOM_TEXT && t->text && t->fragmente && dom_stil(t)->visibility && !dom_stil(t)->select_none; }   /* user-select: none -> nicht markierbar */

int render_text_stelle(struct dom_node* wurzel, int32_t x, int32_t y, struct dom_node** knoten, int* idx) {
    if (!wurzel) return 0;
    struct dom_node* bn = 0; struct text_fragment* bf = 0; long best = 0x7FFFFFFFL;
    for (struct dom_node* n = sel_weiter(wurzel, wurzel); n; n = sel_weiter(n, wurzel)) {
        if (!sel_sichtbar(n)) continue;
        int px = dom_stil(n)->font_px > 0 ? dom_stil(n)->font_px : 16;
        for (struct text_fragment* f = n->fragmente; f; f = f->naechstes) {
            if (f->len <= 0) continue;
            int fh = px * 6 / 5;
            long dy = y < f->y ? f->y - y : (y > f->y + fh ? y - (f->y + fh) : 0);
            long dx = x < f->x ? f->x - x : (x > f->x + f->w ? x - (f->x + f->w) : 0);
            long sc = dy * 4096 + dx;
            if (sc < best) { best = sc; bn = n; bf = f; }
        }
    }
    if (!bn) return 0;
    const struct style* st = dom_stil(bn);
    int px = st->font_px > 0 ? st->font_px : 16;
    int i = 0;
    if (x >= bf->x + bf->w) i = bf->len;
    else if (x > bf->x) {
        int vor = 0;
        for (i = 0; i < bf->len; ) {                 /* zeichenweise (UTF-8) */
            int n = utf8_weiter(bn->text, bf->start + i, bf->start + bf->len) - bf->start;
            if (n <= i) n = i + 1;
            int w = txt_breite(bn->text, bf->start, n, px, st->mono, TXT_STIL(st), st->letter_spacing, st->text_transform);
            if (x < bf->x + (vor + w) / 2) break;
            vor = w; i = n;
        }
        if (i > bf->len) i = bf->len;
    }
    *knoten = bn; *idx = bf->start + i;
    return 1;
}

void render_auswahl_loeschen(struct dom_node* wurzel) {
    if (!wurzel) return;
    for (struct dom_node* n = sel_weiter(wurzel, wurzel); n; n = sel_weiter(n, wurzel))
        if (n->typ == DOM_TEXT) n->sel_von = n->sel_bis = 0;
}

void render_auswahl_setzen(struct dom_node* wurzel, struct dom_node* an, int ai, struct dom_node* fn, int fi) {
    if (!wurzel) return;
    int zustand = 0;   /* 0 vor dem Bereich, 1 darin, 2 danach */
    struct dom_node* erster = 0; int ei = 0; struct dom_node* letzter = 0; int li = 0;
    for (struct dom_node* n = sel_weiter(wurzel, wurzel); n; n = sel_weiter(n, wurzel)) {
        if (n->typ != DOM_TEXT) continue;
        n->sel_von = n->sel_bis = 0;
        if (zustand == 2 || !n->text) continue;
        int len = (int)strlen(n->text);
        int ist_an = (n == an), ist_fn = (n == fn);
        if (zustand == 0) {
            if (ist_an && ist_fn) { int a = ai < fi ? ai : fi, b = ai < fi ? fi : ai; n->sel_von = a; n->sel_bis = b; zustand = 2; continue; }
            if (ist_an || ist_fn) { erster = n; ei = ist_an ? ai : fi; n->sel_von = ei; n->sel_bis = len; zustand = 1; (void)erster; continue; }
        } else {
            if (ist_an || ist_fn) { li = ist_an ? ai : fi; n->sel_von = 0; n->sel_bis = li; zustand = 2; (void)letzter; continue; }
            n->sel_von = 0; n->sel_bis = len;
        }
    }
}

/* ─── Suchen auf der Seite (Strg+F) ───
 * Gross/Klein egal (Latin-1, Lateinisch Erweitert A, Griechisch, Kyrillisch; text.c txt_klein), Leerraum in der Seite zaehlt wie ein Leerzeichen (der Satzbau faltet ihn
 * auch). Gesucht wird nur in sichtbarem Text, je Textknoten (ein Treffer ueber zwei Knoten, z. B. "a<b>b</b>", wird nicht gefunden). */
static int such_ws(unsigned char c) { return c == ' ' || c == '\n' || c == '\t' || c == '\r' || c == 0xA0; }
static int such_klein(const unsigned char* t, int* l) {   /* Zeichen (gefaltet) und Laenge */
    uint32_t c; *l = utf8_lesen((const char*)t, 0, -1, &c);
    if (c == 0xA0 || such_ws((unsigned char)c) || c == 0x3000 || (c >= 0x2000 && c <= 0x200A)) return ' ';
    return (int)txt_klein(c);
}
static int such_passt(const unsigned char* t, const unsigned char* q) {   /* Laenge des Treffers in t, 0 = keiner */
    const unsigned char* p = t;
    while (*q) {
        int lq, lt;
        int cq = such_klein(q, &lq);
        if (cq == ' ') {
            int lt0; if (!*p || such_klein(p, &lt0) != ' ') return 0;
            while (*p && such_klein(p, &lt) == ' ') p += lt;
            while (*q && such_klein(q, &lq) == ' ') q += lq;
            continue;
        }
        if (!*p) return 0;
        int ct = such_klein(p, &lt);
        if (ct != cq) return 0;
        p += lt; q += lq;
    }
    return (int)(p - t);
}
static int such_sichtbar_an(struct dom_node* t, int i) {
    for (struct text_fragment* f = t->fragmente; f; f = f->naechstes) if (i >= f->start && i < f->start + f->len) return 1;
    return 0;
}
int render_suchen(struct dom_node* wurzel, const char* q, int nr, struct dom_node** kn, int* von, int* bis) {
    if (!wurzel || !q || !q[0]) return 0;
    int anz = 0;
    for (struct dom_node* n = sel_weiter(wurzel, wurzel); n; n = sel_weiter(n, wurzel)) {
        if (!sel_sichtbar(n)) continue;
        const unsigned char* t = (const unsigned char*)n->text;
        for (int i = 0; t[i]; ) {
            int l = such_passt(t + i, (const unsigned char*)q);
            if (l > 0 && such_sichtbar_an(n, i)) {
                if (anz == nr && kn) { *kn = n; *von = i; *bis = i + l; }
                anz++;
                if (anz >= 100000) return anz;
                i += l;
            } else i++;
        }
    }
    return anz;
}
int render_text_ort(struct dom_node* t, int idx, int32_t* x, int32_t* y, int32_t* h) {
    if (!t || t->typ != DOM_TEXT) return 0;
    for (struct text_fragment* f = t->fragmente; f; f = f->naechstes)
        if (idx >= f->start && idx < f->start + f->len) { *x = f->x; *y = f->y; *h = dom_stil(t)->font_px > 0 ? dom_stil(t)->font_px + 4 : 20; return 1; }
    return 0;
}

/* Schreibmarke: genauer Ort (Dokument) von Byte idx eines Textknotens, auch im Fragment und am Textende (x, y = Oberkante, h = Hoehe) */
int render_caret_ort(struct dom_node* t, int idx, int32_t* x, int32_t* y, int32_t* h) {
    if (!t) return 0;
    if (t->typ == DOM_ELEMENT) { int px = t->stil.font_px > 0 ? t->stil.font_px : 16; *x = t->x + t->cox; *y = t->y + t->coy; *h = px * 6 / 5; return 1; }
    if (t->typ != DOM_TEXT) return 0;
    const struct style* st = dom_stil(t); int px = st->font_px > 0 ? st->font_px : 16;
    struct text_fragment* best = 0;
    for (struct text_fragment* f = t->fragmente; f; f = f->naechstes) {
        if (f->len <= 0) continue;
        if (idx >= f->start && idx < f->start + f->len) { best = f; break; }
        if (idx == f->start + f->len) best = f;             /* Ende des Fragments (Textende oder Zeilenende) */
    }
    if (!best) return 0;
    int n = idx - best->start; if (n < 0) n = 0; if (n > best->len) n = best->len;
    int w = n ? txt_breite(t->text, best->start, n, px, st->mono, TXT_STIL(st), st->letter_spacing, st->text_transform) : 0;
    *x = best->x + w; *y = best->y; *h = px * 6 / 5; return 1;
}

int render_auswahl_alles(struct dom_node* wurzel, struct dom_node** an, int* ai, struct dom_node** fn, int* fi) {
    struct dom_node *a = 0, *z = 0;
    for (struct dom_node* n = sel_weiter(wurzel, wurzel); n; n = sel_weiter(n, wurzel))
        if (sel_sichtbar(n)) { if (!a) a = n; z = n; }
    if (!a) return 0;
    *an = a; *ai = 0; *fn = z; *fi = (int)strlen(z->text);
    return 1;
}

static struct dom_node* sel_block(struct dom_node* t) {
    for (struct dom_node* p = lay_flat_eltern(t); p; p = lay_flat_eltern(p))
        if (p->typ == DOM_ELEMENT && p->stil.display != STYLE_DISPLAY_INLINE && p->stil.display != STYLE_DISPLAY_CONTENTS) return p;
    return 0;
}

int render_auswahl_text(struct dom_node* wurzel, char* out, int max) {
    int n = 0; struct dom_node* vn = 0; int32_t vy = 0, vx = 0;
    for (struct dom_node* t = sel_weiter(wurzel, wurzel); t; t = sel_weiter(t, wurzel)) {
        if (!sel_sichtbar(t) || t->sel_bis <= t->sel_von) continue;
        int pre = dom_stil(t)->white_space == WS_PRE || dom_stil(t)->white_space == WS_PRE_WRAP;
        for (struct text_fragment* f = t->fragmente; f; f = f->naechstes) {
            int a = t->sel_von > f->start ? t->sel_von : f->start;
            int b = t->sel_bis < f->start + f->len ? t->sel_bis : f->start + f->len;
            if (b <= a) continue;
            if (vn && n > 0 && n < max - 2) {
                char tr = 0;
                if (vn != t && sel_block(vn) != sel_block(t)) tr = '\n';
                else if (f->y != vy) tr = ' ';
                else if (f->x - vx >= 2) tr = ' ';          /* Luecke zwischen zwei Fragmenten derselben Zeile = Leerzeichen */
                if (vn != t && tr == ' ' && f->y == vy && f->x - vx < 2) tr = 0;
                if (tr && out[n - 1] != '\n' && !(tr == ' ' && out[n - 1] == ' ')) out[n++] = tr;
            }
            for (int i = a; i < b && n < max - 2; i++) {
                char c = t->text[i];
                if (!pre && (c == '\n' || c == '\t' || c == '\r')) c = ' ';
                if (c == ' ' && !pre && (n == 0 || out[n - 1] == ' ' || out[n - 1] == '\n')) continue;
                out[n++] = c;
            }
            vn = t; vy = f->y; vx = f->x + f->w;
        }
    }
    out[n] = 0;
    return n;
}
