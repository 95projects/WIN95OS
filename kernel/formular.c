/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
#include "formular.h"
struct dom_node* lay_flat_erstes(struct dom_node* p); struct dom_node* lay_flat_naechstes(struct dom_node* c);   /* flacher Baum: auch der Inhalt von <iframe> (layout.c) */
#include "render.h"
#include "text.h"
#include "renderint.h"
#include "heap.h"
#include "string.h"
#include "utf8.h"
#include "validierung.h"
#include "clipboard.h"
#include "style.h"
#include "keyboard.h"
#include "widgets.h"
#include "timer.h"
static int sel_bereich(const struct form_zustand* z, int* a, int* b) {
    if (!z->hat_sel || z->anker == z->cursor) return 0;
    int x = z->anker < z->cursor ? z->anker : z->cursor, y = z->anker < z->cursor ? z->cursor : z->anker;
    if (x < 0) x = 0;
    if (y > z->len) y = z->len;
    if (y <= x) return 0;
    *a = x; *b = y; return 1;
}

struct dom_node* form_fokus = 0;

/* ─── Hilfen ─── */
static int ci(const char* a, const char* b) {
    while (*a && *b) {
        char ca = (*a >= 'A' && *a <= 'Z') ? (char)(*a - 'A' + 'a') : *a;
        char cb = (*b >= 'A' && *b <= 'Z') ? (char)(*b - 'A' + 'a') : *b;
        if (ca != cb) return (int)ca - (int)cb;
        a++; b++;
    }
    return (int)*a - (int)*b;
}
static const char* attr(struct dom_node* n, const char* name) { return dom_attribut_holen(n, name); }
static int hat_attr(struct dom_node* n, const char* name) { return attr(n, name) != 0; }

enum { F_KEINE = 0, F_TEXT, F_PASSWORT, F_HAKEN, F_PUNKT, F_KNOPF, F_AREA, F_AUSWAHL, F_VERSTECKT, F_ANDERE };
enum { K_ABSENDEN = 0, K_NORMAL, K_RESET };

static int f_art(struct dom_node* n) {
    if (!n || n->typ != DOM_ELEMENT) return F_KEINE;
    if (ci(n->tag, "textarea") == 0) return F_AREA;
    if (ci(n->tag, "select") == 0) return F_AUSWAHL;
    if (ci(n->tag, "button") == 0) return F_KNOPF;
    if (ci(n->tag, "input") != 0) return F_KEINE;
    const char* t = attr(n, "type");
    if (!t || !t[0]) return F_TEXT;
    if (!ci(t, "hidden")) return F_VERSTECKT;
    if (!ci(t, "password")) return F_PASSWORT;
    if (!ci(t, "checkbox")) return F_HAKEN;
    if (!ci(t, "radio")) return F_PUNKT;
    if (!ci(t, "submit") || !ci(t, "button") || !ci(t, "reset") || !ci(t, "image")) return F_KNOPF;
    if (!ci(t, "file") || !ci(t, "color") || !ci(t, "range")) return F_ANDERE;
    return F_TEXT;   /* text, search, email, url, tel, number, date ... */
}

static int knopf_art(struct dom_node* n) {
    const char* t = attr(n, "type");
    if (!t) return K_ABSENDEN;   /* <button> ohne type und input-ohne-type (nicht F_KNOPF) */
    if (!ci(t, "reset")) return K_RESET;
    if (!ci(t, "button")) return K_NORMAL;
    return K_ABSENDEN;
}

int form_ist_absenden(struct dom_node* n) {
    return f_art(n) == F_KNOPF && knopf_art(n) == K_ABSENDEN;
}

int form_ist_datumsfeld(struct dom_node* n) { return val_ist_zeittyp(n); }
int form_ist_texteingabe(struct dom_node* n) {
    int a = f_art(n);
    return a == F_TEXT || a == F_PASSWORT || a == F_AREA;
}

int form_ist_steuerelement(struct dom_node* n) {
    int a = f_art(n);
    return a != F_KEINE && a != F_VERSTECKT;
}

static int ist_leer(char c) { return c == ' ' || c == '\t' || c == '\n' || c == '\r' || c == '\f'; }

/* Text aller Nachfahren, Leerraum zusammengefasst */
static void text_sammeln(struct dom_node* n, char* out, int* p, int max, int roh) {
    for (struct dom_node* k = n->erstes_kind; k; k = k->naechstes_geschwister) {
        if (k->typ == DOM_TEXT && k->text) {
            for (const char* s = k->text; *s && *p < max - 1; s++) {
                if (roh) { out[(*p)++] = *s; continue; }
                if (ist_leer(*s)) { if (*p > 0 && out[*p - 1] != ' ') out[(*p)++] = ' '; }
                else out[(*p)++] = *s;
            }
        } else if (k->typ == DOM_ELEMENT) {
            text_sammeln(k, out, p, max, roh);
        }
    }
}

/* ─── Zustand ─── */
static int wert_reserve(struct form_zustand* z, int bedarf) {
    if (bedarf + 1 <= z->cap) return 1;
    int nc = z->cap ? z->cap * 2 : 64;
    while (nc < bedarf + 1) nc *= 2;
    if (nc > 65536) return 0;
    char* nw = (char*)kmalloc((size_t)nc);
    if (!nw) return 0;
    if (z->wert) { memcpy(nw, z->wert, (size_t)z->len + 1); kfree(z->wert); } else nw[0] = 0;
    z->wert = nw; z->cap = nc;
    return 1;
}
static void wert_setzen(struct form_zustand* z, const char* s) {
    int l = (int)strlen(s);
    if (!wert_reserve(z, l)) return;
    memcpy(z->wert, s, (size_t)l + 1);
    z->len = l; z->cursor = l; z->hat_sel = 0;
}

static int option_zaehlen(struct dom_node* sel);
static struct dom_node* option_holen(struct dom_node* sel, int idx);

static void option_text(struct dom_node* o, char* out, int max) {
    int p = 0; text_sammeln(o, out, &p, max, 0);
    while (p > 0 && out[p - 1] == ' ') p--;
    out[p] = 0;
    char* s = out; while (*s == ' ') s++;
    if (s != out) memmove(out, s, strlen(s) + 1);
}

static const char* option_wert(struct dom_node* o, char* puffer, int max) {
    const char* v = attr(o, "value");
    if (v) return v;
    option_text(o, puffer, max);
    return puffer;
}

static void auswahl_uebernehmen(struct dom_node* sel) {
    struct form_zustand* z = sel->form;
    char tmp[256];
    struct dom_node* o = option_holen(sel, z->auswahl);
    if (o) wert_setzen(z, option_wert(o, tmp, sizeof tmp)); else wert_setzen(z, "");
}

static struct form_zustand* zst(struct dom_node* n) {
    if (n->form) return n->form;
    struct form_zustand* z = (struct form_zustand*)kmalloc(sizeof(*z));
    if (!z) return 0;
    memset(z, 0, sizeof(*z));
    z->maxlen = -1; { const char* ml = attr(n, "maxlength"); if (ml && ml[0] >= '0' && ml[0] <= '9') { int m = 0; for (; *ml >= '0' && *ml <= '9' && m < 100000000; ml++) m = m * 10 + (*ml - '0'); z->maxlen = m; } }
    n->form = z;
    int a = f_art(n);
    if (a == F_TEXT || a == F_PASSWORT || a == F_VERSTECKT || a == F_KNOPF || a == F_ANDERE) {
        const char* v = attr(n, "value");
        if (v) wert_setzen(z, v); else wert_reserve(z, 0);
    } else if (a == F_HAKEN || a == F_PUNKT) {
        z->checked = hat_attr(n, "checked");
    } else if (a == F_AREA) {
        static char tmp[8192]; int p = 0;
        text_sammeln(n, tmp, &p, sizeof tmp, 1); tmp[p] = 0;
        char* s = tmp; if (*s == '\r') s++; if (*s == '\n') s++;
        wert_setzen(z, s);
    } else if (a == F_AUSWAHL) {
        int n_opt = option_zaehlen(n), sel = 0;
        for (int i = 0; i < n_opt; i++) if (hat_attr(option_holen(n, i), "selected")) { sel = i; break; }
        z->auswahl = sel;
        auswahl_uebernehmen(n);
    }
    return z;
}

/* ─── Optionen ─── */
static int option_zaehlen_rek(struct dom_node* n) {
    int c = 0;
    for (struct dom_node* k = n->erstes_kind; k; k = k->naechstes_geschwister) {
        if (k->typ != DOM_ELEMENT) continue;
        if (ci(k->tag, "option") == 0) c++;
        else c += option_zaehlen_rek(k);
    }
    return c;
}
static int option_zaehlen(struct dom_node* sel) { return option_zaehlen_rek(sel); }
static struct dom_node* option_suchen(struct dom_node* n, int* idx) {
    for (struct dom_node* k = n->erstes_kind; k; k = k->naechstes_geschwister) {
        if (k->typ != DOM_ELEMENT) continue;
        if (ci(k->tag, "option") == 0) { if ((*idx)-- == 0) return k; }
        else { struct dom_node* r = option_suchen(k, idx); if (r) return r; }
    }
    return 0;
}
static struct dom_node* option_holen(struct dom_node* sel, int idx) { return option_suchen(sel, &idx); }

