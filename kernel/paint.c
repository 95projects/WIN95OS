/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
#include "drucker_ui.h"
#include "paint.h"
#include "sprache.h"
#include "widgets.h"
#include "cursor.h"
#include "framebuffer.h"
#include "wm.h"
#include "heap.h"
#include "font.h"
#include "string.h"
#include "mouse.h"
#include "timer.h"
#include "desktop.h"
#include "programme.h"
#include "keyboard.h"
#include "clipboard.h"
#include "vfs.h"
#include "dialog.h"

/* Eigene Kopie — dieselbe Hilfsfunktion existiert schon in
 * programme.c, ist dort aber "static" (dateilokal), also nicht von
 * hier aus erreichbar. Gleiche Implementierung, gleicher Stil wie
 * ueberall sonst im Projekt. */
static int zahl_an(char* buf, int pos, uint64_t wert, int max) {
    char t[24];
    int n = 0;

    if (wert == 0) {
        t[n++] = '0';
    } else {
        while (wert > 0 && n < 23) {
            t[n++] = (char)('0' + (wert % 10));
            wert /= 10;
        }
    }
    for (int i = n - 1; i >= 0 && pos < max - 1; i--) buf[pos++] = t[i];
    buf[pos] = 0;
    return pos;
}

static int text_an(char* buf, int pos, const char* t, int max) {
    t = tr(t);
    while (*t && pos < max - 1) buf[pos++] = *t++;
    buf[pos] = 0;
    return pos;
}

/*
 * Siehe paint.h — Schritt 4: Stift, Radierer, Linie, Rechteck,
 * Ellipse zeichnen jetzt wirklich. Pinsel, Fuellen, Pipette, Vieleck,
 * Text, Auswahl, Lupe bleiben vorerst Attrappen (im Werkzeugkasten
 * waehlbar, aber ohne Wirkung) — fuer Fuellen/Text/Auswahl gibt es
 * eigene spaetere Schritte (5/6), fuer Pinsel/Pipette/Vieleck/Lupe
 * steht noch kein Schritt im Plan. Rueckgaengig und Speichern fehlen
 * weiterhin (Schritte 6/7).
 *
 * Abweichung vom Plan (Ruecksprache mit dem Nutzer): Linie/Rechteck/
 * Ellipse zeigen entgegen der urspruenglichen Skizze in Schritt 4
 * KEINE Kopie-basierte Vorschau (das waere technisch identisch mit
 * der fuer Schritt "Rueckgaengig" vorgesehenen Leinwand-Kopie und
 * wurde bewusst dorthin verschoben). Die Vorschau beim Ziehen gibt es
 * trotzdem — aber "billiger": dieselbe Geometriefunktion zeichnet
 * einmal auf den Bildschirm (Vorschau, wird beim naechsten Redraw
 * automatisch wieder ueberschrieben) und beim Loslassen einmal
 * wirklich in die Leinwand. Siehe paint_setzen_fn unten.
 */

#define PAINT_CANVAS_W 640
#define PAINT_CANVAS_H 480

#define PAINT_TOOLBOX_X 4
#define PAINT_TOOLBOX_Y 4
#define PAINT_TOOL_CELL 26
#define PAINT_TOOL_COLS 2
#define PAINT_TOOL_ROWS 6
#define PAINT_TOOLBOX_W (PAINT_TOOL_COLS * PAINT_TOOL_CELL)
#define PAINT_TOOLBOX_H (PAINT_TOOL_ROWS * PAINT_TOOL_CELL)

#define PAINT_PALETTE_Y (PAINT_TOOLBOX_Y + PAINT_TOOLBOX_H + 8)
#define PAINT_PALETTE_CELL 13
#define PAINT_PALETTE_COLS 4
#define PAINT_PALETTE_ROWS 4

#define PAINT_CANVAS_X (PAINT_TOOLBOX_X + PAINT_TOOLBOX_W + 8)
#define PAINT_CANVAS_Y 4

#define PAINT_STATUS_Y (PAINT_CANVAS_Y + PAINT_CANVAS_H + 4)

/* Aussenmasse: Client-Breite/-Hoehe (siehe oben) + Rahmen/Titel-
 * leiste/Menueleiste-Overhead (24 + 18, aus frueheren Berechnungen
 * in dieser Session bekannt), mit etwas Luft. */
#define PAINT_W (PAINT_CANVAS_X + PAINT_CANVAS_W + 20)
#define PAINT_H (PAINT_STATUS_Y + 20 + 42 + 20)

enum paint_werkzeug {
    PAINT_STIFT = 0,
    PAINT_PINSEL,
    PAINT_RADIERER,
    PAINT_FUELLEN,
    PAINT_PIPETTE,
    PAINT_LINIE,
    PAINT_RECHTECK,
    PAINT_ELLIPSE,
    PAINT_VIELECK,
    PAINT_TEXT,
    PAINT_AUSWAHL,
    PAINT_LUPE,
    PAINT_WERKZEUG_ANZAHL
};

/* Kurzbeschriftung statt gemalter Symbole — ehrliche Vereinfachung
 * fuers Grundgerüst, kein Anspruch auf huebsche Icons. Laesst sich
 * spaeter durch echte Pixel-Kunst ersetzen, ohne die Logik
 * anzufassen. */
static const char* paint_werkzeug_kuerzel[PAINT_WERKZEUG_ANZAHL] = {
    "St", "Pi", "Ra", "Fu", "Pp", "Li",
    "Re", "El", "Vi", "Tx", "Au", "Lu",
};

static const char* paint_werkzeug_namen[PAINT_WERKZEUG_ANZAHL] = {
    "Stift", "Pinsel", "Radierer", "Fuellen", "Pipette", "Linie",
    "Rechteck", "Ellipse", "Vieleck", "Text", "Auswahl", "Lupe",
};

/* 16 klassische Windows-Farben (Standard-VGA-Palette). */
#define PAINT_PALETTE_ANZAHL 16
/* ─── Mehrere Fenster (bis zu 4): aller Zustand je Fenster in einer
 * Struktur; die alten Namen sind Makros auf das gerade aktive Fenster
 * (pz), das jeder Rueckruf mit paint_waehle(id) einstellt. ─── */
#define PAINT_VIELECK_MAX_PUNKTE 32
#define PAINT_TEXT_MAX 64
#define PAINT_FENSTER_MAX 4
struct paint_z {
    int win_id;
    uint32_t* leinwand;                 /* 640x480 Pixel, im Heap */
    enum paint_werkzeug werkzeug;
    uint32_t vordergrund, hintergrund;
    int32_t zeiger_x, zeiger_y;         /* -1 = nicht ueber der Leinwand */
    int stift_zieht;
    int32_t stift_x, stift_y;
    int form_zieht;
    int32_t form_start_x, form_start_y, form_letzte_x, form_letzte_y;
    int32_t vieleck_x[PAINT_VIELECK_MAX_PUNKTE];
    int32_t vieleck_y[PAINT_VIELECK_MAX_PUNKTE];
    int vieleck_anzahl;
    uint64_t vieleck_letzter_klick_tick;
    int text_aktiv;
    int32_t text_x, text_y;
    char text_puffer[PAINT_TEXT_MAX];
    int text_laenge;
    int auswahl_aktiv;
    int32_t auswahl_x0, auswahl_y0, auswahl_x1, auswahl_y1;
    char pfad[VFS_MAX_PATH];
    int32_t bildschirm_ox, bildschirm_oy;
    int32_t pinsel_akt_groesse;         /* 3, 5 oder 9 */
};
static struct paint_z paint_slots[PAINT_FENSTER_MAX] = {
    { .win_id = -1 }, { .win_id = -1 }, { .win_id = -1 }, { .win_id = -1 } };
static struct paint_z* pz = &paint_slots[0];
static struct paint_z* paint_dialog_z = 0;   /* fuer wen Oeffnen/Speichern offen ist */
#define paint_win_id                 (pz->win_id)
#define paint_leinwand               (pz->leinwand)
#define paint_aktuelles_werkzeug     (pz->werkzeug)
#define paint_vordergrund            (pz->vordergrund)
#define paint_hintergrund            (pz->hintergrund)
#define paint_zeiger_x               (pz->zeiger_x)
#define paint_zeiger_y               (pz->zeiger_y)
#define paint_stift_zieht            (pz->stift_zieht)
#define paint_stift_x                (pz->stift_x)
#define paint_stift_y                (pz->stift_y)
#define paint_form_zieht             (pz->form_zieht)
#define paint_form_start_x           (pz->form_start_x)
#define paint_form_start_y           (pz->form_start_y)
#define paint_form_letzte_x          (pz->form_letzte_x)
#define paint_form_letzte_y          (pz->form_letzte_y)
#define paint_vieleck_x              (pz->vieleck_x)
#define paint_vieleck_y              (pz->vieleck_y)
#define paint_vieleck_anzahl         (pz->vieleck_anzahl)
#define paint_vieleck_letzter_klick_tick (pz->vieleck_letzter_klick_tick)
#define paint_text_aktiv             (pz->text_aktiv)
#define paint_text_x                 (pz->text_x)
#define paint_text_y                 (pz->text_y)
#define paint_text_puffer            (pz->text_puffer)
#define paint_text_laenge            (pz->text_laenge)
#define paint_auswahl_aktiv          (pz->auswahl_aktiv)
#define paint_auswahl_x0             (pz->auswahl_x0)
#define paint_auswahl_y0             (pz->auswahl_y0)
#define paint_auswahl_x1             (pz->auswahl_x1)
#define paint_auswahl_y1             (pz->auswahl_y1)
#define paint_pfad                   (pz->pfad)
#define paint_bildschirm_ox          (pz->bildschirm_ox)
#define paint_bildschirm_oy          (pz->bildschirm_oy)
#define paint_pinsel_akt_groesse     (pz->pinsel_akt_groesse)
static void paint_waehle(int id) {
    for (int i = 0; i < PAINT_FENSTER_MAX; i++) if (paint_slots[i].win_id == id) { pz = &paint_slots[i]; return; }
}

