/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
#include "richtlinien.h"
#include "dateisuche.h"
#include "sprache.h"
#include "widgets.h"
#include "wm.h"
#include "framebuffer.h"
#include "vfs.h"
#include "explorer.h"
#include "string.h"
#include "timer.h"

/*
 * Siehe dateisuche.h fuer die Architektur-Begruendung. Struktur/Stil
 * angelehnt an dialog.c (Oeffnen/Speichern-Dialog) — dieselbe
 * Kombination aus wg_liste + wg_textfeld + wg_knopf, hier aber ohne
 * Ordner-Navigation, dafuer mit rekursiver Suche.
 */

#define DATEISUCHE_MAX_TREFFER 200
#define DATEISUCHE_MAX_TIEFE   8
#define DS_W 380
#define DS_H 340

struct ds_treffer {
    char pfad[VFS_MAX_PATH];
    int  ist_ordner;
};

static int ds_win_id = -1;
WM_ID_REG(ds_win_id)
static struct wg_textfeld ds_begriff_feld;
static char ds_suchbegriff_klein[64];

static struct ds_treffer ds_treffer[DATEISUCHE_MAX_TREFFER];
static const char* ds_treffer_zeilen[DATEISUCHE_MAX_TREFFER];
static int ds_treffer_anzahl = 0;
static struct wg_liste ds_liste;

static char ds_status[64] = "";

static uint64_t ds_letzter_klick_tick = 0;
static int      ds_letzter_klick_index = -1;

/* ─── Hilfsfunktionen (bewusst lokal dupliziert, siehe installer_copy.c
 * fuer dieselbe Begruendung: kein sprintf()/strcasecmp() in diesem
 * Freestanding-Kernel, ein neuer projektweiter Helfer nur fuer eine
 * einzelne Stelle waere Overkill) ─── */

static int ds_text_an(char* buf, int pos, const char* t, int max) {
    t = tr(t);
    while (*t && pos < max - 1) buf[pos++] = *t++;
    buf[pos] = 0;
    return pos;
}

static int ds_zahl_an(char* buf, int pos, int wert, int max) {
    char ziffern[12];
    int zi = 0;
    if (wert == 0) ziffern[zi++] = '0';
    while (wert > 0 && zi < (int)sizeof(ziffern)) {
        ziffern[zi++] = (char)('0' + (wert % 10));
        wert /= 10;
    }
    while (zi > 0 && pos < max - 1) buf[pos++] = ziffern[--zi];
    buf[pos] = 0;
    return pos;
}

static char ds_klein(char c) {
    if (c >= 'A' && c <= 'Z') return (char)(c - 'A' + 'a');
    return c;
}

/* Klein/Gross-unabhaengiger Teilstring-Test: enthaelt "name" den
 * (bereits kleingeschriebenen) Suchbegriff? Leerer Suchbegriff trifft
 * bewusst NICHT (sonst wuerde ein versehentlicher Klick auf "Suchen"
 * ohne Eingabe die komplette Platte auflisten). */
static int ds_enthaelt(const char* name, const char* suchbegriff_klein) {
    int nlen = (int)strlen(name);
    int slen = (int)strlen(suchbegriff_klein);
    if (slen == 0) return 0;
    if (slen > nlen) return 0;

    for (int i = 0; i + slen <= nlen; i++) {
        int j = 0;
        for (; j < slen; j++) {
            if (ds_klein(name[i + j]) != suchbegriff_klein[j]) break;
        }
        if (j == slen) return 1;
    }
    return 0;
}

/* Wie installer_copy.c:unterpfad() — "ordner" + "\" + "name" von Hand
 * zusammensetzen (kein sprintf()). */
static void ds_unterpfad(const char* ordner, const char* name, char* out) {
    int p = 0;
    while (ordner[p] && p < VFS_MAX_PATH - 2) { out[p] = ordner[p]; p++; }
    if (p > 0 && out[p - 1] != '\\') out[p++] = '\\';
    int i = 0;
    while (name[i] && p < VFS_MAX_PATH - 2) out[p++] = name[i++];
    out[p] = 0;
}