/* ─── Groesse ─── */
static int attr_int(struct dom_node* n, const char* name, int vorgabe) {
    const char* v = attr(n, name);
    if (!v) return vorgabe;
    int r = 0, ok = 0;
    while (*v >= '0' && *v <= '9') { r = r * 10 + (*v - '0'); v++; ok = 1; if (r > 1000) return vorgabe; }
    return ok && r > 0 ? r : vorgabe;
}

static void knopf_beschriftung(struct dom_node* n, char* out, int max) {
    out[0] = 0;
    if (ci(n->tag, "button") == 0) {
        int p = 0; text_sammeln(n, out, &p, max, 0);
        while (p > 0 && out[p - 1] == ' ') p--;
        out[p] = 0;
        char* s = out; while (*s == ' ') s++;
        if (s != out) memmove(out, s, strlen(s) + 1);
        if (out[0]) return;
    }
    const char* v = attr(n, "value");
    if (v && v[0]) { int i = 0; while (v[i] && i < max - 1) { out[i] = v[i]; i++; } out[i] = 0; return; }
    const char* t = attr(n, "type");
    const char* d = (t && !ci(t, "reset")) ? "Zuruecksetzen" : ((t && !ci(t, "button")) ? "" : "Absenden");
    if (ci(n->tag, "button") == 0 && !t) d = "";
    int i = 0; while (d[i] && i < max - 1) { out[i] = d[i]; i++; } out[i] = 0;
}

#if 0   /* alte Darstellung (feste 8x16-Schrift, direkt auf den Bildschirm); ersetzt durch den Block nach dem #endif */
void form_groesse(struct dom_node* n, int max_breite, int* w, int* h) {
    int a = f_art(n);
    *w = 0; *h = 0;
    if (a == F_KEINE || a == F_VERSTECKT) return;
    struct form_zustand* z = zst(n);
    if (!z) return;
    switch (a) {
    case F_TEXT: case F_PASSWORT: case F_ANDERE: {
        int cols = attr_int(n, "size", 20);
        if (cols > 80) cols = 80;
        *w = cols * FONT_WIDTH + 12; *h = 24; break;
    }
    case F_HAKEN: case F_PUNKT: *w = 16; *h = 16; break;
    case F_KNOPF: {
        char b[96]; knopf_beschriftung(n, b, sizeof b);
        int l = (int)strlen(b);
        *w = l * FONT_WIDTH + 20; if (*w < 44) *w = 44; *h = 24; break;
    }
    case F_AREA: {
        int cols = attr_int(n, "cols", 24), rows = attr_int(n, "rows", 3);
        if (cols > 100) cols = 100; if (rows > 30) rows = 30;
        *w = cols * FONT_WIDTH + 12; *h = rows * FONT_HEIGHT + 8; break;
    }
    case F_AUSWAHL: {
        int m = 4, cnt = option_zaehlen(n);
        for (int i = 0; i < cnt; i++) { char t[128]; option_text(option_holen(n, i), t, sizeof t); int l = (int)strlen(t); if (l > m) m = l; }
        if (m > 40) m = 40;
        *w = m * FONT_WIDTH + 12 + 18; *h = 24; break;
    }
    }
    if (*w > max_breite && max_breite > 40) *w = max_breite;
}

/* ─── Zeichnen ─── */
struct clip { int32_t x, y, w, h; };

static void rechteck(const struct clip* c, int32_t x, int32_t y, int32_t w, int32_t h, uint32_t farbe) {
    int32_t x0 = x < c->x ? c->x : x, y0 = y < c->y ? c->y : y;
    int32_t x1 = x + w > c->x + c->w ? c->x + c->w : x + w, y1 = y + h > c->y + c->h ? c->y + c->h : y + h;
    if (x1 <= x0 || y1 <= y0) return;
    fb_fill_rect((uint32_t)x0, (uint32_t)y0, (uint32_t)(x1 - x0), (uint32_t)(y1 - y0), farbe);
}
static void punkt(const struct clip* c, int32_t x, int32_t y, uint32_t farbe) {
    if (x < c->x || x >= c->x + c->w || y < c->y || y >= c->y + c->h) return;
    fb_put_pixel((uint32_t)x, (uint32_t)y, farbe);
}
static void zeichen(const struct clip* c, int32_t x, int32_t y, char ch, uint32_t farbe) {
    if (x + FONT_WIDTH <= c->x || x >= c->x + c->w || y + FONT_HEIGHT <= c->y || y >= c->y + c->h) return;
    const uint8_t* g = font_get_glyph(ch);
    if (!g) return;
    for (int r = 0; r < FONT_HEIGHT; r++)
        for (int s = 0; s < FONT_WIDTH; s++)
            if (g[r] & (0x80 >> s)) punkt(c, x + s, y + r, farbe);
}
static void text(const struct clip* c, int32_t x, int32_t y, const char* s, int max, uint32_t farbe) {
    for (int i = 0; s[i] && i < max; i++) zeichen(c, x + i * FONT_WIDTH, y, s[i], farbe);
}
static void versenkt(const struct clip* c, int32_t x, int32_t y, int32_t w, int32_t h, uint32_t fuell) {
    rechteck(c, x, y, w, h, fuell);
    rechteck(c, x, y, w, 1, 0x00808080); rechteck(c, x, y, 1, h, 0x00808080);
    rechteck(c, x, y + h - 1, w, 1, 0x00FFFFFF); rechteck(c, x + w - 1, y, 1, h, 0x00FFFFFF);
    rechteck(c, x + 1, y + 1, w - 2, 1, 0x00000000); rechteck(c, x + 1, y + 1, 1, h - 2, 0x00000000);
    rechteck(c, x + 1, y + h - 2, w - 2, 1, 0x00D4D0C8); rechteck(c, x + w - 2, y + 1, 1, h - 2, 0x00D4D0C8);
}
static void erhoben(const struct clip* c, int32_t x, int32_t y, int32_t w, int32_t h) {
    rechteck(c, x, y, w, h, 0x00C0C0C0);
    rechteck(c, x, y, w, 1, 0x00FFFFFF); rechteck(c, x, y, 1, h, 0x00FFFFFF);
    rechteck(c, x, y + h - 1, w, 1, 0x00000000); rechteck(c, x + w - 1, y, 1, h, 0x00000000);
    rechteck(c, x + 1, y + h - 2, w - 2, 1, 0x00808080); rechteck(c, x + w - 2, y + 1, 1, h - 2, 0x00808080);
}

/* Textbereich: Zeile/Spalte eines Zeichenindex bei Umbruch an cols */
static void ta_pos(const char* s, int len, int cols, int idx, int* zeile, int* spalte) {
    int z = 0, sp = 0;
    for (int i = 0; i < len && i < idx; i++) {
        if (s[i] == '\n') { z++; sp = 0; }
        else { if (sp >= cols) { z++; sp = 0; } sp++; }
    }
    if (sp >= cols && idx < len && s[idx] != '\n') { z++; sp = 0; }
    *zeile = z; *spalte = sp;
}

/* Markierung */
static int sel_bereich(const struct form_zustand* z, int* a, int* b) {
    if (!z->hat_sel || z->anker == z->cursor) return 0;
    int x = z->anker < z->cursor ? z->anker : z->cursor, y = z->anker < z->cursor ? z->cursor : z->anker;
    if (x < 0) x = 0; if (y > z->len) y = z->len;
    if (y <= x) return 0;
    *a = x; *b = y; return 1;
}

static int einzeilig_scroll(struct form_zustand* z, int sichtbar) {
    return z->cursor > sichtbar - 1 ? z->cursor - (sichtbar - 1) : 0;
}