static const uint32_t paint_palette[PAINT_PALETTE_ANZAHL] = {
    0x00000000, 0x00808080, 0x00800000, 0x00FF0000,
    0x00808000, 0x00FFFF00, 0x00008000, 0x0000FF00,
    0x00008080, 0x0000FFFF, 0x00000080, 0x000000FF,
    0x00800080, 0x00FF00FF, 0x00FFFFFF, 0x00C0C0C0,
};



/* Fuer die Positionsanzeige in der Statuszeile — -1 heisst
 * "Zeiger nicht ueber der Leinwand". */

/* ─── Zeichenzustand (Schritt 4) ───
 *
 * Stift/Radierer: durchgehender Strich. paint_stift_zieht merkt sich,
 * ob der letzte MOVE-Event schon Teil desselben Strichs war — sonst
 * entstuenden bei schneller Mausbewegung Luecken zwischen den
 * einzelnen Punkten (siehe Plan 3.3: "Formen und Linien... Bresenham
 * fuer Linien"). paint_stift_x/y ist der zuletzt gezeichnete Punkt.
 *
 * Linie/Rechteck/Ellipse: paint_form_zieht ist gesetzt, solange die
 * Maustaste seit dem Beginn ueber der Leinwand haengt. paint_form_
 * start_x/y ist der Startpunkt (beim ersten MOVE mit gehaltener
 * Taste gemerkt). paint_form_letzte_x/y ist die zuletzt GUELTIGE
 * Leinwand-Position — wird auch dann noch gebraucht, wenn der Zeiger
 * kurz aus der Leinwand heraus- und wieder hineinwandert oder die
 * Maustaste ausserhalb der Leinwand losgelassen wird. */


/* Vieleck: Klicks sammeln, Doppelklick schliesst (Plan 3.1). Kein
 * eigener WM_EVENT-Typ fuer Doppelklick im Projekt — dasselbe Muster
 * wie bei Desktop-Icons (desktop.c) und der Dateiliste (dialog.c):
 * letzter Klick-Zeitpunkt gegen das eingestellte Zeitfenster
 * pruefen, siehe desktop_doppelklick_zeit_lesen(). */

/* Text: Eingabe-Zustand waehrend des Tippens. paint_text_x/y ist die
 * obere linke Ecke (Leinwand-Koordinaten). */

/* Auswahl: Rechteck ziehen (nutzt dieselbe paint_form_zieht/-start_*-
 * Mechanik wie Linie/Rechteck/Ellipse, siehe MOVE-Handler), nach dem
 * Loslassen bleibt die Markierung als eigener Zustand bestehen (im
 * Gegensatz zu den Formen wird hier NICHTS in die Leinwand
 * gezeichnet — nur gemerkt, WAS markiert ist). */

/* Datei (Schritt 7): leer = noch nie gespeichert/geladen — genau wie
 * notepad_pfad in programme.c (gleiche Groesse, VFS_MAX_PATH). */

/* Bildschirm-Ursprung der Leinwand fuer die Vorschau — von
 * paint_paint() vor jedem Aufruf von paint_vorschau_zeichnen()
 * gesetzt (siehe dort). */

static void paint_leinwand_leeren(void) {
    if (!paint_leinwand) return;
    for (int i = 0; i < PAINT_CANVAS_W * PAINT_CANVAS_H; i++) {
        paint_leinwand[i] = paint_hintergrund;
    }
}

/* ─── Geometrie ───
 *
 * Alle drei Funktionen nehmen einen Funktionszeiger statt direkt in
 * die Leinwand zu schreiben. Zweimal genutzt mit demselben Code:
 *   - paint_pixel_puffer_setzen   → schreibt wirklich in paint_leinwand
 *   - paint_pixel_bildschirm_setzen → schreibt nur auf den Bildschirm,
 *     fuer die Vorschau waehrend des Ziehens (naechster Redraw
 *     ueberschreibt sie automatisch wieder, siehe paint_leinwand_
 *     zeichnen()). Kein Leinwand-Kopieren noetig — siehe Abweichung
 *     vom Plan oben. */
typedef void (*paint_setzen_fn)(int32_t x, int32_t y, uint32_t farbe);

static void paint_pixel_puffer_setzen(int32_t x, int32_t y, uint32_t farbe) {
    if (x < 0 || x >= PAINT_CANVAS_W || y < 0 || y >= PAINT_CANVAS_H) return;
    if (!paint_leinwand) return;
    paint_leinwand[y * PAINT_CANVAS_W + x] = farbe;
}

static void paint_pixel_bildschirm_setzen(int32_t x, int32_t y, uint32_t farbe) {
    if (x < 0 || x >= PAINT_CANVAS_W || y < 0 || y >= PAINT_CANVAS_H) return;
    fb_put_pixel((uint32_t)(paint_bildschirm_ox + x),
                 (uint32_t)(paint_bildschirm_oy + y), farbe);
}

/* Pinsel (Schritt "Luecke schliessen"): dieselben Setzen-Funktionen
 * wie Stift, aber jeder Punkt wird als NxN-Quadrat statt als
 * Einzelpixel gestempelt. paint_pinsel_akt_groesse ist bewusst ein
 * Datei-globaler Zwischenspeicher (wie paint_bildschirm_ox/oy oben)
 * — die paint_setzen_fn-Signatur (x, y, farbe) hat keinen Platz fuer
 * einen vierten Parameter, und eine eigene Signatur nur fuers
 * Stempeln haette paint_linie() unnoetig verzweigt. */

static void paint_pixel_pinsel_puffer_setzen(int32_t x, int32_t y, uint32_t farbe) {
    int32_t r = paint_pinsel_akt_groesse / 2;
    for (int32_t dy = -r; dy <= r; dy++) {
        for (int32_t dx = -r; dx <= r; dx++) {
            paint_pixel_puffer_setzen(x + dx, y + dy, farbe);
        }
    }
}

/* Bresenham, Standardform (siehe Plan 3.3: "dieselben Algorithmen wie
 * in framebuffer.c" — dort gibt es aber nur waagerecht/senkrecht,
 * siehe syscall_gui.c-Kommentar zu SYS_GFX_DRAW_LINE. Echte
 * Diagonalen gab es im Projekt bisher nirgends, hier neu). */
static void paint_linie(int32_t x0, int32_t y0, int32_t x1, int32_t y1,
                        uint32_t farbe, paint_setzen_fn setzen) {
    int32_t dx = (x1 > x0) ? (x1 - x0) : (x0 - x1);
    int32_t dy = (y1 > y0) ? (y0 - y1) : (y1 - y0);   /* negativ */
    int32_t sx = (x0 < x1) ? 1 : -1;
    int32_t sy = (y0 < y1) ? 1 : -1;
    int32_t err = dx + dy;

    while (1) {
        setzen(x0, y0, farbe);
        if (x0 == x1 && y0 == y1) break;
        int32_t e2 = 2 * err;
        if (e2 >= dy) { err += dy; x0 += sx; }
        if (e2 <= dx) { err += dx; y0 += sy; }
    }
}

/* Nur Rahmen — "gefuellt" ist im Plan als zweite Variante erwaehnt,
 * aber noch keine Bedienung dafuer vorhanden (kein Umschalter im
 * Werkzeugkasten). Ehrliche Vereinfachung fuers Erste, genau wie die
 * Kurzbeschriftungen statt Icons — laesst sich spaeter ergaenzen. */
static void paint_rechteck(int32_t x0, int32_t y0, int32_t x1, int32_t y1,
                           uint32_t farbe, paint_setzen_fn setzen) {
    paint_linie(x0, y0, x1, y0, farbe, setzen);
    paint_linie(x0, y1, x1, y1, farbe, setzen);
    paint_linie(x0, y0, x0, y1, farbe, setzen);
    paint_linie(x1, y0, x1, y1, farbe, setzen);
}

/* Mittelpunktverfahren (Bresenham-Variante fuer Ellipsen), Plan 3.3.
 * x0,y0/x1,y1 sind die Zieh-Eckpunkte — Mittelpunkt und Radien werden
 * daraus abgeleitet, wie beim Rechteck-Werkzeug ueblich. */
