/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
#ifndef WM_H
#define WM_H

#include <stdint.h>

/*
 * Window Manager — Win95-Stil
 *
 * Verwaltet:
 * - Fenster erstellen/zerstören
 * - Z-Order (welches Fenster ist vorne)
 * - Drag & Drop (Titelleiste ziehen)
 * - Resize (Ränder ziehen)
 * - Focus (aktives Fenster = blaue Titelleiste)
 * - Minimize/Maximize/Close Buttons
 * - Taskbar-Integration
 */

#define WM_MAX_WINDOWS 32

/* Fenster-Flags */
#define WF_VISIBLE     (1 << 0)
#define WF_FOCUSED     (1 << 1)
#define WF_MAXIMIZED   (1 << 2)
#define WF_MINIMIZED   (1 << 3)
#define WF_DRAGGING    (1 << 4)
#define WF_RESIZABLE   (1 << 5)
#define WF_HAS_TITLEBAR (1 << 6)
#define WF_CLOSEABLE   (1 << 7)
/* Kein Minimieren-/Maximieren-Icon — fuer modale Fenster (Phase 6:
 * Ersteinrichtung, Login). Sonst laesst sich ein modales Fenster
 * minimieren und ist danach nicht mehr erreichbar, weil die
 * Modal-Sperre (wm_modal_setzen) auch den Klick auf den
 * Taskleisten-Button blockiert — kompletter Deadlock, gefunden
 * beim ersten Test der Ersteinrichtung. */
#define WF_NO_MIN_MAX  (1 << 8)

/* Fenster-Bereiche für Hit-Testing */
typedef enum {
    WM_HIT_NONE = 0,
    WM_HIT_TITLEBAR,
    WM_HIT_CLIENT,
    WM_HIT_CLOSE_BTN,
    WM_HIT_MIN_BTN,
    WM_HIT_MAX_BTN,
    WM_HIT_BORDER_N,
    WM_HIT_BORDER_S,
    WM_HIT_BORDER_E,
    WM_HIT_BORDER_W,
    WM_HIT_BORDER_NE,
    WM_HIT_BORDER_NW,
    WM_HIT_BORDER_SE,
    WM_HIT_BORDER_SW,
} wm_hit_area_t;

/* Window-Callback für Zeichenoperationen */
typedef void (*wm_paint_callback_t)(int window_id, uint32_t x, uint32_t y,
                                     uint32_t w, uint32_t h);

/* Window-Callback für Events */
typedef void (*wm_event_callback_t)(int window_id, int event_type,
                                     int param1, int param2);

/* Event-Typen */
#define WM_EVENT_CLOSE    1
#define WM_EVENT_CLICK    2
#define WM_EVENT_KEY      3
#define WM_EVENT_RKLICK   6   /* Rechtsklick im Client-Bereich */
#define WM_EVENT_FOCUS    4
#define WM_EVENT_UNFOCUS  5

/* Reine Mausbewegung im Client-Bereich, unabhaengig vom Tastenstatus
 * — Phase 7 (Paint): Stift folgt der Maus, Positionsanzeige in der
 * Statuszeile. Vorher gab es nur klickgebundene Events. */
#define WM_EVENT_MOVE     7

/* Mausrad ueber dem Client-Bereich eines Fensters (das Fenster UNTER dem
 * Zeiger bekommt es, nicht zwingend das fokussierte — wie heute ueblich).
 * param1 = Rasten, POSITIV = nach unten scrollen, negativ = nach oben;
 * param2 = Modifier (Bit0 Strg, Bit1 Shift). Fenster, die nichts damit
 * anfangen, ignorieren den unbekannten Typ einfach. */
#define WM_EVENT_SCROLL   8
void wm_handle_wheel(int32_t mx, int32_t my, int rasten);

/* Maus-Seitentasten (4 = Zurueck, 5 = Vor). Das Fenster UNTER dem Zeiger (Client-Bereich) bekommt
 * WM_EVENT_SEITE, param1 = -1 Zurueck / +1 Vor; liegt der Zeiger ueber keinem Fenster, das
 * fokussierte. Fenster, die nichts damit anfangen, ignorieren den Typ. */
#define WM_EVENT_SEITE    9
void wm_handle_seitentaste(int32_t mx, int32_t my, int richtung);

/* ═══ Menüleisten ═══
 *
 * Ein Fenster kann eine Menüleiste bekommen. Sie sitzt direkt unter
 * der Titelleiste und verkleinert den Client-Bereich entsprechend —
 * Programme ohne Menü merken davon nichts.
 *
 * Die Menüdaten gehören dem Programm (am besten eine statische
 * Struktur). Der Window Manager merkt sich nur den Zeiger.
 */