void form_zeichnen(struct dom_node* n, int32_t sx, int32_t sy, int32_t cx, int32_t cy, int32_t cw, int32_t ch) {
    struct clip c = { cx, cy, cw, ch };
    int a = f_art(n);
    if (a == F_KEINE || a == F_VERSTECKT) return;
    struct form_zustand* z = zst(n);
    if (!z) return;
    int w = n->w, h = n->h;
    if (w <= 0 || h <= 0) return;
    if (sy + h < cy || sy > cy + ch) return;
    int fokus = (form_fokus == n);
    int aus = hat_attr(n, "disabled");
    uint32_t tf = aus ? 0x00808080 : 0x00000000;

    switch (a) {
    case F_TEXT: case F_PASSWORT: case F_ANDERE: {
        versenkt(&c, sx, sy, w, h, aus ? 0x00D4D0C8 : 0x00FFFFFF);
        int vis = (w - 12) / FONT_WIDTH; if (vis < 1) vis = 1;
        const char* ph = attr(n, "placeholder");
        if (z->len == 0 && !fokus) {
            if (ph) text(&c, sx + 6, sy + (h - FONT_HEIGHT) / 2, ph, vis, 0x00808080);
        } else {
            int sc = einzeilig_scroll(z, vis);
            int sa = 0, sb = 0, hs = fokus && sel_bereich(z, &sa, &sb);
            for (int i = 0; i < vis && sc + i < z->len; i++) {
                int mk = hs && sc + i >= sa && sc + i < sb;
                if (mk) rechteck(&c, sx + 6 + i * FONT_WIDTH, sy + (h - FONT_HEIGHT) / 2, FONT_WIDTH, FONT_HEIGHT, 0x00000080);
                zeichen(&c, sx + 6 + i * FONT_WIDTH, sy + (h - FONT_HEIGHT) / 2, a == F_PASSWORT ? '*' : z->wert[sc + i], mk ? 0x00FFFFFF : tf);
            }
            if (fokus && !hs) rechteck(&c, sx + 6 + (z->cursor - sc) * FONT_WIDTH, sy + 4, 1, h - 8, 0x00000000);
        }
        break;
    }
    case F_AREA: {
        versenkt(&c, sx, sy, w, h, aus ? 0x00D4D0C8 : 0x00FFFFFF);
        int cols = (w - 12) / FONT_WIDTH, rows = (h - 8) / FONT_HEIGHT; if (cols < 1) cols = 1; if (rows < 1) rows = 1;
        int cz, cs; ta_pos(z->wert, z->len, cols, z->cursor, &cz, &cs);
        int erste = cz > rows - 1 ? cz - (rows - 1) : 0;
        const char* ph = attr(n, "placeholder");
        if (z->len == 0 && !fokus && ph) text(&c, sx + 6, sy + 4, ph, cols, 0x00808080);
        int zl = 0, sp = 0;
        int sa = 0, sb = 0, hs = fokus && sel_bereich(z, &sa, &sb);
        for (int i = 0; i < z->len; i++) {
            char ch2 = z->wert[i];
            if (ch2 == '\n') { zl++; sp = 0; continue; }
            if (sp >= cols) { zl++; sp = 0; }
            if (zl >= erste && zl < erste + rows) {
                int mk = hs && i >= sa && i < sb;
                if (mk) rechteck(&c, sx + 6 + sp * FONT_WIDTH, sy + 4 + (zl - erste) * FONT_HEIGHT, FONT_WIDTH, FONT_HEIGHT, 0x00000080);
                zeichen(&c, sx + 6 + sp * FONT_WIDTH, sy + 4 + (zl - erste) * FONT_HEIGHT, ch2, mk ? 0x00FFFFFF : tf);
            }
            sp++;
        }
        if (fokus && !hs) rechteck(&c, sx + 6 + cs * FONT_WIDTH, sy + 4 + (cz - erste) * FONT_HEIGHT, 1, FONT_HEIGHT, 0x00000000);
        break;
    }
    case F_HAKEN: {
        versenkt(&c, sx + 1, sy + 1, 14, 14, aus ? 0x00D4D0C8 : 0x00FFFFFF);
        if (z->checked) {
            for (int k = 0; k < 3; k++) { punkt(&c, sx + 4 + k, sy + 8 + k, tf); punkt(&c, sx + 4 + k, sy + 9 + k, tf); }
            for (int k = 0; k < 5; k++) { punkt(&c, sx + 7 + k, sy + 10 - k, tf); punkt(&c, sx + 7 + k, sy + 11 - k, tf); }
        }
        if (fokus) { rechteck(&c, sx, sy, 16, 1, 0x00000000); rechteck(&c, sx, sy + 15, 16, 1, 0x00000000); rechteck(&c, sx, sy, 1, 16, 0x00000000); rechteck(&c, sx + 15, sy, 1, 16, 0x00000000); }
        break;
    }
    case F_PUNKT: {
        for (int y = 0; y < 14; y++) for (int x = 0; x < 14; x++) {
            int dx = 2 * x - 13, dy = 2 * y - 13, d = dx * dx + dy * dy;   /* Radius 13 (verdoppelt) */
            if (d <= 169) punkt(&c, sx + 1 + x, sy + 1 + y, d > 121 ? 0x00808080 : (aus ? 0x00D4D0C8 : 0x00FFFFFF));
        }
        if (z->checked) for (int y = 0; y < 6; y++) for (int x = 0; x < 6; x++) {
            int dx = 2 * x - 5, dy = 2 * y - 5; if (dx * dx + dy * dy <= 25) punkt(&c, sx + 5 + x, sy + 5 + y, tf);
        }
        if (fokus) { rechteck(&c, sx, sy, 16, 1, 0x00404040); rechteck(&c, sx, sy + 15, 16, 1, 0x00404040); }
        break;
    }
    case F_KNOPF: {
        erhoben(&c, sx, sy, w, h);
        char b[96]; knopf_beschriftung(n, b, sizeof b);
        int l = (int)strlen(b), vis = (w - 8) / FONT_WIDTH; if (l > vis) l = vis;
        text(&c, sx + (w - l * FONT_WIDTH) / 2, sy + (h - FONT_HEIGHT) / 2, b, l, tf);
        if (fokus) {
            for (int x = 4; x < w - 4; x += 2) { punkt(&c, sx + x, sy + 3, 0); punkt(&c, sx + x, sy + h - 4, 0); }
            for (int y = 3; y < h - 3; y += 2) { punkt(&c, sx + 4, sy + y, 0); punkt(&c, sx + w - 5, sy + y, 0); }
        }
        break;
    }
    case F_AUSWAHL: {
        versenkt(&c, sx, sy, w, h, aus ? 0x00D4D0C8 : 0x00FFFFFF);
        char t[128]; struct dom_node* o = option_holen(n, z->auswahl);
        if (o) option_text(o, t, sizeof t); else t[0] = 0;
        int vis = (w - 12 - 18) / FONT_WIDTH; if (vis < 1) vis = 1;
        text(&c, sx + 6, sy + (h - FONT_HEIGHT) / 2, t, vis, tf);
        erhoben(&c, sx + w - 19, sy + 3, 16, h - 6);
        text(&c, sx + w - 19 + 4, sy + (h - FONT_HEIGHT) / 2, "v", 1, 0x00000000);
        if (fokus) rechteck(&c, sx + 3, sy + h - 4, w - 24, 1, 0x00000000);
        break;
    }
    }
}

#endif

/* ─── Groesse und Zeichnen (neue Darstellung: Schrift und Masse aus dem berechneten Stil) ─── */

static void ta_pos(const char* s, int len, int cols, int idx, int* zeile, int* spalte);
static int px_von(const struct style* st) { return st->font_px > 0 ? st->font_px : 13; }
static int zh_von(const struct style* st) { int h = style_zeilenhoehe(st); return h > 0 ? h : px_von(st) * 6 / 5; }
static int zeichenbreite(const struct style* st) { return (px_von(st) + 1) / 2; }   /* Textbereich: Zeichenraster */

/* Groesse der INHALTSBOX (Innenabstand und Rahmen kommen aus dem Stil dazu) */
void form_groesse(struct dom_node* n, int max_breite, int* w, int* h) {
    int a = f_art(n);
    *w = 0; *h = 0;
    if (a == F_KEINE || a == F_VERSTECKT) return;
    struct form_zustand* z = zst(n);
    if (!z) return;
    const struct style* st = &n->stil;
    int px = px_von(st), lh = zh_von(st);
    switch (a) {
    case F_TEXT: case F_PASSWORT: {
        int cols = attr_int(n, "size", 20);
        if (cols > 200) cols = 200;
        *w = cols * px * 59 / 100 + (val_ist_zeittyp(n) ? 20 : 0); *h = lh; break;      /* Datums-/Zeitfeld: Platz fuer den Auswahlknopf */
    }
    case F_ANDERE: {
        const char* t = attr(n, "type");
        if (t && !ci(t, "range")) { *w = 129; *h = 16; }
        else if (t && !ci(t, "color")) { *w = 38; *h = 21; }
        else { *w = 230; *h = lh; }
        break;
    }
    case F_HAKEN: case F_PUNKT: *w = 13; *h = 13; break;
    case F_KNOPF: {
        char b[96]; knopf_beschriftung(n, b, sizeof b);
        *w = txt_breite(b, 0, (int)strlen(b), px, st->mono, st->weight >= 600, 0, 0); *h = lh; break;
    }
    case F_AREA: {
        int cols = attr_int(n, "cols", 20), rows = attr_int(n, "rows", 2);
        if (cols > 200) cols = 200; if (rows > 60) rows = 60;
        *w = cols * zeichenbreite(st); *h = rows * lh; break;
    }
    case F_AUSWAHL: {
        int m = 0, cnt = option_zaehlen(n);
        for (int i = 0; i < cnt && i < 200; i++) {
            char t[128]; option_text(option_holen(n, i), t, sizeof t);
            int l = txt_breite(t, 0, (int)strlen(t), px, st->mono, 0, 0, 0);
            if (l > m) m = l;
        }
        if (m < 24) m = 24;
        if (m > 600) m = 600;
        *w = m + 22; *h = lh; break;
    }
    }
    if (*w > max_breite && max_breite > 40) *w = max_breite;
}

