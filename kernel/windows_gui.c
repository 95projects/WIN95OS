/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
/* Windows-Laufzeit, Stufe 3: user32 — Fensterklassen, Fenster, Nachrichten, Zeitgeber, Eingabe.
 * Die Aufrufe, die Fensterprozeduren ansprechen (CreateWindowEx, SendMessage, DispatchMessage, DefWindowProc, DestroyWindow),
 * liegen in der Hilfs-DLL (gui.c); der Kern liefert die Bausteine (w95k_*) und alles, was keine Rueckrufe braucht. */
#include "windows_gui.h"
#include "task.h"
#include "timer.h"
#include "string.h"
#include "serial.h"
#include "smp_lock.h"
#include "heap.h"
#include "wm.h"
#include "mouse.h"
#include "keyboard.h"
#include "framebuffer.h"

#define A(n) { #n, f_##n, 0 }
#define AL(n, fn) { #n, fn, 0 }
#define P9  (*(uint64_t*)(f->rsp + 0x48))
#define P10 (*(uint64_t*)(f->rsp + 0x50))
#define WM_COMMAND 0x111
#define WM_NULL 0
#define WM_DESTROY 2
#define WM_SIZE 5
#define WM_SETFOCUS 7
#define WM_KILLFOCUS 8
#define WM_PAINT 0xF
#define WM_CLOSE 0x10
#define WM_QUIT 0x12
#define WM_ERASEBKGND 0x14
#define WM_ACTIVATE 6
#define WM_SETCURSOR 0x20
#define WM_KEYDOWN 0x100
#define WM_KEYUP 0x101
#define WM_CHAR 0x102
#define WM_TIMER 0x113
#define WM_MOUSEMOVE 0x200
#define WM_LBUTTONDOWN 0x201
#define WM_LBUTTONUP 0x202
#define WM_RBUTTONDOWN 0x204
#define WM_RBUTTONUP 0x205
#define WM_MOUSEWHEEL 0x20A
#define WM_MOVE 3
static int wl(struct w_proz* w, uint64_t p, uint64_t n) { return w_uok(w, p, n); }

/* ───── Zustand ───── */
static struct { struct w_proz* w; int wnd; } wmmap[WM_MAX_WINDOWS];

struct w_gui* w_gui_hol(struct w_proz* w, int anlegen) {
    if (w->gui || !anlegen) return w->gui;
    struct w_gui* g = kmalloc(sizeof *g); if (!g) return 0;
    memset(g, 0, sizeof *g); g->focus = g->active = g->capture = -1; g->mouse_wnd = -1;
    w->gui = g; gdi_init(g);
    return g;
}
void w_gui_frei(struct w_proz* w) {
    struct w_gui* g = w->gui; if (!g) return;
    for (int i = 0; i < WM_MAX_WINDOWS; i++) if (wmmap[i].w == w) wmmap[i].w = 0;
    for (int i = 0; i < GW_MAXWND; i++) if (g->wnd[i].used && g->wnd[i].wm >= 0) gui_w_weg(g->wnd[i].wm);
    for (int i = 0; i < GW_MAXOBJ; i++) if (g->obj[i].pal) kfree(g->obj[i].pal);
    for (int i = 0; i < GW_MAXWND; i++) if (g->wnd[i].mbar) { kfree(g->wnd[i].mbar); g->wnd[i].mbar = 0; }
    kfree(g); w->gui = 0;
}
/* Fenster-Handle = Platz + Generation (Bits 20..30). Vorher war das Handle nur der Platz: ein zerstoertes Fenster und das naechste
 * neue im selben Platz hatten dasselbe Handle. Der NSIS-Installer zerstoert die alte Seite ueber ihr gemerktes Handle - und traf so die
 * gerade erzeugte neue Seite (Steam-Installer: Sprachseite leer). Unter Windows werden Handles nicht sofort wiederverwendet. */
static uint64_t hw_g(struct w_gui* g, int i) { return GW_HWND0 + (uint64_t)i * 8 + ((uint64_t)(g ? (g->wnd[i].seq & 0x7FF) : 0) << 20); }   /* < 0x80000000: 32-Bit-Programme erweitern sonst das Vorzeichen */
#define hw(i) hw_g(g, (i))
static struct gwnd* wnd_von(struct w_gui* g, uint64_t h) {
    uint64_t lo = h & 0xFFFFF, gen = (h >> 20) & 0x7FF;
    if (!g || (h >> 32) || lo < GW_HWND0 || (lo - GW_HWND0) % 8) return 0;
    uint64_t i = (lo - GW_HWND0) / 8; if (i >= GW_MAXWND || !g->wnd[i].used || (g->wnd[i].seq & 0x7FF) != gen) return 0; return &g->wnd[i];
}
static int wnd_idx(struct w_gui* g, uint64_t h) { struct gwnd* x = wnd_von(g, h); return x ? (int)(x - g->wnd) : -1; }
static struct gwnd* wnd_hol(struct w_proz* w, uint64_t h) { struct w_gui* g = w_gui_hol(w, 0); struct gwnd* x = wnd_von(g, h); if (!x) w_fehler(w, 1400); return x; }
static int oberstes(struct w_gui* g, int i) { while (g->wnd[i].parent >= 0) i = g->wnd[i].parent; return i; }
/* Gruppenrahmen (BUTTON mit BS_GROUPBOX) ist durchsichtig: sein Inneres gehoert den Geschwisterfenstern darin. Vorher wurde es beim
 * Zeichnen geloescht und verdeckte z. B. Verzeichnisfeld und "Durchsuchen" im Steam-Installer. */
static int ist_gruppenrahmen(struct w_gui* g, struct gwnd* x) {
    if ((x->style & 0xF) != 7 || x->cls < 0) return 0;
    const char* n = g->cls[x->cls].name; const char* b = "button";
    for (int i = 0; b[i]; i++) { char c = n[i]; if (c >= 'A' && c <= 'Z') c += 32; if (c != b[i]) return 0; }
    return n[6] == 0;
}
/* Kindfenster verschwindet (zerstoert/versteckt): das oberste Fenster samt Inhalt neu zeichnen, sonst bleibt sein Bild stehen
 * (Steam-Installer: die vorige Seite schien unter der neuen durch) */
static void flaeche_neu(struct w_gui* g, int i) {
    if (g->wnd[i].parent < 0 || !g->wnd[i].visible) return;
    int t = oberstes(g, i); g->wnd[t].invalid = 1; g->wnd[t].erase = 1;
}

/* ───── Nachrichtenschlange ───── */
static uint32_t zeit_ms(void) { return (uint32_t)(timer_get_ticks() * 10); }
static void post(struct w_gui* g, uint64_t hwnd, uint32_t msg, uint64_t wp, uint64_t lp, uint32_t tid) {
    if (msg == WM_MOUSEMOVE && g->qn > 0) { struct gmsg* l = &g->q[(g->qh + g->qn - 1) % GW_MAXQ]; if (l->msg == WM_MOUSEMOVE && l->hwnd == hwnd) { l->wp = wp; l->lp = lp; return; } }
    if (g->qn >= GW_MAXQ) return;
    struct gmsg* m = &g->q[(g->qh + g->qn) % GW_MAXQ]; g->qn++;
    m->hwnd = hwnd; m->msg = msg; m->wp = wp; m->lp = lp; m->tid = tid; m->zeit = zeit_ms(); m->px = g->mx; m->py = g->my;
}
static void pos_melden(struct w_gui* g, int i, uint32_t fl);
static uint64_t lp_xy(int x, int y) { return (uint64_t)((uint16_t)y) << 16 | (uint16_t)x; }

/* Kindfenster unter dem Punkt (Zeichenflaechen-Koordinaten des Elternfensters) */
static int tiefstes(struct w_gui* g, int top, int x, int y, int* ox, int* oy) {
    int cur = top, rx = x, ry = y;
    for (;;) {
        int gef = -1;
        for (int i = GW_MAXWND - 1; i >= 0; i--) {
            struct gwnd* c = &g->wnd[i];
            if (!c->used || c->parent != cur || !c->visible || !c->enabled) continue;
            if (ist_gruppenrahmen(g, c)) continue;   /* Gruppenrahmen faengt keine Mausklicks (HTTRANSPARENT) */
            if (rx >= c->x && ry >= c->y && rx < c->x + c->w && ry < c->y + c->h) { gef = i; break; }
        }
        if (gef < 0) break;
        rx -= g->wnd[gef].x; ry -= g->wnd[gef].y; cur = gef;
    }
    *ox = rx; *oy = ry; return cur;
}

/* ───── Ereignisse vom Fenstermanager ───── */
static int vk_von_taste(int p, int* zeichen) {
    *zeichen = 0;
    switch (p) {
    case 0x1C: return 0x26; case 0x1D: return 0x28; case 0x1E: return 0x25; case 0x1F: return 0x27;
    case 0x01: return 0x24; case 0x02: return 0x23; case 0x03: return 0x2D; case 0x7F: return 0x2E;
    case 8: *zeichen = 8; return 8; case 9: *zeichen = 9; return 9; case 27: *zeichen = 27; return 27;
    case 10: case 13: *zeichen = 13; return 13; case 32: *zeichen = 32; return 32;
    }
    if (p >= 0x0E && p <= 0x19) return 0x70 + (p - 0x0E);
    if (p >= 'a' && p <= 'z') { *zeichen = p; return p - 32; }
    if (p >= 'A' && p <= 'Z') { *zeichen = p; return p; }
    if (p >= '0' && p <= '9') { *zeichen = p; return p; }
    if (p >= 32 && p < 127) {
        *zeichen = p;
        switch (p) { case ',': return 0xBC; case '.': return 0xBE; case '-': return 0xBD; case '+': return 0xBB; case '=': return 0xBB; case ';': return 0xBA; case '/': return 0xBF; case '\'': return 0xDE; case '[': return 0xDB; case ']': return 0xDD; case '\\': return 0xDC; case '`': return 0xC0; }
        return 0;
    }
    if (p >= 128) { *zeichen = p; return 0; }
    return 0;
}
static void ev_cb(int win, int type, int p1, int p2) {
    kernel_lock();
    struct w_proz* w = wmmap[win].w; struct w_gui* g = w ? w->gui : 0;
    if (!g) { kernel_unlock(); return; }
    int top = wmmap[win].wnd; struct gwnd* tw = &g->wnd[top];
    int32_t ox, oy; wm_client_offset(win, &ox, &oy);
    struct window* mw = wm_get_window(win);
    int cx = p1 - ox, cy = p2 - oy;
    if (mw && (type == WM_EVENT_CLICK || type == WM_EVENT_MOVE || type == WM_EVENT_RKLICK || type == WM_EVENT_SCROLL)) { }
    if (type == WM_EVENT_CLICK || type == WM_EVENT_MOVE || type == WM_EVENT_RKLICK) {
        if (mw) { g->mx = mw->x + p1; g->my = mw->y + p2; }
        int rx, ry; int t = tiefstes(g, top, cx, cy, &rx, &ry);
        if (g->capture >= 0 && g->wnd[g->capture].used && type == WM_EVENT_MOVE) t = g->capture;
        uint32_t tid = g->wnd[t].owner;
        if (type == WM_EVENT_MOVE) post(g, hw(t), WM_MOUSEMOVE, (g->mouse_down ? 1 : 0), lp_xy(rx, ry), tid);
        else if (type == WM_EVENT_CLICK) {
            { serial_debug_print("[gui] Klick -> Fenster "); serial_debug_put_hex((uint64_t)t, 4); serial_debug_print("\n"); }
            if (g->focus != t) { int alt = g->focus; g->focus = t; if (alt >= 0 && g->wnd[alt].used) post(g, hw(alt), WM_KILLFOCUS, hw(t), 0, g->wnd[alt].owner); post(g, hw(t), WM_SETFOCUS, 0, 0, tid); }
            g->mouse_down = 1; g->mouse_wnd = t; post(g, hw(t), WM_LBUTTONDOWN, 1, lp_xy(rx, ry), tid);
        } else {
            wm_rklick_beanspruchen();
            post(g, hw(t), WM_RBUTTONDOWN, 2, lp_xy(rx, ry), tid); post(g, hw(t), WM_RBUTTONUP, 0, lp_xy(rx, ry), tid);
        }
    } else if (type == WM_EVENT_KEY) {
        int zch, vk = vk_von_taste(p1, &zch);
        int t = g->focus >= 0 && g->wnd[g->focus].used ? g->focus : top; uint32_t tid = g->wnd[t].owner;
        { serial_debug_print("[gui] Taste -> Fenster "); serial_debug_put_hex((uint64_t)t, 4); serial_debug_print(" Fokus "); serial_debug_put_hex((uint64_t)(g->focus + 1), 2); serial_debug_print(" oberstes "); serial_debug_put_hex((uint64_t)top, 4); serial_debug_print("\n"); }
        if (keyboard_ctrl_gehalten()) g->keyzeit[0x11] = timer_get_ticks() + 60; if (keyboard_shift_gehalten()) g->keyzeit[0x10] = timer_get_ticks() + 60;
        if (vk) { g->keyzeit[vk & 255] = timer_get_ticks() + 12; uint64_t lp = 1 | ((uint64_t)(vk & 0xFF) << 16); post(g, hw(t), WM_KEYDOWN, (uint64_t)vk, lp, tid); }
        if (zch) { int c = zch; if (keyboard_ctrl_gehalten() && c >= 'a' && c <= 'z') c = c - 'a' + 1; post(g, hw(t), WM_CHAR, (uint64_t)c, 1, tid); }
        if (vk) post(g, hw(t), WM_KEYUP, (uint64_t)vk, 0xC0000001ULL | ((uint64_t)(vk & 0xFF) << 16), tid);
    } else if (type == WM_EVENT_CLOSE) post(g, hw(top), WM_CLOSE, 0, 0, tw->owner);
    else if (type == WM_EVENT_FOCUS) { int ft = top; if (g->focus >= 0 && g->wnd[g->focus].used && oberstes(g, g->focus) == top) ft = g->focus; else g->focus = top; g->active = top; post(g, hw(top), WM_ACTIVATE, 1, 0, tw->owner); post(g, hw(ft), WM_SETFOCUS, 0, 0, tw->owner); }
    else if (type == WM_EVENT_UNFOCUS) { int ft = top; if (g->focus >= 0 && g->wnd[g->focus].used && oberstes(g, g->focus) == top) ft = g->focus; if (g->active == top) g->active = -1; post(g, hw(top), WM_ACTIVATE, 0, 0, tw->owner); post(g, hw(ft), WM_KILLFOCUS, 0, 0, tw->owner); }
    else if (type == WM_EVENT_SCROLL) {
        int delta = -p1 * 120; post(g, hw(g->focus >= 0 ? g->focus : top), WM_MOUSEWHEEL, (uint64_t)(uint32_t)((uint16_t)delta) << 16 | (keyboard_ctrl_gehalten() ? 8 : 0), lp_xy(g->mx, g->my), tw->owner);
    }
    kernel_unlock();
}
static void redraw_cb(int win, int bw, int bh) {
    kernel_lock();
    struct w_proz* w = wmmap[win].w; struct w_gui* g = w ? w->gui : 0;
    if (g) {
        int top = wmmap[win].wnd; struct gwnd* tw = &g->wnd[top];
        int alt_w = tw->cw, alt_h = tw->ch; tw->cw = bw; tw->ch = bh; tw->invalid = 1; tw->erase = 1;
        if (alt_w != bw || alt_h != bh) { post(g, hw(top), WM_SIZE, 0, lp_xy(bw, bh), tw->owner); post(g, hw(top), 0x47, 0x16, 0, tw->owner); }   /* + WM_WINDOWPOSCHANGED (NOMOVE) */
    }
    kernel_unlock();
}