/* Letztes Pfadsegment (Dateiname) — fuer den Endungsvergleich in
 * explorer_datei_oeffnen(), der Pfad UND Name getrennt erwartet. */
static const char* ds_dateiname(const char* voller_pfad) {
    const char* letzter = voller_pfad;
    for (const char* p = voller_pfad; *p; p++) {
        if (*p == '\\') letzter = p + 1;
    }
    return letzter;
}

/* Rekursiv unter "ordner" suchen — Tiefe/Trefferzahl beide begrenzt
 * (siehe dateisuche.h). Reihenfolge: erst gegen den Suchbegriff
 * pruefen, DANACH (bei Ordnern) hinabsteigen — ein Ordner, der selbst
 * passt, wird also mitsamt seinem Inhalt weiter durchsucht. */
static void ds_durchsuchen(const char* ordner, int tiefe) {
    if (tiefe > DATEISUCHE_MAX_TIEFE) return;
    if (ds_treffer_anzahl >= DATEISUCHE_MAX_TREFFER) return;

    int dh = vfs_opendir(ordner);
    if (dh < 0) return;

    struct vfs_dirent e;
    while (ds_treffer_anzahl < DATEISUCHE_MAX_TREFFER && vfs_readdir(dh, &e) == 0) {
        if (strcmp(e.name, ".") == 0 || strcmp(e.name, "..") == 0) continue;

        char unter[VFS_MAX_PATH];
        ds_unterpfad(ordner, e.name, unter);

        if (ds_enthaelt(e.name, ds_suchbegriff_klein)) {
            struct ds_treffer* t = &ds_treffer[ds_treffer_anzahl];
            ds_text_an(t->pfad, 0, unter, (int)sizeof(t->pfad));
            t->ist_ordner = (e.attributes & VFS_ATTR_DIRECTORY) ? 1 : 0;
            ds_treffer_anzahl++;
        }

        if (e.attributes & VFS_ATTR_DIRECTORY) {
            ds_durchsuchen(unter, tiefe + 1);
        }
    }
    vfs_closedir(dh);
}

static void ds_suche_ausfuehren(void) {
    if (ds_begriff_feld.laenge == 0) {
        ds_text_an(ds_status, 0, "Bitte einen Suchbegriff eingeben.", sizeof(ds_status));
        wm_mark_dirty();
        return;
    }

    ds_treffer_anzahl = 0;
    ds_text_an(ds_suchbegriff_klein, 0, ds_begriff_feld.text, sizeof(ds_suchbegriff_klein));
    for (int i = 0; ds_suchbegriff_klein[i]; i++) ds_suchbegriff_klein[i] = ds_klein(ds_suchbegriff_klein[i]);

    /* Bewusst nur C: (siehe dateisuche.h) — startet an der Wurzel,
     * findet also auch Ordner selbst, nicht nur ihren Inhalt. */
    ds_durchsuchen("C:\\", 0);

    for (int i = 0; i < ds_treffer_anzahl; i++) ds_treffer_zeilen[i] = ds_treffer[i].pfad;
    wg_liste_init(&ds_liste, ds_treffer_zeilen, ds_treffer_anzahl);
    ds_letzter_klick_index = -1;
    ds_letzter_klick_tick = 0;

    int p = 0;
    if (ds_treffer_anzahl == 0) {
        p = ds_text_an(ds_status, p, "Keine Treffer.", sizeof(ds_status));
    } else {
        p = ds_zahl_an(ds_status, p, ds_treffer_anzahl, sizeof(ds_status));
        p = ds_text_an(ds_status, p, " Treffer", sizeof(ds_status));
        if (ds_treffer_anzahl >= DATEISUCHE_MAX_TREFFER) {
            ds_text_an(ds_status, p, " (weitere nicht angezeigt).", sizeof(ds_status));
        } else {
            ds_text_an(ds_status, p, ".", sizeof(ds_status));
        }
    }
    wm_mark_dirty();
}