static void linie(struct canvas* cv, int x0, int y0, int x1, int y1, int th, uint32_t c) {
    int dx = x1 - x0, dy = y1 - y0;
    int n = dx < 0 ? -dx : dx; if ((dy < 0 ? -dy : dy) > n) n = dy < 0 ? -dy : dy;
    if (n == 0) n = 1;
    for (int i = 0; i <= n; i++) {
        int x = x0 + dx * i / n, y = y0 + dy * i / n;
        gx_rect(cv, x - th / 2, y - th / 2, x - th / 2 + th, y - th / 2 + th, c);
    }
}

/* Text eines einzeiligen Felds (Passwort: Sterne). Rueckgabe: Zeiger, *len = Laenge */
/* Kennwortfeld: ein Punkt (U+2022, 3 Byte) je Zeichen des Werts (UTF-8); Umrechnung der Positionen Wert <-> Anzeige */
#define PW_MAX 256
static int pw_anzeige(const struct form_zustand* z, int b) {
    int k = 0; for (int i = 0; i < b && i < z->len; i = utf8_weiter(z->wert, i, z->len)) k++;
    return (k > PW_MAX ? PW_MAX : k) * 3;
}
static int pw_wert(const struct form_zustand* z, int d) {
    int ziel = d / 3, i = 0;
    for (int k = 0; k < ziel && i < z->len; k++) i = utf8_weiter(z->wert, i, z->len);
    return i;
}
static const char* feld_text(struct dom_node* n, struct form_zustand* z, char* sterne, int* len) {
    if (f_art(n) == F_PASSWORT) {
        int l = pw_anzeige(z, z->len);
        for (int i = 0; i < l; i += 3) { sterne[i] = (char)0xE2; sterne[i + 1] = (char)0x80; sterne[i + 2] = (char)0xA2; }
        sterne[l] = 0; *len = l; return sterne;
    }
    *len = z->len; return z->wert ? z->wert : "";
}

/* Erstes sichtbares Zeichen so, dass der Cursor sichtbar bleibt */
static int feld_scroll(const char* s, int cursor, int cw, int px, int mono, int bold) {
    int sc = 0;
    while (sc < cursor && txt_breite(s, sc, cursor - sc, px, mono, bold, 0, 0) > cw - 2) sc = utf8_weiter(s, sc, cursor);
    return sc;
}

static int hex_wert(char c) { return c >= '0' && c <= '9' ? c - '0' : c >= 'a' && c <= 'f' ? c - 'a' + 10 : c >= 'A' && c <= 'F' ? c - 'A' + 10 : -1; }