static void paint_ellipse(int32_t x0, int32_t y0, int32_t x1, int32_t y1,
                          uint32_t farbe, paint_setzen_fn setzen) {
    int32_t cx = (x0 + x1) / 2;
    int32_t cy = (y0 + y1) / 2;
    int32_t rx = (x1 > x0) ? (x1 - x0) / 2 : (x0 - x1) / 2;
    int32_t ry = (y1 > y0) ? (y1 - y0) / 2 : (y0 - y1) / 2;
    if (rx < 1) rx = 1;
    if (ry < 1) ry = 1;

    int64_t rx2 = (int64_t)rx * rx;
    int64_t ry2 = (int64_t)ry * ry;
    int32_t x = 0, y = ry;
    int64_t px = 0, py = 2 * rx2 * y;

    setzen(cx + x, cy + y, farbe); setzen(cx - x, cy + y, farbe);
    setzen(cx + x, cy - y, farbe); setzen(cx - x, cy - y, farbe);

    /* Region 1 */
    int64_t p = ry2 - (rx2 * ry) + (rx2 / 4);
    while (px < py) {
        x++; px += 2 * ry2;
        if (p < 0) {
            p += ry2 + px;
        } else {
            y--; py -= 2 * rx2;
            p += ry2 + px - py;
        }
        setzen(cx + x, cy + y, farbe); setzen(cx - x, cy + y, farbe);
        setzen(cx + x, cy - y, farbe); setzen(cx - x, cy - y, farbe);
    }

    /* Region 2 */
    p = ry2 * (x * 2 + 1) * (x * 2 + 1) / 4 + rx2 * (y - 1) * (y - 1) - rx2 * ry2;
    while (y > 0) {
        y--; py -= 2 * rx2;
        if (p > 0) {
            p += rx2 - py;
        } else {
            x++; px += 2 * ry2;
            p += rx2 - py + px;
        }
        setzen(cx + x, cy + y, farbe); setzen(cx - x, cy + y, farbe);
        setzen(cx + x, cy - y, farbe); setzen(cx - x, cy - y, farbe);
    }
}

/* Text (Schritt 6): "Zeichen aus font.c, kein Umbruch" (Plan 3.1).
 * font_get_glyph() liefert die rohen 8x16-Bitmapdaten (1 Byte pro
 * Zeile, MSB = links) — daraus wird hier selbst gezeichnet, mit
 * demselben paint_setzen_fn-Muster wie die Geometrie oben. Kein
 * eigener Zeichensatz-Renderer im Projekt vorhanden, der das schon
 * koennte (wg_text in widgets.c zeichnet direkt auf den Bildschirm,
 * nicht ueber einen Funktionszeiger). */
static void paint_zeichen_zeichnen(int32_t x, int32_t y, char c,
                                   uint32_t farbe, paint_setzen_fn setzen) {
    const uint8_t* glyph = font_get_glyph(c);
    if (!glyph) return;
    for (int zeile = 0; zeile < FONT_HEIGHT; zeile++) {
        uint8_t bits = glyph[zeile];
        for (int spalte = 0; spalte < FONT_WIDTH; spalte++) {
            if (bits & (0x80 >> spalte)) {
                setzen(x + spalte, y + zeile, farbe);
            }
        }
    }
}

static void paint_text_zeichnen(int32_t x, int32_t y, const char* text,
                                uint32_t farbe, paint_setzen_fn setzen) {
    int32_t cx = x;
    while (*text) {
        paint_zeichen_zeichnen(cx, y, *text, farbe, setzen);
        cx += FONT_WIDTH;
        text++;
    }
}

/* ─── Fuellen (Schritt 5) ───
 *
 * Scanline-Fill statt rekursivem Flood-Fill — laut Plan (3.3) "die
 * einzige echte Fallgrube" der ganzen Phase. Ein Eintrag pro
 * zusammenhaengendem Zeilenabschnitt (Span), nicht pro Pixel: eine
 * volle 640x480-Flaeche braucht so nur 480 Eintraege statt 307.200.
 *
 * Der Saatpunkt-Stapel wird PRO FUELLVORGANG per kmalloc geholt und
 * danach wieder freigegeben — kein dauerhaft reservierter Speicher,
 * der dem Rest des Kernel-Heaps (4 MB, siehe Plan) fehlen wuerde.
 *
 * Kapazitaet bewusst begrenzt (siehe Ruecksprache mit dem Nutzer):
 * 76.800 Eintraege * 8 Byte = ~600 KB, deutlich mehr als normales
 * Malen braucht, aber NICHT der theoretische Worst Case (ein
 * boesartiges Schachbrettmuster koennte bis zu ~307.200 Spans
 * brauchen). Bei Erschoepfung: Fuellung bricht sauber ab (was schon
 * gefuellt ist, bleibt gefuellt — es gibt noch kein Rueckgaengig,
 * siehe Schritt 4-Notizen), und es wird ehrlich gemeldet statt
 * stillschweigend unvollstaendig zu bleiben (Design-Regel 5/7). */
#define PAINT_FUELLEN_STAPEL_MAX 76800

struct paint_fuell_punkt { int32_t x, y; };

static void paint_scanline_fuellen(int32_t start_x, int32_t start_y, uint32_t fuellfarbe) {
    if (!paint_leinwand) return;
    if (start_x < 0 || start_x >= PAINT_CANVAS_W ||
        start_y < 0 || start_y >= PAINT_CANVAS_H) return;

    uint32_t zielfarbe = paint_leinwand[start_y * PAINT_CANVAS_W + start_x];
    if (zielfarbe == fuellfarbe) return;   /* nichts zu tun */

    struct paint_fuell_punkt* stapel = (struct paint_fuell_punkt*)
        kmalloc(PAINT_FUELLEN_STAPEL_MAX * sizeof(struct paint_fuell_punkt));
    if (!stapel) {
        programm_hinweis_open("Fuellen",
            "Nicht genug freier Speicher fuer",
            "diesen Fuellvorgang.", "");
        return;
    }

    int stapel_anzahl = 0;
    int ueberlauf = 0;

    stapel[stapel_anzahl].x = start_x;
    stapel[stapel_anzahl].y = start_y;
    stapel_anzahl++;

    while (stapel_anzahl > 0 && !ueberlauf) {
        stapel_anzahl--;
        int32_t x = stapel[stapel_anzahl].x;
        int32_t y = stapel[stapel_anzahl].y;

        if (paint_leinwand[y * PAINT_CANVAS_W + x] != zielfarbe) continue;

        /* Linken und rechten Rand des zusammenhaengenden Abschnitts
         * in dieser Zeile finden. */
        int32_t xl = x;
        while (xl - 1 >= 0 &&
               paint_leinwand[y * PAINT_CANVAS_W + (xl - 1)] == zielfarbe) xl--;
        int32_t xr = x;
        while (xr + 1 < PAINT_CANVAS_W &&
               paint_leinwand[y * PAINT_CANVAS_W + (xr + 1)] == zielfarbe) xr++;

        for (int32_t xx = xl; xx <= xr; xx++) {
            paint_leinwand[y * PAINT_CANVAS_W + xx] = fuellfarbe;
        }

        /* Zeile darueber und darunter nach neuen Saatpunkten
         * absuchen — pro gefundenem Abschnitt nur EIN Eintrag,
         * nicht einer pro Pixel. */
        for (int32_t dy = -1; dy <= 1; dy += 2) {
            int32_t ny = y + dy;
            if (ny < 0 || ny >= PAINT_CANVAS_H) continue;

            int32_t xx = xl;
            while (xx <= xr) {
                if (paint_leinwand[ny * PAINT_CANVAS_W + xx] == zielfarbe) {
                    if (stapel_anzahl >= PAINT_FUELLEN_STAPEL_MAX) {
                        ueberlauf = 1;
                        break;
                    }
                    stapel[stapel_anzahl].x = xx;
                    stapel[stapel_anzahl].y = ny;
                    stapel_anzahl++;
                    /* Rest desselben Abschnitts ueberspringen — der
                     * naechste Durchlauf findet ihn ohnehin komplett
                     * ueber denselben Saatpunkt. */
                    while (xx <= xr &&
                           paint_leinwand[ny * PAINT_CANVAS_W + xx] == zielfarbe) xx++;
                } else {
                    xx++;
                }
            }
            if (ueberlauf) break;
        }
    }

    kfree(stapel);

    if (ueberlauf) {
        programm_hinweis_open("Fuellen",
            "Die Flaeche war zu verschachtelt,",
            "um sie vollstaendig zu fuellen.",
            "Der bisherige Fortschritt bleibt erhalten.");
    }
}

/* ─── Auswahl: Ausschneiden/Kopieren/Einfuegen (Schritt 6) ───
 *
 * Von zwei Stellen genutzt: den Strg-Kuerzeln (WM_EVENT_KEY unten)
 * und den neuen Bearbeiten-Menuepunkten — einmal bauen, zweimal
 * nutzen, wie schon beim Dateidialog (Plan Abschnitt 1). */

static void paint_auswahl_kopieren(void) {
    if (!paint_auswahl_aktiv || !paint_leinwand) return;
    int32_t breite = paint_auswahl_x1 - paint_auswahl_x0 + 1;
    int32_t hoehe  = paint_auswahl_y1 - paint_auswahl_y0 + 1;
    clipboard_bild_setzen(paint_leinwand, PAINT_CANVAS_W,
                          paint_auswahl_x0, paint_auswahl_y0, breite, hoehe);
}

static void paint_auswahl_ausschneiden(void) {
    if (!paint_auswahl_aktiv || !paint_leinwand) return;
    paint_auswahl_kopieren();
    for (int32_t y = paint_auswahl_y0; y <= paint_auswahl_y1; y++) {
        for (int32_t x = paint_auswahl_x0; x <= paint_auswahl_x1; x++) {
            paint_leinwand[y * PAINT_CANVAS_W + x] = paint_hintergrund;
        }
    }
    wm_mark_dirty();
}

