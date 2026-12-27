/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
#include "richtlinien.h"
#include "haenger.h"
#include "wlan80211.h"
#include "wm.h"
#include "version.h"
#include "mobilfunk.h"
#include "symbole.h"
#include "monitore.h"
#include "schnellstart.h"
#include "bildschirmfoto.h"
#include "sprache.h"
#include "keyboard.h"
#include "widgets.h"
#include "framebuffer.h"
#include "font.h"
#include "string.h"
#include "console.h"
#include "heap.h"
#include "timer.h"
#include "desktop.h"
#include "rtc.h"
#include "zeitabgleich.h"
#include "task.h"
#include "vncserver.h"
#include "cursor.h"
#include "netdev.h"
#include "akku.h"
#include "audio.h"
#include "systemklaenge.h"
#include "bt.h"
#include "programme.h"
#include "telefon_einbau.h"
#include "uhr_einbau.h"
#include "elf.h"
#include "osk.h"
/* Zusammensetzen ohne Inhaltsaenderung (Fenster verschoben, Menue auf/zu, Stapelfolge) - die Fensterpuffer bleiben
 * gueltig. wm_mark_dirty()/wm_mark_dirty_rect() von aussen heisst dagegen: ein Inhalt hat sich geaendert. */
static void zus_voll(void);
static void zus_rect(int32_t x, int32_t y, int32_t w, int32_t h);
static void bildschirm_grenzen(int32_t x, int32_t y, int32_t* l, int32_t* o, int32_t* r, int32_t* u);
static void fp_ungueltig(int id);
static void fp_alle_ungueltig(void);
static void fp_rect_ungueltig(int32_t x, int32_t y, int32_t w, int32_t h);
static void fp_freigeben(int id);


/*
 * Win95 Window Manager
 *
 * Dimensionen:
 *   Titelleiste: 18px hoch
 *   Rahmen: 3px (äußerer Bevel)
 *   Taskbar: 28px hoch, am unteren Rand
 *   Start-Button: 54px breit
 *
 * Farben:
 *   Aktive Titelleiste: Dunkelblau (#000080)
 *   Inaktive Titelleiste: Grau (#808080) → BGRA: 0x00808080
 *   Desktop: Teal (#008080)
 *
 *   Farben werden als 0x00RRGGBB notiert. Die Umsortierung auf
 *   das Format der Grafikkarte macht fb_color() in framebuffer.c.
 */

#define TITLEBAR_H    18
#define BORDER_W      3
#define TASKBAR_H     28
#define START_BTN_W   70   /* schnellstart.c rechnet mit demselben Wert (SQ_X0) */
#define CLOSE_BTN_W   14
#define MIN_BTN_W     14
#define MAX_BTN_W     14
#define BTN_GAP       2
#define MIN_WIN_W     120
#define MIN_WIN_H     60

/* Farben */
#define COL_ACTIVE_TITLE   0x00000080  /* Navy — Win95 Titelleiste */
#define COL_INACTIVE_TITLE 0x00808080  /* Grau */
#define COL_TITLE_TEXT     0x00FFFFFF
#define COL_INACTIVE_TEXT  0x00C0C0C0
/* War frueher #define COL_DESKTOP 0x00008080 (Teal) — jetzt
 * veraenderbar fuer Benutzerprofile (Phase 6, Schritt 9,
 * FARBEN.DAT). wm_desktop_farbe_setzen()/wm_desktop_farbe_lesen()
 * sind die oeffentliche Schnittstelle dazu; das Feld selbst bleibt
 * static/privat wie bisher jede andere Modul-Variable in wm.c. */
static uint32_t desktop_farbe = 0x00008080;

void wm_desktop_farbe_setzen(uint32_t farbe) {
    desktop_farbe = farbe;
    zus_voll();
}

uint32_t wm_desktop_farbe_lesen(void) {
    return desktop_farbe;
}
#define COL_TASKBAR        0x00C0C0C0
#define COL_WINDOW_BG      0x00C0C0C0
#define COL_CLIENT_BG      0x00FFFFFF
#define COL_HIGHLIGHT      0x00FFFFFF
#define COL_SHADOW         0x00808080
#define COL_DARK_SHADOW    0x00404040
#define COL_BLACK          0x00000000

/* Startmenü */
static int start_menu_open = 0;

/* Modales Fenster (Ersteinrichtung/Login, Phase 6) — muss vor
 * wm_destroy_window() deklariert sein, das sie als Sicherheitsnetz
 * mitprueft: wird das modale Fenster zerstoert, ohne dass es sich
 * selbst per wm_modal_aufheben() abgemeldet hat, waere das System
 * sonst fuer immer gesperrt. */
static int modal_fenster = -1;

static void wm_mark_dirty_ereignis(void);   /* siehe "Schaden eines Ereignisses eingrenzen" */

/* Fenster-Array */
static struct window windows[WM_MAX_WINDOWS];
static int window_count = 0;
static int focused_window = -1;
static int next_z = 1;

/* Drag-State */
static int drag_window = -1;
static void wm_mark_window_rect(const struct window* w);
static int drag_offset_x = 0;
static int drag_offset_y = 0;

/* Resize-State */
static int resize_window = -1;
static wm_hit_area_t resize_edge = WM_HIT_NONE;
static int resize_start_mx = 0, resize_start_my = 0;
static int resize_start_x = 0, resize_start_y = 0;
static int resize_start_w = 0, resize_start_h = 0;

/* ═══════════════════════════════════════════
 * Hilfsfunktionen
 * ═══════════════════════════════════════════ */

/* Text direkt auf den Framebuffer zeichnen (ohne Console-Cursor zu beeinflussen) */
static void draw_text(int32_t x, int32_t y, const char* text,
                      uint32_t fg, uint32_t bg, int transparent_bg) {
    text = tr(text);
    font_text_fb(x, y, text, fg, transparent_bg ? -1 : (int64_t)bg, 0, -1);
}

/* 3D-Bevel zeichnen (Raised) */
static void draw_raised(uint32_t x, uint32_t y, uint32_t w, uint32_t h) {
    fb_draw_hline(x, y, w, COL_HIGHLIGHT);
    fb_draw_vline(x, y, h, COL_HIGHLIGHT);
    fb_draw_hline(x, y + h - 1, w, COL_DARK_SHADOW);
    fb_draw_vline(x + w - 1, y, h, COL_DARK_SHADOW);
    if (w > 2 && h > 2) {
        fb_draw_hline(x + 1, y + 1, w - 2, COL_WINDOW_BG);
        fb_draw_vline(x + 1, y + 1, h - 2, COL_WINDOW_BG);
        fb_draw_hline(x + 1, y + h - 2, w - 2, COL_SHADOW);
        fb_draw_vline(x + w - 2, y + 1, h - 2, COL_SHADOW);
    }
}

/* 3D-Bevel zeichnen (Sunken) */
static void draw_sunken(uint32_t x, uint32_t y, uint32_t w, uint32_t h) {
    fb_draw_hline(x, y, w, COL_SHADOW);
    fb_draw_vline(x, y, h, COL_SHADOW);
    fb_draw_hline(x, y + h - 1, w, COL_HIGHLIGHT);
    fb_draw_vline(x + w - 1, y, h, COL_HIGHLIGHT);
    if (w > 2 && h > 2) {
        fb_draw_hline(x + 1, y + 1, w - 2, COL_DARK_SHADOW);
        fb_draw_vline(x + 1, y + 1, h - 2, COL_DARK_SHADOW);
        fb_draw_hline(x + 1, y + h - 2, w - 2, COL_WINDOW_BG);
        fb_draw_vline(x + w - 2, y + 1, h - 2, COL_WINDOW_BG);
    }
}

/* Kleinen Button zeichnen (Close/Min/Max) */
static void draw_small_button(uint32_t x, uint32_t y, uint32_t w, uint32_t h) {
    fb_fill_rect(x, y, w, h, COL_WINDOW_BG);
    draw_raised(x, y, w, h);
}

/* ═══════════════════════════════════════════
 * Window Manager Init
 * ═══════════════════════════════════════════ */

void wm_init(void) {
    memset(windows, 0, sizeof(windows));
    window_count = 0;
    focused_window = -1;
    next_z = 1;
    drag_window = -1;
    resize_window = -1;
    start_menu_open = 0;
}

/* ═══════════════════════════════════════════
 * Fenster-Verwaltung
 * ═══════════════════════════════════════════ */

int wm_create_window(const char* title, int32_t x, int32_t y,
                     uint32_t w, uint32_t h, uint32_t flags) {
    wm_mark_dirty();
    /* Freien Slot finden */
    int id = -1;
    for (int i = 0; i < WM_MAX_WINDOWS; i++) {
        if (!(windows[i].flags & WF_VISIBLE)) {
            id = i;
            break;
        }
    }
    if (id < 0) return -1;

    struct window* win = &windows[id];
    win->id = id;
    win->x = x;
    win->y = y;
    win->width = w;
    win->height = h;
    win->flags = flags | WF_VISIBLE | WF_HAS_TITLEBAR | WF_RESIZABLE | WF_CLOSEABLE;
    win->z_order = next_z++;
    win->on_paint = 0;
    win->on_event = 0;
    win->menubar = 0; win->on_menu = 0; win->knoepfe = 0; win->cursortasten = 0;
    win->task_id = task_current_id();   /* fuer wm_destroy_windows_for_task() —
                                          * das Programm, das gerade
                                          * wm_create_window() aufruft, ist
                                          * der Besitzer dieses Fensters */

    /* Titel kopieren */
    int len = 0;
    while (title[len] && len < 63) {
        win->title[len] = title[len];
        len++;
    }
    win->title[len] = 0;

    /* Restore-Position merken */
    win->restore_x = x;
    win->restore_y = y;
    win->restore_w = w;
    win->restore_h = h;

    if (id >= window_count) window_count = id + 1;

    /* Focus auf neues Fenster */
    wm_focus_window(id);

    return id;
}

extern void gui_fenster_zerstoert(int win_id);   /* syscall_gui.c: Programmfenster-Puffer freigeben */

void wm_destroy_window(int id) {
    wm_mark_dirty();
    if (id < 0 || id >= WM_MAX_WINDOWS) return;
    windows[id].flags = 0;
    fp_freigeben(id);
    gui_fenster_zerstoert(id);
    wg_textfeld_fenster_vergessen(id);

    /* Sicherheitsnetz: wird ausgerechnet das modale Fenster
     * zerstoert, ohne dass es sich selbst per wm_modal_aufheben()
     * abgemeldet hat, bliebe das System sonst fuer immer gesperrt
     * (siehe wm_handle_mouse — jeder Klick ausserhalb des modalen
     * Fensters wird ignoriert, und wenn das modale Fenster gar
     * nicht mehr existiert, kommt man nirgendwo mehr hin). */
    if (modal_fenster == id) {
        modal_fenster = -1;
    }

    if (focused_window == id) {
        focused_window = -1;
        /* Nächstes Fenster fokussieren */
        int highest_z = -1;
        for (int i = 0; i < window_count; i++) {
            if ((windows[i].flags & WF_VISIBLE) && !(windows[i].flags & WF_MINIMIZED)) {
                if (windows[i].z_order > highest_z) {
                    highest_z = windows[i].z_order;
                    focused_window = i;
                }
            }
        }
    }
}

/* Id des ersten sichtbaren Fensters einer Task, -1 = keins (z.B. Telefon: schon offen? dann nach vorn) */
int wm_fenster_der_task(int task_id) {
    for (int i = 0; i < WM_MAX_WINDOWS; i++)
        if ((windows[i].flags & WF_VISIBLE) && windows[i].task_id == task_id) return i;
    return -1;
}

void wm_destroy_windows_for_task(int task_id) {
    /* Rueckwaerts, weil wm_destroy_window() den Fokus neu vergibt und
     * dabei window_count/z_order-Vergleiche anstellt — Vorwaertsdurchlauf
     * waere hier kein Problem, aber rueckwaerts spart das erneute
     * Durchlaufen bereits geleerter Slots keinen Unterschied macht,
     * schadet also nicht und ist das uebliche Muster bei so einer
     * Aufraeum-Schleife. */
    for (int i = WM_MAX_WINDOWS - 1; i >= 0; i--) {
        if ((windows[i].flags & WF_VISIBLE) && windows[i].task_id == task_id) {
            wm_destroy_window(i);
        }
    }
}

/* Alle offenen Fenster schliessen (Phase 6, Schritt 14 — Abmelden).
 * Beim Abmelden soll die naechste Person nicht noch die offenen
 * Fenster der vorherigen Sitzung sehen. Bewusst schlicht: kein
 * "ungespeicherte Aenderungen?"-Nachfragen — das muesste man vorher
 * selbst bedenken (siehe Notepad, das ohnehin noch kein Speichern
 * kennt — Phase 7). */
void wm_close_all_windows(void) {
    { extern int* __wmidreg_start[]; extern int* __wmidreg_end[]; for (int** p = __wmidreg_start; p < __wmidreg_end; p++) **p = -1; }
    /* Programme der alten Sitzung (Ring 3) beenden: ihre Fenster verschwinden ohnehin, und ohne Fenster liefen sie sonst unsichtbar weiter
     * (Aufgaben- und Speicherverbrauch wuchs mit jeder Abmeldung). */
    for (int i = 0; i < WM_MAX_WINDOWS; i++) {
        if (!(windows[i].flags & WF_VISIBLE)) continue;
        int tid = windows[i].task_id;
        struct task* tk = tid > 0 ? task_get_by_index(tid) : 0;
        if (tk && tk->ring == 3 && tid != task_current_id()) task_kill(tid);
    }
    for (int i = 0; i < window_count; i++) {
        if (windows[i].flags & WF_VISIBLE) {
            wm_destroy_window(i);
        }
    }
    wm_mark_dirty();
}

/* Fenstertitel nachtraeglich aendern (Phase 7 — Notepad zeigt den
 * Dateinamen im Titel, sobald eine Datei geladen/gespeichert wird). */
void wm_set_title(int id, const char* titel) {
    if (id < 0 || id >= WM_MAX_WINDOWS) return;
    if (!(windows[id].flags & WF_VISIBLE)) return;

    int i = 0;
    while (titel[i] && i < (int)sizeof(windows[id].title) - 1) {
        windows[id].title[i] = titel[i];
        i++;
    }
    windows[id].title[i] = 0;
    zus_voll();
}

int wm_start_menu_offen(void) { return start_menu_open; }
int wm_fokus_fenster(void) { return focused_window; }

/* Die Stapelnummern (z_order) wuchsen mit jedem Fokuswechsel ohne Obergrenze; Schleifen, die sie von WM_MAX_WINDOWS abwaerts durchsuchten,
 * uebersahen darum nach einiger Zeit die obersten Fenster (Klick/Rechtsklick ging "durch" auf ein Fenster darunter). Jetzt: bei grossen Werten
 * werden die Nummern der vorhandenen Fenster auf 1..n zurueckgesetzt (Reihenfolge bleibt). */
static void wm_z_verdichten(void) {
    int ids[WM_MAX_WINDOWS]; int n = 0;
    for (int i = 0; i < WM_MAX_WINDOWS; i++) if (windows[i].flags & WF_VISIBLE) ids[n++] = i;
    for (int a = 1; a < n; a++) {                      /* nach z_order aufsteigend sortieren (Einfuegen) */
        int v = ids[a], b = a - 1;
        while (b >= 0 && windows[ids[b]].z_order > windows[v].z_order) { ids[b + 1] = ids[b]; b--; }
        ids[b + 1] = v;
    }
    for (int a = 0; a < n; a++) windows[ids[a]].z_order = a + 1;
    next_z = n + 1;
}

/* Fokus abgeben (Klick auf den Desktop): das Fenster verliert den Fokus, ohne dass ein anderes ihn bekommt. */
void wm_fokus_entziehen(void) {
    if (focused_window < 0) return;
    windows[focused_window].flags &= ~WF_FOCUSED;
    int alt = focused_window;
    focused_window = -1;
    if (windows[alt].on_event) (fp_ungueltig(alt), windows[alt].on_event)(alt, WM_EVENT_UNFOCUS, 0, 0);
    zus_voll();
}

void wm_focus_window(int id) {
    zus_voll();
    if (next_z > 512) wm_z_verdichten();
    if (id < 0 || id >= WM_MAX_WINDOWS) return;
    if (!(windows[id].flags & WF_VISIBLE)) return;

    /* Altem Fenster Focus entziehen */
    if (focused_window >= 0 && focused_window != id) {
        windows[focused_window].flags &= ~WF_FOCUSED;
        if (windows[focused_window].on_event)
            (fp_ungueltig(focused_window), windows[focused_window].on_event)(focused_window, WM_EVENT_UNFOCUS, 0, 0);
    }

    /* Neues Fenster fokussieren und nach vorne bringen */
    windows[id].flags |= WF_FOCUSED;
    windows[id].z_order = next_z++;

    focused_window = id;

    if (windows[id].on_event)
        (fp_ungueltig(id), windows[id].on_event)(id, WM_EVENT_FOCUS, 0, 0);
}

void wm_minimize_window(int id) {
    if (id < 0 || id >= WM_MAX_WINDOWS) return;

    /* Sicherheitsnetz: das modale Fenster darf sich nicht
     * minimieren lassen — WF_NO_MIN_MAX verhindert das schon beim
     * Zeichnen/Hit-Test, aber diese zweite Absicherung schadet
     * nicht, falls ein spaeterer Codepfad wm_minimize_window()
     * direkt aufruft, ohne ueber die Titelleiste zu gehen. Ohne
     * das: Deadlock — Fenster weg, Modal-Sperre bleibt, nichts
     * geht mehr (siehe WF_NO_MIN_MAX-Kommentar in wm.h). */
    if (id == modal_fenster) return;

    windows[id].flags |= WF_MINIMIZED;

    if (focused_window == id) {
        focused_window = -1;
    }
}

/* Nach einer UI-Skalierungsaenderung (logische Bildschirmgroesse hat sich geaendert): Fenster in den sichtbaren Bereich bringen.
 * Maximierte Fenster passen sich an; Programmfenster (eigener Pixelpuffer fester Groesse) werden nur verschoben. */
extern int gui_ist_programmfenster(int win_id);
extern int gui_zeiger_form(int win_id);
void wm_bildschirm_geaendert(void) {
    for (int k = 0; k < WM_MAX_WINDOWS; k++) fp_freigeben(k);   /* Groessen/Lagen aendern sich */
    int32_t W = (int32_t)fb_get_width(), H = (int32_t)fb_get_height() - TASKBAR_H;
    for (int i = 0; i < WM_MAX_WINDOWS; i++) {
        struct window* w = &windows[i];
        if (!(w->flags & WF_VISIBLE)) continue;
        int prog = gui_ist_programmfenster(i);
        if (w->flags & WF_MAXIMIZED) {
            w->x = 0; w->y = 0; w->width = (uint32_t)W; w->height = (uint32_t)H;
        } else {
            if (!prog) {
                if ((int32_t)w->width > W) w->width = (uint32_t)W;
                if ((int32_t)w->height > H) w->height = (uint32_t)H;
            }
            if (w->x + (int32_t)w->width > W) w->x = W - (int32_t)w->width;
            if (w->y + (int32_t)w->height > H) w->y = H - (int32_t)w->height;
            if (w->x < 0) w->x = 0;
            if (w->y < 0) w->y = 0;
        }
        if (!prog) {
            if ((int32_t)w->restore_w > W) w->restore_w = (uint32_t)W;
            if ((int32_t)w->restore_h > H) w->restore_h = (uint32_t)H;
        }
        if (w->restore_x + (int32_t)w->restore_w > W) w->restore_x = W - (int32_t)w->restore_w;
        if (w->restore_y + (int32_t)w->restore_h > H) w->restore_y = H - (int32_t)w->restore_h;
        if (w->restore_x < 0) w->restore_x = 0;
        if (w->restore_y < 0) w->restore_y = 0;
    }
    drag_window = -1; resize_window = -1;
    start_menu_open = 0;
    wm_menu_close();
    wm_mark_dirty();
}

void wm_maximize_window(int id) {
    if (id < 0 || id >= WM_MAX_WINDOWS) return;
    struct window* win = &windows[id];

    if (win->flags & WF_MAXIMIZED) {
        /* Restore */
        wm_restore_window(id);
        return;
    }

    /* Position merken */
    win->restore_x = win->x;
    win->restore_y = win->y;
    win->restore_w = win->width;
    win->restore_h = win->height;

    /* Maximieren: ganze Fläche minus Taskbar */
    {
        int32_t l, o, r, u;   /* Bildschirm, auf dem das Fenster liegt (bei einem Bildschirm: ganzer Bildschirm) */
        bildschirm_grenzen(win->x + (int32_t)win->width / 2, win->y + 8, &l, &o, &r, &u);
        win->x = l;
        win->y = o;
        win->width = (uint32_t)(r - l);
        win->height = (uint32_t)(u - o) - TASKBAR_H;
    }
    win->flags |= WF_MAXIMIZED;
}

void wm_restore_window(int id) {
    if (id < 0 || id >= WM_MAX_WINDOWS) return;
    struct window* win = &windows[id];

    if (win->flags & WF_MINIMIZED) {
        win->flags &= ~WF_MINIMIZED;
        wm_focus_window(id);
    }

    if (win->flags & WF_MAXIMIZED) {
        win->x = win->restore_x;
        win->y = win->restore_y;
        win->width = win->restore_w;
        win->height = win->restore_h;
        win->flags &= ~WF_MAXIMIZED;
    }
}

void wm_set_paint_callback(int id, wm_paint_callback_t callback) {
    if (id < 0 || id >= WM_MAX_WINDOWS) return;
    windows[id].on_paint = callback;
}

void wm_set_event_callback(int id, wm_event_callback_t callback) {
    if (id < 0 || id >= WM_MAX_WINDOWS) return;
    windows[id].on_event = callback;
}

struct window* wm_get_window(int id) {
    if (id < 0 || id >= WM_MAX_WINDOWS) return 0;
    return &windows[id];
}

/*
 * Versatz von der Fensterecke bis zum Ursprung der Zeichenflaeche.
 *
 * Warum das gebraucht wird: Klick-Ereignisse kommen mit
 * Koordinaten relativ zur FENSTERECKE an (also inklusive Rahmen,
 * Titelleiste und ggf. Menueleiste). Der Paint-Callback bekommt
 * dagegen bereits den Ursprung der Zeichenflaeche.
 *
 * Wer in einem Programm Klicks auf gezeichnete Elemente pruefen
 * will, muss diesen Versatz abziehen — sonst liegen Zeichnung und
 * Trefferflaeche um Rahmen und Titelleiste auseinander.
 */
static uint32_t menue_gesamt_h(struct window* win);
void wm_client_offset(int id, int32_t* ox, int32_t* oy) {
    int32_t x = BORDER_W + 2;
    int32_t y = BORDER_W + TITLEBAR_H + 2;

    if (id >= 0 && id < WM_MAX_WINDOWS && windows[id].menubar) {
        y += (int32_t)menue_gesamt_h(&windows[id]);
    }

    if (ox) *ox = x;
    if (oy) *oy = y;
}

void wm_get_client_rect(int id, int32_t* cx, int32_t* cy,
                        uint32_t* cw, uint32_t* ch) {
    if (id < 0 || id >= WM_MAX_WINDOWS) return;
    struct window* win = &windows[id];

    uint32_t menu_h = win->menubar ? menue_gesamt_h(win) : 0;

    *cx = win->x + BORDER_W;
    *cy = win->y + BORDER_W + TITLEBAR_H + menu_h;
    *cw = win->width - 2 * BORDER_W;
    *ch = win->height - 2 * BORDER_W - TITLEBAR_H - menu_h;
}

/* ═══════════════════════════════════════════
 * Menüleisten
 * ═══════════════════════════════════════════ */

/* Welches Menü ist gerade aufgeklappt? -1 = keines */
static void draw_kontext(void);
static int  kontext_klick(int32_t mx, int32_t my);

static int menu_open_win  = -1;
static int menu_open_index = -1;

/* Aufgeklapptes Untermenue: Index des Eintrags im offenen Menue.
 * -1 = keines offen. */
static int submenu_index = -1;

#define MENU_PAD_X      8      /* Abstand links/rechts je Titel */
#define MENU_ITEM_H     16     /* Höhe eines Eintrags im Aufklapp */
#define MENU_SEP_H       6     /* Höhe einer Trennlinie */
#define MENU_DROP_W    140     /* Mindestbreite des Aufklappmenues (siehe menu_drop_breite) */

void wm_set_menubar(int id, struct wm_menubar* bar,
                    wm_menu_callback_t callback) {
    if (id < 0 || id >= WM_MAX_WINDOWS) return;
    windows[id].menubar = bar;
    windows[id].on_menu = callback;
}

static struct wm_menubar einfach_bar = {
    .menu_count = 2,
    .menus = {
        { .title = "Datei", .item_count = 1, .items = { { "Schliessen", 1, 1, 0 } } },
        { .title = "?",     .item_count = 1, .items = { { "Info", 2, 1, 0 } } },
    }
};
static void einfach_klick(int id, int punkt) {
    if (id < 0 || id >= WM_MAX_WINDOWS) return;
    if (punkt == 1) { if (windows[id].on_event) windows[id].on_event(id, WM_EVENT_CLOSE, 0, 0); return; }
    if (punkt == 2) {
        static char titel[64];
        int i = 0; while (windows[id].title[i] && i < 63) { titel[i] = windows[id].title[i]; i++; } titel[i] = 0;
        programm_hinweis_open(titel, "Programm unter Win95OS.", "Version " WIN95OS_VERSION, 0);
    }
}
void wm_menubar_einfach(int id) {
    if (id < 0 || id >= WM_MAX_WINDOWS || windows[id].menubar) return;
    wm_set_menubar(id, &einfach_bar, einfach_klick);
    windows[id].height += WM_MENUBAR_H;
}

int wm_menu_is_open(void) { return menu_open_win >= 0; }

void wm_menu_close(void) {
    if (menu_open_win >= 0) {
        menu_open_win = -1;
        menu_open_index = -1;
        submenu_index = -1;
        zus_voll();
    }
}