void form_zeichnen(struct dom_node* n, struct canvas* cv, int32_t cx, int32_t cy, int32_t cw, int32_t ch) {
    int a = f_art(n);
    if (a == F_KEINE || a == F_VERSTECKT) return;
    struct form_zustand* z = zst(n);
    if (!z || cw <= 0 || ch <= 0) return;
    const struct style* st = &n->stil;
    int px = px_von(st), lh = zh_von(st), mono = st->mono, bold = st->weight >= 600;
    int fokus = (form_fokus == n);
    int aus = hat_attr(n, "disabled");
    uint32_t tf = aus ? 0xFF6D6D6Du : ((st->color >> 24) ? st->color : 0xFF000000u);
    int s0x0 = cv->cx0, s0y0 = cv->cy0, s0x1 = cv->cx1, s0y1 = cv->cy1;
    if (cx > cv->cx0) cv->cx0 = cx;
    if (cy > cv->cy0) cv->cy0 = cy;
    if (cx + cw < cv->cx1) cv->cx1 = cx + cw;
    if (cy + ch < cv->cy1) cv->cy1 = cy + ch;
    if (cv->cx0 < cv->cx1 && cv->cy0 < cv->cy1) {
        switch (a) {
        case F_TEXT: case F_PASSWORT: {
            char sterne[PW_MAX * 3 + 8]; int len; const char* s = feld_text(n, z, sterne, &len);
            int pw = a == F_PASSWORT;
            int ty = cy + (ch - px) / 2;
            const char* ph = attr(n, "placeholder");
            if (len == 0 && !fokus) {
                if (ph) txt_zeichnen(cv, cx, ty, ph, 0, (int)strlen(ph), px, mono, 0, 0, 0, 0, 1, 0xFF757575u);
            } else {
                int cur = pw ? pw_anzeige(z, z->cursor) : z->cursor; if (cur > len) cur = len;
                int sc = feld_scroll(s, cur, val_ist_zeittyp(n) ? cw - 20 : cw, px, mono, bold);
                int sa = 0, sb = 0, hs = fokus && sel_bereich(z, &sa, &sb);
                if (hs && pw) { sa = pw_anzeige(z, sa); sb = pw_anzeige(z, sb); }
                if (hs) {   /* dunkelblau markiert, weisse Schrift */
                    if (sa < sc) sa = sc; if (sb > len) sb = len;
                    if (sb > sa) {
                        int x0 = cx + txt_breite(s, sc, sa - sc, px, mono, bold, 0, 0), x1 = cx + txt_breite(s, sc, sb - sc, px, mono, bold, 0, 0);
                        gx_rect(cv, x0, cy + (ch - lh) / 2, x1, cy + (ch - lh) / 2 + lh, 0xFF000080u);
                    }
                }
                txt_zeichnen(cv, cx, ty, s, sc, len - sc, px, mono, bold, st->italic, 0, 0, 1, tf);
                if (hs && sb > sa) txt_zeichnen(cv, cx + txt_breite(s, sc, sa - sc, px, mono, bold, 0, 0), ty, s, sa, sb - sa, px, mono, bold, st->italic, 0, 0, 1, 0xFFFFFFFFu);
                if (fokus && !hs) {
                    int x = cx + txt_breite(s, sc, cur - sc, px, mono, bold, 0, 0);
                    gx_rect(cv, x, cy + (ch - lh) / 2, x + 1, cy + (ch - lh) / 2 + lh, 0xFF000000u);
                }
            }
            if (val_ist_zeittyp(n)) {   /* Auswahlknopf rechts: Klick oeffnet Kalender bzw. Zeitwahl */
                int bx = cx + cw - 17;
                gx_rect(cv, bx, cy, bx + 17, cy + ch, 0xFFD4D0C8u);
                gx_rect(cv, bx, cy, bx + 17, cy + 1, 0xFFFFFFFFu); gx_rect(cv, bx, cy, bx + 1, cy + ch, 0xFFFFFFFFu);
                gx_rect(cv, bx, cy + ch - 1, bx + 17, cy + ch, 0xFF404040u); gx_rect(cv, bx + 16, cy, bx + 17, cy + ch, 0xFF404040u);
                for (int k = 0; k < 4; k++) gx_rect(cv, bx + 4 + k, cy + ch / 2 - 2 + k, bx + 13 - k, cy + ch / 2 - 1 + k, 0xFF000000u);
            }
            break;
        }
        case F_AREA: {
            int cwid = zeichenbreite(st);
            int cols = cw / cwid, rows = ch / lh; if (cols < 1) cols = 1; if (rows < 1) rows = 1;
            int cz, cs; ta_pos(z->wert, z->len, cols, z->cursor, &cz, &cs);
            int erste = cz > rows - 1 ? cz - (rows - 1) : 0;
            const char* ph = attr(n, "placeholder");
            if (z->len == 0 && !fokus && ph) txt_zeichnen(cv, cx, cy, ph, 0, (int)strlen(ph), px, 1, 0, 0, 0, 0, 1, 0xFF757575u);
            int zl = 0, sp = 0;
            int sa = 0, sb = 0, hs = fokus && sel_bereich(z, &sa, &sb);
            for (int i = 0; i < z->len; ) {
                uint32_t c2; int l = utf8_lesen(z->wert, i, z->len, &c2);
                if (c2 == '\n') { zl++; sp = 0; i += l; continue; }
                if (sp >= cols) { zl++; sp = 0; }
                if (zl >= erste && zl < erste + rows) {
                    int mk = hs && i >= sa && i < sb;
                    if (mk) gx_rect(cv, cx + sp * cwid, cy + (zl - erste) * lh, cx + (sp + 1) * cwid, cy + (zl - erste) * lh + lh, 0xFF000080u);
                    txt_zeichen_roh(cv, cx + sp * cwid, cy + (zl - erste) * lh + (lh - px) / 2, c2, px, 1, 0, mk ? 0xFFFFFFFFu : tf);
                }
                sp++; i += l;
            }
            if (fokus && !hs) gx_rect(cv, cx + cs * cwid, cy + (cz - erste) * lh, cx + cs * cwid + 1, cy + (cz - erste) * lh + lh, 0xFF000000u);
            break;
        }
        case F_HAKEN: {
            int sz = cw < ch ? cw : ch; int r4[4] = { 2, 2, 2, 2 };
            uint32_t rand = aus ? 0xFFBBBBBBu : 0xFF767676u;
            if (z->checked) {
                gx_rrect(cv, cx, cy, sz, sz, r4, aus ? 0xFF9A9A9Au : 0xFF0075FFu);
                int t = sz / 6 > 1 ? sz / 6 : 1; if (t < 2) t = 2;
                linie(cv, cx + sz * 22 / 100, cy + sz * 52 / 100, cx + sz * 42 / 100, cy + sz * 72 / 100, t, 0xFFFFFFFFu);
                linie(cv, cx + sz * 42 / 100, cy + sz * 72 / 100, cx + sz * 78 / 100, cy + sz * 30 / 100, t, 0xFFFFFFFFu);
            } else {
                gx_rrect(cv, cx, cy, sz, sz, r4, rand);
                gx_rrect(cv, cx + 1, cy + 1, sz - 2, sz - 2, r4, aus ? 0xFFEEEEEEu : 0xFFFFFFFFu);
            }
            break;
        }
        case F_PUNKT: {
            int sz = cw < ch ? cw : ch;
            int m4x = cx * 4 + sz * 2, m4y = cy * 4 + sz * 2, r4 = sz * 2;
            if (z->checked) {
                uint32_t blau = aus ? 0xFF9A9A9Au : 0xFF0075FFu;
                gx_kreis(cv, m4x, m4y, r4, 0, blau);
                gx_kreis(cv, m4x, m4y, r4 - 4, 0, 0xFFFFFFFFu);
                gx_kreis(cv, m4x, m4y, r4 > 16 ? r4 - 12 : 4, 0, blau);
            } else {
                gx_kreis(cv, m4x, m4y, r4, 0, aus ? 0xFFBBBBBBu : 0xFF767676u);
                gx_kreis(cv, m4x, m4y, r4 - 4, 0, aus ? 0xFFEEEEEEu : 0xFFFFFFFFu);
            }
            break;
        }
        case F_KNOPF: {
            char b[96]; knopf_beschriftung(n, b, sizeof b);
            int l = (int)strlen(b);
            int bw = txt_breite(b, 0, l, px, mono, bold, 0, 0);
            txt_zeichnen(cv, cx + (cw - bw) / 2, cy + (ch - px) / 2, b, 0, l, px, mono, bold, st->italic, 0, 0, 1, tf);
            break;
        }
        case F_AUSWAHL: {
            char t[128]; struct dom_node* o = option_holen(n, z->auswahl);
            if (o) option_text(o, t, sizeof t); else t[0] = 0;
            int l = (int)strlen(t);
            int save_x1 = cv->cx1;
            if (cx + cw - 18 < cv->cx1) cv->cx1 = cx + cw - 18;
            txt_zeichnen(cv, cx, cy + (ch - px) / 2, t, 0, l, px, mono, 0, 0, 0, 0, 1, tf);
            cv->cx1 = save_x1;
            int ax = cx + cw - 10, ay = cy + ch / 2;
            linie(cv, ax - 4, ay - 2, ax, ay + 2, 2, tf);
            linie(cv, ax, ay + 2, ax + 4, ay - 2, 2, tf);
            break;
        }
        case F_ANDERE: {
            const char* t = attr(n, "type");
            int r2[4] = { 2, 2, 2, 2 };
            if (t && !ci(t, "range")) {
                int mn = attr_int(n, "min", 0), mx = attr_int(n, "max", 100);
                int v = 0, neg = 0; const char* s = z->wert ? z->wert : "";
                if (*s == '-') { neg = 1; s++; }
                int hat = 0; while (*s >= '0' && *s <= '9') { v = v * 10 + (*s - '0'); s++; hat = 1; }
                if (neg) v = -v;
                if (!hat) v = (mn + mx) / 2;
                if (mx <= mn) mx = mn + 1;
                if (v < mn) v = mn; if (v > mx) v = mx;
                int pos = (v - mn) * (cw - 16) / (mx - mn);
                gx_rrect(cv, cx, cy + ch / 2 - 2, cw, 4, r2, 0xFFB5B5B5u);
                gx_rrect(cv, cx, cy + ch / 2 - 2, pos + 8, 4, r2, aus ? 0xFF9A9A9Au : 0xFF0075FFu);
                gx_kreis(cv, (cx + pos + 8) * 4, (cy + ch / 2) * 4, 32, 0, aus ? 0xFF9A9A9Au : 0xFF0075FFu);
                gx_kreis(cv, (cx + pos + 8) * 4, (cy + ch / 2) * 4, 24, 0, 0xFFFFFFFFu);
                gx_kreis(cv, (cx + pos + 8) * 4, (cy + ch / 2) * 4, 12, 0, aus ? 0xFF9A9A9Au : 0xFF0075FFu);
            } else if (t && !ci(t, "color")) {
                uint32_t c = 0xFF000000u; const char* s = z->wert ? z->wert : "";
                if (s[0] == '#' && strlen(s) >= 7) {
                    uint32_t v = 0; int ok = 1;
                    for (int i = 1; i < 7; i++) { int h = hex_wert(s[i]); if (h < 0) { ok = 0; break; } v = (v << 4) | (uint32_t)h; }
                    if (ok) c = 0xFF000000u | v;
                }
                gx_rrect(cv, cx, cy, cw, ch, r2, 0xFF767676u);
                gx_rrect(cv, cx + 1, cy + 1, cw - 2, ch - 2, r2, c);
            } else {
                int bwid = txt_breite("Datei auswaehlen", 0, 16, px, mono, 0, 0, 0) + 12;
                gx_rrect(cv, cx, cy, bwid, ch, r2, 0xFFEFEFEFu);
                txt_zeichnen(cv, cx + 6, cy + (ch - px) / 2, "Datei auswaehlen", 0, 16, px, mono, 0, 0, 0, 0, 1, tf);
                txt_zeichnen(cv, cx + bwid + 8, cy + (ch - px) / 2, "Keine ausgewaehlt", 0, 17, px, mono, 0, 0, 0, 0, 1, 0xFF757575u);
            }
            break;
        }
        }
    }
    cv->cx0 = s0x0; cv->cy0 = s0y0; cv->cx1 = s0x1; cv->cy1 = s0y1;
    if (fokus) {   /* Fokusring um die Rahmenbox */
        int bx = cx - n->cox, by = cy - n->coy, bw = n->w, bh = n->h;
        if (a == F_HAKEN || a == F_PUNKT) { bx = cx - 2; by = cy - 2; bw = cw + 4; bh = ch + 4; }
        uint32_t fc = 0xFF1A73E8u;
        gx_rect(cv, bx - 2, by - 2, bx + bw + 2, by, fc);
        gx_rect(cv, bx - 2, by + bh, bx + bw + 2, by + bh + 2, fc);
        gx_rect(cv, bx - 2, by, bx, by + bh, fc);
        gx_rect(cv, bx + bw, by, bx + bw + 2, by + bh, fc);
    }
}

/* Textbereich: Zeile/Spalte eines Zeichenindex bei Umbruch an cols */
static void ta_pos(const char* s, int len, int cols, int idx, int* zeile, int* spalte) {
    int z = 0, sp = 0;
    for (int i = 0; i < len && i < idx; i = utf8_weiter(s, i, len)) {        /* je Zeichen eine Spalte (UTF-8) */
        if (s[i] == '\n') { z++; sp = 0; }
        else { if (sp >= cols) { z++; sp = 0; } sp++; }
    }
    if (sp >= cols && idx < len && s[idx] != '\n') { z++; sp = 0; }
    *zeile = z; *spalte = sp;
}

/* ─── Treffer, Fokus, Tab ─── */
struct dom_node* form_treffer(struct dom_node* wurzel, int32_t x, int32_t y) {
    if (!wurzel || wurzel->stil.display == STYLE_DISPLAY_NONE) return 0;
    if (wurzel->typ == DOM_ELEMENT && form_ist_steuerelement(wurzel)) {
        if (wurzel->stil.pointer_none) return 0;
        if (x >= wurzel->x && x < wurzel->x + wurzel->w && y >= wurzel->y && y < wurzel->y + wurzel->h) return wurzel;
        return 0;
    }
    int sx = 0, sy = 0;
    if (wurzel->typ == DOM_ELEMENT && (wurzel->scr_flags & 3)) {
        if (x < wurzel->x || x >= wurzel->x + wurzel->w || y < wurzel->y || y >= wurzel->y + wurzel->h) return 0;
        render_scroll_stand(wurzel, &sx, &sy);
    }
    for (struct dom_node* k = lay_flat_erstes(wurzel); k; k = lay_flat_naechstes(k)) {
        struct dom_node* t = form_treffer(k, x + sx, y + sy);
        if (t) return t;
    }
    return 0;
}