static void paint_auswahl_einfuegen(void) {
    if (!paint_leinwand) return;
    int32_t breite, hoehe;
    const uint32_t* bild = clipboard_bild_lesen(&breite, &hoehe);
    if (!bild) return;   /* nichts drin, oder Text statt Bild */

    /* Einfuegen an der Stelle der letzten Markierung, falls es eine
     * gibt — sonst oben links. Original-Windows-Paint fuegt an der
     * Mausposition ein; das haetten wir hier auch tun koennen, aber
     * ohne eine "letzte bekannte Position ausserhalb von Formen"
     * waere das ein weiterer Sonderfall gewesen. Diese Vereinfachung
     * ist ehrlich dokumentiert statt stillschweigend anders zu tun
     * als das Original. */
    int32_t zx = paint_auswahl_aktiv ? paint_auswahl_x0 : 0;
    int32_t zy = paint_auswahl_aktiv ? paint_auswahl_y0 : 0;

    for (int32_t y = 0; y < hoehe; y++) {
        int32_t ny = zy + y;
        if (ny < 0 || ny >= PAINT_CANVAS_H) continue;
        for (int32_t x = 0; x < breite; x++) {
            int32_t nx = zx + x;
            if (nx < 0 || nx >= PAINT_CANVAS_W) continue;
            paint_leinwand[ny * PAINT_CANVAS_W + nx] = bild[y * breite + x];
        }
    }

    /* Eingefuegtes Stueck gleich als neue Markierung setzen — so
     * laesst es sich sofort weiter ausschneiden/kopieren/verschieben
     * (verschieben gibt es noch nicht, aber kopieren/ausschneiden
     * funktioniert damit schon). */
    paint_auswahl_x0 = zx;
    paint_auswahl_y0 = zy;
    paint_auswahl_x1 = zx + breite - 1;
    paint_auswahl_y1 = zy + hoehe - 1;
    if (paint_auswahl_x1 >= PAINT_CANVAS_W) paint_auswahl_x1 = PAINT_CANVAS_W - 1;
    if (paint_auswahl_y1 >= PAINT_CANVAS_H) paint_auswahl_y1 = PAINT_CANVAS_H - 1;
    paint_auswahl_aktiv = 1;
    wm_mark_dirty();
}

/* ─── Zeichnen ─── */

static void paint_werkzeugkasten_zeichnen(uint32_t x, uint32_t y) {
    for (int i = 0; i < PAINT_WERKZEUG_ANZAHL; i++) {
        int spalte = i % PAINT_TOOL_COLS;
        int zeile  = i / PAINT_TOOL_COLS;
        int32_t zx = (int32_t)(x + PAINT_TOOLBOX_X + spalte * PAINT_TOOL_CELL);
        int32_t zy = (int32_t)(y + PAINT_TOOLBOX_Y + zeile * PAINT_TOOL_CELL);

        if ((int)i == paint_aktuelles_werkzeug) {
            fb_draw_bevel_sunken(zx, zy, PAINT_TOOL_CELL - 2, PAINT_TOOL_CELL - 2);
        } else {
            fb_draw_bevel_raised(zx, zy, PAINT_TOOL_CELL - 2, PAINT_TOOL_CELL - 2);
        }
        wg_text(zx + 6, zy + 6, paint_werkzeug_kuerzel[i], 0);
    }
}

static void paint_palette_zeichnen(uint32_t x, uint32_t y) {
    for (int i = 0; i < PAINT_PALETTE_ANZAHL; i++) {
        int spalte = i % PAINT_PALETTE_COLS;
        int zeile  = i / PAINT_PALETTE_COLS;
        int32_t zx = (int32_t)(x + PAINT_TOOLBOX_X + spalte * PAINT_PALETTE_CELL);
        int32_t zy = (int32_t)(y + zeile * PAINT_PALETTE_CELL);

        fb_fill_rect(zx, zy, PAINT_PALETTE_CELL - 1, PAINT_PALETTE_CELL - 1,
                    paint_palette[i]);

        if (paint_palette[i] == paint_vordergrund) {
            fb_draw_rect(zx, zy, PAINT_PALETTE_CELL - 1, PAINT_PALETTE_CELL - 1, 0x00FFFFFF);
        } else if (paint_palette[i] == paint_hintergrund) {
            fb_draw_rect(zx, zy, PAINT_PALETTE_CELL - 1, PAINT_PALETTE_CELL - 1, 0x00808080);
        }
    }
}

static void paint_leinwand_zeichnen(uint32_t x, uint32_t y) {
    fb_draw_rect(x - 1, y - 1, PAINT_CANVAS_W + 2, PAINT_CANVAS_H + 2, 0x00000000);

    if (!paint_leinwand) return;

    for (int py = 0; py < PAINT_CANVAS_H; py++) {
        for (int px = 0; px < PAINT_CANVAS_W; px++) {
            fb_put_pixel(x + (uint32_t)px, y + (uint32_t)py,
                        paint_leinwand[py * PAINT_CANVAS_W + px]);
        }
    }
}

/* Vorschau fuer Linie/Rechteck/Ellipse waehrend des Ziehens — direkt
 * auf den Bildschirm, siehe paint_setzen_fn oben. Wird nach der
 * eigentlichen Leinwand aufgerufen, damit sie nicht sofort wieder
 * uebermalt wird; beim naechsten normalen Redraw (jede Mausbewegung
 * markiert das Fenster als dirty) verschwindet sie von selbst wieder,
 * ohne dass irgendwo aufgeraeumt werden muss. */
static void paint_vorschau_zeichnen(uint32_t leinwand_x, uint32_t leinwand_y) {
    paint_bildschirm_ox = (int32_t)leinwand_x;
    paint_bildschirm_oy = (int32_t)leinwand_y;

    if (paint_form_zieht) {
        int32_t ex = paint_form_letzte_x;
        int32_t ey = paint_form_letzte_y;

        switch (paint_aktuelles_werkzeug) {
            case PAINT_LINIE:
                paint_linie(paint_form_start_x, paint_form_start_y, ex, ey,
                           paint_vordergrund, paint_pixel_bildschirm_setzen);
                break;
            case PAINT_RECHTECK:
            case PAINT_AUSWAHL:
                /* Auswahl zieht sich waehrend des Ziehens genauso wie
                 * Rechteck — nur was danach damit passiert (siehe
                 * "else"-Zweig im MOVE-Handler unten), ist anders:
                 * kein Zeichnen in die Leinwand, nur Merken. */
                paint_rechteck(paint_form_start_x, paint_form_start_y, ex, ey,
                              paint_vordergrund, paint_pixel_bildschirm_setzen);
                break;
            case PAINT_ELLIPSE:
                paint_ellipse(paint_form_start_x, paint_form_start_y, ex, ey,
                             paint_vordergrund, paint_pixel_bildschirm_setzen);
                break;
            default:
                break;
        }
        return;
    }

    if (paint_auswahl_aktiv) {
        /* Nicht mehr am Ziehen, aber es gibt noch eine gueltige
         * Markierung — Rahmen dauerhaft zeigen, bis sie durch
         * Werkzeugwechsel oder eine neue Markierung verworfen wird. */
        paint_rechteck(paint_auswahl_x0, paint_auswahl_y0,
                      paint_auswahl_x1, paint_auswahl_y1,
                      paint_vordergrund, paint_pixel_bildschirm_setzen);
        return;
    }

    if (paint_text_aktiv) {
        /* Text waehrend des Tippens live anzeigen, mit einem
         * einfachen blinkfreien Strich als Cursor-Ersatz (kein
         * Timer fuer echtes Blinken vorgesehen — waere reine
         * Kosmetik ohne funktionalen Nutzen). */
        paint_text_zeichnen(paint_text_x, paint_text_y, paint_text_puffer,
                           paint_vordergrund, paint_pixel_bildschirm_setzen);
        int32_t cursor_x = paint_text_x + paint_text_laenge * FONT_WIDTH;
        paint_linie(cursor_x, paint_text_y, cursor_x, paint_text_y + FONT_HEIGHT - 1,
                   paint_vordergrund, paint_pixel_bildschirm_setzen);
        return;
    }

    if (paint_vieleck_anzahl > 0) {
        /* Bereits gesammelte Punkte verbinden ... */
        for (int i = 0; i < paint_vieleck_anzahl - 1; i++) {
            paint_linie(paint_vieleck_x[i], paint_vieleck_y[i],
                       paint_vieleck_x[i + 1], paint_vieleck_y[i + 1],
                       paint_vordergrund, paint_pixel_bildschirm_setzen);
        }
        /* ... und ein "Gummiband" vom letzten Punkt zum Mauszeiger,
         * damit sichtbar ist, wo das naechste Segment hinkaeme. */
        paint_linie(paint_vieleck_x[paint_vieleck_anzahl - 1],
                   paint_vieleck_y[paint_vieleck_anzahl - 1],
                   paint_form_letzte_x, paint_form_letzte_y,
                   paint_vordergrund, paint_pixel_bildschirm_setzen);
    }
}

static void paint_statuszeile_zeichnen(uint32_t x, uint32_t y) {
    char text[64];
    int pos = 0;
    pos = text_an(text, pos, paint_werkzeug_namen[paint_aktuelles_werkzeug], sizeof(text));
    if (paint_aktuelles_werkzeug == PAINT_PINSEL) {
        pos = text_an(text, pos, " (", sizeof(text));
        pos = zahl_an(text, pos, (uint64_t)paint_pinsel_akt_groesse, sizeof(text));
        pos = text_an(text, pos, " Px)", sizeof(text));
    }
    pos = text_an(text, pos, "   640 x 480", sizeof(text));

    if (paint_zeiger_x >= 0 && paint_zeiger_y >= 0) {
        pos = text_an(text, pos, "   Position: ", sizeof(text));
        pos = zahl_an(text, pos, (uint64_t)paint_zeiger_x, sizeof(text));
        pos = text_an(text, pos, ", ", sizeof(text));
        zahl_an(text, pos, (uint64_t)paint_zeiger_y, sizeof(text));
    }

    wg_text(x, y, text, 1);
}