/* Breite eines Menütitels in der Leiste */
static uint32_t menu_title_width(const char* titel) {
    if (titel) titel = tr(titel);          /* Breite des gezeigten (uebersetzten) Titels */
    uint32_t n = 0;
    while (titel && titel[n]) n++;
    return n * FONT_WIDTH + 2 * MENU_PAD_X;
}

/* X-Position eines Menütitels relativ zum Fensterrand */
static int32_t menu_title_x(struct wm_menubar* bar, int index) {
    int32_t x = 2;
    for (int i = 0; i < index && i < bar->menu_count; i++) {
        x += (int32_t)menu_title_width(bar->menus[i].title);
    }
    return x;
}

/* Breite eines Aufklappmenues (Nov 2026: vorher fest 140 Pixel, laengere Eintraege ragten heraus): laengster
 * uebersetzter Text, mindestens 140, hoechstens Bildschirmbreite */
static uint32_t menu_text_breite(const char* t) { if (!t) return 0; t = tr(t); uint32_t n = 0; while (t[n]) n++; return n * FONT_WIDTH; }
static uint32_t menu_drop_breite(struct wm_menu* m) {
    uint32_t w = 140;
    for (int i = 0; i < m->item_count; i++) {
        const char* l = m->items[i].label;
        if (!l || (l[0] == '-' && l[1] == 0)) continue;
        uint32_t b = menu_text_breite(l) + 18 + 10 + (m->items[i].sub_count > 0 ? 14 : 0);
        if (b > w) w = b;
    }
    uint32_t max = fb_get_width() > 16 ? fb_get_width() - 8 : 140;
    return w > max ? max : w;
}
static uint32_t menu_sub_breite(struct wm_menu_item* it) {
    uint32_t w = 140;
    for (int i = 0; i < it->sub_count; i++) { uint32_t b = menu_text_breite(it->sub[i].label) + 10 + 10; if (b > w) w = b; }
    uint32_t max = fb_get_width() > 16 ? fb_get_width() - 8 : 140;
    return w > max ? max : w;
}
/* linke Kante: unter dem Titel, aber nicht ueber den rechten Bildschirmrand hinaus */
/* Rechte und untere Kante des Bildschirms, auf dem der Punkt liegt (bei einem Bildschirm: der ganze Bildschirm); l/o = linke/obere Kante */
static void bildschirm_grenzen(int32_t x, int32_t y, int32_t* l, int32_t* o, int32_t* r, int32_t* u) {
    if (fb_mehrere_bildschirme()) {
        const struct monitor* m = monitor_hole(monitor_naechster(x, y));
        *l = m->x; *o = m->y; *r = m->x + (int32_t)m->breite; *u = m->y + (int32_t)m->hoehe;
    } else { *l = 0; *o = 0; *r = (int32_t)fb_get_width(); *u = (int32_t)fb_get_height(); }
}
static int32_t menu_drop_x(int32_t dx, uint32_t w) {
    int32_t l, o, sw, u; bildschirm_grenzen(dx, 0, &l, &o, &sw, &u);
    if (dx + (int32_t)w > sw) dx = sw - (int32_t)w;
    return dx < l ? l : dx;
}
static int32_t menu_sub_x(int32_t dx, uint32_t dw, uint32_t sw_) {
    int32_t l, o, sw, u; bildschirm_grenzen(dx, 0, &l, &o, &sw, &u);
    int32_t sx = dx + (int32_t)dw - 4;
    if (sx + (int32_t)sw_ > sw) sx = dx - (int32_t)sw_ + 4;           /* kein Platz rechts: links daneben */
    return sx < l ? l : sx;
}

/* Höhe eines Aufklappmenüs */
static uint32_t menu_drop_height(struct wm_menu* m) {
    uint32_t h = 4;
    for (int i = 0; i < m->item_count; i++) {
        int trenner = (m->items[i].label == 0 ||
                       (m->items[i].label[0] == '-' &&
                        m->items[i].label[1] == 0));
        h += trenner ? MENU_SEP_H : MENU_ITEM_H;
    }
    return h;
}

/* ── Knopfleiste: jeder Menuepunkt (auch Untermenue-Eintraege) als Knopf, umbrechend ── */
#define KL_KNOPF_H 22
#define KL_ABSTAND 4
/* modus 0: Hoehe messen; 1: zeichnen; 2: Treffer (mx,my) -> *id_aus, Rueckgabe 1 = getroffen (auch bei ausgegraut: *akt) */
static uint32_t knopfleiste_gehe(struct window* win, int modus, int32_t mx, int32_t my, int* id_aus, int* akt) {
    if (!win->knoepfe || !win->menubar) return 0;
    int32_t bx = win->x + BORDER_W;
    int32_t by = win->y + BORDER_W + TITLEBAR_H + WM_MENUBAR_H;
    int32_t breite = (int32_t)win->width - 2 * BORDER_W;
    int32_t x = KL_ABSTAND, y = KL_ABSTAND; int32_t zeilen = 1, treffer = 0;
    for (int m = 0; m < win->menubar->menu_count; m++) {
        struct wm_menu* me = &win->menubar->menus[m];
        for (int i = 0; i < me->item_count; i++) {
            struct wm_menu_item* it = &me->items[i];
            if (it->label == 0 || (it->label[0] == '-' && it->label[1] == 0)) continue;
            int n = it->sub_count > 0 ? it->sub_count : 1;
            for (int k = 0; k < n; k++) {
                const char* t = it->sub_count > 0 ? it->sub[k].label : it->label;
                int id = it->sub_count > 0 ? it->sub[k].id : it->id;
                int en = it->sub_count > 0 ? it->sub[k].enabled : it->enabled;
                if (!t) continue;
                int len = 0; while (t[len]) len++;
                int32_t w = len * FONT_WIDTH + 16;
                if (x + w > breite - KL_ABSTAND && x > KL_ABSTAND) { x = KL_ABSTAND; y += KL_KNOPF_H + KL_ABSTAND; zeilen++; }
                if (modus == 1) {
                    wg_reg_fenster(win->id);
                    wg_knopf(bx + x, by + y, (uint32_t)w, KL_KNOPF_H, t, it->checked && it->sub_count == 0, en);
                } else if (modus == 2 && mx >= bx + x && mx < bx + x + w && my >= by + y && my < by + y + KL_KNOPF_H) {
                    if (id_aus) *id_aus = id; if (akt) *akt = en; treffer = 1;
                }
                x += w + KL_ABSTAND;
            }
        }
    }
    if (modus == 2) return (uint32_t)treffer;
    return (uint32_t)(zeilen * (KL_KNOPF_H + KL_ABSTAND) + KL_ABSTAND);
}
static uint32_t menue_gesamt_h(struct window* win) {
    if (!win->menubar) return 0;
    return WM_MENUBAR_H + knopfleiste_gehe(win, 0, 0, 0, 0, 0);
}

void wm_cursortasten(int id) { if (id >= 0 && id < WM_MAX_WINDOWS) windows[id].cursortasten = 1; }

void wm_menubar_knoepfe(int id, int an) {
    if (id < 0 || id >= WM_MAX_WINDOWS || !windows[id].menubar) return;
    if (!!windows[id].knoepfe == !!an) return;
    windows[id].knoepfe = (uint8_t)!!an;
    uint32_t h = knopfleiste_gehe(&windows[id], 0, 0, 0, 0, 0);
    if (an) windows[id].height += h; else if (windows[id].height > h) windows[id].height -= h;
    zus_voll();
}

/* Die Menüleiste eines Fensters zeichnen */
/* ── Menues: Hover und Aufleuchten ──
 * Wie in Windows 95: der Eintrag unter dem Zeiger ist dunkelblau mit weisser Schrift; wird er gewaehlt, leuchtet er
 * kurz auf (zweimal an, einmal aus), danach schliesst das Menue und die Aktion laeuft. Waehrend des Aufleuchtens
 * werden weitere Klicks verbraucht. */
static int32_t menue_mx = -1, menue_my = -1;          /* letzte Mausposition (fuer den Hover beim Zeichnen) */
static struct { int art; int idx; int wid; int iid; uint64_t t0; int phase; } blitz;   /* art: 0 aus, 1 Kontextmenue, 2 Menueeintrag, 3 Untermenueeintrag */
#define BLITZ_TAKT 5                                   /* Ticks (10 ms) je Phase: an, aus, an */
static int menue_zeile_heiss(int art, int idx, int enabled, int32_t x, int32_t y, int32_t w, int32_t h) {
    if (!enabled) return 0;
    if (blitz.art) return blitz.art == art && blitz.idx == idx && blitz.phase != 1;
    return menue_mx >= x && menue_mx < x + w && menue_my >= y && menue_my < y + h;
}
static void menue_zeile_zeichnen(int32_t x, int32_t y, int32_t w, int32_t h, int heiss) {
    if (heiss) fb_fill_rect(x + 2, y, (uint32_t)(w - 4), (uint32_t)h, COLOR_NAVY);
}

static void draw_menubar(struct window* win) {
    if (!win->menubar) return;

    int32_t  bx = win->x + BORDER_W;
    int32_t  by = win->y + BORDER_W + TITLEBAR_H;
    uint32_t bw = win->width - 2 * BORDER_W;

    fb_fill_rect(bx, by, bw, WM_MENUBAR_H, COLOR_LIGHT_GREY);
    /* Feine Trennlinie nach unten */
    fb_draw_hline(bx, by + WM_MENUBAR_H - 1, bw, COLOR_DARK_GREY);

    for (int i = 0; i < win->menubar->menu_count; i++) {
        struct wm_menu* m = &win->menubar->menus[i];
        int32_t  tx = bx + menu_title_x(win->menubar, i);
        uint32_t tw = menu_title_width(m->title);

        int offen = (menu_open_win == win->id && menu_open_index == i);

        if (offen) {
            fb_fill_rect(tx, by + 1, tw, WM_MENUBAR_H - 2, COLOR_NAVY);
            draw_text(tx + MENU_PAD_X, by + 5, m->title,
                      COLOR_WHITE, COLOR_NAVY, 0);
        } else {
            draw_text(tx + MENU_PAD_X, by + 5, m->title,
                      COLOR_BLACK, COLOR_LIGHT_GREY, 0);
        }
    }
}

/* Das aufgeklappte Menü zeichnen — kommt ganz zuletzt, damit es
 * über allen Fenstern liegt. */
static void draw_open_menu(void) {
    if (menu_open_win < 0) return;

    struct window* win = &windows[menu_open_win];
    if (!win->menubar) return;
    if (menu_open_index >= win->menubar->menu_count) return;

    struct wm_menu* m = &win->menubar->menus[menu_open_index];

    uint32_t dw = menu_drop_breite(m);
    int32_t  dx = menu_drop_x(win->x + BORDER_W + menu_title_x(win->menubar, menu_open_index), dw);
    int32_t  dy = win->y + BORDER_W + TITLEBAR_H + WM_MENUBAR_H;
    uint32_t dh = menu_drop_height(m);

    /* Kasten mit Win95-Relief */
    fb_fill_rect(dx, dy, dw, dh, COLOR_LIGHT_GREY);
    draw_raised(dx, dy, dw, dh);

    int32_t y = dy + 2;
    for (int i = 0; i < m->item_count; i++) {
        struct wm_menu_item* it = &m->items[i];

        int trenner = (it->label == 0 ||
                       (it->label[0] == '-' && it->label[1] == 0));

        if (trenner) {
            fb_draw_hline(dx + 4, y + MENU_SEP_H / 2,
                          dw - 8, COLOR_DARK_GREY);
            fb_draw_hline(dx + 4, y + MENU_SEP_H / 2 + 1,
                          dw - 8, COLOR_WHITE);
            y += MENU_SEP_H;
            continue;
        }

        int heiss = menue_zeile_heiss(2, i, it->enabled, dx, y, (int32_t)dw, MENU_ITEM_H);
        uint32_t bg = heiss ? COLOR_NAVY : COLOR_LIGHT_GREY;
        uint32_t farbe = !it->enabled ? COLOR_DARK_GREY : heiss ? COLOR_WHITE : COLOR_BLACK;
        menue_zeile_zeichnen(dx, y, (int32_t)dw, MENU_ITEM_H, heiss);

        if (it->checked) {
            draw_text(dx + 6, y + 4, "*", farbe, bg, 0);
        }
        draw_text(dx + 18, y + 4, it->label, farbe,
                  bg, 0);

        /* Dreieck rechts, wenn ein Untermenue dranhaengt */
        if (it->sub_count > 0) {
            int32_t px = dx + (int32_t)dw - 12;
            for (int k = 0; k < 5; k++) {
                fb_draw_vline(px + k, y + 4 + k, (5 - k) * 2 - 1, farbe);
            }
        }

        y += MENU_ITEM_H;
    }

    /* ── Aufgeklapptes Untermenue ──
     * Erscheint rechts neben dem Eintrag, dem es gehoert. */
    if (submenu_index >= 0 && submenu_index < m->item_count) {
        struct wm_menu_item* it = &m->items[submenu_index];
        if (it->sub_count > 0) {

            /* Wo sitzt der Eintrag? */
            int32_t sy = dy + 2;
            for (int i = 0; i < submenu_index; i++) {
                int tr = (m->items[i].label == 0 ||
                          (m->items[i].label[0] == '-' &&
                           m->items[i].label[1] == 0));
                sy += tr ? MENU_SEP_H : MENU_ITEM_H;
            }

            uint32_t sw = menu_sub_breite(it);
            int32_t sx = menu_sub_x(dx, dw, sw);
            uint32_t sh = it->sub_count * MENU_ITEM_H + 4;

            fb_fill_rect(sx, sy, sw, sh, COLOR_LIGHT_GREY);
            draw_raised(sx, sy, sw, sh);

            for (int i = 0; i < it->sub_count; i++) {
                int32_t zy = sy + 2 + i * MENU_ITEM_H;
                int heiss = menue_zeile_heiss(3, i, it->sub[i].enabled, sx, zy, (int32_t)sw, MENU_ITEM_H);
                uint32_t f = !it->sub[i].enabled ? COLOR_DARK_GREY : heiss ? COLOR_WHITE : COLOR_BLACK;
                menue_zeile_zeichnen(sx, zy, (int32_t)sw, MENU_ITEM_H, heiss);
                draw_text(sx + 10, sy + 6 + i * MENU_ITEM_H,
                          it->sub[i].label, f, heiss ? COLOR_NAVY : COLOR_LIGHT_GREY, 0);
            }
        }
    }
}

/*
 * Klick in Menüleiste oder aufgeklapptes Menü verarbeiten.
 * Rückgabe: 1 = Klick wurde verbraucht, 0 = weiterreichen.
 */
static int find_window_at(int32_t mx, int32_t my);
static int menu_handle_click(int32_t mx, int32_t my) {
    /* Ist ein Menü offen? Dann zuerst dort prüfen. */
    if (menu_open_win >= 0) {
        struct window* win = &windows[menu_open_win];
        if (win->menubar && menu_open_index < win->menubar->menu_count) {
            struct wm_menu* m = &win->menubar->menus[menu_open_index];

            uint32_t dw = menu_drop_breite(m);
            int32_t  dx = menu_drop_x(win->x + BORDER_W + menu_title_x(win->menubar, menu_open_index), dw);
            int32_t  dy = win->y + BORDER_W + TITLEBAR_H + WM_MENUBAR_H;
            uint32_t dh = menu_drop_height(m);

            /* Zuerst pruefen: Klick im aufgeklappten Untermenue? */
            if (submenu_index >= 0 && submenu_index < m->item_count) {
                struct wm_menu_item* si = &m->items[submenu_index];
                if (si->sub_count > 0) {

                    int32_t sy = dy + 2;
                    for (int i = 0; i < submenu_index; i++) {
                        int tr = (m->items[i].label == 0 ||
                                  (m->items[i].label[0] == '-' &&
                                   m->items[i].label[1] == 0));
                        sy += tr ? MENU_SEP_H : MENU_ITEM_H;
                    }

                    uint32_t sw = menu_sub_breite(si);
                    int32_t sx = menu_sub_x(dx, dw, sw);
                    uint32_t sh = si->sub_count * MENU_ITEM_H + 4;

                    if (mx >= sx && mx < sx + (int32_t)sw &&
                        my >= sy && my < sy + (int32_t)sh) {

                        int i = (my - sy - 2) / MENU_ITEM_H;
                        if (i >= 0 && i < si->sub_count &&
                            si->sub[i].enabled) {
                            if (blitz.art) return 1;
                            blitz.art = 3; blitz.idx = i; blitz.wid = menu_open_win; blitz.iid = si->sub[i].id; blitz.t0 = timer_get_ticks(); blitz.phase = 0;
                            zus_voll();
                        }
                        return 1;
                    }
                }
            }

            if (mx >= dx && mx < dx + (int32_t)dw &&
                my >= dy && my < dy + (int32_t)dh) {

                /* Welcher Eintrag? */
                int32_t y = dy + 2;
                for (int i = 0; i < m->item_count; i++) {
                    struct wm_menu_item* it = &m->items[i];
                    int trenner = (it->label == 0 ||
                                   (it->label[0] == '-' &&
                                    it->label[1] == 0));
                    int32_t h = trenner ? MENU_SEP_H : MENU_ITEM_H;

                    if (my >= y && my < y + h) {
                        if (!trenner && it->enabled) {
                            if (it->sub_count > 0) {
                                /* Untermenue auf- oder zuklappen */
                                submenu_index = (submenu_index == i)
                                                ? -1 : i;
                                zus_voll();
                            } else {
                                if (blitz.art) return 1;
                                blitz.art = 2; blitz.idx = i; blitz.wid = menu_open_win; blitz.iid = it->id; blitz.t0 = timer_get_ticks(); blitz.phase = 0;
                                zus_voll();
                            }
                        }
                        return 1;
                    }
                    y += h;
                }
                return 1;
            }
        }

        /* Klick daneben schließt das Menü — und wird verbraucht,
         * damit man nicht versehentlich etwas dahinter auslöst. */
        if (blitz.art) return 1;
        wm_menu_close();
        return 1;
    }

    /* Kein Menü offen: Klick in eine Menüleiste? Nur das oberste Fenster unter dem Zeiger zaehlt — liegt ein anderes
     * Fenster darueber (oder ist das untere minimiert), darf ein Klick nicht in dessen Menueleiste "durchfallen". */
    {
        int top = find_window_at(mx, my);
        if (top < 0) return 0;
        struct window* win = &windows[top];
        if (!win->menubar) return 0;

        int32_t  bx = win->x + BORDER_W;
        int32_t  by = win->y + BORDER_W + TITLEBAR_H;
        uint32_t bw = win->width - 2 * BORDER_W;

        if (mx < bx || mx >= bx + (int32_t)bw)   return 0;
        if (win->knoepfe && my >= by + WM_MENUBAR_H && my < by + (int32_t)menue_gesamt_h(win)) {   /* Knopfleiste */
            int id = 0, akt = 0;
            wm_focus_window(win->id);
            if (knopfleiste_gehe(win, 2, mx, my, &id, &akt) && akt && win->on_menu) { win->on_menu(win->id, id); wm_mark_dirty(); }
            return 1;
        }
        if (my < by || my >= by + WM_MENUBAR_H)  return 0;

        for (int k = 0; k < win->menubar->menu_count; k++) {
            int32_t  tx = bx + menu_title_x(win->menubar, k);
            uint32_t tw = menu_title_width(win->menubar->menus[k].title);

            if (mx >= tx && mx < tx + (int32_t)tw) {
                menu_open_win   = win->id;
                menu_open_index = k;
                submenu_index   = -1;
                wm_focus_window(win->id);
                zus_voll();
                return 1;
            }
        }
        return 1;   /* Leerraum in der Leiste */
    }
}

/* ═══════════════════════════════════════════
 * Rendering
 * ═══════════════════════════════════════════ */

void wm_draw_desktop(void) {
    uint32_t desktop_h = fb_get_height() - TASKBAR_H;
    fb_fill_rect(0, 0, fb_get_width(), desktop_h, desktop_farbe);
    if (fb_mehrere_bildschirme()) {   /* weitere Bildschirme: ganze Flaeche (ohne Taskleiste) in der Desktopfarbe */
        for (int mi = 1; mi < monitore_zahl(); mi++) {
            const struct monitor* m = monitor_hole(mi);
            fb_fill_rect((uint32_t)m->x, (uint32_t)m->y, m->breite, m->hoehe, desktop_farbe);
        }
    }

    /* Desktop-Icons zeichnen */
    desktop_draw();
}

/* ─── System Tray: Netzwerk-Symbol ───
 *
 * Klassisches Windows-95/98-Detail: zwei kleine "Rechner"-Symbole,
 * per Kabel verbunden — grau mit rotem X, wenn keine Karte da ist
 * ODER die Karte keinen Link hat (aus Sicht des Nutzers derselbe
 * praktische Zustand: "geht gerade nicht"); gruen, wenn eine Karte
 * registriert UND verbunden ist (dev->verbunden, siehe netdev.h/
 * rtl8139.c fuer die echte Link-Erkennung).
 */
static void wm_draw_netzwerk_symbol(uint32_t x, uint32_t y) {
    int karten = netdev_anzahl();
    int verbunden = 0;
    if (karten > 0) {
        struct netdev* dev = netdev_get(0);
        verbunden = dev && dev->verbunden;
    }

    uint32_t farbe = verbunden ? 0x0000A000 : 0x00808080;

    /* Zwei kleine Terminal-Rechtecke plus Verbindungslinie — bewusst
     * simpel gehalten (16x14px Symbolflaeche), passend zur restigen
     * pixeligen Icon-Sprache des Projekts (siehe systst_icon_* in
     * programme.c). */
    fb_fill_rect(x, y + 2, 6, 5, farbe);
    fb_fill_rect(x + 10, y + 2, 6, 5, farbe);
    fb_draw_hline(x + 6, y + 4, 4, COL_BLACK);
    fb_fill_rect(x + 2, y + 9, 3, 3, 0x00606060);
    fb_fill_rect(x + 12, y + 9, 3, 3, 0x00606060);

    if (!verbunden) {
        /* Rotes X quer ueber das gesamte Symbol — "kein Netzwerk"
         * und "keine Verbindung" sehen fuer den Nutzer absichtlich
         * gleich aus, siehe Kommentar oben. */
        for (int i = 0; i < 14; i++) {
            fb_put_pixel(x + (uint32_t)i, y + (uint32_t)i, 0x00E00000);
            fb_put_pixel(x + (uint32_t)i, y + 13 - (uint32_t)i, 0x00E00000);
        }
    }
}

/*
 * Akkustand-Symbol (Phase 9.5, Abschnitt 3.2) — nur gezeichnet, wenn
 * akku_vorhanden() (siehe akku.h/AKKU_STATUS.md); kein Akku = keine
 * Anzeige, wie bei einem gewoehnlichen Desktop-PC. Fuellstand als
 * Balken innerhalb des Gehaeuses, Farbe nach Ladezustand (rot/gelb/
 * gruen), kleiner Blitz-Andeutung beim Laden.
 */
static void wm_draw_akku_symbol(uint32_t x, uint32_t y) {
    if (!akku_vorhanden()) return;

    int prozent = akku_prozent();
    int laedt = akku_laedt();

    /* Gehaeuse: 16x10px + 2x4px Pluspol rechts — gleiche pixelige
     * Icon-Sprache wie wm_draw_netzwerk_symbol() oben. */
    fb_draw_rect(x, y + 2, 16, 10, COL_BLACK);
    fb_fill_rect(x + 16, y + 5, 2, 4, COL_BLACK);

    uint32_t farbe;
    if (prozent < 0) farbe = 0x00808080;         /* unbekannt — grau */
    else if (prozent <= 20) farbe = 0x00E00000;  /* rot */
    else if (prozent <= 50) farbe = 0x00D0A000;  /* gelb */
    else farbe = 0x0000A000;                     /* gruen */

    if (prozent >= 0) {
        uint32_t fuell_breite = (uint32_t)((14 * prozent) / 100);
        if (fuell_breite > 0) fb_fill_rect(x + 1, y + 3, fuell_breite, 8, farbe);
    }

    if (laedt) {
        fb_put_pixel(x + 8, y + 4, COL_HIGHLIGHT);
        fb_put_pixel(x + 7, y + 6, COL_HIGHLIGHT);
        fb_put_pixel(x + 8, y + 6, COL_HIGHLIGHT);
        fb_put_pixel(x + 8, y + 8, COL_HIGHLIGHT);
    }
}

/*
 * Bluetooth-Symbol im System Tray -- nur gezeichnet, wenn ein Adapter
 * bereit ist (bt_bereit()); ohne Adapter keine Anzeige, wie beim Akku.
 * Blau = mindestens eine Verbindung aktiv, grau = Adapter da, nichts
 * verbunden. Klick oeffnet Systemsteuerung > Bluetooth.
 */
static void wm_bt_linie(uint32_t x, uint32_t y, int x0, int y0, int x1, int y1, uint32_t farbe) {
    int dx = x1 > x0 ? x1 - x0 : x0 - x1, dy = y1 > y0 ? y1 - y0 : y0 - y1;
    int sx = x0 < x1 ? 1 : -1, sy = y0 < y1 ? 1 : -1, err = dx - dy;
    for (;;) {
        fb_put_pixel(x + (uint32_t)x0, y + (uint32_t)y0, farbe);
        if (x0 == x1 && y0 == y1) break;
        int e2 = 2 * err;
        if (e2 > -dy) { err -= dy; x0 += sx; }
        if (e2 < dx) { err += dx; y0 += sy; }
    }
}

static int wm_bt_verbunden(void) {
    for (int i = 0; i < 8; i++) { struct bt_verb* v = bt_verb_nr(i); if (v && v->aktiv) return 1; }
    return 0;
}

/*
 * WLAN-Symbol im System Tray -- nur gezeichnet, wenn eine WLAN-Karte da ist (wlan80211_karten_anzahl()).
 * Vier ansteigende Balken: blau = mit einem Netz verbunden, grau = Karte da, nicht verbunden.
 * Klick oeffnet Systemsteuerung > WLAN.
 */
static int wm_wlan_da(void) { return wlan80211_karten_anzahl() > 0; }