extern void css_zustand_melden(void);
void form_fokus_setzen(struct dom_node* n) { if (form_fokus != n) css_zustand_melden(); form_fokus = n; }   /* :focus-Regeln brauchen ein neues Layout */

#define TAB_MAX 256
static struct dom_node* tab_liste[TAB_MAX];
static int tab_n;
static void tab_sammeln(struct dom_node* n) {
    if (n->stil.display == STYLE_DISPLAY_NONE) return;
    if (n->typ == DOM_ELEMENT && form_ist_steuerelement(n)) {
        if (n->w > 0 && !hat_attr(n, "disabled") && tab_n < TAB_MAX) tab_liste[tab_n++] = n;
        return;
    }
    for (struct dom_node* k = lay_flat_erstes(n); k; k = lay_flat_naechstes(k)) tab_sammeln(k);
}
struct dom_node* form_naechstes(struct dom_node* wurzel, struct dom_node* von, int rueck) {
    tab_n = 0; tab_sammeln(wurzel);
    if (!tab_n) return 0;
    int i = -1;
    for (int k = 0; k < tab_n; k++) if (tab_liste[k] == von) { i = k; break; }
    if (i < 0) return rueck ? tab_liste[tab_n - 1] : tab_liste[0];
    i = rueck ? (i + tab_n - 1) % tab_n : (i + 1) % tab_n;
    return tab_liste[i];
}

struct dom_node* form_formular_von(struct dom_node* n) {
    for (struct dom_node* p = n ? n->eltern : 0; p; p = p->eltern)
        if (p->typ == DOM_ELEMENT && ci(p->tag, "form") == 0) return p;
    return 0;
}

/* ─── Eingabe ─── */
static void einfuegen_bytes(struct form_zustand* z, const char* b, int n) {
    if (n <= 0) return;
    if (z->maxlen >= 0 && z->wert && utf8_u16_laenge(z->wert, z->len) + utf8_u16_laenge(b, n) > z->maxlen) return;
    if (!wert_reserve(z, z->len + n)) return;
    z->nutzer = 1;
    memmove(z->wert + z->cursor + n, z->wert + z->cursor, (size_t)(z->len - z->cursor) + 1);
    memcpy(z->wert + z->cursor, b, (size_t)n);
    z->cursor += n; z->len += n;
}
static void einfuegen(struct form_zustand* z, char c) { einfuegen_bytes(z, &c, 1); }
/* Zeichen (Codepunkt) als UTF-8 einfuegen */
static void einfuegen_cp(struct form_zustand* z, uint32_t cp) { char b[4]; int n = utf8_schreiben(cp, b); einfuegen_bytes(z, b, n); }
/* Das ganze Zeichen loeschen, das bei Byte idx beginnt (UTF-8) */
static void loeschen(struct form_zustand* z, int idx) {
    if (idx < 0 || idx >= z->len) return;
    int e = utf8_weiter(z->wert, idx, z->len); int n = e - idx; if (n < 1) n = 1;
    memmove(z->wert + idx, z->wert + idx + n, (size_t)(z->len - idx - n) + 1);
    z->len -= n; z->nutzer = 1;
    if (z->cursor > idx) z->cursor = z->cursor - n < idx ? idx : z->cursor - n;
}

static void sel_loeschen(struct form_zustand* z) {
    int a, b; if (!sel_bereich(z, &a, &b)) { z->hat_sel = 0; return; }
    memmove(z->wert + a, z->wert + b, (size_t)(z->len - b) + 1);
    z->len -= b - a; z->cursor = a; z->hat_sel = 0;
}
static int wort_zeichen(char c) { return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || c == '_' || (unsigned char)c >= 128; }
static int wort_links(const struct form_zustand* z, int i) {
    while (i > 0 && !wort_zeichen(z->wert[i - 1])) i--;
    while (i > 0 && wort_zeichen(z->wert[i - 1])) i--;
    return i;
}
static int wort_rechts(const struct form_zustand* z, int i) {
    while (i < z->len && wort_zeichen(z->wert[i])) i++;
    while (i < z->len && !wort_zeichen(z->wert[i])) i++;
    return i;
}
/* Index in der Zeile "zl" (Umbruch bei cols) an Spalte "sp" (oder Zeilenende) */
static int ta_index(const struct form_zustand* z, int cols, int zl, int sp) {
    int best = z->len, vor = 0;
    for (int i = 0; i <= z->len; ) {
        int l2, s2; ta_pos(z->wert, z->len, cols, i, &l2, &s2);
        if (l2 == zl && (s2 >= sp || (i < z->len && z->wert[i] == '\n'))) { best = i; break; }
        if (l2 > zl) { best = vor; break; }
        vor = i;
        if (i >= z->len) break;
        i = utf8_weiter(z->wert, i, z->len);
    }
    return best;
}
static int zeilenanfang(const struct form_zustand* z, int cols, int idx) { int zl, sp; ta_pos(z->wert, z->len, cols, idx, &zl, &sp); return ta_index(z, cols, zl, 0); }
static int zeilenende(const struct form_zustand* z, int cols, int idx) { int zl, sp; ta_pos(z->wert, z->len, cols, idx, &zl, &sp); return ta_index(z, cols, zl, 1 << 20); }

static struct dom_node* wurzel_von(struct dom_node* n) { while (n->eltern) n = n->eltern; return n; }

static void punkt_gruppe_abwaehlen(struct dom_node* wurzel, struct dom_node* form, const char* name, struct dom_node* ausser) {
    for (struct dom_node* k = wurzel->erstes_kind; k; k = k->naechstes_geschwister) {
        if (k != ausser && k->typ == DOM_ELEMENT && f_art(k) == F_PUNKT && form_formular_von(k) == form) {
            const char* nm = attr(k, "name");
            if (nm && !strcmp(nm, name)) { struct form_zustand* z = zst(k); if (z) z->checked = 0; }
        }
        punkt_gruppe_abwaehlen(k, form, name, ausser);
    }
}

static int umschalten(struct dom_node* n, struct form_zustand* z) {
    int a = f_art(n);
    if (a == F_HAKEN) { z->checked = !z->checked; return 1; }
    if (a == F_PUNKT) {
        const char* nm = attr(n, "name");
        if (nm && nm[0]) punkt_gruppe_abwaehlen(wurzel_von(n), form_formular_von(n), nm, n);
        z->checked = 1; return 1;
    }
    return 0;
}

static int knopf_druecken(struct dom_node* n) {
    int k = knopf_art(n);
    if (k == K_RESET) { struct dom_node* f = form_formular_von(n); if (f) form_zuruecksetzen(f); return 1; }
    if (k == K_NORMAL) return 0;
    return 2;
}

static void auswahl_schritt(struct dom_node* n, struct form_zustand* z, int d) {
    int cnt = option_zaehlen(n); if (cnt <= 0) return;
    z->auswahl = ((z->auswahl + d) % cnt + cnt) % cnt;
    auswahl_uebernehmen(n);
}

/* Text (UTF-8) an der Schreibmarke einfuegen, Markierung ersetzen -- Unicode-Eingabe / IME (Nov 2026). 1 = eingefuegt */
int form_text_einfuegen(struct dom_node* n, const char* t) {
    int a = f_art(n);
    if (!t || !t[0] || (a != F_TEXT && a != F_PASSWORT && a != F_AREA && a != F_ANDERE) || hat_attr(n, "disabled") || hat_attr(n, "readonly")) return 0;
    struct form_zustand* z = zst(n);
    if (!z) return 0;
    int sa = 0, sb = 0; if (sel_bereich(z, &sa, &sb)) sel_loeschen(z);
    z->hat_sel = 0;
    int l = (int)strlen(t);
    if (z->len + l > 65000) return 0;
    einfuegen_bytes(z, t, l);
    return 1;
}
/* Ist das ein Feld, in das Text getippt werden kann? */
int form_ist_textfeld(struct dom_node* n) { int a = f_art(n); return a == F_TEXT || a == F_PASSWORT || a == F_AREA || a == F_ANDERE; }

