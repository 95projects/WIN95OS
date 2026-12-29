/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
#include "spielnetz.h"
#include "spieleingabe.h"
#include "rechte.h"
#include "konten.h"
#include "profil.h"
#include "zeitabgleich.h"
#include "virt.h"
#include "svm.h"
#include "hv.h"
#include "syscall_gui.h"
#include "uvc.h"
#include "usb_mikro.h"
#include "mobilfunk.h"
#include "clipboard.h"
#include "oauth_fang.h"
#include "sprache.h"
#include "rtc.h"
#include "syscall.h"
#include "wm.h"
#include "framebuffer.h"
#include "font.h"
#include "string.h"
#include "task.h"
#include "smp_lock.h"
#include "heap.h"
#include "pmm.h"
#include "userspace.h"
#include "tls.h"
#include "audio.h"
#include "netdev.h"
#include "ip.h"
#include "vfs.h"
#include "tonkanal.h"   /* ton_aus_* laufen seit Dez 2026 ueber den Standardkanal des Programms (je Programm eigener Strom) */
#include "elf.h"
#include "uhr.h"
#include "bt_hfp.h"
#include "programme.h"
#include "bt_sco.h"
#include "anrufton.h"
#include "version.h"
/* ─── Verbindungsaufbau der Konferenz als Hintergrund-Task ─── */
static volatile int konf_lauf;          /* 0 frei, 1 laeuft, 2 fertig (Ergebnis nicht abgeholt) */
static volatile int konf_erg;
static uint8_t konf_fp[32], konf_pin[32];
static int konf_pruef;   /* 1 = Kette + Hostname pruefen (tls_verbinden), 0 = Fingerabdruck-Modus */
static int konf_modus;   /* 0 = TLS ab der ersten Zeile, 2 = nur TCP (STARTTLS-Vorlauf), 3 = vorhandene TCP-Verbindung auf TLS hochstufen */
static int konf_h;
static int konf_hat_pin; static uint32_t konf_ip; static uint16_t konf_port; static char konf_host[64];
static void konf_task_entry(void) {
    kernel_lock();
    int res = -1;
    struct netdev* dev = netdev_default();
    uint8_t ip[4] = { (uint8_t)konf_ip, (uint8_t)(konf_ip >> 8), (uint8_t)(konf_ip >> 16), (uint8_t)(konf_ip >> 24) };
    if (konf_modus == 3) {
        uint8_t fp[32]; memset(fp, 0, sizeof fp);
        int r = tls_hochstufen(konf_h, konf_host, konf_pruef, konf_hat_pin ? konf_pin : 0, fp);
        memcpy(konf_fp, fp, 32);
        res = (r == 0) ? konf_h : r;
    } else if (!dev || !ip_konfig_get()->konfiguriert) res = -3;
    else {
        if (!konf_ip) {
            extern int dns_aufloesen(struct netdev*, const char*, uint8_t[4]);
            if (!dns_aufloesen(dev, konf_host, ip)) res = -5;
        }
        if (res == -1) {
            uint8_t fp[32];
            memset(fp, 0, sizeof fp);
            if (konf_modus == 2) res = tls_klartext_verbinden(dev, ip, konf_port, 500);
            else if (konf_pruef) { res = tls_verbinden(dev, ip, konf_port, konf_host, 1000); if (res >= 0) tls_nb_setzen(res, 1); }
            else res = tls_verbinden_pin(dev, ip, konf_port, 500, konf_hat_pin ? konf_pin : 0, fp);
            memcpy(konf_fp, fp, 32);
        }
    }
    konf_erg = res;
    netdev_bg_task_setzen(-1);      /* loescht auch das Abbruch-Flag */
    konf_lauf = 2;
    kernel_unlock();
    task_exit();
}


/*
 * GUI-Syscall Handler
 *
 * Wird vom Haupt-Syscall-Dispatcher aufgerufen wenn
 * die Syscall-Nummer >= 100 ist.
 */

/* Event-Queue pro Task (einfacher Ring-Buffer) */
#define EVT_QUEUE_SIZE 32

struct evt_queue {
    struct user_event events[EVT_QUEUE_SIZE];
    int read_pos;
    int write_pos;
    int count;
};

static struct evt_queue task_events[TASK_MAX];

/* Event in die Queue einer Task pushen */
void gui_push_event(int task_id, struct user_event* evt) {
    if (task_id < 0 || task_id >= TASK_MAX) return;
    struct evt_queue* q = &task_events[task_id];

    if (q->count >= EVT_QUEUE_SIZE) return;  /* Queue voll */

    q->events[q->write_pos] = *evt;
    q->write_pos = (q->write_pos + 1) % EVT_QUEUE_SIZE;
    q->count++;
    task_wecken(q);   /* SMP-Phase 3: eine in SYS_EVT_WAIT schlafende Task sofort wecken */
}

/* Event aus der Queue lesen */
static int gui_pop_event(int task_id, struct user_event* evt) {
    if (task_id < 0 || task_id >= TASK_MAX) return 0;
    struct evt_queue* q = &task_events[task_id];

    if (q->count == 0) return 0;

    *evt = q->events[q->read_pos];
    q->read_pos = (q->read_pos + 1) % EVT_QUEUE_SIZE;
    q->count--;
    return 1;
}

/* Event-Queues initialisieren */
void gui_events_init(void) {
    memset(task_events, 0, sizeof(task_events));
}

/*
 * WM-Callback Bridge
 *
 * Der Window Manager ruft diese Callbacks auf wenn Events passieren.
 * Wir leiten sie in die Event-Queue der zuständigen Task weiter.
 *
 * Problem: Wir müssen wissen welche Task zu welchem Fenster gehört.
 * Lösung: Eine einfache Fenster→Task Zuordnungstabelle.
 */

#define MAX_WIN_MAP 32
static struct {
    int window_id;
    int task_id;
    int active;
    int rklick_aktiv;   /* siehe SYS_WIN_CAPTURE_RKLICK unten */
    int zeiger_form;    /* vom Programm gemeldete Zeigerform ueber seinem Fenster (SYS_WIN_ZEIGER), 0 = Pfeil */
    uint32_t* puffer;   /* Hintergrundpuffer der Zeichenflaeche (siehe unten), 0 = keiner */
    uint32_t  pw, ph;   /* Groesse des Puffers in Pixeln (= "Leinwand" des Programms) */
    void (*evt_cb)(int win, int type, int p1, int p2);   /* Windows-Schicht: Ereignisse roh abholen (statt Benutzer-Ereignisse) */
    void (*redraw_cb)(int win, int x, int y);            /* Windows-Schicht: Leinwand neu -> WM_PAINT */
    int       nativ;    /* 1 = Programm verwaltet seine Groesse selbst (win_nativ()): Puffer
                         * folgt der Fenstergroesse, keine Skalierung */
    uint32_t* skal;     /* skalierte Anzeige der Leinwand (Fenstergroesse), nur wenn Leinwand != Fenster */
    uint32_t  sw, sh;   /* Groesse von skal */
    int       skal_alt; /* 1 = Leinwand wurde veraendert, skal neu berechnen */
} win_task_map[MAX_WIN_MAP];

/* ───────── Menueleiste der .ELF-Programme ─────────
 * Jedes Programmfenster hat "Datei > Schliessen" und "? > Info". Ein Programm (bzw. userlib/leiste.h fuer seine
 * Werkzeugleiste) traegt eigene Befehle nach; ein Menuepunkt kommt beim Programm als Tastendruck an. */
#define UM_MAX     72
#define UM_SCHLIESSEN 9000
#define UM_INFO       9001
struct w95_menue_eintrag { char text[32]; int32_t taste, mod, art; };   /* art: 1 waehlbar, 2 Haken, 4 Trennlinie */
struct um_menue {
    struct wm_menubar bar;
    struct w95_menue_eintrag e[UM_MAX];
    int n, englisch;
    char text[UM_MAX][64];
};
static struct um_menue* um_slot[MAX_WIN_MAP];    /* einmal je Platz angelegt, dann wiederverwendet */

static void um_setze(struct wm_menu_item* it, const char* label, int id, int an, int haken) {
    it->label = label; it->id = id; it->enabled = (uint8_t)an; it->checked = (uint8_t)haken; it->sub_count = 0;
}
static int um_beginnt(const char* s, const char* p) { while (*p) if (*s++ != *p++) return 0; return 1; }
static void um_bauen(struct um_menue* u) {
    memset(&u->bar, 0, sizeof u->bar);
    u->englisch = sprache_englisch();
    struct wm_menu* datei = &u->bar.menus[0]; datei->title = "Datei";
    int nm = 1; struct wm_menu* bef = 0;
    int trenner = 0, nbef = 0;
    for (int i = 0; i < u->n; i++) {
        const struct w95_menue_eintrag* q = &u->e[i];
        if (q->art & 4) { trenner = 1; continue; }
        const char* t = tr(q->text);
        int p = 0; char* z = u->text[i];
        while (t[p] && p < 40) { z[p] = t[p]; p++; }
        char k = (char)q->taste;
        if (q->taste > 32 && q->taste < 127) {                  /* Kuerzel dahinter */
            const char* v = (q->mod & 1) ? (u->englisch ? "   Ctrl+" : "   Strg+") : "   ";
            while (*v && p < 60) z[p++] = *v++;
            z[p++] = (k >= 'a' && k <= 'z') ? (char)(k - 32) : k;
        }
        z[p] = 0;
        int in_datei = um_beginnt(q->text, "Oeffnen") || um_beginnt(q->text, "Speichern") || um_beginnt(q->text, "Neu") || um_beginnt(q->text, "Drucken");
        if (in_datei && datei->item_count < WM_MENU_MAX_ITEMS - 2) {
            um_setze(&datei->items[datei->item_count++], z, i + 1, q->art & 1, (q->art >> 1) & 1);
            continue;
        }
        if (!bef || bef->item_count >= WM_MENU_MAX_ITEMS - 1) {
            if (nm >= 3) continue;
            bef = &u->bar.menus[nm++]; bef->title = nbef++ ? "Weitere" : "Befehle"; trenner = 0;
        }
        if (trenner && bef->item_count) um_setze(&bef->items[bef->item_count++], "-", 0, 0, 0);
        trenner = 0;
        um_setze(&bef->items[bef->item_count++], z, i + 1, q->art & 1, (q->art >> 1) & 1);
    }
    if (datei->item_count) um_setze(&datei->items[datei->item_count++], "-", 0, 0, 0);
    um_setze(&datei->items[datei->item_count++], "Schliessen", UM_SCHLIESSEN, 1, 0);
    struct wm_menu* h = &u->bar.menus[nm++]; h->title = "?";
    um_setze(&h->items[h->item_count++], "Info", UM_INFO, 1, 0);
    u->bar.menu_count = nm;
}
static void user_window_event(int win_id, int event_type, int p1, int p2);
static void um_klick(int win_id, int item) {
    if (item == UM_SCHLIESSEN) { user_window_event(win_id, WM_EVENT_CLOSE, 0, 0); return; }
    if (item == UM_INFO) {
        static char titel[64];
        struct window* w = wm_get_window(win_id);
        if (!w) return;
        int i = 0; while (w->title[i] && i < 63) { titel[i] = w->title[i]; i++; } titel[i] = 0;
        programm_hinweis_open(titel, "Programm unter Win95OS.", "Version " WIN95OS_VERSION, 0);
        return;
    }
    for (int m = 0; m < MAX_WIN_MAP; m++) {
        if (!win_task_map[m].active || win_task_map[m].window_id != win_id) continue;
        struct um_menue* u = um_slot[m];
        if (u && item >= 1 && item <= u->n) user_window_event(win_id, WM_EVENT_KEY, u->e[item - 1].taste, u->e[item - 1].mod);
        return;
    }
}
/* Menueleiste anhaengen; das Fenster waechst um ihre Hoehe, die Zeichenflaeche bleibt wie verlangt */
static void um_anhaengen(int win_id) {
    for (int m = 0; m < MAX_WIN_MAP; m++) {
        if (!win_task_map[m].active || win_task_map[m].window_id != win_id) continue;
        if (!um_slot[m]) um_slot[m] = (struct um_menue*)kmalloc(sizeof(struct um_menue));
        struct window* w = wm_get_window(win_id);
        if (!um_slot[m] || !w) return;
        um_slot[m]->n = 0;
        um_bauen(um_slot[m]);
        wm_set_menubar(win_id, &um_slot[m]->bar, um_klick);
        w->height += WM_MENUBAR_H;
        int32_t frei = (int32_t)fb_get_height() - 28 - (int32_t)w->height;     /* nicht unter die Taskleiste */
        if (w->y > frei) w->y = frei > 0 ? frei : 0;
        wm_mark_dirty();
        return;
    }
}