static void wm_draw_wlan_symbol(uint32_t x, uint32_t y) {
    if (!wm_wlan_da()) return;
    struct wlan80211_karte* k = wlan80211_karte_get(0);
    uint32_t f = (k && k->status == WLAN80211_VERBUNDEN) ? 0x000040D0 : 0x00808080;
    for (int i = 0; i < 4; i++) {
        uint32_t h = 3 + (uint32_t)i * 3;
        fb_fill_rect(x + 1 + (uint32_t)i * 4, y + 13 - h, 3, h, f);
    }
}

static void wm_draw_bluetooth_symbol(uint32_t x, uint32_t y) {
    if (!bt_bereit()) return;
    uint32_t f = wm_bt_verbunden() ? 0x000040D0 : 0x00808080;
    wm_bt_linie(x, y, 6, 0, 6, 13, f);
    wm_bt_linie(x, y, 6, 0, 10, 4, f);
    wm_bt_linie(x, y, 10, 4, 2, 10, f);
    wm_bt_linie(x, y, 6, 13, 10, 9, f);
    wm_bt_linie(x, y, 10, 9, 2, 3, f);
}

/*
 * Lautstaerke-Symbol im System Tray — nur gezeichnet, wenn
 * audio_verfuegbar() (AC'97 oder HDA erkannt, siehe audio.h); kein
 * Audio-Backend = keine Anzeige, wie auf einem Rechner ganz ohne
 * Soundkarte. Klick oeffnet das "Toene"-Applet (programme.c), das den
 * eigentlichen Regler hat — dieselbe Rolle wie das Akku-Symbol, das
 * zum Akkustand-Fenster fuehrt. "Stummgeschaltet" wird hier bewusst
 * ueber Lautstaerke==0 abgebildet statt einer eigenen Mute-Markierung
 * — audio.h kennt keinen separaten Mute-Zustand, siehe dort.
 */
static void wm_draw_lautstaerke_symbol(uint32_t x, uint32_t y) {
    if (!audio_verfuegbar()) return;

    uint32_t farbe = COL_BLACK;
    int stumm = (audio_get_volume() == 0);

    /* Lautsprecher-Koerper: kleines Rechteck */
    fb_fill_rect(x, y + 4, 4, 6, farbe);

    /* Trichter: nach rechts (weg vom Koerper) breiter werdende
     * senkrechte Linien — dasselbe simple Pixelkunst-Prinzip wie bei
     * wm_draw_netzwerk_symbol()/wm_draw_akku_symbol() oben, kein
     * echter Kreisbogen noetig. */
    for (int dx = 0; dx <= 5; dx++) {
        int halbhoehe = 1 + dx;
        fb_draw_vline(x + 4 + (uint32_t)dx, y + 7 - (uint32_t)halbhoehe,
                     (uint32_t)(2 * halbhoehe + 1), farbe);
    }

    if (stumm) {
        /* Rotes X ueber dem Bereich, wo sonst die Schallwellen waeren
         * — Lautsprecher-Koerper bleibt erkennbar, wie beim
         * Netzwerk-Symbol oben. */
        for (int i = 0; i < 7; i++) {
            fb_put_pixel(x + 9 + (uint32_t)i, y + 3 + (uint32_t)i, 0x00E00000);
            fb_put_pixel(x + 9 + (uint32_t)i, y + 11 - (uint32_t)i, 0x00E00000);
        }
    } else {
        /* Schallwellen: zwei lose Punktbogen statt echter Kreisboegen */
        fb_put_pixel(x + 11, y + 6, farbe);
        fb_put_pixel(x + 11, y + 8, farbe);
        fb_put_pixel(x + 13, y + 5, farbe);
        fb_put_pixel(x + 14, y + 6, farbe);
        fb_put_pixel(x + 14, y + 7, farbe);
        fb_put_pixel(x + 14, y + 8, farbe);
        fb_put_pixel(x + 13, y + 9, farbe);
    }
}

/* Tastatur-Symbol: Gehaeuse mit drei Tastenreihen; eingedrueckt, solange die Bildschirmtastatur sichtbar ist. */
/* Tray-Symbol: Betrachter ist mit der Bildschirmfreigabe verbunden (kleiner Bildschirm mit gruener Flaeche). */
static void wm_draw_freigabe_symbol(uint32_t x, uint32_t y) {
    fb_fill_rect(x, y, 14, 10, COLOR_DARK_GREY);
    fb_fill_rect(x + 1, y + 1, 12, 8, 0x0000A000);
    fb_fill_rect(x + 5, y + 10, 4, 2, COLOR_DARK_GREY);
    fb_fill_rect(x + 3, y + 12, 8, 2, COLOR_DARK_GREY);
}

static void wm_draw_tastatur_symbol(uint32_t x, uint32_t y) {
    uint32_t rahmen = osk_sichtbar() ? COL_BLACK : COL_SHADOW;
    fb_draw_rect(x, y + 2, 16, 11, rahmen);
    for (int r = 0; r < 3; r++)
        for (int k = 0; k < (r == 2 ? 1 : 4); k++) {
            if (r == 2) fb_fill_rect(x + 4, y + 9, 8, 2, COL_BLACK);
            else fb_fill_rect(x + 2 + (uint32_t)k * 3 + (uint32_t)r, y + 4 + (uint32_t)r * 2, 2, 1, COL_BLACK);
        }
}

/* ─── Dreistufige Rueckmeldung der Taskleistenknoepfe (Startknopf, Fensterknoepfe) ───
 * Wie bei wg_knopf und den Fensterschaltern: 0 normal, 1 Zeiger darueber (grauer Rahmen innen),
 * 2 gedrueckt (versenkt, Beschriftung 1 Pixel versetzt). Die Aktion folgt erst beim Loslassen
 * auf demselben Knopf (wm_knopf_tick); Loslassen woanders bricht ab. */
static int tl_phase;                    /* 0 frei, 1 gehalten, 2 losgelassen, wartet aufs Zeichnen */
static int tl_art = -2;                 /* -1 = Startknopf, >= 0 = Fensterknopf des Fensters i */
static int tl_warte, tl_gedr_gez, tl_links, tl_hover_art = -2;
static int32_t tl_mx = -1, tl_my = -1;

static int tl_zustand(int art, uint32_t x, uint32_t y, uint32_t w, uint32_t h) {
    int innen = tl_mx >= (int32_t)x && tl_mx < (int32_t)(x + w) && tl_my >= (int32_t)y && tl_my < (int32_t)(y + h);
    if (tl_phase != 0 && tl_art == art) {
        if ((tl_phase == 1 && innen && tl_links) || (tl_phase == 2 && !tl_gedr_gez)) { tl_gedr_gez = 1; return 2; }
        return 0;
    }
    if (tl_phase == 0 && innen && !tl_links) return 1;
    return 0;
}

static void tl_rahmen(uint32_t x, uint32_t y, uint32_t w, uint32_t h) {
    fb_fill_rect(x + 3, y + 3, w - 6, 1, 0x00808080);
    fb_fill_rect(x + 3, y + h - 4, w - 6, 1, 0x00808080);
    fb_fill_rect(x + 3, y + 3, 1, h - 6, 0x00808080);
    fb_fill_rect(x + w - 4, y + 3, 1, h - 6, 0x00808080);
}

/* ─── Mehrere Bildschirme: Taskleiste auf jedem Bildschirm ───
 * Jeder Bildschirm hat unten eine Taskleiste mit den Knoepfen der Fenster, die auf ihm liegen (Mitte der Titelleiste).
 * Start-Knopf, Schnellstart und Tray gibt es nur auf dem Hauptbildschirm (Bildschirm 0). */
static int fenster_monitor(int i) {
    if (!fb_mehrere_bildschirme()) return 0;
    return monitor_naechster(windows[i].x + (int32_t)windows[i].width / 2, windows[i].y + 8);
}
/* Lage der Zusatz-Taskleiste von Bildschirm m (m >= 1) */
static void zt_leiste(int m, int32_t* x, int32_t* y, int32_t* w) {
    const struct monitor* mo = monitor_hole(m);
    *x = mo->x; *w = (int32_t)mo->breite; *y = mo->y + (int32_t)mo->hoehe - TASKBAR_H;
}
/* Lage des Knopfes von Fenster win auf der Zusatz-Taskleiste m; 0 = kein Knopf (anderer Bildschirm / kein Platz) */
static int zt_knopf(int m, int win, int32_t* x, int32_t* y) {
    int32_t lx, ly, lw; zt_leiste(m, &lx, &ly, &lw);
    int32_t bx = lx + 4;
    for (int i = 0; i < window_count; i++) {
        if (!(windows[i].flags & WF_VISIBLE) || fenster_monitor(i) != m) continue;
        if (bx + 120 > lx + lw - 4) return 0;
        if (i == win) { *x = bx; *y = ly + 2; return 1; }
        bx += 122;
    }
    return 0;
}
static void zt_zeichnen(void) {
    if (!fb_mehrere_bildschirme()) return;
    for (int m = 1; m < monitore_zahl(); m++) {
        int32_t lx, ly, lw; zt_leiste(m, &lx, &ly, &lw);
        fb_fill_rect((uint32_t)lx, (uint32_t)ly, (uint32_t)lw, TASKBAR_H, COL_TASKBAR);
        fb_draw_hline((uint32_t)lx, (uint32_t)ly, (uint32_t)lw, COL_HIGHLIGHT);
        fb_draw_hline((uint32_t)lx, (uint32_t)ly + 1, (uint32_t)lw, COL_WINDOW_BG);
        for (int i = 0; i < window_count; i++) {
            int32_t bx, by;
            if (!(windows[i].flags & WF_VISIBLE) || fenster_monitor(i) != m) continue;
            if (!zt_knopf(m, i, &bx, &by)) continue;
            uint32_t bh = TASKBAR_H - 4;
            fb_fill_rect((uint32_t)bx, (uint32_t)by, 120, bh, COL_WINDOW_BG);
            if (i == focused_window && !(windows[i].flags & WF_MINIMIZED)) draw_sunken((uint32_t)bx, (uint32_t)by, 120, bh);
            else draw_raised((uint32_t)bx, (uint32_t)by, 120, bh);
            char kurz[16]; int len = 0; const char* t = tr(windows[i].title);
            while (t[len] && len < 14) { kurz[len] = t[len]; len++; }
            kurz[len] = 0;
            draw_text((uint32_t)bx + 4, (uint32_t)by + (bh - FONT_HEIGHT) / 2, kurz, COL_BLACK, COL_WINDOW_BG, 1);
        }
    }
}
/* Liegt der Punkt auf einer Zusatz-Taskleiste? Gibt den Bildschirm zurueck (>= 1) oder 0 */
static int zt_bei(int32_t mx, int32_t my) {
    if (!fb_mehrere_bildschirme()) return 0;
    for (int m = 1; m < monitore_zahl(); m++) {
        int32_t lx, ly, lw; zt_leiste(m, &lx, &ly, &lw);
        if (mx >= lx && mx < lx + lw && my >= ly && my < ly + TASKBAR_H) return m;
    }
    return 0;
}
/* Klick auf eine Zusatz-Taskleiste: Knopf bedienen wie auf dem Hauptbildschirm. 1 = Klick verbraucht */
static int zt_klick(int32_t mx, int32_t my) {
    int m = zt_bei(mx, my);
    if (!m) return 0;
    for (int i = 0; i < window_count; i++) {
        int32_t bx, by;
        if (!(windows[i].flags & WF_VISIBLE) || fenster_monitor(i) != m) continue;
        if (!zt_knopf(m, i, &bx, &by)) continue;
        if (mx >= bx && mx < bx + 120 && my >= by && my < by + (int32_t)(TASKBAR_H - 4)) {
            if (windows[i].flags & WF_MINIMIZED) wm_restore_window(i);
            else if (i == focused_window) wm_minimize_window(i);
            else wm_focus_window(i);
            zus_voll();
            break;
        }
    }
    return 1;
}
/* Aendert sich, wenn sich ein Knopf auf irgendeiner Taskleiste aendert (Fenster wechselt den Bildschirm usw.) */
static void zt_beobachten(void) {
    static uint32_t alt = 0;
    uint32_t h = 17;
    for (int i = 0; i < window_count; i++) {
        if (!(windows[i].flags & WF_VISIBLE)) continue;
        h = h * 31u + (uint32_t)i;
        h = h * 31u + (uint32_t)fenster_monitor(i);
        h = h * 31u + ((windows[i].flags & WF_MINIMIZED) ? 1u : 0u) + (i == focused_window ? 2u : 0u);
    }
    if (h == alt) return;
    alt = h;
    zus_rect(0, (int32_t)(fb_get_height() - TASKBAR_H), (int32_t)fb_get_width(), TASKBAR_H);
    for (int m = 1; m < monitore_zahl(); m++) { int32_t lx, ly, lw; zt_leiste(m, &lx, &ly, &lw); zus_rect(lx, ly, lw, TASKBAR_H); }
}

/* Mit Sekunden ist die Uhr 3 Zeichen breiter; die Tray-Symbole ruecken dann um so viel nach links */
static uint32_t uhr_zusatz(void) { return uhr_sekunden_an() ? 3u * FONT_WIDTH : 0u; }

/* Nur das Uhrfeld neu zeichnen (jede Sekunde ein ganzer Bildschirm wuerde flimmern) */
void wm_uhr_neu_zeichnen(void) {
    int32_t b = 56 + (int32_t)uhr_zusatz();
    wm_mark_dirty_rect((int32_t)fb_get_width() - b, (int32_t)(fb_get_height() - TASKBAR_H), b, TASKBAR_H);
}

/* Lage eines Taskleistenknopfes (wie beim Zeichnen); 0 = gibt es nicht (mehr) */
static int tl_rect(int art, uint32_t* x, uint32_t* y, uint32_t* w, uint32_t* h) {
    uint32_t sw = fb_get_width(), ty = fb_get_height() - TASKBAR_H;
    if (art == -1) { *x = 2; *y = ty + 2; *w = START_BTN_W; *h = TASKBAR_H - 4; return 1; }
    uint32_t btn_x = START_BTN_W + 8 + schnellstart_breite();
    for (int i = 0; i < window_count; i++) {
        if (!(windows[i].flags & WF_VISIBLE) || fenster_monitor(i) != 0) continue;
        if (i == art) { *x = btn_x; *y = ty + 2; *w = 120; *h = TASKBAR_H - 4; return 1; }
        btn_x += 120 + 2;
        if (btn_x + 120 > sw - 156 - uhr_zusatz() - (osk_symbol_anzeigen() ? 22u : 0u) - (vnc_server_verbunden() ? 22u : 0u) - (mobilfunk_symbol_da() ? 22u : 0u)) break;
    }
    return 0;
}

/* Welcher Taskleistenknopf liegt unter dem Zeiger? -2 = keiner */
static int tl_art_bei(int32_t mx, int32_t my) {
    uint32_t x, y, w, h;
    if (tl_rect(-1, &x, &y, &w, &h) && mx >= (int32_t)x && mx < (int32_t)(x + w) && my >= (int32_t)y && my < (int32_t)(y + h)) return -1;
    for (int i = 0; i < window_count; i++) {
        if (!(windows[i].flags & WF_VISIBLE)) continue;
        if (tl_rect(i, &x, &y, &w, &h) && mx >= (int32_t)x && mx < (int32_t)(x + w) && my >= (int32_t)y && my < (int32_t)(y + h)) return i;
    }
    return -2;
}

/* Symbol "95" (selbst gezeichnet): 16x16, Navy mit weissen Ziffern und grauem Schatten.
 * Pixelraster 11x7, 1 Pixel pro Zelle. Wird im Start-Knopf und im Startmenue-Streifen benutzt. */
static void start_symbol_zeichnen(uint32_t ix, uint32_t iy) {
    static const char *const ziffern[7] = {
        ".###..#####",
        "#...#.#....",
        "#...#.####.",
        ".####.....#",
        "....#.....#",
        "...#..#...#",
        ".##....###."
    };
    fb_fill_rect(ix, iy, 16, 16, COL_ACTIVE_TITLE);
    for (int pass = 0; pass < 2; pass++) {
        for (int r = 0; r < 7; r++)
            for (int c = 0; c < 11; c++)
                if (ziffern[r][c] == '#')
                    fb_put_pixel(ix + 2 + c + (pass ? 0 : 1), iy + 4 + r + (pass ? 0 : 1),
                                 pass ? COL_TITLE_TEXT : COL_SHADOW);
    }
}

void wm_draw_taskbar(void) {
    uint32_t w = fb_get_width();
    uint32_t h = fb_get_height();
    uint32_t ty = h - TASKBAR_H;

    /* Hintergrund */
    fb_fill_rect(0, ty, w, TASKBAR_H, COL_TASKBAR);

    /* Oberer Rand */
    fb_draw_hline(0, ty, w, COL_HIGHLIGHT);
    fb_draw_hline(0, ty + 1, w, COL_WINDOW_BG);

    /* ─── Start-Button ─── */
    uint32_t sx = 2, sy = ty + 2;
    uint32_t sh = TASKBAR_H - 4;
    fb_fill_rect(sx, sy, START_BTN_W, sh, COL_WINDOW_BG);

    int zs_start = tl_zustand(-1, sx, sy, START_BTN_W, sh);
    if (start_menu_open || zs_start == 2) {
        draw_sunken(sx, sy, START_BTN_W, sh);
    } else {
        draw_raised(sx, sy, START_BTN_W, sh);
    }
    if (zs_start == 1 && !start_menu_open) tl_rahmen(sx, sy, START_BTN_W, sh);

    {
        uint32_t d = (zs_start == 2 || start_menu_open) ? 1 : 0;
        start_symbol_zeichnen(sx + 4 + d, sy + (sh - 16) / 2 + d);
    }

    draw_text(sx + 24 + (zs_start == 2 ? 1 : 0), sy + (sh - FONT_HEIGHT) / 2 + (zs_start == 2 ? 1 : 0), "Start",
              COL_BLACK, COL_WINDOW_BG, 1);

    /* ─── Fenster-Buttons in der Taskbar ─── */
    /* Schnellstartleiste (wie Windows 98) zwischen Start-Knopf und Fensterknoepfen */
    schnellstart_zeichnen(ty);
    uint32_t btn_x = START_BTN_W + 8 + schnellstart_breite();
    uint32_t btn_w = 120;

    for (int i = 0; i < window_count; i++) {
        if (!(windows[i].flags & WF_VISIBLE) || fenster_monitor(i) != 0) continue;

        uint32_t bx = btn_x;
        uint32_t by = ty + 2;
        uint32_t bh = TASKBAR_H - 4;

        fb_fill_rect(bx, by, btn_w, bh, COL_WINDOW_BG);

        int zs_fk = tl_zustand(i, bx, by, btn_w, bh);
        if ((i == focused_window && !(windows[i].flags & WF_MINIMIZED)) || zs_fk == 2) {
            draw_sunken(bx, by, btn_w, bh);
        } else {
            draw_raised(bx, by, btn_w, bh);
            if (zs_fk == 1) tl_rahmen(bx, by, btn_w, bh);
        }

        /* Titel (abgeschnitten wenn zu lang) */
        char short_title[16];
        int len = 0;
        const char* voll_titel = tr(windows[i].title);
        while (voll_titel[len] && len < 14) {
            short_title[len] = voll_titel[len];
            len++;
        }
        short_title[len] = 0;

        draw_text(bx + 4 + (zs_fk == 2 ? 1 : 0), by + (bh - FONT_HEIGHT) / 2 + (zs_fk == 2 ? 1 : 0), short_title,
                  COL_BLACK, COL_WINDOW_BG, 1);

        btn_x += btn_w + 2;
        if (btn_x + btn_w > w - 156 - uhr_zusatz() - (osk_symbol_anzeigen() ? 22u : 0u) - (vnc_server_verbunden() ? 22u : 0u) - (mobilfunk_symbol_da() ? 22u : 0u)) break;  /* Platz für System Tray lassen (Akku/Netzwerk/Lautstaerke-Symbole + Uhr, siehe unten) */
    }

    /* ─── System Tray (Akku-Symbol + Netzwerk-Symbol + Uhr) ───
     * Akku-Platz ist FEST reserviert (nicht nur wenn vorhanden) —
     * sonst muesste die Klick-Erkennung unten dieselbe variable
     * Breite nachrechnen wie das Netzwerk-Applet seinen
     * Netzlaufwerke-Abschnitt (siehe programme.c, netz_button_offset()
     * fuer die Alternative samt Begruendung, warum das hier bewusst
     * vermieden wird — ein fester Tray ist einfacher und reicht aus). */
    /* Platz fuer Akku, Netzwerk, Lautstaerke, Bluetooth, WLAN und Uhr (166 px, ab tray_x_fest); das Tastatursymbol der
     * Bildschirmtastatur kommt links dazu, die anderen Symbole bleiben dadurch an ihrer Stelle. */
    uint32_t mob_w = mobilfunk_symbol_da() ? 22u : 0u;   /* Mobilfunk-Symbol ganz links, nur mit Modem */
    uint32_t tray_w = 166 + uhr_zusatz() + (osk_symbol_anzeigen() ? 22u : 0u) + (vnc_server_verbunden() ? 22u : 0u) + mob_w;
    uint32_t tray_x = w - tray_w - 2;
    uint32_t tray_y = ty + 2;
    uint32_t tray_h = TASKBAR_H - 4;

    fb_fill_rect(tray_x, tray_y, tray_w, tray_h, COL_WINDOW_BG);
    draw_sunken(tray_x, tray_y, tray_w, tray_h);

    if (mob_w) mobilfunk_symbol_zeichnen(tray_x + 4, tray_y + (tray_h - 14) / 2);
    if (osk_symbol_anzeigen()) wm_draw_tastatur_symbol(tray_x + 4 + mob_w, tray_y + (tray_h - 14) / 2);
    if (vnc_server_verbunden()) wm_draw_freigabe_symbol(tray_x + 4 + mob_w + (osk_symbol_anzeigen() ? 22u : 0u), tray_y + (tray_h - 14) / 2);
    tray_x += tray_w - 166 - uhr_zusatz();   /* ab hier die festen Offsets der uebrigen Symbole */
    wm_draw_akku_symbol(tray_x + 6, tray_y + (tray_h - 14) / 2);
    wm_draw_netzwerk_symbol(tray_x + 28, tray_y + (tray_h - 14) / 2);
    wm_draw_lautstaerke_symbol(tray_x + 50, tray_y + (tray_h - 14) / 2);
    wm_draw_bluetooth_symbol(tray_x + 72, tray_y + (tray_h - 14) / 2);
    wm_draw_wlan_symbol(tray_x + 94, tray_y + (tray_h - 14) / 2);

    /* Echtzeit-Uhr aus dem RTC */
    struct rtc_time rtc;
    rtc_read(&rtc);

    char time_str[9];
    time_str[0] = '0' + rtc.hours / 10;
    time_str[1] = '0' + rtc.hours % 10;
    time_str[2] = ':';
    time_str[3] = '0' + rtc.minutes / 10;
    time_str[4] = '0' + rtc.minutes % 10;
    time_str[5] = 0;
    if (uhr_sekunden_an()) {
        time_str[5] = ':';
        time_str[6] = '0' + rtc.seconds / 10;
        time_str[7] = '0' + rtc.seconds % 10;
        time_str[8] = 0;
    }

    draw_text(tray_x + 114, tray_y + (tray_h - FONT_HEIGHT) / 2,
              time_str, COL_BLACK, COL_WINDOW_BG, 1);
}

/* Startmenü zeichnen */
/* ── Untermenue "Programme" im Startmenue ──
 *
 * Frueher oeffnete "Programme" ein eigenes Fenster mit einer
 * Liste. Das war ein Behelf. Jetzt klappt es zur Seite auf, so
 * wie im Original — und jetzt (Nachtrag) mit echten Kategorien
 * ("Zubehoer", "Systemprogramme"), die selbst nochmal seitlich
 * aufklappen, genau wie im echten Windows 95. Klick-basiert
 * (nicht Hover-basiert) — passt zum Rest dieses Startmenues, das
 * schon vorher click-to-toggle war, nicht hover-to-open.
 */

/* Programm-Indices fuer startmenu_programm_starten() — ersetzt die
 * frueher direkt im Klick-Handler stehende Sprungtabelle, jetzt aus
 * ZWEI verschachtelten Ebenen heraus erreichbar statt nur einer
 * flachen Liste. */
enum {
    SM_PROG_CMD = 0, SM_PROG_EDITOR, SM_PROG_RECHNER, SM_PROG_EXPLORER,
    SM_PROG_TASKMGR, SM_PROG_GERAETE, SM_PROG_PAINT, SM_PROG_SYSPRUEF,
    SM_PROG_UPDATE, SM_PROG_SICHERUNG, SM_PROG_RESMON, SM_PROG_SCANDISK,
    SM_PROG_DEFRAG, SM_PROG_BROWSER, SM_PROG_ADRESSBUCH, SM_PROG_KALENDER,
    SM_PROG_WORDPAD, SM_PROG_MEDIENWIEDERGABE, SM_PROG_VIDEOPLAYER, SM_PROG_ZEICHENTABELLE, SM_PROG_TERMINAL, SM_PROG_TELEFON, SM_PROG_UHR
};