static int g_strg_erz;   /* Menue (Ausschneiden/Kopieren/Einfuegen/Alles) wirkt wie gehaltene Strg-Taste */
int form_taste(struct dom_node* n, int c);
int form_befehl(struct dom_node* n, int k) { g_strg_erz = 1; int r = form_taste(n, k); g_strg_erz = 0; return r; }
int form_taste(struct dom_node* n, int c) {
    int a = f_art(n);
    if (a == F_KEINE || hat_attr(n, "disabled")) return 0;
    struct form_zustand* z = zst(n);
    if (!z) return 0;
    int u = c & 0xFF;
    if (a == F_TEXT || a == F_PASSWORT || a == F_AREA || a == F_ANDERE) {
        int ro = hat_attr(n, "readonly");
        if (a == F_TEXT && !ro && (u == KEY_CODE_HOCH || u == KEY_CODE_RUNTER)) {      /* Zahl/Datum/Zeit: Pfeiltasten aendern schrittweise */
            char nv[48]; if (val_schritt(n, u == KEY_CODE_HOCH ? 1 : -1, nv, sizeof nv)) { wert_setzen(z, nv); z->nutzer = 1; return 1; }
        }
        int strg = g_strg_erz || keyboard_ctrl_gehalten(), umsch = keyboard_shift_gehalten();
        int sa = 0, sb = 0, hs = sel_bereich(z, &sa, &sb);
        if (strg) {
            int k = u >= 'A' && u <= 'Z' ? u + 32 : u;
            if (k == 1) k = 'a'; else if (k == 3) k = 'c'; else if (k == 24) k = 'x'; else if (k == 22) k = 'v';
            if (k == 'a') { z->anker = 0; z->cursor = z->len; z->hat_sel = 1; return 3; }
            if (k == 'c' || k == 'x') {
                if (a == F_PASSWORT) return 0;               /* Kennwoerter nie in die Ablage */
                if (!hs) return 0;
                char* tmp = (char*)kmalloc((size_t)(sb - sa) + 1);
                if (!tmp) return 0;
                memcpy(tmp, z->wert + sa, (size_t)(sb - sa)); tmp[sb - sa] = 0;
                clipboard_text_setzen_utf8(tmp); kfree(tmp);
                if (k == 'x' && !ro) { sel_loeschen(z); return 1; }
                return 3;
            }
            if (k == 'v') {
                if (ro) return 0;
                const char* t = clipboard_ist_text() ? clipboard_text_lesen_utf8() : 0;      /* UTF-8; Mehrbyte-Folgen bleiben Byte fuer Byte erhalten */
                if (!t || !t[0]) return 0;
                if (hs) sel_loeschen(z);
                for (const char* p = t; *p; p++) {
                    unsigned char ch = (unsigned char)*p;
                    if (ch == '\r') continue;
                    if (ch == '\n' && a != F_AREA) ch = ' ';
                    if ((ch < 32 && ch != '\n') || ch == 127) continue;
                    if (z->len >= 65000) break;
                    einfuegen(z, (char)ch);
                }
                z->hat_sel = 0; return 1;
            }
        }
        /* Bewegung (Pfeile, Pos1, Ende; mit Umschalt wird die Markierung erweitert) */
        int bew = (u == KEY_CODE_LINKS || u == KEY_CODE_RECHTS || u == KEY_CODE_POS1 || u == KEY_CODE_ENDE ||
                   (a == F_AREA && (u == KEY_CODE_HOCH || u == KEY_CODE_RUNTER)));
        if (bew) {
            int cols = 1, cwid = 8;
            if (a == F_AREA) { cwid = zeichenbreite(&n->stil); if (cwid < 1) cwid = 1; cols = n->cw / cwid; if (cols < 1) cols = 1; }
            int ziel = z->cursor;
            if (!umsch && hs && (u == KEY_CODE_LINKS || u == KEY_CODE_RECHTS)) {
                z->cursor = u == KEY_CODE_LINKS ? sa : sb; z->hat_sel = 0; return 3;   /* Markierung aufheben, an den Rand */
            }
            if (u == KEY_CODE_LINKS) { ziel = strg ? wort_links(z, z->cursor) : utf8_zurueck(z->wert, z->cursor); }
            else if (u == KEY_CODE_RECHTS) { ziel = strg ? wort_rechts(z, z->cursor) : utf8_weiter(z->wert, z->cursor, z->len); }
            else if (u == KEY_CODE_POS1) { ziel = strg || a != F_AREA ? 0 : zeilenanfang(z, cols, z->cursor); }
            else if (u == KEY_CODE_ENDE) { ziel = strg || a != F_AREA ? z->len : zeilenende(z, cols, z->cursor); }
            else {
                int cz, cs; ta_pos(z->wert, z->len, cols, z->cursor, &cz, &cs);
                int nz = u == KEY_CODE_HOCH ? cz - 1 : cz + 1;
                if (nz < 0) ziel = 0; else ziel = ta_index(z, cols, nz, cs);
            }
            if (umsch) { if (!z->hat_sel) { z->anker = z->cursor; z->hat_sel = 1; } }
            else z->hat_sel = 0;
            z->cursor = ziel;
            return 3;
        }
        if (ro) return (u == '\n' || u == '\r') && a != F_AREA ? 2 : 0;
        if (u == '\n' || u == '\r') { if (a == F_AREA) { if (hs) sel_loeschen(z); einfuegen(z, '\n'); return 1; } return 2; }
        if (u == '\b') { if (hs) { sel_loeschen(z); return 1; } if (z->cursor > 0) { loeschen(z, utf8_zurueck(z->wert, z->cursor)); return 1; } return 0; }
        if (u == KEY_CODE_ENTF) { if (hs) { sel_loeschen(z); return 1; } if (z->cursor < z->len) { loeschen(z, z->cursor); return 1; } return 0; }
        if (u < 32 || u == 127 || (u >= 129 && u < 160)) return 0;
        { const char* tn = attr(n, "type"); if (tn && !ci(tn, "number") && !(u == '0' || (u > '0' && u <= '9') || u == '+' || u == '-' || u == '.' || u == ',' || u == 'e' || u == 'E')) return 0; }   /* Zahlenfeld: nur Zahlzeichen */
        if (hs) sel_loeschen(z);
        z->hat_sel = 0;
        einfuegen_cp(z, u == 0x80 ? 0x20AC : (uint32_t)u);   /* Tastatur liefert Latin-1 (0x80 = Euro), das Feld haelt UTF-8 */
        return 1;
    }
    if (a == F_HAKEN || a == F_PUNKT) {
        if (u == ' ') return umschalten(n, z);
        if (u == '\n' || u == '\r') return 2;
        return 0;
    }
    if (a == F_KNOPF) {
        if (u == ' ' || u == '\n' || u == '\r') return knopf_druecken(n);
        return 0;
    }
    if (a == F_AUSWAHL) {
        if (u == KEY_CODE_HOCH || u == KEY_CODE_LINKS) { auswahl_schritt(n, z, -1); return 1; }
        if (u == KEY_CODE_RUNTER || u == KEY_CODE_RECHTS || u == ' ') { auswahl_schritt(n, z, 1); return 1; }
        if (u == '\n' || u == '\r') return 2;
        return 0;
    }
    return 0;
}

/* Textindex unter dem Punkt (relativ zur Inhaltsbox); -1 = kein Textfeld */
static int pos_an(struct dom_node* n, struct form_zustand* z, int32_t lx, int32_t ly) {
    int a = f_art(n);
    lx -= n->cox; ly -= n->coy;   /* relativ zur Inhaltsbox */
    if (a == F_TEXT || a == F_PASSWORT) {
        const struct style* st = &n->stil;
        int px = px_von(st), bold = st->weight >= 600;
        char sterne[PW_MAX * 3 + 8]; int len; const char* s = feld_text(n, z, sterne, &len);
        int pw = a == F_PASSWORT;
        int cur = pw ? pw_anzeige(z, z->cursor) : z->cursor; if (cur > len) cur = len;
        int sc = feld_scroll(s, cur, n->cw, px, st->mono, bold);
        int best = sc, bestd = 0x7FFFFFFF;
        for (int i = sc; i <= len; ) {
            int w = txt_breite(s, sc, i - sc, px, st->mono, bold, 0, 0);
            int d = w > lx ? w - lx : lx - w;
            if (d < bestd) { bestd = d; best = i; }
            if (w > lx || i >= len) break;
            i = utf8_weiter(s, i, len);
        }
        return pw ? pw_wert(z, best) : best;
    }
    if (a == F_ANDERE) return z->cursor;
    if (a == F_AREA) {
        const struct style* st = &n->stil;
        int cwid = zeichenbreite(st), lh = zh_von(st);
        int cols = n->cw / cwid, rows = n->ch / lh; if (cols < 1) cols = 1; if (rows < 1) rows = 1;
        int cz, cs; ta_pos(z->wert, z->len, cols, z->cursor, &cz, &cs);
        int erste = cz > rows - 1 ? cz - (rows - 1) : 0;
        int zl = erste + (ly < 0 ? 0 : ly / lh);
        int sp = (lx + cwid / 2) / cwid; if (sp < 0) sp = 0;
        return ta_index(z, cols, zl, sp);          /* zeichenweise (UTF-8), wie die Pfeiltasten */
    }
    return -1;
}

static int klick_zaehler; static struct dom_node* klick_knoten; static uint64_t klick_zeit;