static void ds_treffer_oeffnen(int index) {
    if (index < 0 || index >= ds_treffer_anzahl) return;
    const char* pfad = ds_treffer[index].pfad;
    if (ds_treffer[index].ist_ordner) {
        explorer_open_bei(pfad);
    } else {
        explorer_datei_oeffnen(pfad, ds_dateiname(pfad));
    }
}

/* ─── Zeichnen/Ereignisse ─── */

static void ds_paint(int id, uint32_t x, uint32_t y, uint32_t w, uint32_t h) {
    (void)id;

    fb_fill_rect(x, y, w, h, WG_HINTERGRUND);

    wg_text(x + 8, y + 6, "Suchbegriff:", 0);
    wg_textfeld_zeichnen(&ds_begriff_feld, x + 8, y + 22, w - 100);
    wg_knopf(x + (int32_t)w - 84, y + 21, 76, WG_KNOPF_H, "Suchen", 0, 1);

    wg_text(x + 8, y + 52, ds_status, 0);

    wg_liste_zeichnen(&ds_liste, x + 8, y + 68, w - 16, h - 84);
}

static void ds_event(int id, int type, int p1, int p2) {
    if (type == WM_EVENT_CLOSE) {
        wm_destroy_window(id);
        ds_win_id = -1;
        return;
    }

    if (type == WM_EVENT_KEY) {
        int r = wg_textfeld_taste(&ds_begriff_feld, (char)p1);
        if (r == 2) {
            ds_suche_ausfuehren();
        } else if (r == 1) {
            wm_mark_dirty();
        }
        return;
    }

    if (type != WM_EVENT_CLICK) return;

    int32_t ox, oy;
    wm_client_offset(id, &ox, &oy);
    int32_t rx = p1 - ox;
    int32_t ry = p2 - oy;

    int32_t cx, cy; uint32_t cw, ch;
    wm_get_client_rect(id, &cx, &cy, &cw, &ch);
    (void)cx; (void)cy;

    if (wg_textfeld_getroffen(8, 22, cw - 100, rx, ry)) {
        ds_begriff_feld.aktiv = 1;
        wm_mark_dirty();
        return;
    }

    if (wg_knopf_getroffen((int32_t)cw - 84, 21, 76, WG_KNOPF_H, rx, ry)) {
        ds_suche_ausfuehren();
        return;
    }

    int getroffen = wg_liste_klick(&ds_liste, 8, 68, cw - 16, ch - 84, rx, ry);
    if (getroffen >= 0) {
        uint64_t jetzt = timer_get_ticks();
        int doppelklick = (ds_letzter_klick_index == getroffen &&
                           (jetzt - ds_letzter_klick_tick) < 80);

        if (doppelklick) {
            ds_treffer_oeffnen(getroffen);
            ds_letzter_klick_index = -1;
            ds_letzter_klick_tick = 0;
        } else {
            ds_letzter_klick_index = getroffen;
            ds_letzter_klick_tick = jetzt;
        }
        wm_mark_dirty();
        return;
    }
}

void dateisuche_open(void) {
    if (!richtlinie_erlaubt(RL_KEINE_SUCHE)) return;
    if (ds_win_id >= 0) {
        wm_destroy_window(ds_win_id);
        ds_win_id = -1;
    }

    wg_textfeld_init(&ds_begriff_feld, "");
    ds_begriff_feld.aktiv = 1;
    ds_treffer_anzahl = 0;
    wg_liste_init(&ds_liste, ds_treffer_zeilen, 0);
    ds_status[0] = 0;
    ds_letzter_klick_index = -1;
    ds_letzter_klick_tick = 0;

    ds_win_id = wm_create_window("Suchen", 140, 60, DS_W, DS_H, 0);
    if (ds_win_id >= 0) {
        wm_set_paint_callback(ds_win_id, ds_paint);
        wm_set_event_callback(ds_win_id, ds_event);
    }
}