/* ───── Fensterklassen ───── */
static int name_lesen(struct w_proz* w, uint64_t p, int wide, char* out, int max) {
    if (p < 0x10000) { out[0] = '#'; int v = (int)p, n = 1; char t[8]; int k = 0; do { t[k++] = (char)('0' + v % 10); v /= 10; } while (v); while (k) out[n++] = t[--k]; out[n] = 0; return n; }
    return wide ? w_wstr(w, p, out, max) : w_str(w, p, out, max);
}
static int cls_suche(struct w_gui* g, const char* n) {
    /* Atom (MAKEINTATOM des Rueckgabewerts von RegisterClass, 0xC000 + Index): name_lesen liefert dafuer "#<Zahl>" */
    if (n[0] == '#') { int v = 0; for (const char* q = n + 1; *q >= '0' && *q <= '9'; q++) v = v * 10 + (*q - '0');
                       if (v >= 0xC000 && v < 0xC000 + GW_MAXCLS && g->cls[v - 0xC000].used) return v - 0xC000; }
    for (int i = 0; i < GW_MAXCLS; i++) if (g->cls[i].used && w_gleich_i(g->cls[i].name, n)) return i;
    return -1;
}
static uint64_t reg_core(struct w_proz* w, uint64_t wc, int ex, int wide) {
    struct w_gui* g = w_gui_hol(w, 1); if (!g || !wl(w, wc, ex ? 80 : 72)) { w_fehler(w, 87); return 0; }
    char n[64]; if (name_lesen(w, w->pe32 ? (uint64_t)*(uint32_t*)(wc + (ex ? 40 : 36)) : *(uint64_t*)(wc + 64), wide, n, sizeof n) < 0) { w_fehler(w, 87); return 0; }
    int i = cls_suche(g, n); if (i >= 0) { w_fehler(w, 1410); return 0; }
    for (int k = 0; k < GW_MAXCLS; k++) if (!g->cls[k].used) { i = k; break; }
    if (i < 0) { w_fehler(w, 8); return 0; }
    struct gcls* c = &g->cls[i]; memset(c, 0, sizeof *c); c->used = 1; w_kopie(c->name, sizeof c->name, n);
    if (w->pe32) {   /* WNDCLASS(EX) 32-Bit-Layout */
        const uint8_t* q = (const uint8_t*)wc + (ex ? 4 : 0);
        c->style = *(uint32_t*)q; c->proc = *(uint32_t*)(q + 4); c->cbwnd = *(int32_t*)(q + 12); if (c->cbwnd > 64) c->cbwnd = 64;
        c->hinst = *(uint32_t*)(q + 16); c->icon = *(uint32_t*)(q + 20); c->cursor = *(uint32_t*)(q + 24); c->bg = *(uint32_t*)(q + 28); c->menu = *(uint32_t*)(q + 32); c->menu_wide = wide;
        return 0xC000u + (uint64_t)i;
    }
    c->style = *(uint32_t*)wc; c->proc = *(uint64_t*)(wc + 8); c->cbwnd = *(int32_t*)(wc + 20); if (c->cbwnd > 64) c->cbwnd = 64;
    c->hinst = *(uint64_t*)(wc + 24); c->icon = *(uint64_t*)(wc + 32); c->cursor = *(uint64_t*)(wc + 40); c->bg = *(uint64_t*)(wc + 48); c->menu = *(uint64_t*)(wc + 56); c->menu_wide = wide;
    return 0xC000u + (uint64_t)i;
}
static uint64_t f_RegisterClassW(struct w_proz* w, struct interrupt_frame* f) { return reg_core(w, P1, 0, 1); }
static uint64_t f_RegisterClassA(struct w_proz* w, struct interrupt_frame* f) { return reg_core(w, P1, 0, 0); }
static uint64_t f_RegisterClassExW(struct w_proz* w, struct interrupt_frame* f) { return reg_core(w, P1, 1, 1); }
static uint64_t f_RegisterClassExA(struct w_proz* w, struct interrupt_frame* f) { return reg_core(w, P1, 1, 0); }
static uint64_t unreg_core(struct w_proz* w, struct interrupt_frame* f, int wide) {
    struct w_gui* g = w_gui_hol(w, 1); char n[64]; if (!g || name_lesen(w, P1, wide, n, sizeof n) < 0) return 0;
    int i = cls_suche(g, n); if (i < 0) { w_fehler(w, 1411); return 0; } g->cls[i].used = 0; return 1;
}
static uint64_t f_UnregisterClassW(struct w_proz* w, struct interrupt_frame* f) { return unreg_core(w, f, 1); }
static uint64_t f_UnregisterClassA(struct w_proz* w, struct interrupt_frame* f) { return unreg_core(w, f, 0); }
static uint64_t getclass_core(struct w_proz* w, struct interrupt_frame* f, int wide) {   /* (hinst, name, *wndclass) */
    struct w_gui* g = w_gui_hol(w, 1); char n[64]; if (!g || name_lesen(w, P2, wide, n, sizeof n) < 0 || !wl(w, P3, 72)) return 0;
    int i = cls_suche(g, n); if (i < 0) { w_fehler(w, 1411); return 0; }
    uint8_t* d = (uint8_t*)P3; memset(d, 0, w->pe32 ? 48 : 72); struct gcls* c = &g->cls[i];
    if (w->pe32) { *(uint32_t*)d = c->style; *(uint32_t*)(d + 4) = (uint32_t)c->proc; *(int32_t*)(d + 12) = c->cbwnd; *(uint32_t*)(d + 16) = (uint32_t)c->hinst; *(uint32_t*)(d + 20) = (uint32_t)c->icon; *(uint32_t*)(d + 24) = (uint32_t)c->cursor; *(uint32_t*)(d + 28) = (uint32_t)c->bg; *(uint32_t*)(d + 36) = (uint32_t)P2; return 0xC000u + (uint64_t)i; }
    *(uint32_t*)d = c->style; *(uint64_t*)(d + 8) = c->proc; *(int32_t*)(d + 20) = c->cbwnd; *(uint64_t*)(d + 24) = c->hinst; *(uint64_t*)(d + 32) = c->icon; *(uint64_t*)(d + 40) = c->cursor; *(uint64_t*)(d + 48) = c->bg; *(uint64_t*)(d + 64) = P2;
    return 0xC000u + (uint64_t)i;
}
static uint64_t f_GetClassInfoW(struct w_proz* w, struct interrupt_frame* f) { return getclass_core(w, f, 1); }
static uint64_t f_GetClassInfoA(struct w_proz* w, struct interrupt_frame* f) { return getclass_core(w, f, 0); }

/* ───── Fenster ───── */
static int ncasc;
struct mbar_blk { struct wm_menubar bar; char pool[8192]; int pn; };
static void menu_cb(int win, int item);
extern int linux_seriell_spiegeln;
/* WM-Fenster eines Hauptfensters anlegen / entfernen (Fenster ohne WS_VISIBLE bekommen erst beim Anzeigen eins) */
static int top_wm_anlegen(struct w_proz* w, struct w_gui* g, int wi) {
    struct gwnd* x = &g->wnd[wi]; if (x->wm >= 0) return 1;
    int ww = x->w, hh = x->h, cx = x->x, cy = x->y;
    int wm = gui_w_fenster(x->text[0] ? x->text : "Fenster", cx, cy, ww, hh, task_current_id(), ev_cb, redraw_cb);
    if (wm < 0) return 0;
    x->wm = wm; wmmap[wm].w = w; wmmap[wm].wnd = wi; x->cw = ww - GW_FRAME_X; x->ch = hh - GW_FRAME_Y;
    x->invalid = 1; x->erase = 1;
    if (x->mbar) wm_set_menubar(wm, &((struct mbar_blk*)x->mbar)->bar, menu_cb);
    if (g->active < 0) g->active = wi; if (g->focus < 0) g->focus = wi;
    return 1;
}
static void top_wm_weg(struct w_gui* g, int wi) {
    struct gwnd* x = &g->wnd[wi]; if (x->wm < 0) return;
    gui_w_weg(x->wm); wmmap[x->wm].w = 0; x->wm = -1;
}
/* Fenster-Handles sind systemweit eindeutig (wie unter Windows): die Generation kommt aus einem gemeinsamen Zaehler und wird
 * uebersprungen, solange ein anderer Prozess im selben Platz ein Fenster mit derselben Generation hat. Vorher zaehlte jeder
 * Prozess fuer sich - zwei Prozesse hatten dann dieselben Handle-Werte (Chromium gibt Fenster-Handles an seine Kindprozesse). */
