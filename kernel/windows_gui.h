/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
#ifndef WINDOWS_GUI_H
#define WINDOWS_GUI_H
/* Windows-Laufzeit, Stufe 3: user32 (Fenster, Nachrichten) und gdi32 (Zeichnen) — gemeinsame Strukturen. */
#include "windows_abi.h"

#define GW_MAXWND 96
#define GW_MAXCLS 48
#define GW_MAXQ   512
#define GW_MAXTMR 24
#define GW_MAXOBJ 768
#define GW_MAXDC  256      /* war 48: Chromium haelt beim Aufbau verschachtelter Ersatzschriften viele Bildschirm-DCs gleichzeitig */
#define GW_HWND0  0x10000ULL
#define GW_HOBJ0  0x20000ULL
#define GW_HDC0   0x40000ULL
#define GW_FRAME_X 10      /* Fensterrahmen: aussen = innen + 10 / + 28 (siehe wm.c: BORDER_W, TITLEBAR_H) */
#define GW_FRAME_Y 28

struct gcls { int used; char name[64]; uint64_t proc, bg, cursor, icon, hinst; uint32_t style; int cbwnd; uint64_t menu; int menu_wide; };
struct gwnd {
    int used, cls, wm, parent;                 /* wm = Fenster im Fenstermanager (nur oberste Fenster), parent = Index oder -1 */
    uint64_t proc, userdata, id, hinst;
    uint32_t style, exstyle, owner, seq;
    void* mbar;                                /* Menueleiste (struct mbar_blk) oder 0 */
    int x, y, w, h;                            /* oberstes Fenster: Bildschirm, Kind: relativ zur Zeichenflaeche des Elternfensters (aussen) */
    int cw, ch;                                /* Zeichenflaeche */
    int owner_wnd;                             /* Besitzer/Eltern fuer spaeteren Wechsel zum Kindfenster, -1 = keiner */
    int visible, invalid, erase, enabled, zoomed, iconic;
    char text[1024];   /* Fenstertext; Installer-Seiten haben Absaetze ueber 128 Zeichen (vorher abgeschnitten: "...folder. Cli") */
    uint8_t extra[64];
    uint64_t wpos;                             /* WINDOWPOS fuer WM_WINDOWPOSCHANGED (im Programmspeicher, beim Abholen gefuellt) */
    uint64_t font;                             /* WM_SETFONT/WM_GETFONT (HFONT des Programms, 0 = Systemschrift) */
};
struct gmsg { uint64_t hwnd, wp, lp; uint32_t msg, tid, zeit; int32_t px, py; };
struct gtmr { int used; uint64_t hwnd, id, proc, next; uint32_t ms, tid; };

/* GDI-Objekte */
enum { GO_FREI = 0, GO_PEN, GO_BRUSH, GO_FONT, GO_BITMAP, GO_REGION };
struct gobj {
    int kind, stock, null_;
    uint32_t color, style, width, hatch;      /* Stift/Pinsel: Farbe 0x00RRGGBB */
    int bw, bh, bpp, topdown, eigen;          /* Bitmap: Abmessungen, Bits pro Pixel */
    int stride;                               /* Bytes pro Zeile */
    uint64_t bits;                            /* Adresse im Programm */
    uint32_t* pal;
    int fh, fscale, fixed;                    /* Schrift: Hoehe, Vergroesserung (1/2/3) */
    int rl, rt, rr, rb;                       /* Region: Rechteck */
};
struct gdc {
    int used, win;                            /* win: Fenster-Index (-1: Speicher-DC) */
    int pen, brush, font, bmp;                /* Objekt-Indizes */
    uint32_t textc, bkc; int bkmode, rop2, align, mapmode, stretch;
    int cx, cy;                               /* aktuelle Position */
    int orgx, orgy;                           /* Ursprung (Fenster- bzw. Viewport-Verschiebung) */
    int cl, ct, cr, cb, hasclip;              /* Beschneidung (Geraetekoordinaten) */
    int offx, offy;                           /* Ursprung des Zeichenziels (Kindfenster im Elternfenster) */
    int nex; int ex[16][4];                   /* ausgesparte Rechtecke (sichtbare Kindfenster bei WS_CLIPCHILDREN), Geraetekoordinaten l,t,r,b */
    int paint;                                /* BeginPaint-DC */
    int fwm1;                                 /* DC auf das Fenster eines ANDEREN Prozesses: dessen Fenstermanager-Fenster + 1 (0 = keins) */
    int sv_n; struct { int pen, brush, font, bmp, cx, cy, orgx, orgy, cl, ct, cr, cb, hasclip; uint32_t textc, bkc; int bkmode; } sv[8];
};
struct w_gui {
    struct gcls cls[GW_MAXCLS];
    struct gwnd wnd[GW_MAXWND];
    struct gmsg q[GW_MAXQ]; int qh, qn;
    struct gtmr tmr[GW_MAXTMR];
    struct gobj obj[GW_MAXOBJ];
    struct gdc dc[GW_MAXDC];
    int quit, quit_code; uint32_t quit_tid, seqctr;
    int focus, active, capture;
    uint64_t keyzeit[256];                    /* Taste gedrueckt bis (Ticks) */
    uint8_t kzust[256];                       /* GetKeyState: Zustand laut zuletzt abgeholter Nachricht (Tasten, Maustasten) */
    int mouse_down, mouse_wnd, mx, my;        /* linke Taste, Bildschirmposition */
    int rmouse_down;
    uint32_t cursor_tid;
    int stock[24]; int stock_ok;
    int ncreated;
};
struct w_gui* w_gui_hol(struct w_proz* w, int anlegen);
void w_gui_frei(struct w_proz* w);

/* Zeichenflaeche eines Fensters/DCs */
struct gsurf { uint32_t* px; int w, h; int stride_px; int win_raw; uint8_t* bytes; int bpp, stride, topdown; };
int  gdi_surf(struct w_proz* w, struct w_gui* g, int dc, struct gsurf* s);
void gdi_fertig(struct w_proz* w, struct w_gui* g, int dc);
uint32_t gdi_rgb(uint32_t colorref);          /* COLORREF -> 0x00RRGGBB */
void gdi_init(struct w_gui* g);
uint32_t gdi_syscolor(int i);
int  gui_kette_sichtbar(struct w_gui* g, int i);   /* Fenster und alle Eltern sichtbar */
int  gdi_dc_fremd(struct w_gui* g, int wm, int ox, int oy, int cw, int ch);
int  gdi_dc_fenster(struct w_proz* w, struct w_gui* g, int wnd, int paint);   /* DC-Index oder -1 */
void gdi_dc_frei(struct w_gui* g, int dc);
void gdi_fill_syscolor_brush(struct w_proz* w, struct w_gui* g, int dc, uint64_t hbr, int l, int t, int r, int b);
extern const struct w_api w_api_gui[]; extern const int w_api_gui_n;
extern const struct w_api w_api_gdi[]; extern const int w_api_gdi_n;
int  gui_w_fenster(const char* titel, int x, int y, int w, int h, int task_id, void (*ev)(int, int, int, int), void (*redraw)(int, int, int));
uint32_t* gui_w_puffer(int win_id, uint32_t* pw, uint32_t* ph);
void gui_w_fertig(int win_id);
void gui_w_weg(int win_id);
#endif