extern void programm_hinweis_open(const char*, const char*, const char*, const char*);
static void startmenu_programm_starten(int prog) {
    extern void programm_shell_open(void);
    extern void programm_notepad_open(void);
    extern void programm_calc_open(void);
    extern void programm_explorer_open(void);
    extern void programm_taskmgr_open(void);
    extern void programm_geraete_open(void);
    extern void programm_paint_open(void);
    extern void programm_systempruefung_open(void);
    extern void programm_update_open(void);
    extern void programm_sicherung_open(void);
    extern void programm_ressourcenmonitor_open(void);
    extern void programm_scandisk_open(void);
    extern void programm_defrag_open(void);
    extern void programm_browser_open(void);
    extern void programm_adressbuch_open(void);
    extern void programm_kalender_open(void);
    extern void programm_wordpad_open(void);
    extern void programm_medienwiedergabe_open(void);
    extern void programm_videoplayer_open(void);
    extern void programm_terminal_open(void);

    {   /* Programmliste (Richtlinie): eingebaute Programme ueber den Anzeigenamen pruefen */
        static const char* const nm[] = { "Eingabeaufforderung", "Editor", "Rechner", "Explorer", "Task-Manager", "Geraete-Manager", "Paint",
            "Systempruefung", "Update", "Sicherung", "Ressourcenmonitor", "ScanDisk", "Defragmentierung", "Browser", "Adressbuch", "Kalender",
            "WordPad", "Medienwiedergabe", "Videoplayer", "Zeichentabelle", "Terminal", "Telefon", "Uhr" };
        if (prog >= 0 && prog < (int)(sizeof nm / sizeof nm[0]) && !richtlinie_programm_erlaubt(nm[prog])) return;
    }
    switch (prog) {
        case SM_PROG_CMD:      programm_shell_open();    break;
        case SM_PROG_EDITOR:   programm_notepad_open();  break;
        case SM_PROG_RECHNER:  programm_calc_open();     break;
        case SM_PROG_EXPLORER: programm_explorer_open(); break;
        case SM_PROG_TASKMGR:  programm_taskmgr_open();  break;
        case SM_PROG_GERAETE:  programm_geraete_open();  break;
        case SM_PROG_PAINT:    programm_paint_open();    break;
        case SM_PROG_SYSPRUEF: programm_systempruefung_open(); break;
        case SM_PROG_UPDATE:   programm_update_open();         break;
        case SM_PROG_SICHERUNG:programm_sicherung_open();      break;
        case SM_PROG_RESMON:   programm_ressourcenmonitor_open(); break;
        case SM_PROG_SCANDISK: programm_scandisk_open();      break;
        case SM_PROG_DEFRAG:   programm_defrag_open();        break;
        case SM_PROG_BROWSER:  programm_browser_open();       break;
        case SM_PROG_ADRESSBUCH: programm_adressbuch_open();  break;
        case SM_PROG_KALENDER: programm_kalender_open();      break;
        case SM_PROG_WORDPAD:  programm_wordpad_open();       break;
        case SM_PROG_MEDIENWIEDERGABE: programm_medienwiedergabe_open(); break;
        case SM_PROG_VIDEOPLAYER: programm_videoplayer_open(); break;
        case SM_PROG_ZEICHENTABELLE: {   /* Dez 2026: Programm ZEICHEN.ELF (userprog/zeichen.c) */
            extern int programm_run_elf(const char* path);
            programm_run_elf("\\Programme\\ZEICHEN.ELF");
            break;
        }
        case SM_PROG_TERMINAL: programm_terminal_open(); break;   /* Dez 2026: serielles Terminal (terminal.c) */
        case SM_PROG_UHR: programm_uhr_open(); break;
        case SM_PROG_TELEFON: {   /* Dez 2026: Telefon, fest in KERNEL.BIN einkompiliert (telefon_einbau.c) */
            int r = telefon_starten();
            if (r < 0) programm_hinweis_open("Telefon", "Das Programm liess sich nicht starten.", elf_fehlertext(r), "");
            break;
        }
        default: break;
    }
}

/* Ausfuehren (Win+R, Startmenue, "run"): eingebaute Programme ueber Anzeigenamen (deutsch/englisch) oder die
   Windows-Befehlsnamen starten. 1 = gestartet. */
static int az_gleich(const char* a, const char* b) {
    for (; *a && *b; a++, b++) {
        char x = *a, y = *b;
        if (x >= 'A' && x <= 'Z') x = (char)(x + 32);
        if (y >= 'A' && y <= 'Z') y = (char)(y + 32);
        if (x != y) return 0;
    }
    return *a == *b;
}
int wm_eingebaut_starten(const char* name) {
    static const struct { const char* n; int p; } t[] = {
        { "Eingabeaufforderung", SM_PROG_CMD }, { "cmd", SM_PROG_CMD }, { "cmd.exe", SM_PROG_CMD }, { "command", SM_PROG_CMD },
        { "Editor", SM_PROG_EDITOR }, { "notepad", SM_PROG_EDITOR }, { "notepad.exe", SM_PROG_EDITOR },
        { "Rechner", SM_PROG_RECHNER }, { "calc", SM_PROG_RECHNER }, { "calc.exe", SM_PROG_RECHNER },
        { "Explorer", SM_PROG_EXPLORER }, { "explorer.exe", SM_PROG_EXPLORER },
        { "Task-Manager", SM_PROG_TASKMGR }, { "taskmgr", SM_PROG_TASKMGR }, { "taskmgr.exe", SM_PROG_TASKMGR },
        { "Geraete-Manager", SM_PROG_GERAETE }, { "devmgmt.msc", SM_PROG_GERAETE }, { "devmgmt", SM_PROG_GERAETE },
        { "Paint", SM_PROG_PAINT }, { "mspaint", SM_PROG_PAINT }, { "mspaint.exe", SM_PROG_PAINT },
        { "Systempruefung", SM_PROG_SYSPRUEF }, { "Update", SM_PROG_UPDATE }, { "Sicherung", SM_PROG_SICHERUNG },
        { "Ressourcenmonitor", SM_PROG_RESMON }, { "resmon", SM_PROG_RESMON }, { "resmon.exe", SM_PROG_RESMON },
        { "ScanDisk", SM_PROG_SCANDISK }, { "chkdsk", SM_PROG_SCANDISK },
        { "Defragmentierung", SM_PROG_DEFRAG }, { "dfrgui", SM_PROG_DEFRAG }, { "defrag", SM_PROG_DEFRAG },
        { "Browser", SM_PROG_BROWSER }, { "iexplore", SM_PROG_BROWSER }, { "iexplore.exe", SM_PROG_BROWSER },
        { "Adressbuch", SM_PROG_ADRESSBUCH }, { "wab", SM_PROG_ADRESSBUCH }, { "Kalender", SM_PROG_KALENDER },
        { "WordPad", SM_PROG_WORDPAD }, { "write", SM_PROG_WORDPAD }, { "write.exe", SM_PROG_WORDPAD },
        { "Medienwiedergabe", SM_PROG_MEDIENWIEDERGABE }, { "wmplayer", SM_PROG_MEDIENWIEDERGABE }, { "wmplayer.exe", SM_PROG_MEDIENWIEDERGABE },
        { "Videoplayer", SM_PROG_VIDEOPLAYER },
        { "Zeichentabelle", SM_PROG_ZEICHENTABELLE }, { "charmap", SM_PROG_ZEICHENTABELLE }, { "charmap.exe", SM_PROG_ZEICHENTABELLE },
        { "Terminal", SM_PROG_TERMINAL }, { "hypertrm", SM_PROG_TERMINAL }, { "hypertrm.exe", SM_PROG_TERMINAL },
        { "Telefon", SM_PROG_TELEFON }, { "Phone", SM_PROG_TELEFON }, { "telefon.exe", SM_PROG_TELEFON },
        { "Uhr", SM_PROG_UHR },
    };
    if (!name || !name[0]) return 0;
    for (unsigned i = 0; i < sizeof t / sizeof t[0]; i++)
        if (az_gleich(name, t[i].n) || az_gleich(name, tr(t[i].n))) { startmenu_programm_starten(t[i].p); return 1; }
    return 0;
}

struct startmenu_item {
    const char* name;
    int ist_kategorie;   /* 1 = oeffnet eine weitere Ebene (ziel = Index in startmenu_kategorien), 0 = startet direkt (ziel = SM_PROG_*) */
    int ziel;
};

#define ZUBEHOER_ANZAHL 11
static const struct startmenu_item zubehoer_items[ZUBEHOER_ANZAHL] = {
    { "Editor",     0, SM_PROG_EDITOR },
    { "Rechner",    0, SM_PROG_RECHNER },
    { "Paint",      0, SM_PROG_PAINT },
    { "Adressbuch", 0, SM_PROG_ADRESSBUCH },
    { "Kalender",   0, SM_PROG_KALENDER },
    { "WordPad",    0, SM_PROG_WORDPAD },
    { "Medienwiedergabe", 0, SM_PROG_MEDIENWIEDERGABE },
    { "Videoplayer", 0, SM_PROG_VIDEOPLAYER },
    { "Zeichentabelle", 0, SM_PROG_ZEICHENTABELLE },
    { "Telefon",    0, SM_PROG_TELEFON },
    { "Uhr",        0, SM_PROG_UHR },
};

#define SYSTEMPROGRAMME_ANZAHL 7
static const struct startmenu_item systemprogramme_items[SYSTEMPROGRAMME_ANZAHL] = {
    { "Geraete-Manager",    0, SM_PROG_GERAETE },
    { "Systempruefung",     0, SM_PROG_SYSPRUEF },
    { "Update",             0, SM_PROG_UPDATE },
    { "Sicherung",          0, SM_PROG_SICHERUNG },
    { "Ressourcenmonitor",  0, SM_PROG_RESMON },
    { "ScanDisk",           0, SM_PROG_SCANDISK },
    { "Defragmentierung",   0, SM_PROG_DEFRAG },
};

/* Register fuer generischen Zeichnen-/Klick-Code, der beide
 * Kategorien gleich behandelt, statt Zubehoer/Systemprogramme
 * jeweils eigenen Code zu geben. */
struct startmenu_kategorie {
    const struct startmenu_item* items;
    int anzahl;
};
#define STARTMENU_KATEGORIEN_ANZAHL 4   /* 0/1 fest; 2 = installierte Programme, 3 = portable .ELF (dynamisch, programme.c) */
static const struct startmenu_kategorie startmenu_kategorien[STARTMENU_KATEGORIEN_ANZAHL] = {
    { zubehoer_items,         ZUBEHOER_ANZAHL },
    { systemprogramme_items,  SYSTEMPROGRAMME_ANZAHL },
};

/* Dynamische Kategorien (programme.c): art 0 = installierte Programme (Pakete), art 1 = portable .ELF aus \Programme */
extern int startmenu_dyn_anzahl(int art);
extern const char* startmenu_dyn_name(int art, int i);
extern const char* startmenu_dyn_pfad(int art, int i);
extern void startmenu_dyn_starten(int art, int i);
extern void startmenu_dyn_neu(void);
#define STARTSUB_W 240   /* Dez 2026: +40 fuer das 16x16-Symbol vor jedem Eintrag ("Installierte Programme" + Pfeil) */
#define KAT_ZEILEN_MAX 16
/* Kategorien 2/3 (installierte/portable Programme) zeigen in Ebene 3 zwei Gruppen, die ihrerseits aufklappen (Ebene 4) */
static const char* const kat_gruppen[2] = { "Fuer alle Benutzer", "Nur fuer den aktuellen Benutzer" };
static int kat_ist_gruppiert(int k) { return k >= 2; }
static int gruppe_liste(int k, int g) { return (k - 2) + 2 * g; }   /* -> Liste in programme.c (0..3) */
static int kat_anzahl(int k) { return k < 2 ? startmenu_kategorien[k].anzahl : 2; }
static const char* kat_name(int k, int i) { return k < 2 ? startmenu_kategorien[k].items[i].name : kat_gruppen[i & 1]; }
static uint32_t kat_breite(int k) { return k < 2 ? 194 : 274; }   /* Dez 2026: +24 fuer das Symbol */
/* Zeilen/Spalten/Hoehe der Kategorie (leere dynamische zeigt eine Zeile "(keine)") */
static void kat_geometrie(int k, uint32_t item_h, uint32_t* zeilen, uint32_t* spalten, uint32_t* h) {
    int n = kat_anzahl(k); if (n < 1) n = 1;
    uint32_t z = (uint32_t)(n > KAT_ZEILEN_MAX ? KAT_ZEILEN_MAX : n);
    *zeilen = z; *spalten = ((uint32_t)n + z - 1) / z; *h = z * item_h + 6;
}
static void kat_start(int k, int i) {
    if (k < 2) startmenu_programm_starten(startmenu_kategorien[k].items[i].ziel);
}

#define STARTSUB_ANZAHL 9
static const struct startmenu_item startsub_namen[STARTSUB_ANZAHL] = {
    { "Zubehoer",             1, 0 },   /* 0 = Index in startmenu_kategorien -> zubehoer_items */
    { "Systemprogramme",      1, 1 },   /* 1 = Index in startmenu_kategorien -> systemprogramme_items */
    { "Installierte Programme", 1, 2 },
    { "Portable Programme",   1, 3 },
    { "Eingabeaufforderung",  0, SM_PROG_CMD },
    { "Terminal",             0, SM_PROG_TERMINAL },   /* Dez 2026: serielles Terminal, wie die Eingabeaufforderung fest eingebaut */
    { "Explorer",             0, SM_PROG_EXPLORER },
    { "Task-Manager",         0, SM_PROG_TASKMGR },
    { "Browser",              0, SM_PROG_BROWSER },
};

/* Vereinfachtes Startmenue (Richtlinie EinfacherDesktop): nur Zubehoer, Explorer und Browser */
static int startsub_n(void) { return richtlinie_einfacher_desktop() ? 3 : STARTSUB_ANZAHL; }
static const struct startmenu_item* startsub_eintrag(int i) {
    static const int einfach[3] = { 0, 6, 8 };
    return &startsub_namen[richtlinie_einfacher_desktop() ? einfach[i] : i];
}

static int startsub_offen = 0;            /* Ebene 2 ("Programme") offen? */
static int startsub_kategorie_offen = -1; /* Ebene 3: Index in startmenu_kategorien, -1 = keine offen */
static int startsub_gruppe_offen = -1;    /* Ebene 4: Benutzergruppe (0 alle, 1 aktueller Benutzer) unter Kategorie 2/3, -1 = zu */
/* Ebene 4: Geometrie der Programmliste einer Gruppe */
/* Zeilen bis zur vollen Bildschirmhoehe (ueber der Taskleiste), damit lange Listen wenige Spalten brauchen;
   ragt die Liste rechts hinaus, wird sie nach links an den Bildschirmrand geschoben (wie unter Windows). */
static void gruppe_geometrie(int liste, uint32_t item_h, uint32_t* zeilen, uint32_t* spalten, uint32_t* h) {
    int n = startmenu_dyn_anzahl(liste); if (n < 1) n = 1;
    uint32_t zmax = (fb_get_height() - TASKBAR_H - 8) / item_h; if (zmax < 4) zmax = 4;
    uint32_t z = (uint32_t)n > zmax ? zmax : (uint32_t)n;
    *zeilen = z; *spalten = ((uint32_t)n + z - 1) / z; *h = z * item_h + 6;
}
static uint32_t gruppe_x(uint32_t x_wunsch, uint32_t breite) {
    uint32_t sw = fb_get_width();
    return x_wunsch + breite > sw ? (breite < sw ? sw - breite : 0) : x_wunsch;
}

/* Startmenue: Hover und Aufleuchten (blitz.art == 4); die Aktion laeuft erst nach dem Aufleuchten (wm_menue_takt) */
static struct { int ebene; int a; int b; int32_t x, y; } sflash;
static int sm_heiss(int32_t x, int32_t y, int32_t w, int32_t h) {
    if (blitz.art == 4) return sflash.x == x && sflash.y == y && blitz.phase != 1;
    if (blitz.art) return 0;
    return menue_mx >= x && menue_mx < x + w && menue_my >= y && menue_my < y + h;
}
static void sm_blitz(int ebene, int a, int b, int32_t x, int32_t y) {
    sflash.ebene = ebene; sflash.a = a; sflash.b = b; sflash.x = x; sflash.y = y;
    blitz.art = 4; blitz.t0 = timer_get_ticks(); blitz.phase = 0;
    zus_voll();
}

/* ── Hauptmenue-Geometrie (Dez 2026: grosse 32x32-Symbole wie bei Windows 95) ──
 * Zeichnen und Klick-Erkennung benutzen beide diese Werte. 8 Eintraege + 1 Trennlinie (Index 7). */
#define SM_MENU_W     210
#define SM_ZEILE_H    40    /* Hauptmenue: 32x32-Symbol + 4 Pixel Luft oben/unten */
#define SM_TRENNER_H  10
#define SM_EINTRAEGE  9
#define SM_MENU_H     (4 + 8 * SM_ZEILE_H + SM_TRENNER_H + 4)
#define SM_SUB_H      22    /* Untermenues: 16x16-Symbol, Zeilenhoehe wie bisher */
#define SM_SYM_X      6     /* Symbol in Untermenues: Abstand vom linken Rand */
#define SM_TEXT_X     28    /* Text in Untermenues: rechts vom Symbol (vorher 8) */
static uint32_t sm_haupt_y(int i) { return (uint32_t)(i <= 7 ? i * SM_ZEILE_H : 7 * SM_ZEILE_H + SM_TRENNER_H); }
static uint32_t sm_haupt_h(int i) { return i == 7 ? SM_TRENNER_H : SM_ZEILE_H; }
static int sm_haupt_treffer(int32_t dy) {   /* dy = Abstand vom ersten Eintrag; -1 = keiner */
    for (int i = 0; i < SM_EINTRAEGE; i++)
        if (dy >= (int32_t)sm_haupt_y(i) && dy < (int32_t)(sm_haupt_y(i) + sm_haupt_h(i))) return i;
    return -1;
}
static const int sm_haupt_symbol[SM_EINTRAEGE] = {
    SYM_PROGRAMME, SYM_DOKUMENTE, SYM_SYSTEMSTEUERUNG, SYM_SUCHEN, SYM_HILFE, SYM_AUSFUEHREN, SYM_BILDSCHIRMFOTO, 0, SYM_BEENDEN
};

static void draw_start_menu(void) {
    if (!start_menu_open) return;

    uint32_t h = fb_get_height();
    uint32_t menu_w = SM_MENU_W;
    uint32_t menu_h = SM_MENU_H;
    uint32_t menu_x = 2;
    uint32_t menu_y = h - TASKBAR_H - menu_h;

    /* Hintergrund */
    fb_fill_rect(menu_x, menu_y, menu_w, menu_h, COL_WINDOW_BG);
    draw_raised(menu_x, menu_y, menu_w, menu_h);

    /* Blauer Streifen links (Win95-Style) — "Win95" senkrecht,
     * mittig in der Streifenhoehe zentriert statt von einem festen
     * Abstand zum unteren Rand aus positioniert (bei kuerzeren
     * Menuehoehen entstand dadurch eine unschoene grosse Luecke oben,
     * siehe Chat-Verlauf). */
    fb_fill_rect(menu_x + 2, menu_y + 2, 22, menu_h - 4, COL_ACTIVE_TITLE);
    {
        /* Unten im Streifen das Symbol "95" (16x16, passt in die 22 Pixel Breite),
         * direkt darueber der senkrechte Schriftzug — wie bei Windows 95 unten verankert. */
        uint32_t sym_y = menu_y + menu_h - 2 - 16 - 4;
        start_symbol_zeichnen(menu_x + 2 + 3, sym_y);
        const char senkrecht_text[] = "WIN95OS";
        int anzahl_buchstaben = (int)(sizeof(senkrecht_text) - 1);
        int gesamt_hoehe = anzahl_buchstaben * FONT_HEIGHT;
        uint32_t start_y = sym_y - 6 - (uint32_t)gesamt_hoehe;
        char einzelner_buchstabe[2] = { 0, 0 };
        for (int i = 0; i < anzahl_buchstaben; i++) {
            einzelner_buchstabe[0] = senkrecht_text[i];
            draw_text(menu_x + 4, start_y + i * FONT_HEIGHT, einzelner_buchstabe,
                      COL_HIGHLIGHT, COL_ACTIVE_TITLE, 1);
        }
    }

    /* Menüeinträge */
    const char* items[] = {
        "Programme",
        "Dokumente",
        "Systemsteuerung",
        "Suchen",
        "Hilfe",
        "Ausfuehren...",
        "Bildschirmfoto",
        NULL,  /* Trennlinie */
        "Beenden...",
    };
    int item_count = 9;

    uint32_t item_x = menu_x + 26;
    uint32_t item_y0 = menu_y + 4;
    uint32_t item_h = SM_SUB_H;   /* Zeilenhoehe der Untermenues (Hauptmenue: SM_ZEILE_H) */

    for (int i = 0; i < item_count; i++) {
        uint32_t item_y = item_y0 + sm_haupt_y(i);
        uint32_t zh = sm_haupt_h(i);
        if (items[i] == 0) {
            /* Trennlinie */
            fb_draw_hline(item_x, item_y + zh / 2 - 1, menu_w - 30, COL_SHADOW);
            fb_draw_hline(item_x, item_y + zh / 2, menu_w - 30, COL_HIGHLIGHT);
            continue;
        }

        /* Eintrag 0 ("Programme") ist hervorgehoben, wenn sein
         * Untermenue offen ist */
        int hh1 = sm_heiss((int32_t)item_x, (int32_t)item_y, (int32_t)(menu_w - 30), (int32_t)zh);
        int hell = (i == 0 && startsub_offen) || hh1;
        if (hell) fb_fill_rect(item_x, item_y, menu_w - 30, zh, COL_ACTIVE_TITLE);
        symbol_zeichnen(sm_haupt_symbol[i], 32, (int32_t)(item_x + 4), (int32_t)(item_y + (zh - 32) / 2));
        draw_text(item_x + 4 + 32 + 8, item_y + (zh - FONT_HEIGHT) / 2,
                  items[i], hell ? COL_TITLE_TEXT : COL_BLACK, hell ? COL_ACTIVE_TITLE : COL_WINDOW_BG, 1);

        /* Dreieck bei Eintraegen mit Untermenue */
        if (i == 0) {
            uint32_t px = menu_x + menu_w - 14;
            uint32_t py = item_y + (zh - 9) / 2;
            uint32_t f = hell ? COL_TITLE_TEXT : COL_BLACK;
            for (int k = 0; k < 5; k++) {
                fb_draw_vline(px + k, py + k, (5 - k) * 2 - 1, f);
            }
        }
    }

    /* ── Aufgeklapptes Untermenue (Ebene 2: "Programme") ── */
    if (startsub_offen) {
        uint32_t sx = menu_x + menu_w - 2;
        uint32_t sw = STARTSUB_W;
        uint32_t sh = (uint32_t)startsub_n() * item_h + 6;
        /* Von UNTEN ausgerichtet (bündig mit dem unteren Rand des
         * Hauptmenues) statt von oben wachsend — bei vielen
         * Eintraegen würde ein von oben (menu_y+4) wachsendes Menü
         * sonst über den unteren Bildschirmrand hinauslaufen. Muss
         * hier UND in der Klick-Erkennung weiter unten identisch
         * berechnet werden, sonst passen sichtbare Position und
         * Treffer-Test nicht mehr zusammen. */
        uint32_t sy = menu_y + menu_h - sh;

        fb_fill_rect(sx, sy, sw, sh, COL_WINDOW_BG);
        draw_raised(sx, sy, sw, sh);

        for (int i = 0; i < startsub_n(); i++) {
            uint32_t iy = sy + 3 + i * item_h;
            const struct startmenu_item* se = startsub_eintrag(i);
            int hervorgehoben = (se->ist_kategorie &&
                                 se->ziel == startsub_kategorie_offen) ||
                                sm_heiss((int32_t)(sx + 2), (int32_t)iy, (int32_t)(sw - 4), (int32_t)item_h);

            if (hervorgehoben) fb_fill_rect(sx + 2, iy, sw - 4, item_h, COL_ACTIVE_TITLE);
            /* 16x16-Symbol: Ordner vor Eintraegen mit Untermenue, sonst das Programmsymbol */
            if (se->ist_kategorie) symbol_zeichnen(SYM_ORDNER, 16, (int32_t)(sx + SM_SYM_X), (int32_t)(iy + (item_h - 16) / 2));
            else symbol_programm_zeichnen(se->name, 0, 16, (int32_t)(sx + SM_SYM_X), (int32_t)(iy + (item_h - 16) / 2));
            draw_text(sx + SM_TEXT_X, iy + (item_h - FONT_HEIGHT) / 2, (*se).name,
                      hervorgehoben ? COL_TITLE_TEXT : COL_BLACK, hervorgehoben ? COL_ACTIVE_TITLE : COL_WINDOW_BG, 1);

            /* Dreieck bei Kategorien (haben selbst ein Untermenue) */
            if ((*se).ist_kategorie) {
                uint32_t px = sx + sw - 14;
                uint32_t py = iy + (item_h - 9) / 2;
                uint32_t f = hervorgehoben ? COL_TITLE_TEXT : COL_BLACK;
                for (int k = 0; k < 5; k++) {
                    fb_draw_vline(px + k, py + k, (5 - k) * 2 - 1, f);
                }
            }
        }

        /* ── Aufgeklapptes Untermenue (Ebene 3: eine Kategorie) ── */
        if (startsub_kategorie_offen >= 0 && startsub_kategorie_offen < STARTMENU_KATEGORIEN_ANZAHL) {
            int k = startsub_kategorie_offen;
            uint32_t s2x = sx + sw - 2;
            uint32_t s2w = kat_breite(k);
            uint32_t zeilen, spalten, s2h;
            kat_geometrie(k, item_h, &zeilen, &spalten, &s2h);
            /* Dieselbe Von-unten-Ausrichtung wie Ebene 2, aus
             * demselben Grund (Bildschirmrand). */
            uint32_t s2y = menu_y + menu_h - s2h;

            fb_fill_rect(s2x, s2y, s2w * spalten, s2h, COL_WINDOW_BG);
            draw_raised(s2x, s2y, s2w * spalten, s2h);

            int n = kat_anzahl(k);
            if (n < 1) {
                draw_text(s2x + 8, s2y + 3 + (item_h - FONT_HEIGHT) / 2, "(keine)", COL_SHADOW, COL_WINDOW_BG, 1);
            }
            for (int i = 0; i < n; i++) {
                uint32_t sp = (uint32_t)i / zeilen, zl = (uint32_t)i % zeilen;
                int h3 = sm_heiss((int32_t)(s2x + sp * s2w + 2), (int32_t)(s2y + 3 + zl * item_h), (int32_t)(s2w - 4), (int32_t)item_h)
                         || (kat_ist_gruppiert(k) && i == startsub_gruppe_offen);
                if (h3) fb_fill_rect(s2x + sp * s2w + 2, s2y + 3 + zl * item_h, s2w - 4, item_h, COL_ACTIVE_TITLE);
                {   /* Symbol: Gruppen (mit Untermenue) bekommen den Ordner, Programme ihr eigenes */
                    int32_t syx = (int32_t)(s2x + sp * s2w + SM_SYM_X), syy = (int32_t)(s2y + 3 + zl * item_h + (item_h - 16) / 2);
                    if (kat_ist_gruppiert(k)) symbol_zeichnen(SYM_ORDNER, 16, syx, syy);
                    else symbol_programm_zeichnen(kat_name(k, i), 0, 16, syx, syy);
                }
                draw_text(s2x + sp * s2w + SM_TEXT_X, s2y + 3 + zl * item_h + (item_h - FONT_HEIGHT) / 2,
                         kat_name(k, i), h3 ? COL_TITLE_TEXT : COL_BLACK, h3 ? COL_ACTIVE_TITLE : COL_WINDOW_BG, 1);
                if (kat_ist_gruppiert(k)) {   /* Dreieck: Gruppe hat ein Untermenue */
                    uint32_t px = s2x + sp * s2w + s2w - 14, py = s2y + 3 + zl * item_h + (item_h - 9) / 2;
                    for (int q = 0; q < 5; q++) fb_draw_vline(px + q, py + q, (5 - q) * 2 - 1, h3 ? COL_TITLE_TEXT : COL_BLACK);
                }
            }

            /* ── Ebene 4: Programme einer Benutzergruppe ── */
            if (kat_ist_gruppiert(k) && startsub_gruppe_offen >= 0) {
                int liste = gruppe_liste(k, startsub_gruppe_offen);
                uint32_t s3w = STARTSUB_W, z3, sp3, s3h;
                gruppe_geometrie(liste, item_h, &z3, &sp3, &s3h);
                uint32_t s3x = gruppe_x(s2x + s2w - 2, s3w * sp3);
                uint32_t s3y = menu_y + menu_h - s3h;
                fb_fill_rect(s3x, s3y, s3w * sp3, s3h, COL_WINDOW_BG);
                draw_raised(s3x, s3y, s3w * sp3, s3h);
                int n4 = startmenu_dyn_anzahl(liste);
                if (n4 < 1) draw_text(s3x + 8, s3y + 3 + (item_h - FONT_HEIGHT) / 2, "(keine)", COL_SHADOW, COL_WINDOW_BG, 1);
                for (int i = 0; i < n4; i++) {
                    uint32_t sp = (uint32_t)i / z3, zl = (uint32_t)i % z3;
                    int h4 = sm_heiss((int32_t)(s3x + sp * s3w + 2), (int32_t)(s3y + 3 + zl * item_h), (int32_t)(s3w - 4), (int32_t)item_h);
                    if (h4) fb_fill_rect(s3x + sp * s3w + 2, s3y + 3 + zl * item_h, s3w - 4, item_h, COL_ACTIVE_TITLE);
                    symbol_programm_zeichnen(startmenu_dyn_pfad(liste, i), startmenu_dyn_name(liste, i), 16,
                                             (int32_t)(s3x + sp * s3w + SM_SYM_X), (int32_t)(s3y + 3 + zl * item_h + (item_h - 16) / 2));
                    draw_text(s3x + sp * s3w + SM_TEXT_X, s3y + 3 + zl * item_h + (item_h - FONT_HEIGHT) / 2,
                             startmenu_dyn_name(liste, i), h4 ? COL_TITLE_TEXT : COL_BLACK, h4 ? COL_ACTIVE_TITLE : COL_WINDOW_BG, 1);
                }
            }
        }
    }
}