#define WM_MENU_MAX_ITEMS  36   /* Nov 2026: vorher 16 (Browser: 32 Favoriten + 3 Eintraege) */
#define WM_MENU_MAX_MENUS   8
#define WM_MENUBAR_H       18

/* Ein Untermenue: bis zu acht Eintraege, die aufklappen */
#define WM_SUBMENU_MAX 8

struct wm_submenu_item {
    const char* label;
    int         id;
    uint8_t     enabled;
};

struct wm_menu_item {
    const char* label;      /* NULL oder "-" ergibt eine Trennlinie */
    int         id;         /* wird dem Callback gemeldet */
    uint8_t     enabled;    /* 0 = ausgegraut, nicht anklickbar */
    uint8_t     checked;    /* 1 = Haken davor */

    /* Untermenue — wenn sub_count > 0, klappt beim Ueberfahren
     * ein weiteres Menue auf und der Eintrag bekommt ein
     * Dreieck am rechten Rand. Der Eintrag selbst loest dann
     * nichts aus. */
    struct wm_submenu_item sub[WM_SUBMENU_MAX];
    int sub_count;
};

struct wm_menu {
    const char* title;                             /* z.B. "Datei" */
    struct wm_menu_item items[WM_MENU_MAX_ITEMS];
    int item_count;
};

struct wm_menubar {
    struct wm_menu menus[WM_MENU_MAX_MENUS];
    int menu_count;
};

/* Wird gerufen, wenn ein Menüpunkt gewählt wurde */
typedef void (*wm_menu_callback_t)(int win_id, int item_id);

struct window {
    int32_t  x, y;           /* Position (obere linke Ecke) */
    uint32_t width, height;  /* Gesamtgröße inkl. Rahmen */
    uint32_t flags;
    char     title[64];      /* Fenstertitel */

    /* Gespeicherte Position für Maximize/Restore */
    int32_t  restore_x, restore_y;
    uint32_t restore_w, restore_h;

    /* Callbacks */
    wm_paint_callback_t on_paint;
    wm_event_callback_t on_event;

    /* Menüleiste (NULL = keine) */
    struct wm_menubar*  menubar;
    wm_menu_callback_t  on_menu;
    uint8_t             knoepfe;   /* 1 = Knopfleiste unter der Menueleiste (jeder Menuepunkt auch als Knopf) */
    uint8_t cursortasten;   /* 1 = Pfeile, Pos1/Ende, Entf, F-Tasten auch an dieses Kernelfenster */

    /* Intern */
    int      id;
    int      z_order;        /* Höher = weiter vorne */
    int      task_id;        /* Besitzende Task — fuer Aufraeumen beim
                               * Beenden ueber den Task-Manager (siehe
                               * wm_destroy_windows_for_task in wm.c) */
};

/* ─── Window Manager API ─── */

void wm_init(void);
void wm_bildschirm_geaendert(void);   /* nach UI-Skalierung: Fenster in den neuen sichtbaren Bereich */

/* Fenster erstellen — gibt window_id zurück (-1 bei Fehler) */
int wm_create_window(const char* title, int32_t x, int32_t y,
                     uint32_t w, uint32_t h, uint32_t flags);

/* Fenster zerstören */
void wm_destroy_window(int id);

/* Alle Fenster einer bestimmten Task schliessen — wird beim
 * Beenden einer Task von aussen (Task-Manager, task_kill) gebraucht,
 * damit kein "Geisterfenster" ohne dazugehoerigen Prozess uebrig
 * bleibt. */
void wm_destroy_windows_for_task(int task_id);
int  wm_fenster_der_task(int task_id);   /* erstes sichtbares Fenster der Task, -1 = keins */

/* Fenster in den Vordergrund bringen */
void wm_focus_window(int id);
void wm_fokus_entziehen(void);   /* Klick auf den Desktop: Fenster verliert den Fokus */
int  wm_start_menu_offen(void);   /* Startmenue aufgeklappt? */
int  wm_fokus_fenster(void);   /* Id des Fensters mit dem Eingabefokus, -1 = keins */

/* Fenstertitel nachtraeglich aendern. */
void wm_set_title(int id, const char* titel);

/* Alle offenen Fenster schliessen (Abmelden, Phase 6). */
void wm_close_all_windows(void);
/* Eine statische Fensternummer (-1 = kein Fenster) anmelden: wm_close_all_windows() setzt sie zurueck, damit nach dem Abmelden
 * kein Programm mehr ein laengst geschlossenes Fenster fuer sein eigenes haelt. */