static void register_window(int win_id, int task_id) {
    for (int i = 0; i < MAX_WIN_MAP; i++) {
        if (!win_task_map[i].active) {
            win_task_map[i].window_id = win_id;
            win_task_map[i].task_id = task_id;
            win_task_map[i].active = 1;
            win_task_map[i].rklick_aktiv = 0;
            win_task_map[i].zeiger_form = 0;
            win_task_map[i].puffer = 0;
            win_task_map[i].pw = win_task_map[i].ph = 0;
            win_task_map[i].nativ = 0; win_task_map[i].evt_cb = 0; win_task_map[i].redraw_cb = 0;
            win_task_map[i].skal = 0;
            win_task_map[i].sw = win_task_map[i].sh = 0;
            win_task_map[i].skal_alt = 1;
            return;
        }
    }
}

static void unregister_window(int win_id) {
    for (int i = 0; i < MAX_WIN_MAP; i++) {
        if (win_task_map[i].active && win_task_map[i].window_id == win_id) {
            if (win_task_map[i].puffer) {
                pmm_free_pages_range(win_task_map[i].puffer,
                    ((uint64_t)win_task_map[i].pw * win_task_map[i].ph * 4 + 4095) / 4096);
                win_task_map[i].puffer = 0;
            }
            if (win_task_map[i].skal) {
                pmm_free_pages_range(win_task_map[i].skal,
                    ((uint64_t)win_task_map[i].sw * win_task_map[i].sh * 4 + 4095) / 4096);
                win_task_map[i].skal = 0;
            }
            win_task_map[i].active = 0;
            return;
        }
    }
}

static int find_task_for_window(int win_id) {
    for (int i = 0; i < MAX_WIN_MAP; i++) {
        if (win_task_map[i].active && win_task_map[i].window_id == win_id) {
            return win_task_map[i].task_id;
        }
    }
    return -1;
}

static int find_win_map_index(int win_id);
int gui_ist_programmfenster(int win_id) { return find_win_map_index(win_id) >= 0; }
int gui_zeiger_form(int win_id) { int i = find_win_map_index(win_id); return i >= 0 ? win_task_map[i].zeiger_form : -1; }

static int find_win_map_index(int win_id) {
    for (int i = 0; i < MAX_WIN_MAP; i++) {
        if (win_task_map[i].active && win_task_map[i].window_id == win_id) {
            return i;
        }
    }
    return -1;
}

static void skal_zurueckrechnen(int win_id, int idx, int32_t* x, int32_t* y);

/* WM Event-Callback für User-Fenster */
static void user_window_event(int win_id, int event_type, int p1, int p2) {
    int task_id = find_task_for_window(win_id);
    if (task_id < 0) return;
    { int mi = find_win_map_index(win_id); if (mi >= 0 && win_task_map[mi].evt_cb) { win_task_map[mi].evt_cb(win_id, event_type, p1, p2); return; } }

    struct user_event evt;
    evt.window_id = win_id;
    evt.param1 = p1;
    evt.param2 = p2;

    /* Bei einem Klick sind p1/p2 fensterrelativ (siehe wm.c,
     * WM_HIT_CLIENT: "mx - windows[win_id].x") — aber gfx_*() zeichnet
     * client-relativ (ab der Ecke direkt unter Rahmen/Titelleiste).
     * Ohne diese Umrechnung stimmen Klick- und Zeichenkoordinaten in
     * jedem Userspace-Programm nicht ueberein — der exakt gleiche Bug,
     * der vorher schon in der Systemsteuerung (Kernel-seitig) und im
     * Login-Fenster gefunden wurde, hier aber fuer ALLE ELF-Programme
     * auf einmal behoben, statt in jedem einzeln. Gilt fuer Rechtsklick
     * genauso — wm.c liefert dort dieselbe fensterrelative Konvention
     * (siehe wm_rechtsklick(): "mx - w->x, my - w->y"). */
    if (event_type == WM_EVENT_CLICK || event_type == WM_EVENT_RKLICK ||
        event_type == WM_EVENT_MOVE) {
        int32_t ox, oy;
        wm_client_offset(win_id, &ox, &oy);
        evt.param1 = p1 - ox;
        evt.param2 = p2 - oy;
        int midx = find_win_map_index(win_id);
        if (midx >= 0) skal_zurueckrechnen(win_id, midx, &evt.param1, &evt.param2);
    }

    if (event_type == WM_EVENT_RKLICK) {
        /* Nur weiterreichen, wenn das Fenster das per
         * win_capture_rightclick() ausdruecklich angefordert hat —
         * sonst bliebe es beim heutigen Verhalten (Rechtsklick faellt
         * durch, System-Kontextmenue oeffnet sich), das bestehende
         * ELF-Programme (Rechner, widgettest, ...) weiterhin
         * erwarten und das sich durch diese Aenderung nicht aendern
         * soll. */
        int idx = find_win_map_index(win_id);
        if (idx < 0 || !win_task_map[idx].rklick_aktiv) return;

        /* Diesen Rechtsklick als "beansprucht" markieren — sonst
         * wuerde wm_rechtsklick() gleich danach zusaetzlich das
         * System-Kontextmenue (Minimieren/Schliessen) oeffnen, siehe
         * wm.h/wm.c. Synchron gesetzt: wir sind hier noch innerhalb
         * desselben Aufrufs, den wm_rechtsklick() gerade macht (der
         * eigentliche Event landet erst asynchron in der Queue). */
        wm_rklick_beanspruchen();
    }

    switch (event_type) {
        case WM_EVENT_CLOSE: evt.type = EVT_CLOSE; break;
        case WM_EVENT_CLICK: evt.type = EVT_CLICK; break;
        case WM_EVENT_RKLICK: evt.type = EVT_RKLICK; break;
        case WM_EVENT_MOVE:  evt.type = EVT_MOVE; break;
        case WM_EVENT_SCROLL: evt.type = EVT_SCROLL; break;
        case WM_EVENT_SEITE: evt.type = EVT_SEITE; break;     /* p1 = -1 Zurueck / +1 Vor */   /* p1 = Rasten (+ = unten), p2 = Modifier */
        case WM_EVENT_KEY:   evt.type = EVT_KEY; break;
        case WM_EVENT_FOCUS: evt.type = EVT_FOCUS; break;
        case WM_EVENT_UNFOCUS: evt.type = EVT_UNFOCUS; break;
        default: return;
    }

    gui_push_event(task_id, &evt);
}

/*
 * Hintergrundpuffer fuer Programmfenster
 *
 * Jedes Programmfenster hat einen eigenen Pixelpuffer fuer seine
 * Zeichenflaeche. Die gfx-Syscalls zeichnen NUR dort hinein; der
 * Fenstermanager kopiert den Puffer beim Zusammensetzen des Desktops
 * (user_window_paint) in der richtigen Z-Reihenfolge auf den Bildschirm.
 *
 * Frueher zeichneten Programme direkt in den Bildschirmpuffer: der
 * Fenstermanager loeschte beim Neuzeichnen zuerst die Flaeche, das
 * Programm fuellte sie erst Millisekunden spaeter wieder -> Flimmern; und
 * ein Programm im Hintergrund malte ueber Fenster, die vor ihm lagen.
 *
 * Grenzfall: reicht der Speicher nicht fuer den Puffer, zeichnet das
 * Programm wie frueher direkt (flimmert, laeuft aber).
 */
int g_gfx_puffer = 1;   /* Shell: gfxpuffer on|off */

static uint32_t* puffer_sicherstellen(int idx, uint32_t iw, uint32_t ih, int* neu) {
    *neu = 0;
    if (!g_gfx_puffer) return 0;
    if (win_task_map[idx].puffer && win_task_map[idx].pw == iw &&
        win_task_map[idx].ph == ih)
        return win_task_map[idx].puffer;
    /* Normale Programme behalten ihre Leinwand (Groesse beim ersten Zeichnen);
     * der Fenstermanager skaliert sie auf das Fenster (user_window_paint). */
    if (win_task_map[idx].puffer && !win_task_map[idx].nativ)
        return win_task_map[idx].puffer;

    /* Aus der PMM, aber erst ab 16 MB: Programme ueberdecken in ihrem
     * Adressraum Teile der Identitaetsabbildung (0x400000-0x5FFFFF),
     * Seiten dort waeren im Kernel waehrend eines Syscalls nicht
     * erreichbar -> Seitenfehler. Eigene Seiten statt Heap: kein
     * Heap-Verbrauch/Fragmentierung durch grosse Puffer. */
    uint64_t bytes = (uint64_t)iw * ih * 4;
    uint32_t* p = (uint32_t*)pmm_alloc_pages_ab((bytes + 4095) / 4096, 0x1000000ULL);
    if (!p) return 0;

    if (win_task_map[idx].puffer)
        pmm_free_pages_range(win_task_map[idx].puffer,
            ((uint64_t)win_task_map[idx].pw * win_task_map[idx].ph * 4 + 4095) / 4096);
    win_task_map[idx].puffer = p;
    win_task_map[idx].pw = iw;
    win_task_map[idx].ph = ih;
    win_task_map[idx].skal_alt = 1;

    /* Weisse Flaeche wie der Fenstermanager sie bisher zeichnete */
    if (fb_ziel_umleiten(p, iw, ih)) {
        fb_fill_rect(0, 0, iw, ih, COLOR_WHITE);
        fb_ziel_zuruecksetzen();
    }
    *neu = 1;
    return p;
}

/* Einmal pro Sekunde (Hauptschleife): jedem Programmfenster ein REDRAW
 * schicken. Frueher kam es bei jedem Neuzeichnen des Desktops; Programme
 * mit Anzeigen, die sich von selbst aendern (Zeit bei Minesweeper/
 * Solitaire), haengen daran. */
void gui_sekundentakt(void) {
    for (int i = 0; i < MAX_WIN_MAP; i++) {
        if (!win_task_map[i].active || win_task_map[i].redraw_cb) continue;
        struct window* w = wm_get_window(win_task_map[i].window_id);
        if (!w || (w->flags & WF_MINIMIZED)) continue;
        struct user_event e;
        e.type = EVT_REDRAW; e.window_id = (uint32_t)win_task_map[i].window_id;
        e.param1 = 0; e.param2 = 0;
        gui_push_event(win_task_map[i].task_id, &e);
    }
}