static uint32_t g_wseq;
static uint32_t wseq_neu(int wi) {
    extern struct w_proz* w_proz_nr(int i);
    for (int versuch = 0; versuch < 0x800; versuch++) {
        uint32_t s = ++g_wseq; if (!(s & 0x7FF)) s = ++g_wseq;
        int belegt = 0;
        for (int p = 0; p < W_MAXPROZ && !belegt; p++) { struct w_proz* q = w_proz_nr(p); struct w_gui* og = q ? q->gui : 0; if (og && og->wnd[wi].used && (og->wnd[wi].seq & 0x7FF) == (s & 0x7FF)) belegt = 1; }
        if (!belegt) return s;
    }
    return ++g_wseq;
}
static uint64_t f_w95k_CreateWindowRaw(struct w_proz* w, struct interrupt_frame* f) {   /* (CREATESTRUCT*, wide) */
    struct w_gui* g = w_gui_hol(w, 1); if (!g || !wl(w, P1, w->pe32 ? 48 : 80)) { w_fehler(w, 87); return 0; }
    uint8_t* cs = (uint8_t*)P1; int wide = (int)P2;
    uint8_t cs64[80];
    if (w->pe32) {   /* CREATESTRUCT 32-Bit -> 64-Bit-Darstellung */
        const uint8_t* q = cs; memset(cs64, 0, sizeof cs64);
        *(uint64_t*)(cs64 + 0) = *(uint32_t*)(q + 0); *(uint64_t*)(cs64 + 8) = *(uint32_t*)(q + 4); *(uint64_t*)(cs64 + 16) = *(uint32_t*)(q + 8); *(uint64_t*)(cs64 + 24) = *(uint32_t*)(q + 12);
        *(int32_t*)(cs64 + 32) = *(int32_t*)(q + 16); *(int32_t*)(cs64 + 36) = *(int32_t*)(q + 20); *(int32_t*)(cs64 + 40) = *(int32_t*)(q + 24); *(int32_t*)(cs64 + 44) = *(int32_t*)(q + 28);
        *(uint32_t*)(cs64 + 48) = *(uint32_t*)(q + 32); *(uint64_t*)(cs64 + 56) = *(uint32_t*)(q + 36); *(uint64_t*)(cs64 + 64) = *(uint32_t*)(q + 40); *(uint32_t*)(cs64 + 72) = *(uint32_t*)(q + 44);
        cs = cs64;
    }
    char cn[64]; if (name_lesen(w, *(uint64_t*)(cs + 64), wide, cn, sizeof cn) < 0) { w_fehler(w, 87); return 0; }
    int ci = cls_suche(g, cn); if (ci < 0) { w_fehler(w, 1407); return 0; }
    int wi = -1; for (int i = 0; i < GW_MAXWND; i++) if (!g->wnd[i].used) { wi = i; break; }
    if (wi < 0) { w_fehler(w, 1158); return 0; }
    struct gwnd* x = &g->wnd[wi]; memset(x, 0, sizeof *x);
    uint32_t sq = wseq_neu(wi); memset(x, 0, sizeof *x); x->used = 1; x->seq = sq; x->cls = ci; x->wm = -1; x->parent = -1; x->proc = g->cls[ci].proc; x->owner_wnd = -1;
    x->style = *(uint32_t*)(cs + 48); x->exstyle = *(uint32_t*)(cs + 72); x->hinst = *(uint64_t*)(cs + 8); x->id = *(uint64_t*)(cs + 16);
    x->owner = w_tid_aktuell(); x->enabled = 1; x->visible = (x->style & 0x10000000) != 0;
    if (*(uint64_t*)(cs + 56)) { if (wide) w_wstr(w, *(uint64_t*)(cs + 56), x->text, sizeof x->text); else w_str(w, *(uint64_t*)(cs + 56), x->text, sizeof x->text); }
    int cx = *(int32_t*)(cs + 44), cy = *(int32_t*)(cs + 40), ww = *(int32_t*)(cs + 36), hh = *(int32_t*)(cs + 32);
    uint64_t par = *(uint64_t*)(cs + 24); int pi = par ? wnd_idx(g, par) : -1; x->owner_wnd = pi;
    if ((x->style & 0x40000000) && pi >= 0) {   /* WS_CHILD */
        x->parent = pi; x->x = cx == (int)0x80000000 ? 0 : cx; x->y = cy == (int)0x80000000 ? 0 : cy; x->w = ww == (int)0x80000000 ? 100 : ww; x->h = hh == (int)0x80000000 ? 20 : hh;
        x->cw = x->w; x->ch = x->h; x->visible = (x->style & 0x10000000) != 0; x->invalid = 1; x->erase = 1;
    } else {
        if (ww == (int)0x80000000 || ww <= 0) ww = 480; if (hh == (int)0x80000000 || hh <= 0) hh = 360;
        if (cx == (int)0x80000000) { cx = 40 + (ncasc % 8) * 24; cy = 30 + (ncasc % 8) * 24; ncasc++; } else if (cy == (int)0x80000000) cy = 30;
        if (cx < 0) cx = 0; if (cy < 0) cy = 0;
        if (ww > (int)fb_get_width()) ww = (int)fb_get_width(); if (hh > (int)fb_get_height() - 28) hh = (int)fb_get_height() - 28;
        x->x = cx; x->y = cy; x->w = ww; x->h = hh; x->cw = ww - GW_FRAME_X; x->ch = hh - GW_FRAME_Y; x->invalid = 1; x->erase = 1;
        if (x->style & 0x10000000) {   /* WS_VISIBLE: sofort ein Fenster; sonst erst beim Anzeigen */
            if (!top_wm_anlegen(w, g, wi)) { x->used = 0; w_fehler(w, 8); return 0; }
            x->visible = 1;
        } else x->visible = 0;
        extern int linux_seriell_spiegeln;   /* Diagnose: oberste Fenster mit Klasse und Titel auf die serielle Schnittstelle */
        if (linux_seriell_spiegeln) { serial_debug_print("[windows] Fenster: "); serial_debug_print(cn); serial_debug_print(" \""); serial_debug_print(x->text); serial_debug_print(x->visible ? "\" sichtbar\n" : "\" unsichtbar\n"); }
    }
    return hw(wi);
}
static void ziel_zerstoeren(struct w_gui* g, int i) {
    flaeche_neu(g, i);
    for (int c = 0; c < GW_MAXWND; c++) if (g->wnd[c].used && g->wnd[c].parent == i) ziel_zerstoeren(g, c);
    struct gwnd* x = &g->wnd[i];
    if (x->wm >= 0) { gui_w_weg(x->wm); wmmap[x->wm].w = 0; }
    for (int t = 0; t < GW_MAXTMR; t++) if (g->tmr[t].used && g->tmr[t].hwnd == hw(i)) g->tmr[t].used = 0;
    if (g->focus == i) g->focus = -1; if (g->active == i) g->active = -1; if (g->capture == i) g->capture = -1; if (g->mouse_wnd == i) g->mouse_wnd = -1;
    /* anstehende Nachrichten dieses Fensters verwerfen */
    int n = 0; for (int k = 0; k < g->qn; k++) { struct gmsg* m = &g->q[(g->qh + k) % GW_MAXQ]; if (m->hwnd != hw(i)) g->q[(g->qh + n++) % GW_MAXQ] = *m; } g->qn = n;
    if (x->mbar) { kfree(x->mbar); x->mbar = 0; }
    x->used = 0;
}
static uint64_t f_w95k_DestroyRaw(struct w_proz* w, struct interrupt_frame* f) { struct w_gui* g = w_gui_hol(w, 0); int i = wnd_idx(g, P1); if (i < 0) { w_fehler(w, 1400); return 0; } ziel_zerstoeren(g, i); return 1; }
static uint64_t f_w95k_ClassMenu(struct w_proz* w, struct interrupt_frame* f) {   /* (hwnd, int* wide) -> Menuename/-ID der Klasse oder 0 */
    struct w_gui* g = w_gui_hol(w, 0); struct gwnd* x = wnd_von(g, P1); if (!x || !g->cls[x->cls].menu) return 0;
    if (P2 && wl(w, P2, 4)) *(int*)P2 = g->cls[x->cls].menu_wide; return g->cls[x->cls].menu;
}
static uint64_t f_w95k_WndProc(struct w_proz* w, struct interrupt_frame* f) { struct w_gui* g = w_gui_hol(w, 0); struct gwnd* x = wnd_von(g, P1); return x ? x->proc : 0; }
static uint64_t f_w95k_ChildList(struct w_proz* w, struct interrupt_frame* f) {   /* (hwnd, buf, max): Kindfenster eintragen */
    struct w_gui* g = w_gui_hol(w, 0); if (!g || !wl(w, P2, P3 * (w->pe32 ? 4 : 8))) return 0; int n = 0;
    int i = P1 == 0x10 ? -1 : wnd_idx(g, P1); if (i < 0 && P1 != 0x10) return 0;   /* Desktop (0x10): die obersten Fenster des Programms, aktives zuletzt (WindowFromPoint) */
    for (int c = 0; c < GW_MAXWND && n < (int)P3; c++) if (g->wnd[c].used && g->wnd[c].parent == i && !(i < 0 && c == g->active)) { if (w->pe32) ((uint32_t*)P2)[n++] = (uint32_t)hw(c); else ((uint64_t*)P2)[n++] = hw(c); }
    if (i < 0 && g->active >= 0 && g->wnd[g->active].used && g->wnd[g->active].parent < 0 && n < (int)P3) { if (w->pe32) ((uint32_t*)P2)[n++] = (uint32_t)hw(g->active); else ((uint64_t*)P2)[n++] = hw(g->active); }
    return (uint64_t)n;
}
static uint64_t f_w95k_PaintPending(struct w_proz* w, struct interrupt_frame* f) { struct w_gui* g = w_gui_hol(w, 0); struct gwnd* x = wnd_von(g, P1); return x && x->invalid; }
static uint64_t f_w95k_SetWndProc(struct w_proz* w, struct interrupt_frame* f) { struct w_gui* g = w_gui_hol(w, 0); struct gwnd* x = wnd_von(g, P1); if (!x) return 0; uint64_t o = x->proc; x->proc = P2; return o; }
static uint64_t f_IsWindow(struct w_proz* w, struct interrupt_frame* f) { struct w_gui* g = w_gui_hol(w, 0); return wnd_von(g, P1) != 0; }
static uint64_t f_IsWindowVisible(struct w_proz* w, struct interrupt_frame* f) { struct w_gui* g = w_gui_hol(w, 0); struct gwnd* x = wnd_von(g, P1); return x && x->visible && gui_kette_sichtbar(g, (int)(x - g->wnd)); }
static uint64_t f_IsIconic(struct w_proz* w, struct interrupt_frame* f) { struct w_gui* g = w_gui_hol(w, 0); struct gwnd* x = wnd_von(g, P1); return x && x->iconic; }
static uint64_t f_IsZoomed(struct w_proz* w, struct interrupt_frame* f) { struct w_gui* g = w_gui_hol(w, 0); struct gwnd* x = wnd_von(g, P1); return x && x->zoomed; }
static uint64_t f_IsWindowEnabled(struct w_proz* w, struct interrupt_frame* f) { struct w_gui* g = w_gui_hol(w, 0); struct gwnd* x = wnd_von(g, P1); return x && x->enabled; }
static uint64_t f_EnableWindow(struct w_proz* w, struct interrupt_frame* f) {
    struct gwnd* x = wnd_hol(w, P1); if (!x) return 0; int alt = !x->enabled; x->enabled = P2 != 0;
    /* Zustand geaendert: neu zeichnen (grau/aktiv), wie unter Windows. Sonst bleibt ein wieder freigegebenes Element grau
     * stehen, bis zufaellig etwas anderes es neu zeichnet (Rufus: "Startart"/"AUSWAHL" nach dem Schreiben). */
    if (alt != !x->enabled) {
        struct w_gui* g = w_gui_hol(w, 0);
        x->invalid = 1; x->erase = 1;
        if (g && x->parent >= 0) g->wnd[oberstes(g, (int)(x - g->wnd))].invalid = 1;
    }
    return (uint64_t)alt;
}
static uint64_t f_ShowWindow(struct w_proz* w, struct interrupt_frame* f) {
    struct gwnd* x = wnd_hol(w, P1); if (!x) return 0; struct w_gui* g = w->gui;
    int alt = x->visible; int cmd = (int)P2;
    int istop = x->parent < 0;
    if (cmd == 0) { flaeche_neu(g, (int)(x - g->wnd)); x->visible = 0; if (istop && x->wm >= 0) top_wm_weg(g, (int)(x - g->wnd)); }
    else { x->visible = 1; if (istop && x->wm < 0) top_wm_anlegen(w, g, (int)(x - g->wnd)); if (cmd == 2 || cmd == 6 || cmd == 7) { x->iconic = 1; if (x->wm >= 0) wm_minimize_window(x->wm); } else { x->iconic = 0; x->invalid = 1; x->erase = 1; if (x->wm >= 0) wm_focus_window(x->wm); } if (cmd == 3) x->zoomed = 1; else if (cmd == 1 || cmd == 9) x->zoomed = 0; }
    if (cmd != 0) { int me = (int)(x - g->wnd); for (int k = 0; k < GW_MAXWND; k++) { if (!g->wnd[k].used || k == me) continue; int p = g->wnd[k].parent, n = 0; while (p >= 0 && p != me && n++ < GW_MAXWND) p = g->wnd[p].parent; if (p == me) { g->wnd[k].invalid = 1; g->wnd[k].erase = 1; } } }
    /* WM_SHOWWINDOW / WM_WINDOWPOSCHANGED schickt ShowWindow in der Hilfs-DLL sofort (gui.c): Tk braucht sie waehrend des Aufrufs */
    (void)g; return (uint64_t)alt;
}
/* Desktop-Fenster (GetDesktopWindow() = 0x10): der ganze Bildschirm, wie unter Windows. Programme zentrieren daran
 * (Rufus: CenterDialog ohne Eltern) - ohne Antwort rechneten sie mit einem unbeschriebenen Rechteck. */