#define WM_ID_REG(var) static int* const wmidreg_##var __attribute__((section(".wmidreg"), used)) = &var;

/* Modales Fenster (Ersteinrichtung/Login, Phase 6): waehrend eins
 * gesetzt ist, ignoriert wm_handle_mouse() neue Klicks ausserhalb
 * davon komplett — Desktop-Icons, Startmenue, andere Fenster lassen
 * sich nicht anklicken. wm_modal_setzen(-1) oder wm_modal_aufheben()
 * beendet das wieder. Wird das modale Fenster zerstoert, hebt
 * wm_destroy_window() die Modalitaet automatisch mit auf. */
void wm_modal_setzen(int win_id);
void wm_modal_aufheben(void);
int  wm_modal_aktiv(void);

/* Startmenü umschalten — siehe Kommentar in wm.c. Von der
 * Windows-Taste genutzt (keyboard.c). */
void wm_start_menu_toggle(void);

/* Desktop-Hintergrundfarbe — fuer Benutzerprofile (Phase 6,
 * Schritt 9, FARBEN.DAT). Vorgabe ist das klassische Teal
 * (0x00008080). */
void     wm_desktop_farbe_setzen(uint32_t farbe);
uint32_t wm_desktop_farbe_lesen(void);

/* Fenster minimieren/maximieren/wiederherstellen */
void wm_minimize_window(int id);
void wm_maximize_window(int id);
void wm_restore_window(int id);

/* Callbacks setzen */
void wm_set_paint_callback(int id, wm_paint_callback_t callback);
void wm_set_event_callback(int id, wm_event_callback_t callback);

/* Window-Struct holen */
struct window* wm_get_window(int id);

/* ─── Menüleisten ─── */

/* Menüleiste an ein Fenster hängen. bar muss gültig bleiben,
 * solange das Fenster existiert (statische Struktur nehmen). */
/* Schaltet die Knopfleiste ein: unter der Menueleiste erscheint jeder Menuepunkt zusaetzlich als Knopf
 * (die Fenstermenues bleiben unveraendert). Das Fenster waechst um die Leistenhoehe. */
void wm_menubar_knoepfe(int id, int an);
/* Fenster moechte Pfeiltasten, Pos1/Ende, Entf und Funktionstasten (sonst gehen die nur an eigene Programme). */
void wm_cursortasten(int id);

/* Menueleiste "Datei > Schliessen" und "? > Info" fuer Fenster ohne eigene Befehle; das Fenster waechst um die Leiste. */
void wm_menubar_einfach(int id);

void wm_set_menubar(int id, struct wm_menubar* bar,
                    wm_menu_callback_t callback);

/* ═══ Kontextmenue (Rechtsklick) ═══
 *
 * Ein einzelnes, systemweites Menue, das an beliebiger Stelle
 * aufklappt. Wer es oeffnet, gibt die Eintraege und eine
 * Rueckrufadresse mit.
 */
#define WM_KONTEXT_MAX 16

struct wm_kontext_item {
    const char* label;      /* NULL oder "-" = Trennlinie */
    int         id;
    uint8_t     enabled;
};

typedef void (*wm_kontext_callback_t)(int id);

/* Kontextmenue an Position (x, y) aufklappen. */
void wm_kontext_open(int32_t x, int32_t y,
                     const struct wm_kontext_item* items, int anzahl,
                     wm_kontext_callback_t callback);

/* Rechtsklick auswerten und passendes Kontextmenue oeffnen */
void wm_rechtsklick(int32_t mx, int32_t my);
void wm_taskbar_rechtsklick(int32_t mx, int32_t my);
void wm_desktop_anzeigen(void);          /* Schnellstart "Desktop anzeigen" (alle minimieren / wiederherstellen) */

/* Ein Fenster kann waehrend seiner eigenen WM_EVENT_RKLICK-Behandlung
 * hierueber "Ich kuemmere mich darum" signalisieren — unterdrueckt
 * das automatische System-Kontextmenue (Minimieren/Schliessen) fuer
 * DIESEN Rechtsklick. Eigenes Flag, bewusst NICHT ueber kontext_offen
 * geloest: kontext_offen haengt an einem tatsaechlich gezeichneten
 * Kontextmenue (Items, Position usw.) — das hier zu missbrauchen,
 * ohne diesen Zustand zu setzen, wuerde beim naechsten Redraw eine
 * leere oder veraltete Menuebox zeichnen. Siehe syscall_gui.c
 * (SYS_WIN_CAPTURE_RKLICK) fuer die Userspace-Seite. */
void wm_rklick_beanspruchen(void);

void wm_kontext_close(void);
int  wm_kontext_is_open(void);