/* ─── Dreistufige Rueckmeldung der Fensterschalter (Minimieren/Vollbild/Schliessen) ───
 * 0 normal, 1 Zeiger darueber (grauer Rahmen), 2 gedrueckt (versenkt).
 * Die Aktion folgt erst beim Loslassen (siehe wm_knopf_tick). */
static int tb_links;
static int wm_linke_taste_unten(void) { return tb_links; }
static int tb_phase;                  /* 0 frei, 1 gehalten, 2 losgelassen, wartet aufs Zeichnen */
static int tb_win = -1, tb_art, tb_warte, tb_gedr_gez;
static int32_t tb_mx = -1, tb_my = -1;
static int tb_hover_win = -1, tb_hover_art;

static int tb_zustand(int id, int art, uint32_t x, uint32_t y, uint32_t w) {
    int innen = tb_mx >= (int32_t)x && tb_mx < (int32_t)(x + w) && tb_my >= (int32_t)y && tb_my < (int32_t)(y + w);
    if (tb_phase != 0 && tb_win == id && tb_art == art) {
        if ((tb_phase == 1 && innen && wm_linke_taste_unten()) || (tb_phase == 2 && !tb_gedr_gez)) { tb_gedr_gez = 1; return 2; }
        return 0;
    }
    if (tb_phase == 0 && innen && !wm_linke_taste_unten()) return 1;
    return 0;
}

static void draw_titel_knopf(uint32_t x, uint32_t y, uint32_t w, int zustand) {
    fb_fill_rect(x, y, w, w, COL_WINDOW_BG);
    if (zustand == 2) fb_draw_bevel_sunken(x, y, w, w); else draw_raised(x, y, w, w);
    if (zustand == 1) {
        fb_fill_rect(x + 2, y + 2, w - 4, 1, 0x00808080);
        fb_fill_rect(x + 2, y + w - 3, w - 4, 1, 0x00808080);
        fb_fill_rect(x + 2, y + 2, 1, w - 4, 0x00808080);
        fb_fill_rect(x + w - 3, y + 2, 1, w - 4, 0x00808080);
    }
}

static int g_fensterschatten = 1;
void wm_fensterschatten_setzen(int an) { g_fensterschatten = an ? 1 : 0; zus_voll(); }
int  wm_fensterschatten_lesen(void) { return g_fensterschatten; }

/* Schatten rechts und unten (4 Pixel, Hintergrund halb so hell). Nur innerhalb des
 * aktuellen Schnittbereichs, damit bei Teil-Neuzeichnen nichts doppelt abdunkelt. */
static void fensterschatten_zeichnen(const struct window* win) {
    const int off = 4;
    int32_t x = win->x, y = win->y, w = (int32_t)win->width, h = (int32_t)win->height;
    int32_t sw = (int32_t)fb_desk_width(), sh = (int32_t)fb_desk_height();
    for (int32_t py = y + off; py < y + h + off && py < sh; py++) {
        int32_t x0 = (py < y + h) ? x + w : x + off;
        for (int32_t px = x0; px < x + w + off && px < sw; px++) {
            if (px < 0 || py < 0 || !fb_clip_trifft(px, py, 1, 1)) continue;
            fb_put_pixel_raw((uint32_t)px, (uint32_t)py, (fb_get_pixel((uint32_t)px, (uint32_t)py) >> 1) & 0x007F7F7F);
        }
    }
}

extern int linux_anzeige_ist(int win);
/* ═══════════════════════════════════════════
 * Fenster-Zwischenpuffer (Nov 2026)
 *
 * Jedes Kernel-Fenster behaelt das fertige Bild seines Innenbereichs (on_paint). Wird nur verschoben, ueberdeckt,
 * aufgedeckt oder ein Menue darueber geoeffnet, kopiert der Fenstermanager das Bild statt neu zu zeichnen.
 * Rahmen, Titelleiste, Menue- und Knopfleiste werden weiter jedes Mal gezeichnet (billig, haengen vom Fokus und
 * vom Zeiger ab).
 *
 * Ungueltig wird ein Puffer durch: wm_mark_dirty() (alle), wm_mark_dirty_fenster(id) (eines),
 * wm_mark_dirty_rect() (der Teil im Rechteck, bei allen Fenstern dort), jedes an das Fenster zugestellte Ereignis
 * ausser reiner Mausbewegung, Groessenaenderung. Programmfenster (eigener Puffer in syscall_gui.c) und die
 * Linux-Anzeige brauchen keinen. Liegt der Innenbereich nicht ganz auf dem Bildschirm, wird wie bisher direkt
 * gezeichnet (ausserhalb des Bildschirms laesst sich nichts in Bildschirmkoordinaten zeichnen).
 *
 * Grenze: aendert ein Programm seinen Inhalt, ohne irgendeine dieser Meldungen (z. B. nur ueber einen Zeitgeber
 * und ohne wm_mark_dirty), war das bisher erst beim naechsten Neuzeichnen sichtbar - jetzt erst bei der naechsten
 * Meldung. Abschaltbar: wm_fensterpuffer_setzen(0) (Systemsteuerung > Anzeige).
 * ═══════════════════════════════════════════ */
struct fpuf {
    uint32_t* p;
    uint32_t w, h;
    int gueltig;                    /* 1 = Bild stimmt (bis auf den Teil unten) */
    int teil;                       /* 1 = Rechteck [ix0,ix1) x [iy0,iy1) (relativ zum Innenbereich) neu zeichnen */
    int32_t ix0, iy0, ix1, iy1;
    int32_t ox, oy;                 /* Innenbereich lag beim Zeichnen hier (Bildschirm) */
    uint64_t zuletzt;
    struct wg_reg_schnapp reg;
};
static struct fpuf fpuf[WM_MAX_WINDOWS];
static uint64_t fp_bytes = 0, fp_takt = 0;
static int g_fpuf_an = 1;
static uint64_t fp_treffer = 0, fp_neu = 0, fp_teilneu = 0;

void wm_fensterpuffer_setzen(int an) {
    g_fpuf_an = an ? 1 : 0;
    if (!g_fpuf_an) for (int k = 0; k < WM_MAX_WINDOWS; k++) fp_freigeben(k);
    wm_mark_dirty();
}
int wm_fensterpuffer_lesen(void) { return g_fpuf_an; }
void wm_fensterpuffer_werte(uint64_t* treffer, uint64_t* neu, uint64_t* teil, uint64_t* bytes) {
    *treffer = fp_treffer; *neu = fp_neu; *teil = fp_teilneu; *bytes = fp_bytes;
}

static void fp_freigeben(int id) {
    if (id < 0 || id >= WM_MAX_WINDOWS) return;
    struct fpuf* f = &fpuf[id];
    if (f->p) { kfree(f->p); fp_bytes -= (uint64_t)f->w * f->h * 4; }
    f->p = 0; f->w = f->h = 0; f->gueltig = 0; f->teil = 0;
}
static void fp_ungueltig(int id) {
    if (id < 0 || id >= WM_MAX_WINDOWS) return;
    fpuf[id].gueltig = 0; fpuf[id].teil = 0;
}
static void fp_alle_ungueltig(void) {
    for (int k = 0; k < WM_MAX_WINDOWS; k++) { fpuf[k].gueltig = 0; fpuf[k].teil = 0; }
}
static void fp_rect_ungueltig(int32_t x, int32_t y, int32_t w, int32_t h) {
    if (w <= 0 || h <= 0) return;
    for (int k = 0; k < WM_MAX_WINDOWS; k++) {
        struct fpuf* f = &fpuf[k];
        if (!f->gueltig || !(windows[k].flags & WF_VISIBLE)) continue;
        int32_t cx, cy; uint32_t cw, ch;
        wm_get_client_rect(k, &cx, &cy, &cw, &ch);
        int32_t a0 = x - cx, b0 = y - cy, a1 = x + w - cx, b1 = y + h - cy;
        if (a0 < 0) a0 = 0;
        if (b0 < 0) b0 = 0;
        if (a1 > (int32_t)cw) a1 = (int32_t)cw;
        if (b1 > (int32_t)ch) b1 = (int32_t)ch;
        if (a1 <= a0 || b1 <= b0) continue;
        if (!f->teil) { f->ix0 = a0; f->iy0 = b0; f->ix1 = a1; f->iy1 = b1; f->teil = 1; continue; }
        if (a0 < f->ix0) f->ix0 = a0;
        if (b0 < f->iy0) f->iy0 = b0;
        if (a1 > f->ix1) f->ix1 = a1;
        if (b1 > f->iy1) f->iy1 = b1;
    }
}

/* Speicher: hoechstens ein Viertel des Kernel-Heaps, aelteste Puffer anderer Fenster weichen zuerst. */
static int fp_platz(int id, uint64_t bytes) {
    uint64_t grenze = heap_total_bytes() / 4;
    for (;;) {
        if (fp_bytes + bytes <= grenze && heap_groesster_frei() > bytes + 32u * 1024 * 1024) return 1;
        int alt = -1;
        for (int k = 0; k < WM_MAX_WINDOWS; k++)
            if (k != id && fpuf[k].p && (alt < 0 || fpuf[k].zuletzt < fpuf[alt].zuletzt)) alt = k;
        if (alt < 0) return 0;
        fp_freigeben(alt);
    }
}

static void fp_inhalt_zeichnen(int id, struct window* win, int32_t cx, int32_t cy, uint32_t cw, uint32_t ch) {
    fb_fill_rect(cx, cy, cw, ch, COL_CLIENT_BG);
    draw_sunken(cx, cy, cw, ch);
    if (win->on_paint) {
        wg_liste_fenster_vergessen(id);   /* Mausrad-Registry dieses Fensters neu aufbauen */
        wg_zeichen_fenster = id;
        win->on_paint(id, cx + 2, cy + 2, cw - 4, ch - 4);
        wg_zeichen_fenster = -1;
    }
}

/* Innenbereich ueber den Puffer zeichnen. 0 = nicht moeglich, der Aufrufer zeichnet direkt. */
static int fp_innen(int id, struct window* win, int32_t cx, int32_t cy, uint32_t cw, uint32_t ch) {
    struct fpuf* f = &fpuf[id];
    if (!g_fpuf_an || !win->on_paint || cw < 8 || ch < 8 || gui_ist_programmfenster(id) || linux_anzeige_ist(id) ||
        cx < 0 || cy < 0 || (uint32_t)cx + cw > fb_desk_width() || (uint32_t)cy + ch > fb_desk_height()) {
        f->gueltig = 0; f->teil = 0;
        return 0;
    }
    if (!f->p || f->w != cw || f->h != ch) {
        fp_freigeben(id);
        uint64_t bytes = (uint64_t)cw * ch * 4;
        if (!fp_platz(id, bytes)) return 0;
        f->p = (uint32_t*)kmalloc((size_t)bytes);
        if (!f->p) return 0;
        f->w = cw; f->h = ch; fp_bytes += bytes;
        f->gueltig = 0; f->teil = 0;
    }
    f->zuletzt = ++fp_takt;

    if (f->gueltig) {
        /* Mit dem Fenster gewanderte Anmeldungen nachziehen (Bild ist gleich, Lage neu) */
        wg_fenster_versetzen(id, cx - f->ox, cy - f->oy);
        wg_reg_zurueckspielen(id, cx, cy, &f->reg);
        f->ox = cx; f->oy = cy;
        if (f->teil) {
            /* Meldungen WAEHREND des Zeichnens (z. B. eine Animation fordert das naechste Bild an) bleiben stehen:
             * deshalb vorher zuruecksetzen, nicht hinterher. */
            int32_t a0 = f->ix0, b0 = f->iy0, a1 = f->ix1, b1 = f->iy1;
            f->teil = 0;
            if (fb_ziel_bereich(f->p, cx, cy, cw, ch, cx + a0, cy + b0, (uint32_t)(a1 - a0), (uint32_t)(b1 - b0))) {
                fp_inhalt_zeichnen(id, win, cx, cy, cw, ch);
                fb_ziel_bereich_ende();
                wg_reg_schnappschuss(id, cx, cy, &f->reg);
                if (f->reg.voll) f->gueltig = 0;
                fp_teilneu++;
            } else f->gueltig = 0;
        } else fp_treffer++;
    } else {
        static const struct wg_reg_schnapp leer;   /* alte Anmeldungen des Fensters entfernen, das Zeichnen meldet neu an */
        wg_reg_zurueckspielen(id, cx, cy, &leer);
        f->gueltig = 1; f->teil = 0;
        f->ox = cx; f->oy = cy;
        if (!fb_ziel_bereich(f->p, cx, cy, cw, ch, cx, cy, cw, ch)) { f->gueltig = 0; return 0; }
        fp_inhalt_zeichnen(id, win, cx, cy, cw, ch);
        fb_ziel_bereich_ende();
        wg_reg_schnappschuss(id, cx, cy, &f->reg);
        if (f->reg.voll) f->gueltig = 0;   /* zu viele Anmeldungen fuer den Schnappschuss: naechstes Mal wieder zeichnen */
        fp_neu++;
    }
    fb_puffer_kopieren(cx, cy, f->p, cw, ch);
    return 1;
}

void wm_redraw_window(int id) {
    if (id < 0 || id >= WM_MAX_WINDOWS) return;
    struct window* win = &windows[id];

    if (!(win->flags & WF_VISIBLE)) return;
    if (win->flags & WF_MINIMIZED) return;

    int is_focused = (id == focused_window);

    if (g_fensterschatten && !(win->flags & WF_MAXIMIZED)) fensterschatten_zeichnen(win);

    /* ─── Äußerer Rahmen (Raised Bevel) ─── */
    fb_fill_rect(win->x, win->y, win->width, win->height, COL_WINDOW_BG);
    draw_raised(win->x, win->y, win->width, win->height);

    /* ─── Titelleiste ─── */
    if (win->flags & WF_HAS_TITLEBAR) {
        uint32_t tx = win->x + BORDER_W;
        uint32_t ty = win->y + BORDER_W;
        uint32_t tw = win->width - 2 * BORDER_W;

        uint32_t title_color = is_focused ? COL_ACTIVE_TITLE : COL_INACTIVE_TITLE;
        uint32_t text_color  = is_focused ? COL_TITLE_TEXT : COL_INACTIVE_TEXT;

        fb_fill_rect(tx, ty, tw, TITLEBAR_H, title_color);

        /* Titel-Text */
        draw_text(tx + 4, ty + 1, win->title, text_color, title_color, 1);

        /* ─── Buttons (Rechts in der Titelleiste) ─── */
        uint32_t btn_y = ty + 2;

        /* Close [X] */
        if (win->flags & WF_CLOSEABLE) {
            uint32_t cx = tx + tw - CLOSE_BTN_W - 2;
            int zs = tb_zustand(id, WM_HIT_CLOSE_BTN, cx, btn_y, CLOSE_BTN_W);
            draw_titel_knopf(cx, btn_y, CLOSE_BTN_W, zs);
            /* X zeichnen (gedrueckt: 1 Pixel versetzt) */
            uint32_t o = (zs == 2) ? 1 : 0;
            for (int i = 3; i < 11; i++) {
                fb_put_pixel(cx + o + i, btn_y + o + i - 1, COL_BLACK);
                fb_put_pixel(cx + o + i + 1, btn_y + o + i - 1, COL_BLACK);
                fb_put_pixel(cx + o + CLOSE_BTN_W - i - 1, btn_y + o + i - 1, COL_BLACK);
                fb_put_pixel(cx + o + CLOSE_BTN_W - i, btn_y + o + i - 1, COL_BLACK);
            }
        }

        /* Maximize [□] und Minimize [_] — nicht bei modalen Fenstern
         * (WF_NO_MIN_MAX), siehe Begruendung beim Flag selbst. */
        if (!(win->flags & WF_NO_MIN_MAX)) {
            uint32_t mx = tx + tw - CLOSE_BTN_W - MAX_BTN_W - BTN_GAP - 2;
            int zm = tb_zustand(id, WM_HIT_MAX_BTN, mx, btn_y, MAX_BTN_W);
            draw_titel_knopf(mx, btn_y, MAX_BTN_W, zm);
            uint32_t om = (zm == 2) ? 1 : 0;
            fb_draw_rect(mx + om + 3, btn_y + om + 3, 8, 8, COL_BLACK);
            fb_draw_hline(mx + om + 3, btn_y + om + 3, 8, COL_BLACK);

            uint32_t minx = mx - MIN_BTN_W - BTN_GAP;
            int zn = tb_zustand(id, WM_HIT_MIN_BTN, minx, btn_y, MIN_BTN_W);
            draw_titel_knopf(minx, btn_y, MIN_BTN_W, zn);
            uint32_t on = (zn == 2) ? 1 : 0;
            fb_draw_hline(minx + on + 3, btn_y + on + 10, 8, COL_BLACK);
            fb_draw_hline(minx + on + 3, btn_y + on + 11, 8, COL_BLACK);
        }
    }

    /* ─── Client-Bereich ─── */
    int32_t cx, cy;
    uint32_t cw, ch;
    wm_get_client_rect(id, &cx, &cy, &cw, &ch);

    /* Menüleiste unter der Titelleiste */
    draw_menubar(win);

    if (win->knoepfe) {   /* Knopfleiste: Hintergrund + Knoepfe (liegt ueber dem Innenbereich) */
        int32_t kx = win->x + BORDER_W, ky = win->y + BORDER_W + TITLEBAR_H + WM_MENUBAR_H;
        fb_fill_rect(kx, ky, win->width - 2 * BORDER_W, knopfleiste_gehe(win, 0, 0, 0, 0, 0), COLOR_LIGHT_GREY);
        knopfleiste_gehe(win, 1, 0, 0, 0, 0);
    }

    /* Innenbereich: aus dem Fenster-Zwischenpuffer, sonst direkt (Custom Paint-Callback) */
    if (!fp_innen(id, win, cx, cy, cw, ch)) fp_inhalt_zeichnen(id, win, cx, cy, cw, ch);
}

static int g_bildschirm_aus = 0;

void wm_bildschirm_aus_setzen(int aus) {
    if (g_bildschirm_aus == !!aus) return;
    g_bildschirm_aus = !!aus;
    zus_voll();
}

int wm_bildschirm_ist_aus(void) { return g_bildschirm_aus; }

void wm_redraw_all(void) {
    if (g_bildschirm_aus) {
        fb_fill_rect(0, 0, fb_desk_width(), fb_desk_height(), COL_BLACK);
        return;
    }

    /* Desktop */
    haenger_marke("wm: davor");
    wm_draw_desktop();
    haenger_marke("wm: Desktop");

    /* Fenster nach Z-Order sortiert zeichnen (niedrigste zuerst) */
    for (int z = 0; z < next_z; z++) {
        for (int i = 0; i < window_count; i++) {
            if ((windows[i].flags & WF_VISIBLE) &&
                !(windows[i].flags & WF_MINIMIZED) &&
                windows[i].z_order == z) {
                /* Teil-Neuzeichnen: Fenster ausserhalb des Schnittbereichs gar nicht erst zeichnen (Rand fuer Schatten/Rahmen) */
                if (!fb_clip_trifft(windows[i].x - 8, windows[i].y - 8, windows[i].width + 16, windows[i].height + 16)) continue;
                wg_reg_fenster(i);
                wm_redraw_window(i);
                wg_reg_fenster(-1);
                haenger_marke(windows[i].title);   /* Fenster-Zeichenzeit unter seinem Titel (Lastprofil) */
            }
        }
    }

    /* Bildschirmtastatur (Overlay, nimmt nie den Fokus) */
    osk_zeichnen();

    /* Startmenü (über allem) */
    draw_start_menu();
    haenger_marke("wm: Menue/Tastatur");

    /* Taskbar (ganz oben) */
    wm_draw_taskbar();
    zt_zeichnen();
    haenger_marke("wm: Taskleiste");

    /* Aufgeklapptes Fenstermenü ganz zuletzt — es soll über
     * allen Fenstern liegen, aber unter dem Mauszeiger. */
    draw_open_menu();

    /* Kontextmenue liegt ueber allem anderen */
    draw_kontext();
}

/* ═══════════════════════════════════════════
 * Hit-Testing
 * ═══════════════════════════════════════════ */

static wm_hit_area_t hit_test_window(int id, int32_t mx, int32_t my) {
    struct window* win = &windows[id];

    /* Außerhalb? */
    if (mx < win->x || my < win->y ||
        mx >= win->x + (int32_t)win->width ||
        my >= win->y + (int32_t)win->height) {
        return WM_HIT_NONE;
    }

    /* Titelleiste */
    if (win->flags & WF_HAS_TITLEBAR) {
        uint32_t tx = win->x + BORDER_W;
        uint32_t ty = win->y + BORDER_W;
        uint32_t tw = win->width - 2 * BORDER_W;

        if (mx >= (int32_t)tx && my >= (int32_t)ty &&
            mx < (int32_t)(tx + tw) && my < (int32_t)(ty + TITLEBAR_H)) {

            /* Close-Button? */
            uint32_t close_x = tx + tw - CLOSE_BTN_W - 2;
            if (mx >= (int32_t)close_x && mx < (int32_t)(close_x + CLOSE_BTN_W) &&
                my >= (int32_t)(ty + 2) && my < (int32_t)(ty + 2 + CLOSE_BTN_W)) {
                return WM_HIT_CLOSE_BTN;
            }

            /* Maximize-/Minimize-Button? Nicht bei modalen Fenstern
             * (WF_NO_MIN_MAX) — dort ist an dieser Stelle nichts
             * gezeichnet, ein Treffer waere ein unsichtbarer,
             * ueberraschender Button. */
            if (!(win->flags & WF_NO_MIN_MAX)) {
                uint32_t max_x = tx + tw - CLOSE_BTN_W - MAX_BTN_W - BTN_GAP - 2;
                if (mx >= (int32_t)max_x && mx < (int32_t)(max_x + MAX_BTN_W) &&
                    my >= (int32_t)(ty + 2) && my < (int32_t)(ty + 2 + MAX_BTN_W)) {
                    return WM_HIT_MAX_BTN;
                }

                uint32_t min_x = max_x - MIN_BTN_W - BTN_GAP;
                if (mx >= (int32_t)min_x && mx < (int32_t)(min_x + MIN_BTN_W) &&
                    my >= (int32_t)(ty + 2) && my < (int32_t)(ty + 2 + MIN_BTN_W)) {
                    return WM_HIT_MIN_BTN;
                }
            }

            return WM_HIT_TITLEBAR;
        }
    }

    /* Resize-Ränder (5px Toleranz) */
    if (win->flags & WF_RESIZABLE) {
        int border = 5;
        int at_left   = (mx - win->x) < border;
        int at_right  = (win->x + (int32_t)win->width - mx) < border;
        int at_top    = (my - win->y) < border;
        int at_bottom = (win->y + (int32_t)win->height - my) < border;

        if (at_top && at_left)     return WM_HIT_BORDER_NW;
        if (at_top && at_right)    return WM_HIT_BORDER_NE;
        if (at_bottom && at_left)  return WM_HIT_BORDER_SW;
        if (at_bottom && at_right) return WM_HIT_BORDER_SE;
        if (at_top)    return WM_HIT_BORDER_N;
        if (at_bottom) return WM_HIT_BORDER_S;
        if (at_left)   return WM_HIT_BORDER_W;
        if (at_right)  return WM_HIT_BORDER_E;
    }

    return WM_HIT_CLIENT;
}