static int desktop_rect(uint64_t h, struct w_proz* w, uint64_t p) {
    if (h != 0x10 || !wl(w, p, 16)) return 0;
    int32_t* r = (int32_t*)p; r[0] = 0; r[1] = 0; r[2] = (int32_t)fb_get_width(); r[3] = (int32_t)fb_get_height(); return 1;
}
static uint64_t f_GetClientRect(struct w_proz* w, struct interrupt_frame* f) {
    if (desktop_rect(P1, w, P2)) return 1;
    struct gwnd* x = wnd_hol(w, P1); if (!x || !wl(w, P2, 16)) return 0;
    if (x->wm >= 0) { int32_t cx, cy; uint32_t cw, ch; wm_get_client_rect(x->wm, &cx, &cy, &cw, &ch); x->cw = (int)cw - 4; x->ch = (int)ch - 4; }
    int32_t* r = (int32_t*)P2; r[0] = 0; r[1] = 0; r[2] = x->cw; r[3] = x->ch; return 1;
}
static void bildschirm_ursprung(struct w_gui* g, int i, int* sx, int* sy) {
    int ax = 0, ay = 0; int cur = i;
    while (g->wnd[cur].parent >= 0) { ax += g->wnd[cur].x; ay += g->wnd[cur].y; cur = g->wnd[cur].parent; }
    int ox = 5, oy = 23; if (g->wnd[cur].wm >= 0) { struct window* mw = wm_get_window(g->wnd[cur].wm); int32_t a, b; wm_client_offset(g->wnd[cur].wm, &a, &b); if (mw) { ox = mw->x + a; oy = mw->y + b; } }
    *sx = ox + ax; *sy = oy + ay;
}
static uint64_t f_GetWindowRect(struct w_proz* w, struct interrupt_frame* f) {
    if (desktop_rect(P1, w, P2)) return 1;
    struct gwnd* x = wnd_hol(w, P1); if (!x || !wl(w, P2, 16)) return 0; struct w_gui* g = w->gui; int32_t* r = (int32_t*)P2;
    if (x->wm >= 0) { struct window* mw = wm_get_window(x->wm); if (mw) { x->x = mw->x; x->y = mw->y; x->w = (int)mw->width; x->h = (int)mw->height; } r[0] = x->x; r[1] = x->y; r[2] = x->x + x->w; r[3] = x->y + x->h; }
    else { int sx, sy; bildschirm_ursprung(g, (int)(x - g->wnd), &sx, &sy); r[0] = sx; r[1] = sy; r[2] = sx + x->w; r[3] = sy + x->h; }
    return 1;
}
static uint64_t f_ClientToScreen(struct w_proz* w, struct interrupt_frame* f) { struct gwnd* x = wnd_hol(w, P1); if (!x || !wl(w, P2, 8)) return 0; struct w_gui* g = w->gui; int sx, sy; bildschirm_ursprung(g, (int)(x - g->wnd), &sx, &sy); ((int32_t*)P2)[0] += sx; ((int32_t*)P2)[1] += sy; return 1; }
static uint64_t f_ScreenToClient(struct w_proz* w, struct interrupt_frame* f) { struct gwnd* x = wnd_hol(w, P1); if (!x || !wl(w, P2, 8)) return 0; struct w_gui* g = w->gui; int sx, sy; bildschirm_ursprung(g, (int)(x - g->wnd), &sx, &sy); ((int32_t*)P2)[0] -= sx; ((int32_t*)P2)[1] -= sy; return 1; }
static void groesse_gemeldet(struct w_gui* g, int i) { struct gwnd* x = &g->wnd[i]; if (x->wm >= 0) { int32_t cx, cy; uint32_t cw, ch; wm_get_client_rect(x->wm, &cx, &cy, &cw, &ch); x->cw = (int)cw - 4; x->ch = (int)ch - 4; } else { x->cw = x->w; x->ch = x->h; } x->invalid = 1; x->erase = 1; post(g, hw(i), WM_SIZE, 0, lp_xy(x->cw, x->ch), x->owner); }
/* WM_WINDOWPOSCHANGED (0x47): Tk richtet danach sein Inhaltsfenster im Rahmenfenster aus. Gepostet mit den SWP-Merkern in
 * wParam; die WINDOWPOS-Struktur fuellt nimm() erst beim Abholen (im Adressraum des Programms, mit dem aktuellen Stand). */