static void paint_paint(int id, uint32_t x, uint32_t y, uint32_t w, uint32_t h) {
    paint_waehle(id);
    fb_fill_rect(x, y, w, h, WG_HINTERGRUND);

    paint_werkzeugkasten_zeichnen(x, y);
    paint_palette_zeichnen(x, y + PAINT_PALETTE_Y);
    wg_zeiger_bereich((int32_t)(x + PAINT_CANVAS_X), (int32_t)(y + PAINT_CANVAS_Y), PAINT_CANVAS_W, PAINT_CANVAS_H, paint_aktuelles_werkzeug == PAINT_TEXT ? CURSOR_TEXT : CURSOR_FADENKREUZ);
    paint_leinwand_zeichnen(x + PAINT_CANVAS_X, y + PAINT_CANVAS_Y);
    paint_vorschau_zeichnen(x + PAINT_CANVAS_X, y + PAINT_CANVAS_Y);
    paint_statuszeile_zeichnen(x + 4, y + PAINT_STATUS_Y);
}

/* ─── Ereignisse ─── */

static void paint_drucken(void);
static void paint_event(int id, int type, int p1, int p2) {
    paint_waehle(id);
    if (type == WM_EVENT_CLOSE) {
        if (paint_leinwand) { kfree(paint_leinwand); paint_leinwand = 0; }
        { int zid_ = id; paint_win_id = -1; wm_destroy_window(zid_); }
        return;
    }

    if (type == WM_EVENT_KEY) {
        if (keyboard_ctrl_gehalten() && (p1 == 'p' || p1 == 'P')) { paint_drucken(); return; }   /* Strg+P, wie in der Hilfe genannt */
        if (paint_aktuelles_werkzeug == PAINT_TEXT && paint_text_aktiv) {
            char c = (char)p1;
            if (c == '\n') {
                /* Enter bestaetigt — einzeilig, kein Umbruch (Plan
                 * 3.1: "kein Umbruch"), also keine neue Zeile
                 * einfuegen, sondern die Eingabe abschliessen. */
                if (paint_text_laenge > 0) {
                    paint_text_zeichnen(paint_text_x, paint_text_y, paint_text_puffer,
                                       paint_vordergrund, paint_pixel_puffer_setzen);
                }
                paint_text_aktiv = 0;
                paint_text_laenge = 0;
                paint_text_puffer[0] = 0;
            } else if (c == 27) {
                /* Escape — verwerfen, nichts in die Leinwand. */
                paint_text_aktiv = 0;
                paint_text_laenge = 0;
                paint_text_puffer[0] = 0;
            } else if (c == '\b') {
                if (paint_text_laenge > 0) {
                    paint_text_laenge--;
                    paint_text_puffer[paint_text_laenge] = 0;
                }
            } else if ((((unsigned char)c >= 32 && (unsigned char)c <= 126) || (unsigned char)c >= 160 || (unsigned char)c == 128) && paint_text_laenge < PAINT_TEXT_MAX - 1) {
                paint_text_puffer[paint_text_laenge++] = c;
                paint_text_puffer[paint_text_laenge] = 0;
            }
            wm_mark_dirty();
            return;
        }

        if (paint_aktuelles_werkzeug == PAINT_AUSWAHL && keyboard_ctrl_gehalten()) {
            char c = (char)p1;
            if (c >= 'A' && c <= 'Z') c += 32;   /* Gross-/Kleinschreibung angleichen */
            if (c == 'c') paint_auswahl_kopieren();
            else if (c == 'x') paint_auswahl_ausschneiden();
            else if (c == 'v') paint_auswahl_einfuegen();
            return;
        }

        return;
    }

    if (type == WM_EVENT_MOVE) {
        int32_t ox, oy;
        wm_client_offset(id, &ox, &oy);
        int32_t lx = (p1 - ox) - PAINT_CANVAS_X;
        int32_t ly = (p2 - oy) - PAINT_CANVAS_Y;

        int32_t neu_x, neu_y;
        int ueber_leinwand = (lx >= 0 && lx < PAINT_CANVAS_W &&
                              ly >= 0 && ly < PAINT_CANVAS_H);
        if (ueber_leinwand) {
            neu_x = lx;
            neu_y = ly;
        } else {
            neu_x = -1;
            neu_y = -1;
        }

        /* Zeichnen — unabhaengig davon, ob sich die Position seit dem
         * letzten Event geaendert hat (siehe unten). Ein Klick ohne
         * jede Mausbewegung (Druecken und Loslassen auf demselben
         * Pixel) muss trotzdem einen einzelnen Punkt setzen — PS/2
         * schickt bei jedem Tastenwechsel ein Paket, auch bei
         * dx=dy=0, siehe mouse.h. */
        if (mouse_button_held(MOUSE_LEFT) && ueber_leinwand) {
            switch (paint_aktuelles_werkzeug) {
                case PAINT_STIFT:
                case PAINT_PINSEL:
                case PAINT_RADIERER: {
                    uint32_t farbe = (paint_aktuelles_werkzeug == PAINT_RADIERER)
                                    ? paint_hintergrund : paint_vordergrund;
                    paint_setzen_fn setzen = (paint_aktuelles_werkzeug == PAINT_PINSEL)
                                            ? paint_pixel_pinsel_puffer_setzen
                                            : paint_pixel_puffer_setzen;
                    if (paint_stift_zieht) {
                        paint_linie(paint_stift_x, paint_stift_y, neu_x, neu_y,
                                   farbe, setzen);
                    } else {
                        setzen(neu_x, neu_y, farbe);
                        paint_stift_zieht = 1;
                    }
                    paint_stift_x = neu_x;
                    paint_stift_y = neu_y;
                    wm_mark_dirty();
                    break;
                }
                case PAINT_LINIE:
                case PAINT_RECHTECK:
                case PAINT_ELLIPSE:
                case PAINT_AUSWAHL:
                    if (!paint_form_zieht) {
                        paint_form_zieht = 1;
                        paint_form_start_x = neu_x;
                        paint_form_start_y = neu_y;
                    }
                    wm_mark_dirty();   /* Vorschau muss jeden Schritt neu */
                    break;
                default:
                    break;
            }
        } else {
            /* Maustaste nicht (mehr) gehalten, waehrend ueber der
             * Leinwand — oder Zeiger inzwischen ausserhalb. In
             * beiden Faellen: falls gerade eine Form gezogen wurde,
             * jetzt endgueltig in die Leinwand zeichnen (mit der
             * letzten gueltigen Leinwand-Position als Endpunkt, auch
             * wenn der Zeiger zwischendurch die Leinwand verlassen
             * hat). Robuster als auf die exakte Loslass-Flanke zu
             * warten: die kommt nur an, wenn der Zeiger dabei noch
             * im Client-Bereich dieses Fensters steht (siehe wm.c) —
             * sonst wuerde die Form sonst nie fertig gezeichnet. */
            if (paint_form_zieht) {
                int32_t ex = ueber_leinwand ? neu_x : paint_form_letzte_x;
                int32_t ey = ueber_leinwand ? neu_y : paint_form_letzte_y;
                switch (paint_aktuelles_werkzeug) {
                    case PAINT_LINIE:
                        paint_linie(paint_form_start_x, paint_form_start_y,
                                   ex, ey, paint_vordergrund,
                                   paint_pixel_puffer_setzen);
                        break;
                    case PAINT_RECHTECK:
                        paint_rechteck(paint_form_start_x, paint_form_start_y,
                                      ex, ey, paint_vordergrund,
                                      paint_pixel_puffer_setzen);
                        break;
                    case PAINT_ELLIPSE:
                        paint_ellipse(paint_form_start_x, paint_form_start_y,
                                     ex, ey, paint_vordergrund,
                                     paint_pixel_puffer_setzen);
                        break;
                    case PAINT_AUSWAHL: {
                        /* Kein Zeichnen — nur normalisiert merken
                         * (Start-/Endpunkt koennen in jede Richtung
                         * gezogen worden sein). Eine neue Markierung
                         * ersetzt automatisch eine alte. */
                        int32_t x0 = (paint_form_start_x < ex) ? paint_form_start_x : ex;
                        int32_t y0 = (paint_form_start_y < ey) ? paint_form_start_y : ey;
                        int32_t x1 = (paint_form_start_x > ex) ? paint_form_start_x : ex;
                        int32_t y1 = (paint_form_start_y > ey) ? paint_form_start_y : ey;
                        paint_auswahl_x0 = x0;
                        paint_auswahl_y0 = y0;
                        paint_auswahl_x1 = x1;
                        paint_auswahl_y1 = y1;
                        paint_auswahl_aktiv = 1;
                        break;
                    }
                    default:
                        break;
                }
                paint_form_zieht = 0;
                wm_mark_dirty();
            }
            paint_stift_zieht = 0;
        }

        /* Letzte gueltige Leinwand-Position merken — fuer die
         * Vorschau (paint_vorschau_zeichnen) und als Ersatz-Endpunkt
         * oben, wenn der Zeiger die Leinwand gerade verlassen hat. */
        if (ueber_leinwand) {
            paint_form_letzte_x = neu_x;
            paint_form_letzte_y = neu_y;
        }

        /* Positionsanzeige: nur bei echter Aenderung neu zeichnen —
         * sonst loest JEDE Mausbewegung eine komplette Neuzeichnung
         * der 640x480-Leinwand aus (307.200 Pixel), obwohl sich am
         * Bild nichts aendert. Bei mehreren Mausereignissen pro
         * Sekunde reicht das, um das System spuerbar auszubremsen.
         * (Faellt bei aktivem Zeichnen nicht ins Gewicht — da wurde
         * oben ohnehin schon wm_mark_dirty() aufgerufen.) */
        if (neu_x != paint_zeiger_x || neu_y != paint_zeiger_y) {
            paint_zeiger_x = neu_x;
            paint_zeiger_y = neu_y;
            wm_mark_dirty();
        }
        return;
    }

    if (type == WM_EVENT_CLICK || type == WM_EVENT_RKLICK) {
        int32_t ox, oy;
        wm_client_offset(id, &ox, &oy);
        int32_t rx = p1 - ox;
        int32_t ry = p2 - oy;

        /* Werkzeugkasten? */
        if (rx >= PAINT_TOOLBOX_X && rx < PAINT_TOOLBOX_X + PAINT_TOOLBOX_W &&
            ry >= PAINT_TOOLBOX_Y && ry < PAINT_TOOLBOX_Y + PAINT_TOOLBOX_H) {
            int spalte = (rx - PAINT_TOOLBOX_X) / PAINT_TOOL_CELL;
            int zeile  = (ry - PAINT_TOOLBOX_Y) / PAINT_TOOL_CELL;
            int index = zeile * PAINT_TOOL_COLS + spalte;
            if (index >= 0 && index < PAINT_WERKZEUG_ANZAHL) {
                if (index == (int)paint_aktuelles_werkzeug &&
                    paint_aktuelles_werkzeug == PAINT_PINSEL) {
                    /* Erneuter Klick auf das schon gewaehlte Pinsel-
                     * Werkzeug schaltet die Groesse durch — es gibt
                     * keine eigene Bedienoberflaeche dafuer (Plan
                     * nennt nur "3 Groessen", keine UI). 3→5→9→3. */
                    if (paint_pinsel_akt_groesse == 3) paint_pinsel_akt_groesse = 5;
                    else if (paint_pinsel_akt_groesse == 5) paint_pinsel_akt_groesse = 9;
                    else paint_pinsel_akt_groesse = 3;
                } else {
                    paint_aktuelles_werkzeug = (enum paint_werkzeug)index;
                }
                /* Laufenden Zeichenvorgang abbrechen (ohne die
                 * angefangene Form zu committen) — sonst wuerde ein
                 * Werkzeugwechsel mitten im Ziehen die Form mit dem
                 * NEUEN Werkzeug fertigstellen, sobald die Maustaste
                 * losgelassen wird. Das begonnene Vieleck ebenso
                 * verwerfen, eine laufende Texteingabe verwerfen
                 * (nicht committen — konsistent mit den Formen) und
                 * eine bestehende Markierung aufheben (auch ueber
                 * einen Klick auf dasselbe Werkzeug nochmal — so
                 * laesst sich eine Markierung gezielt loeschen). */
                paint_form_zieht = 0;
                paint_stift_zieht = 0;
                paint_vieleck_anzahl = 0;
                paint_text_aktiv = 0;
                paint_text_laenge = 0;
                paint_text_puffer[0] = 0;
                paint_auswahl_aktiv = 0;
                wm_mark_dirty();
            }
            return;
        }

        /* Palette? Linksklick = Vordergrund, Rechtsklick =
         * Hintergrund (Plan Abschnitt 3.2). */
        if (rx >= PAINT_TOOLBOX_X && rx < PAINT_TOOLBOX_X + PAINT_PALETTE_COLS * PAINT_PALETTE_CELL &&
            ry >= PAINT_PALETTE_Y && ry < PAINT_PALETTE_Y + PAINT_PALETTE_ROWS * PAINT_PALETTE_CELL) {
            int spalte = (rx - PAINT_TOOLBOX_X) / PAINT_PALETTE_CELL;
            int zeile  = (ry - PAINT_PALETTE_Y) / PAINT_PALETTE_CELL;
            int index = zeile * PAINT_PALETTE_COLS + spalte;
            if (index >= 0 && index < PAINT_PALETTE_ANZAHL) {
                if (type == WM_EVENT_RKLICK) {
                    paint_hintergrund = paint_palette[index];
                } else {
                    paint_vordergrund = paint_palette[index];
                }
                wm_mark_dirty();
            }
            return;
        }

        /* Leinwand: das meiste Zeichnen laeuft ueber WM_EVENT_MOVE +
         * mouse_button_held() (siehe oben) — auch der Sonderfall
         * "Klick ohne jede Bewegung" funktioniert darueber, weil
         * PS/2 bei jedem Tastenwechsel ein Paket schickt. Zwei
         * Werkzeuge brauchen aber echte Klick-Ereignisse statt
         * Ziehen: Pipette (einmaliges Abtasten) und Vieleck (Klicks
         * sammeln, kein kontinuierliches Ziehen). */
        int32_t clx = rx - PAINT_CANVAS_X;
        int32_t cly = ry - PAINT_CANVAS_Y;
        int auf_leinwand = (clx >= 0 && clx < PAINT_CANVAS_W &&
                            cly >= 0 && cly < PAINT_CANVAS_H);

        if (auf_leinwand && paint_aktuelles_werkzeug == PAINT_TEXT &&
            type == WM_EVENT_CLICK) {
            /* Falls schon eine Eingabe laeuft: erst fertigstellen
             * (in die Leinwand committen), dann sofort an der neuen
             * Stelle eine neue beginnen — wie im Original: Klick
             * woanders schliesst die vorherige Texteingabe ab. */
            if (paint_text_aktiv && paint_text_laenge > 0) {
                paint_text_zeichnen(paint_text_x, paint_text_y, paint_text_puffer,
                                   paint_vordergrund, paint_pixel_puffer_setzen);
            }
            paint_text_x = clx;
            paint_text_y = cly;
            paint_text_laenge = 0;
            paint_text_puffer[0] = 0;
            paint_text_aktiv = 1;
            wm_mark_dirty();
            return;
        }

        if (auf_leinwand && paint_aktuelles_werkzeug == PAINT_FUELLEN) {
            uint32_t farbe = (type == WM_EVENT_RKLICK)
                            ? paint_hintergrund : paint_vordergrund;
            paint_scanline_fuellen(clx, cly, farbe);
            wm_mark_dirty();
            return;
        }

        if (auf_leinwand && paint_aktuelles_werkzeug == PAINT_PIPETTE &&
            paint_leinwand) {
            uint32_t farbe = paint_leinwand[cly * PAINT_CANVAS_W + clx];
            if (type == WM_EVENT_RKLICK) {
                paint_hintergrund = farbe;
            } else {
                paint_vordergrund = farbe;
            }
            wm_mark_dirty();
            return;
        }

        if (auf_leinwand && paint_aktuelles_werkzeug == PAINT_VIELECK &&
            type == WM_EVENT_CLICK) {
            uint64_t jetzt = timer_get_ticks();
            int doppelklick = (paint_vieleck_anzahl > 0 &&
                               (jetzt - paint_vieleck_letzter_klick_tick) <
                               (uint64_t)desktop_doppelklick_zeit_lesen());

            if (doppelklick) {
                /* Schliessen: letzten Punkt mit dem ersten verbinden
                 * und alle Segmente wirklich in die Leinwand
                 * zeichnen. Die Klickposition DIESES (schliessenden)
                 * Klicks wird bewusst NICHT mehr als eigener Punkt
                 * aufgenommen — sie liegt ohnehin praktisch auf dem
                 * vorherigen Punkt (Doppelklick = zwei Klicks an
                 * fast derselben Stelle), ein zusaetzlicher Punkt
                 * wuerde optisch nichts beitragen. */
                for (int i = 0; i < paint_vieleck_anzahl - 1; i++) {
                    paint_linie(paint_vieleck_x[i], paint_vieleck_y[i],
                               paint_vieleck_x[i + 1], paint_vieleck_y[i + 1],
                               paint_vordergrund, paint_pixel_puffer_setzen);
                }
                if (paint_vieleck_anzahl >= 2) {
                    paint_linie(paint_vieleck_x[paint_vieleck_anzahl - 1],
                               paint_vieleck_y[paint_vieleck_anzahl - 1],
                               paint_vieleck_x[0], paint_vieleck_y[0],
                               paint_vordergrund, paint_pixel_puffer_setzen);
                }
                paint_vieleck_anzahl = 0;
                paint_vieleck_letzter_klick_tick = 0;
            } else {
                if (paint_vieleck_anzahl < PAINT_VIELECK_MAX_PUNKTE) {
                    paint_vieleck_x[paint_vieleck_anzahl] = clx;
                    paint_vieleck_y[paint_vieleck_anzahl] = cly;
                    paint_vieleck_anzahl++;
                }
                /* Voll? Dann bewusst keine weiteren Punkte mehr
                 * annehmen (sonst Pufferueberlauf) — die
                 * Doppelklick-Erkennung bleibt trotzdem aktiv, das
                 * Vieleck laesst sich also immer noch schliessen. */
                paint_vieleck_letzter_klick_tick = jetzt;
            }
            wm_mark_dirty();
            return;
        }

        return;
    }
}