/* Fenster unter der Maus finden (höchste Z-Order zuerst) */
static int find_window_at(int32_t mx, int32_t my) {
    int best = -1;
    int best_z = -1;

    for (int i = 0; i < window_count; i++) {
        if (!(windows[i].flags & WF_VISIBLE)) continue;
        if (windows[i].flags & WF_MINIMIZED) continue;

        if (mx >= windows[i].x && my >= windows[i].y &&
            mx < windows[i].x + (int32_t)windows[i].width &&
            my < windows[i].y + (int32_t)windows[i].height) {
            if (windows[i].z_order > best_z) {
                best_z = windows[i].z_order;
                best = i;
            }
        }
    }
    return best;
}

/* ═══════════════════════════════════════════
 * Event-Verarbeitung
 * ═══════════════════════════════════════════ */

/* ═══════════════════════════════════════════
 * Modales Fenster
 *
 * Fuer Ersteinrichtung und Login (Phase 6): waehrend eines dieser
 * Fenster offen ist, duerfen keine Klicks anderswo etwas ausloesen
 * — sonst liesse sich der Login einfach umgehen, indem man am
 * Fenster vorbeiklickt (Desktop-Icon doppelklicken, Startmenue
 * oeffnen, ein anderes Fenster anklicken). Bewusst NICHT einfach
 * "das oberste Fenster gewinnt" verlassen — das waere genau die Art
 * stillschweigend unvollstaendiger Annahme, die in diesem Projekt
 * schon mehrfach zu Bugs gefuehrt hat. Variable selbst steht oben
 * bei den anderen Modul-Statics, siehe Kommentar dort.
 * ═══════════════════════════════════════════ */

/* Win+Tab: zum naechsten Fenster in der Reihenfolge der Taskleiste (minimierte werden wiederhergestellt) */
void wm_naechstes_fenster(void) {
    if (window_count <= 0) return;
    int start = focused_window >= 0 ? focused_window : -1;
    for (int k = 1; k <= window_count; k++) {
        int i = (start + k + window_count) % window_count;
        if (!(windows[i].flags & WF_VISIBLE) || i == start) continue;
        if (windows[i].flags & WF_MINIMIZED) windows[i].flags &= ~WF_MINIMIZED;
        wm_focus_window(i);
        start_menu_open = 0;
        zus_voll();
        return;
    }
}

void wm_modal_setzen(int win_id) {
    modal_fenster = win_id;
    if (win_id >= 0) wm_focus_window(win_id);
}

void wm_modal_aufheben(void) {
    modal_fenster = -1;
}

int wm_modal_aktiv(void) {
    return modal_fenster;
}

/* Startmenü umschalten — vom Klick auf den Start-Knopf UND von der
 * Windows-Taste genutzt (siehe keyboard.c). Waehrend eines modalen
 * Fensters (Ersteinrichtung/Login) blockiert der Aufrufer das im
 * Tastaturtreiber schon selbst (siehe dort) — hier trotzdem
 * zusaetzlich geprueft, damit die Funktion auch bei kuenftigen
 * weiteren Aufrufstellen sicher bleibt und nicht getrennt vom
 * Mausklick-Pfad erneut vergessen werden kann. */
void wm_start_menu_toggle(void) {
    if (modal_fenster >= 0) return;
    start_menu_open = !start_menu_open;
    /* "Menue oeffnen" - standardmaessig ohne Klang (wie Windows 95), nur
     * wenn der Nutzer im Toene-Applet eine Datei zuordnet. */
    if (start_menu_open) systemklang_abspielen_async(SYSTEMKLANG_MENUE);
    startsub_offen = 0;
    startsub_kategorie_offen = -1; startsub_gruppe_offen = -1;
}

/* ─── Dreistufige Knopf-Rueckmeldung (Win95) ───
 * 1 = nicht ausgewaehlt, 2 = Zeiger darueber (grauer Rahmen),
 * 3 = gedrueckt (versenkt). Die Reaktion (WM_EVENT_CLICK) kommt erst beim
 * Loslassen, nachdem der gedrueckte Zustand mindestens einmal gezeichnet
 * wurde; Loslassen ausserhalb des Knopfes bricht ab. */
static int kn_phase;                 /* 0 = frei, 1 = gehalten, 2 = losgelassen, wartet aufs Zeichnen */
static int kn_win, kn_warte;
static int32_t kn_x, kn_y, kn_w, kn_h, kn_sx, kn_sy, kn_cx, kn_cy;
static int kn_hover_ok;
static int32_t kn_hx, kn_hy, kn_hw, kn_hh;

static void kn_zustand_melden(int32_t mx, int32_t my, int gehalten) {
    int unten = (kn_phase == 1 && gehalten) || (kn_phase == 2 && !wg_reg_gedrueckt_gezeichnet());
    wg_maus_zustand(mx, my, unten, kn_sx, kn_sy, kn_phase != 0);
}

static void kn_hover_pruefen(int32_t mx, int32_t my) {
    int32_t x = 0, y = 0, w = 0, h = 0;
    int ok = 0;
    if (kn_phase == 0 && !(modal_fenster >= 0 && find_window_at(mx, my) != modal_fenster)) {
        int id = find_window_at(mx, my);
        if (id >= 0 && hit_test_window(id, mx, my) == WM_HIT_CLIENT)
            ok = wg_reg_treffer(mx, my, id, &x, &y, &w, &h);
    }
    if (ok != kn_hover_ok || (ok && (x != kn_hx || y != kn_hy || w != kn_hw || h != kn_hh))) {
        if (kn_hover_ok) wm_mark_dirty_rect(kn_hx - 1, kn_hy - 1, kn_hw + 2, kn_hh + 2);
        if (ok) wm_mark_dirty_rect(x - 1, y - 1, w + 2, h + 2);
        kn_hover_ok = ok; kn_hx = x; kn_hy = y; kn_hw = w; kn_hh = h;
    }
}

/* Aus der Hauptschleife VOR dem Zeichnen aufrufen. */
void wm_knopf_tick(void) {
    if (fb_mehrere_bildschirme()) zt_beobachten();
    if (tb_phase == 2) {
        tb_warte++;
        int win = tb_win;
        if (win >= 0 && win < WM_MAX_WINDOWS)
            zus_rect(windows[win].x, windows[win].y, (int32_t)windows[win].width, TITLEBAR_H + 8);
        if (tb_gedr_gez || tb_warte > 30) {
            int art = tb_art;
            tb_phase = 0; tb_win = -1;
            if (win >= 0 && win < WM_MAX_WINDOWS && (windows[win].flags & WF_VISIBLE)) {
                if (art == WM_HIT_CLOSE_BTN) {
                    if (windows[win].on_event) (fp_ungueltig(win), windows[win].on_event)(win, WM_EVENT_CLOSE, 0, 0);
                    else wm_destroy_window(win);
                } else if (art == WM_HIT_MIN_BTN) wm_minimize_window(win);
                else if (art == WM_HIT_MAX_BTN) wm_maximize_window(win);
            }
            zus_voll();
        }
    }
    if (tl_phase == 2) {
        tl_warte++;
        zus_rect(0, (int32_t)(fb_get_height() - TASKBAR_H), (int32_t)fb_get_width(), TASKBAR_H);
        if (tl_gedr_gez || tl_warte > 30) {
            int art = tl_art;
            tl_phase = 0; tl_art = -2;
            if (art == -1) wm_start_menu_toggle();
            else if (art >= 0 && art < WM_MAX_WINDOWS && (windows[art].flags & WF_VISIBLE)) {
                if (windows[art].flags & WF_MINIMIZED) wm_restore_window(art);
                else if (art == focused_window) wm_minimize_window(art);
                else wm_focus_window(art);
            }
            zus_voll();
        }
    }
    if (kn_phase != 2) return;
    kn_warte++;
    if (wg_reg_gedrueckt_gezeichnet() || kn_warte > 30) {
        int win = kn_win;
        kn_phase = 0;
        kn_zustand_melden(-1, -1, 0);
        wm_mark_dirty_rect(kn_x - 1, kn_y - 1, kn_w + 2, kn_h + 2);
        if (win >= 0 && win < WM_MAX_WINDOWS && (windows[win].flags & WF_VISIBLE) && windows[win].on_event)
            (fp_ungueltig(win), windows[win].on_event)(win, WM_EVENT_CLICK, kn_cx, kn_cy);
    } else {
        wm_mark_dirty_rect(kn_x - 1, kn_y - 1, kn_w + 2, kn_h + 2);
    }
}

/* Zeigerform im Innenbereich des Fensters unter der Maus: -1 = Standard (Pfeil). Programme melden ihre Bereiche beim Zeichnen
 * (widgets.c); Benutzerprogramme melden die Form ueber SYS_WIN_ZEIGER. */
extern int linux_anzeige_ist(int win);
extern int linux_anzeige_zeigerform(void);
int wm_fokus_linux_anzeige(void);
static int zf_letzt = -2;
static int zeiger_innen(int32_t mx, int32_t my) {
    int h = find_window_at(mx, my);
    if (h < 0) return -1;
    if (modal_fenster >= 0 && h != modal_fenster) return CURSOR_VERBOTEN;   /* modales Fenster offen: hier nichts moeglich */
    if (hit_test_window(h, mx, my) != WM_HIT_CLIENT) return -1;
    int f = wg_zeiger_form(mx, my, h);
    if (f < 0 && gui_ist_programmfenster(h)) f = gui_zeiger_form(h);
    if (f < 0 && linux_anzeige_ist(h)) f = linux_anzeige_zeigerform();
    return f;
}

void wm_warten_beginn(void) {
    int32_t x, y;
    cursor_form_setzen(CURSOR_WARTEN);
    cursor_letzte_pos(&x, &y);
    cursor_draw(x, y);
    int32_t oben = y - (int32_t)cursor_max_hotspot(); if (oben < 0) oben = 0;
    int32_t unten = y + (int32_t)cursor_max_sprite_hoehe(); if (unten > (int32_t)fb_desk_height()) unten = (int32_t)fb_desk_height();
    if (unten > oben) fb_present_rect((uint32_t)oben, (uint32_t)(unten - oben));
}
void wm_warten_ende(void) { zf_letzt = -2; cursor_form_setzen(CURSOR_PFEIL); }

/* Vom Hauptschleifen-Takt: hat sich die Zeigerform ohne Mausbewegung geaendert (Ladezustand, Programm meldet neue Form), wird sie uebernommen */
void wm_zeiger_auffrischen(int32_t mx, int32_t my) {
    if (resize_window >= 0) return;
    int h = find_window_at(mx, my);
    if (h >= 0 && hit_test_window(h, mx, my) != WM_HIT_CLIENT) return;   /* Rand/Titelleiste: wm_handle_mouse zustaendig */
    int f = zeiger_innen(mx, my);
    if (f != zf_letzt) { zf_letzt = f; cursor_form_setzen(f >= 0 ? (enum cursor_form)f : CURSOR_PFEIL); }
}