#define WM_WINDOWPOSCHANGED_ 0x47
static void pos_melden(struct w_gui* g, int i, uint32_t fl) { post(g, hw(i), WM_WINDOWPOSCHANGED_, fl | 0x14, 0, g->wnd[i].owner); }   /* + NOZORDER | NOACTIVATE */
static void verschieben(struct w_proz* w, struct gwnd* x, int px, int py, int pw, int ph, int move, int size) {
    struct w_gui* g = w->gui; int i = (int)(x - g->wnd); int ox = x->x, oy = x->y, ow = x->w, oh = x->h;
    if (x->wm >= 0) {
        struct window* mw = wm_get_window(x->wm); if (!mw) return;
        if (move) { mw->x = px; mw->y = py; } if (size) { mw->width = (uint32_t)(pw < 60 ? 60 : pw); mw->height = (uint32_t)(ph < 40 ? 40 : ph); }
        x->x = mw->x; x->y = mw->y; x->w = (int)mw->width; x->h = (int)mw->height; wm_mark_dirty();
    } else { if (move) { x->x = px; x->y = py; } if (size) { x->w = pw; x->h = ph; } }
    int bew = move && (x->x != ox || x->y != oy), gr = size && (x->w != ow || x->h != oh);
    if (bew) post(g, hw(i), WM_MOVE, 0, lp_xy(x->x, x->y), x->owner);
    if (gr) groesse_gemeldet(g, i);
    if (bew || gr) pos_melden(g, i, (bew ? 0 : 2) | (gr ? 0 : 1));
}
static uint64_t f_MoveWindow(struct w_proz* w, struct interrupt_frame* f) { struct gwnd* x = wnd_hol(w, P1); if (!x) return 0; verschieben(w, x, (int)P2, (int)P3, (int)P4, (int)P5, 1, 1); return 1; }
static uint64_t f_SetWindowPos(struct w_proz* w, struct interrupt_frame* f) {   /* (h, after, x, y, cx, cy, flags) */
    struct gwnd* x = wnd_hol(w, P1); if (!x) return 0; uint32_t fl = (uint32_t)P7;
    verschieben(w, x, (int)P3, (int)P4, (int)P5, (int)P6, !(fl & 2), !(fl & 1));
    /* SWP_SHOWWINDOW / SWP_HIDEWINDOW wie ShowWindow: ein oberstes Fenster braucht dafuer sein Fenster im Fenstermanager (vorher wurde
     * nur der Merker gesetzt - Steams Fenster "Updating Steam" blieb unsichtbar) */
    struct w_gui* g = w->gui; int me = (int)(x - g->wnd);
    if ((fl & 0x40) && !x->visible) { x->visible = 1; x->invalid = 1; x->erase = 1; if (x->parent < 0 && x->wm < 0) top_wm_anlegen(w, g, me); pos_melden(g, me, 0x40 | 3); }
    if ((fl & 0x80) && x->visible) { flaeche_neu(g, me); x->visible = 0; if (x->parent < 0 && x->wm >= 0) top_wm_weg(g, me); pos_melden(g, me, 0x80 | 3); }
    return 1;
}
static uint64_t f_AdjustWindowRectEx(struct w_proz* w, struct interrupt_frame* f) { if (!wl(w, P1, 16)) return 0; int32_t* r = (int32_t*)P1; if (P2 & 0x40000000) return 1; r[0] -= GW_FRAME_X / 2; r[2] += GW_FRAME_X / 2; r[1] -= GW_FRAME_Y - 5; r[3] += 5; return 1; }
static uint64_t f_AdjustWindowRect(struct w_proz* w, struct interrupt_frame* f) { return f_AdjustWindowRectEx(w, f); }
static uint64_t f_SetWindowTextW(struct w_proz* w, struct interrupt_frame* f) { struct gwnd* x = wnd_hol(w, P1); if (!x) return 0; if (P2) w_wstr(w, P2, x->text, sizeof x->text); else x->text[0] = 0; if (x->wm >= 0) wm_set_title(x->wm, x->text); return 1; }
static uint64_t f_SetWindowTextA(struct w_proz* w, struct interrupt_frame* f) { struct gwnd* x = wnd_hol(w, P1); if (!x) return 0; if (P2) w_str(w, P2, x->text, sizeof x->text); else x->text[0] = 0; if (x->wm >= 0) wm_set_title(x->wm, x->text); return 1; }
static uint64_t f_GetWindowTextW(struct w_proz* w, struct interrupt_frame* f) { struct gwnd* x = wnd_hol(w, P1); if (!x || (int)P3 <= 0 || !wl(w, P2, P3 * 2)) return 0; int n = (int)strlen(x->text); if (n > (int)P3 - 1) n = (int)P3 - 1; w_a2w(x->text, n, (uint16_t*)P2, (int)P3); ((uint16_t*)P2)[n] = 0; return (uint64_t)n; }
static uint64_t f_GetWindowTextA(struct w_proz* w, struct interrupt_frame* f) { struct gwnd* x = wnd_hol(w, P1); if (!x || (int)P3 <= 0 || !wl(w, P2, P3)) return 0; int n = (int)strlen(x->text); if (n > (int)P3 - 1) n = (int)P3 - 1; memcpy((void*)P2, x->text, (size_t)n); ((char*)P2)[n] = 0; return (uint64_t)n; }
static uint64_t f_GetWindowTextLengthW(struct w_proz* w, struct interrupt_frame* f) { struct gwnd* x = wnd_hol(w, P1); return x ? strlen(x->text) : 0; }
static uint64_t f_GetWindow(struct w_proz* w, struct interrupt_frame* f) {   /* (hwnd, cmd) */
    struct w_gui* g = w_gui_hol(w, 0); int i = wnd_idx(g, P1); if (i < 0) { w_fehler(w, 1400); return 0; } int par = g->wnd[i].parent, r = -1;
    uint32_t me = g->wnd[i].seq; int lo = -1, hi = -1, nx = -1, pv = -1, ch_ = -1;
    for (int k = 0; k < GW_MAXWND; k++) { struct gwnd* o = &g->wnd[k]; if (!o->used) continue;
        if (o->parent == par) { if (lo < 0 || o->seq < g->wnd[lo].seq) lo = k; if (hi < 0 || o->seq > g->wnd[hi].seq) hi = k;
            if (o->seq > me && (nx < 0 || o->seq < g->wnd[nx].seq)) nx = k; if (o->seq < me && (pv < 0 || o->seq > g->wnd[pv].seq)) pv = k; }
        if (o->parent == i && (ch_ < 0 || o->seq < g->wnd[ch_].seq)) ch_ = k; }
    switch ((int)P2) { case 0: r = lo; break; case 1: r = hi; break; case 2: r = nx; break; case 3: r = pv; break; case 4: r = par; break; case 5: r = ch_; break; }
    return r < 0 ? 0 : hw(r);
}
static uint64_t f_GetDlgCtrlID(struct w_proz* w, struct interrupt_frame* f) { struct gwnd* x = wnd_hol(w, P1); return x ? x->id : 0; }
static uint64_t f_GetDlgItem(struct w_proz* w, struct interrupt_frame* f) { struct w_gui* g = w_gui_hol(w, 0); int i = wnd_idx(g, P1); if (i < 0) { w_fehler(w, 1400); return 0; } for (int k = 0; k < GW_MAXWND; k++) if (g->wnd[k].used && g->wnd[k].parent == i && g->wnd[k].id == (P2 & 0xFFFF)) return hw(k); w_fehler(w, 1421); return 0; }
static uint64_t f_SetParent(struct w_proz* w, struct interrupt_frame* f) {   /* (kind, neue Eltern) */
    struct w_gui* g = w_gui_hol(w, 0); int i = wnd_idx(g, P1); if (i < 0) return 0; struct gwnd* x = &g->wnd[i];
    uint64_t alt = x->parent >= 0 ? hw(x->parent) : 0; int np = P2 ? wnd_idx(g, P2) : -1;
    if (np == i) return 0;
    if (np >= 0) {   /* zum Kindfenster */
        if (x->parent < 0) top_wm_weg(g, i);
        x->parent = np; x->style = (x->style & ~0x80000000u) | 0x40000000u;
    } else if (x->parent >= 0) {   /* zum Hauptfenster (Desktop als Eltern) */
        x->owner_wnd = x->parent; x->parent = -1; x->style = (x->style & ~0x40000000u);
        if (x->visible) top_wm_anlegen(w, g, i);
    }
    x->invalid = 1; x->erase = 1; return alt;
}
static uint64_t f_GetParent(struct w_proz* w, struct interrupt_frame* f) { struct gwnd* x = wnd_hol(w, P1); return x && x->parent >= 0 ? hw_g(w->gui, x->parent) : 0; }
static uint64_t f_GetDesktopWindow(struct w_proz* w, struct interrupt_frame* f) { (void)w; (void)f; return 0x10; }
static uint64_t wlong(struct w_proz* w, struct gwnd* x, int idx, uint64_t neu, int setzen) {
    uint64_t alt = 0;
    switch (idx) {
    case -4: alt = x->proc; if (setzen) x->proc = neu; break;
    case -6: alt = x->hinst; if (setzen) x->hinst = neu; break;
    case -8: alt = x->parent >= 0 ? hw_g(w->gui, x->parent) : 0; break;
    case -12: alt = x->id; if (setzen) x->id = neu; break;
    case -16: alt = (x->style & ~0x10000000u) | (x->visible ? 0x10000000u : 0u); if (setzen) {
        struct w_gui* g = w->gui; int me = (int)(x - g->wnd); uint32_t ns = (uint32_t)neu;
        if ((ns & 0x40000000) && x->parent < 0) {   /* wird Kindfenster: zum Eltern-Fenster (Besitzer) */
            int pi = x->owner_wnd; if (pi >= 0 && pi != me) { top_wm_weg(g, me); x->parent = pi; x->invalid = 1; x->erase = 1; }
        } else if (!(ns & 0x40000000) && x->parent >= 0 && (x->style & 0x40000000)) {   /* wird Hauptfenster */
            x->owner_wnd = x->parent; x->parent = -1; x->style = ns; if (x->visible) top_wm_anlegen(w, g, me);
        }
        x->style = ns; x->invalid = 1;   /* WS_VISIBLE im Stil aendert die Sichtbarkeit nicht (wie unter Windows) */
    } break;
    case -20: alt = x->exstyle; if (setzen) x->exstyle = (uint32_t)neu; break;
    case -21: { struct w_gui* g = w->gui; (void)g; alt = *(uint64_t*)(x->extra + 56); if (setzen) *(uint64_t*)(x->extra + 56) = neu; break; }
    default: if (idx >= 0 && idx + 8 <= 56) { alt = *(uint64_t*)(x->extra + idx); if (setzen) *(uint64_t*)(x->extra + idx) = neu; } break;
    }
    return alt;
}
static uint64_t f_GetWindowLongPtrW(struct w_proz* w, struct interrupt_frame* f) { struct gwnd* x = wnd_hol(w, P1); return x ? wlong(w, x, (int)P2, 0, 0) : 0; }
static uint64_t f_SetWindowLongPtrW(struct w_proz* w, struct interrupt_frame* f) { struct gwnd* x = wnd_hol(w, P1); return x ? wlong(w, x, (int)P2, P3, 1) : 0; }
static uint64_t f_GetWindowLongW(struct w_proz* w, struct interrupt_frame* f) { struct gwnd* x = wnd_hol(w, P1); return x ? (uint32_t)wlong(w, x, (int)P2, 0, 0) : 0; }
static uint64_t f_SetWindowLongW(struct w_proz* w, struct interrupt_frame* f) { struct gwnd* x = wnd_hol(w, P1); return x ? (uint32_t)wlong(w, x, (int)P2, P3, 1) : 0; }
static uint64_t classlong(struct w_proz* w, struct interrupt_frame* f) { struct gwnd* x = wnd_hol(w, P1); if (!x) return 0; struct gcls* c = &((struct w_gui*)w->gui)->cls[x->cls]; int i = (int)P2; if (i == -10) return c->bg; if (i == -12) return c->cursor; if (i == -14) return c->icon; if (i == -24) return c->style; if (i == -24 + 8) return c->proc; return 0; }
static uint64_t f_GetClassLongPtrW(struct w_proz* w, struct interrupt_frame* f) { return classlong(w, f); }
static uint64_t cname(struct w_proz* w, struct interrupt_frame* f, int wide) { struct gwnd* x = wnd_hol(w, P1); if (!x || (int)P3 <= 0) return 0; struct w_gui* g = w->gui; const char* n = g->cls[x->cls].name; int l = (int)strlen(n); if (l > (int)P3 - 1) l = (int)P3 - 1; if (wide) { if (!wl(w, P2, P3 * 2)) return 0; w_a2w(n, l, (uint16_t*)P2, (int)P3); ((uint16_t*)P2)[l] = 0; } else { if (!wl(w, P2, P3)) return 0; memcpy((void*)P2, n, (size_t)l); ((char*)P2)[l] = 0; } return (uint64_t)l; }
static uint64_t f_GetClassNameW(struct w_proz* w, struct interrupt_frame* f) { return cname(w, f, 1); }
static uint64_t f_GetClassNameA(struct w_proz* w, struct interrupt_frame* f) { return cname(w, f, 0); }
static uint64_t f_GetWindowThreadProcessId(struct w_proz* w, struct interrupt_frame* f) { struct gwnd* x = wnd_hol(w, P1); if (!x) return 0; if (P2 && wl(w, P2, 4)) *(uint32_t*)P2 = (uint32_t)w->pid; return x->owner; }

/* ───── Fokus ───── */
static uint64_t f_SetFocus(struct w_proz* w, struct interrupt_frame* f) {
    struct w_gui* g = w_gui_hol(w, 1); struct gwnd* x = wnd_von(g, P1); uint64_t alt = g->focus >= 0 ? hw(g->focus) : 0;
    if (x && x->enabled) { int ni = (int)(x - g->wnd);
        if (ni != g->focus) { int ai = g->focus; g->focus = ni; if (ai >= 0 && g->wnd[ai].used) post(g, hw(ai), WM_KILLFOCUS, hw(ni), 0, g->wnd[ai].owner); post(g, hw(ni), WM_SETFOCUS, alt, 0, x->owner); }
        int t = oberstes(g, ni); if (g->wnd[t].wm >= 0 && g->active != t) { g->active = t; wm_focus_window(g->wnd[t].wm); } }
    return alt;
}
static uint64_t f_GetFocus(struct w_proz* w, struct interrupt_frame* f) { struct w_gui* g = w_gui_hol(w, 0); return g && g->focus >= 0 ? hw(g->focus) : 0; }
static uint64_t f_GetActiveWindow(struct w_proz* w, struct interrupt_frame* f) { struct w_gui* g = w_gui_hol(w, 0); return g && g->active >= 0 ? hw(g->active) : 0; }
static uint64_t f_SetActiveWindow(struct w_proz* w, struct interrupt_frame* f) { struct w_gui* g = w_gui_hol(w, 1); struct gwnd* x = wnd_von(g, P1); uint64_t alt = g->active >= 0 ? hw(g->active) : 0; if (x) { g->active = (int)(x - g->wnd); if (x->wm >= 0) wm_focus_window(x->wm); } return alt; }
static uint64_t f_SetForegroundWindow(struct w_proz* w, struct interrupt_frame* f) { struct w_gui* g = w_gui_hol(w, 1); struct gwnd* x = wnd_von(g, P1); if (x && x->wm >= 0) { wm_focus_window(x->wm); g->active = (int)(x - g->wnd); } return 1; }
static uint64_t f_SetCapture(struct w_proz* w, struct interrupt_frame* f) { struct w_gui* g = w_gui_hol(w, 1); int i = wnd_idx(g, P1); uint64_t alt = g->capture >= 0 ? hw(g->capture) : 0; g->capture = i; return alt; }
static uint64_t f_ReleaseCapture(struct w_proz* w, struct interrupt_frame* f) { struct w_gui* g = w_gui_hol(w, 0); if (g) g->capture = -1; return 1; }
static uint64_t f_GetCapture(struct w_proz* w, struct interrupt_frame* f) { struct w_gui* g = w_gui_hol(w, 0); return g && g->capture >= 0 ? hw(g->capture) : 0; }