static void gfx_zeichnen_vermerken(int win_id);
/* ─── Windows-Schicht (windows_gui.c): eigene Fenster ohne Benutzer-Ereigniswarteschlange ─── */
static void user_window_paint(int win_id, uint32_t x, uint32_t y, uint32_t w, uint32_t h);
static void user_window_event(int win_id, int event_type, int p1, int p2);
int gui_w_fenster(const char* titel, int x, int y, int w, int h, int task_id,
                  void (*ev)(int, int, int, int), void (*redraw)(int, int, int)) {
    int win_id = wm_create_window(titel, x, y, (uint32_t)w, (uint32_t)h, 0);
    if (win_id < 0) return -1;
    register_window(win_id, task_id);
    int i = find_win_map_index(win_id);
    if (i >= 0) { win_task_map[i].nativ = 1; win_task_map[i].evt_cb = ev; win_task_map[i].redraw_cb = redraw; }
    wm_set_event_callback(win_id, user_window_event);
    wm_set_paint_callback(win_id, user_window_paint);
    return win_id;
}
/* Leinwand des Fensters (Pixelformat wie der Bildschirm), in Zeichenflaechen-Groesse; 0 = keine */
uint32_t* gui_w_puffer(int win_id, uint32_t* pw, uint32_t* ph) {
    int idx = find_win_map_index(win_id); if (idx < 0) return 0;
    int32_t cx, cy; uint32_t cw, ch; wm_get_client_rect(win_id, &cx, &cy, &cw, &ch);
    if (cw <= 4 || ch <= 4) return 0;
    int neu; uint32_t* p = puffer_sicherstellen(idx, cw - 4, ch - 4, &neu);
    if (!p) return 0;
    *pw = win_task_map[idx].pw; *ph = win_task_map[idx].ph; return p;
}
void gui_w_fertig(int win_id) {
    int idx = find_win_map_index(win_id); if (idx < 0) return;
    win_task_map[idx].skal_alt = 1;
    int32_t cx = 0, cy = 0; uint32_t cw = 0, ch = 0; wm_get_client_rect(win_id, &cx, &cy, &cw, &ch);
    if (cw == 0 || ch == 0) wm_mark_dirty(); else wm_mark_dirty_rect(cx - 3, cy - 3, (int32_t)cw + 6, (int32_t)ch + 6);
    gfx_zeichnen_vermerken(win_id);
}
void gui_w_weg(int win_id) { unregister_window(win_id); wm_destroy_window(win_id); }

/* Vom Fenstermanager aufgerufen, wenn ein Fenster zerstoert wird
 * (auch von aussen, z.B. Task beendet) -> Puffer freigeben. */
void gui_fenster_zerstoert(int win_id) {
    unregister_window(win_id);
}

/* ─── Skalierung der Leinwand aufs Fenster ──────────────────────────────
 * Die Leinwand (pw x ph) wird mit erhaltenem Seitenverhaeltnis in die
 * Zeichenflaeche des Fensters (iw x ih) eingepasst und zentriert; der Rest
 * bekommt die Farbe der linken oberen Leinwandecke (bei Programmen mit
 * einheitlichem Hintergrund fallen die Raender dadurch nicht auf).
 * Ganzzahlige Vergroesserung: Pixel verdoppeln (scharf); sonst bilinear. */
static void skal_rechteck(uint32_t iw, uint32_t ih, uint32_t pw, uint32_t ph,
                          uint32_t* dx, uint32_t* dy, uint32_t* dw, uint32_t* dh) {
    uint64_t a = (uint64_t)iw * ph, b = (uint64_t)ih * pw;
    if (a <= b) { *dw = iw; *dh = (uint32_t)((uint64_t)ph * iw / pw); }
    else        { *dh = ih; *dw = (uint32_t)((uint64_t)pw * ih / ph); }
    if (*dw < 1) *dw = 1;
    if (*dh < 1) *dh = 1;
    *dx = (iw - *dw) / 2;
    *dy = (ih - *dh) / 2;
}

static inline uint32_t skal_mix(uint32_t a, uint32_t b, uint32_t t) {   /* t = 0..255 */
    uint32_t u = 256 - t;
    uint32_t rb = ((((a & 0x00FF00FFu) * u) + ((b & 0x00FF00FFu) * t)) >> 8) & 0x00FF00FFu;
    uint32_t g  = ((((a & 0x0000FF00u) * u) + ((b & 0x0000FF00u) * t)) >> 8) & 0x0000FF00u;
    return rb | g;
}

#define SKAL_MAX_B 4096
static uint16_t skal_xi[SKAL_MAX_B];
static uint8_t  skal_xf[SKAL_MAX_B];

static void skal_rendern(uint32_t* dst, uint32_t iw, uint32_t ih,
                         const uint32_t* src, uint32_t pw, uint32_t ph) {
    uint32_t dx, dy, dw, dh;
    skal_rechteck(iw, ih, pw, ph, &dx, &dy, &dw, &dh);
    uint32_t bg = src[0];
    for (uint32_t i = 0; i < iw * ih; i++) dst[i] = bg;
    if (dw > SKAL_MAX_B || pw > 65535) return;

    int ganz = (dw % pw == 0) && (dh % ph == 0);
    if (ganz) {
        uint32_t kx = dw / pw, ky = dh / ph;
        for (uint32_t y = 0; y < dh; y++) {
            const uint32_t* s = src + (size_t)(y / ky) * pw;
            uint32_t* d = dst + (size_t)(dy + y) * iw + dx;
            for (uint32_t x = 0; x < dw; x++) d[x] = s[x / kx];
        }
        return;
    }
    for (uint32_t x = 0; x < dw; x++) {
        uint64_t u = dw > 1 ? ((uint64_t)x * (pw - 1) << 16) / (dw - 1) : 0;
        uint32_t x0 = (uint32_t)(u >> 16);
        if (x0 > pw - 1) x0 = pw - 1;
        skal_xi[x] = (uint16_t)x0;
        skal_xf[x] = (uint8_t)((u >> 8) & 0xFF);
    }
    for (uint32_t y = 0; y < dh; y++) {
        uint64_t v = dh > 1 ? ((uint64_t)y * (ph - 1) << 16) / (dh - 1) : 0;
        uint32_t y0 = (uint32_t)(v >> 16), fy = (uint32_t)((v >> 8) & 0xFF);
        if (y0 > ph - 1) y0 = ph - 1;
        uint32_t y1 = y0 + 1 < ph ? y0 + 1 : y0;
        const uint32_t* r0 = src + (size_t)y0 * pw;
        const uint32_t* r1 = src + (size_t)y1 * pw;
        uint32_t* d = dst + (size_t)(dy + y) * iw + dx;
        for (uint32_t x = 0; x < dw; x++) {
            uint32_t x0 = skal_xi[x], x1 = x0 + 1 < pw ? x0 + 1 : x0, fx = skal_xf[x];
            uint32_t top = skal_mix(r0[x0], r0[x1], fx);
            uint32_t bot = skal_mix(r1[x0], r1[x1], fx);
            d[x] = skal_mix(top, bot, fy);
        }
    }
}

/* Position in der Zeichenflaeche (Fensteransicht) -> Leinwandkoordinate */
static void skal_zurueckrechnen(int win_id, int idx, int32_t* x, int32_t* y) {
    if (win_task_map[idx].nativ || !win_task_map[idx].puffer) return;
    int32_t cx, cy; uint32_t cw, ch;
    wm_get_client_rect(win_id, &cx, &cy, &cw, &ch);
    if (cw <= 4 || ch <= 4) return;
    uint32_t iw = cw - 4, ih = ch - 4, pw = win_task_map[idx].pw, ph = win_task_map[idx].ph;
    if (iw == pw && ih == ph) return;
    uint32_t dx, dy, dw, dh;
    skal_rechteck(iw, ih, pw, ph, &dx, &dy, &dw, &dh);
    *x = (int32_t)(((int64_t)(*x - (int32_t)dx) * (int64_t)pw) / (int64_t)dw);
    *y = (int32_t)(((int64_t)(*y - (int32_t)dy) * (int64_t)ph) / (int64_t)dh);
}

/* WM Paint-Callback — kopiert den Puffer an seinen Platz (bei Groessenunterschied
 * skaliert). Nur wenn die Leinwand neu entsteht (oder bei nativen Programmen die
 * Fenstergroesse sich aendert) bekommt das Programm ein REDRAW. */
static void user_window_paint(int win_id, uint32_t x, uint32_t y,
                               uint32_t w, uint32_t h) {
    int idx = find_win_map_index(win_id);
    if (idx < 0) return;
    int task_id = win_task_map[idx].task_id;

    int neu = 0;
    uint32_t* p = (w > 0 && h > 0) ? puffer_sicherstellen(idx, w, h, &neu) : 0;
    if (p) {
        uint32_t pw = win_task_map[idx].pw, ph = win_task_map[idx].ph;
        if (pw == w && ph == h) {
            fb_puffer_kopieren((int32_t)x, (int32_t)y, p, w, h);
        } else {
            if (!win_task_map[idx].skal || win_task_map[idx].sw != w || win_task_map[idx].sh != h) {
                uint32_t* alt = win_task_map[idx].skal;
                uint64_t ba = (uint64_t)win_task_map[idx].sw * win_task_map[idx].sh * 4;
                uint32_t* q = (uint32_t*)pmm_alloc_pages_ab(((uint64_t)w * h * 4 + 4095) / 4096, 0x1000000ULL);
                if (q) {
                    if (alt) pmm_free_pages_range(alt, (ba + 4095) / 4096);
                    win_task_map[idx].skal = q;
                    win_task_map[idx].sw = w; win_task_map[idx].sh = h;
                    win_task_map[idx].skal_alt = 1;
                }
            }
            if (win_task_map[idx].skal && win_task_map[idx].sw == w && win_task_map[idx].sh == h) {
                if (win_task_map[idx].skal_alt) {
                    skal_rendern(win_task_map[idx].skal, w, h, p, pw, ph);
                    win_task_map[idx].skal_alt = 0;
                }
                fb_puffer_kopieren((int32_t)x, (int32_t)y, win_task_map[idx].skal, w, h);
            } else {
                /* kein Speicher fuer die Skalierung: unskaliert, am Rand abgeschnitten */
                for (uint32_t r = 0; r < h && r < ph; r++)
                    fb_puffer_kopieren((int32_t)x, (int32_t)y + (int32_t)r, p + (size_t)r * pw,
                                       w < pw ? w : pw, 1);
            }
        }
    } else {
        /* Kein Puffer moeglich: altes Verhalten (Programm zeichnet direkt) */
        neu = 1;
    }

    if (neu && win_task_map[idx].redraw_cb) { win_task_map[idx].redraw_cb(win_id, (int)w, (int)h); neu = 0; }
    if (neu) {
        struct user_event evt;
        evt.type = EVT_REDRAW;
        evt.window_id = win_id;
        evt.param1 = (int32_t)x;
        evt.param2 = (int32_t)y;
        gui_push_event(task_id, &evt);
    }
}

static void gfx_zeichnen_vermerken(int win_id);

/* Zeichenziel eines gfx-Syscalls: entweder der Hintergrundpuffer des
 * Fensters (Ursprung 0/0, Groesse des Puffers) oder — Notfall — der
 * Bildschirm selbst (Ursprung = Zeichenflaeche, Groesse = Client). */
struct gfx_ziel {
    int      umgeleitet;
    unsigned long flags;
    uint32_t ox, oy;     /* Ursprung der Programmkoordinaten im Ziel */
    uint32_t cw, ch;     /* Groesse des beschreibbaren Bereichs */
    int      idx;        /* Eintrag in win_task_map, -1 = keiner */
    int      win_id;
};

static void gfx_beginn(int win_id, struct gfx_ziel* z) {
    int32_t cx = 0, cy = 0;
    uint32_t cw = 0, ch = 0;
    wm_get_client_rect(win_id, &cx, &cy, &cw, &ch);
    uint32_t iw = cw > 4 ? cw - 4 : 0;
    uint32_t ih = ch > 4 ? ch - 4 : 0;

    z->umgeleitet = 0;
    z->ox = (uint32_t)(cx + 2); z->oy = (uint32_t)(cy + 2);
    z->cw = cw; z->ch = ch;

    int idx = find_win_map_index(win_id);
    z->idx = idx;
    z->win_id = win_id;
    if (idx >= 0 && iw > 0 && ih > 0) {
        int neu;
        uint32_t* p = puffer_sicherstellen(idx, iw, ih, &neu);
        if (p) {
            /* Die Leinwand kann (nicht-natives Programm) von der Fenstergroesse abweichen */
            iw = win_task_map[idx].pw; ih = win_task_map[idx].ph;
            __asm__ volatile("pushfq; pop %0; cli" : "=r"(z->flags) : : "memory");
            if (fb_ziel_umleiten(p, iw, ih)) {
                z->umgeleitet = 1;
                z->ox = 0; z->oy = 0; z->cw = iw; z->ch = ih;
            } else {
                __asm__ volatile("push %0; popfq" : : "r"(z->flags) : "memory", "cc");
            }
        }
    }
    if (!z->umgeleitet) gfx_zeichnen_vermerken(win_id);
}