int form_ziehen(struct dom_node* n, int32_t lx, int32_t ly) {
    int a = f_art(n); struct form_zustand* z = zst(n);
    if (!z || (a != F_TEXT && a != F_PASSWORT && a != F_AREA && a != F_ANDERE)) return 0;
    int p = pos_an(n, z, lx, ly);
    if (p < 0 || p == z->cursor) return 0;
    z->hat_sel = 1; z->cursor = p; return 1;
}

int form_klick(struct dom_node* n, int32_t lx, int32_t ly) {
    int a = f_art(n);
    if (a == F_KEINE || hat_attr(n, "disabled")) return 0;
    struct form_zustand* z = zst(n);
    if (!z) return 0;
    if (a == F_TEXT && val_ist_zeittyp(n) && lx >= n->w - 22 && !hat_attr(n, "readonly")) return 4;   /* Auswahlknopf */
    if (a == F_TEXT || a == F_PASSWORT || a == F_AREA || a == F_ANDERE) {
        int p = pos_an(n, z, lx, ly);
        if (p < 0) return 0;
        uint64_t jetzt = timer_get_ticks();
        klick_zaehler = (klick_knoten == n && jetzt - klick_zeit < 40) ? klick_zaehler + 1 : 1;
        klick_knoten = n; klick_zeit = jetzt;
        if (klick_zaehler == 2) {            /* Doppelklick: Wort */
            int x = p, y = p;
            while (x > 0 && wort_zeichen(z->wert[x - 1])) x--;
            while (y < z->len && wort_zeichen(z->wert[y])) y++;
            z->anker = x; z->cursor = y; z->hat_sel = (y > x);
        } else if (klick_zaehler >= 3) {     /* Dreifachklick: alles */
            z->anker = 0; z->cursor = z->len; z->hat_sel = 1; klick_zaehler = 0;
        } else if (keyboard_shift_gehalten()) {
            if (!z->hat_sel) z->anker = z->cursor;
            z->hat_sel = 1; z->cursor = p;
        } else { z->anker = p; z->cursor = p; z->hat_sel = 0; }
        return 1;
    }
    if (a == F_HAKEN || a == F_PUNKT) return umschalten(n, z);
    if (a == F_KNOPF) return knopf_druecken(n);
    if (a == F_AUSWAHL) { auswahl_schritt(n, z, 1); return 1; }
    return 0;
}

/* ─── Absenden ─── */
static int ausgabe_zeichen(char* out, int* p, int max, char c) { if (*p >= max - 1) return 0; out[(*p)++] = c; return 1; }
static const char* hexz = "0123456789ABCDEF";
static void kodieren(char* out, int* p, int max, const char* s, int roh_umbruch) {
    for (; *s; s++) {
        unsigned char u = (unsigned char)*s;
        if ((u >= 'a' && u <= 'z') || (u >= 'A' && u <= 'Z') || (u >= '0' && u <= '9') || u == '-' || u == '.' || u == '_' || u == '~') {
            if (!ausgabe_zeichen(out, p, max, (char)u)) return;
        } else if (u == ' ') {
            if (!ausgabe_zeichen(out, p, max, '+')) return;
        } else {
            unsigned char b[4]; int nb = 0;
            if (u == '\n') { if (roh_umbruch) { b[nb++] = '\r'; } b[nb++] = '\n'; }
            else if (u == '\r') continue;
            else b[nb++] = u;          /* Werte sind UTF-8 (Nov 2026): jedes Byte wird %XX */
            for (int i = 0; i < nb; i++) {
                if (*p + 3 >= max) return;
                out[(*p)++] = '%'; out[(*p)++] = hexz[b[i] >> 4]; out[(*p)++] = hexz[b[i] & 15];
            }
        }
    }
}
static void paar(char* out, int* p, int max, const char* name, const char* wert, int area) {
    if (*p > 0) ausgabe_zeichen(out, p, max, '&');
    kodieren(out, p, max, name, 0);
    ausgabe_zeichen(out, p, max, '=');
    kodieren(out, p, max, wert, area);
}

static void daten_rek(struct dom_node* n, struct dom_node* form, struct dom_node* ausloeser, char* out, int* p, int max) {
    for (struct dom_node* k = n->erstes_kind; k; k = k->naechstes_geschwister) {
        if (k->typ != DOM_ELEMENT) continue;
        int a = f_art(k);
        if (a != F_KEINE) {
            const char* nm = attr(k, "name");
            if (nm && nm[0] && !hat_attr(k, "disabled")) {
                struct form_zustand* z = zst(k);
                if (z) {
                    if (a == F_TEXT || a == F_PASSWORT || a == F_VERSTECKT) paar(out, p, max, nm, z->wert ? z->wert : "", 0);
                    else if (a == F_AREA) paar(out, p, max, nm, z->wert ? z->wert : "", 1);
                    else if (a == F_AUSWAHL) paar(out, p, max, nm, z->wert ? z->wert : "", 0);
                    else if ((a == F_HAKEN || a == F_PUNKT) && z->checked) { const char* v = attr(k, "value"); paar(out, p, max, nm, v ? v : "on", 0); }
                    else if (a == F_KNOPF && k == ausloeser) { char b[96]; knopf_beschriftung(k, b, sizeof b); const char* v = attr(k, "value"); paar(out, p, max, nm, v ? v : b, 0); }
                }
            }
            if (a != F_AUSWAHL && a != F_AREA && a != F_KNOPF) continue;
            continue;   /* Steuerelemente haben keine eigenstaendigen Unter-Steuerelemente */
        }
        daten_rek(k, form, ausloeser, out, p, max);
    }
}

int form_daten_sammeln(struct dom_node* formular, struct dom_node* ausloeser, char* out, int max) {
    int p = 0;
    if (max < 2) return 0;
    if (formular) daten_rek(formular, formular, ausloeser, out, &p, max);
    out[p] = 0;
    return p;
}

static void zuruecksetzen_rek(struct dom_node* n) {
    for (struct dom_node* k = n->erstes_kind; k; k = k->naechstes_geschwister) {
        if (k->typ != DOM_ELEMENT) continue;
        if (f_art(k) != F_KEINE && k->form) {
            if (k->form->wert) kfree(k->form->wert);
            kfree(k->form); k->form = 0;
            zst(k);
        } else zuruecksetzen_rek(k);
    }
}
void form_zuruecksetzen(struct dom_node* formular) { if (formular) zuruecksetzen_rek(formular); }

/* ─── Zugriff fuer JavaScript (js_dom.c) ─── */
int form_ist_feld(struct dom_node* n) { return f_art(n) != F_KEINE; }
const char* form_wert_lesen(struct dom_node* n) {
    int a = f_art(n); if (a == F_KEINE) return 0;
    struct form_zustand* z = zst(n); if (!z) return 0;
    if (a == F_HAKEN || a == F_PUNKT) { const char* v = attr(n, "value"); return v ? v : "on"; }
    return z->wert ? z->wert : "";
}
int form_wert_schreiben(struct dom_node* n, const char* v) {
    int a = f_art(n); if (a == F_KEINE) return 0;
    struct form_zustand* z = zst(n); if (!z) return 0;
    if (a == F_HAKEN || a == F_PUNKT) return 0;
    if (a == F_AUSWAHL) {
        int cnt = option_zaehlen(n); char tmp[256];
        for (int i = 0; i < cnt; i++) { struct dom_node* o = option_holen(n, i); if (o && !strcmp(option_wert(o, tmp, sizeof tmp), v)) { z->auswahl = i; auswahl_uebernehmen(n); return 1; } }
        return 1;
    }
    wert_setzen(z, v); z->nutzer = 0; return 1;
}
int form_nutzer_geaendert(struct dom_node* n) { struct form_zustand* z = n->form; return z && z->nutzer; }
int form_haken_lesen(struct dom_node* n) { int a = f_art(n); if (a != F_HAKEN && a != F_PUNKT) return 0; struct form_zustand* z = zst(n); return z ? z->checked : 0; }
void form_haken_schreiben(struct dom_node* n, int v) {
    int a = f_art(n); if (a != F_HAKEN && a != F_PUNKT) return; struct form_zustand* z = zst(n); if (!z) return;
    if (a == F_PUNKT && v) { const char* nm = attr(n, "name"); if (nm && nm[0]) punkt_gruppe_abwaehlen(wurzel_von(n), form_formular_von(n), nm, n); }
    z->checked = v != 0;
}
int form_auswahl_lesen(struct dom_node* n) { if (f_art(n) != F_AUSWAHL) return -1; struct form_zustand* z = zst(n); return z ? z->auswahl : -1; }
void form_auswahl_schreiben(struct dom_node* n, int i) { if (f_art(n) != F_AUSWAHL) return; struct form_zustand* z = zst(n); if (!z) return; int cnt = option_zaehlen(n); if (i < 0 || i >= cnt) return; z->auswahl = i; auswahl_uebernehmen(n); }