/* ───── Neuzeichnen ───── */
static uint64_t f_InvalidateRect(struct w_proz* w, struct interrupt_frame* f) { struct w_gui* g = w_gui_hol(w, 0); if (P1 == 0) { if (g) for (int i = 0; i < GW_MAXWND; i++) if (g->wnd[i].used) { g->wnd[i].invalid = 1; g->wnd[i].erase |= P3 != 0; } return 1; } struct gwnd* x = wnd_hol(w, P1); if (!x) return 0; x->invalid = 1; if (P3) x->erase = 1; if (x->parent >= 0) g->wnd[oberstes(g, (int)(x - g->wnd))].invalid = 1; return 1; }
static uint64_t f_InvalidateRgn(struct w_proz* w, struct interrupt_frame* f) { struct gwnd* x = wnd_hol(w, P1); if (!x) return 0; x->invalid = 1; if (P3) x->erase = 1; return 1; }
static uint64_t f_ValidateRect(struct w_proz* w, struct interrupt_frame* f) { struct gwnd* x = wnd_hol(w, P1); if (!x) return 0; x->invalid = 0; return 1; }
static uint64_t f_RedrawWindow(struct w_proz* w, struct interrupt_frame* f) { struct gwnd* x = wnd_hol(w, P1); if (!x) return 0; if (P4 & 1) { x->invalid = 1; x->erase = 1; } return 1; }
static uint64_t f_w95k_BeginPaint(struct w_proz* w, struct interrupt_frame* f) {   /* (hwnd, PAINTSTRUCT*) */
    struct w_gui* g = w_gui_hol(w, 1); struct gwnd* x = wnd_von(g, P1); if (!x || !wl(w, P2, 72)) { w_fehler(w, 1400); return 0; }
    uint8_t* ps = (uint8_t*)P2; memset(ps, 0, w->pe32 ? 64 : 72);   /* auch bei Fehlschlag: EndPaint liest sonst Muell */
    int wi = (int)(x - g->wnd); int dc = gdi_dc_fenster(w, g, wi, 1); if (dc < 0) { w_fehler(w, 8); return 0; }
    if (x->wm >= 0) { int32_t cx, cy; uint32_t cw, ch; wm_get_client_rect(x->wm, &cx, &cy, &cw, &ch); x->cw = (int)cw - 4; x->ch = (int)ch - 4; }
    if (w->pe32) { *(uint32_t*)ps = (uint32_t)(GW_HDC0 + (uint64_t)dc * 8); *(uint32_t*)(ps + 4) = x->erase; *(int32_t*)(ps + 8) = 0; *(int32_t*)(ps + 12) = 0; *(int32_t*)(ps + 16) = x->cw; *(int32_t*)(ps + 20) = x->ch; }
    else { *(uint64_t*)ps = GW_HDC0 + (uint64_t)dc * 8; *(uint32_t*)(ps + 8) = x->erase; *(int32_t*)(ps + 12) = 0; *(int32_t*)(ps + 16) = 0; *(int32_t*)(ps + 20) = x->cw; *(int32_t*)(ps + 24) = x->ch; }
    if (x->erase && x->parent < 0) for (int k = 0; k < GW_MAXWND; k++) { if (k != wi && g->wnd[k].used) { int p = g->wnd[k].parent; while (p >= 0 && p != wi) p = g->wnd[p].parent; if (p == wi) { g->wnd[k].invalid = 1; g->wnd[k].erase = 1; } } }
    if (x->erase) { uint64_t bg = g->cls[x->cls].bg; if (bg && !ist_gruppenrahmen(g, x)) gdi_fill_syscolor_brush(w, g, dc, bg, 0, 0, x->cw, x->ch); x->erase = 0; }
    x->invalid = 0;
    return GW_HDC0 + (uint64_t)dc * 8;
}
static uint64_t f_EndPaint(struct w_proz* w, struct interrupt_frame* f) {
    struct w_gui* g = w_gui_hol(w, 0); if (!g || !wl(w, P2, 8)) return 0; uint64_t h = w->pe32 ? *(uint32_t*)P2 : *(uint64_t*)P2; if (h < GW_HDC0 || (h - GW_HDC0) % 8 || (h - GW_HDC0) / 8 >= GW_MAXDC) return 0; int dc = (int)((h - GW_HDC0) / 8); if (!g->dc[dc].used) return 0;
    gdi_fertig(w, g, dc); gdi_dc_frei(g, dc); return 1;
}
/* Fenster-Handle eines anderen Prozesses (Handles sind systemweit eindeutig, siehe wseq_neu) */
struct gwnd* w_fremdes_fenster(struct w_proz* w, uint64_t h, struct w_gui** og) {
    extern struct w_proz* w_proz_nr(int i);
    for (int p = 0; p < W_MAXPROZ; p++) { struct w_proz* q = w_proz_nr(p); if (!q || q == w || !q->gui) continue; struct gwnd* x = wnd_von(q->gui, h); if (x) { if (og) *og = q->gui; return x; } }
    return 0;
}
static uint64_t f_GetDC(struct w_proz* w, struct interrupt_frame* f) {
    struct w_gui* g = w_gui_hol(w, 1); int wi = P1 ? wnd_idx(g, P1) : (g->active >= 0 ? g->active : -1);
    if (P1 && wi < 0) {   /* Fenster eines anderen Prozesses */
        struct w_gui* og = 0; struct gwnd* x = w_fremdes_fenster(w, P1, &og);
        if (x) {
            int i = (int)(x - og->wnd), top = i, ox = 0, oy = 0;
            while (og->wnd[top].parent >= 0) { ox += og->wnd[top].x; oy += og->wnd[top].y; top = og->wnd[top].parent; }
            if (og->wnd[top].wm >= 0) { int dc = gdi_dc_fremd(g, og->wnd[top].wm, ox, oy, x->cw, x->ch); return dc < 0 ? 0 : GW_HDC0 + (uint64_t)dc * 8; }
        }
    }
    if (wi < 0) { int dc = gdi_dc_fenster(w, g, -1, 0); return dc < 0 ? 0 : GW_HDC0 + (uint64_t)dc * 8; }   /* Bildschirm: Speicher-DC */
    int dc = gdi_dc_fenster(w, g, wi, 0); return dc < 0 ? 0 : GW_HDC0 + (uint64_t)dc * 8;
}
/* WindowFromDC: das Fenster, zu dem der DC gehoert (Mesa/opengl32 haengt sich dort mit seinem Fenster-Verfahren ein);
 * Bildschirm-/Speicher-DCs bekommen weiter das Desktop-Fenster (ANGLE prueft nur auf != 0) */
static uint64_t f_WindowFromDC(struct w_proz* w, struct interrupt_frame* f) {
    struct w_gui* g = w_gui_hol(w, 0); if (!g || P1 < GW_HDC0) return 0;
    uint64_t d = (P1 - GW_HDC0) / 8; if ((P1 - GW_HDC0) % 8 || d >= GW_MAXDC || !g->dc[d].used) return 0;
    return g->dc[d].win >= 0 ? hw(g->dc[d].win) : 0x10;
}
static uint64_t f_ReleaseDC(struct w_proz* w, struct interrupt_frame* f) {
    struct w_gui* g = w_gui_hol(w, 0); if (!g || P2 < GW_HDC0) return 0; int dc = (int)((P2 - GW_HDC0) / 8); if (dc >= GW_MAXDC || !g->dc[dc].used) return 0;
    gdi_fertig(w, g, dc); gdi_dc_frei(g, dc); return 1;
}

/* ───── Nachrichten ───── */
static int passt(struct gmsg* m, uint64_t hwnd, uint32_t mn, uint32_t mx, uint32_t tid) {
    if (m->tid && m->tid != tid) return 0; if (hwnd && m->hwnd != hwnd) return 0;
    if (mn || mx) { if (m->msg < mn || (mx && m->msg > mx)) return 0; } return 1;
}
static int nimm(struct w_proz* w, struct w_gui* g, uint64_t hwnd, uint32_t mn, uint32_t mx, int entf, uint8_t* out) {
    uint32_t tid = w_tid_aktuell();
    if (g->mouse_down && !mouse_button_held(MOUSE_LEFT)) { g->mouse_down = 0; int t = g->mouse_wnd; if (t >= 0 && g->wnd[t].used) { int sx, sy; bildschirm_ursprung(g, t, &sx, &sy); post(g, hw(t), WM_LBUTTONUP, 0, lp_xy(g->mx - sx, g->my - sy), g->wnd[t].owner); } }
    struct gmsg m; int ok_ = 0;
    for (int k = 0; k < g->qn; k++) {
        struct gmsg* c = &g->q[(g->qh + k) % GW_MAXQ];
        if (!passt(c, hwnd, mn, mx, tid)) continue;
        m = *c; ok_ = 1;
        if (entf) { for (int j = k; j > 0; j--) g->q[(g->qh + j) % GW_MAXQ] = g->q[(g->qh + j - 1) % GW_MAXQ]; g->qh = (g->qh + 1) % GW_MAXQ; g->qn--; }
        break;
    }
    if (!ok_ && g->quit && g->quit_tid == tid && (!mn && !mx || (mn <= WM_QUIT && (!mx || mx >= WM_QUIT)))) { memset(&m, 0, sizeof m); m.msg = WM_QUIT; m.wp = (uint64_t)g->quit_code; m.tid = tid; m.zeit = zeit_ms(); ok_ = 1; if (entf) g->quit = 0; }
    static int prr; int pstart = prr;
    if (!ok_) for (int ii = 0; ii < GW_MAXWND && !ok_; ii++) {
        int i = (pstart + ii) % GW_MAXWND; struct gwnd* x = &g->wnd[i]; if (!x->used || !x->invalid || !x->visible || x->owner != tid || !gui_kette_sichtbar(g, i)) continue;
        if (hwnd && hw(i) != hwnd) continue; if ((mn || mx) && !(mn <= WM_PAINT && (!mx || mx >= WM_PAINT))) continue;
        memset(&m, 0, sizeof m); m.hwnd = hw(i); m.msg = WM_PAINT; m.tid = tid; m.zeit = zeit_ms(); ok_ = 1; prr = (i + 1) % GW_MAXWND;
    }
    if (!ok_) { uint64_t jetzt = timer_get_ticks(); for (int t = 0; t < GW_MAXTMR && !ok_; t++) { struct gtmr* tm = &g->tmr[t]; if (!tm->used || tm->tid != tid || jetzt < tm->next) continue; if (hwnd && tm->hwnd != hwnd) continue; if ((mn || mx) && !(mn <= WM_TIMER && (!mx || mx >= WM_TIMER))) continue; tm->next = jetzt + (tm->ms + 9) / 10; memset(&m, 0, sizeof m); m.hwnd = tm->hwnd; m.msg = WM_TIMER; m.wp = tm->id; m.lp = tm->proc; m.tid = tid; m.zeit = zeit_ms(); ok_ = 1; } }
    if (!ok_) return 0;
    if (entf) {   /* GetKeyState folgt der Nachrichtenreihe wie unter Windows (Tk fragt beim WM_LBUTTONDOWN den Tastenzustand ab) */
        switch (m.msg) {
        case 0x201: case 0x203: g->kzust[1] = 1; break; case 0x202: g->kzust[1] = 0; break;
        case 0x204: case 0x206: g->kzust[2] = 1; break; case 0x205: g->kzust[2] = 0; break;
        case 0x207: case 0x209: g->kzust[4] = 1; break; case 0x208: g->kzust[4] = 0; break;
        case 0x100: case 0x104: g->kzust[m.wp & 255] = 1; break; case 0x101: case 0x105: g->kzust[m.wp & 255] = 0; break;
        }
    }
    if (m.msg == 0x47) {   /* WINDOWPOS jetzt fuellen (siehe pos_melden) */
        struct gwnd* x = wnd_von(g, m.hwnd); uint32_t fl = (uint32_t)m.wp; m.wp = 0; m.lp = 0;
        if (x) {
            if (!x->wpos) x->wpos = w_alloc(w, 48, 1);
            if (x->wpos) {
                uint8_t* p = (uint8_t*)x->wpos; memset(p, 0, 48); int o2 = w->pe32 ? 8 : 16;
                if (w->pe32) *(uint32_t*)p = (uint32_t)m.hwnd; else *(uint64_t*)p = m.hwnd;
                *(int32_t*)(p + o2) = x->x; *(int32_t*)(p + o2 + 4) = x->y; *(int32_t*)(p + o2 + 8) = x->w; *(int32_t*)(p + o2 + 12) = x->h; *(uint32_t*)(p + o2 + 16) = fl;
                m.lp = x->wpos;
            }
        }
    }
    uint8_t* o = out;
    if (w->pe32) { memset(o, 0, 28); *(uint32_t*)(o + 0) = (uint32_t)m.hwnd; *(uint32_t*)(o + 4) = m.msg; *(uint32_t*)(o + 8) = (uint32_t)m.wp; *(uint32_t*)(o + 12) = (uint32_t)m.lp; *(uint32_t*)(o + 16) = m.zeit; *(int32_t*)(o + 20) = m.px; *(int32_t*)(o + 24) = m.py; return 1; }
    memset(o, 0, 48);
    *(uint64_t*)(o + 0) = m.hwnd; *(uint32_t*)(o + 8) = m.msg; *(uint64_t*)(o + 16) = m.wp; *(uint64_t*)(o + 24) = m.lp; *(uint32_t*)(o + 32) = m.zeit; *(int32_t*)(o + 36) = m.px; *(int32_t*)(o + 40) = m.py;
    (void)w; return 1;
}
static int bed_msg_dummy;
static uint64_t f_PeekMessageW(struct w_proz* w, struct interrupt_frame* f) {   /* (msg*, hwnd, min, max, remove) */
    struct w_gui* g = w_gui_hol(w, 1); if (!g || !wl(w, P1, w->pe32 ? 28 : 48)) { w_fehler(w, 87); return 0; }
    int r = nimm(w, g, P2, (uint32_t)P3, (uint32_t)P4, (P5 & 1) == 1, (uint8_t*)P1);
    if (!r) task_yield();
    return (uint64_t)r;
}
static uint64_t f_GetMessageW(struct w_proz* w, struct interrupt_frame* f) {
    struct w_gui* g = w_gui_hol(w, 1); if (!g || !wl(w, P1, w->pe32 ? 28 : 48)) { w_fehler(w, 87); return (uint64_t)-1; }
    for (;;) {
        if (nimm(w, g, P2, (uint32_t)P3, (uint32_t)P4, 1, (uint8_t*)P1)) return *(uint32_t*)(P1 + (w->pe32 ? 4 : 8)) == WM_QUIT ? 0 : 1;
        w_warten(w, w, 1);
    }
    (void)bed_msg_dummy;
}
static uint64_t post_core(struct w_proz* w, uint64_t hwnd, uint32_t msg, uint64_t wp, uint64_t lp) {
    struct w_gui* g = w_gui_hol(w, 1); if (!g) return 0;
    if (!hwnd) { post(g, 0, msg, wp, lp, w_tid_aktuell()); return 1; }
    struct gwnd* x = wnd_von(g, hwnd); if (!x) { w_fehler(w, 1400); return 0; }
    post(g, hwnd, msg, wp, lp, x->owner); return 1;
}
static uint64_t f_PostMessageW(struct w_proz* w, struct interrupt_frame* f) { return post_core(w, P1, (uint32_t)P2, P3, P4); }
static uint64_t f_PostThreadMessageW(struct w_proz* w, struct interrupt_frame* f) { struct w_gui* g = w_gui_hol(w, 1); if (!g) return 0; post(g, 0, (uint32_t)P2, P3, P4, (uint32_t)P1); return 1; }
static uint64_t f_PostQuitMessage(struct w_proz* w, struct interrupt_frame* f) { struct w_gui* g = w_gui_hol(w, 1); if (!g) return 0; g->quit = 1; g->quit_code = (int)P1; g->quit_tid = w_tid_aktuell(); return 0; }
static uint64_t f_TranslateMessage(struct w_proz* w, struct interrupt_frame* f) { (void)w; (void)f; return 1; }
static uint64_t f_GetQueueStatus(struct w_proz* w, struct interrupt_frame* f) { struct w_gui* g = w_gui_hol(w, 0); return g && g->qn ? 0x00FF00FF : 0; }
static uint64_t f_WaitMessage(struct w_proz* w, struct interrupt_frame* f) { struct w_gui* g = w_gui_hol(w, 1); uint8_t t[48]; while (!nimm(w, g, 0, 0, 0, 0, t)) w_warten(w, w, 1); (void)f; return 1; }
/* MsgWaitForMultipleObjects(Ex): wartet auf eines der Handles (oder alle), eine Nachricht oder die Zeit. Vorher wurden die
 * Handles uebergangen - Tcl/Tk weckt seinen Notifier ueber ein Ereignis und blieb sonst bis zur naechsten Nachricht stehen. */