void wm_handle_mouse(int32_t mx, int32_t my, uint8_t buttons, uint8_t prev_buttons) {
    /* Hat die Maus die Primaertaste losgelassen, ohne dass wir es gesehen haben (Ereignis von Bildschirmfoto,
     * Bildschirmtastatur, Menue usw. abgefangen), darf ein Fenster nicht weiter am Zeiger hängen. */
    if (!(buttons & 0x01)) {
        if (drag_window >= 0) { windows[drag_window].flags &= ~WF_DRAGGING; drag_window = -1; zus_voll(); }
        if (resize_window >= 0) { resize_window = -1; resize_edge = WM_HIT_NONE; }
        /* dasselbe fuer Auswahlrechteck und Symbol-Ziehen auf dem Desktop: sonst bleibt das Rechteck nach dem Loslassen stehen */
        if (desktop_wird_gezogen()) { desktop_handle_release(); zus_voll(); }
    }
    if (mx != menue_mx || my != menue_my) { menue_mx = mx; menue_my = my; if ((wm_kontext_is_open() || menu_open_win >= 0 || start_menu_open) && !blitz.art) zus_voll(); }
    if (bildschirmfoto_aktiv()) { bildschirmfoto_maus(mx, my, buttons, prev_buttons); return; }
    /* Bildschirmtastatur vor allem anderen (auch vor der Modal-Sperre: Anmeldung und Ersteinrichtung brauchen sie). */
    if (osk_maus(mx, my, buttons, prev_buttons)) return;
    /* Cursorform je nach Position/Zustand aktualisieren — VOR allen
     * anderen Verzweigungen unten (mehrere davon haben fruehe
     * returns), damit der Zeiger IMMER den aktuellen Rand-Hover
     * widerspiegelt, egal was sonst noch mit diesem Mausereignis
     * passiert. Waehrend eines laufenden Groesse-Ziehens bleibt die
     * Form die des GEZOGENEN Rands (resize_edge), nicht die der
     * gerade aktuellen Position — genau wie im echten Windows faehrt
     * man beim Ziehen auch kurz ueber den Rand hinaus, ohne dass der
     * Zeiger zurueckspringt. */
    {
        wm_hit_area_t rand = WM_HIT_NONE;

        if (resize_window >= 0) {
            rand = resize_edge;
        } else {
            int hover_id = find_window_at(mx, my);
            if (hover_id >= 0) {
                rand = hit_test_window(hover_id, mx, my);
            }
        }

        switch (rand) {
            case WM_HIT_BORDER_N:
            case WM_HIT_BORDER_S:
                cursor_form_setzen(CURSOR_GROESSE_V);
                break;
            case WM_HIT_BORDER_E:
            case WM_HIT_BORDER_W:
                cursor_form_setzen(CURSOR_GROESSE_H);
                break;
            case WM_HIT_BORDER_NW:
            case WM_HIT_BORDER_SE:
                cursor_form_setzen(CURSOR_GROESSE_NWSE);
                break;
            case WM_HIT_BORDER_NE:
            case WM_HIT_BORDER_SW:
                cursor_form_setzen(CURSOR_GROESSE_NESW);
                break;
            default:
                zf_letzt = zeiger_innen(mx, my);
                cursor_form_setzen(zf_letzt >= 0 ? (enum cursor_form)zf_letzt : CURSOR_PFEIL);
                break;
        }
    }

    /* Knopf-Rueckmeldung: Loslassen auswerten, Zustand an die Widgets melden */
    {
        int gehalten = (buttons & 0x01) != 0;
        if (kn_phase == 1 && !gehalten) {
            int innen = mx >= kn_x && mx < kn_x + kn_w && my >= kn_y && my < kn_y + kn_h;
            kn_phase = innen ? 2 : 0;
            kn_warte = 0;
            wm_mark_dirty_rect(kn_x - 1, kn_y - 1, kn_w + 2, kn_h + 2);
        } else if (kn_phase == 1) {
            wm_mark_dirty_rect(kn_x - 1, kn_y - 1, kn_w + 2, kn_h + 2);   /* rein/raus waehrend des Haltens */
        }
        kn_hover_pruefen(mx, my);
        kn_zustand_melden(mx, my, gehalten);

        /* Taskleistenknoepfe: Zustand, Loslassen, Hover */
        tl_mx = mx; tl_my = my; tl_links = gehalten;
        if (tl_phase == 1 && !gehalten) {
            uint32_t rx, ry, rw, rh; int ok = 0;
            if (tl_rect(tl_art, &rx, &ry, &rw, &rh)) {
                uint32_t tly = fb_get_height() - TASKBAR_H;
                ok = mx >= (int32_t)rx && mx < (int32_t)(rx + rw) && my >= (int32_t)tly && my < (int32_t)(tly + TASKBAR_H);
            }
            tl_phase = ok ? 2 : 0;
            tl_warte = 0;
            zus_rect(0, (int32_t)(fb_get_height() - TASKBAR_H), (int32_t)fb_get_width(), TASKBAR_H);
        } else if (tl_phase == 1) {
            zus_rect(0, (int32_t)(fb_get_height() - TASKBAR_H), (int32_t)fb_get_width(), TASKBAR_H);   /* rein/raus waehrend des Haltens */
        }
        {
            int ha = (tl_phase == 0 && !gehalten) ? tl_art_bei(mx, my) : -2;
            if (ha != tl_hover_art) {
                tl_hover_art = ha;
                zus_rect(0, (int32_t)(fb_get_height() - TASKBAR_H), (int32_t)fb_get_width(), TASKBAR_H);
            }
        }

        /* Fensterschalter: Zustand, Loslassen, Hover */
        tb_mx = mx; tb_my = my; tb_links = gehalten;
        if (tb_phase == 1 && !gehalten) {
            int ok = (tb_win >= 0 && tb_win < WM_MAX_WINDOWS && hit_test_window(tb_win, mx, my) == (wm_hit_area_t)tb_art);
            tb_phase = ok ? 2 : 0;
            tb_warte = 0;
        }
        if (tb_win >= 0 && tb_win < WM_MAX_WINDOWS && tb_phase != 0)
            zus_rect(windows[tb_win].x, windows[tb_win].y, (int32_t)windows[tb_win].width, TITLEBAR_H + 8);
        {
            int hw = -1, ha = 0;
            if (tb_phase == 0 && !gehalten) {
                int id = find_window_at(mx, my);
                if (id >= 0 && !(modal_fenster >= 0 && id != modal_fenster)) {
                    int a = hit_test_window(id, mx, my);
                    if (a == WM_HIT_CLOSE_BTN || a == WM_HIT_MIN_BTN || a == WM_HIT_MAX_BTN) { hw = id; ha = a; }
                }
            }
            if (hw != tb_hover_win || ha != tb_hover_art) {
                if (tb_hover_win >= 0 && tb_hover_win < WM_MAX_WINDOWS)
                    zus_rect(windows[tb_hover_win].x, windows[tb_hover_win].y, (int32_t)windows[tb_hover_win].width, TITLEBAR_H + 8);
                if (hw >= 0)
                    zus_rect(windows[hw].x, windows[hw].y, (int32_t)windows[hw].width, TITLEBAR_H + 8);
                tb_hover_win = hw; tb_hover_art = ha;
            }
        }
    }

    /* Jede Zustandsaenderung durch die Maus erfordert ein
     * Neuzeichnen: Klick, Loslassen, Ziehen, Groesse aendern.
     * Reine Bewegung ohne gedrueckte Taste nicht — dann genuegt
     * es, den Zeiger umzusetzen. */
    if (buttons != prev_buttons || (buttons != 0 && drag_window < 0 && resize_window < 0)) {
        wm_mark_dirty_ereignis();
    }

    /* Modales Fenster faengt neue Klicks ausserhalb von sich selbst
     * ab. Bewegung und das Fortsetzen eines bereits laufenden Drags
     * (z.B. die Titelleiste des modalen Fensters selbst ziehen)
     * bleiben unangetastet — nur NEUE Links-/Rechtsklicks werden
     * geprueft. */
    if (modal_fenster >= 0) {
        int neuer_linksklick  = (buttons & 0x01) && !(prev_buttons & 0x01);
        int neuer_rechtsklick = (buttons & 0x02) && !(prev_buttons & 0x02);
        if (neuer_linksklick || neuer_rechtsklick) {
            int win_id = find_window_at(mx, my);
            if (win_id != modal_fenster) {
                wm_focus_window(modal_fenster);
                return;
            }
        }
    }

    /* Menüs haben Vorrang: Ein offenes Aufklappmenü fängt jeden
     * Klick ab, damit man nicht versehentlich dahinter etwas
     * auslöst. */
    /* Offenes Kontextmenue faengt jeden Klick ab */
    if (((buttons & 0x03) && !(prev_buttons & 0x03))) {
        if (kontext_klick(mx, my)) return;
    }

    if ((buttons & 0x01) && !(prev_buttons & 0x01)) {
        if (menu_handle_click(mx, my)) return;
    }

    /* Rechtsklick oeffnet das Kontextmenue.
     * Auf dem Desktop: "Aktualisieren" und "Eigenschaften".
     * Ueber einem Fenster: fensterbezogene Eintraege. */
    if ((buttons & 0x02) && !(prev_buttons & 0x02)) {
        wm_rechtsklick(mx, my);
        return;
    }

    int left_pressed  = (buttons & 0x01) && !(prev_buttons & 0x01);
    int left_released = !(buttons & 0x01) && (prev_buttons & 0x01);
    int left_held     = (buttons & 0x01);

    if (left_held && !left_pressed && wg_textfeld_maus(-9, mx, my, 1)) wm_mark_dirty_ereignis();    /* Markieren durch Ziehen */
    if (left_released) wg_textfeld_maus(-9, mx, my, 2);

    /* ─── Drag beenden ─── */
    if (left_released && drag_window >= 0) {
        windows[drag_window].flags &= ~WF_DRAGGING;
        drag_window = -1;
    }
    /* Icon-Ziehen beenden — unabhaengig davon, ob gerade wirklich
     * gezogen wurde (desktop_handle_release ist ein No-Op, wenn
     * nicht). Einfacher als vorher zu pruefen. */
    if (left_released) {
        int war_gezogen = desktop_wird_gezogen();
        desktop_handle_release();
        if (war_gezogen) zus_voll(); else wm_mark_dirty_ereignis();   /* ein Auswahlrechteck verschwindet */
    }

    /* ─── Resize beenden ─── */
    if (left_released && resize_window >= 0) {
        resize_window = -1;
        resize_edge = WM_HIT_NONE;
    }

    /* ─── Drag fortsetzen ─── */
    if (left_held && drag_window >= 0) {
        wm_mark_window_rect(&windows[drag_window]);      /* alte Lage */
        windows[drag_window].x = mx - drag_offset_x;
        windows[drag_window].y = my - drag_offset_y;
        wm_mark_window_rect(&windows[drag_window]);      /* neue Lage */

        /* Nicht unter die Taskbar schieben */
        if (windows[drag_window].y + (int32_t)windows[drag_window].height >
            (int32_t)(fb_get_height() - TASKBAR_H)) {
            /* OK — Teilweise unter Taskbar ist erlaubt */
        }
        return;  /* Redraw wird vom Update-Loop gemacht */
    }

    /* ─── Icon-Ziehen fortsetzen ───
     * Nur wenn kein Fenster gezogen wird (drag_window < 0) — ein
     * Fenster hat Vorrang, falls sich die Bereiche je ueberschneiden
     * sollten. Waehrend ein modales Fenster offen ist, kommt
     * left_held hier ohnehin nicht mehr an (siehe Modal-Block ganz
     * oben in dieser Funktion), Icons lassen sich also automatisch
     * nicht hinter einem Login-/Ersteinrichtungs-Fenster verschieben. */
    if (left_held && drag_window < 0 && desktop_wird_gezogen()) {
        desktop_handle_drag(mx, my);
        zus_voll();
        return;
    }

    /* ─── Resize fortsetzen ─── */
    if (left_held && resize_window >= 0) {
        struct window* win = &windows[resize_window];
        int dx = mx - resize_start_mx;
        int dy = my - resize_start_my;

        int new_x = win->x, new_y = win->y;
        int new_w = win->width, new_h = win->height;

        switch (resize_edge) {
            case WM_HIT_BORDER_E:
                new_w = resize_start_w + dx; break;
            case WM_HIT_BORDER_S:
                new_h = resize_start_h + dy; break;
            case WM_HIT_BORDER_SE:
                new_w = resize_start_w + dx;
                new_h = resize_start_h + dy; break;
            case WM_HIT_BORDER_W:
                new_x = resize_start_x + dx;
                new_w = resize_start_w - dx; break;
            case WM_HIT_BORDER_N:
                new_y = resize_start_y + dy;
                new_h = resize_start_h - dy; break;
            case WM_HIT_BORDER_NW:
                new_x = resize_start_x + dx;
                new_y = resize_start_y + dy;
                new_w = resize_start_w - dx;
                new_h = resize_start_h - dy; break;
            case WM_HIT_BORDER_NE:
                new_y = resize_start_y + dy;
                new_w = resize_start_w + dx;
                new_h = resize_start_h - dy; break;
            case WM_HIT_BORDER_SW:
                new_x = resize_start_x + dx;
                new_w = resize_start_w - dx;
                new_h = resize_start_h + dy; break;
            default: break;
        }

        /* Minimum-Größe */
        if (new_w < MIN_WIN_W) { new_w = MIN_WIN_W; new_x = win->x; }
        if (new_h < MIN_WIN_H) { new_h = MIN_WIN_H; new_y = win->y; }

        wm_mark_window_rect(win);                        /* alte Groesse */
        win->x = new_x;
        win->y = new_y;
        win->width = new_w;
        win->height = new_h;
        wm_mark_window_rect(win);                        /* neue Groesse */
        return;
    }

    /* ─── Klick verarbeiten ─── */
    if (left_pressed) {
        if (zt_klick(mx, my)) return;   /* Taskleiste eines weiteren Bildschirms */
        /* Startmenü Toggle */
        uint32_t ty = fb_get_height() - TASKBAR_H;
        if (mx >= 2 && mx < (int32_t)(2 + START_BTN_W) &&
            my >= (int32_t)(ty + 2) && my < (int32_t)(ty + TASKBAR_H - 2)) {
            /* erst versenkt zeigen, das Menue folgt beim Loslassen (wm_knopf_tick) */
            tl_phase = 1; tl_art = -1; tl_gedr_gez = 0; tl_warte = 0;
            tl_links = 1; tl_mx = mx; tl_my = my;
            zus_rect(0, (int32_t)ty, (int32_t)fb_get_width(), TASKBAR_H);
            return;
        }

        /* Klick auf das Tastatur-Symbol der Bildschirmtastatur (links im Tray, 22 px vor den uebrigen Symbolen). */
        if (osk_symbol_anzeigen()) {
            uint32_t tw = fb_get_width();
            uint32_t ktray_x = tw - 166 - uhr_zusatz() - 2 - 22 - (vnc_server_verbunden() ? 22u : 0u);
            if (mx >= (int32_t)ktray_x && mx < (int32_t)(ktray_x + 22) &&
                my >= (int32_t)ty && my < (int32_t)(ty + TASKBAR_H)) {
                osk_umschalten();
                return;
            }
        }

        /* Klick auf das Freigabe-Symbol (nur sichtbar, solange ein Betrachter verbunden ist): oeffnet das Freigabe-Fenster. */
        if (vnc_server_verbunden()) {
            uint32_t tw = fb_get_width();
            uint32_t ftray_x = tw - 166 - uhr_zusatz() - 2 - 22;
            if (mx >= (int32_t)ftray_x && mx < (int32_t)(ftray_x + 22) &&
                my >= (int32_t)ty && my < (int32_t)(ty + TASKBAR_H)) {
                programm_freigabe_open();
                return;
            }
        }

        /* Klick auf das Akku-Symbol im Tray (siehe wm_draw_taskbar()
         * fuer dieselbe Geometrie: tray_w=100, Akku-Symbol bei
         * tray_x+6). Nur wenn ueberhaupt ein Akku erkannt wurde —
         * sonst ist dort ohnehin nichts gezeichnet, ein Klick soll
         * dann auch nichts tun. */
        if (akku_vorhanden()) {
            uint32_t tw = fb_get_width();
            uint32_t atray_x = tw - 166 - uhr_zusatz() - 2;
            if (mx >= (int32_t)(atray_x + 4) && mx < (int32_t)(atray_x + 26) &&
                my >= (int32_t)ty && my < (int32_t)(ty + TASKBAR_H)) {
                programm_akku_open();
                return;
            }
        }

        /* Klick auf das Netzwerk-Symbol im Tray (Symbol bei tray_x+28, immer gezeichnet) — oeffnet das Netzwerk-Fenster wie
         * Lautsprecher/Bluetooth/WLAN ihre. Bisher fehlte dieser Klick. */
        {
            uint32_t tw = fb_get_width();
            uint32_t ntray_x = tw - 166 - uhr_zusatz() - 2;
            if (mx >= (int32_t)(ntray_x + 26) && mx < (int32_t)(ntray_x + 48) &&
                my >= (int32_t)ty && my < (int32_t)(ty + TASKBAR_H)) {
                programm_netzwerk_open();
                return;
            }
        }

        /* Klick auf das Lautstaerke-Symbol im Tray (siehe
         * wm_draw_taskbar()/wm_draw_lautstaerke_symbol() fuer dieselbe
         * Geometrie: tray_w=122, Symbol bei tray_x+50) — oeffnet das
         * "Toene"-Applet, das den eigentlichen Regler hat. */
        if (audio_verfuegbar()) {
            uint32_t tw = fb_get_width();
            uint32_t ltray_x = tw - 166 - uhr_zusatz() - 2;
            if (mx >= (int32_t)(ltray_x + 48) && mx < (int32_t)(ltray_x + 70) &&
                my >= (int32_t)ty && my < (int32_t)(ty + TASKBAR_H)) {
                programm_toene_open();
                return;
            }
        }

        /* Klick auf das Mobilfunk-Symbol (ganz links im Tray, nur mit Modem): oeffnet Systemsteuerung > Mobilfunk. */
        if (mobilfunk_symbol_da()) {
            uint32_t tw = fb_get_width();
            uint32_t mtray_x = tw - 166 - uhr_zusatz() - 2 - 22 - (osk_symbol_anzeigen() ? 22u : 0u) - (vnc_server_verbunden() ? 22u : 0u);
            if (mx >= (int32_t)(mtray_x + 2) && mx < (int32_t)(mtray_x + 24) &&
                my >= (int32_t)ty && my < (int32_t)(ty + TASKBAR_H)) {
                programm_mobilfunk_open();
                return;
            }
        }

        /* Klick auf das Bluetooth-Symbol im Tray (tray_w=144, Symbol bei tray_x+72). */
        if (bt_bereit()) {
            uint32_t tw = fb_get_width();
            uint32_t btray_x = tw - 166 - uhr_zusatz() - 2;
            if (mx >= (int32_t)(btray_x + 70) && mx < (int32_t)(btray_x + 90) &&
                my >= (int32_t)ty && my < (int32_t)(ty + TASKBAR_H)) {
                programm_bluetooth_open();
                return;
            }
        }

        /* Klick auf das WLAN-Symbol im Tray (tray_w=166, Symbol bei tray_x+94). */
        if (wm_wlan_da()) {
            uint32_t tw = fb_get_width();
            uint32_t wtray_x = tw - 166 - uhr_zusatz() - 2;
            if (mx >= (int32_t)(wtray_x + 92) && mx < (int32_t)(wtray_x + 112) &&
                my >= (int32_t)ty && my < (int32_t)(ty + TASKBAR_H)) {
                programm_wlan_open();
                return;
            }
        }

        /* Doppelklick auf die Uhr: Datum/Uhrzeit (ein Klick tut nichts - dort laesst sich die Systemzeit verstellen) */
        if (my >= (int32_t)ty && mx >= (int32_t)(fb_get_width() - 56 - uhr_zusatz())) {
            static uint64_t uhr_klick;
            uint64_t jetzt = timer_get_ticks();
            if (uhr_klick && jetzt - uhr_klick <= 50) { uhr_klick = 0; programm_datum_open(); }
            else uhr_klick = jetzt ? jetzt : 1;
            return;
        }

        /* Klick auf Taskbar-Fensterbuttons */
        if (my >= (int32_t)ty) {
            if (schnellstart_klick(mx, my, ty)) return;
            uint32_t btn_x = START_BTN_W + 8 + schnellstart_breite();
            for (int i = 0; i < window_count; i++) {
                if (!(windows[i].flags & WF_VISIBLE)) continue;
                if (mx >= (int32_t)btn_x && mx < (int32_t)(btn_x + 120)) {
                    /* erst versenkt zeigen, die Aktion folgt beim Loslassen (wm_knopf_tick) */
                    tl_phase = 1; tl_art = i; tl_gedr_gez = 0; tl_warte = 0;
                    tl_links = 1; tl_mx = mx; tl_my = my;
                    zus_rect(0, (int32_t)ty, (int32_t)fb_get_width(), TASKBAR_H);
                    return;
                }
                btn_x += 122;
            }
            return;
        }

        /* Startmenü schließen bei Klick woanders */
        if (start_menu_open) {
            if (blitz.art) return;          /* waehrend des Aufleuchtens werden Klicks verbraucht */
            /* Prüfen ob ein Menüeintrag angeklickt wurde */
            uint32_t menu_x = 2;
            uint32_t menu_w = SM_MENU_W;
            uint32_t menu_h = SM_MENU_H;
            uint32_t menu_y_pos = fb_get_height() - TASKBAR_H - menu_h;
            uint32_t item_x_start = menu_x + 26;
            uint32_t item_y_start = menu_y_pos + 4;
            uint32_t item_h = SM_SUB_H;   /* Untermenues; Hauptmenue siehe sm_haupt_treffer() */

            /* ── Ganz zuerst: Klick in Ebene 4 (Programme einer Benutzergruppe)? ── */
            if (startsub_offen && startsub_kategorie_offen >= 2 && startsub_kategorie_offen < STARTMENU_KATEGORIEN_ANZAHL && startsub_gruppe_offen >= 0) {
                int k = startsub_kategorie_offen, liste = gruppe_liste(k, startsub_gruppe_offen);
                uint32_t s2x = menu_x + menu_w - 2 + STARTSUB_W - 2, s2w = kat_breite(k);
                uint32_t s3w = STARTSUB_W, z3, sp3, s3h;
                gruppe_geometrie(liste, item_h, &z3, &sp3, &s3h);
                uint32_t s3x = gruppe_x(s2x + s2w - 2, s3w * sp3);
                uint32_t s3y = menu_y_pos + menu_h - s3h;
                if (mx >= (int32_t)s3x && mx < (int32_t)(s3x + s3w * sp3) && my >= (int32_t)s3y && my < (int32_t)(s3y + s3h)) {
                    int zl = (my - (int32_t)s3y - 3) / (int32_t)item_h, sp = (mx - (int32_t)s3x) / (int32_t)s3w;
                    int i = sp * (int)z3 + zl;
                    if (zl >= 0 && zl < (int)z3 && i >= 0 && i < startmenu_dyn_anzahl(liste))
                        sm_blitz(4, liste, i, (int32_t)(s3x + (uint32_t)sp * s3w + 2), (int32_t)(s3y + 3 + (uint32_t)zl * item_h));
                    return;
                }
            }

            /* ── Zuerst: Klick im Ebene-3-Untermenue (eine Kategorie)? ──
             * Muss VOR Ebene 2 geprueft werden (liegt optisch darueber,
             * weiter rechts). */
            if (startsub_offen && startsub_kategorie_offen >= 0 &&
                startsub_kategorie_offen < STARTMENU_KATEGORIEN_ANZAHL) {
                int k = startsub_kategorie_offen;
                uint32_t sx = menu_x + menu_w - 2;
                uint32_t sw = STARTSUB_W;
                uint32_t s2x = sx + sw - 2;
                uint32_t s2w = kat_breite(k);
                uint32_t zeilen, spalten, s2h;
                kat_geometrie(k, item_h, &zeilen, &spalten, &s2h);
                uint32_t s2y = menu_y_pos + menu_h - s2h;

                if (mx >= (int32_t)s2x && mx < (int32_t)(s2x + s2w * spalten) &&
                    my >= (int32_t)s2y && my < (int32_t)(s2y + s2h)) {

                    int zl = (my - (int32_t)s2y - 3) / (int32_t)item_h;
                    int sp = (mx - (int32_t)s2x) / (int32_t)s2w;
                    int i = sp * (int)zeilen + zl;
                    if (zl >= 0 && zl < (int)zeilen && i >= 0 && i < kat_anzahl(k)) {
                        if (kat_ist_gruppiert(k)) { startsub_gruppe_offen = startsub_gruppe_offen == i ? -1 : i; zus_voll(); }   /* Gruppe auf-/zuklappen */
                        else sm_blitz(3, k, i, (int32_t)(s2x + (uint32_t)sp * s2w + 2), (int32_t)(s2y + 3 + (uint32_t)zl * item_h));
                    }
                    return;
                }
            }

            /* ── Dann: Klick im Ebene-2-Untermenue ("Programme")? ── */
            if (startsub_offen) {
                uint32_t sx = menu_x + menu_w - 2;
                uint32_t sw = STARTSUB_W;
                uint32_t sh = (uint32_t)startsub_n() * item_h + 6;
                /* Muss exakt der Berechnung in draw_start_menu()
                 * entsprechen (von unten ausgerichtet), sonst zeigt
                 * das Menue an einer anderen Stelle als wo Klicks
                 * erkannt werden. */
                uint32_t sy = menu_y_pos + menu_h - sh;

                if (mx >= (int32_t)sx && mx < (int32_t)(sx + sw) &&
                    my >= (int32_t)sy && my < (int32_t)(sy + sh)) {

                    int i = (my - (int32_t)sy - 3) / (int32_t)item_h;
                    if (i >= 0 && i < startsub_n()) {
                        const struct startmenu_item* se = startsub_eintrag(i);
                        if (se->ist_kategorie) {
                            /* Kategorie an-/zuklappen statt ein
                             * Programm zu starten — Startmenue
                             * bleibt offen, genau wie beim Klick auf
                             * "Programme" selbst in Ebene 1. */
                            startsub_gruppe_offen = -1;
                            if (startsub_kategorie_offen == (*se).ziel) {
                                startsub_kategorie_offen = -1;
                            } else {
                                startsub_kategorie_offen = (*se).ziel;
                                if (startsub_kategorie_offen >= 2) startmenu_dyn_neu();   /* Verzeichnis frisch lesen */
                            }
                            zus_voll();
                        } else {
                            sm_blitz(2, (*se).ziel, 0, (int32_t)(sx + 2), (int32_t)(sy + 3 + (uint32_t)i * item_h));
                        }
                    }
                    return;
                }
            }

            if (mx >= (int32_t)item_x_start &&
                mx < (int32_t)(menu_x + menu_w) &&
                my >= (int32_t)menu_y_pos &&
                my < (int32_t)(menu_y_pos + menu_h)) {

                int clicked_item = sm_haupt_treffer(my - (int32_t)item_y_start);
                if (clicked_item >= 1 && clicked_item <= 8 && clicked_item != 7) {
                    sm_blitz(1, clicked_item, 0, (int32_t)item_x_start, (int32_t)(item_y_start + sm_haupt_y(clicked_item)));
                    return;
                }

                /* Programme-Funktionen importieren */
                extern void programm_notepad_open(void);
                extern void programm_calc_open(void);
                extern void programm_shell_open(void);
                extern void programm_explorer_open(void);
                extern void programm_taskmgr_open(void);
                extern void programm_about_open(void);
                extern void programm_hilfe_open(void);
                extern void programm_shutdown_open(void);
                extern void programm_hinweis_open(const char*, const char*,
                                                  const char*, const char*);
                extern void programm_programme_open(void);
                extern void programm_ausfuehren_open(void);
                extern void programm_systemsteuerung_open(void);
                extern void programm_dokumente_open(void);

                switch (clicked_item) {
                    case 0:  /* Programme — klappt zur Seite auf */
                        startsub_offen = !startsub_offen;
                        zus_voll();
                        return;   /* Startmenue bleibt offen */
                    case 1:  /* Dokumente */
                        programm_dokumente_open();
                        break;
                    case 2:  /* Einstellungen / Systemsteuerung */
                        programm_systemsteuerung_open();
                        break;
                    case 3:  /* Suchen */
                        programm_dateisuche_open();
                        break;
                    case 4:  /* Hilfe */
                        programm_hilfe_open();
                        break;
                    case 5:  /* Ausfuehren */
                        programm_ausfuehren_open();
                        break;
                    case 6:  /* Bildschirmfoto */
                        bildschirmfoto_anfordern();
                        break;
                    /* 7 = Trennlinie */
                    case 8:  /* Beenden */
                        programm_shutdown_open();
                        break;
                }
            }

            start_menu_open = 0;
        startsub_offen = 0;
        startsub_kategorie_offen = -1; startsub_gruppe_offen = -1;
        }

        /* Fenster unter der Maus finden */
        int win_id = find_window_at(mx, my);

        if (win_id < 0) {
            /* Kein Fenster getroffen — das fokussierte Fenster verliert den Fokus, dann Desktop-Icons prüfen */
            wm_fokus_entziehen();
            desktop_handle_click(mx, my);
            return;
        }

        /* Focus setzen */
        if (win_id != focused_window) {
            wm_focus_window(win_id);
        }

        wm_hit_area_t hit = hit_test_window(win_id, mx, my);

        switch (hit) {
            case WM_HIT_TITLEBAR:
                /* Drag starten */
                drag_window = win_id;
                drag_offset_x = mx - windows[win_id].x;
                drag_offset_y = my - windows[win_id].y;
                windows[win_id].flags |= WF_DRAGGING;
                break;

            case WM_HIT_CLOSE_BTN:
            case WM_HIT_MIN_BTN:
            case WM_HIT_MAX_BTN:
                /* Fensterschalter: erst versenkt zeigen, Aktion beim Loslassen */
                tb_phase = 1; tb_win = win_id; tb_art = hit; tb_gedr_gez = 0;
                tb_links = 1; tb_mx = mx; tb_my = my;
                zus_rect(windows[win_id].x, windows[win_id].y, (int32_t)windows[win_id].width, TITLEBAR_H + 8);
                break;

            case WM_HIT_CLIENT:
                if (wg_textfeld_maus(win_id, mx, my, 0)) wm_mark_dirty_ereignis();   /* Schreibmarke/Markierung im Textfeld unter dem Zeiger */
                if (windows[win_id].on_event) {
                    int32_t bx, by, bw, bh;
                    if (kn_phase == 0 && wg_reg_treffer(mx, my, win_id, &bx, &by, &bw, &bh)) {
                        /* Knopf: erst gedrueckt zeigen, Reaktion beim Loslassen */
                        kn_phase = 1; kn_win = win_id;
                        kn_x = bx; kn_y = by; kn_w = bw; kn_h = bh;
                        kn_sx = mx; kn_sy = my;
                        kn_cx = mx - windows[win_id].x; kn_cy = my - windows[win_id].y;
                        wg_reg_gezeichnet_zuruecksetzen();
                        kn_zustand_melden(mx, my, 1);
                        wm_mark_dirty_rect(bx - 1, by - 1, bw + 2, bh + 2);
                    } else {
                        (fp_ungueltig(win_id), windows[win_id].on_event)(win_id, WM_EVENT_CLICK,
                                                 mx - windows[win_id].x,
                                                 my - windows[win_id].y);
                    }
                }
                break;

            case WM_HIT_BORDER_N:
            case WM_HIT_BORDER_S:
            case WM_HIT_BORDER_E:
            case WM_HIT_BORDER_W:
            case WM_HIT_BORDER_NE:
            case WM_HIT_BORDER_NW:
            case WM_HIT_BORDER_SE:
            case WM_HIT_BORDER_SW:
                /* Resize starten */
                resize_window = win_id;
                resize_edge = hit;
                resize_start_mx = mx;
                resize_start_my = my;
                resize_start_x = windows[win_id].x;
                resize_start_y = windows[win_id].y;
                resize_start_w = windows[win_id].width;
                resize_start_h = windows[win_id].height;
                break;

            default:
                break;
        }
    }

    /* Reine Mausbewegung — an das Fenster unter dem Zeiger, egal ob
     * gerade auch geklickt wurde (Paint braucht das fuer "Stift
     * folgt der Maus" und die Positionsanzeige in der Statuszeile,
     * Phase 7). Nur wenn der Zeiger wirklich im CLIENT-Bereich steht
     * (nicht Titelleiste/Rahmen) — dieselbe Unterscheidung wie beim
     * Klick. Laeuft nicht waehrend Ziehen/Groesse-Aendern (die
     * Funktion ist da oben schon per return herausgesprungen).
     *
     * Fensterrelativ, NICHT client-relativ — konsistent mit CLICK/
     * RKLICK/KEY: jedes Fenster zieht den Client-Offset ueber
     * wm_client_offset() selbst ab, wenn es ihn braucht. Einheitliche
     * Kalling-Konvention ueber alle Event-Typen hinweg, statt manche
     * Typen roh und manche vorverrechnet zu liefern. */
    {
        int hover_win = find_window_at(mx, my);
        if (modal_fenster >= 0 && hover_win != modal_fenster) {
            hover_win = -1;   /* waehrend eines modalen Fensters keine MOVE-Events anderswo */
        }
        if (hover_win >= 0 && windows[hover_win].on_event &&
            hit_test_window(hover_win, mx, my) == WM_HIT_CLIENT) {
            windows[hover_win].on_event(hover_win, WM_EVENT_MOVE,
                                        mx - windows[hover_win].x,
                                        my - windows[hover_win].y);
        }
    }
}

extern int gui_ist_programmfenster(int win_id);
extern int keyboard_letzte_mods(void);

/* Mausrad: dem Fenster unter dem Zeiger melden (nur Client-Bereich, nicht
 * Titelleiste/Rahmen; bei einem modalen Fenster nur dieses). */
void wm_handle_wheel(int32_t mx, int32_t my, int rasten) {
    if (rasten == 0) return;
    int w = find_window_at(mx, my);
    if (w < 0) return;
    if (modal_fenster >= 0 && w != modal_fenster) return;
    if (!windows[w].on_event) return;
    if (hit_test_window(w, mx, my) != WM_HIT_CLIENT) return;
    if (wg_liste_rad(w, mx, my, rasten)) { wm_mark_dirty_fenster(w); return; }   /* Liste unter dem Zeiger scrollt selbst */
    extern int keyboard_ctrl_gehalten(void);
    extern int keyboard_shift_gehalten(void);
    int mods = (keyboard_ctrl_gehalten() ? 1 : 0) | (keyboard_shift_gehalten() ? 2 : 0);
    (fp_ungueltig(w), windows[w].on_event)(w, WM_EVENT_SCROLL, rasten, mods);
    zus_voll();
}
void wm_handle_seitentaste(int32_t mx, int32_t my, int richtung) {
    int w = find_window_at(mx, my);
    if (w >= 0 && hit_test_window(w, mx, my) != WM_HIT_CLIENT) w = -1;
    if (w < 0) w = focused_window;
    if (w < 0) return;
    if (modal_fenster >= 0 && w != modal_fenster) return;
    if (!windows[w].on_event) return;
    (fp_ungueltig(w), windows[w].on_event)(w, WM_EVENT_SEITE, richtung, 0);
    zus_voll();
}
extern int browser_ist_fenster(int id);   /* der Browser bekommt Pfeiltasten/Pos1/Ende fuer den Bildlauf */
extern int linux_tty_aktiv(int win);
extern int linux_anzeige_ist(int win);
extern void linux_anzeige_tick(void);
void wm_handle_key(char c) {
    if (focused_window >= 0 && linux_anzeige_ist(focused_window)) return;   /* Linux-Anzeige bekommt rohe Tastencodes (linux_anzeige_roh) */
    if (bildschirmfoto_aktiv()) { bildschirmfoto_taste(c); return; }
    /* Pfeile, Pos1/Ende, Einfg, Entf und F-Tasten nur an Fenster, die damit umgehen (siehe keyboard.h). Fenster mit
     * aktivem Textfeld bekommen alle ausser den F-Tasten: wg_textfeld_taste() verarbeitet sie. */
    {
        unsigned char u = (unsigned char)c;
        int marke = (u >= 0x1C && u <= 0x1F) || u == KEY_CODE_POS1 || u == KEY_CODE_ENDE || u == KEY_CODE_EINFG || u == KEY_CODE_ENTF;
        if ((marke || (u >= KEY_CODE_F1 && u <= KEY_CODE_F12)) &&
            !(focused_window >= 0 && (windows[focused_window].cursortasten || gui_ist_programmfenster(focused_window) || browser_ist_fenster(focused_window) || linux_tty_aktiv(focused_window) || linux_anzeige_ist(focused_window) ||
                                      (marke && wg_textfeld_aktiv_in(focused_window))))) return;
    }
    if (focused_window >= 0 && windows[focused_window].on_event) {
        int mods = 0;
        if (gui_ist_programmfenster(focused_window) || linux_anzeige_ist(focused_window)) mods = keyboard_letzte_mods();
        (fp_ungueltig(focused_window), windows[focused_window].on_event)(focused_window, WM_EVENT_KEY, (int)(unsigned char)c, mods);   /* unsigned: Latin-1 (128-255) darf nicht negativ ankommen */
    }
}

/* ═══════════════════════════════════════════
 * Update Loop
 * ═══════════════════════════════════════════ */

/*
 * ── Wann muss neu gezeichnet werden? ───────────────────────
 *
 * Frueher baute wm_update() bei jedem Frame den ganzen Bildschirm
 * neu auf — auch bei reiner Mausbewegung. Das war die Ursache fuer
 * das Flimmern.
 *
 * Jetzt merkt sich der Window Manager, ob sich tatsaechlich etwas
 * geaendert hat: Fenster geoeffnet, geschlossen, verschoben,
 * angeklickt, Menue auf- oder zugeklappt. Nur dann wird alles neu
 * gezeichnet. Bewegt sich nur die Maus, genuegt es, den Zeiger
 * umzusetzen — er sichert seinen Hintergrund selbst.
 */
static int wm_dirty = 1;
/* Teilweises Neuzeichnen: solange wm_dirty_voll == 0, genuegt es, das
 * Rechteck [dx0,dx1) x [dy0,dy1) neu aufzubauen (Vereinigung aller seit
 * dem letzten Zeichnen gemeldeten Bereiche). wm_mark_dirty() = alles. */
static int wm_dirty_voll = 1;
static int wm_dirty_teil = 0;
static int32_t wm_dx0, wm_dy0, wm_dx1, wm_dy1;

static void zus_voll(void) { wm_dirty = 1; wm_dirty_voll = 1; }
void wm_mark_dirty(void) { fp_alle_ungueltig(); zus_voll(); }

/* Nur den Bereich eines Fensters neu zeichnen (statt den ganzen Bildschirm), z. B. fuer den Ressourcenmonitor jede Sekunde. */
void wm_mark_dirty_fenster(int id) {
    if (id < 0 || id >= window_count) { wm_mark_dirty(); return; }
    fp_ungueltig(id);
    zus_rect(windows[id].x - 8, windows[id].y - 8, (int32_t)windows[id].width + 16, (int32_t)windows[id].height + 16);
}

void wm_mark_dirty_rect(int32_t x, int32_t y, int32_t w, int32_t h) {
    fp_rect_ungueltig(x, y, w, h);
    zus_rect(x, y, w, h);
}

static void zus_rect(int32_t x, int32_t y, int32_t w, int32_t h) {
    wm_dirty = 1;
    if (wm_dirty_voll) return;
    int32_t x1 = x + w, y1 = y + h;
    if (x < 0) x = 0;
    if (y < 0) y = 0;
    if (x1 > (int32_t)fb_desk_width())  x1 = (int32_t)fb_desk_width();
    if (y1 > (int32_t)fb_desk_height()) y1 = (int32_t)fb_desk_height();
    if (x1 <= x || y1 <= y) return;
    if (!wm_dirty_teil) { wm_dx0 = x; wm_dy0 = y; wm_dx1 = x1; wm_dy1 = y1; wm_dirty_teil = 1; return; }
    if (x  < wm_dx0) wm_dx0 = x;
    if (y  < wm_dy0) wm_dy0 = y;
    if (x1 > wm_dx1) wm_dx1 = x1;
    if (y1 > wm_dy1) wm_dy1 = y1;
}