/* ─── Datei: W95-Format laden/speichern (Schritt 7) ───
 *
 * Format wie in PHASE7_PLAN-1.md Abschnitt 4 spezifiziert: 16-Byte-
 * Kopf, dann rohe Pixeldaten. "Direkt in den Puffer lesbar, direkt
 * schreibbar — kein Parser noetig" (Plan) wird hier woertlich
 * genommen: die Pixeldaten werden 1:1 aus/in paint_leinwand
 * geschrieben/gelesen, keine Byte-fuer-Byte-Konvertierung. Nur der
 * Kopf wird bewusst Feld fuer Feld in einen eigenen Byte-Puffer
 * kopiert (memcpy je Feld an den exakten Offset) statt per Struct —
 * ein C-Struct koennte durch Alignment-Padding zusaetzliche,
 * unsichtbare Bytes einschieben und die im Plan festgelegten Offsets
 * verschieben (siehe boot_info-Warnung in den KONTEXT-Dokumenten:
 * "niemals in der Mitte erweitern", hier dasselbe Prinzip vorsorglich
 * angewandt).
 *
 * Leinwandgroesse ist weiterhin fest 640x480 (siehe Plan Abschnitt 8,
 * offener Punkt "aenderbar?" — bewusst nicht in dieser Aenderung
 * entschieden). Laden prueft Breite/Hoehe/Bits-pro-Pixel gegen die
 * eigene feste Groesse und lehnt ehrlich ab, wenn sie nicht passen,
 * statt das Bild verzerrt oder abgeschnitten darzustellen. */