static uint64_t msgwait_core(struct w_proz* w, uint32_t n, uint64_t ph, int alle, uint32_t ms) {
    extern int w_handles_bereit(struct w_proz* w, int n, const uint64_t* hd, int alle);
    struct w_gui* g = w_gui_hol(w, 1); uint8_t t[48]; uint64_t t0 = timer_get_ticks();
    uint64_t hd[64]; if (n > 64) n = 64;
    if (n && !wl(w, ph, (uint64_t)n * (w->pe32 ? 4 : 8))) { w_fehler(w, 87); return 0xFFFFFFFFu; }
    for (uint32_t i = 0; i < n; i++) hd[i] = w->pe32 ? (uint64_t)(int64_t)((int32_t*)ph)[i] : ((uint64_t*)ph)[i];
    for (;;) {
        if (!alle) { int k = w_handles_bereit(w, (int)n, hd, 0); if (k >= 0) return (uint64_t)k; }
        else if (n) { int k = w_handles_bereit(w, (int)n, hd, 1); if (k >= 0) return 0; }
        if (nimm(w, g, 0, 0, 0, 0, t)) return n;
        if (ms != 0xFFFFFFFFu && timer_get_ticks() - t0 >= (ms + 9) / 10) return 0x102;
        w_warten(w, w, 1);
    }
}
static uint64_t f_MsgWaitForMultipleObjects(struct w_proz* w, struct interrupt_frame* f) { return msgwait_core(w, (uint32_t)P1, P2, P3 != 0, (uint32_t)P4); }      /* (n, h*, alle, ms, Maske) */
static uint64_t f_MsgWaitForMultipleObjectsEx(struct w_proz* w, struct interrupt_frame* f) { return msgwait_core(w, (uint32_t)P1, P2, ((uint32_t)P5 & 1) != 0, (uint32_t)P3); }   /* (n, h*, ms, Maske, Merker): vorher wurde die Maske als Zeit gelesen */
static uint64_t f_SetTimer(struct w_proz* w, struct interrupt_frame* f) {   /* (hwnd, id, ms, proc) */
    struct w_gui* g = w_gui_hol(w, 1); if (!g) return 0;
    for (int t = 0; t < GW_MAXTMR; t++) if (g->tmr[t].used && g->tmr[t].hwnd == P1 && g->tmr[t].id == P2) { g->tmr[t].ms = (uint32_t)P3 < 10 ? 10 : (uint32_t)P3; g->tmr[t].proc = P4; g->tmr[t].next = timer_get_ticks() + (g->tmr[t].ms + 9) / 10; return P2; }
    for (int t = 0; t < GW_MAXTMR; t++) if (!g->tmr[t].used) { struct gtmr* tm = &g->tmr[t]; tm->used = 1; tm->hwnd = P1; tm->id = P1 ? P2 : (uint64_t)(0x1000 + t); tm->ms = (uint32_t)P3 < 10 ? 10 : (uint32_t)P3; tm->proc = P4; tm->tid = w_tid_aktuell();
        /* Fenster-Zeitgeber laufen im Thread des Fensters, nicht im aufrufenden (Rufus setzt sie aus einem Arbeits-Thread;
         * vorher kam WM_TIMER dort nie an und die Statuszeile blieb stehen) */
        if (P1) { struct gwnd* x = wnd_von(g, P1); if (x && x->owner) tm->tid = x->owner; }
        tm->next = timer_get_ticks() + (tm->ms + 9) / 10; return tm->id; }
    w_fehler(w, 1455); return 0;
}
static uint64_t f_KillTimer(struct w_proz* w, struct interrupt_frame* f) { struct w_gui* g = w_gui_hol(w, 0); if (!g) return 0; for (int t = 0; t < GW_MAXTMR; t++) if (g->tmr[t].used && g->tmr[t].hwnd == P1 && g->tmr[t].id == P2) { g->tmr[t].used = 0; return 1; } return 0; }

/* DefWindowProc-Kern (ohne Rueckrufe) */
static uint64_t f_w95k_DefProc(struct w_proz* w, struct interrupt_frame* f) {   /* (hwnd, msg, wp, lp) */
    struct w_gui* g = w_gui_hol(w, 0); struct gwnd* x = wnd_von(g, P1); if (!x) return 0; uint32_t m = (uint32_t)P2;
    switch (m) {
    case 0x81: return 1;                                     /* WM_NCCREATE */
    case WM_ERASEBKGND: { int wi = (int)(x - g->wnd); int dc = (int)P3 >= 0 && P3 >= GW_HDC0 ? (int)((P3 - GW_HDC0) / 8) : -1; uint64_t bg = g->cls[x->cls].bg; if (dc >= 0 && dc < GW_MAXDC && g->dc[dc].used && bg) gdi_fill_syscolor_brush(w, g, dc, bg, 0, 0, x->cw, x->ch); (void)wi; return 1; }
    case WM_PAINT: x->invalid = 0; return 0;
    case 0x0C: if (P4) { w_str(w, P4, x->text, sizeof x->text); if (x->wm >= 0) wm_set_title(x->wm, x->text); } return 1;     /* WM_SETTEXT */
    case 0x0D: { int n = (int)strlen(x->text); if ((int)P3 <= 0 || !wl(w, P4, P3)) return 0; if (n > (int)P3 - 1) n = (int)P3 - 1; memcpy((void*)P4, x->text, (size_t)n); ((char*)P4)[n] = 0; return (uint64_t)n; }  /* WM_GETTEXT (ANSI) */
    case 0x0E: return strlen(x->text);                       /* WM_GETTEXTLENGTH */
    case 0x30: x->font = P3; if (P4) x->invalid = 1; return 0;   /* WM_SETFONT: Steuerelemente zeichnen damit (Hilfs-DLL) */
    case 0x31: return x->font;                               /* WM_GETFONT */
    case 0x84: return 1;                                     /* WM_NCHITTEST -> HTCLIENT */
    case 0x21: return 1;                                     /* WM_MOUSEACTIVATE */
    case 0x112: if ((P3 & 0xFFF0) == 0xF060) post(g, P1, WM_CLOSE, 0, 0, x->owner); else if ((P3 & 0xFFF0) == 0xF020 && x->wm >= 0) wm_minimize_window(x->wm); return 0;
    case 0x11: return 1; case 0x16: return 0;               /* WM_QUERYENDSESSION */
    case 0x24: return 0;                                     /* WM_GETMINMAXINFO */
    default: return 0;
    }
}
static uint64_t f_w95k_Tick(struct w_proz* w, struct interrupt_frame* f) { (void)w; (void)f; return timer_get_ticks(); }