/* Fenster samt Rahmen und Schatten als Schadensbereich melden. */
static void wm_mark_window_rect(const struct window* w) {
    zus_rect(w->x - 4, w->y - 4, (int32_t)w->width + 10, (int32_t)w->height + 10);
}

int wm_take_dirty(void) {
    int d = wm_dirty;
    wm_dirty = 0;
    return d;
}

/* 0 = nichts, 1 = nur Teilbereich (x,y,w,h gesetzt), 2 = alles. */
int wm_take_dirty_bereich(int32_t* x, int32_t* y, int32_t* w, int32_t* h) {
    if (!wm_dirty) return 0;
    int voll = wm_dirty_voll || !wm_dirty_teil;
    *x = wm_dx0; *y = wm_dy0; *w = wm_dx1 - wm_dx0; *h = wm_dy1 - wm_dy0;
    wm_dirty = 0; wm_dirty_voll = 0; wm_dirty_teil = 0;
    return voll ? 2 : 1;
}

void wm_update(void) {
    osk_tick();
    linux_anzeige_tick();
    /* Für Phase 2: komplettes Redraw pro Frame.
     * In Phase 3+ kommt Dirty-Rectangle-Optimierung. */
    wm_redraw_all();
    bildschirmfoto_zeichnen();
}

/* ═══════════════════════════════════════════
 * Kontextmenue (Rechtsklick)
 *
 * Ein einzelnes, systemweites Menue. Frueher tat der Rechtsklick
 * ueberhaupt nichts — weder auf dem Desktop noch in Fenstern.
 * ═══════════════════════════════════════════ */

#define KONTEXT_BREITE_MIN 150
static int32_t kontext_breite = KONTEXT_BREITE_MIN;   /* waechst mit dem laengsten (uebersetzten) Eintrag */

static struct wm_kontext_item kontext_items[WM_KONTEXT_MAX];
static int kontext_anzahl = 0;
static int32_t kontext_x = 0, kontext_y = 0;
static wm_kontext_callback_t kontext_callback = 0;
static int kontext_offen = 0;

/* Siehe wm.h — eigenes Flag fuer "Rechtsklick wurde von einem
 * Userspace-Fenster beansprucht", getrennt von kontext_offen. Wird
 * bei jedem Rechtsklick in wm_rechtsklick() zurueckgesetzt, bevor
 * das Zielfenster gefragt wird. */
static int rklick_beansprucht = 0;

void wm_rklick_beanspruchen(void) { rklick_beansprucht = 1; }

int wm_kontext_is_open(void) { return kontext_offen; }
int wm_fenster_bei(int32_t x, int32_t y) { return find_window_at(x, y); }

/* ─── Schaden eines Ereignisses eingrenzen (hohe Aufloesungen) ───
 * Bisher loeste jeder Klick, jedes Halten der Maustaste und jeder Tastendruck pauschal ein Neuzeichnen des GANZEN Bildschirms aus
 * (bei 4K: 8,3 Mio. Pixel zeichnen und vergleichen). Jetzt: waehrend eines Ereignisses (Maus/Tastatur) melden die pauschalen Stellen
 * nur "generisch" (wm_mark_dirty_ereignis). Danach wird verglichen, was sich am Fenstersystem geaendert hat:
 *  - ein echtes wm_mark_dirty() (vom Programm/Fenster selbst), ein Fenster mehr/weniger, ein Menue/Startmenue/Kontextmenue,
 *    ein modales Fenster oder ein Ziel ausserhalb jedes Fensters (Desktop, Taskleiste) -> wie bisher alles;
 *  - sonst nur: das Zielfenster, jedes Fenster, dessen Lage/Groesse/Zustand/Stapelplatz sich geaendert hat (alte und neue Lage),
 *    der alte und neue Fokus (Titelleistenfarbe) und die Taskleiste.
 * Grenze: aendert ein Klick in Fenster A den Inhalt von Fenster B, ohne dass dafuer wm_mark_dirty() gerufen wird, zeigt B das erst
 * beim naechsten Neuzeichnen von B. Schalter: wm_ereignis_eingrenzen(0) = altes Verhalten. */
static int ev_aktiv = 0, ev_generisch = 0, ev_an = 1, ev_g_fokus_vorher = -1;
static struct { int32_t x, y; uint32_t w, h, fl; int z; void* p; } ev_w[WM_MAX_WINDOWS];
static int ev_g[10];
static void ev_global(int* g) {
    g[0] = window_count; g[1] = start_menu_open; g[2] = menu_open_win; g[3] = startsub_offen; g[4] = startsub_kategorie_offen;
    g[5] = startsub_gruppe_offen; g[6] = kontext_offen; g[7] = modal_fenster; g[8] = desktop_wird_gezogen(); g[9] = submenu_index;
}
void wm_ereignis_eingrenzen(int an) { ev_an = an != 0; }
void wm_mark_dirty_tastendruck(void) { wm_mark_dirty_ereignis(); }
static void wm_mark_dirty_ereignis(void) {
    if (ev_aktiv && ev_an) { ev_generisch = 1; wm_dirty = 1; }
    else wm_mark_dirty();
}
void wm_ereignis_beginn(void) {
    ev_aktiv = 1; ev_generisch = 0;
    for (int i = 0; i < WM_MAX_WINDOWS; i++) {
        ev_w[i].x = windows[i].x; ev_w[i].y = windows[i].y; ev_w[i].w = windows[i].width; ev_w[i].h = windows[i].height;
        ev_w[i].fl = windows[i].flags; ev_w[i].z = windows[i].z_order; ev_w[i].p = (void*)windows[i].on_paint;
    }
    ev_global(ev_g);
    ev_g_fokus_vorher = focused_window;
}
static void ev_fenster_rect(int i, int alt) {
    int32_t x = alt ? ev_w[i].x : windows[i].x, y = alt ? ev_w[i].y : windows[i].y;
    uint32_t w = alt ? ev_w[i].w : windows[i].width, h = alt ? ev_w[i].h : windows[i].height;
    zus_rect(x - 8, y - 8, (int32_t)w + 16, (int32_t)h + 16);   /* mit Rahmen und Schatten */
}
void wm_ereignis_ende(int ziel) {
    ev_aktiv = 0;
    if (!ev_generisch || wm_dirty_voll) return;
    ev_generisch = 0;
    int g[10]; ev_global(g);
    for (int k = 0; k < 10; k++) if (g[k] != ev_g[k]) { if (g[0] != ev_g[0] || g[7] != ev_g[7]) wm_mark_dirty(); else zus_voll(); return; }
    /* offene Menues, Bildschirmtastatur, Menue-Aufblitzen liegen ueber allen Fenstern: dann wie bisher alles */
    { extern int osk_sichtbar(void);
      if (start_menu_open || menu_open_win >= 0 || kontext_offen || blitz.art || osk_sichtbar() || bildschirmfoto_aktiv()) { zus_voll(); return; } }
    if (ziel < 0 || ziel >= WM_MAX_WINDOWS || !windows[ziel].on_paint) { zus_voll(); return; }
    for (int i = 0; i < WM_MAX_WINDOWS; i++) {
        if (ev_w[i].p != (void*)windows[i].on_paint) { wm_mark_dirty(); return; }      /* Fenster entstanden/verschwunden */
        if (ev_w[i].x != windows[i].x || ev_w[i].y != windows[i].y || ev_w[i].w != windows[i].width || ev_w[i].h != windows[i].height ||
            ev_w[i].fl != windows[i].flags || ev_w[i].z != windows[i].z_order) { ev_fenster_rect(i, 1); ev_fenster_rect(i, 0); }
    }
    fp_ungueltig(ziel);   /* generisch gemeldet: der Inhalt des Zielfensters kann sich geaendert haben */
    ev_fenster_rect(ziel, 0);
    if (ev_g_fokus_vorher != focused_window) {
        if (ev_g_fokus_vorher >= 0 && ev_g_fokus_vorher < WM_MAX_WINDOWS) ev_fenster_rect(ev_g_fokus_vorher, 0);
        if (focused_window >= 0) ev_fenster_rect(focused_window, 0);
    }
    zus_rect(0, (int32_t)(fb_get_height() - TASKBAR_H), (int32_t)fb_get_width(), TASKBAR_H);
}

void wm_kontext_close(void) {
    if (blitz.art == 1) blitz.art = 0;
    if (kontext_offen) {
        kontext_offen = 0;
        kontext_callback = 0;
        zus_voll();
    }
}

/* Aus der Hauptschleife: laeuft ein Aufleuchten, Phase weiterschalten; am Ende Menue schliessen und Aktion ausfuehren. */
void wm_menue_takt(void) {
    if (!blitz.art) return;
    uint64_t d = (timer_get_ticks() - blitz.t0) / BLITZ_TAKT;
    if (d < 3) { if ((int)d != blitz.phase) { blitz.phase = (int)d; zus_voll(); } return; }
    int art = blitz.art, wid = blitz.wid, iid = blitz.iid;
    blitz.art = 0;
    if (art == 4) {
        int e = sflash.ebene, a = sflash.a, b = sflash.b;
        start_menu_open = 0; startsub_offen = 0; startsub_kategorie_offen = -1; startsub_gruppe_offen = -1;
        if (e == 4) startmenu_dyn_starten(a, b);
        else if (e == 3) kat_start(a, b);
        else if (e == 2) startmenu_programm_starten(a);
        else {
            extern void programm_systemsteuerung_open(void);
            extern void programm_dokumente_open(void);
            extern void programm_hilfe_open(void);
            extern void programm_ausfuehren_open(void);
            extern void programm_shutdown_open(void);
            switch (a) {
                case 1: programm_dokumente_open(); break;
                case 2: programm_systemsteuerung_open(); break;
                case 3: programm_dateisuche_open(); break;
                case 4: programm_hilfe_open(); break;
                case 5: programm_ausfuehren_open(); break;
                case 6: bildschirmfoto_anfordern(); break;
                case 8: programm_shutdown_open(); break;
            }
        }
        wm_mark_dirty();
        return;
    }
    if (art == 1) {
        wm_kontext_callback_t cb = kontext_callback;
        wm_kontext_close();
        if (cb) cb(iid);
    } else {
        wm_menu_close();
        if (wid >= 0 && wid < WM_MAX_WINDOWS && windows[wid].on_menu) windows[wid].on_menu(wid, iid);
    }
    wm_mark_dirty();
}

static uint32_t kontext_hoehe(void) {
    uint32_t h = 4;
    for (int i = 0; i < kontext_anzahl; i++) {
        int trenner = (kontext_items[i].label == 0 ||
                       (kontext_items[i].label[0] == '-' &&
                        kontext_items[i].label[1] == 0));
        h += trenner ? MENU_SEP_H : MENU_ITEM_H;
    }
    return h;
}

void wm_kontext_open(int32_t x, int32_t y,
                     const struct wm_kontext_item* items, int anzahl,
                     wm_kontext_callback_t callback) {
    if (anzahl > WM_KONTEXT_MAX) anzahl = WM_KONTEXT_MAX;

    for (int i = 0; i < anzahl; i++) kontext_items[i] = items[i];
    kontext_anzahl = anzahl;
    kontext_callback = callback;

    /* Am Bildschirmrand nach innen ruecken, damit nichts
     * abgeschnitten wird. */
    uint32_t h = kontext_hoehe();
    kontext_breite = KONTEXT_BREITE_MIN;
    for (int i = 0; i < anzahl; i++) {
        if (!items[i].label) continue;
        int32_t z = 0;
        for (const char* c = tr(items[i].label); *c; c++) if (((unsigned char)*c & 0xC0) != 0x80) z++;
        if (z * 8 + 20 > kontext_breite) kontext_breite = z * 8 + 20;
    }
    {
        int32_t bl, bo, br, bu; bildschirm_grenzen(x, y, &bl, &bo, &br, &bu);
        if (x + kontext_breite > br) x = br - kontext_breite - 2;
        if (y + (int32_t)h > bu)     y = bu - (int32_t)h - 2;
        if (x < bl) x = bl;
        if (y < bo) y = bo;
    }
    if (x < 0) x = 0;
    if (y < 0) y = 0;

    kontext_x = x;
    kontext_y = y;
    kontext_offen = 1;
    zus_voll();
}

static void draw_kontext(void) {
    if (!kontext_offen) return;

    uint32_t h = kontext_hoehe();

    fb_fill_rect(kontext_x, kontext_y, kontext_breite, h, COLOR_LIGHT_GREY);
    draw_raised(kontext_x, kontext_y, kontext_breite, h);

    int32_t y = kontext_y + 2;
    for (int i = 0; i < kontext_anzahl; i++) {
        struct wm_kontext_item* it = &kontext_items[i];

        int trenner = (it->label == 0 ||
                       (it->label[0] == '-' && it->label[1] == 0));

        if (trenner) {
            fb_draw_hline(kontext_x + 4, y + MENU_SEP_H / 2,
                          kontext_breite - 8, COLOR_DARK_GREY);
            fb_draw_hline(kontext_x + 4, y + MENU_SEP_H / 2 + 1,
                          kontext_breite - 8, COLOR_WHITE);
            y += MENU_SEP_H;
            continue;
        }

        int heiss = menue_zeile_heiss(1, i, it->enabled, kontext_x, y, kontext_breite, MENU_ITEM_H);
        uint32_t f = !it->enabled ? COLOR_DARK_GREY : heiss ? COLOR_WHITE : COLOR_BLACK;
        menue_zeile_zeichnen(kontext_x, y, kontext_breite, MENU_ITEM_H, heiss);
        draw_text(kontext_x + 10, y + 4, it->label, f,
                  heiss ? COLOR_NAVY : COLOR_LIGHT_GREY, 0);
        y += MENU_ITEM_H;
    }
}

/* Rueckgabe: 1 = Klick verbraucht */
static int kontext_klick(int32_t mx, int32_t my) {
    if (!kontext_offen) return 0;

    uint32_t h = kontext_hoehe();

    if (blitz.art) return 1;
    if (mx < kontext_x || mx >= kontext_x + (int32_t)kontext_breite ||
        my < kontext_y || my >= kontext_y + (int32_t)h) {
        /* Daneben — schliessen und den Klick verbrauchen, damit
         * man nicht versehentlich etwas dahinter ausloest. */
        wm_kontext_close();
        return 1;
    }

    int32_t y = kontext_y + 2;
    for (int i = 0; i < kontext_anzahl; i++) {
        struct wm_kontext_item* it = &kontext_items[i];
        int trenner = (it->label == 0 ||
                       (it->label[0] == '-' && it->label[1] == 0));
        int32_t zh = trenner ? MENU_SEP_H : MENU_ITEM_H;

        if (my >= y && my < y + zh) {
            if (!trenner && it->enabled && kontext_callback) {
                if (blitz.art) return 1;
                blitz.art = 1; blitz.idx = i; blitz.iid = it->id; blitz.t0 = timer_get_ticks(); blitz.phase = 0;
                zus_voll();
            } else {
                wm_kontext_close();
            }
            return 1;
        }
        y += zh;
    }

    wm_kontext_close();
    return 1;
}

/* ═══════════════════════════════════════════
 * Rechtsklick — was soll erscheinen?
 * ═══════════════════════════════════════════ */

#define KTX_AKTUALISIEREN  1
#define KTX_UEBER          2
#define KTX_FENSTER_ZU     3
#define KTX_FENSTER_MIN    4
#define KTX_NEUE_VERKNUEPFUNG 5
#define KTX_ICON_OEFFNEN   6
#define KTX_ICON_LOESCHEN  7

static int kontext_ziel_fenster = -1;
static int kontext_ziel_icon = -1;

static void kontext_gewaehlt(int id) {
    switch (id) {
        case KTX_AKTUALISIEREN:
            wm_mark_dirty();
            break;

        case KTX_UEBER: {
            extern void programm_about_open(void);
            programm_about_open();
            break;
        }

        case KTX_NEUE_VERKNUEPFUNG: {
            extern void programm_verknuepfung_dialog_open(void);
            programm_verknuepfung_dialog_open();
            break;
        }

        case KTX_ICON_OEFFNEN:
            /* Wie ein Doppelklick — desktop.c kennt seine Icons
             * selbst am besten, deshalb hier einfach den Klick-Pfad
             * ueber den Index nachbilden statt die Oeffnen-Logik zu
             * duplizieren. */
            if (kontext_ziel_icon >= 0) {
                const char* name = desktop_icon_name(kontext_ziel_icon);
                if (name) {
                    extern void programme_starten_nach_name(const char*);
                    if (!desktop_icon_ist_fest(kontext_ziel_icon)) {
                        programme_starten_nach_name(name);
                    }
                    /* Feste Icons (Arbeitsplatz etc.) haben eigene
                     * Oeffnen-Funktionen, keinen Programmnamen —
                     * "Oeffnen" im Menue erscheint fuer sie ohnehin
                     * nicht (siehe wm_rechtsklick()), dieser Zweig
                     * betrifft nur Verknuepfungen. */
                }
            }
            break;

        case KTX_ICON_LOESCHEN:
            if (kontext_ziel_icon >= 0) {
                /* Gehoert das Symbol zu einer Mehrfachauswahl, werden alle markierten Verknuepfungen entfernt */
                if (desktop_icon_ausgewaehlt(kontext_ziel_icon) && desktop_auswahl_anzahl() > 1) desktop_ausgewaehlte_entfernen();
                else desktop_verknuepfung_entfernen(kontext_ziel_icon);
                zus_voll();
            }
            break;

        case KTX_FENSTER_ZU:
            if (kontext_ziel_fenster >= 0) {
                struct window* w = &windows[kontext_ziel_fenster];
                if (w->on_event) {
                    fp_ungueltig(kontext_ziel_fenster); w->on_event(kontext_ziel_fenster, WM_EVENT_CLOSE, 0, 0);
                } else {
                    wm_destroy_window(kontext_ziel_fenster);
                }
            }
            break;

        case KTX_FENSTER_MIN:
            if (kontext_ziel_fenster >= 0) {
                windows[kontext_ziel_fenster].flags |= WF_MINIMIZED;
                zus_voll();
            }
            break;
    }
}

void wm_rechtsklick(int32_t mx, int32_t my) {
    /* Taskbar? Die liegt am unteren Rand. */
    uint32_t tb_oben = fb_get_height() - TASKBAR_H;
    if ((my >= (int32_t)tb_oben && mx < (int32_t)fb_get_width()) || zt_bei(mx, my)) {
        wm_taskbar_rechtsklick(mx, my);
        return;
    }

    /* Welches Fenster liegt dort? (das oberste, nicht minimierte unter dem Zeiger) */
    int treffer = find_window_at(mx, my);

    kontext_ziel_fenster = treffer;
    rklick_beansprucht = 0;

    if (treffer >= 0) {
        /* Erst das Fenster selbst fragen — vielleicht hat es ein
         * eigenes Kontextmenue (z.B. der Explorer fuer Dateien).
         * Meldet es sich zustaendig, sind wir fertig. */
        struct window* w = &windows[treffer];
        if (w->on_event) {
            int32_t ox, oy;
            wm_client_offset(treffer, &ox, &oy);

            /* Nur wenn der Klick im Zeichenbereich liegt */
            if (mx >= w->x + ox && my >= w->y + oy) {
                fp_ungueltig(treffer);
                w->on_event(treffer, WM_EVENT_RKLICK,
                            mx - w->x, my - w->y);
                /* Fenster war zustaendig — entweder mit einem echten
                 * Kontextmenue (kontext_offen) oder, bei Userspace-
                 * Fenstern, per wm_rklick_beanspruchen() (siehe
                 * syscall_gui.c). */
                if (kontext_offen || rklick_beansprucht) return;
            }
        }
    }

    if (treffer >= 0) {
        struct window* w = &windows[treffer];

        /* "Minimieren" nur anbieten, wenn das Fenster das darf
         * (WF_NO_MIN_MAX) — sonst zeigt das Menue einen Knopf, der
         * nichts tut (wm_minimize_window() blockt das modale
         * Fenster ohnehin als Sicherheitsnetz), und genau ein
         * Button, der still nichts tut, ist das, was dieses Projekt
         * an anderer Stelle schon mehrfach als Bug-Muster gefunden
         * hat. Lieber den Button gar nicht erst anbieten. */
        if (w->flags & WF_NO_MIN_MAX) {
            static const struct wm_kontext_item fenster_menue_modal[] = {
                { "Schliessen",  KTX_FENSTER_ZU,  1 },
            };
            wm_kontext_open(mx, my, fenster_menue_modal, 1, kontext_gewaehlt);
        } else {
            static const struct wm_kontext_item fenster_menue[] = {
                { "Minimieren",  KTX_FENSTER_MIN, 1 },
                { "Schliessen",  KTX_FENSTER_ZU,  1 },
            };
            wm_kontext_open(mx, my, fenster_menue, 2, kontext_gewaehlt);
        }
    } else {
        wm_fokus_entziehen();
        kontext_ziel_icon = desktop_icon_bei_position(mx, my);
        if (kontext_ziel_icon >= 0 && !desktop_icon_ist_fest(kontext_ziel_icon)) {
            /* Rechtsklick auf eine benutzerdefinierte Verknuepfung —
             * eigenes kleines Menue statt des allgemeinen Desktop-
             * Menues. Feste Icons (Arbeitsplatz, Papierkorb, ...)
             * bekommen bewusst KEIN Loeschen angeboten, siehe
             * desktop_icon_ist_fest(). */
            static const struct wm_kontext_item icon_menue[] = {
                { "Oeffnen",  KTX_ICON_OEFFNEN,  1 },
                { "-",        0,                 0 },
                { "Loeschen", KTX_ICON_LOESCHEN, 1 },
            };
            wm_kontext_open(mx, my, icon_menue, 3, kontext_gewaehlt);
        } else {
            static const struct wm_kontext_item desktop_menue[] = {
                { "Aktualisieren", KTX_AKTUALISIEREN, 1 },
                { "Neue Verknuepfung...", KTX_NEUE_VERKNUEPFUNG, 1 },
                { "-",             0,                 0 },
                { "Eigenschaften", KTX_UEBER,         1 },
            };
            wm_kontext_open(mx, my, desktop_menue, 4, kontext_gewaehlt);
        }
    }
}

/* ═══════════════════════════════════════════
 * Taskbar-Kontextmenue
 * ═══════════════════════════════════════════ */

#define TB_ALLE_MIN   10
#define TB_TASKMGR    11
#define TB_UHRZEIT    12
#define TB_SCHNELL_ADD 13
#define TB_SCHNELL_VIS 14

static void taskbar_kontext_gewaehlt(int id) {
    extern void programm_taskmgr_open(void);
    extern void programm_hinweis_open(const char*, const char*,
                                      const char*, const char*);

    switch (id) {
        case TB_ALLE_MIN:
            for (int i = 0; i < WM_MAX_WINDOWS; i++) {
                if (windows[i].flags & WF_VISIBLE) {
                    windows[i].flags |= WF_MINIMIZED;
                }
            }
            zus_voll();
            break;

        case TB_TASKMGR:
            programm_taskmgr_open();
            break;

        case TB_UHRZEIT:
            programm_datum_open();   /* Systemsteuerung: Datum/Uhrzeit */
            break;

        case TB_SCHNELL_ADD:
            programm_schnellstart_dialog_open();
            break;

        case TB_SCHNELL_VIS:
            schnellstart_sichtbar_setzen(!schnellstart_sichtbar());
            break;
    }
}

/* "Desktop anzeigen" (Schnellstart): alle Fenster minimieren; nochmal = die so minimierten wiederherstellen */
static uint8_t desktop_gemerkt[WM_MAX_WINDOWS];
static int desktop_ist_frei = 0;
int wm_desktop_ist_frei(void) { return desktop_ist_frei; }   /* Win+M / Win+Shift+M (wintasten.c) */
void wm_desktop_anzeigen(void) {
    if (!desktop_ist_frei) {
        int n = 0;
        for (int i = 0; i < WM_MAX_WINDOWS; i++) {
            desktop_gemerkt[i] = 0;
            if ((windows[i].flags & WF_VISIBLE) && !(windows[i].flags & WF_MINIMIZED) && i != modal_fenster) {
                desktop_gemerkt[i] = 1; wm_minimize_window(i); n++;
            }
        }
        desktop_ist_frei = n > 0;
    } else {
        for (int i = 0; i < WM_MAX_WINDOWS; i++)
            if (desktop_gemerkt[i] && (windows[i].flags & WF_VISIBLE) && (windows[i].flags & WF_MINIMIZED)) wm_restore_window(i);
        for (int i = 0; i < WM_MAX_WINDOWS; i++) desktop_gemerkt[i] = 0;
        desktop_ist_frei = 0;
    }
    zus_voll();
}

void wm_taskbar_rechtsklick(int32_t mx, int32_t my) {
    uint32_t ty = fb_get_height() - TASKBAR_H;
    if (schnellstart_rechtsklick(mx, my, ty)) return;      /* Rechtsklick auf ein Schnellstart-Symbol */
    static const struct wm_kontext_item menue_an[] = {
        { "Alle Fenster minimieren", TB_ALLE_MIN, 1 },
        { "-",                       0,           0 },
        { "Schnellstartprogramm hinzufuegen", TB_SCHNELL_ADD, 1 },
        { "Schnellstart ausblenden", TB_SCHNELL_VIS, 1 },
        { "-",                       0,           0 },
        { "Task-Manager",            TB_TASKMGR,  1 },
        { "Datum und Uhrzeit",       TB_UHRZEIT,  1 },
    };
    static const struct wm_kontext_item menue_aus[] = {
        { "Alle Fenster minimieren", TB_ALLE_MIN, 1 },
        { "-",                       0,           0 },
        { "Schnellstartprogramm hinzufuegen", TB_SCHNELL_ADD, 1 },
        { "Schnellstart einblenden", TB_SCHNELL_VIS, 1 },
        { "-",                       0,           0 },
        { "Task-Manager",            TB_TASKMGR,  1 },
        { "Datum und Uhrzeit",       TB_UHRZEIT,  1 },
    };
    wm_kontext_open(mx, my, schnellstart_sichtbar() ? menue_an : menue_aus, 7, taskbar_kontext_gewaehlt);
}

int wm_fokus_linux_anzeige(void) { return focused_window >= 0 && linux_anzeige_ist(focused_window); }