#define PAINT_W95_HEADER_GROESSE 16

static int paint_datei_schreiben(const char* pfad) {
    if (!paint_leinwand) return -1;
    if (vfs_exists(pfad)) vfs_delete(pfad);
    if (vfs_create(pfad) != 0) return -1;

    int fd = vfs_open(pfad);
    if (fd < 0) return -1;

    uint8_t kopf[PAINT_W95_HEADER_GROESSE];
    kopf[0] = 'W'; kopf[1] = '9'; kopf[2] = '5'; kopf[3] = 'I';
    uint16_t version = 1;
    uint32_t breite = PAINT_CANVAS_W;
    uint32_t hoehe  = PAINT_CANVAS_H;
    memcpy(kopf + 4, &version, 2);
    memcpy(kopf + 6, &breite, 4);
    memcpy(kopf + 10, &hoehe, 4);
    kopf[14] = 32;   /* Bits pro Pixel */
    kopf[15] = 0;    /* reserviert */

    int n1 = vfs_write(fd, kopf, PAINT_W95_HEADER_GROESSE);
    size_t pixel_bytes = (size_t)PAINT_CANVAS_W * PAINT_CANVAS_H * sizeof(uint32_t);
    int n2 = vfs_write(fd, paint_leinwand, pixel_bytes);
    vfs_close(fd);

    return (n1 == PAINT_W95_HEADER_GROESSE && (size_t)n2 == pixel_bytes) ? 0 : -1;
}

static int paint_datei_laden(const char* pfad) {
    if (!paint_leinwand) return -1;

    int fd = vfs_open(pfad);
    if (fd < 0) return -1;

    uint8_t kopf[PAINT_W95_HEADER_GROESSE];
    int n1 = vfs_read(fd, kopf, PAINT_W95_HEADER_GROESSE);
    if (n1 != PAINT_W95_HEADER_GROESSE ||
        kopf[0] != 'W' || kopf[1] != '9' || kopf[2] != '5' || kopf[3] != 'I') {
        vfs_close(fd);
        return -1;   /* keine W95-Bilddatei */
    }

    uint32_t breite, hoehe;
    memcpy(&breite, kopf + 6, 4);
    memcpy(&hoehe, kopf + 10, 4);
    uint8_t bpp = kopf[14];

    if (breite != PAINT_CANVAS_W || hoehe != PAINT_CANVAS_H || bpp != 32) {
        vfs_close(fd);
        return -1;   /* Groesse/Format wird (noch) nicht unterstuetzt */
    }

    size_t pixel_bytes = (size_t)PAINT_CANVAS_W * PAINT_CANVAS_H * sizeof(uint32_t);
    int n2 = vfs_read(fd, paint_leinwand, pixel_bytes);
    vfs_close(fd);

    return ((size_t)n2 == pixel_bytes) ? 0 : -1;
}

/* Nur den Dateinamen aus paint_pfad herausschneiden — eigene Kopie
 * (dieselbe Funktion existiert in programme.c fuer Notepad, ist dort
 * aber static, siehe Kommentar am Dateianfang zu zahl_an/text_an). */
static const char* paint_dateiname_only(void) {
    int letzter_bs = -1;
    for (int i = 0; paint_pfad[i]; i++) {
        if (paint_pfad[i] == '\\') letzter_bs = i;
    }
    return &paint_pfad[letzter_bs + 1];
}

static void paint_titel_aktualisieren(void) {
    char titel[80];
    int pos = 0;
    pos = text_an(titel, pos, "Paint - ", sizeof(titel));
    text_an(titel, pos, paint_pfad[0] ? paint_dateiname_only() : "UNBENANNT.W95",
           sizeof(titel));
    wm_set_title(paint_win_id, titel);
}

static void paint_speichern_callback(int bestaetigt, const char* pfad) {
    if (paint_dialog_z && paint_dialog_z->win_id >= 0) pz = paint_dialog_z;
    if (!bestaetigt) return;

    if (paint_datei_schreiben(pfad) == 0) {
        int i = 0;
        while (pfad[i] && i < (int)sizeof(paint_pfad) - 1) { paint_pfad[i] = pfad[i]; i++; }
        paint_pfad[i] = 0;
        paint_titel_aktualisieren();
    } else {
        programm_hinweis_open("Paint", "Datei konnte nicht",
                              "gespeichert werden.", "");
    }
}

static void paint_speichern_unter(void) {
    paint_dialog_z = pz;
    dialog_datei_speichern("*.W95",
        paint_pfad[0] ? paint_dateiname_only() : "UNBENANNT.W95",
        paint_speichern_callback);
}

/* "Speichern" — schreibt direkt in paint_pfad, falls schon einmal
 * gespeichert/geladen wurde, sonst wie "Speichern unter" (Notepad-
 * Muster, siehe programme.c). Kein "ungespeicherte Aenderungen"-
 * Merker und keine Ja/Nein/Abbrechen-Abfrage wie bei Notepad — Paint
 * hat aktuell keine eigene Aenderungsverfolgung, das war nicht Teil
 * von Schritt 7 ("W95-Format laden und speichern"). Bewusste
 * Vereinfachung, keine uebersehene Luecke. */
static void paint_speichern(void) {
    if (paint_pfad[0] == 0) {
        paint_speichern_unter();
        return;
    }
    if (paint_datei_schreiben(paint_pfad) != 0) {
        programm_hinweis_open("Paint", "Datei konnte nicht",
                              "gespeichert werden.", "");
    }
}

/* Gemeinsamer Kern von "Öffnen..."-Dialog UND direktem Öffnen (vom
 * Explorer per Doppelklick, siehe programm_paint_open_pfad unten) —
 * einmal bauen, zweimal nutzen, wie schon beim Dateidialog selbst. */
static void paint_datei_oeffnen_direkt(const char* pfad) {
    if (paint_datei_laden(pfad) == 0) {
        int i = 0;
        while (pfad[i] && i < (int)sizeof(paint_pfad) - 1) { paint_pfad[i] = pfad[i]; i++; }
        paint_pfad[i] = 0;
        paint_titel_aktualisieren();
        wm_redraw_all();
    } else {
        programm_hinweis_open("Paint", "Datei konnte nicht geladen",
                              "werden - falsches Format oder", "falsche Groesse.");
    }
}

static void paint_oeffnen_callback(int bestaetigt, const char* pfad) {
    if (paint_dialog_z && paint_dialog_z->win_id >= 0) pz = paint_dialog_z;
    if (!bestaetigt) return;
    paint_datei_oeffnen_direkt(pfad);
}

static void paint_oeffnen(void) {
    paint_dialog_z = pz;
    dialog_datei_oeffnen("*.W95", paint_oeffnen_callback);
}

static void paint_neu(void) {
    paint_pfad[0] = 0;
    paint_vordergrund = 0x00000000;
    paint_hintergrund = 0x00FFFFFF;
    paint_leinwand_leeren();
    paint_titel_aktualisieren();
    wm_redraw_all();
}

/* ─── Menüleiste ───
 *
 * Rueckgaengig ist seit Schritt 4 inhaltlich moeglich (es gibt jetzt
 * etwas rueckgaengig zu machen), aber weiterhin nicht umgesetzt —
 * kein eigener Schritt im Plan dafuer vorgesehen, siehe
 * PHASE7_PLAN-1.md Abschnitt 7. */

#define PAINT_MENU_BEENDEN 1
#define PAINT_MENU_UEBER   2
#define PAINT_MENU_NEU        10
#define PAINT_MENU_OEFFNEN    11
#define PAINT_MENU_SPEICHERN  12
#define PAINT_MENU_SPEICHERN_UNTER 13
#define PAINT_MENU_DRUCKEN    14
#define PAINT_MENU_AUSSCHNEIDEN 21
#define PAINT_MENU_KOPIEREN     22
#define PAINT_MENU_EINFUEGEN    23