/* ───── Menues: Bausteine (die Menue-Objekte selbst liegen in der Hilfs-DLL, menus.c) ───── */
static const char* mpool(struct mbar_blk* b, const uint8_t** p, const uint8_t* e) {
    const uint8_t* q = *p; while (q < e && *q) q++; if (q >= e) return 0; int n = (int)(q - *p) + 1; if (b->pn + n > (int)sizeof b->pool) { *p = q + 1; return ""; }
    char* d = b->pool + b->pn; memcpy(d, *p, (size_t)n); b->pn += n; *p = q + 1; return d;
}
static void menu_cb(int win, int item) {
    kernel_lock(); struct w_proz* w = wmmap[win].w; struct w_gui* g = w ? w->gui : 0;
    if (g) { int top = wmmap[win].wnd; post(g, hw(top), WM_COMMAND, (uint64_t)(uint16_t)item, 0, g->wnd[top].owner); }
    kernel_unlock();
}
static uint64_t f_w95k_SetMenuBar(struct w_proz* w, struct interrupt_frame* f) {   /* (hwnd, blob, len) */
    struct w_gui* g = w_gui_hol(w, 1); struct gwnd* x = wnd_von(g, P1); if (!x || x->parent >= 0) { w_fehler(w, 1400); return 0; }
    if (!P2 || !P3) { if (x->mbar) { if (x->wm >= 0) wm_set_menubar(x->wm, 0, 0); kfree(x->mbar); x->mbar = 0; x->invalid = 1; x->erase = 1; } return 1; }
    if (!wl(w, P2, P3) || P3 > 65536) { w_fehler(w, 87); return 0; }
    struct mbar_blk* b = (struct mbar_blk*)kmalloc(sizeof *b); if (!b) { w_fehler(w, 8); return 0; } memset(b, 0, sizeof *b);
    const uint8_t* p = (const uint8_t*)P2; const uint8_t* e = p + P3; int nm = *p++;
    for (int m = 0; m < nm && p < e; m++) {
        struct wm_menu* wmn = m < WM_MENU_MAX_MENUS ? &b->bar.menus[b->bar.menu_count++] : 0; const char* t = mpool(b, &p, e); if (!t) break; if (wmn) wmn->title = t; if (p >= e) break; int ni = *p++;
        for (int i = 0; i < ni && p + 5 <= e; i++) {
            uint8_t fl = *p++; int32_t id; memcpy(&id, p, 4); p += 4; const char* lb = mpool(b, &p, e); if (!lb) break;
            struct wm_menu_item* it = wmn && wmn->item_count < WM_MENU_MAX_ITEMS ? &wmn->items[wmn->item_count++] : 0;
            if (it) { it->label = (fl & 4) ? "-" : lb; it->id = id; it->enabled = (fl & 1) != 0; it->checked = (fl & 2) != 0; it->sub_count = 0; }
            if (fl & 8) { int ns = p < e ? *p++ : 0; for (int k = 0; k < ns && p + 5 <= e; k++) { uint8_t sf = *p++; int32_t sid; memcpy(&sid, p, 4); p += 4; const char* sl = mpool(b, &p, e); if (!sl) break;
                if (it && it->sub_count < WM_SUBMENU_MAX) { struct wm_submenu_item* si = &it->sub[it->sub_count++]; si->label = (sf & 4) ? "-" : sl; si->id = sid; si->enabled = (sf & 1) != 0; } } }
        }
    }
    if (x->mbar) kfree(x->mbar); x->mbar = b; if (x->wm >= 0) wm_set_menubar(x->wm, &b->bar, menu_cb); x->invalid = 1; x->erase = 1; return 1;
}
static struct wm_kontext_item pop_it[WM_KONTEXT_MAX]; static char pop_pool[2048]; static volatile int pop_res;
static void pop_cb(int id) { pop_res = id + 1; }
static uint64_t f_w95k_PopupOpen(struct w_proz* w, struct interrupt_frame* f) {   /* (x, y, blob, len) */
    if (!wl(w, P3, P4) || P4 < 1 || P4 > 4096) { w_fehler(w, 87); return 0; }
    const uint8_t* p = (const uint8_t*)P3; const uint8_t* e = p + P4; int n = *p++, pn = 0, k = 0;
    for (int i = 0; i < n && i < WM_KONTEXT_MAX && p + 5 <= e; i++) {
        uint8_t fl = *p++; int32_t id; memcpy(&id, p, 4); p += 4; const uint8_t* q = p; while (q < e && *q) q++; int ln = (int)(q - p) + 1; if (q >= e || pn + ln > (int)sizeof pop_pool) break;
        memcpy(pop_pool + pn, p, (size_t)ln); pop_it[k].label = (fl & 4) ? "-" : pop_pool + pn; pop_it[k].id = id; pop_it[k].enabled = (fl & 1) != 0; k++; pn += ln; p = q + 1;
    }
    pop_res = 0; wm_kontext_open((int32_t)P1, (int32_t)P2, pop_it, k, pop_cb); return 1;
}
static uint64_t f_w95k_PopupPoll(struct w_proz* w, struct interrupt_frame* f) { (void)w; (void)f; if (pop_res > 0) { int r = pop_res; pop_res = 0; return (uint64_t)r; } if (!wm_kontext_is_open()) return (uint64_t)-1; return 0; }

/* ───── Eingabe, Cursor, Metriken ───── */
static uint64_t f_GetCursorPos(struct w_proz* w, struct interrupt_frame* f) { struct w_gui* g = w_gui_hol(w, 1); if (!wl(w, P1, 8)) return 0; ((int32_t*)P1)[0] = g->mx; ((int32_t*)P1)[1] = g->my; return 1; }
static uint64_t f_SetCursorPos(struct w_proz* w, struct interrupt_frame* f) { struct w_gui* g = w_gui_hol(w, 1); g->mx = (int)P1; g->my = (int)P2; return 1; }
static uint64_t f_GetAsyncKeyState(struct w_proz* w, struct interrupt_frame* f) {
    struct w_gui* g = w_gui_hol(w, 1); int vk = (int)P1 & 255;
    if (vk == 1) return mouse_button_held(MOUSE_LEFT) ? 0x8000 : 0; if (vk == 2) return mouse_button_held(MOUSE_RIGHT) ? 0x8000 : 0;
    if (vk == 0x11 || vk == 0xA2 || vk == 0xA3) return (keyboard_ctrl_gehalten() || timer_get_ticks() < g->keyzeit[0x11]) ? 0x8000 : 0; if (vk == 0x10 || vk == 0xA0 || vk == 0xA1) return (keyboard_shift_gehalten() || timer_get_ticks() < g->keyzeit[0x10]) ? 0x8000 : 0;
    return timer_get_ticks() < g->keyzeit[vk] ? 0x8001 : 0;
}
static uint64_t f_GetKeyState(struct w_proz* w, struct interrupt_frame* f) {
    struct w_gui* g = w_gui_hol(w, 1); int vk = (int)P1 & 255;
    if ((vk == 1 || vk == 2 || vk == 4) && g) return g->kzust[vk] ? 0xFF80 : 0;   /* Maustasten: Stand der zuletzt abgeholten Nachricht (SHORT, gedrueckt = negativ) */
    uint64_t a = f_GetAsyncKeyState(w, f); if (g && g->kzust[vk]) a |= 0x8000; return (a & 0x8000) ? (0xFF80 | (a & 1)) : (a & 1);
}
static uint64_t f_GetKeyboardState(struct w_proz* w, struct interrupt_frame* f) { if (!wl(w, P1, 256)) return 0; for (int i = 0; i < 256; i++) { uint64_t sv = P1; (void)sv; struct interrupt_frame t = *f; t.rcx = (uint64_t)i; ((uint8_t*)P1)[i] = (f_GetAsyncKeyState(w, &t) & 0x8000) ? 0x80 : 0; } return 1; }
static uint64_t f_GetSystemMetrics(struct w_proz* w, struct interrupt_frame* f) {
    (void)w; switch ((int)P1) {
    case 0: case 16: case 61: case 78: return fb_get_width(); case 1: case 62: case 79: return fb_get_height(); case 17: case 63: return fb_get_height() - 28;
    case 4: return 18; case 5: case 6: case 7: case 8: return 1; case 32: case 33: case 45: case 46: return 3; case 15: return 18; case 2: case 3: return 16;
    case 11: case 12: case 13: case 14: return 32; case 49: case 50: return 16; case 19: return 1; case 28: return 100; case 29: return 30; case 80: return 1; case 75: return 1;
    case 23: case 43: return 2; case 34: case 35: return 120; case 36: case 37: return 4; case 38: case 39: return 4;
    default: return 0;
    }
}
static uint64_t f_Zero(struct w_proz* w, struct interrupt_frame* f) { (void)w; (void)f; return 0; }
static uint64_t f_One(struct w_proz* w, struct interrupt_frame* f) { (void)w; (void)f; return 1; }
static uint64_t f_LoadCursorW(struct w_proz* w, struct interrupt_frame* f) { (void)w; return 0x70000 + (P2 & 0xFFFF); }
static uint64_t f_SetCursor(struct w_proz* w, struct interrupt_frame* f) { (void)w; return P1; }
static uint64_t f_ShowCursor(struct w_proz* w, struct interrupt_frame* f) { (void)w; return P1 ? 1 : 0; }
static uint64_t f_GetSysColor(struct w_proz* w, struct interrupt_frame* f) { (void)w; uint32_t c = gdi_syscolor((int)P1); return ((c & 0xFF) << 16) | (c & 0xFF00) | ((c >> 16) & 0xFF); }
static uint64_t f_MessageBoxW(struct w_proz* w, struct interrupt_frame* f) { char t[200] = "", c[100] = ""; if (P2) w_wstr(w, P2, t, sizeof t); if (P3) w_wstr(w, P3, c, sizeof c); w_tty_roh(w, c, (int)strlen(c)); w_tty_roh(w, ": ", 2); w_tty_roh(w, t, (int)strlen(t)); w_tty_roh(w, "\n", 1); return 1; }
static uint64_t f_MessageBoxA(struct w_proz* w, struct interrupt_frame* f) { char t[200] = "", c[100] = ""; if (P2) w_str(w, P2, t, sizeof t); if (P3) w_str(w, P3, c, sizeof c); w_tty_roh(w, c, (int)strlen(c)); w_tty_roh(w, ": ", 2); w_tty_roh(w, t, (int)strlen(t)); w_tty_roh(w, "\n", 1); return 1; }

const struct w_api w_api_gui[] = {
    A(RegisterClassW), A(RegisterClassA), A(RegisterClassExW), A(RegisterClassExA), A(UnregisterClassW), A(UnregisterClassA), A(GetClassInfoW), A(GetClassInfoA),
    AL(GetClassInfoExW, f_GetClassInfoW), AL(GetClassInfoExA, f_GetClassInfoA),
    A(w95k_CreateWindowRaw), A(w95k_DestroyRaw), A(w95k_WndProc), A(w95k_ChildList), A(w95k_PaintPending), A(w95k_ClassMenu), A(w95k_SetWndProc), A(w95k_DefProc), A(w95k_BeginPaint), A(w95k_Tick), A(w95k_SetMenuBar), A(w95k_PopupOpen), A(w95k_PopupPoll),
    A(IsWindow), A(IsWindowVisible), A(IsIconic), A(IsZoomed), A(IsWindowEnabled), A(EnableWindow), AL(w95k_ShowWindow, f_ShowWindow), AL(ShowWindowAsync, f_ShowWindow),
    A(GetClientRect), A(GetWindowRect), A(ClientToScreen), A(ScreenToClient), A(MoveWindow), A(SetWindowPos), A(AdjustWindowRect), A(AdjustWindowRectEx),
    A(GetWindow), A(GetDlgCtrlID), A(GetDlgItem),
    A(GetParent), A(GetDesktopWindow), A(GetWindowLongPtrW), AL(GetWindowLongPtrA, f_GetWindowLongPtrW), A(SetWindowLongPtrW), AL(SetWindowLongPtrA, f_SetWindowLongPtrW),
    A(GetWindowLongW), AL(GetWindowLongA, f_GetWindowLongW), A(SetWindowLongW), AL(SetWindowLongA, f_SetWindowLongW), A(GetClassLongPtrW), AL(GetClassLongPtrA, f_GetClassLongPtrW), AL(GetClassLongW, f_GetClassLongPtrW), AL(GetClassLongA, f_GetClassLongPtrW),
    A(GetClassNameW), A(GetClassNameA), A(GetWindowThreadProcessId),
    A(SetFocus), A(GetFocus), A(GetActiveWindow), A(SetActiveWindow), A(SetForegroundWindow), AL(GetForegroundWindow, f_GetActiveWindow), A(SetCapture), A(ReleaseCapture), A(GetCapture),
    A(InvalidateRect), A(InvalidateRgn), A(ValidateRect), A(RedrawWindow), A(EndPaint), A(GetDC), A(WindowFromDC), AL(GetWindowDC, f_GetDC), A(ReleaseDC),
    AL(w95k_PeekMessage, f_PeekMessageW), AL(w95k_GetMessage, f_GetMessageW), A(PostMessageW), AL(PostMessageA, f_PostMessageW), A(PostThreadMessageW), AL(PostThreadMessageA, f_PostThreadMessageW),
    A(PostQuitMessage), A(TranslateMessage), A(GetQueueStatus), A(WaitMessage), A(MsgWaitForMultipleObjects), A(MsgWaitForMultipleObjectsEx),
    A(SetTimer), A(KillTimer), A(GetCursorPos), A(SetCursorPos), A(GetAsyncKeyState), A(GetKeyState), A(GetKeyboardState),
    A(GetSystemMetrics), AL(LoadCursorW, f_LoadCursorW), AL(LoadCursorA, f_LoadCursorW), A(SetCursor), A(ShowCursor), A(GetSysColor),
    AL(UpdateWindowRaw, f_Zero), AL(InitCommonControls, f_Zero), AL(InitCommonControlsEx, f_One), AL(DragAcceptFiles, f_Zero), AL(SetProcessDPIAware, f_One), AL(SetProcessDpiAwarenessContext, f_One), AL(SetProcessDpiAwareness, f_Zero),
    AL(ClipCursor, f_One), AL(GetClipCursor, f_Zero), AL(SetWindowsHookExW, f_One), AL(SetWindowsHookExA, f_One), AL(UnhookWindowsHookEx, f_One), AL(CallNextHookEx, f_Zero),
    AL(FlashWindow, f_Zero), AL(BringWindowToTop, f_One), A(SetParent), AL(GetSystemMenu, f_Zero),
};
const int w_api_gui_n = (int)(sizeof w_api_gui / sizeof w_api_gui[0]);