static void gfx_ende(struct gfx_ziel* z) {
    if (z->umgeleitet) {
        fb_ziel_zuruecksetzen();
        __asm__ volatile("push %0; popfq" : : "r"(z->flags) : "memory", "cc");
        if (z->idx >= 0) win_task_map[z->idx].skal_alt = 1;
        {   /* nur die Flaeche dieses Fensters neu zusammensetzen */
            int32_t cx = 0, cy = 0; uint32_t cw = 0, ch = 0;
            wm_get_client_rect(z->win_id, &cx, &cy, &cw, &ch);
            if (cw == 0 || ch == 0) wm_mark_dirty();
            else wm_mark_dirty_rect(cx - 3, cy - 3, (int32_t)cw + 6, (int32_t)ch + 6);
        }
    }
}

/* Text zeichnen (Koordinaten relativ zur Zeichenflaeche) */
static void draw_text_in_window(struct gfx_ziel* z, int32_t rel_x, int32_t rel_y,
                                 const char* text, uint32_t color) {
    text = tr(text);
    int32_t abs_x = (int32_t)z->ox + rel_x;
    int32_t abs_y = (int32_t)z->oy + rel_y;

    {
        int rest = ((int32_t)(z->ox + z->cw) - abs_x) / FONT_WIDTH;
        if (rest > 0) font_text_fb(abs_x, abs_y, text, color, -1, 0, rest);
    }
}

/*
 * Anzeige-Nachlauf fuer Benutzerprogramme.
 *
 * Die Zeichen-Syscalls schreiben in den Hintergrundpuffer (framebuffer.c).
 * Auf den Bildschirm kommt der aber nur ueber fb_present()/
 * fb_present_rect() — und die Hauptschleife ruft die nur, wenn das
 * Fenstersystem "schmutzig" ist oder sich die Maus bewegt hat. Zeichnet
 * ein Programm NACH dem letzten Praesentieren (und das tut es immer: es
 * bekommt seine Rechenzeit erst in task_yield() am Ende der Schleife),
 * blieb sein Fensterinhalt unsichtbar, bis zufaellig etwas anderes den
 * Bereich praesentierte: ein leeres weisses Fenster bzw. "Task laeuft,
 * aber kein Fenster". Deshalb merken wir uns hier, welche Zeilen ein
 * Programm beschrieben hat; die Hauptschleife praesentiert sie danach
 * (gui_zeichnen_offen()).
 */
static uint32_t gfx_offen_y0 = 0xFFFFFFFFu;
static uint32_t gfx_offen_y1 = 0;

static void gfx_zeichnen_vermerken(int win_id) {
    int32_t cx, cy;
    uint32_t cw, ch;
    wm_get_client_rect(win_id, &cx, &cy, &cw, &ch);
    int32_t y0 = cy - 2; if (y0 < 0) y0 = 0;
    uint32_t y1 = (uint32_t)(cy + 2) + ch + 2;
    if ((uint32_t)y0 < gfx_offen_y0) gfx_offen_y0 = (uint32_t)y0;
    if (y1 > gfx_offen_y1) gfx_offen_y1 = y1;
}

int gui_zeichnen_offen(uint32_t* y, uint32_t* h) {
    if (gfx_offen_y0 == 0xFFFFFFFFu) return 0;
    *y = gfx_offen_y0;
    *h = gfx_offen_y1 > gfx_offen_y0 ? gfx_offen_y1 - gfx_offen_y0 : 0;
    gfx_offen_y0 = 0xFFFFFFFFu;
    gfx_offen_y1 = 0;
    return *h != 0;
}

/* Ein Zeichenbefehl im Zielpuffer (Einzel-Syscalls und Batch benutzen ihn).
 * Koordinaten relativ zur Zeichenflaeche; alles wird an ihr abgeschnitten. */
static void gfx_op(struct gfx_ziel* z, uint32_t op, int32_t a, int32_t b,
                   int32_t c, int32_t d, uint32_t farbe, const char* text) {
    switch (op) {
        case SYS_GFX_FILL_RECT:
            if (a < 0) { c += a; a = 0; }
            if (b < 0) { d += b; b = 0; }
            if (c <= 0 || d <= 0) return;
            fb_fill_rect(z->ox + (uint32_t)a, z->oy + (uint32_t)b, (uint32_t)c, (uint32_t)d, farbe);
            break;
        case SYS_GFX_ALPHA_RECT:
            if (a < 0) { c += a; a = 0; }
            if (b < 0) { d += b; b = 0; }
            if (c <= 0 || d <= 0) return;
            fb_fill_rect_alpha(z->ox + (uint32_t)a, z->oy + (uint32_t)b, (uint32_t)c, (uint32_t)d, farbe & 0x00FFFFFFu, farbe >> 24);
            break;
        case SYS_GFX_DRAW_RECT:
            if (a < 0 || b < 0 || c <= 0 || d <= 0) return;
            fb_draw_rect(z->ox + (uint32_t)a, z->oy + (uint32_t)b, (uint32_t)c, (uint32_t)d, farbe);
            break;
        case SYS_GFX_DRAW_BEVEL:
            if (a < 0 || b < 0 || c <= 0 || d <= 0) return;
            if (farbe) fb_draw_bevel_raised(z->ox + (uint32_t)a, z->oy + (uint32_t)b, (uint32_t)c, (uint32_t)d);
            else       fb_draw_bevel_sunken(z->ox + (uint32_t)a, z->oy + (uint32_t)b, (uint32_t)c, (uint32_t)d);
            break;
        case SYS_GFX_PUT_PIXEL:
            if (a >= 0 && b >= 0 && (uint32_t)a < z->cw && (uint32_t)b < z->ch)
                fb_put_pixel(z->ox + (uint32_t)a, z->oy + (uint32_t)b, farbe);
            break;
        case SYS_GFX_DRAW_TEXT:
            if (text) draw_text_in_window(z, a, b, text, farbe);
            break;
        case SYS_GFX_DRAW_LINE:
            if (b == d) {
                int32_t l = a < c ? a : c, n = (a < c ? c - a : a - c) + 1;
                if (l < 0) { n += l; l = 0; }
                if (b < 0 || n <= 0) return;
                fb_draw_hline(z->ox + (uint32_t)l, z->oy + (uint32_t)b, (uint32_t)n, farbe);
            } else if (a == c) {
                int32_t o = b < d ? b : d, n = (b < d ? d - b : b - d) + 1;
                if (o < 0) { n += o; o = 0; }
                if (a < 0 || n <= 0) return;
                fb_draw_vline(z->ox + (uint32_t)a, z->oy + (uint32_t)o, (uint32_t)n, farbe);
            } else {
                /* Diagonale: Bresenham, Pixel einzeln an der Zeichenflaeche abgeschnitten */
                int32_t dx = c > a ? c - a : a - c, dy = d > b ? d - b : b - d;
                int32_t sx = a < c ? 1 : -1, sy = b < d ? 1 : -1;
                int32_t err = dx - dy;
                for (int guard = 0; guard < 8192; guard++) {
                    if (a >= 0 && b >= 0 && (uint32_t)a < z->cw && (uint32_t)b < z->ch)
                        fb_put_pixel(z->ox + (uint32_t)a, z->oy + (uint32_t)b, farbe);
                    if (a == c && b == d) break;
                    int32_t e2 = 2 * err;
                    if (e2 > -dy) { err -= dy; a += sx; }
                    if (e2 < dx)  { err += dx; b += sy; }
                }
            }
            break;
    }
}

/*
 * ═══════════════════════════════════════════
 * GUI Syscall Dispatcher
 * ═══════════════════════════════════════════
 */