/* Drucken: die Leinwand wird kopiert, damit sie sich beim Zeichnen waehrend des Dialogs nicht aendert */
struct paint_druck { uint32_t* px; };
static int paint_druck_seite(void* c, int nr, uint32_t* out, int w, int h) {
    struct paint_druck* d = (struct paint_druck*)c;
    if (nr > 0 || w != PAINT_CANVAS_W || h != PAINT_CANVAS_H) return 0;
    memcpy(out, d->px, (size_t)w * (size_t)h * 4);
    return h;
}
static void paint_druck_frei(void* c) { struct paint_druck* d = (struct paint_druck*)c; if (d) { if (d->px) kfree(d->px); kfree(d); } }
static void paint_drucken(void) {
    if (!paint_leinwand) return;
    struct paint_druck* d = (struct paint_druck*)kmalloc(sizeof *d);
    if (!d) return;
    d->px = (uint32_t*)kmalloc((size_t)PAINT_CANVAS_W * PAINT_CANVAS_H * 4);
    if (!d->px) { kfree(d); programm_hinweis_open("Drucken", "Zu wenig Arbeitsspeicher fuer den Druckauftrag.", 0, 0); return; }
    memcpy(d->px, paint_leinwand, (size_t)PAINT_CANVAS_W * PAINT_CANVAS_H * 4);
    struct druck_job j; memset(&j, 0, sizeof j);
    memcpy(j.titel, "Paint", 6);
    j.seiten = 1; j.w = PAINT_CANVAS_W; j.h = PAINT_CANVAS_H; j.fn = paint_druck_seite; j.ctx = d; j.frei = paint_druck_frei;
    j.auto_quer = PAINT_CANVAS_W > PAINT_CANVAS_H;
    druckdialog_oeffnen(&j);
}

static struct wm_menubar paint_menu = {
    .menu_count = 6,
    .menus = {
        { .title = "Datei", .item_count = 8, .items = {
            { "Neu",              PAINT_MENU_NEU, 1, 0 },
            { "Oeffnen...",       PAINT_MENU_OEFFNEN, 1, 0 },
            { "Speichern",        PAINT_MENU_SPEICHERN, 1, 0 },
            { "Speichern unter...", PAINT_MENU_SPEICHERN_UNTER, 1, 0 },
            { "-",                0,  0, 0 },
            { "Drucken...",       PAINT_MENU_DRUCKEN, 1, 0 },
            { "-",                0,  0, 0 },
            { "Beenden",          PAINT_MENU_BEENDEN, 1, 0 },
        }},
        { .title = "Bearbeiten", .item_count = 4, .items = {
            { "Rueckgaengig",     20, 0, 0 },
            { "Ausschneiden",     PAINT_MENU_AUSSCHNEIDEN, 1, 0 },
            { "Kopieren",         PAINT_MENU_KOPIEREN,     1, 0 },
            { "Einfuegen",        PAINT_MENU_EINFUEGEN,    1, 0 },
        }},
        { .title = "Ansicht", .item_count = 2, .items = {
            { "Werkzeugkasten",   30, 0, 0 },
            { "Farbpalette",      31, 0, 0 },
        }},
        { .title = "Bild", .item_count = 2, .items = {
            { "Leinwandgroesse...", 40, 0, 0 },
            { "Drehen/Spiegeln",  41, 0, 0 },
        }},
        { .title = "Optionen", .item_count = 1, .items = {
            { "Attribute...",     50, 0, 0 },
        }},
        { .title = "?", .item_count = 1, .items = {
            { "Ueber Paint",      PAINT_MENU_UEBER, 1, 0 },
        }}
    }
};

static void paint_menu_click(int win_id, int item_id) {
    extern void programm_about_open(void);
    paint_waehle(win_id);

    if (item_id == PAINT_MENU_BEENDEN) {
        if (paint_leinwand) { kfree(paint_leinwand); paint_leinwand = 0; }
        { int zid_ = win_id; paint_win_id = -1; wm_destroy_window(zid_); }
    } else if (item_id == PAINT_MENU_UEBER) {
        programm_about_open();
    } else if (item_id == PAINT_MENU_AUSSCHNEIDEN) {
        paint_auswahl_ausschneiden();
    } else if (item_id == PAINT_MENU_KOPIEREN) {
        paint_auswahl_kopieren();
    } else if (item_id == PAINT_MENU_EINFUEGEN) {
        paint_auswahl_einfuegen();
    } else if (item_id == PAINT_MENU_NEU) {
        paint_neu();
    } else if (item_id == PAINT_MENU_OEFFNEN) {
        paint_oeffnen();
    } else if (item_id == PAINT_MENU_SPEICHERN) {
        paint_speichern();
    } else if (item_id == PAINT_MENU_SPEICHERN_UNTER) {
        paint_speichern_unter();
    } else if (item_id == PAINT_MENU_DRUCKEN) {
        paint_drucken();
    }
}

void programm_paint_open(void) {
    struct paint_z* z = 0;
    for (int i = 0; i < PAINT_FENSTER_MAX; i++) if (paint_slots[i].win_id < 0) { z = &paint_slots[i]; break; }
    if (!z) {
        programm_hinweis_open("Paint", "Es sind schon 4 Fenster offen",
                              "(mehr gibt es nicht).", "");
        return;
    }
    pz = z;
    paint_leinwand = 0;

    if (!paint_leinwand) {
        paint_leinwand = (uint32_t*)kmalloc(
            (size_t)PAINT_CANVAS_W * PAINT_CANVAS_H * sizeof(uint32_t));
        if (!paint_leinwand) {
            /* Echter, bisher uebersehener Bug: diese eine Allokation
             * ist mit ~1,2 MB die mit Abstand groesste einzelne
             * Heap-Anfrage im ganzen Projekt (der 4-MB-Heap ist zu
             * diesem Zeitpunkt schon durch Task-Stacks/andere
             * Programme vorbelastet) — schlug sie fehl, wurde das
             * Fenster BISHER trotzdem geoeffnet, mit einer dauerhaft
             * kaputten (NULL) Leinwand. Die meisten Zeichenfunktionen
             * pruefen zwar einzeln auf NULL, aber ein kaputt
             * geoeffnetes Fenster ist trotzdem der falsche Zustand —
             * jetzt ehrlich abbrechen, wie beim Fuellen-Werkzeug
             * (siehe paint_scanline_fuellen()) schon vorgemacht. */
            programm_hinweis_open("Paint",
                "Nicht genug freier Speicher, um Paint", "zu oeffnen.", "");
            return;
        }
    }
    paint_vordergrund = 0x00000000;
    paint_hintergrund = 0x00FFFFFF;
    paint_aktuelles_werkzeug = PAINT_STIFT;
    paint_zeiger_x = -1;
    paint_zeiger_y = -1;
    paint_stift_zieht = 0;
    paint_stift_x = -1;
    paint_stift_y = -1;
    paint_form_zieht = 0;
    paint_form_start_x = -1;
    paint_form_start_y = -1;
    paint_form_letzte_x = -1;
    paint_form_letzte_y = -1;
    paint_vieleck_anzahl = 0;
    paint_vieleck_letzter_klick_tick = 0;
    paint_pinsel_akt_groesse = 3;
    paint_text_aktiv = 0;
    paint_text_laenge = 0;
    paint_text_puffer[0] = 0;
    paint_text_x = -1;
    paint_text_y = -1;
    paint_auswahl_aktiv = 0;
    paint_auswahl_x0 = -1;
    paint_auswahl_y0 = -1;
    paint_auswahl_x1 = -1;
    paint_auswahl_y1 = -1;
    paint_pfad[0] = 0;
    paint_leinwand_leeren();

    int versatz = (int)(z - paint_slots) * 28;
    int neu_id = wm_create_window("Paint - UNBENANNT.W95", 100 + versatz, 40 + versatz,
                                  PAINT_W, PAINT_H, 0);
    z->win_id = neu_id;   /* nicht ueber das Makro: wm_create_window kann pz wechseln */
    pz = z;
    if (neu_id < 0 && z->leinwand) { kfree(z->leinwand); z->leinwand = 0; }
    if (neu_id >= 0) {
        wm_set_menubar(neu_id, &paint_menu, paint_menu_click);
        wm_set_paint_callback(neu_id, paint_paint);
        wm_set_event_callback(neu_id, paint_event);
        wm_redraw_all();
    }
}

/* Vom Explorer per Doppelklick auf eine .W95-Datei aufgerufen (siehe
 * explorer.c). Kein "ungespeicherte Aenderungen?"-Schutz — Paint hat
 * generell keine Aenderungsverfolgung (siehe Schritt-7-Kommentar bei
 * paint_speichern()), das gilt hier konsequent genauso, nicht nur
 * beim eigenen Oeffnen-Menuepunkt. */
void programm_paint_open_pfad(const char* pfad) {
    for (int i = 0; i < PAINT_FENSTER_MAX; i++) {
        if (paint_slots[i].win_id >= 0 && strcmp(paint_slots[i].pfad, pfad) == 0) {
            wm_focus_window(paint_slots[i].win_id);
            return;
        }
    }
    int vorher = -1;
    for (int i = 0; i < PAINT_FENSTER_MAX; i++) if (paint_slots[i].win_id < 0) vorher = i;
    if (vorher < 0) { programm_paint_open(); return; }   /* Hinweis: schon 4 offen */
    programm_paint_open();
    if (pz->win_id < 0) return;                         /* Speicher knapp: schon gemeldet */
    paint_datei_oeffnen_direkt(pfad);
}