/* Ist gerade ein Menü aufgeklappt? */
int  wm_menu_is_open(void);

/* Offenes Menü schließen (z.B. bei Escape) */
void wm_menu_close(void);

/* Client-Bereich eines Fensters (ohne Rahmen/Titelleiste/Menü) */
/* Versatz von der Fensterecke bis zum Zeichenflaechen-Ursprung.
 * Klick-Koordinaten sind fensterrelativ, Paint-Koordinaten nicht —
 * diesen Versatz von p1/p2 abziehen, dann passt beides zusammen. */
void wm_client_offset(int id, int32_t* ox, int32_t* oy);
void wm_zeiger_auffrischen(int32_t mx, int32_t my);
void wm_menue_takt(void);   /* Hauptschleife: Menueeintrag leuchtet kurz auf, dann Aktion (wie Windows 95) */
void wm_warten_beginn(void);   /* vor einer blockierenden Arbeit: Sanduhr sofort zeigen */
void wm_warten_ende(void);     /* danach: Zeigerform neu bewerten */   /* Zeigerform ohne Mausbewegung neu bewerten (Hauptschleife) */

void wm_get_client_rect(int id, int32_t* cx, int32_t* cy,
                        uint32_t* cw, uint32_t* ch);

/* ─── Rendering ─── */

/* Alles neu zeichnen (Desktop + alle Fenster) */
void wm_redraw_all(void);

/* Neuzeichnen anfordern. Wird von allen Stellen gerufen, die den
 * Bildschirminhalt veraendern (Fenster oeffnen, schliessen,
 * verschieben, Menue auf/zu). */
void wm_mark_dirty(void);
/* Fenster-Zwischenpuffer (wm.c): an/aus und Zaehler fuer den Ressourcenmonitor */
void wm_fensterpuffer_setzen(int an);
int  wm_fensterpuffer_lesen(void);
void wm_fensterpuffer_werte(uint64_t* treffer, uint64_t* neu, uint64_t* teil, uint64_t* bytes);

/* Fragt ab, ob neu gezeichnet werden muss, und setzt die
 * Markierung zurueck. 1 = ja. */
int  wm_take_dirty(void);
void wm_uhr_neu_zeichnen(void);   /* nur das Uhrfeld der Taskleiste */
void wm_mark_dirty_rect(int32_t x, int32_t y, int32_t w, int32_t h);
void wm_mark_dirty_fenster(int id);   /* nur den Bereich dieses Fensters neu zeichnen */   /* nur diesen Bereich neu zeichnen */
int  wm_take_dirty_bereich(int32_t* x, int32_t* y, int32_t* w, int32_t* h);   /* 0 nichts, 1 Teil, 2 alles */

/* Einzelnes Fenster zeichnen */
void wm_redraw_window(int id);

/* Desktop-Hintergrund zeichnen */
void wm_draw_desktop(void);

/* Taskbar zeichnen */
void wm_draw_taskbar(void);

/* ─── Event-Verarbeitung ─── */

/* Maus-Events verarbeiten */
void wm_handle_mouse(int32_t mx, int32_t my, uint8_t buttons, uint8_t prev_buttons);

/* Tastatur-Events weiterleiten */
void wm_handle_key(char c);
/* Schaden eines Eingabeereignisses eingrenzen (siehe wm.c): beginn vor, ende nach dem Weiterreichen; ziel = Fenster unter dem Zeiger bzw. mit Fokus */
void wm_ereignis_beginn(void);
void wm_ereignis_ende(int ziel);
void wm_ereignis_eingrenzen(int an);
void wm_mark_dirty_tastendruck(void);
int  wm_fenster_bei(int32_t x, int32_t y);   /* oberstes Fenster an diesem Punkt, -1 = keins */

/* ─── Hauptschleife ─── */
void wm_update(void);
void wm_fensterschatten_setzen(int an);   /* Fensterschatten ein/aus (Vorgabe: ein) */
int  wm_fensterschatten_lesen(void);
void wm_knopf_tick(void);   /* Knopf-Reaktion nach dem Loslassen (vor dem Zeichnen aufrufen) */

/* Bildschirm "ausschalten" (Phase 9.5, Deckel-Verhalten, siehe
 * deckel.c) — der Framebuffer wird schwarz, das System laeuft
 * normal weiter (kein echtes Suspend). Maus-/Tastaturaktivitaet
 * schaltet automatisch wieder ein (siehe kernel.c Hauptschleife),
 * ein aufgeklappter Deckel ebenso (siehe deckel_tick()). */
void wm_bildschirm_aus_setzen(int aus);
int  wm_bildschirm_ist_aus(void);

#endif /* WM_H */