uint64_t syscall_gui_handler(uint64_t num, uint64_t arg1, uint64_t arg2,
                              uint64_t arg3, uint64_t arg4, uint64_t arg5) {
    int current = task_current_id();
    /* Rechte installierter Programme: Mikrofon, Kamera, Netzwerk (portable Programme sind nicht eingeschraenkt) */
    {
        unsigned need = 0; int info = 0;      /* info = Abfrage, die bei fehlendem Recht "nicht vorhanden" (0) meldet */
        switch (num) {
            case SYS_AUF_INFO: info = 1; /* fall through */
            case SYS_AUF_OEFFNEN: case SYS_AUF_LESEN: case SYS_AUF_SCHLIESSEN:
            case SYS_KAM_TON_INFO: case SYS_KAM_TON_OEFFNEN: case SYS_KAM_TON_LESEN: case SYS_KAM_TON_SCHLIESSEN:
                need = PKG_R_MIKRO; if (num == SYS_KAM_TON_INFO) info = 1; break;
            case SYS_KAM_INFO: info = 1; /* fall through */
            case SYS_KAM_MODUS: case SYS_KAM_OEFFNEN: case SYS_KAM_BILD: case SYS_KAM_SCHLIESSEN:
                need = PKG_R_KAMERA; break;
            case SYS_KAMERA:
                need = arg1 == 5 ? PKG_R_MIKRO : PKG_R_KAMERA; if (arg1 == 0) info = 1; break;
            case SYS_NETZ_AUFLOESEN: info = 1; /* fall through */
            case SYS_NETZ_VERBINDEN: case SYS_NETZ_STATUS: case SYS_NETZ_SENDEN: case SYS_NETZ_LESEN: case SYS_NETZ_SCHLIESSEN:
            case SYS_OAUTH_START: case SYS_OAUTH_ERGEBNIS: case SYS_OAUTH_ENDE:
            case SYS_NETZ_VERBINDEN_PRUEF: case SYS_NETZ_FEHLER: case SYS_NETZ_KLARTEXT: case SYS_NETZ_HOCHSTUFEN:
            case SYS_SPIELNETZ:
                need = PKG_R_NETZ; break;
            default: break;
        }
        if (need && !elf_recht_hat(current, need)) return info && num != SYS_KAMERA ? 0 : (uint64_t)-1;
    }
    switch (num) {

        case SYS_WIN_CREATE: {
            const char* title = (const char*)arg1;
            int32_t x = (int32_t)arg2;
            int32_t y = (int32_t)arg3;
            uint32_t w = (uint32_t)arg4;
            uint32_t h = (uint32_t)arg5;

            if (!string_gueltig(title, 256)) return (uint64_t)-1;

            int win_id = wm_create_window(title, x, y, w, h, 0);
            if (win_id >= 0) {
                register_window(win_id, current);
                wm_set_event_callback(win_id, user_window_event);
                wm_set_paint_callback(win_id, user_window_paint);
                um_anhaengen(win_id);
                /* Erstes REDRAW: seit es Hintergrundpuffer gibt, schickt der
                 * Fenstermanager nicht mehr bei jedem Neuzeichnen eins. */
                struct user_event e0;
                e0.type = EVT_REDRAW; e0.window_id = (uint32_t)win_id;
                e0.param1 = 0; e0.param2 = 0;
                gui_push_event(current, &e0);
            }
            return (uint64_t)win_id;
        }

        case SYS_WIN_MENU: {
            int win_id = (int)arg1, n = (int)arg3;
            int idx = find_win_map_index(win_id);
            if (idx < 0 || win_task_map[idx].task_id != current || !um_slot[idx] || n < 0 || n > UM_MAX) return (uint64_t)-1;
            const struct w95_menue_eintrag* q = (const struct w95_menue_eintrag*)arg2;
            if (n && !puffer_gueltig((void*)q, (uint64_t)n * sizeof *q, 0)) return (uint64_t)-1;
            struct um_menue* u = um_slot[idx];
            for (int i = 0; i < n; i++) { u->e[i] = q[i]; u->e[i].text[31] = 0; }
            u->n = n;
            um_bauen(u);
            wm_mark_dirty();
            return 0;
        }

        case SYS_WIN_ZUSTAND: {
            int win_id = (int)arg1;
            int idx = find_win_map_index(win_id);
            struct window* win = wm_get_window(win_id);
            if (idx < 0 || win_task_map[idx].task_id != current || !win) return (uint64_t)-1;
            if (!arg2) wm_minimize_window(win_id);
            else { win->flags &= ~WF_MINIMIZED; wm_focus_window(win_id); }   /* maximierte Fenster bleiben maximiert */
            wm_mark_dirty();
            return 0;
        }

        case SYS_SPIEL_EINGABE: {
            int win_id = (int)arg1;
            int idx = find_win_map_index(win_id);
            if (idx < 0 || win_task_map[idx].task_id != current || !wm_get_window(win_id)) return (uint64_t)-1;
            if (!puffer_gueltig((void*)arg3, sizeof(struct spiel_eingabe), 1)) return (uint64_t)-1;
            spiel_eingabe_holen(win_id, arg2 != 0, (struct spiel_eingabe*)arg3);
            return 0;
        }

        case SYS_SPIELNETZ: {
            int op = (int)arg1;
            if (op == SPN_SENDEN || op == SPN_LESEN) {
                if (arg4 == 0 || arg4 > 16384 || !puffer_gueltig((void*)arg3, arg4, op == SPN_LESEN)) return (uint64_t)-1;
            } else if (op == SPN_EIGENE_IP) {
                if (!puffer_gueltig((void*)arg3, 4, 1)) return (uint64_t)-1;
            }
            return (uint64_t)(int64_t)spielnetz_aufruf(current, op, (int)arg2, (void*)arg3, (int)arg4);
        }

        case SYS_ZEIT_UTC: {
            uint32_t unix_s = 0; int versatz = 0;
            zeit_jetzt_utc(&unix_s, &versatz);
            return (uint64_t)unix_s | ((uint64_t)(uint32_t)(versatz + 1440) << 32);
        }

        case SYS_WIN_DESTROY: {
            int win_id = (int)arg1;
            unregister_window(win_id);
            wm_destroy_window(win_id);
            return 0;
        }

        case SYS_WIN_SET_TITLE: {
            int win_id = (int)arg1;
            const char* title = (const char*)arg2;
            if (!string_gueltig(title, 256)) return (uint64_t)-1;
            struct window* win = wm_get_window(win_id);
            if (win) {
                int len = 0;
                while (title[len] && len < 63) {
                    win->title[len] = title[len];
                    len++;
                }
                win->title[len] = 0;
            }
            return 0;
        }

        case SYS_WIN_CAPTURE_RKLICK: {
            int win_id = (int)arg1;
            int idx = find_win_map_index(win_id);
            if (idx >= 0) win_task_map[idx].rklick_aktiv = 1;
            return 0;
        }

        case SYS_WIN_ZEIGER: {
            int idx = find_win_map_index((int)arg1);
            if (idx >= 0 && arg2 < 32) win_task_map[idx].zeiger_form = (int)arg2;
            return 0;
        }

        case SYS_WIN_NATIV: {
            /* Programm passt sich der Fenstergroesse selbst an: keine Skalierung mehr. */
            int idx = find_win_map_index((int)arg1);
            if (idx >= 0) win_task_map[idx].nativ = 1;
            return 0;
        }

        case SYS_WIN_GROESSE: {
            /* Zeichenflaeche des Fensters: Breite<<32 | Hoehe (0 = unbekannt) */
            int32_t cx, cy; uint32_t cw, ch;
            if (find_win_map_index((int)arg1) < 0) return 0;
            wm_get_client_rect((int)arg1, &cx, &cy, &cw, &ch);
            if (cw <= 4 || ch <= 4) return 0;
            return ((uint64_t)(cw - 4) << 32) | (uint64_t)(ch - 4);
        }

        case SYS_GFX_FILL_RECT:
        case SYS_GFX_DRAW_RECT:
        case SYS_GFX_DRAW_BEVEL: {
            int win_id = (int)arg1;
            /* gepackt: x|y in arg2, w|h in arg3, Farbe (bzw. "erhaben") in arg4 */
            struct gfx_ziel z; gfx_beginn(win_id, &z);
            gfx_op(&z, (uint32_t)num, (int32_t)(arg2 >> 32), (int32_t)(arg2 & 0xFFFFFFFF),
                   (int32_t)(arg3 >> 32), (int32_t)(arg3 & 0xFFFFFFFF), (uint32_t)arg4, 0);
            gfx_ende(&z);
            return 0;
        }

        case SYS_GFX_DRAW_TEXT: {
            int win_id = (int)arg1;
            const char* text = (const char*)arg3;
            if (!string_gueltig(text, 4096)) return (uint64_t)-1;   /* Text kann laenger als ein Titel sein */
            struct gfx_ziel z; gfx_beginn(win_id, &z);
            gfx_op(&z, SYS_GFX_DRAW_TEXT, (int32_t)(arg2 >> 32), (int32_t)(arg2 & 0xFFFFFFFF),
                   0, 0, (uint32_t)arg4, text);
            gfx_ende(&z);
            return 0;
        }

        case SYS_GFX_PUT_PIXEL: {
            int win_id = (int)arg1;
            struct gfx_ziel z; gfx_beginn(win_id, &z);
            gfx_op(&z, SYS_GFX_PUT_PIXEL, (int32_t)(arg2 >> 32), (int32_t)(arg2 & 0xFFFFFFFF),
                   0, 0, (uint32_t)arg3, 0);
            gfx_ende(&z);
            return 0;
        }

        case SYS_GFX_DRAW_LINE: {
            int win_id = (int)arg1;
            struct gfx_ziel z; gfx_beginn(win_id, &z);
            gfx_op(&z, SYS_GFX_DRAW_LINE, (int32_t)(arg2 >> 32), (int32_t)(arg2 & 0xFFFFFFFF),
                   (int32_t)(arg3 >> 32), (int32_t)(arg3 & 0xFFFFFFFF), (uint32_t)arg4, 0);
            gfx_ende(&z);
            return 0;
        }

        case SYS_GFX_BATCH: {
            /* Viele Zeichenbefehle in EINEM Syscall (w95lib sammelt sie).
             * Warum: jeder Einzel-Syscall wartet auf die Kernel-Sperre,
             * die der Hauptkern fuer einen kompletten Neuaufbau des
             * Bildschirms haelt -> ein Spiel-Frame mit 100 Befehlen
             * dauerte Sekunden. Format: siehe struct gfx_rec. */
            int win_id = (int)arg1;
            const uint8_t* buf = (const uint8_t*)arg2;
            uint64_t len = arg3;
            if (len > 65536 || !puffer_gueltig(buf, len, 0)) return (uint64_t)-1;
            struct gfx_ziel z; gfx_beginn(win_id, &z);
            uint64_t pos = 0;
            while (pos + sizeof(struct gfx_rec) <= len) {
                const struct gfx_rec* r = (const struct gfx_rec*)(buf + pos);
                uint64_t tl = r->textlen;
                uint64_t gesamt = sizeof(struct gfx_rec) + ((tl + 3) & ~3ULL);
                if (pos + gesamt > len) break;
                char text[260];
                const char* tp = 0;
                if (r->op == SYS_GFX_DRAW_TEXT) {
                    if (tl > 255) tl = 255;
                    for (uint64_t i = 0; i < tl; i++) text[i] = (char)buf[pos + sizeof(struct gfx_rec) + i];
                    text[tl] = 0;
                    tp = text;
                }
                gfx_op(&z, r->op, r->a, r->b, r->c, r->d, r->farbe, tp);
                pos += gesamt;
            }
            gfx_ende(&z);
            return 0;
        }

        case SYS_GFX_BLIT: {
            /* Fertig berechnetes Bild (w*h Pixel, 0x00RRGGBB) in einem Rutsch
             * ins Fenster — fuer Software-Renderer (CAD). */
            int win_id = (int)arg1;
            int32_t bx = (int32_t)(arg2 >> 32), by = (int32_t)(arg2 & 0xFFFFFFFF);
            uint32_t bw = (uint32_t)(arg3 >> 32), bh = (uint32_t)(arg3 & 0xFFFFFFFF);
            const uint32_t* px = (const uint32_t*)arg4;
            if (bw == 0 || bh == 0 || bw > 2048 || bh > 2048) return (uint64_t)-1;
            if (!puffer_gueltig(px, (uint64_t)bw * bh * 4, 0)) return (uint64_t)-1;
            struct gfx_ziel z; gfx_beginn(win_id, &z);
            if (bx < 0 || by < 0) { gfx_ende(&z); return (uint64_t)-1; }
            uint32_t cb = bw, ch2 = bh;
            if ((uint32_t)bx >= z.cw || (uint32_t)by >= z.ch) { gfx_ende(&z); return 0; }
            if (cb > z.cw - (uint32_t)bx) cb = z.cw - (uint32_t)bx;
            if (ch2 > z.ch - (uint32_t)by) ch2 = z.ch - (uint32_t)by;
            if (cb == bw) {
                fb_blit_rgb((int32_t)z.ox + bx, (int32_t)z.oy + by, px, bw, ch2);
            } else {
                for (uint32_t r = 0; r < ch2; r++)
                    fb_blit_rgb((int32_t)z.ox + bx, (int32_t)z.oy + by + (int32_t)r,
                                px + (size_t)r * bw, cb, 1);
            }
            gfx_ende(&z);
            return 0;
        }

        case SYS_AUF_INFO: {
            extern int audio_record_verfuegbar(void); extern const char* audio_record_quelle(void);
            char* buf = (char*)arg1; uint64_t max = arg2;
            if (max < 2 || max > 64 || !puffer_gueltig(buf, max, 1)) return (uint64_t)-1;
            if (!audio_record_verfuegbar()) return 0;
            const char* q = audio_record_quelle(); uint64_t n = 0;
            while (q[n] && n < max - 1) { buf[n] = q[n]; n++; }
            buf[n] = 0;
            return n;
        }
        case SYS_AUF_OEFFNEN: {
            extern int audio_record_open(uint32_t, uint8_t); extern void audio_record_close(void);
            audio_record_close();   /* ein vorher haengengebliebenes Programm verliert den Eingang (letzter gewinnt) */
            return (uint64_t)(int64_t)audio_record_open((uint32_t)arg1, (uint8_t)arg2);
        }
        case SYS_AUF_LESEN: {
            extern int audio_record_read(void*, uint32_t);
            void* buf = (void*)arg1; uint64_t max = arg2;
            if (max == 0 || max > 65536 || !puffer_gueltig(buf, max, 1)) return (uint64_t)-1;
            return (uint64_t)(int64_t)audio_record_read(buf, (uint32_t)max);
        }
        case SYS_AUF_SCHLIESSEN: {
            extern void audio_record_close(void);
            audio_record_close();
            return 0;
        }

        case SYS_TR: {
            const char* in = (const char*)arg1; char* out = (char*)arg2; uint64_t max = arg3;
            if (max < 2 || max > 512 || !string_gueltig(in, 512) || !puffer_gueltig(out, max, 1)) return (uint64_t)-1;
            const char* r = tr(in);
            if (r == in) return 0;
            uint64_t n = 0;
            while (r[n] && n < max - 1) { out[n] = r[n]; n++; }
            out[n] = 0;
            return n;
        }
        case SYS_KAMERA: {
            int r = arg2 == 1 ? KAM_VORNE : KAM_HINTEN;
            switch (arg1) {
                case 0: if (!puffer_gueltig((void*)arg3, sizeof(struct uvc_info), 1)) return (uint64_t)-1;
                        return (uint64_t)(int64_t)uvc_info(r, (struct uvc_info*)arg3);
                case 1: return (uint64_t)(int64_t)uvc_waehlen(r);
                case 2: return (uint64_t)(int64_t)uvc_vertauschen();
                case 3: return (uint64_t)(int64_t)uvc_spiegel_setzen(r, arg3 != 0);
                case 4: if (elf_eingeschraenkt(current)) return (uint64_t)-1;   /* gilt fuer alle Programme */
                        return (uint64_t)(int64_t)uvc_standard_setzen(r);
                case 5: { uint8_t a = uvc_adresse(arg2 == 1);
                          return (uint64_t)(int64_t)(a ? usb_mikro_oeffnen_adresse(a, (uint32_t)arg3, 1) : -1); }
                default: return (uint64_t)-1;
            }
        }
        case SYS_KAM_INFO: {
            char* buf = (char*)arg1; uint64_t max = arg2;
            if (max < 2 || max > 64 || !puffer_gueltig(buf, max, 1)) return (uint64_t)-1;
            if (!uvc_verfuegbar()) return 0;
            const char* q = uvc_name(); uint64_t n = 0;
            while (q[n] && n < max - 1) { buf[n] = q[n]; n++; }
            buf[n] = 0;
            return n;
        }
        case SYS_KAM_MODUS: {
            void* out = (void*)arg2;
            if (!puffer_gueltig(out, 40, 1)) return (uint64_t)-1;
            return (uint64_t)(int64_t)uvc_modus_lesen((int)arg1, (struct uvc_modus_info*)out);
        }
        case SYS_KAM_OEFFNEN: {
            return (uint64_t)(int64_t)uvc_oeffnen((int)arg1, (int)arg2);
        }
        case SYS_KAM_BILD: {
            void* buf = (void*)arg1; uint64_t max = arg2; uint32_t* meta = (uint32_t*)arg3;
            if (max == 0 || max > 8u * 1024u * 1024u || !puffer_gueltig(buf, max, 1) || !puffer_gueltig(meta, 20, 1)) return (uint64_t)-1;
            uint32_t seq = meta[0], fmt = 0, w = 0, h = 0;
            int r = uvc_bild(buf, (uint32_t)max, &seq, &fmt, &w, &h);
            if (r > 0) { meta[0] = seq; meta[1] = fmt; meta[2] = w; meta[3] = h; meta[4] = (uint32_t)r; }
            return (uint64_t)(int64_t)r;
        }
        case SYS_KAM_TON_INFO: {
            return (uint64_t)usb_mikro_hat(uvc_adresse(0));
        }
        case SYS_KAM_TON_OEFFNEN: {
            return (uint64_t)(int64_t)usb_mikro_oeffnen((uint32_t)arg1, (uint8_t)arg2);
        }
        case SYS_KAM_TON_LESEN: {
            void* buf = (void*)arg1; uint64_t max = arg2;
            if (max == 0 || max > 65536 || !puffer_gueltig(buf, max, 1)) return (uint64_t)-1;
            return (uint64_t)(int64_t)usb_mikro_lesen(buf, (uint32_t)max);
        }
        case SYS_ZW_SETZEN: {
            const char* t = (const char*)arg1; uint64_t n = arg2;
            if (n > 65536 || (n && !puffer_gueltig((void*)t, n, 0))) return (uint64_t)-1;
            char* k = (char*)kmalloc(n + 1); if (!k) return (uint64_t)-1;
            for (uint64_t i = 0; i < n; i++) k[i] = t[i];
            k[n] = 0; clipboard_text_setzen(k); kfree(k); return 0;
        }
        case SYS_DRUCK_BEGINNEN: {
            extern int druck_spool_beginnen(const char*, int, int, int);
            char t[48]; const char* u = (const char*)arg1;
            if (!u || !string_gueltig(u, 47)) return (uint64_t)-1;
            int k = 0; while (k < 47 && u[k]) { t[k] = u[k]; k++; } t[k] = 0;
            return (uint64_t)(int64_t)druck_spool_beginnen(t, (int)arg2, (int)arg3, (int)arg4);
        }
        case SYS_DRUCK_SEITE: {
            extern int druck_spool_seite(const uint32_t*, int);
            extern int druck_spool_breite(void);
            int zeilen = (int)arg2; int bw = druck_spool_breite();
            if (bw <= 0 || zeilen < 1 || zeilen > 8192 || !puffer_gueltig((const void*)arg1, (uint64_t)bw * (uint64_t)zeilen * 4, 0)) return (uint64_t)-1;
            return (uint64_t)(int64_t)druck_spool_seite((const uint32_t*)arg1, zeilen);
        }
        case SYS_DRUCK_ORIGINAL: {
            extern int druck_spool_original(const uint8_t*, uint32_t);
            uint64_t n = arg2;
            if (n < 16 || n > (16u << 20) || !puffer_gueltig((const void*)arg1, n, 0)) return (uint64_t)-1;
            return (uint64_t)(int64_t)druck_spool_original((const uint8_t*)arg1, (uint32_t)n);
        }
        case SYS_DRUCK_OEFFNEN: {
            extern int druck_spool_oeffnen(void);
            return (uint64_t)(int64_t)druck_spool_oeffnen();
        }
        case SYS_ZW_LESEN: {
            char* buf = (char*)arg1; uint64_t max = arg2;
            if (max < 2 || max > 65536 || !puffer_gueltig(buf, max, 1)) return (uint64_t)-1;
            if (!clipboard_ist_text()) return 0;
            const char* t = clipboard_text_lesen(); if (!t) return 0;
            uint64_t n = 0; while (t[n] && n < max - 1) { buf[n] = t[n]; n++; }
            buf[n] = 0; return n;
        }
        case SYS_KAM_TON_SCHLIESSEN: {
            usb_mikro_schliessen();
            return 0;
        }
        case SYS_NETZ_VERBINDEN: {
            /* Startet den Verbindungsaufbau als Hintergrund-Task (Kernel-Sperre beim Warten frei, wie Browser/DHCP).
             * arg1 = IPv4 (0 = Name aufloesen), arg2 = Port, arg3 = Fingerabdruck (32 Byte) oder 0, arg4 = Name (Text) */
            const uint8_t* pin = (const uint8_t*)arg3; const char* host = (const char*)arg4;
            if (konf_lauf) return (uint64_t)-4;
            if (netdev_bg_task_belegt()) return (uint64_t)-4;
            if (pin && !puffer_gueltig((void*)pin, 32, 0)) return (uint64_t)-1;
            if (host && !string_gueltig(host, 64)) return (uint64_t)-1;
            if (!arg1 && !host) return (uint64_t)-1;
            konf_pruef = 0; konf_modus = 0;
            konf_ip = (uint32_t)arg1; konf_port = (uint16_t)arg2; konf_hat_pin = pin != 0;
            if (pin) memcpy(konf_pin, pin, 32);
            konf_host[0] = 0; if (host) { int i = 0; while (host[i] && i < 63) { konf_host[i] = host[i]; i++; } konf_host[i] = 0; }
            konf_erg = -1; konf_lauf = 1;
            netdev_bg_abbrechen(0);
            int tid = task_create_kernel("konf_verbinden", konf_task_entry);
            if (tid < 0) { konf_lauf = 0; return (uint64_t)-1; }
            netdev_bg_task_setzen(tid);
            return 0;
        }
        case SYS_NETZ_VERBINDEN_PRUEF: {
            /* arg1 = Port, arg2 = Hostname (wird aufgeloest, fuer SNI und Namenspruefung gebraucht) */
            const char* host = (const char*)arg2;
            if (konf_lauf) return (uint64_t)-4;
            if (netdev_bg_task_belegt()) return (uint64_t)-4;
            if (!host || !string_gueltig(host, 64) || !host[0]) return (uint64_t)-1;
            konf_pruef = 1; konf_modus = 0; konf_ip = 0; konf_port = (uint16_t)arg1; konf_hat_pin = 0;
            { int i = 0; while (host[i] && i < 63) { konf_host[i] = host[i]; i++; } konf_host[i] = 0; }
            konf_erg = -1; konf_lauf = 1;
            netdev_bg_abbrechen(0);
            int tid = task_create_kernel("konf_verbinden", konf_task_entry);
            if (tid < 0) { konf_lauf = 0; return (uint64_t)-1; }
            netdev_bg_task_setzen(tid);
            return 0;
        }
        case SYS_NETZ_KLARTEXT: {
            /* STARTTLS-Vorlauf: arg1 = IPv4 (0 = Name aufloesen), arg2 = Port, arg3 = Name. Ergebnis ueber SYS_NETZ_STATUS (Handle). */
            const char* host = (const char*)arg3;
            if (konf_lauf) return (uint64_t)-4;
            if (netdev_bg_task_belegt()) return (uint64_t)-4;
            if (host && !string_gueltig(host, 64)) return (uint64_t)-1;
            if (!arg1 && !host) return (uint64_t)-1;
            konf_modus = 2; konf_pruef = 0; konf_hat_pin = 0;
            konf_ip = (uint32_t)arg1; konf_port = (uint16_t)arg2;
            konf_host[0] = 0; if (host) { int i = 0; while (host[i] && i < 63) { konf_host[i] = host[i]; i++; } konf_host[i] = 0; }
            konf_erg = -1; konf_lauf = 1;
            netdev_bg_abbrechen(0);
            int tid = task_create_kernel("konf_verbinden", konf_task_entry);
            if (tid < 0) { konf_lauf = 0; return (uint64_t)-1; }
            netdev_bg_task_setzen(tid);
            return 0;
        }
        case SYS_NETZ_HOCHSTUFEN: {
            /* arg1 = Handle aus SYS_NETZ_KLARTEXT, arg2 = 1: Kette + Hostname pruefen / 0: Fingerabdruck, arg3 = Fingerabdruck (32 Byte) oder 0, arg4 = Hostname.
             * Ergebnis ueber SYS_NETZ_STATUS: Handle (gleich) / -1 / -2 Fingerabdruck weicht ab. Bei Fehler ist das Handle geschlossen. */
            const uint8_t* pin = (const uint8_t*)arg3; const char* host = (const char*)arg4;
            if (konf_lauf) return (uint64_t)-4;
            if (netdev_bg_task_belegt()) return (uint64_t)-4;
            if (pin && !puffer_gueltig((void*)pin, 32, 0)) return (uint64_t)-1;
            if (host && !string_gueltig(host, 64)) return (uint64_t)-1;
            if (arg2 && (!host || !host[0])) return (uint64_t)-1;
            konf_modus = 3; konf_h = (int)arg1; konf_pruef = arg2 ? 1 : 0; konf_hat_pin = pin != 0; konf_ip = 0; konf_port = 0;
            if (pin) memcpy(konf_pin, pin, 32);
            konf_host[0] = 0; if (host) { int i = 0; while (host[i] && i < 63) { konf_host[i] = host[i]; i++; } konf_host[i] = 0; }
            konf_erg = -1; konf_lauf = 1;
            netdev_bg_abbrechen(0);
            int tid = task_create_kernel("konf_verbinden", konf_task_entry);
            if (tid < 0) { konf_lauf = 0; return (uint64_t)-1; }
            netdev_bg_task_setzen(tid);
            return 0;
        }
        case SYS_OAUTH_START: {
            const char* url = (const char*)arg1; const char* anf = (const char*)arg2;
            if (!url || !anf || !string_gueltig(url, 2200) || !string_gueltig(anf, 90) || !url[0] || !anf[0]) return (uint64_t)-1;
            oauth_fang_start(url, anf); return 0;
        }
        case SYS_OAUTH_ERGEBNIS: {
            char* buf = (char*)arg1; int max = (int)arg2;
            if (max < 16 || max > 4096 || !puffer_gueltig(buf, (uint64_t)max, 1)) return (uint64_t)-1;
            return (uint64_t)(int64_t)oauth_fang_ergebnis(buf, max);
        }
        case SYS_OAUTH_ENDE: oauth_fang_ende(); return 0;
        case SYS_NETZ_FEHLER: {
            const struct tls_fehler* f = tls_letzter_fehler();
            return (uint64_t)(unsigned)f->art | ((uint64_t)f->zert_flags << 8);
        }
        case SYS_NETZ_STATUS: {
            /* -9 = laeuft noch, sonst Ergebnis (Handle >= 0, -1 Fehler, -2 Fingerabdruck weicht ab, -3 keine Adresse,
             * -5 Name nicht aufloesbar); danach ist der Vorgang abgeschlossen. arg1 = fp_aus (32 Byte), arg2 = 1: abbrechen */
            uint8_t* fp = (uint8_t*)arg1;
            if (!puffer_gueltig(fp, 32, 1)) return (uint64_t)-1;
            if (!konf_lauf) return (uint64_t)-1;
            if (arg2) netdev_bg_abbrechen(1);
            if (konf_lauf == 1) return (uint64_t)-9;
            memcpy(fp, konf_fp, 32);
            konf_lauf = 0;
            return (uint64_t)(int64_t)konf_erg;
        }
        case SYS_NETZ_SENDEN: {
            int h = (int)arg1; const uint8_t* buf = (const uint8_t*)arg2; uint64_t len = arg3;
            if (len == 0 || len > 1048576 || !puffer_gueltig((void*)buf, len, 0)) return (uint64_t)-1;
            uint64_t ok = 0;
            while (ok < len) {
                uint64_t n = len - ok; if (n > 8192) n = 8192;
                int r = tls_senden(h, buf + ok, (uint16_t)n, 500);
                if (r <= 0) return ok ? ok : (uint64_t)-1;
                ok += (uint64_t)r;
            }
            return ok;
        }
        case SYS_NETZ_LESEN: {
            void* buf = (void*)arg2; uint64_t max = arg3;
            if (max == 0 || max > 16384 || !puffer_gueltig(buf, max, 1)) return (uint64_t)-1;
            return (uint64_t)(int64_t)tls_lesen((int)arg1, buf, (uint16_t)max);
        }
        case SYS_NETZ_SCHLIESSEN: {
            tls_schliessen((int)arg1, 100);
            return 0;
        }
        case SYS_UHR_STATUS: {
            if (elf_eingeschraenkt(current) || arg2 < sizeof(struct uhr_status) || !puffer_gueltig((void*)arg1, sizeof(struct uhr_status), 1)) return (uint64_t)-1;
            struct uhr_status* s = (struct uhr_status*)arg1;
            s->groesse = (int32_t)sizeof(struct uhr_status);
            return (uint64_t)(int64_t)uhr_status(s);
        }
        case SYS_UHR_AKTION: {
            if (elf_eingeschraenkt(current)) return (uint64_t)-1;
            switch (arg1) {
            case 1: return (uint64_t)(int64_t)uhr_zeit_abgleichen();
            case 2: return (uint64_t)(int64_t)uhr_zeit_anfragen();
            case 3: return (uint64_t)(int64_t)uhr_wecker_anfragen();
            case 4: return (uint64_t)(int64_t)uhr_stoppuhr_anfragen();
            case 5: return (uint64_t)(int64_t)uhr_verbinden_gekoppelt();
            case 6: uhr_trennen(); return 0;
            case 7: return (uint64_t)(int64_t)bt_hfp_verbinden_gemerkt();
            case 8: bt_hfp_trennen(); return 0;
            case 9: programm_bluetooth_open(); return 0;
            default: return (uint64_t)-1;
            }
        }
        case SYS_ANRUFTON: {
            if (elf_eingeschraenkt(current) || arg2 < sizeof(struct anrufton_status) || !puffer_gueltig((void*)arg1, sizeof(struct anrufton_status), 1)) return (uint64_t)-1;
            struct anrufton_status* s = (struct anrufton_status*)arg1;
            memset(s, 0, sizeof *s);
            s->zustand = bt_hfp_zustand(); s->gemerkt = bt_hfp_gemerkt(0, s->name); s->name[23] = 0;
            s->sprachkanal = bt_sco_zustand(); s->modem_ton = anrufton_laeuft();
            anrufton_zahlen(&s->vom_modem, &s->zum_modem);
            const char* f = bt_hfp_fehlertext();
            if (!f[0]) f = bt_sco_fehlertext();
            if (!f[0]) f = anrufton_fehlertext();
            for (int i = 0; f[i] && i < (int)sizeof s->fehler - 1; i++) s->fehler[i] = f[i];
            return 0;
        }
        case SYS_UHR_SENDEN: {
            if (elf_eingeschraenkt(current)) return (uint64_t)-1;
            if (arg1 == 1) {
                char t[164]; const char* q = (const char*)arg2;
                if (!string_gueltig(q, 161)) return (uint64_t)-1;
                int i = 0; while (q[i] && i < 160) { t[i] = q[i]; i++; } t[i] = 0;
                return (uint64_t)(int64_t)uhr_meldung_senden((int)arg3, t);
            }
            if (arg1 == 2) {
                struct uhr_wecker_st w[8];
                if (arg3 > 8 || (arg3 && !puffer_gueltig((void*)arg2, arg3 * sizeof w[0], 0))) return (uint64_t)-1;
                for (uint64_t i = 0; i < arg3; i++) w[i] = ((const struct uhr_wecker_st*)arg2)[i];
                return (uint64_t)(int64_t)uhr_wecker_setzen((int)arg3, w);
            }
            return (uint64_t)-1;
        }
        case SYS_UHR_DETAILS: {
            if (elf_eingeschraenkt(current) || arg3 < 16 || arg3 > 128 || !puffer_gueltig((void*)arg2, arg3, 1)) return (uint64_t)-1;
            return (uint64_t)(int64_t)uhr_details_zeile((int)arg1, (char*)arg2, (int)arg3);
        }
        case SYS_MOBIL_STATUS: {
            if (elf_eingeschraenkt(current) || arg2 < sizeof(struct mobil_status) || !puffer_gueltig((void*)arg1, sizeof(struct mobil_status), 1)) return (uint64_t)-1;
            return (uint64_t)(int64_t)mobilfunk_status((struct mobil_status*)arg1);
        }
        case SYS_MOBIL_PIN: {
            char kp[12]; const char* pin = (const char*)arg1;
            if (elf_eingeschraenkt(current) || !string_gueltig(pin, 12)) return (uint64_t)-1;
            int i = 0; while (pin[i] && i < 11) { kp[i] = pin[i]; i++; } kp[i] = 0;
            int r = mobilfunk_pin_senden(kp, arg2 ? 1 : 0);
            for (i = 0; i < 12; i++) kp[i] = 0;
            return (uint64_t)(int64_t)r;
        }
        case SYS_MOBIL_SMS_SEND: {
            char kp[420]; const char* pdu = (const char*)arg1;
            if (elf_eingeschraenkt(current) || !string_gueltig(pdu, 410)) return (uint64_t)-1;
            int i = 0; while (pdu[i] && i < 409) { kp[i] = pdu[i]; i++; } kp[i] = 0;
            return (uint64_t)(int64_t)mobilfunk_sms_senden(kp, (int)arg2);
        }
        case SYS_MOBIL_SMS_ERG: {
            if (elf_eingeschraenkt(current) || (arg2 && !puffer_gueltig((void*)arg2, sizeof(int), 1))) return (uint64_t)2;
            return (uint64_t)(int64_t)mobilfunk_sms_ergebnis((int)arg1, (int*)arg2);
        }
        case SYS_MOBIL_SMS_HOL: {
            if (elf_eingeschraenkt(current) || arg2 < 2 || arg2 > 1024 || !puffer_gueltig((void*)arg1, arg2, 1) || (arg3 && !puffer_gueltig((void*)arg3, sizeof(int), 1))) return 0;
            return (uint64_t)(int64_t)mobilfunk_sms_holen((char*)arg1, (int)arg2, (int*)arg3);
        }
        case SYS_MOBIL_SMS_LOE: {
            if (elf_eingeschraenkt(current)) return (uint64_t)-1;
            return (uint64_t)(int64_t)mobilfunk_sms_loeschen((int)arg1);
        }
        case SYS_MOBIL_ANRUF: {
            char kp[34]; const char* nr = (const char*)arg2;
            if (elf_eingeschraenkt(current)) return (uint64_t)-1;
            kp[0] = 0;
            if (arg1 == 0) {
                if (!string_gueltig(nr, 34)) return (uint64_t)-1;
                int i = 0; while (nr[i] && i < 33) { kp[i] = nr[i]; i++; } kp[i] = 0;
            }
            return (uint64_t)(int64_t)mobilfunk_anruf((int)arg1, kp);
        }
        case SYS_MOBIL_EINST: {
            if (elf_eingeschraenkt(current)) return (uint64_t)-1;
            if (arg1 == 1) {
                char kp[52]; const char* t = (const char*)arg2;
                if (!string_gueltig(t, 52)) return (uint64_t)-1;
                int i = 0; while (t[i] && i < 51) { kp[i] = t[i]; i++; } kp[i] = 0;
                return (uint64_t)(int64_t)mobilfunk_apn_setzen(kp);
            }
            if (arg1 == 2) return (uint64_t)(int64_t)mobilfunk_daten(arg3 ? 1 : 0);
            return (uint64_t)-1;
        }
        case SYS_MOBIL_PROFIL: {
            /* Profilordner des angemeldeten Benutzers ("C:\\BENUTZER\\<Name>\\"): Telefon (Nachrichten, Adressbuch) und Startordner der Dateidialoge */
            char* ziel = (char*)arg1; uint64_t max = arg2;
            if (!elf_recht_hat(current, PKG_R_DATEIEN)) return (uint64_t)-1;   /* installiert: nur mit Recht "Dateien" (CAD Werkstatt: EIGENE) */
            if (max < 40 || max > 300 || !puffer_gueltig(ziel, max, 1)) return (uint64_t)-1;
            const char* wer = konten_aktueller_benutzer();
            profil_ordner_sicherstellen(wer);
            profil_ordner_pfad(wer, ziel, (int)max);
            return 0;
        }
        case SYS_KONTEN: {
            /* Kontoname Nr. arg1 aus SYSTEM.DAT (die Namen stehen auch auf dem Anmeldebildschirm) */
            char* ziel = (char*)arg2; uint64_t max = arg3;
            if (max < 2 || max > 64 || !puffer_gueltig(ziel, max, 1)) return (uint64_t)-1;
            static struct systemdaten g_kd;
            if (konten_laden(SYSTEM_DAT_PFAD, &g_kd) != 0 || arg1 >= (uint64_t)g_kd.konten_anzahl) return (uint64_t)-1;
            const char* nm = g_kd.konten[arg1].name; uint64_t i = 0;
            while (nm[i] && i + 1 < max) { ziel[i] = nm[i]; i++; }
            ziel[i] = 0;
            return (uint64_t)(int)g_kd.konten[arg1].art;
        }
        case SYS_REG: {
            extern int64_t registry_syscall(int, uint64_t, uint64_t);
            return (uint64_t)registry_syscall(current, arg1, arg2);
        }
        case SYS_HV: {
            if (arg1 == HV_BEFEHL_ERZEUGEN && !puffer_gueltig((void*)arg2, sizeof(struct hv_erzeugen), 0)) return (uint64_t)(int64_t)HV_FEHLER_UNGUELTIG;
            if (arg1 == HV_BEFEHL_SELBSTTEST && (arg3 < 600 || arg3 > 4096 || !puffer_gueltig((void*)arg2, arg3, 1))) return (uint64_t)(int64_t)HV_FEHLER_UNGUELTIG;
            if (arg1 == HV_BEFEHL_LAUFEN && !puffer_gueltig((void*)arg2, sizeof(struct hv_zustand), 1)) return (uint64_t)(int64_t)HV_FEHLER_UNGUELTIG;
            return (uint64_t)(int64_t)hv_befehl(arg1, arg2, arg3);
        }
        case SYS_VIRT_TEST: {
            if (!puffer_gueltig((void*)arg1, sizeof(struct svm_bericht), 1)) return (uint64_t)-1;
            static struct svm_bericht g_svm_b;
            svm_gast_test(&g_svm_b);
            memcpy((void*)arg1, &g_svm_b, sizeof g_svm_b);
            return 0;
        }
        case SYS_VIRT_INFO: {
            if (!puffer_gueltig((void*)arg1, sizeof(struct virt_info), 1)) return (uint64_t)-1;
            virt_info_lesen((struct virt_info*)arg1);
            return 0;
        }
        case SYS_NETZ_AUFLOESEN: {
                        extern int dns_aufloesen(struct netdev*, const char*, uint8_t[4]);
            const char* name = (const char*)arg1;
            if (!string_gueltig(name, 128)) return 0;
            struct netdev* dev = netdev_default();
            uint8_t ip[4];
            if (!dev || !ip_konfig_get()->konfiguriert || !dns_aufloesen(dev, name, ip)) return 0;
            return (uint64_t)ip[0] | ((uint64_t)ip[1] << 8) | ((uint64_t)ip[2] << 16) | ((uint64_t)ip[3] << 24);
        }
        case SYS_TON_AUS_INFO: {
            return (uint64_t)audio_verfuegbar();
        }
        case SYS_TON_AUS_OEFFNEN: {
            int h = tonkanal_std_oeffnen((uint32_t)arg1, (int)arg2);
            return h > 0 ? 0 : (uint64_t)(int64_t)(h == TK_E_BELEGT ? -2 : -1);
        }
        case SYS_TON_AUS_SCHREIBEN:
        case SYS_TON_KANAL_SCHREIBEN: {
            int h = num == SYS_TON_AUS_SCHREIBEN ? tonkanal_std() : (int)arg1;
            void* buf = (void*)(num == SYS_TON_AUS_SCHREIBEN ? arg1 : arg2);
            uint64_t len = num == SYS_TON_AUS_SCHREIBEN ? arg2 : arg3;
            if (h <= 0 || len == 0 || len > 65536 || !puffer_gueltig(buf, len, 0)) return (uint64_t)-1;
            /* Kopie, weil die Sperre beim Warten frei ist: je Task ein eigener Puffer (mehrere Programme schreiben gleichzeitig) */
            uint8_t* kopie = (uint8_t*)kmalloc((size_t)len);
            if (!kopie) return (uint64_t)-1;
            memcpy(kopie, buf, len);
            int lt = kernel_lock_ganz_freigeben();
            int r = tonkanal_schreiben(h, kopie, (uint32_t)len);
            kernel_lock_wieder_holen(lt);
            kfree(kopie);
            return (uint64_t)(int64_t)(r == 0 ? 0 : -1);
        }
        case SYS_TON_AUS_LATENZ: {
            int h = tonkanal_std();
            if (h <= 0) return 0;
            uint32_t rate = 0; int kan = 0;
            if (tonkanal_format(h, &rate, &kan) != 0 || !rate || !kan) return 0;
            const char* bn = audio_backend_name();
            uint32_t ring = (bn[0] == 'A' && bn[1] == 'C') ? 126976u : 61440u;   /* Ringpuffer-Fuellstand der Treiber (wie im Videoplayer) */
            return (uint64_t)(((uint64_t)ring * 1000u) / ((uint64_t)rate * (uint32_t)kan * 2u)) + 8192u * 1000u / rate;   /* dazu der Ring des Mischers */
        }
        case SYS_TON_AUS_SCHLIESSEN: {
            int h = tonkanal_std();
            if (h > 0) { int lt = kernel_lock_ganz_freigeben(); tonkanal_schliessen(h, 0); kernel_lock_wieder_holen(lt); }
            return 0;
        }
        case SYS_TON_KANAL_OEFFNEN:  return (uint64_t)(int64_t)tonkanal_oeffnen((uint32_t)arg1, (int)arg2);
        case SYS_TON_KANAL_FREI:     return (uint64_t)(int64_t)tonkanal_frei((int)arg1 ? (int)arg1 : tonkanal_std());   /* 0 = Standardkanal (ton_aus_*) */
        case SYS_TON_KANAL_LAUT:     return (uint64_t)(int64_t)tonkanal_lautstaerke((int)arg1, (int)arg2);
        case SYS_TON_KANAL_PAUSE:    return (uint64_t)(int64_t)tonkanal_pause((int)arg1, (int)arg2);
        case SYS_TON_KANAL_LAEUFT:   return (uint64_t)(int64_t)tonkanal_laeuft((int)arg1);
        case SYS_TON_KANAL_SCHLIESSEN: {
            int lt = kernel_lock_ganz_freigeben();   /* ohne "sofort" wartet ein Strom bis zu 5 s auf das Ausklingen */
            int r = tonkanal_schliessen((int)arg1, (int)arg2);
            kernel_lock_wieder_holen(lt);
            return (uint64_t)(int64_t)r;
        }
        case SYS_TON_DATEI: {
            const char* pfad = (const char*)arg1;
            if (!string_gueltig(pfad, VFS_MAX_PATH)) return (uint64_t)(int64_t)TK_E_DATEI;
            if (!elf_pfad_erlaubt(current, pfad)) return (uint64_t)(int64_t)TK_E_DATEI;   /* installierte Programme ohne Recht Dateien */
            char kp[VFS_MAX_PATH]; int i = 0;
            while (pfad[i] && i < VFS_MAX_PATH - 1) { kp[i] = pfad[i]; i++; }
            kp[i] = 0;
            return (uint64_t)(int64_t)tonkanal_datei(kp, (int)arg2, (int)arg3);
        }
        case SYS_TON_PUFFER: {
            const void* pcm = (const void*)arg1; uint64_t len = arg2;
            if (len == 0 || len > TK_PUFFER_MAX || !puffer_gueltig(pcm, len, 0)) return (uint64_t)(int64_t)TK_E_KEINE_HW;
            return (uint64_t)(int64_t)tonkanal_puffer(pcm, (uint32_t)len, (uint32_t)(arg3 & 0xFFFFFF), (int)(arg3 >> 24), (int)arg4, (int)arg5);
        }
        case SYS_TON_FEHLERTEXT: {
            char* buf = (char*)arg1; int max = (int)arg2;
            if (max <= 0 || max > 256 || !puffer_gueltig(buf, (uint64_t)max, 1)) return 0;
            return (uint64_t)(int64_t)tonkanal_fehlertext(0, buf, max);
        }
        case SYS_KAM_SCHLIESSEN: {
            uvc_schliessen();
            return 0;
        }

        case SYS_ALLOC: {
            struct task* t = task_current();
            if (!t || !t->cr3) return 0;
            return userspace_heap_alloc((uint64_t*)(uintptr_t)t->cr3, arg1);
        }

        case SYS_EVT_POLL: {
            struct user_event* evt = (struct user_event*)arg1;
            if (!puffer_gueltig(evt, sizeof(struct user_event), 1)) return (uint64_t)-1;
            return (uint64_t)gui_pop_event(current, evt);
        }

        case SYS_EVT_WAIT: {
            struct user_event* evt = (struct user_event*)arg1;
            if (!puffer_gueltig(evt, sizeof(struct user_event), 1)) return (uint64_t)-1;
            /* SMP-Phase 3: schlafen statt pollen. Reihenfolge anmelden -> pruefen -> schlafen verliert keinen Weckruf; das Zeitlimit (50 Ticks)
             * begrenzt den Fehlerfall "Event kam ohne gui_push_event". */
            for (;;) {
                task_warten_anmelden(&task_events[current], 50);
                if (gui_pop_event(current, evt)) { task_warten_abmelden(); return 1; }
                task_warten_schlafen();
            }
        }

        case SYS_GET_TICKS: {
            extern uint64_t timer_get_ticks(void);
            return timer_get_ticks();
        }

        case SYS_GET_ARG: {
            extern int elf_start_arg_holen(int, char*, int);
            char* buf = (char*)arg1; uint64_t max = arg2;
            if (max == 0 || max > 300 || !puffer_gueltig(buf, max, 1)) return (uint64_t)-1;
            struct task* t = task_current();
            return (uint64_t)elf_start_arg_holen(t ? t->id : -1, buf, (int)max);
        }

        case SYS_EIGENER_PFAD: {
            extern int elf_eigener_pfad_holen(int, char*, int);
            char* buf = (char*)arg1; uint64_t max = arg2;
            if (max == 0 || max > 300 || !puffer_gueltig(buf, max, 1)) return (uint64_t)-1;
            struct task* t = task_current();
            return (uint64_t)elf_eigener_pfad_holen(t ? t->id : -1, buf, (int)max);
        }

        case SYS_DESKTOP_VERKN: {
            extern int desktop_hat_pfad(const char*);
            extern int desktop_verknuepfung_hinzufuegen_elf(const char*, const char*);
            const char* pf = (const char*)arg1; const char* nm = (const char*)arg2;
            char k[260], a[64]; int n = 0, m = 0;
            while (n < (int)sizeof k - 1 && puffer_gueltig((void*)(pf + n), 1, 0) && pf[n]) { k[n] = pf[n]; n++; }
            k[n] = 0;
            while (m < (int)sizeof a - 1 && puffer_gueltig((void*)(nm + m), 1, 0) && nm[m]) { a[m] = nm[m]; m++; }
            a[m] = 0;
            static const char pre[] = "C:\\PROGRAMME(Ix64)\\"; int ok = 1;
            for (int i = 0; pre[i]; i++) if (((k[i] >= 'a' && k[i] <= 'z') ? k[i] - 32 : k[i]) != ((pre[i] >= 'a' && pre[i] <= 'z') ? pre[i] - 32 : pre[i])) ok = 0;
            if (!ok || !m) return (uint64_t)-1;
            if (desktop_hat_pfad(k)) return 0;
            return (uint64_t)(int64_t)(desktop_verknuepfung_hinzufuegen_elf(k, a) ? 0 : -1);
        }

        case SYS_DATEI_OEFFNEN: {
            extern int ausfuehren_datei_anfordern(const char* pfad);
            extern int elf_pfad_erlaubt(int task_id, const char* pfad);
            const char* pf = (const char*)arg1;
            char k[260];
            int n = 0;
            while (n < (int)sizeof k - 1 && puffer_gueltig((void*)(pf + n), 1, 0) && pf[n]) { k[n] = pf[n]; n++; }
            k[n] = 0;
            if (!n) return (uint64_t)-1;
            struct task* t = task_current();
            if (t && !elf_pfad_erlaubt(t->id, k)) return (uint64_t)-2;   /* Programmrechte: nur was das Programm selbst lesen darf */
            return (uint64_t)(int64_t)ausfuehren_datei_anfordern(k);
        }

        case SYS_TEMP_PFAD: {
            extern int elf_eigener_pfad_holen(int, char*, int);
            extern void temp_ordner_fuer(const char* programmpfad, char* out, int max);
            char* buf = (char*)arg1; uint64_t max = arg2;
            if (max == 0 || max > 300 || !puffer_gueltig(buf, max, 1)) return (uint64_t)-1;
            struct task* t = task_current();
            char prog[300]; prog[0] = 0;
            if (t) elf_eigener_pfad_holen(t->id, prog, sizeof prog);
            char tp[200]; temp_ordner_fuer(prog, tp, sizeof tp);
            int n = 0; while (tp[n] && n < (int)max - 1) { buf[n] = tp[n]; n++; }
            buf[n] = 0;
            return (uint64_t)n;
        }

        case SYS_DATUM: {
            extern void rtc_read(struct rtc_time*);
            struct rtc_time z;
            rtc_read(&z);
            return ((uint64_t)z.year << 40) | ((uint64_t)z.month << 32) | ((uint64_t)z.day << 24) |
                   ((uint64_t)z.hours << 16) | ((uint64_t)z.minutes << 8) | (uint64_t)z.seconds;
        }

        case SYS_MODIFIERS: {
            extern int keyboard_ctrl_gehalten(void);
            extern int keyboard_shift_gehalten(void);
            return (uint64_t)((keyboard_ctrl_gehalten() ? 1 : 0) | (keyboard_shift_gehalten() ? 2 : 0));
        }

        case SYS_MOUSE_LEFT_HELD: {
            extern int mouse_button_held(uint8_t button);
            return (uint64_t)mouse_button_held(1);   /* MOUSE_LEFT = 1<<0, siehe mouse.h */
        }

        default:
            return (uint64_t)-1;
    }
}
