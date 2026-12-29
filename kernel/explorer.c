/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
#include "systemklaenge.h"
#include "explorer.h"
#include "telefon_einbau.h"
#include "drucker_ui.h"
#include "paket.h"
#include "batch.h"
#include "schutz.h"
#include "sprache.h"
#include "programme.h"
#include "wm.h"
#include "vfs.h"
#include "heap.h"
#include "framebuffer.h"
#include "font.h"
#include "string.h"
#include "timer.h"
#include "serial.h"
#include "desktop.h"
#include "elf.h"
#include "tempordner.h"
#include "paint.h"
#include "clipboard.h"
#include "keyboard.h"
#include "medienwiedergabe.h"
#include "videoplayer.h"
#include "dateisuche.h"
#include "widgets.h"
#include "mouse.h"
#include "config.h"
#include "auswahlrahmen.h"
#include "oeffnen_mit.h"
#include "schnellstart.h"
#include "symbole.h"
#include "blockdev.h"

/* WM-Konstanten (müssen mit wm.c übereinstimmen) */
#define BORDER_W   3
#define TITLEBAR_H 18

/*
 * Win95 Explorer
 *
 * Einfache Dateiliste mit Icons:
 *   [Ordner-Icon] Ordnername
 *   [Datei-Icon]  Dateiname.ext    Größe
 *
 * ── Mehrere Fenster gleichzeitig ──
 * Bis zu EXPLORER_MAX_FENSTER Instanzen koennen gleichzeitig offen
 * sein, jede mit eigenem Pfad/Auswahl/Scroll-Zustand (struct
 * explorer_instanz, Array statt einzelner globaler Variablen). Alle
 * Callbacks (Paint/Event/Menue) bekommen die Fenster-ID vom WM
 * mitgeliefert und finden darueber per instanz_von_id() ihre
 * Instanz — das ist der einzige Umbau, den es dafuer brauchte, die
 * oeffentliche API (explorer_open/explorer_open_bei) blieb gleich.
 *
 * Eine Ausnahme bleiben bewusst globale, EINZELNE Variablen:
 * kontext_eintrag/kontext_instanz und dialog_ziel. Grund: das
 * Kontextmenue (wm_kontext_*) und der Eingabedialog
 * (programm_eingabe_open) sind selbst systemweite Singletons — es
 * kann ohnehin immer nur eins gleichzeitig offen sein, egal von
 * welcher Instanz aus geoeffnet. Sie brauchen also keinen Platz im
 * Instanz-Array, nur einen Merker, welche Instanz sie geoeffnet hat.
 *
 * ── Mehrfachauswahl ──
 * ausgewaehlt[] ist eine Markierung pro Eintrag (0/1). selected_entry
 * bleibt daneben bestehen, jetzt als "Anker/Ziel fuer Einzelaktionen":
 * Ausgangspunkt fuer Shift-Bereichsauswahl, und das, was Umbenennen/
 * Eigenschaften/Oeffnen (alle nur fuer GENAU einen Eintrag sinnvoll)
 * anfassen. Kopieren/Ausschneiden/Loeschen wirken dagegen immer auf
 * die GESAMTE Markierung in ausgewaehlt[].
 */

#define EXPLORER_MAX_FENSTER 4
/* Nov 2026: Die Liste waechst mit dem Ordner (vorher fest 512 Eintraege - groessere Ordner wurden still abgeschnitten).
 * Obergrenze nur gegen Speichermangel; ein FAT32-Ordner hat ohnehin hoechstens 65536 Eintraege. Wird sie erreicht, sagt
 * die letzte Zeile es offen. */
#define EXPLORER_MAX_ENTRIES 131072
#define ENTRY_HEIGHT 18   /* Dez 2026: 16x16-Symbol mit je 1 Pixel Luft oben/unten */
#define EX_TEXT_X    22   /* Name rechts vom Symbol (vorher 18 bei 10-Pixel-Symbolen) */

struct explorer_instanz {
    int      in_use;
    int      win_id;
    char     pfad[260];

    struct vfs_dirent* entries;            /* kapazitaet Eintraege (kmalloc), waechst beim Laden */
    int      kapazitaet;
    int      entry_count;
    int      scroll_offset;
    int      sb_versatz;                   /* >=0: Schieber der Bildlaufleiste wird gerade gezogen (Griffversatz), sonst -1 */
    int      selected_entry;               /* Anker, siehe oben */
    uint8_t* ausgewaehlt;                  /* je Eintrag, gleiche Kapazitaet */
    struct auswahlrahmen ar;               /* Auswahlrechteck (Koordinaten: x Client-lokal, y im Listeninhalt, d.h. inkl. gescrollter Zeilen) */
    uint8_t* ar_basis;                     /* Markierung vor dem Rechteck (bleibt mit Strg bestehen) */
    uint8_t* symbol;                       /* je Eintrag: Symbolcode (0 = noch nicht ermittelt), siehe ex_symbol_code() */
    char     sym_prog[8][160];             /* Programmpfade fuer Symbolcodes 100..107 (gemerkte/Paket-Zuordnungen) */
    int      sym_prog_n;

    /* Fuer echte, zeitbasierte Doppelklick-Erkennung — dasselbe
     * Muster wie bei Desktop-Icons (desktop.c) und der Dateiliste
     * im Dateidialog (dialog.c). */
    int      letzter_klick_index;
    uint64_t letzter_klick_tick;

    /* Arbeitsplatz: Platz je Laufwerk (Index = Eintrag), beim Laden bzw. Aktualisieren (F5) ermittelt */
    uint8_t  lw_platz_ok[8];
    uint64_t lw_gesamt[8];
    uint64_t lw_frei[8];

    uint32_t stand;                        /* vfs_aenderungen beim letzten Laden */
    uint64_t stand_tick;
};

static struct explorer_instanz instanzen[EXPLORER_MAX_FENSTER];

/* Platz fuer mindestens n Eintraege schaffen (Inhalt bleibt). 0 = ok, -1 = kein Speicher. */
static int eintraege_platz(struct explorer_instanz* ist, int n) {
    if (n <= ist->kapazitaet) return 0;
    int neu = ist->kapazitaet ? ist->kapazitaet : 256;
    while (neu < n) neu *= 2;
    if (neu > EXPLORER_MAX_ENTRIES) neu = EXPLORER_MAX_ENTRIES;
    if (neu < n) return -1;
    struct vfs_dirent* e = (struct vfs_dirent*)kmalloc((size_t)neu * sizeof(struct vfs_dirent));
    uint8_t* a = (uint8_t*)kmalloc((size_t)neu);
    uint8_t* b = (uint8_t*)kmalloc((size_t)neu);
    uint8_t* sy = (uint8_t*)kmalloc((size_t)neu);
    if (!e || !a || !b || !sy) { if (e) kfree(e); if (a) kfree(a); if (b) kfree(b); if (sy) kfree(sy); return -1; }
    memset(a, 0, (size_t)neu); memset(b, 0, (size_t)neu); memset(sy, 0, (size_t)neu);
    if (ist->entries) {
        memcpy(e, ist->entries, (size_t)ist->kapazitaet * sizeof(struct vfs_dirent));
        memcpy(a, ist->ausgewaehlt, (size_t)ist->kapazitaet);
        memcpy(b, ist->ar_basis, (size_t)ist->kapazitaet);
        memcpy(sy, ist->symbol, (size_t)ist->kapazitaet);
        kfree(ist->entries); kfree(ist->ausgewaehlt); kfree(ist->ar_basis); kfree(ist->symbol);
    }
    ist->entries = e; ist->ausgewaehlt = a; ist->ar_basis = b; ist->symbol = sy; ist->kapazitaet = neu;
    return 0;
}
static void eintraege_frei(struct explorer_instanz* ist) {
    if (ist->entries) kfree(ist->entries);
    if (ist->ausgewaehlt) kfree(ist->ausgewaehlt);
    if (ist->ar_basis) kfree(ist->ar_basis);
    if (ist->symbol) kfree(ist->symbol);
    ist->entries = 0; ist->ausgewaehlt = 0; ist->ar_basis = 0; ist->symbol = 0; ist->kapazitaet = 0; ist->entry_count = 0;
}

static struct explorer_instanz* instanz_von_id(int id) {
    for (int i = 0; i < EXPLORER_MAX_FENSTER; i++) {
        if (instanzen[i].in_use && instanzen[i].win_id == id) return &instanzen[i];
    }
    return 0;
}

static void auswahl_leeren(struct explorer_instanz* ist) {
    if (ist->ausgewaehlt) memset(ist->ausgewaehlt, 0, (size_t)ist->kapazitaet);
}

static int auswahl_anzahl(struct explorer_instanz* ist) {
    int n = 0;
    for (int i = 0; i < ist->entry_count; i++) if (ist->ausgewaehlt[i]) n++;
    return n;
}

/* ── Auswahlrechteck ──
 * Zeilen sind volle Breite; als "Eintrag" zaehlt fuer das Rechteck nur, was man sieht: Symbol und Name (max. 24 Zeichen).
 * Ein Klick rechts vom Namen oder auf freie Flaeche unter den Eintraegen beginnt ein Rechteck (siehe auswahlrahmen.h). */
static int ex_ar_name_breite(const struct vfs_dirent* e) {
    int n = (int)strlen(e->name);
    if (n > 24) n = 24;
    return EX_TEXT_X + n * FONT_WIDTH + 2;
}
static int ex_ist_punktname(const struct vfs_dirent* e) {
    return e->name[0] == '.' && (e->name[1] == 0 || (e->name[1] == '.' && e->name[2] == 0));
}
static void ex_ar_auswahl(struct explorer_instanz* ist) {
    for (int i = 0; i < ist->entry_count; i++) {
        int t = !ex_ist_punktname(&ist->entries[i]) &&
                ar_trifft(&ist->ar, 0, i * ENTRY_HEIGHT, ex_ar_name_breite(&ist->entries[i]), ENTRY_HEIGHT);
        ist->ausgewaehlt[i] = (uint8_t)(t || (ist->ar.strg && ist->ar_basis[i]));
    }
}
static void ex_alles_markieren(struct explorer_instanz* ist) {
    for (int i = 0; i < ist->entry_count; i++) ist->ausgewaehlt[i] = !ex_ist_punktname(&ist->entries[i]);
}
/* Auswahlrechteck zeichnen (Windows-10/11-Stil), an den Listenrand beschnitten. Wird die Taste nicht mehr
 * gehalten (z.B. ausserhalb des Fensters losgelassen), endet das Rechteck hier. */
static void ex_ar_zeichnen(struct explorer_instanz* ist, int px, int list_y, int list_h, int list_w) {
    if (!ist->ar.aktiv) return;
    if (!mouse_button_held(MOUSE_LEFT)) { ar_abbrechen(&ist->ar); return; }
    int rx, ry, rw, rh;
    ar_rechteck(&ist->ar, &rx, &ry, &rw, &rh);
    int ox = px + rx, oy = list_y + ry - ist->scroll_offset * ENTRY_HEIGHT;
    fb_auswahl_rechteck(ox, oy, rw, rh, px, list_y, list_w, list_h);
}


/* ── Papierkorb-Kopfleiste ──
 * Im Wurzelordner des Papierkorbs sitzt unter der Pfadleiste eine
 * Knopfleiste (2x2 Knoepfe), sonst nichts. Alle Hoehenangaben der Liste
 * laufen deshalb ueber explorer_kopf_h(). */
#define PAPIERKORB_PFAD "C:\\PAPIERKORB"
#define PK_LEISTE_H 56
#define PK_KNOPF_W  196
enum { PK_K_WIEDERHERST = 0, PK_K_ALLE_WIEDERHERST, PK_K_ENDGUELTIG, PK_K_LEEREN, PK_K_ANZAHL };
static const char* pk_knopf_text[PK_K_ANZAHL] = {
    "Wiederherstellen", "Alle wiederherstellen", "Endgueltig loeschen", "Papierkorb leeren"
};

/* 1, wenn pfad genau der Papierkorb-Wurzelordner ist (mit/ohne '\\' am Ende). */
static int explorer_ist_pk_wurzel(const char* pfad) {
    int i = 0;
    for (; PAPIERKORB_PFAD[i]; i++) if (pfad[i] != PAPIERKORB_PFAD[i]) return 0;
    return pfad[i] == 0 || (pfad[i] == '\\' && pfad[i + 1] == 0);
}

static int explorer_kopf_h(const struct explorer_instanz* ist) {
    return 22 + ((ist && explorer_ist_pk_wurzel(ist->pfad)) ? PK_LEISTE_H : 0);
}

/* Knopf i: Position (Client-lokal, Ursprung = Oberkante Pfadleiste). */
static void pk_knopf_geom(int i, int32_t* x, int32_t* y) {
    *x = 4 + (i % 2) * (PK_KNOPF_W + 6);
    *y = 22 + 4 + (i / 2) * (WG_KNOPF_H + 2);
}

/* ── Bildlauf ──
 * Die Liste zeigt ENTRY_HEIGHT hohe Zeilen unter der 22 px hohen Pfadleiste; rechts sitzt
 * eine Bildlaufleiste (WG_ROLLBALKEN_B breit). Alle Koordinaten hier CLIENT-lokal
 * (Zeichenursprung = Client + 2, siehe wm.c on_paint(cx + 2, ...)). */
static void explorer_sb_geom(int id, int32_t* sx, int32_t* sy, uint32_t* sh, int* sichtbar) {
    int32_t cx, cy; uint32_t cw, ch;
    wm_get_client_rect(id, &cx, &cy, &cw, &ch);
    int kopf = explorer_kopf_h(instanz_von_id(id));
    int32_t lh = (int32_t)ch - 4 - kopf;
    if (lh < 0) lh = 0;
    *sx = (int32_t)cw - 4 - WG_ROLLBALKEN_B + 2;
    *sy = 2 + kopf;
    *sh = (uint32_t)lh;
    *sichtbar = lh / ENTRY_HEIGHT;
    if (*sichtbar < 1) *sichtbar = 1;
}

static void explorer_scroll_begrenzen(struct explorer_instanz* ist, int sichtbar) {
    int max = ist->entry_count - sichtbar;
    if (max < 0) max = 0;
    if (ist->scroll_offset > max) ist->scroll_offset = max;
    if (ist->scroll_offset < 0) ist->scroll_offset = 0;
}

/* Einträge laden */
/* Sentinel-Pfad fuer die "Arbeitsplatz"-Ansicht (Laufwerksliste,
 * siehe explorer_load_dir()/explorer_arbeitsplatz_oeffnen() unten) —
 * beginnt bewusst NICHT mit einem Laufwerksbuchstaben+":", damit er
 * niemals mit einem echten Pfad kollidieren kann (jeder echte Pfad
 * hat entweder "X:" davor oder wird von resolve_path() auf C:
 * zurueckfallen gelassen — dieser Sentinel wird von vfs_opendir() nie
 * zu Gesicht bekommen, explorer_load_dir() faengt ihn vorher ab). */
#define EXPLORER_ARBEITSPLATZ_PFAD "\\ARBEITSPLATZ"

/* Bytes -> "12,3 MB" / "840 KB" / "1,5 GB" (eine Nachkommastelle, ohne sprintf). */
static void groesse_text(uint64_t b, char* out) {
    const char* einheit; uint64_t zehntel;
    if (b >= (1ull << 30))      { einheit = " GB"; zehntel = (b * 10 + (1ull << 29)) >> 30; }
    else if (b >= (1ull << 20)) { einheit = " MB"; zehntel = (b * 10 + (1ull << 19)) >> 20; }
    else                        { einheit = " KB"; zehntel = ((b + 512) / 1024) * 10; }
    char z[24]; int n = 0;
    uint64_t ganz = zehntel / 10;
    if (ganz == 0) z[n++] = '0';
    while (ganz) { z[n++] = (char)('0' + ganz % 10); ganz /= 10; }
    int p = 0;
    while (n) out[p++] = z[--n];
    if (einheit[1] != 'K') { out[p++] = ','; out[p++] = (char)('0' + zehntel % 10); }
    for (int i = 0; einheit[i]; i++) out[p++] = einheit[i];
    out[p] = 0;
}

/* "X:\\" = Wurzel eines Laufwerks (dort gibt es in FAT kein "..", der Explorer fuegt eines ein: zurueck zur Laufwerksuebersicht). */
static int explorer_ist_laufwerkswurzel(const char* p) {
    return p[0] && p[1] == ':' && p[2] == '\\' && p[3] == 0;
}

extern volatile uint32_t vfs_aenderungen;
static void explorer_load_dir(struct explorer_instanz* ist) {
    ist->stand = vfs_aenderungen; ist->stand_tick = timer_get_ticks();
    if (ist->symbol) memset(ist->symbol, 0, (size_t)ist->kapazitaet);   /* Symbole neu ermitteln (beim Zeichnen) */
    ist->sym_prog_n = 0;
    ist->entry_count = 0;
    ist->selected_entry = -1;
    ist->scroll_offset = 0;
    ist->sb_versatz = -1;
    ar_abbrechen(&ist->ar);
    ist->letzter_klick_index = -1;   /* neuer Ordner — alter Klick-Index waere zufaellig */
    auswahl_leeren(ist);

    if (strcmp(ist->pfad, EXPLORER_ARBEITSPLATZ_PFAD) == 0) {
        /* "Arbeitsplatz": keine echte vfs_opendir()-Abfrage, sondern
         * eine synthetische Liste aus vfs_laufwerke_auflisten() — wie
         * bei Windows' "Dieser PC" sind das keine echten
         * Verzeichniseintraege. */
        char buchstaben[8];
        int n = vfs_laufwerke_auflisten(buchstaben, (int)(sizeof(buchstaben)));
        for (int i = 0; i < n && eintraege_platz(ist, ist->entry_count + 2) == 0; i++) {
            struct vfs_dirent* e = &ist->entries[ist->entry_count++];
            e->name[0] = buchstaben[i];
            e->name[1] = ':';
            e->name[2] = 0;
            e->attributes = VFS_ATTR_DIRECTORY;
            e->size = 0;
            e->date = 0;
            e->time = 0;
            if (i < 8) {
                ist->lw_platz_ok[i] = vfs_laufwerk_platz(buchstaben[i], &ist->lw_gesamt[i], &ist->lw_frei[i]) == 0;
            }
        }
        return;
    }

    int dh = vfs_opendir(ist->pfad);
    if (dh < 0) {
        /* Kein Dateisystem — Demo-Einträge zeigen */
        if (eintraege_platz(ist, 2) != 0) return;
        int o = 0;
        if (explorer_ist_laufwerkswurzel(ist->pfad)) {   /* z.B. A: ohne Diskette: trotzdem zurueck zur Laufwerksuebersicht */
            memset(&ist->entries[0], 0, sizeof ist->entries[0]);
            strcpy(ist->entries[0].name, "..");
            ist->entries[0].attributes = VFS_ATTR_DIRECTORY;
            o = 1;
        }
        strcpy(ist->entries[o].name, "(Kein Dateisystem)");
        ist->entries[o].attributes = 0;
        ist->entries[o].size = 0;
        ist->entry_count = o + 1;
        return;
    }

    int abgeschnitten = 0;
    while (1) {
        if (eintraege_platz(ist, ist->entry_count + 3) != 0) { abgeschnitten = 1; break; }   /* +2: ".." und Hinweiszeile */
        if (vfs_readdir(dh, &ist->entries[ist->entry_count]) != 0) break;
        /* "." überspringen */
        if (strcmp(ist->entries[ist->entry_count].name, ".") == 0) continue;
        ist->entry_count++;
    }

    vfs_closedir(dh);

    if (explorer_ist_laufwerkswurzel(ist->pfad)) {
        int hat = 0;
        for (int i = 0; i < ist->entry_count; i++) if (strcmp(ist->entries[i].name, "..") == 0) { hat = 1; break; }
        if (!hat && eintraege_platz(ist, ist->entry_count + 1) == 0) {
            for (int i = ist->entry_count; i > 0; i--) ist->entries[i] = ist->entries[i - 1];
            memset(&ist->entries[0], 0, sizeof ist->entries[0]);
            strcpy(ist->entries[0].name, "..");
            ist->entries[0].attributes = VFS_ATTR_DIRECTORY;
            ist->entry_count++;
        }
    }
    if (abgeschnitten && ist->entry_count < ist->kapazitaet) {   /* ehrlich sagen statt still abschneiden */
        struct vfs_dirent* e = &ist->entries[ist->entry_count++];
        memset(e, 0, sizeof *e);
        strcpy(e->name, "(Weitere Eintraege - zu viele fuer den Speicher, dir in der Eingabeaufforderung zeigt alle)");
    }
}

/* Symbole (Dez 2026): 16x16 aus symbole.c, je Dateityp - siehe ex_symbol_code()/ex_symbol_zeichnen() weiter unten. */
static void ex_symbol_zeichnen(struct explorer_instanz* ist, int idx, int32_t x, int32_t y);

/* Pfad-Leiste zeichnen */
static void draw_path_bar(uint32_t x, uint32_t y, uint32_t w, const char* pfad) {
    pfad = tr(pfad);
    fb_fill_rect(x, y, w, 20, 0x00FFFFFF);
    fb_draw_hline(x, y, w, 0x00808080);
    fb_draw_hline(x, y + 19, w, 0x00FFFFFF);
    fb_draw_vline(x, y, 20, 0x00808080);
    fb_draw_vline(x + w - 1, y, 20, 0x00FFFFFF);

    /* Pfad anzeigen */
    font_text_fb(x + 4, y + 2, pfad, 0x00000000, -1, 0, (int)(w / FONT_WIDTH - 1));
}

/* Anderswo wurden Dateien angelegt, geloescht oder umbenannt: Liste neu lesen, Markierung und Rollstand behalten */
static void explorer_nachladen(struct explorer_instanz* ist) {
    if (ist->stand == vfs_aenderungen || timer_get_ticks() - ist->stand_tick < 100) return;
    if (ist->ar.aktiv || ist->sb_versatz >= 0 || strcmp(ist->pfad, EXPLORER_ARBEITSPLATZ_PFAD) == 0) return;
    static char markiert[32][VFS_MAX_NAME];
    int n = 0, rollen = ist->scroll_offset, anker = ist->selected_entry;
    char ankername[VFS_MAX_NAME]; ankername[0] = 0;
    if (anker >= 0 && anker < ist->entry_count) strcpy(ankername, ist->entries[anker].name);
    for (int i = 0; i < ist->entry_count && n < 32; i++) if (ist->ausgewaehlt[i]) strcpy(markiert[n++], ist->entries[i].name);
    explorer_load_dir(ist);
    for (int i = 0; i < ist->entry_count; i++) {
        for (int k = 0; k < n; k++) if (strcmp(ist->entries[i].name, markiert[k]) == 0) { ist->ausgewaehlt[i] = 1; break; }
        if (ankername[0] && strcmp(ist->entries[i].name, ankername) == 0) ist->selected_entry = i;
    }
    ist->scroll_offset = rollen < ist->entry_count ? rollen : 0;
}

static void explorer_paint(int id, uint32_t x, uint32_t y,
                           uint32_t w, uint32_t h) {
    struct explorer_instanz* ist = instanz_von_id(id);
    if (!ist) return;
    explorer_nachladen(ist);

    /* Pfad-Leiste */
    /* Pfad-Leiste — Sonderfall Arbeitsplatz-Sentinel, siehe
     * explorer_open_bei() fuer denselben Gedanken beim Fenstertitel. */
    if (strcmp(ist->pfad, EXPLORER_ARBEITSPLATZ_PFAD) == 0) {
        draw_path_bar(x, y, w, "Arbeitsplatz");
    } else {
        draw_path_bar(x, y, w, ist->pfad);
    }

    /* Dateiliste */
    int kopf = explorer_kopf_h(ist);
    uint32_t list_y = y + (uint32_t)kopf;
    uint32_t list_h = h - (uint32_t)kopf;

    /* Papierkorb-Wurzel: Knopfleiste */
    if (explorer_ist_pk_wurzel(ist->pfad)) {
        int mit_auswahl = 0, mit_eintraegen = 0;
        for (int i = 0; i < ist->entry_count; i++) {
            if (strcmp(ist->entries[i].name, ".") == 0 || strcmp(ist->entries[i].name, "..") == 0) continue;
            mit_eintraegen = 1;
            if (ist->ausgewaehlt[i]) mit_auswahl = 1;
        }
        fb_fill_rect(x, y + 22, w, PK_LEISTE_H, WG_HINTERGRUND);
        for (int k = 0; k < PK_K_ANZAHL; k++) {
            int32_t kx, ky;
            pk_knopf_geom(k, &kx, &ky);
            int aktiv = (k == PK_K_WIEDERHERST || k == PK_K_ENDGUELTIG) ? mit_auswahl : mit_eintraegen;
            wg_knopf((int32_t)x + kx, (int32_t)y + ky, PK_KNOPF_W, WG_KNOPF_H, pk_knopf_text[k], 0, aktiv);
        }
    }
    uint32_t visible_rows = list_h / ENTRY_HEIGHT;
    if (visible_rows < 1) visible_rows = 1;
    explorer_scroll_begrenzen(ist, (int)visible_rows);

    /* Links die Liste, rechts die Bildlaufleiste — ab hier ist "w" die Listenbreite. */
    uint32_t gesamt_w = w;
    if (w > WG_ROLLBALKEN_B + 40) w -= WG_ROLLBALKEN_B;
    fb_fill_rect(x, list_y, gesamt_w, list_h, 0x00FFFFFF);
    wg_rollbalken_zeichnen((int32_t)(x + w), (int32_t)list_y, list_h,
                           ist->entry_count, (int)visible_rows, ist->scroll_offset);

    /* Ausgeschnittene Eintraege werden gedimmt dargestellt (wie im
     * echten Windows) — jeder Eintrag, dessen voller Pfad gerade in
     * der (moeglicherweise mehrteiligen) Ausschneiden-Auswahl der
     * Zwischenablage steckt. */
    int schnitt_aktiv = clipboard_datei_ist_ausschneiden();
    int schnitt_anzahl = schnitt_aktiv ? clipboard_datei_anzahl() : 0;

    for (uint32_t i = 0; i < visible_rows && (int)(i + ist->scroll_offset) < ist->entry_count; i++) {
        int idx = i + ist->scroll_offset;
        struct vfs_dirent* e = &ist->entries[idx];

        uint32_t ey = list_y + i * ENTRY_HEIGHT;

        /* Selektion — jetzt fuer beliebig viele Eintraege */
        if (ist->ausgewaehlt[idx]) {
            fb_fill_rect(x, ey, w, ENTRY_HEIGHT, 0x00000080);  /* Blau */
        }

        uint32_t text_color = ist->ausgewaehlt[idx] ? 0x00FFFFFF : 0x00000000;

        if (schnitt_anzahl > 0) {
            char voller[260];
            int p = 0;
            while (ist->pfad[p] && p < 200) { voller[p] = ist->pfad[p]; p++; }
            if (p > 0 && voller[p - 1] != '\\') voller[p++] = '\\';
            int ni = 0;
            while (e->name[ni] && p < 258) voller[p++] = e->name[ni++];
            voller[p] = 0;

            for (int k = 0; k < schnitt_anzahl; k++) {
                const char* cp = clipboard_datei_pfad(k);
                if (cp && strcmp(voller, cp) == 0) {
                    text_color = 0x00808080;   /* Grau — "wird verschoben" */
                    break;
                }
            }
        }

        /* Symbol (16x16) */
        ex_symbol_zeichnen(ist, idx, (int32_t)x + 2, (int32_t)ey + (ENTRY_HEIGHT - 16) / 2);

        /* Name — auf 24 Zeichen begrenzt, damit rechts Platz
         * fuer Groesse und Datum bleibt */
        int tx = x + EX_TEXT_X;
        font_text_fb(tx, ey + 1, e->name, text_color, -1, 0, 24);

        /* ── Groesse und Datum ──
         * Ordner bekommen statt einer Groesse den Vermerk <DIR>,
         * wie unter DOS. */
        {
            char rechts[32];
            int p = 0;

            if (strcmp(ist->pfad, EXPLORER_ARBEITSPLATZ_PFAD) == 0) {
                /* Laufwerk: "x frei von y" und ein Belegungsbalken. Ohne Zahlen (Netzlaufwerk, Lesefehler)
                 * steht das ehrlich da, statt etwas zu erfinden. */
                if (idx < 8 && ist->lw_platz_ok[idx]) {
                    char a[24], b[24];
                    groesse_text(ist->lw_frei[idx], a);
                    groesse_text(ist->lw_gesamt[idx], b);
                    const char* t1 = a; while (*t1) rechts[p++] = *t1++;
                    const char* t2 = tr(" frei von "); while (*t2) rechts[p++] = *t2++;
                    t1 = b; while (*t1) rechts[p++] = *t1++;

                    uint32_t bx = x + EX_TEXT_X + 4 * FONT_WIDTH, bw = 90, bh = 10, by = ey + 4;
                    uint64_t g = ist->lw_gesamt[idx], f = ist->lw_frei[idx];
                    uint64_t belegt = g > f ? g - f : 0;
                    uint32_t fuell = g ? (uint32_t)(belegt * bw / g) : 0;
                    if (belegt > 0 && fuell == 0) fuell = 1;
                    int voll = (f == 0) || (g && f * 10 < g);   /* weniger als 10 % frei */
                    if (voll) { const char* t3 = tr(f == 0 ? " - voll" : " - fast voll"); while (*t3) rechts[p++] = *t3++; }
                    fb_fill_rect(bx, by, bw, bh, 0x00FFFFFF);
                    fb_fill_rect(bx, by, fuell, bh, voll ? 0x000000FF : 0x00800000);
                    fb_draw_rect(bx, by, bw, bh, 0x00808080);
                } else {
                    const char* d = tr("Platz unbekannt");
                    while (*d) rechts[p++] = *d++;
                }
            } else if (e->attributes & VFS_ATTR_DIRECTORY) {
                const char* d = "<DIR>";
                while (*d) rechts[p++] = *d++;
            } else {
                /* Groesse in Bytes, ab 1024 in KB */
                uint64_t groesse = e->groesse;   /* 64 Bit: exFAT-Dateien ueber 4 GB */
                const char* einheit = "";

                if (groesse >= 1024) {
                    groesse = (groesse + 512) / 1024;
                    einheit = " KB";
                }

                char ziffern[24];
                int n = 0;
                if (groesse == 0) ziffern[n++] = '0';
                while (groesse > 0 && n < 23) {
                    ziffern[n++] = (char)('0' + groesse % 10);
                    groesse /= 10;
                }
                for (int k = n - 1; k >= 0; k--) rechts[p++] = ziffern[k];
                while (*einheit) rechts[p++] = *einheit++;
            }
            rechts[p] = 0;

            /* Rechtsbuendig ausrichten */
            int rx_pos = x + (int)w - 12 - p * FONT_WIDTH;

            font_text_fb(rx_pos, ey + 1, rechts, text_color, -1, 0, -1);
        }
    }

    ex_ar_zeichnen(ist, (int)x, (int)list_y, (int)list_h, (int)w);
}

/* ── Datum/Uhrzeit fuer "Eigenschaften" ──
 * FAT-Datum/-Zeit in lesbaren Text umwandeln — Bitlayout exakt wie
 * beim Schreiben in fat32.c:fat_now(): Datum Bit 15-9 Jahr seit 1980,
 * 8-5 Monat, 4-0 Tag; Zeit Bit 15-11 Stunde, 10-5 Minute (Sekunden
 * werden nur mit halber Aufloesung gespeichert und hier nicht
 * gebraucht). Kein sprintf() in diesem Freestanding-Kernel, daher
 * von Hand zusammengesetzt. */
static int ziffer2_an(char* out, int pos, int n) {
    out[pos++] = (char)('0' + ((n / 10) % 10));
    out[pos++] = (char)('0' + (n % 10));
    return pos;
}

static void fat_datum_formatieren(uint16_t datum, uint16_t zeit, char* out) {
    int jahr  = ((datum >> 9) & 0x7F) + 1980;
    int monat = (datum >> 5) & 0x0F;
    int tag   = datum & 0x1F;
    int std   = (zeit >> 11) & 0x1F;
    int min   = (zeit >> 5) & 0x3F;

    int p = 0;
    p = ziffer2_an(out, p, tag);
    out[p++] = '.';
    p = ziffer2_an(out, p, monat);
    out[p++] = '.';
    out[p++] = (char)('0' + (jahr / 1000) % 10);
    out[p++] = (char)('0' + (jahr / 100) % 10);
    out[p++] = (char)('0' + (jahr / 10) % 10);
    out[p++] = (char)('0' + jahr % 10);
    out[p++] = ' ';
    out[p++] = ' ';
    p = ziffer2_an(out, p, std);
    out[p++] = ':';
    p = ziffer2_an(out, p, min);
    out[p] = 0;
}

/* ── Kontextmenue ── */
#define EXK_OEFFNEN       1
#define EXK_LOESCHEN      2
#define EXK_EIGENSCH      3
#define EXK_UMBENENNEN    4
#define EXK_NEU_ORDNER    5
#define EXK_NEU_DATEI     6
#define EXK_AKTUALIS      7
#define EXK_KOPIEREN      8
#define EXK_AUSSCHNEIDEN  9
#define EXK_EINFUEGEN     10
#define EXK_WIEDERHERST   11
#define EXK_ALLE_WIEDERHERST 12
#define EXK_ENDGUELTIG    13
#define EXK_PK_LEEREN     14
#define EXK_VIRENSCAN     15
#define EXK_OEFFNEN_MIT   16
#define EXK_DRUCKEN       40
#define EXK_ZIP_PACKEN    41   /* Dez 2026: markierte Dateien/Ordner als ZIP packen (Programm Archive) */
static void explorer_datei_drucken(const char* voller_pfad, const char* name);
static int explorer_druckart(const char* name);
#define EXK_SCHNELLSTART  17
#define EXK_DESKTOP_VK    18
#define EXK_FORMATIEREN   42   /* nur auf Laufwerken im Arbeitsplatz */

/* Singletons, siehe Erklaerung am Dateianfang: das Kontextmenue und
 * der Eingabedialog gibt es je nur EINMAL im ganzen System, egal von
 * welcher Explorer-Instanz aus geoeffnet — deshalb reicht hier ein
 * einzelner Merker statt eines Feldes pro Instanz. */
static int kontext_eintrag = -1;
static struct explorer_instanz* kontext_instanz = 0;
static struct explorer_instanz* dialog_ziel = 0;

/* Vollen Pfad zu einem Eintrag zusammensetzen */
static void pfad_zu_eintrag(struct explorer_instanz* ist, int idx, char* out) {
    int p = 0;
    while (ist->pfad[p] && p < 200) { out[p] = ist->pfad[p]; p++; }
    if (p > 0 && out[p-1] != '\\') out[p++] = '\\';
    for (int i = 0; ist->entries[idx].name[i] && p < 258; i++) {
        out[p++] = ist->entries[idx].name[i];
    }
    out[p] = 0;
}

/* Pfad im aktuellen Ordner fuer einen neuen Namen */
static void pfad_im_ordner(struct explorer_instanz* ist, const char* name, char* out) {
    int p = 0;
    while (ist->pfad[p] && p < 200) { out[p] = ist->pfad[p]; p++; }
    if (p > 0 && out[p-1] != '\\') out[p++] = '\\';
    for (int i = 0; name[i] && p < 258; i++) out[p++] = name[i];
    out[p] = 0;
}

/* ── Rueckrufe fuer den Eingabedialog ──
 * Nutzen dialog_ziel statt eines Parameters, da programm_eingabe_open()
 * dem Rueckruf keine eigene Kontext-Adresse mitgeben kann (es ist selbst
 * ein Singleton-Dialog — siehe Kommentar oben). */

static void neuer_ordner_angelegt(const char* name) {
    extern void programm_hinweis_open(const char*, const char*,
                                      const char*, const char*);
    serial_debug_print("[explorer] neuer_ordner_angelegt() aufgerufen.\n");
    if (!dialog_ziel) return;
    char pfad[260];
    pfad_im_ordner(dialog_ziel, name, pfad);

    if (vfs_exists(pfad)) {
        programm_hinweis_open("Neuer Ordner",
                              "Ein Eintrag mit diesem Namen",
                              "gibt es hier bereits.", "");
        return;
    }

    if (vfs_mkdir(pfad) == 0) {
        explorer_load_dir(dialog_ziel);
        wm_mark_dirty();
    } else {
        programm_hinweis_open("Neuer Ordner",
                              "Der Ordner konnte nicht angelegt",
                              "werden.",
                              "Ist Schreiben freigeschaltet?");
    }
}

static void neue_datei_angelegt(const char* name) {
    extern void programm_hinweis_open(const char*, const char*,
                                      const char*, const char*);
    if (!dialog_ziel) return;
    char pfad[260];
    pfad_im_ordner(dialog_ziel, name, pfad);

    if (vfs_exists(pfad)) {
        programm_hinweis_open("Neue Datei",
                              "Ein Eintrag mit diesem Namen",
                              "gibt es hier bereits.", "");
        return;
    }

    if (vfs_create(pfad) == 0) {
        explorer_load_dir(dialog_ziel);
        wm_mark_dirty();
    } else {
        programm_hinweis_open("Neue Datei",
                              "Die Datei konnte nicht angelegt",
                              "werden.",
                              "Ist Schreiben freigeschaltet?");
    }
}

/* ── Warnstufen fuer Systempfade (siehe schutz.c) ──
 * Loeschen (auch in den Papierkorb), Einfuegen/Ausschneiden und Umbenennen
 * fragen nach, wenn Kernel, Bootprogramm oder Systemordner betroffen sind.
 * Die Rueckfrage ist asynchron: Zustand merken, im Callback dieselbe Aktion
 * mit ex_frei=1 erneut ausfuehren. */
static void explorer_kontext_gewaehlt(int id);
static void explorer_einfuegen(struct explorer_instanz* ist);
static void umbenannt(const char* neuer_name);
static int  ex_frei = 0;
static int  ex_win = -1;
static int  ex_aktion = 0;          /* 0 Loeschen, 1 Einfuegen, 2 Umbenennen */
static char ex_name[260];

static void ex_weiter(int ok) {
    struct explorer_instanz* ist = instanz_von_id(ex_win);
    int akt = ex_aktion;
    ex_win = -1;
    if (!ok || !ist) return;
    kontext_instanz = ist;
    ex_frei = 1;
    if (akt == 0) explorer_kontext_gewaehlt(EXK_LOESCHEN);
    else if (akt == 1) explorer_einfuegen(ist);
    else { dialog_ziel = ist; umbenannt(ex_name); }
    ex_frei = 0;
}

/* 1 = Rueckfrage laeuft (Aufrufer bricht ab), 0 = weiter. */
static int ex_schutz(struct explorer_instanz* ist, int aktion, const char* pfad) {
    if (ex_frei) { ex_frei = 0; return 0; }
    if (!schutz_betroffen(pfad)) return 0;
    ex_win = ist->win_id;
    ex_aktion = aktion;
    schutz_pruefen(SCHUTZ_AENDERN, pfad, 0, ex_weiter);
    return 1;
}

static void umbenannt(const char* neuer_name) {
    extern void programm_hinweis_open(const char*, const char*,
                                      const char*, const char*);

    if (!dialog_ziel) return;
    if (kontext_eintrag < 0 || kontext_eintrag >= dialog_ziel->entry_count) return;

    char alt[260], neu_pfad[260];
    pfad_zu_eintrag(dialog_ziel, kontext_eintrag, alt);
    pfad_im_ordner(dialog_ziel, neuer_name, neu_pfad);

    {
        int sa = schutz_betroffen(alt), sn = schutz_betroffen(neu_pfad);
        int k = 0;
        while (neuer_name[k] && k < (int)sizeof(ex_name) - 1) { ex_name[k] = neuer_name[k]; k++; }
        ex_name[k] = 0;
        if (ex_schutz(dialog_ziel, 2, sa || !sn ? alt : neu_pfad)) return;
    }

    if (vfs_exists(neu_pfad)) {
        programm_hinweis_open("Umbenennen",
                              "Ein Eintrag mit diesem Namen",
                              "gibt es hier bereits.", "");
        return;
    }

    /*
     * Echtes Umbenennen: Es wird nur der Verzeichniseintrag
     * geaendert. Frueher wurde hier kopiert und geloescht — das
     * funktionierte bei Ordnern gar nicht und scheiterte bei
     * grossen Dateien, wenn der Platz knapp war.
     */
    if (vfs_rename(alt, neuer_name) == 0) {
        explorer_load_dir(dialog_ziel);
        wm_mark_dirty();
    } else {
        programm_hinweis_open("Umbenennen",
                              "Der Name konnte nicht geaendert",
                              "werden.",
                              "Ist Schreiben freigeschaltet?");
    }
}

/* ── Papierkorb ──
 * "Loeschen" legt Eintraege von jetzt an im Papierkorb ab statt sie
 * sofort zu vernichten — ausser man loescht bereits INNERHALB des
 * Papierkorbs selbst, dann ist es das gewollte endgueltige Leeren.
 * Der Papierkorb-Ordner selbst wird in desktop.c angelegt (beim
 * ersten Oeffnen des Icons); hier wird nur noch hineinverschoben. */
static int explorer_pfad_ist_papierkorb(const char* pfad) {
    /* Praefix-Vergleich, mit oder ohne abschliessenden Backslash. */
    int i = 0;
    for (; PAPIERKORB_PFAD[i]; i++) {
        if (pfad[i] != PAPIERKORB_PFAD[i]) return 0;
    }
    return (pfad[i] == 0 || pfad[i] == '\\');
}

/* Freien Zielnamen in `ordner` (ohne abschliessenden '\\') finden — bei
 * Namenskollision wird "(1)", "(2)", ... vor die Dateiendung eingefuegt
 * (bzw. ans Ende bei Namen ohne Punkt). Schreibt "" nach out, wenn nach
 * 100 Versuchen (praktisch nie) immer noch kein Name frei ist. */
static void ziel_frei_im_ordner(const char* ordner, const char* name, char* out) {
    char basis[200];
    char endung[64];
    int nlen = (int)strlen(name);
    int punkt = -1;

    for (int i = nlen - 1; i >= 0; i--) {
        if (name[i] == '.') { punkt = i; break; }
    }

    if (punkt > 0) {   /* > 0, nicht >= 0 — ".BASHRC"-artige Namen bleiben ganz Basis */
        int bp = 0;
        for (int i = 0; i < punkt && bp < 199; i++) basis[bp++] = name[i];
        basis[bp] = 0;
        int ep = 0;
        for (int i = punkt; name[i] && ep < 63; i++) endung[ep++] = name[i];
        endung[ep] = 0;
    } else {
        int bp = 0;
        for (int i = 0; name[i] && bp < 199; i++) basis[bp++] = name[i];
        basis[bp] = 0;
        endung[0] = 0;
    }

    for (int n = 0; n < 100; n++) {
        char kandidat[220];
        int p = 0;
        for (int i = 0; basis[i] && p < 200; i++) kandidat[p++] = basis[i];
        if (n > 0) {
            kandidat[p++] = '(';
            if (n >= 10) kandidat[p++] = (char)('0' + (n / 10) % 10);
            kandidat[p++] = (char)('0' + n % 10);
            kandidat[p++] = ')';
        }
        for (int i = 0; endung[i] && p < 216; i++) kandidat[p++] = endung[i];
        kandidat[p] = 0;

        char voller[260];
        int q = 0;
        for (int i = 0; ordner[i] && q < 240; i++) voller[q++] = ordner[i];
        voller[q++] = '\\';
        for (int i = 0; kandidat[i] && q < 258; i++) voller[q++] = kandidat[i];
        voller[q] = 0;

        if (!vfs_exists(voller)) { strcpy(out, voller); return; }
    }

    out[0] = 0;   /* aufgegeben — extrem unwahrscheinlich */
}

static void papierkorb_ziel_frei_machen(const char* name, char* out) {
    ziel_frei_im_ordner(PAPIERKORB_PFAD, name, out);
}

/* ── Kopieren / Ausschneiden / Einfuegen ──
 * Wirken auf die GESAMTE aktuelle Markierung (ausgewaehlt[]), nicht
 * nur auf einen Eintrag — siehe Erklaerung am Dateianfang. Die
 * Zwischenablage selbst (clipboard.c) merkt sich nur die Quellpfade;
 * das eigentliche Kopieren passiert erst beim Einfuegen
 * (vfs_kopieren_baum), rekursiv fuer Ordner. */

static void explorer_auswahl_kopieren(struct explorer_instanz* ist, int ausschneiden) {
    if (!ist) return;

    clipboard_dateien_start(ausschneiden);

    for (int i = 0; i < ist->entry_count; i++) {
        if (!ist->ausgewaehlt[i]) continue;
        struct vfs_dirent* e = &ist->entries[i];
        if (strcmp(e->name, ".") == 0 || strcmp(e->name, "..") == 0) continue;

        char pfad[260];
        pfad_zu_eintrag(ist, i, pfad);
        clipboard_datei_hinzufuegen(pfad, e->name,
                                    (e->attributes & VFS_ATTR_DIRECTORY) ? 1 : 0);
    }
    wm_mark_dirty();   /* fuer die Grau-Darstellung bei Ausschneiden */
}

/* "Als ZIP packen...": die markierten Eintraege als Liste (ein voller Pfad je Zeile) in den TEMP-Ordner schreiben und das
 * Programm Archive mit "/PACKEN:<Liste>" starten. Das Packen selbst (Ziel waehlen, Fortschritt, Abbrechen) macht Archive. */
static void explorer_auswahl_zip(struct explorer_instanz* ist) {
    extern void programm_hinweis_open(const char*, const char*, const char*, const char*);
    if (!ist) return;
    char liste[200];
    temp_ordner_fuer("\\Programme\\ARCHIV.ELF", liste, 180);
    int n = (int)strlen(liste);
    const char* name = "\\~ZIPLISTE.TXT"; while (*name && n < 198) liste[n++] = *name++; liste[n] = 0;
    vfs_delete(liste);
    if (vfs_create(liste) != 0) { programm_hinweis_open("Explorer", "Die Liste fuer das Packen liess sich", "im TEMP-Ordner nicht anlegen.", liste); return; }
    int fd = vfs_open(liste);
    if (fd < 0) return;
    int anzahl = 0;
    for (int i = 0; i < ist->entry_count; i++) {
        if (!ist->ausgewaehlt[i]) continue;
        if (strcmp(ist->entries[i].name, ".") == 0 || strcmp(ist->entries[i].name, "..") == 0) continue;
        char pfad[260];
        pfad_zu_eintrag(ist, i, pfad);
        vfs_write(fd, pfad, strlen(pfad));
        vfs_write(fd, "\r\n", 2);
        anzahl++;
    }
    vfs_close(fd);
    if (!anzahl) { vfs_delete(liste); return; }
    char arg[220] = "/PACKEN:";
    n = (int)strlen(arg); for (int i = 0; liste[i] && n < 218; i++) arg[n++] = liste[i]; arg[n] = 0;
    int r = elf_load_and_run_arg("\\Programme\\ARCHIV.ELF", "\\Programme\\ARCHIV.ELF", arg);
    if (r < 0) programm_hinweis_open("Explorer", "Das Programm Archive liess sich nicht starten.", elf_fehlertext(r), "\\Programme\\ARCHIV.ELF");
}
static void explorer_einfuegen_innen(struct explorer_instanz* ist);
static void explorer_einfuegen(struct explorer_instanz* ist) { wm_warten_beginn(); explorer_einfuegen_innen(ist); wm_warten_ende(); }
static void explorer_einfuegen_innen(struct explorer_instanz* ist) {
    extern void programm_hinweis_open(const char*, const char*,
                                      const char*, const char*);
    if (!ist || !clipboard_ist_datei()) return;

    int anzahl = clipboard_datei_anzahl();
    int ausschneiden = clipboard_datei_ist_ausschneiden();
    {
        char zp[260];
        pfad_im_ordner(ist, "X", zp);
        const char* grund = zp;
        if (!schutz_betroffen(zp) && ausschneiden) {
            for (int i = 0; i < anzahl; i++) {
                const char* q = clipboard_datei_pfad(i);
                if (q && schutz_betroffen(q)) { grund = q; break; }
            }
        }
        if (ex_schutz(ist, 1, grund)) return;
    }
    int fehler = 0;
    int uebersprungen = 0;
    int mindestens_eine_geklappt = 0;
    vfs_pruef_fehler_anzahl = 0;

    /* Vorher pruefen, ob der Platz auf dem Ziellaufwerk reicht. Ist es nicht so, wird NICHTS begonnen:
     * ein halb kopierter Rest auf einer vollen Partition hilft niemandem. Reicht der Platz nicht, sagen
     * wir genau wieviel gebraucht wird und wieviel frei ist. Bei Ausschneiden wird erst kopiert und dann
     * die Quelle geloescht, der Platz wird also tatsaechlich zeitweise doppelt gebraucht. Ist der Platz
     * unbekannt (z.B. Netzlaufwerk), wird nicht geprueft. */
    {
        uint64_t frei;
        int cl = 0;
        char ziel0[260];
        pfad_im_ordner(ist, "X", ziel0);
        if (vfs_platz_fuer_pfad(ziel0, &frei) == 0) {
            char lw = (ziel0[0] && ziel0[1] == ':') ? ziel0[0] : 'C';
            cl = vfs_laufwerk_cluster(lw);
            uint64_t bedarf = 0;
            for (int i = 0; cl > 0 && i < anzahl; i++) {
                const char* q = clipboard_datei_pfad(i);
                const char* nm = clipboard_datei_name(i);
                if (!q || !nm) continue;
                char z[260];
                pfad_im_ordner(ist, nm, z);
                if (strcmp(q, z) == 0 || vfs_exists(z)) continue;
                bedarf += vfs_baum_bedarf(q, (uint32_t)cl);
            }
            if (cl > 0 && bedarf > frei) {
                static char z2[48], z3[48];
                char a[24], b[24];
                groesse_text(bedarf, a);
                groesse_text(frei, b);
                int p = 0; const char* t = "Benoetigt: ";
                while (*t) z2[p++] = *t++;
                for (int k = 0; a[k]; k++) z2[p++] = a[k];
                z2[p] = 0;
                p = 0; t = "Frei auf dem Ziellaufwerk: ";
                while (*t) z3[p++] = *t++;
                for (int k = 0; b[k]; k++) z3[p++] = b[k];
                z3[p] = 0;
                programm_hinweis_open("Einfuegen",
                                      "Nicht genug Platz - es wurde nichts kopiert.",
                                      z2, z3);
                return;
            }
        }
    }

    /* Bewusst EIN Durchlauf, pro Eintrag Kopieren-dann-sofort-
     * Loeschen-bei-Ausschneiden — nicht zwei Durchlaeufe mit
     * Loeschen am Ende. Ein zweiter, nachtraeglicher Loesch-Durchlauf
     * muesste an vfs_exists(ziel) erkennen, ob eine Kopie "seine"
     * war — das waere falsch, sobald ein Ziel schon VORHER (uebersprungen)
     * existierte, und wuerde dann faelschlich die Quelle loeschen,
     * obwohl gar nichts verschoben wurde. */
    vfs_zu_gross_fuer_ziel = 0;
    for (int i = 0; i < anzahl; i++) {
        const char* quelle = clipboard_datei_pfad(i);
        const char* name = clipboard_datei_name(i);
        if (!quelle || !name) continue;

        char ziel[260];
        pfad_im_ordner(ist, name, ziel);

        if (strcmp(quelle, ziel) == 0) continue;   /* gleiche Stelle — nichts zu tun */

        if (vfs_exists(ziel)) { uebersprungen++; continue; }

        /* Ausschneiden auf demselben Laufwerk: nur den Eintrag umhaengen (sofort, kein doppelter Platz) */
        if (ausschneiden && vfs_verschieben(quelle, ziel) == 0) { mindestens_eine_geklappt = 1; continue; }

        if (vfs_kopieren_baum(quelle, ziel) != 0) { fehler++; continue; }

        mindestens_eine_geklappt = 1;
        if (ausschneiden) vfs_loeschen_baum(quelle);
    }

    if (ausschneiden && fehler == 0 && uebersprungen == 0) {
        /* Alles verschoben — die Zwischenablage zeigt jetzt auf
         * nicht mehr existierende Quellen, also leeren. Blieb etwas
         * uebrig (Fehler/Konflikt), bleibt sie absichtlich gefuellt,
         * damit ein erneuter Versuch moeglich ist. */
        clipboard_leeren();
    }

    if (mindestens_eine_geklappt) {
        explorer_load_dir(ist);
    }
    wm_mark_dirty();
    if (vfs_zu_gross_fuer_ziel) {
        programm_hinweis_open("Einfuegen", "Mindestens eine Datei ist groesser als 4 GB.",
                              "Das Ziellaufwerk (FAT32) kann solche Dateien",
                              "nicht speichern - sie wurde nicht kopiert.");
        return;
    }

    /* Nur eine Feststellung, keine Handlungsanweisung: Zielplatte jetzt fast voll? */
    if (fehler == 0 && mindestens_eine_geklappt && ist->pfad[0] && ist->pfad[1] == ':') {
        uint64_t gs = 0, fr = 0;
        if (vfs_laufwerk_platz(ist->pfad[0], &gs, &fr) == 0 && gs && fr * 10 < gs) {
            static char pz[48], pa[24], pb[24];
            groesse_text(fr, pa); groesse_text(gs, pb);
            int k = 0; const char* t;
            t = "Laufwerk "; while (*t) pz[k++] = *t++;
            pz[k++] = ist->pfad[0]; t = ": ist jetzt fast voll."; while (*t) pz[k++] = *t++; pz[k] = 0;
            static char pl[64];
            k = 0;
            t = pa; while (*t) pl[k++] = *t++;
            t = " frei von "; while (*t) pl[k++] = *t++;
            t = pb; while (*t) pl[k++] = *t++;
            pl[k] = 0;
            if (fr * 10 < gs && fehler == 0 && uebersprungen == 0)
                programm_hinweis_open("Einfuegen", pz, pl, "");
        }
    }

    if (fehler > 0 || uebersprungen > 0) {
        if (uebersprungen > 0 && fehler == 0) {
            programm_hinweis_open("Einfuegen",
                                  uebersprungen == 1
                                      ? "Ein Name gab es hier schon -"
                                      : "Manche Namen gab es hier schon -",
                                  "diese wurden uebersprungen.", "");
        } else if (vfs_kopie_pruefen && vfs_pruef_fehler_anzahl > 0) {
            static char pf[80];
            int k = 0;
            const char* pre = "Abweichung: ";
            while (pre[k]) { pf[k] = pre[k]; k++; }
            const char* d = vfs_pruef_fehler_datei;
            int dl = (int)strlen(d), st = dl > 60 ? dl - 60 : 0;
            while (d[st] && k < 78) pf[k++] = d[st++];
            pf[k] = 0;
            programm_hinweis_open("Einfuegen",
                                  "Eine Kopie stimmte nicht mit dem",
                                  "Original ueberein und wurde entfernt.", pf);
        } else {
            programm_hinweis_open("Einfuegen",
                                  "Nicht alles konnte eingefuegt",
                                  "werden.",
                                  "Ist genug Platz frei und Schreiben freigeschaltet?");
        }
    }
}

/* Vorwaertsdeklarationen — Definitionen weiter unten, bei
 * explorer_datei_oeffnen() (dort im Zusammenhang erklaert). Werden
 * hier schon gebraucht, weil explorer_kontext_gewaehlt() (EXK_OEFFNEN)
 * vor dieser Stelle im Quelltext steht. */
static void explorer_ordner_oeffnen(struct explorer_instanz* ist, struct vfs_dirent* e);
static void explorer_datei_im_ordner_oeffnen(struct explorer_instanz* ist, struct vfs_dirent* e);

/* ═══ Papierkorb: Ursprungspfade, Wiederherstellen, endgueltig Loeschen ═══
 * "Loeschen" im Explorer VERSCHIEBT nach C:\PAPIERKORB (siehe EXK_LOESCHEN).
 * Damit "Wiederherstellen" weiss, wohin, merkt sich C:\WIN95OS\PAPIERKORB.DAT
 * je Eintrag "Name-im-Papierkorb|Originalpfad" (eine Textzeile). Fehlt ein
 * Eintrag (z.B. von Hand hineinkopiert), landet die Wiederherstellung in
 * C:\ — nie ein stilles Scheitern. */
extern void programm_hinweis_open(const char*, const char*, const char*, const char*);
extern void warnung_pruefen(int, const char*, const char*, const char*, const char*,
                            void (*)(int));

#define PK_INDEX_PFAD "C:\\WIN95OS\\SYSTEM\\PAPIERKORB.DAT"
#define PK_INDEX_MAX  65536

static char pk_idx[PK_INDEX_MAX];
static int  pk_idx_len = 0;

static void pk_index_laden(void) {
    pk_idx_len = 0;
    int fd = vfs_open(PK_INDEX_PFAD);
    if (fd < 0) return;
    int n;
    while (pk_idx_len < PK_INDEX_MAX - 1 &&
           (n = vfs_read(fd, pk_idx + pk_idx_len, PK_INDEX_MAX - 1 - pk_idx_len)) > 0) {
        pk_idx_len += n;
    }
    vfs_close(fd);
}

static void pk_index_speichern(void) {
    if (vfs_exists(PK_INDEX_PFAD)) vfs_delete(PK_INDEX_PFAD);
    if (pk_idx_len <= 0) return;
    if (!vfs_exists("C:\\WIN95OS")) vfs_mkdir("C:\\WIN95OS"); vfs_mkdir("C:\\WIN95OS\\SYSTEM");
    if (vfs_create(PK_INDEX_PFAD) != 0) return;
    int fd = vfs_open(PK_INDEX_PFAD);
    if (fd < 0) return;
    vfs_write(fd, pk_idx, (size_t)pk_idx_len);
    vfs_close(fd);
}

static char pk_klein(char c) { return (c >= 'A' && c <= 'Z') ? (char)(c + 32) : c; }

/* Zeile zu `name` suchen (Gross-/Kleinschreibung egal, FAT). */
static int pk_zeile_finden(const char* name, int* von, int* bis, int* trenn) {
    int nl = (int)strlen(name);
    int i = 0;
    while (i < pk_idx_len) {
        int z0 = i;
        while (i < pk_idx_len && pk_idx[i] != '\n') i++;
        int z1 = i;                 /* exklusiv */
        if (i < pk_idx_len) i++;    /* '\n' */
        if (z1 - z0 > nl && pk_idx[z0 + nl] == '|') {
            int gleich = 1;
            for (int k = 0; k < nl; k++) {
                if (pk_klein(pk_idx[z0 + k]) != pk_klein(name[k])) { gleich = 0; break; }
            }
            if (gleich) { *von = z0; *bis = i; *trenn = z0 + nl; return 1; }
        }
    }
    return 0;
}

static void pk_index_entfernen(const char* name) {
    int v, b, t;
    if (!pk_zeile_finden(name, &v, &b, &t)) return;
    memmove(pk_idx + v, pk_idx + b, (size_t)(pk_idx_len - b));
    pk_idx_len -= (b - v);
}

static void pk_index_setzen(const char* name, const char* original) {
    pk_index_entfernen(name);
    int nl = (int)strlen(name), ol = (int)strlen(original);
    if (pk_idx_len + nl + ol + 2 > PK_INDEX_MAX) return;   /* voll -> ohne Ursprung, siehe oben */
    memcpy(pk_idx + pk_idx_len, name, (size_t)nl);      pk_idx_len += nl;
    pk_idx[pk_idx_len++] = '|';
    memcpy(pk_idx + pk_idx_len, original, (size_t)ol);  pk_idx_len += ol;
    pk_idx[pk_idx_len++] = '\n';
}

static int pk_index_suchen(const char* name, char* out, int out_max) {
    int v, b, t;
    if (!pk_zeile_finden(name, &v, &b, &t)) return 0;
    int e = b;
    if (e > t + 1 && pk_idx[e - 1] == '\n') e--;
    int n = e - (t + 1);
    if (n <= 0 || n >= out_max) return 0;
    memcpy(out, pk_idx + t + 1, (size_t)n);
    out[n] = 0;
    return 1;
}

/* Ordner samt fehlender Zwischenordner anlegen (dir ohne abschliessenden '\\'). */
static void pk_ordner_sicherstellen(const char* dir) {
    char tmp[260];
    int n = (int)strlen(dir);
    if (n < 3 || n >= 259) return;
    for (int i = 0; i <= n; i++) {
        tmp[i] = dir[i];
        if (dir[i] == '\\' && i > 2) {
            tmp[i] = 0;
            if (!vfs_exists(tmp)) vfs_mkdir(tmp);
            tmp[i] = '\\';
        }
    }
    if (n > 2 && !vfs_exists(dir)) vfs_mkdir(dir);
}

/* Anzahl echter Eintraege (ohne "." und ".."); nur_auswahl = nur markierte. */
static int pk_zaehle(struct explorer_instanz* ist, int nur_auswahl) {
    int n = 0;
    for (int i = 0; i < ist->entry_count; i++) {
        if (strcmp(ist->entries[i].name, ".") == 0 || strcmp(ist->entries[i].name, "..") == 0) continue;
        if (nur_auswahl && !ist->ausgewaehlt[i]) continue;
        n++;
    }
    return n;
}

/* Zurueck an den Ursprungsort — markierte Eintraege oder (alle=1) alle. */
static void pk_wiederherstellen(struct explorer_instanz* ist, int alle) {
    if (!ist || pk_zaehle(ist, !alle) == 0) return;
    int ok = 0, fehler = 0;
    pk_index_laden();

    for (int i = 0; i < ist->entry_count; i++) {
        if (!alle && !ist->ausgewaehlt[i]) continue;
        const char* ename = ist->entries[i].name;
        if (strcmp(ename, ".") == 0 || strcmp(ename, "..") == 0) continue;

        char quelle[260];
        pfad_zu_eintrag(ist, i, quelle);

        char orig[260];
        char dir[260];
        char name[220];
        int hat_ursprung = 0;
        if (pk_index_suchen(ename, orig, sizeof(orig))) {
            int letzter = -1;
            for (int k = 0; orig[k]; k++) if (orig[k] == '\\') letzter = k;
            if (letzter >= 2 && orig[letzter + 1]) {
                for (int k = 0; k < letzter; k++) dir[k] = orig[k];
                dir[letzter] = 0;
                strcpy(name, orig + letzter + 1);
                hat_ursprung = 1;
            }
        }
        if (!hat_ursprung) {          /* kein bekannter Ursprung -> Laufwerks-Wurzel */
            strcpy(dir, "C:");
            strcpy(name, ename);
        }

        pk_ordner_sicherstellen(dir);
        char ziel[260];
        ziel_frei_im_ordner(dir, name, ziel);
        if (ziel[0] && (vfs_verschieben(quelle, ziel) == 0 || vfs_kopieren_baum(quelle, ziel) == 0)) {
            if (vfs_exists(quelle)) vfs_loeschen_baum(quelle);   /* nur nach Kopieren noch vorhanden */
            pk_index_entfernen(ename);
            ok++;
        } else {
            fehler++;
        }
    }
    pk_index_speichern();
    explorer_load_dir(ist);
    wm_mark_dirty();

    if (fehler > 0) {
        programm_hinweis_open("Wiederherstellen",
                              "Nicht alles konnte wiederhergestellt",
                              "werden (Zielordner nicht beschreibbar?).",
                              "Die Eintraege bleiben im Papierkorb.");
    }
    (void)ok;
}

/* Endgueltig loeschen: erst Rueckfrage ueber das vorhandene Warnsystem
 * (Stufe 0 "Benutzer" — dort lassen sich Rueckfragen beim Loeschen
 * abschalten), dann im Callback. Zustand der Anfrage in pk_aus. */
static struct {
    int     win_id;
    int     alle;
    int     anzahl;     /* entry_count zum Zeitpunkt der Anfrage */
    uint8_t* sel;       /* Kopie der Auswahl (kmalloc, anzahl Byte) */
} pk_aus = { -1, 0, 0, 0 };

static void pk_endgueltig_ausfuehren_innen(int bestaetigt);
static void pk_endgueltig_ausfuehren(int bestaetigt) { wm_warten_beginn(); pk_endgueltig_ausfuehren_innen(bestaetigt); wm_warten_ende(); }
static void pk_endgueltig_ausfuehren_innen(int bestaetigt) {
    struct explorer_instanz* ist = instanz_von_id(pk_aus.win_id);
    pk_aus.win_id = -1;
    /* Fenster zu oder Liste zwischenzeitlich neu geladen -> nichts
     * Unvorhergesehenes loeschen. */
    if (!bestaetigt || !ist || ist->entry_count != pk_aus.anzahl) return;

    int geloescht = 0, fehler = 0;
    pk_index_laden();
    for (int i = 0; i < ist->entry_count; i++) {
        if (!pk_aus.alle && !pk_aus.sel[i]) continue;
        const char* ename = ist->entries[i].name;
        if (strcmp(ename, ".") == 0 || strcmp(ename, "..") == 0) continue;
        char pfad[260];
        pfad_zu_eintrag(ist, i, pfad);
        if (vfs_loeschen_baum(pfad) == 0) { pk_index_entfernen(ename); geloescht++; }
        else fehler++;
    }
    if (pk_aus.alle && fehler == 0) pk_idx_len = 0;   /* nichts mehr da -> Index leeren */
    pk_index_speichern();
    explorer_load_dir(ist);
    wm_mark_dirty();

    if (geloescht > 0) systemklang_abspielen_async(SYSTEMKLANG_PAPIERKORB);
    if (fehler > 0) {
        programm_hinweis_open("Loeschen",
                              "Nicht alles konnte endgueltig",
                              "geloescht werden.", "");
    }
}

static void pk_endgueltig_anfordern(struct explorer_instanz* ist, int alle) {
    if (!ist || pk_zaehle(ist, !alle) == 0) return;
    pk_aus.win_id = ist->win_id;
    pk_aus.alle = alle;
    pk_aus.anzahl = ist->entry_count;
    if (pk_aus.sel) kfree(pk_aus.sel);
    pk_aus.sel = (uint8_t*)kmalloc((size_t)(ist->entry_count ? ist->entry_count : 1));
    if (!pk_aus.sel) { pk_aus.win_id = -1; return; }
    memcpy(pk_aus.sel, ist->ausgewaehlt, (size_t)ist->entry_count);
    if (alle) {
        warnung_pruefen(0, "Papierkorb leeren",
                        "Alle Eintraege im Papierkorb",
                        "endgueltig loeschen? Das kann",
                        "nicht rueckgaengig gemacht werden.",
                        pk_endgueltig_ausfuehren);
    } else {
        warnung_pruefen(0, "Endgueltig loeschen",
                        "Die markierten Eintraege",
                        "endgueltig loeschen? Das kann",
                        "nicht rueckgaengig gemacht werden.",
                        pk_endgueltig_ausfuehren);
    }
}

static void explorer_auswahl_virenscan(struct explorer_instanz* ist) {
    extern void programm_virenscan_pfad_pruefen(const char*);
    for (int i = 0; i < ist->entry_count; i++) {
        if (!ist->ausgewaehlt[i] || ist->entries[i].name[0] == '.') continue;
        static char vp[260];
        pfad_im_ordner(ist, ist->entries[i].name, vp);
        programm_virenscan_pfad_pruefen(vp);
        return;
    }
}

static void explorer_kontext_gewaehlt(int id) {

    struct explorer_instanz* ist = kontext_instanz;
    if (!ist) return;

    /* Papierkorb-Aktionen (Menue UND Knopfleiste benutzen dieselben) */
    if (id == EXK_WIEDERHERST)      { pk_wiederherstellen(ist, 0); return; }
    if (id == EXK_ALLE_WIEDERHERST) { pk_wiederherstellen(ist, 1); return; }
    if (id == EXK_ENDGUELTIG)       { pk_endgueltig_anfordern(ist, 0); return; }
    if (id == EXK_PK_LEEREN)        { pk_endgueltig_anfordern(ist, 1); return; }

    /* Einfuegen/Neu/Aktualisieren brauchen keinen kontext_eintrag —
     * separat vorne behandeln (kommen auch aus dem Leerflaechen-Menue). */
    if (id == EXK_EINFUEGEN) {
        explorer_einfuegen(ist);
        return;
    }
    if (id == EXK_NEU_ORDNER) {
        dialog_ziel = ist;
        programm_eingabe_open("Neuer Ordner", "Name des Ordners:",
                              "NEU", neuer_ordner_angelegt, 0);
        return;
    }
    if (id == EXK_NEU_DATEI) {
        dialog_ziel = ist;
        programm_eingabe_open("Neue Datei", "Name der Datei:",
                              "NEU.TXT", neue_datei_angelegt, 0);
        return;
    }
    if (id == EXK_VIRENSCAN) {
        explorer_auswahl_virenscan(ist);
        return;
    }
    if (id == EXK_ZIP_PACKEN) {
        explorer_auswahl_zip(ist);
        return;
    }
    if (id == EXK_AKTUALIS) {
        explorer_load_dir(ist);
        wm_mark_dirty();
        return;
    }
    if (id == EXK_KOPIEREN) {
        explorer_auswahl_kopieren(ist, 0);
        return;
    }
    if (id == EXK_AUSSCHNEIDEN) {
        explorer_auswahl_kopieren(ist, 1);
        return;
    }
    if (id == EXK_LOESCHEN) {
        int im_papierkorb = explorer_pfad_ist_papierkorb(ist->pfad);
        int geloescht = 0, fehler = 0;

        /* Papierkorb-Ordner sicherstellen — normalerweise schon von
         * desktop.c beim ersten Oeffnen des Icons angelegt, aber
         * "Loeschen" kann auch vorher schon vorkommen. */
        if (!im_papierkorb && !vfs_exists(PAPIERKORB_PFAD)) {
            vfs_mkdir(PAPIERKORB_PFAD);
        }

        if (!im_papierkorb) {
            for (int i = 0; i < ist->entry_count; i++) {
                if (!ist->ausgewaehlt[i]) continue;
                if (strcmp(ist->entries[i].name, ".") == 0 ||
                    strcmp(ist->entries[i].name, "..") == 0) continue;
                char sp[260];
                pfad_zu_eintrag(ist, i, sp);
                if (schutz_betroffen(sp)) {
                    if (ex_schutz(ist, 0, sp)) return;
                    break;
                }
            }
            ex_frei = 0;
        }

        if (!im_papierkorb) pk_index_laden();
        int index_geaendert = 0;

        wm_warten_beginn();
        for (int i = 0; i < ist->entry_count; i++) {
            if (!ist->ausgewaehlt[i]) continue;
            if (strcmp(ist->entries[i].name, ".") == 0 ||
                strcmp(ist->entries[i].name, "..") == 0) continue;

            char pfad[260];
            pfad_zu_eintrag(ist, i, pfad);

            if (im_papierkorb) {
                /* Schon im Papierkorb — hier loescht "Loeschen"
                 * wirklich endgueltig (das ist das Leeren). Rekursiv,
                 * damit auch nicht-leere Unterordner weggehen. */
                if (vfs_loeschen_baum(pfad) == 0) geloescht++; else fehler++;
            } else {
                /* Sonst: in den Papierkorb VERSCHIEBEN statt sofort
                 * weg — dieselbe Kopieren+Loeschen-Mechanik wie beim
                 * Ausschneiden/Einfuegen oben, nur mit festem Ziel
                 * und automatischer Namensaufloesung bei Konflikt. */
                char ziel[260];
                papierkorb_ziel_frei_machen(ist->entries[i].name, ziel);
                if (ziel[0] && (vfs_verschieben(pfad, ziel) == 0 || vfs_kopieren_baum(pfad, ziel) == 0)) {
                    if (vfs_exists(pfad)) vfs_loeschen_baum(pfad);   /* Verschieben auf demselben Laufwerk: sofort */
                    /* Ursprung merken, damit "Wiederherstellen" ihn kennt */
                    int sl = -1;
                    for (int k = 0; ziel[k]; k++) if (ziel[k] == '\\') sl = k;
                    pk_index_setzen(ziel + sl + 1, pfad);
                    index_geaendert = 1;
                    geloescht++;
                } else {
                    fehler++;
                }
            }
        }

        wm_warten_ende();
        if (index_geaendert) pk_index_speichern();

        if (geloescht > 0) {
            explorer_load_dir(ist);
            wm_mark_dirty();
            if (im_papierkorb) systemklang_abspielen_async(SYSTEMKLANG_PAPIERKORB);   /* Papierkorb geleert */
        }

        if (fehler > 0) {
            programm_hinweis_open("Loeschen",
                                  im_papierkorb
                                      ? "Nicht alles konnte endgueltig"
                                      : "Nicht alles konnte in den",
                                  im_papierkorb
                                      ? "geloescht werden."
                                      : "Papierkorb verschoben werden.",
                                  "Ist Schreiben freigeschaltet?");
        }
        return;
    }

    /* Ab hier: Aktionen, die nur fuer GENAU einen Eintrag sinnvoll
     * sind (Oeffnen/Umbenennen/Eigenschaften) — arbeiten bewusst mit
     * kontext_eintrag statt der ganzen Markierung. Die Menue-Eintraege
     * sind bei Mehrfachauswahl deaktiviert (siehe explorer_event), das
     * hier ist die zweite Absicherung. */
    if (kontext_eintrag < 0 || kontext_eintrag >= ist->entry_count) return;

    struct vfs_dirent* e = &ist->entries[kontext_eintrag];

    switch (id) {
        case EXK_FORMATIEREN:
            programm_formatieren_open(e->name[0]);
            break;

        case EXK_OEFFNEN:
            /* Ordner: hineinwechseln. Datei: dieselbe Endungs-
             * Zuordnung wie beim Doppelklick (siehe
             * explorer_datei_oeffnen/-ordner_oeffnen oben) — vorher
             * stand hier noch der Hinweis "es fehlt die Zuordnung",
             * obwohl die laengst existiert (nur der Doppelklick hat
             * sie schon benutzt). */
            if (e->attributes & VFS_ATTR_DIRECTORY) {
                explorer_ordner_oeffnen(ist, e);
            } else {
                explorer_datei_im_ordner_oeffnen(ist, e);
            }
            break;

        case EXK_DRUCKEN:
            if (!(e->attributes & VFS_ATTR_DIRECTORY)) {
                char vp[260]; int plen = (int)strlen(ist->pfad), nlen = (int)strlen(e->name);
                if (plen + nlen + 1 < 260) {
                    memcpy(vp, ist->pfad, plen);
                    if (vp[plen - 1] != '\\') vp[plen++] = '\\';
                    memcpy(vp + plen, e->name, nlen + 1);
                    explorer_datei_drucken(vp, e->name);
                }
            }
            break;

        case EXK_OEFFNEN_MIT:
            if (!(e->attributes & VFS_ATTR_DIRECTORY)) {
                char vp[260]; int plen = (int)strlen(ist->pfad), nlen = (int)strlen(e->name);
                if (plen + nlen + 1 < 260) {
                    memcpy(vp, ist->pfad, plen);
                    if (vp[plen - 1] != '\\') vp[plen++] = '\\';
                    memcpy(vp + plen, e->name, nlen); vp[plen + nlen] = 0;
                    oeffnen_mit_dialog(vp, e->name, 0);
                }
            }
            break;

        case EXK_SCHNELLSTART:
        case EXK_DESKTOP_VK:
            if (!(e->attributes & VFS_ATTR_DIRECTORY)) {
                char vp[260]; int plen = (int)strlen(ist->pfad), nlen = (int)strlen(e->name);
                if (plen + nlen + 1 >= 260) break;
                memcpy(vp, ist->pfad, plen);
                if (plen == 0 || vp[plen - 1] != '\\') vp[plen++] = '\\';
                memcpy(vp + plen, e->name, nlen); vp[plen + nlen] = 0;
                /* Anzeigename: Dateiname ohne .ELF/.EXE; nur GROSS geschrieben -> klein (ausser 1. Buchstabe) */
                char an[28]; int al = nlen;
                if (al > 4 && vp[plen + al - 4] == '.') al -= 4;
                int gross_nur = 1;
                for (int k = 0; k < al; k++) if (e->name[k] >= 'a' && e->name[k] <= 'z') gross_nur = 0;
                if (al > 27) al = 27;
                for (int k = 0; k < al; k++) { char c = e->name[k]; if (gross_nur && k > 0 && c >= 'A' && c <= 'Z') c = (char)(c + 32); an[k] = c; }
                an[al] = 0;
                if (id == EXK_SCHNELLSTART) {
                    int r = schnellstart_hinzufuegen(SQ_ELF, an, vp);
                    if (r == 0) programm_hinweis_open("Schnellstart", "Die Schnellstartleiste ist voll.", "Mit Rechtsklick auf ein Symbol laesst sich", "eines entfernen.");
                    else if (r > 0) schnellstart_speichern();
                } else {
                    int da = 0;
                    for (int k = 0; k < desktop_icon_anzahl(); k++) {
                        const char* pf = desktop_icon_ist_elf(k) ? desktop_icon_programm_pfad(k) : 0;
                        if (pf && strcmp(pf, vp) == 0) { da = 1; break; }
                    }
                    if (!da && !desktop_verknuepfung_hinzufuegen_elf(vp, an))
                        programm_hinweis_open("Verknuepfung", "Auf dem Desktop ist kein Platz mehr", "fuer eine weitere Verknuepfung.", "");
                }
                wm_mark_dirty();
            }
            break;

        case EXK_EIGENSCH: {
            if (strcmp(ist->pfad, EXPLORER_ARBEITSPLATZ_PFAD) == 0) {   /* Laufwerk: Dateisystem und Platz */
                static char art[40], platz[80];
                const char* fsn = vfs_laufwerk_dateisystem(e->name[0]);
                uint64_t ges = 0, frei = 0;
                art[0] = 0; platz[0] = 0;
                if (fsn) { strcpy(art, tr("Dateisystem: ")); strcpy(art + strlen(art), fsn); }
                if (vfs_laufwerk_platz(e->name[0], &ges, &frei) == 0) {
                    uint64_t werte[2] = { frei >> 20, ges >> 20 };
                    int p = 0;
                    for (int w = 0; w < 2; w++) {
                        const char* v = tr(w ? " MB von " : "Frei: ");
                        while (*v && p < 60) platz[p++] = *v++;
                        char z[24]; int l = 0; uint64_t x = werte[w];
                        if (!x) z[l++] = '0';
                        while (x) { z[l++] = (char)('0' + x % 10); x /= 10; }
                        while (l) platz[p++] = z[--l];
                    }
                    const char* v = " MB";
                    while (*v) platz[p++] = *v++;
                    platz[p] = 0;
                }
                programm_hinweis_open("Eigenschaften", e->name, art, platz);
                break;
            }
            /* static, nicht auf dem Stack — programm_hinweis_open()
             * speichert nur den ZEIGER, keine Kopie (siehe
             * programme.c:programm_hinweis_open). Ein Stack-Puffer
             * waere beim naechsten Neuzeichnen schon ungueltig. */
            static char zeile3[40];
            const char* praefix = "Geaendert: ";
            int p = 0;
            while (praefix[p]) { zeile3[p] = praefix[p]; p++; }
            fat_datum_formatieren(e->date, e->time, zeile3 + p);

            programm_hinweis_open("Eigenschaften",
                                  e->name,
                                  (e->attributes & VFS_ATTR_DIRECTORY)
                                      ? "Typ: Ordner" : "Typ: Datei",
                                  zeile3);
            break;
        }

        case EXK_UMBENENNEN:
            dialog_ziel = ist;
            programm_eingabe_open("Umbenennen", "Neuer Name:",
                                  e->name, umbenannt, 0);
            break;
    }
}

/*
 * Kontextmenue auf leerer Flaeche — im Original das, wo man
 * "Neu" findet. Nutzt denselben Rueckruf wie das Eintrags-Menue
 * (explorer_kontext_gewaehlt), da beide auf kontext_instanz
 * zurueckgreifen und sich die IDs nicht ueberschneiden.
 */
static void explorer_leer_gewaehlt(int id) {
    explorer_kontext_gewaehlt(id);
}

/* Case-unabhaengiger Endungsvergleich — Dateinamen koennen je nach
 * Herkunft (8.3-Kurzname, LFN, vom Nutzer umbenannt) unterschiedliche
 * Gross-/Kleinschreibung haben. Keine strcasecmp() in string.h
 * vorhanden, deshalb hier lokal. */
static int explorer_endet_auf(const char* name, const char* endung) {
    int nlen = (int)strlen(name);
    int elen = (int)strlen(endung);
    if (elen > nlen) return 0;

    for (int i = 0; i < elen; i++) {
        char a = name[nlen - elen + i];
        char b = endung[i];
        if (a >= 'a' && a <= 'z') a -= 32;
        if (b >= 'a' && b <= 'z') b -= 32;
        if (a != b) return 0;
    }
    return 1;
}

/* Datei per Doppelklick oeffnen — welches Programm zustaendig ist,
 * entscheidet allein die Dateiendung. Design-Regel 5 (sagen was
 * passiert): fuer unbekannte Endungen ehrlich einen Hinweis zeigen
 * statt einfach nichts zu tun. */
/* ELF-Programm mit einer Datei oeffnen: der volle Dateipfad geht als
 * Startargument an das Programm (dort start_arg()). */
static void explorer_mit_programm_oeffnen(const char* elf_name, const char* voller_pfad) {
    char elf_pfad[64] = "\\Programme\\";
    int n = (int)strlen(elf_pfad);
    while (*elf_name && n < 62) elf_pfad[n++] = *elf_name++;
    elf_pfad[n] = 0;
    int ergebnis = elf_load_and_run_arg(elf_pfad, elf_pfad, voller_pfad);
    if (ergebnis == ELF_ERR_ABGESICHERT) {
        programm_hinweis_open("Explorer",
            "Im Abgesicherten/Offline-Modus koennen",
            "keine Benutzerprogramme gestartet werden.", "");
    } else if (ergebnis < 0) {
        programm_hinweis_open("Explorer",
            "Das Programm liess sich nicht starten.", elf_fehlertext(ergebnis), elf_pfad);
    }
}

/* Explorer "Drucken": Text direkt, Bilder und PDF ueber den jeweiligen Betrachter (Argument "*P Pfad") */
static int explorer_druckart(const char* name) {
    if (explorer_endet_auf(name, ".TXT") || explorer_endet_auf(name, ".INI") || explorer_endet_auf(name, ".LOG") || explorer_endet_auf(name, ".CFG") ||
        explorer_endet_auf(name, ".MD") || explorer_endet_auf(name, ".C") || explorer_endet_auf(name, ".H") || explorer_endet_auf(name, ".JS") ||
        explorer_endet_auf(name, ".CSS") || explorer_endet_auf(name, ".JSON") || explorer_endet_auf(name, ".XML") || explorer_endet_auf(name, ".CSV") ||
        explorer_endet_auf(name, ".PY") || explorer_endet_auf(name, ".SH")) return 1;
    if (explorer_endet_auf(name, ".BMP") || explorer_endet_auf(name, ".PNG") || explorer_endet_auf(name, ".JPG") ||
        explorer_endet_auf(name, ".JPEG") || explorer_endet_auf(name, ".GIF")) return 2;
    if (explorer_endet_auf(name, ".PDF")) return 3;
    return 0;
}
static void explorer_datei_drucken(const char* voller_pfad, const char* name) {
    int art = explorer_druckart(name);
    if (art == 1) {
        int fd = vfs_open(voller_pfad);
        if (fd < 0) { programm_hinweis_open("Drucken", "Die Datei liess sich nicht oeffnen.", voller_pfad, ""); return; }
        const int MAXT = 262144;
        char* t = (char*)kmalloc(MAXT + 1);
        if (!t) { vfs_close(fd); return; }
        int n = 0, r;
        while (n < MAXT && (r = vfs_read(fd, t + n, (size_t)(MAXT - n))) > 0) n += r;
        vfs_close(fd);
        t[n] = 0;
        druckdialog_text(name, t, n, 0);
        kfree(t);
    } else if (art == 2 || art == 3) {
        char arg[270]; int k = 0;
        arg[k++] = '*'; arg[k++] = 'P'; arg[k++] = ' ';
        for (int i = 0; voller_pfad[i] && k < 268; i++) arg[k++] = voller_pfad[i];
        arg[k] = 0;
        explorer_mit_programm_oeffnen(art == 2 ? "BILD.ELF" : "PDF.ELF", arg);
    }
}

/* ── Zuordnung Dateiendung -> Art (Dez 2026) ──
 * Die eine Endungskette des Explorers: explorer_datei_oeffnen() startet anhand der Art das passende Programm,
 * explorer_symbol_fuer() waehlt anhand derselben Art das Symbol. Neue Endungen nur HIER eintragen. */
enum ex_art {
    EXA_UNBEKANNT = 0, EXA_TEXT, EXA_EINST_TEXT, EXA_PAINT, EXA_PROGRAMM, EXA_MSIX, EXA_PKG, EXA_DEB, EXA_BATCH,
    EXA_WORDPAD, EXA_REG, EXA_WAV, EXA_VIDEO, EXA_CAD, EXA_HEX, EXA_EINST_HEX, EXA_ARCHIV, EXA_SUDOKU, EXA_WUERFEL, EXA_MINIC,
    EXA_TREIBER, EXA_AMEISEN, EXA_KOMMANDANT, EXA_KALENDER, EXA_DOK, EXA_EBENEN, EXA_BILD, EXA_PDF, EXA_EML, EXA_HTML, EXA_SCHRIFT, EXA_SMS
};
static enum ex_art explorer_zuordnung(const char* name) {
    if (explorer_endet_auf(name, ".TXT")) return EXA_TEXT;
    if (explorer_endet_auf(name, ".W95")) return EXA_PAINT;
    if (explorer_endet_auf(name, ".ELF") || explorer_endet_auf(name, ".EXE")) return EXA_PROGRAMM;   /* .EXE: Windows-Schicht (windows_abi.c) */
    if (explorer_endet_auf(name, ".MSIX") || explorer_endet_auf(name, ".APPX")) return EXA_MSIX;
    if (explorer_endet_auf(name, ".PKG")) return EXA_PKG;
    if (explorer_endet_auf(name, ".DEB")) return EXA_DEB;
    if (explorer_endet_auf(name, ".BAT") || explorer_endet_auf(name, ".CMD")) return EXA_BATCH;
    if (explorer_endet_auf(name, ".WPD") || explorer_endet_auf(name, ".RTF")) return EXA_WORDPAD;
    if (explorer_endet_auf(name, ".INI") || explorer_endet_auf(name, ".CFG")) return EXA_EINST_TEXT;   /* Text, aber Einstellungen */
    if (explorer_endet_auf(name, ".LOG") ||
        explorer_endet_auf(name, ".MD")  ||
        explorer_endet_auf(name, ".C")   ||
        explorer_endet_auf(name, ".H")   ||
        explorer_endet_auf(name, ".JS")  ||
        explorer_endet_auf(name, ".CSS") ||
        explorer_endet_auf(name, ".JSON") ||
        explorer_endet_auf(name, ".XML") ||
        explorer_endet_auf(name, ".CSV") ||
        explorer_endet_auf(name, ".PY")  ||
        explorer_endet_auf(name, ".SH")  ||
        explorer_endet_auf(name, ".PS1") ||
        explorer_endet_auf(name, ".VBS")) return EXA_TEXT;   /* reine Textformate, nur mit anderer Endung */
    if (explorer_endet_auf(name, ".REG")) return EXA_REG;
    if (medienwiedergabe_ist_audio(name) || explorer_endet_auf(name, ".M3U") || explorer_endet_auf(name, ".M3U8")) return EXA_WAV;   /* Dez 2026: Medienwiedergabe mit Liste und MP3/FLAC/OGG/M4A */
    if (explorer_endet_auf(name, ".MP4") || explorer_endet_auf(name, ".M4V") || explorer_endet_auf(name, ".MOV") || explorer_endet_auf(name, ".WEBM") || explorer_endet_auf(name, ".MKV") || explorer_endet_auf(name, ".AVI")) return EXA_VIDEO;
    if (explorer_endet_auf(name, ".CAD")) return EXA_CAD;
    if (explorer_endet_auf(name, ".BIN")) return EXA_HEX;
    if (explorer_endet_auf(name, ".DAT")) return EXA_EINST_HEX;   /* Hex-Editor, aber Einstellungs-/Systemdatei */
    if (explorer_endet_auf(name, ".ZIP") || explorer_endet_auf(name, ".7Z") || explorer_endet_auf(name, ".GZ") || explorer_endet_auf(name, ".TGZ") ||
        explorer_endet_auf(name, ".TAR") || explorer_endet_auf(name, ".ISO") || explorer_endet_auf(name, ".IMG") ||
        explorer_endet_auf(name, ".IMA") || explorer_endet_auf(name, ".FLP") || explorer_endet_auf(name, ".VFD")) return EXA_ARCHIV;
    if (explorer_endet_auf(name, ".SDK")) return EXA_SUDOKU;
    if (explorer_endet_auf(name, ".WWF")) return EXA_WUERFEL;   /* Welt von Wuerfelwerk */
    if (explorer_endet_auf(name, ".AMS")) return EXA_AMEISEN;   /* Spielstaende der losen Spiele (die 3D-Pakete melden .A3S/.K3S selbst an) */
    if (explorer_endet_auf(name, ".KMS")) return EXA_KOMMANDANT;
    if (explorer_endet_auf(name, ".MC")) return EXA_MINIC;
    if (explorer_endet_auf(name, ".W95D")) return EXA_TREIBER;
    if (explorer_endet_auf(name, ".KAL")) return EXA_KALENDER;
    if (explorer_endet_auf(name, ".DOK")) return EXA_DOK;
    if (explorer_endet_auf(name, ".EBN")) return EXA_EBENEN;
    if (explorer_endet_auf(name, ".BMP") ||
        explorer_endet_auf(name, ".PNG") ||
        explorer_endet_auf(name, ".JPG") ||
        explorer_endet_auf(name, ".JPEG") ||
        explorer_endet_auf(name, ".GIF")) return EXA_BILD;
    if (explorer_endet_auf(name, ".PDF")) return EXA_PDF;
    if (explorer_endet_auf(name, ".EML")) return EXA_EML;
    if (explorer_endet_auf(name, ".SMS")) return EXA_SMS;      /* Dez 2026: Nachrichtendatei des Programms Telefon */
    if (explorer_endet_auf(name, ".HTM") || explorer_endet_auf(name, ".HTML") || explorer_endet_auf(name, ".SVG")) return EXA_HTML;
    /* Schriften: kein eigenes Programm - Oeffnen wie bei unbekannten Typen ("Oeffnen mit"), aber eigenes Symbol */
    if (explorer_endet_auf(name, ".TTF") || explorer_endet_auf(name, ".OTF") || explorer_endet_auf(name, ".FON") || explorer_endet_auf(name, ".FNT")) return EXA_SCHRIFT;
    return EXA_UNBEKANNT;
}

/* ── Dateisymbol (Dez 2026) ──
 * Leitet sich aus derselben Zuordnung ab wie das Oeffnen: gemerkte "Oeffnen mit"-Zuordnung -> Symbol dieses Programms;
 * sonst explorer_zuordnung() -> Symbol der Art bzw. des Programms, das sie oeffnet; Paket-Endung -> Symbol des Pakets.
 * Ermittelt wird je Eintrag einmal beim ersten Zeichnen (Registry/Paketliste lesen kostet), gemerkt in ist->symbol:
 *   1..SYM_ANZAHL-1 = Symbol-ID, 99 = die Datei selbst (.EXE: eigenes Symbol aus der Datei),
 *   100..107 = Programmpfad in ist->sym_prog[], 150+Art = Programm, das diese Art oeffnet (explorer_art_programm). */
static const char* explorer_art_programm(enum ex_art a) {
    switch (a) {
    case EXA_CAD: return "CAD.ELF";        case EXA_HEX: return "HEX.ELF";        case EXA_SUDOKU: return "SUDOKU.ELF";
    case EXA_MINIC: return "MINIC.ELF";    case EXA_KALENDER: return "KALENDER.ELF"; case EXA_DOK: return "TEXTVERARB.ELF";
    case EXA_EBENEN: return "EBENEN.ELF";  case EXA_EML: return "EMAIL.ELF";
    default: return 0;
    }
}
static int ex_sym_prog(struct explorer_instanz* ist, const char* pfad) {
    for (int k = 0; k < ist->sym_prog_n; k++) if (strcmp(ist->sym_prog[k], pfad) == 0) return 100 + k;
    if (ist->sym_prog_n >= 8 || strlen(pfad) >= sizeof ist->sym_prog[0]) return SYM_PROGRAMM;
    strcpy(ist->sym_prog[ist->sym_prog_n], pfad);
    return 100 + ist->sym_prog_n++;
}
static int ex_gleich_gross(const char* a, const char* b) {   /* ohne Gross-/Kleinschreibung */
    for (; *a && *b; a++, b++) {
        char x = *a, y = *b;
        if (x >= 'a' && x <= 'z') x = (char)(x - 32);
        if (y >= 'a' && y <= 'z') y = (char)(y - 32);
        if (x != y) return 0;
    }
    return *a == *b;
}
static int ex_laufwerk_symbol(char b) {
    uint8_t ip[4]; uint16_t port;
    if (vfs_netzlaufwerk_info(b, ip, &port)) return SYM_NETZLW;
    int ata = vfs_laufwerk_ata_drive(b);
    if (ata >= 0)
        for (int i = 0; i < blockdev_anzahl(); i++) {
            const struct blockdev* d = blockdev_get(i);
            if (d && d->ata_drive == ata && d->name[0] == 'u' && d->name[1] == 's' && d->name[2] == 'b') return SYM_USB;
        }
    return SYM_FESTPLATTE;
}
static int ex_symbol_code(struct explorer_instanz* ist, const struct vfs_dirent* e) {
    if (strcmp(ist->pfad, EXPLORER_ARBEITSPLATZ_PFAD) == 0) return ex_laufwerk_symbol(e->name[0]);
    if (e->attributes & VFS_ATTR_DIRECTORY) {
        if (explorer_ist_laufwerkswurzel(ist->pfad) && (ist->pfad[0] == 'C' || ist->pfad[0] == 'c') &&
            ex_gleich_gross(e->name, PAPIERKORB_PFAD + 3)) return SYM_PAPIERKORB;
        return SYM_ORDNER;
    }
    if (!e->name[0] || e->name[0] == '(') return SYM_DOKUMENT;   /* Hinweiszeilen wie "(Kein Dateisystem)" */
    char k[200];
    if (oeffnen_mit_zuordnung_kennung(e->name, k, sizeof k)) {
        if (k[0] == 'K') { int s = symbol_fuer_eingebaut(k + 2); return s != SYM_KEINS ? s : SYM_PROGRAMM; }
        return ex_sym_prog(ist, k + 2);
    }
    enum ex_art a = explorer_zuordnung(e->name);
    switch (a) {
    case EXA_TEXT: return SYM_TEXT;
    case EXA_EINST_TEXT: case EXA_EINST_HEX: case EXA_REG: case EXA_TREIBER: return SYM_EINSTELLUNG;
    case EXA_PAINT: return SYM_PAINT;
    case EXA_PROGRAMM: return explorer_endet_auf(e->name, ".EXE") ? 99 : SYM_ELF;
    case EXA_MSIX: case EXA_PKG: case EXA_DEB: case EXA_ARCHIV: return SYM_ARCHIV;
    case EXA_BATCH: return SYM_BATCH;
    case EXA_WORDPAD: return SYM_WORDPAD;
    case EXA_WAV: return SYM_AUDIO;
    case EXA_VIDEO: return SYM_VIDEO;
    case EXA_BILD: return SYM_BILD;
    case EXA_PDF: return SYM_PDF;
    case EXA_HTML: return SYM_HTML;
    case EXA_SMS: return SYM_SMS;
    case EXA_SCHRIFT: return SYM_SCHRIFT;
    case EXA_UNBEKANNT: {
        char inst[260];
        if (paket_endung_start(e->name, inst, sizeof inst)) return ex_sym_prog(ist, inst);
        return SYM_DOKUMENT;   /* unbekannt: das bisherige Dokumentsymbol */
    }
    default: return explorer_art_programm(a) ? 150 + (int)a : SYM_DOKUMENT;
    }
}
static void ex_symbol_zeichnen(struct explorer_instanz* ist, int idx, int32_t x, int32_t y) {
    const struct vfs_dirent* e = &ist->entries[idx];
    int c = ist->symbol ? ist->symbol[idx] : 0;
    if (c == 0) { c = ex_symbol_code(ist, e); if (ist->symbol) ist->symbol[idx] = (uint8_t)c; }
    if (c == 99) {   /* .EXE: Symbol aus der Datei, sonst allgemeines Programmsymbol */
        char voll[260]; int p = 0;
        for (int i = 0; ist->pfad[i] && p < 200; i++) voll[p++] = ist->pfad[i];
        if (p > 0 && voll[p - 1] != '\\') voll[p++] = '\\';
        for (int i = 0; e->name[i] && p < 258; i++) voll[p++] = e->name[i];
        voll[p] = 0;
        symbol_programm_zeichnen(voll, e->name, 16, x, y);
    } else if (c >= 100 && c < 108) {
        symbol_programm_zeichnen(ist->sym_prog[c - 100], 0, 16, x, y);
    } else if (c >= 150) {
        const char* pr = explorer_art_programm((enum ex_art)(c - 150));
        symbol_programm_zeichnen(pr, pr, 16, x, y);
    } else {
        symbol_zeichnen(c, 16, x, y);
    }
}

void explorer_datei_oeffnen(const char* voller_pfad, const char* name) {
    /* Vom Nutzer per "Oeffnen mit ... / Immer" gemerkte Zuordnung hat Vorrang vor der eingebauten */
    if (oeffnen_mit_zuordnung_starten(voller_pfad, name)) return;
    switch (explorer_zuordnung(name)) {
    case EXA_TEXT: case EXA_EINST_TEXT:
        programm_notepad_open_pfad(voller_pfad);
        break;
    case EXA_PAINT:
        programm_paint_open_pfad(voller_pfad);
        break;
    case EXA_PROGRAMM: {
        int ergebnis = programm_run_elf(voller_pfad);
        if (ergebnis == ELF_ERR_ABGESICHERT) {
            programm_hinweis_open("Explorer",
                "Im Abgesicherten/Offline-Modus koennen",
                "keine Benutzerprogramme gestartet werden.", "");
        } else if (ergebnis < 0) {
            programm_hinweis_open("Explorer",
                "Das Programm liess sich nicht starten.", elf_fehlertext(ergebnis), "");
        }
        break;
    }
    case EXA_MSIX:
        explorer_mit_programm_oeffnen("SQUIRREL.ELF", voller_pfad);     /* MSIX/APPX-Paket entpacken und als Programm eintragen */
        break;
    case EXA_PKG:
        paket_dialog_oeffnen(voller_pfad);                              /* Programmpaket installieren */
        break;
    case EXA_DEB:
        /* Ohne Linux-Paket gibt es keine Zuordnung (die legt LINUX.PKG an): klarer Hinweis statt "Oeffnen mit" */
        programm_hinweis_open("Explorer",
            "Zum Installieren von .deb-Dateien wird das",
            "Linux-Paket benoetigt: Doppelklick auf",
            "C:\\Pakete\\LINUX.PKG.");
        break;
    case EXA_BATCH:
        batch_datei_im_fenster(voller_pfad);                            /* Batchdatei in der Eingabeaufforderung */
        break;
    case EXA_WORDPAD:
        programm_wordpad_open_pfad(voller_pfad);                        /* WordPad-Dokument (.WPD, .RTF) */
        break;
    case EXA_REG:
        explorer_mit_programm_oeffnen("REGEDIT.ELF", voller_pfad);      /* Registrierungsdatei: Editor fragt, ob sie uebernommen werden soll */
        break;
    case EXA_WAV:
        programm_medienwiedergabe_open_pfad(voller_pfad);
        break;
    case EXA_VIDEO:
        programm_videoplayer_open_pfad(voller_pfad);
        break;
    case EXA_CAD:
        explorer_mit_programm_oeffnen("CAD.ELF", voller_pfad);          /* 3D-CAD */
        break;
    case EXA_HEX: case EXA_EINST_HEX:
        explorer_mit_programm_oeffnen("HEX.ELF", voller_pfad);          /* Hex-Editor */
        break;
    case EXA_ARCHIV:
        explorer_mit_programm_oeffnen("ARCHIV.ELF", voller_pfad);       /* Archive: ZIP/GZ/TAR/ISO/Diskettenabbilder */
        break;
    case EXA_SUDOKU:
        explorer_mit_programm_oeffnen("SUDOKU.ELF", voller_pfad);       /* Sudoku-Spielstand */
        break;
    case EXA_WUERFEL: {
        /* Wuerfelwerk gibt es nur als Paket: nicht installiert -> der Installationsdialog */
        char p[260];
        if (paket_endung_start(name, p, sizeof p)) elf_load_and_run_arg(p, p, voller_pfad);
        else paket_dialog_oeffnen("\\Pakete\\WUERFELWERK.PKG");
        break;
    }
    case EXA_AMEISEN:
        explorer_mit_programm_oeffnen("AMEISEN.ELF", voller_pfad);      /* Spielstand Ameisenreich */
        break;
    case EXA_KOMMANDANT:
        explorer_mit_programm_oeffnen("KOMMANDANT.ELF", voller_pfad);   /* Spielstand Kommandant */
        break;
    case EXA_MINIC:
        explorer_mit_programm_oeffnen("MINIC.ELF", voller_pfad);        /* MiniC-Programme */
        break;
    case EXA_TREIBER:
        /* Treiberdatei (Bytecode aus MiniC oder nativ): wird nur beim Start geladen, nicht geoeffnet. */
        programm_hinweis_open("Treiberdatei",
            "Treiber werden nur beim Systemstart geladen, nicht geoeffnet.",
            "Systemsteuerung: Eigene Treiber beim naechsten Start laden.",
            "Quelltext (.MC): in MiniC oeffnen, Strg+T erzeugt den Treiber.");
        break;
    case EXA_KALENDER:
        explorer_mit_programm_oeffnen("KALENDER.ELF", voller_pfad);     /* Kalender-Termine */
        break;
    case EXA_DOK:
        explorer_mit_programm_oeffnen("TEXTVERARB.ELF", voller_pfad);   /* Textverarbeitung */
        break;
    case EXA_EBENEN:
        explorer_mit_programm_oeffnen("EBENEN.ELF", voller_pfad);       /* Paint mit Ebenen */
        break;
    case EXA_BILD:
        explorer_mit_programm_oeffnen("BILD.ELF", voller_pfad);         /* Bildbetrachter */
        break;
    case EXA_PDF:
        explorer_mit_programm_oeffnen("PDF.ELF", voller_pfad);          /* PDF-Betrachter */
        break;
    case EXA_EML:
        explorer_mit_programm_oeffnen("EMAIL.ELF", voller_pfad);        /* E-Mail-Programm */
        break;
    case EXA_HTML:
        programm_browser_open_pfad(voller_pfad);                        /* Browser (Kernel-Programm) */
        break;
    case EXA_SMS: {                                                     /* Telefon (fest einkompiliert), Bereich SMS */
        int r = telefon_starten_datei(voller_pfad);
        if (r < 0) programm_hinweis_open("Telefon", "Das Programm liess sich nicht starten.", elf_fehlertext(r), "");
        else if (r == 1) programm_hinweis_open("Telefon", "Das Telefon ist schon geoeffnet und zeigt die Nachrichten", "des angemeldeten Benutzers. Eine andere .SMS-Datei oeffnet es,", "wenn es vorher geschlossen wird.");
        break;
    }
    case EXA_SCHRIFT:
    case EXA_UNBEKANNT:
    default: {
        /* Endung eines installierten Programms (Paket mit "Endung=")? */
        char inst_start[260];
        if (paket_endung_start(name, inst_start, sizeof inst_start)) {
            int ergebnis = elf_load_and_run_arg(inst_start, inst_start, voller_pfad);
            if (ergebnis == ELF_ERR_ABGESICHERT) {
                programm_hinweis_open("Explorer",
                    "Im Abgesicherten/Offline-Modus koennen",
                    "keine Benutzerprogramme gestartet werden.", "");
            } else if (ergebnis < 0) {
                programm_hinweis_open("Explorer",
                    "Das Programm liess sich nicht starten.", elf_fehlertext(ergebnis), inst_start);
            }
            return;
        }
        /* Keine Zuordnung bekannt: statt eines Hinweises das "Oeffnen mit"-Fenster zeigen (der Nutzer waehlt) */
        oeffnen_mit_dialog(voller_pfad, name, 1);
        break;
    }
    }
}

/* In einen ausgewaehlten UNTERORDNER wechseln — dieselbe Logik, die
 * frueher nur beim Doppelklick lief, jetzt auch fuer das
 * Kontextmenue "Oeffnen" nutzbar (siehe EXK_OEFFNEN weiter unten).
 * Aendert ist->pfad und laedt neu; kuemmert sich NICHT um Dateien
 * (dafuer ist explorer_datei_oeffnen() da). */
static void explorer_ordner_oeffnen(struct explorer_instanz* ist, struct vfs_dirent* e) {
    if (strcmp(ist->pfad, EXPLORER_ARBEITSPLATZ_PFAD) == 0) {
        /* Aus der Arbeitsplatz-Ansicht heraus: e->name ist "C:", "D:"
         * usw. — nicht anhaengen wie bei einem normalen Unterordner,
         * sondern direkt als neuen Pfad setzen. */
        ist->pfad[0] = e->name[0];
        ist->pfad[1] = ':';
        ist->pfad[2] = '\\';
        ist->pfad[3] = 0;
    } else if (strcmp(e->name, "..") == 0 && explorer_ist_laufwerkswurzel(ist->pfad)) {
        strcpy(ist->pfad, EXPLORER_ARBEITSPLATZ_PFAD);   /* Laufwerksuebersicht */
    } else if (strcmp(e->name, "..") == 0) {
        int len = strlen(ist->pfad);
        for (int i = len - 2; i >= 2; i--) {                 /* bis Index 2: der Backslash hinter "C:" -> "C:\" */
            if (ist->pfad[i] == '\\') {
                ist->pfad[i + 1] = 0;
                break;
            }
        }
    } else {
        int plen = strlen(ist->pfad);
        int nlen = strlen(e->name);
        if (plen + nlen + 2 < 260) {
            if (ist->pfad[plen - 1] != '\\')
                ist->pfad[plen++] = '\\';
            memcpy(ist->pfad + plen, e->name, nlen);
            ist->pfad[plen + nlen] = '\\';
            ist->pfad[plen + nlen + 1] = 0;
        }
    }
    explorer_load_dir(ist);
}

/* Eine Datei im aktuellen Ordner oeffnen, anhand ihres vfs_dirent —
 * baut den vollen Pfad und ruft explorer_datei_oeffnen() auf. Fuer
 * dieselbe Wiederverwendung wie explorer_ordner_oeffnen() oben. */
static void explorer_datei_im_ordner_oeffnen(struct explorer_instanz* ist, struct vfs_dirent* e) {
    char voller_pfad[260];
    int plen = strlen(ist->pfad);
    int nlen = strlen(e->name);
    if (plen + nlen + 1 < 260) {
        memcpy(voller_pfad, ist->pfad, plen);
        if (voller_pfad[plen - 1] != '\\')
            voller_pfad[plen++] = '\\';
        memcpy(voller_pfad + plen, e->name, nlen);
        voller_pfad[plen + nlen] = 0;
        explorer_datei_oeffnen(voller_pfad, e->name);
    }
}

static void explorer_event(int id, int type, int p1, int p2) {
    struct explorer_instanz* ist = instanz_von_id(id);
    if (!ist) return;

    /* Strg+C / Strg+X / Strg+V — dasselbe Muster wie Paints
     * Auswahl-Werkzeug (paint.c:paint_event). Wirkt auf die gesamte
     * aktuelle Markierung. */
    if (type == WM_EVENT_KEY) {
        if (keyboard_ctrl_gehalten()) {
            char c = (char)p1;
            if (c >= 'A' && c <= 'Z') c += 32;   /* Gross-/Kleinschreibung angleichen */
            if (c == 'c') {
                explorer_auswahl_kopieren(ist, 0);
            } else if (c == 'x') {
                explorer_auswahl_kopieren(ist, 1);
            } else if (c == 'v') {
                explorer_einfuegen(ist);
            } else if (c == 'a') {
                ex_alles_markieren(ist);
                wm_mark_dirty();
            }
        }
        return;
    }

    /* Rechtsklick auf einen Eintrag: Kontextmenue oeffnen */
    if (type == WM_EVENT_RKLICK) {
        int32_t ox, oy;
        wm_client_offset(id, &ox, &oy);

        int local_y = p2 - oy - explorer_kopf_h(ist);
        if (local_y < 0) return;

        int32_t wx, wy; uint32_t ww, wh;
        wm_get_client_rect(id, &wx, &wy, &ww, &wh);
        int32_t bx = wx - ox + p1;
        int32_t by = wy - oy + p2;

        int idx = local_y / ENTRY_HEIGHT + ist->scroll_offset;

        kontext_instanz = ist;

        /* Auf leere Flaeche geklickt? Dann das "Neu"-Menue —
         * genau wie im Original, jetzt zusaetzlich mit "Einfuegen",
         * wenn die Zwischenablage etwas enthaelt. */
        if (idx < 0 || idx >= ist->entry_count) {
            kontext_eintrag = -1;
            if (explorer_ist_pk_wurzel(ist->pfad)) {
                int n_eintr = pk_zaehle(ist, 0);
                static struct wm_kontext_item pk_leer[4];
                pk_leer[0] = (struct wm_kontext_item){ "Alles wiederherstellen", EXK_ALLE_WIEDERHERST, n_eintr > 0 };
                pk_leer[1] = (struct wm_kontext_item){ "Papierkorb leeren",      EXK_PK_LEEREN,        n_eintr > 0 };
                pk_leer[2] = (struct wm_kontext_item){ "-",                      0,                    0 };
                pk_leer[3] = (struct wm_kontext_item){ "Aktualisieren",          EXK_AKTUALIS,         1 };
                wm_kontext_open(bx, by, pk_leer, 4, explorer_leer_gewaehlt);
                return;
            }
            if (strcmp(ist->pfad, EXPLORER_ARBEITSPLATZ_PFAD) == 0) {   /* Laufwerksuebersicht: dort gibt es keine Ordner/Dateien */
                static struct wm_kontext_item ap_leer[1];
                ap_leer[0] = (struct wm_kontext_item){ "Aktualisieren", EXK_AKTUALIS, 1 };
                wm_kontext_open(bx, by, ap_leer, 1, explorer_leer_gewaehlt);
                return;
            }
            int hat_zwischenablage = clipboard_ist_datei();

            static struct wm_kontext_item leer_menue[6];
            int n = 0;
            leer_menue[n++] = (struct wm_kontext_item){ "Neuer Ordner",  EXK_NEU_ORDNER, 1 };
            leer_menue[n++] = (struct wm_kontext_item){ "Neue Datei",    EXK_NEU_DATEI,  1 };
            leer_menue[n++] = (struct wm_kontext_item){ "-",             0,              0 };
            leer_menue[n++] = (struct wm_kontext_item){ "Einfuegen",     EXK_EINFUEGEN,
                                                         hat_zwischenablage };
            leer_menue[n++] = (struct wm_kontext_item){ "-",             0,              0 };
            leer_menue[n++] = (struct wm_kontext_item){ "Aktualisieren", EXK_AKTUALIS,   1 };
            wm_kontext_open(bx, by, leer_menue, n, explorer_leer_gewaehlt);
            return;
        }

        kontext_eintrag = idx;

        /* Rechtsklick auf einen bereits mehrfach markierten Eintrag:
         * Markierung bleibt bestehen (Aktionen wirken auf alle).
         * Rechtsklick auf einen NICHT markierten Eintrag: wie ein
         * normaler Klick — Markierung wird auf ihn allein gesetzt. */
        if (!ist->ausgewaehlt[idx]) {
            auswahl_leeren(ist);
            ist->ausgewaehlt[idx] = 1;
            ist->selected_entry = idx;
        }

        int anzahl = auswahl_anzahl(ist);
        int ist_punkt = (ist->entries[idx].name[0] == '.');

        int hat_geeignete_auswahl = 0;
        for (int i = 0; i < ist->entry_count; i++) {
            if (ist->ausgewaehlt[i] && ist->entries[i].name[0] != '.') {
                hat_geeignete_auswahl = 1;
                break;
            }
        }

        if (explorer_ist_pk_wurzel(ist->pfad)) {
            static struct wm_kontext_item pk_menue[6];
            pk_menue[0] = (struct wm_kontext_item){ "Oeffnen",              EXK_OEFFNEN,    anzahl <= 1 };
            pk_menue[1] = (struct wm_kontext_item){ "Wiederherstellen",     EXK_WIEDERHERST, hat_geeignete_auswahl };
            pk_menue[2] = (struct wm_kontext_item){ "-",                    0,              0 };
            pk_menue[3] = (struct wm_kontext_item){ "Endgueltig loeschen",  EXK_ENDGUELTIG, hat_geeignete_auswahl };
            pk_menue[4] = (struct wm_kontext_item){ "-",                    0,              0 };
            pk_menue[5] = (struct wm_kontext_item){ "Eigenschaften",        EXK_EIGENSCH,   anzahl <= 1 };
            wm_kontext_open(bx, by, pk_menue, 6, explorer_kontext_gewaehlt);
            return;
        }

        if (strcmp(ist->pfad, EXPLORER_ARBEITSPLATZ_PFAD) == 0) {   /* Laufwerk: eigenes Menue statt der Datei-Aktionen */
            static struct wm_kontext_item lw_menue[5];
            char lw = ist->entries[idx].name[0];
            lw_menue[0] = (struct wm_kontext_item){ "Oeffnen",        EXK_OEFFNEN,     1 };
            lw_menue[1] = (struct wm_kontext_item){ "-",              0,               0 };
            lw_menue[2] = (struct wm_kontext_item){ "Formatieren...", EXK_FORMATIEREN, lw != 'C' && vfs_laufwerk_ata_drive(lw) >= 0 };
            lw_menue[3] = (struct wm_kontext_item){ "-",              0,               0 };
            lw_menue[4] = (struct wm_kontext_item){ "Eigenschaften",  EXK_EIGENSCH,    1 };
            wm_kontext_open(bx, by, lw_menue, 5, explorer_kontext_gewaehlt);
            return;
        }

        static struct wm_kontext_item menue[18];
        int mn = 0;
        int ist_prog = anzahl == 1 && !ist_punkt && !(ist->entries[idx].attributes & VFS_ATTR_DIRECTORY) &&
                       (explorer_endet_auf(ist->entries[idx].name, ".ELF") || explorer_endet_auf(ist->entries[idx].name, ".EXE"));
        menue[mn++] = (struct wm_kontext_item){ "Oeffnen",      EXK_OEFFNEN,    anzahl <= 1 };
        menue[mn++] = (struct wm_kontext_item){ "Oeffnen mit...", EXK_OEFFNEN_MIT, anzahl == 1 && !ist_punkt && !(ist->entries[idx].attributes & VFS_ATTR_DIRECTORY) };
        if (ist_prog) {
            menue[mn++] = (struct wm_kontext_item){ "Zum Schnellstart hinzufuegen", EXK_SCHNELLSTART, 1 };
            menue[mn++] = (struct wm_kontext_item){ "Verknuepfung auf dem Desktop", EXK_DESKTOP_VK,   1 };
        }
        menue[mn++] = (struct wm_kontext_item){ "Drucken",      EXK_DRUCKEN,    anzahl == 1 && !ist_punkt && !(ist->entries[idx].attributes & VFS_ATTR_DIRECTORY) && explorer_druckart(ist->entries[idx].name) != 0 };
        menue[mn++] = (struct wm_kontext_item){ "Kopieren",     EXK_KOPIEREN,   hat_geeignete_auswahl };
        menue[mn++] = (struct wm_kontext_item){ "Ausschneiden", EXK_AUSSCHNEIDEN, hat_geeignete_auswahl };
        menue[mn++] = (struct wm_kontext_item){ "Umbenennen",   EXK_UMBENENNEN, !ist_punkt && anzahl <= 1 };
        menue[mn++] = (struct wm_kontext_item){ "Loeschen",     EXK_LOESCHEN,   hat_geeignete_auswahl };
        menue[mn++] = (struct wm_kontext_item){ "Als ZIP packen...", EXK_ZIP_PACKEN, hat_geeignete_auswahl };
        menue[mn++] = (struct wm_kontext_item){ "-",            0,              0 };
        menue[mn++] = (struct wm_kontext_item){ "Neuer Ordner", EXK_NEU_ORDNER, 1 };
        menue[mn++] = (struct wm_kontext_item){ "Einfuegen",    EXK_EINFUEGEN,  clipboard_ist_datei() };
        menue[mn++] = (struct wm_kontext_item){ "-",            0,              0 };
        menue[mn++] = (struct wm_kontext_item){ "Eigenschaften",EXK_EIGENSCH,   anzahl <= 1 };
        menue[mn++] = (struct wm_kontext_item){ "-",            0,              0 };
        menue[mn++] = (struct wm_kontext_item){ "Mit Win95OS Sicherheit pruefen", EXK_VIRENSCAN, anzahl == 1 && !ist_punkt };

        wm_kontext_open(bx, by, menue, mn, explorer_kontext_gewaehlt);
        return;
    }

    /* Maus-Seitentaste "Zurueck": eine Ebene hoeher (der Explorer fuehrt keinen Verlauf). */
    if (type == WM_EVENT_SEITE) {
        if (p1 < 0 && strcmp(ist->pfad, EXPLORER_ARBEITSPLATZ_PFAD) != 0 && strlen(ist->pfad) >= 3) {
            struct vfs_dirent hoch;
            memset(&hoch, 0, sizeof hoch);
            hoch.name[0] = '.'; hoch.name[1] = '.'; hoch.attributes = VFS_ATTR_DIRECTORY;
            auswahl_leeren(ist);
            explorer_ordner_oeffnen(ist, &hoch);
            wm_mark_dirty();
        }
        return;
    }

    /* Mausrad: 3 Zeilen je Raste (positiv = nach unten). */
    if (type == WM_EVENT_SCROLL) {
        int32_t sx, sy; uint32_t sh; int vis;
        explorer_sb_geom(id, &sx, &sy, &sh, &vis);
        ist->scroll_offset += p1 * 3;
        explorer_scroll_begrenzen(ist, vis);
        return;
    }

    /* Schieber der Bildlaufleiste ziehen: bei jeder Mausbewegung nachsehen, ob die linke
     * Taste noch gehalten wird (gleiches Muster wie Paint/Programme). */
    if (type == WM_EVENT_MOVE) {
        if (ist->ar.scharf || ist->ar.aktiv) {
            if (!mouse_button_held(MOUSE_LEFT)) { ar_loslassen(&ist->ar); wm_mark_dirty(); return; }
            int32_t ox, oy; wm_client_offset(id, &ox, &oy);
            int32_t sx, sy; uint32_t sh; int vis;
            explorer_sb_geom(id, &sx, &sy, &sh, &vis);
            int ly = p2 - oy - explorer_kopf_h(ist);              /* Lage in der Liste (sichtbarer Teil) */
            if (ist->ar.aktiv) {                                  /* am Rand: Liste mitlaufen lassen */
                if (ly < 0 && ist->scroll_offset > 0) ist->scroll_offset--;
                else if (ly >= (int)sh) ist->scroll_offset++;
                explorer_scroll_begrenzen(ist, vis);
            }
            if (ly < 0) ly = 0;
            if (ly >= (int)sh) ly = (int)sh - 1;
            if (ar_bewegen(&ist->ar, p1 - ox, ly + ist->scroll_offset * ENTRY_HEIGHT)) ex_ar_auswahl(ist);
            wm_mark_dirty();
            return;
        }
        if (ist->sb_versatz >= 0) {
            if (mouse_button_held(MOUSE_LEFT)) {
                int32_t ox, oy; wm_client_offset(id, &ox, &oy);
                int32_t sx, sy; uint32_t sh; int vis;
                explorer_sb_geom(id, &sx, &sy, &sh, &vis);
                ist->scroll_offset = wg_rollbalken_ziehen(sy, sh, ist->entry_count, vis,
                                                          ist->sb_versatz, p2 - oy);
                explorer_scroll_begrenzen(ist, vis);
            } else {
                ist->sb_versatz = -1;
            }
        }
        return;
    }

    switch (type) {
        case WM_EVENT_CLICK: {
            /* Papierkorb-Knopfleiste (nur im Wurzelordner des Papierkorbs) */
            if (explorer_ist_pk_wurzel(ist->pfad)) {
                int32_t kox, koy; wm_client_offset(id, &kox, &koy);
                int32_t rx = p1 - kox, ry = p2 - koy;
                int mit_auswahl = pk_zaehle(ist, 1) > 0;
                int mit_eintraegen = pk_zaehle(ist, 0) > 0;
                int behandelt = 0;
                for (int k = 0; k < PK_K_ANZAHL; k++) {
                    int32_t kx, ky; pk_knopf_geom(k, &kx, &ky);
                    if (!wg_knopf_getroffen(kx, ky, PK_KNOPF_W, WG_KNOPF_H, rx, ry)) continue;
                    behandelt = 1;
                    int aktiv = (k == PK_K_WIEDERHERST || k == PK_K_ENDGUELTIG) ? mit_auswahl : mit_eintraegen;
                    if (!aktiv) break;
                    kontext_instanz = ist;
                    if (k == PK_K_WIEDERHERST)           pk_wiederherstellen(ist, 0);
                    else if (k == PK_K_ALLE_WIEDERHERST) pk_wiederherstellen(ist, 1);
                    else if (k == PK_K_ENDGUELTIG)       pk_endgueltig_anfordern(ist, 0);
                    else                                 pk_endgueltig_anfordern(ist, 1);
                    break;
                }
                if (behandelt) { wm_mark_dirty(); break; }
            }

            /* Klick in die Bildlaufleiste? (Pfeile = 1 Zeile, Spur = 1 Seite, Schieber = ziehen) */
            {
                int32_t ox, oy; wm_client_offset(id, &ox, &oy);
                int32_t sx, sy; uint32_t sh; int vis;
                explorer_sb_geom(id, &sx, &sy, &sh, &vis);
                int pos = ist->scroll_offset;
                int versatz;
                if (wg_rollbalken_klick(sx, sy, sh, ist->entry_count, vis, 1, &pos, &versatz,
                                        p1 - ox, p2 - oy)) {
                    ist->scroll_offset = pos;
                    ist->sb_versatz = versatz;
                    explorer_scroll_begrenzen(ist, vis);
                    break;
                }
            }

            /* Welchen Eintrag angeklickt? */
            int32_t cx, cy;
            uint32_t cw, ch;
            wm_get_client_rect(id, &cx, &cy, &cw, &ch);

            /* Klick-Koordinaten sind fensterrelativ; die
             * Zeichnung beginnt hinter Rahmen, Titelleiste und
             * Menueleiste. wm_client_offset() liefert das. */
            int32_t ox, oy;
            wm_client_offset(id, &ox, &oy);

            int local_y = p2 - oy - explorer_kopf_h(ist);   /* unter Pfadleiste (und Papierkorb-Knopfleiste) */
            if (local_y >= 0) {
                int clicked = local_y / ENTRY_HEIGHT + ist->scroll_offset;
                if (clicked < ist->entry_count) {
                    int shift = keyboard_shift_gehalten();
                    int ctrl  = keyboard_ctrl_gehalten();

                    uint64_t jetzt = timer_get_ticks();
                    int doppelklick = (!shift && !ctrl &&
                                       clicked == ist->letzter_klick_index &&
                                       (jetzt - ist->letzter_klick_tick) <
                                       (uint64_t)desktop_doppelklick_zeit_lesen());
                    ist->letzter_klick_index = clicked;
                    ist->letzter_klick_tick = jetzt;

                    /* Markierung aktualisieren — Shift: Bereich vom
                     * Anker (selected_entry) bis hierhin, ersetzt die
                     * bisherige Markierung (Windows-Verhalten). Strg:
                     * nur diesen Eintrag umschalten, Rest bleibt wie
                     * er ist. Sonst: nur dieser Eintrag ist markiert. */
                    if (shift && ist->selected_entry >= 0) {
                        int a = ist->selected_entry;
                        int b = clicked;
                        if (a > b) { int t = a; a = b; b = t; }
                        auswahl_leeren(ist);
                        for (int i = a; i <= b; i++) ist->ausgewaehlt[i] = 1;
                    } else if (ctrl) {
                        ist->ausgewaehlt[clicked] = !ist->ausgewaehlt[clicked];
                        ist->selected_entry = clicked;
                    } else {
                        auswahl_leeren(ist);
                        ist->ausgewaehlt[clicked] = 1;
                        ist->selected_entry = clicked;
                    }

                    if (doppelklick) {
                        struct vfs_dirent* e = &ist->entries[clicked];

                        if (e->attributes & VFS_ATTR_DIRECTORY) {
                            explorer_ordner_oeffnen(ist, e);
                        } else {
                            explorer_datei_im_ordner_oeffnen(ist, e);
                        }
                    } else if (p1 - ox > ex_ar_name_breite(&ist->entries[clicked])) {
                        /* Rechts vom Namen: ein Klick markiert die Zeile wie bisher, Ziehen wird zum Auswahlrechteck */
                        memcpy(ist->ar_basis, ist->ausgewaehlt, (size_t)ist->kapazitaet);
                        ar_druecken(&ist->ar, p1 - ox, local_y + ist->scroll_offset * ENTRY_HEIGHT, ctrl);
                    }
                } else {
                    /* Freie Flaeche unter den Eintraegen: Markierung aufheben (mit Strg nicht) und Auswahlrechteck beginnen */
                    int strg = keyboard_ctrl_gehalten();
                    if (!strg) { auswahl_leeren(ist); ist->selected_entry = -1; }
                    memcpy(ist->ar_basis, ist->ausgewaehlt, (size_t)ist->kapazitaet);
                    ar_druecken(&ist->ar, p1 - ox, local_y + ist->scroll_offset * ENTRY_HEIGHT, strg);
                }
            }
            break;
        }

        case WM_EVENT_CLOSE:
            wm_destroy_window(id);
            ist->in_use = 0; eintraege_frei(ist);
            ist->win_id = -1;
            break;
    }
}

/* ── Menueleiste ──
 * Eine einzelne statische Menueleiste, geteilt von allen Instanzen —
 * ihr Inhalt haengt nicht vom Fensterzustand ab, nur der Rueckruf
 * bekommt ueber win_id die richtige Instanz (instanz_von_id). */
#define EX_AKTUALISIEREN 1
#define EX_HOCH          2
#define EX_SCHLIESSEN    3
#define EX_UEBER         4
#define EX_NEU_ORDNER    5
#define EX_NEU_DATEI     6
#define EX_SUCHEN        7
#define EX_PRUEFEN       8
#define EX_VIRENSCAN     9
#define EX_ALLES         10

static struct wm_menubar explorer_menu = {
    .menu_count = 4,
    .menus = {
        { .title = "Datei", .item_count = 4, .items = {
            { "Neuer Ordner", EX_NEU_ORDNER, 1, 0 },
            { "Neue Datei",   EX_NEU_DATEI,  1, 0 },
            { "-",            0,             0, 0 },
            { "Schliessen",   EX_SCHLIESSEN, 1, 0 },
        }},
        { .title = "Ansicht", .item_count = 3, .items = {
            { "Aktualisieren", EX_AKTUALISIEREN, 1, 0 },
            { "Eine Ebene hoch", EX_HOCH,        1, 0 },
            { "Alles markieren", EX_ALLES,       1, 0 },
        }},
        { .title = "Extras", .item_count = 3, .items = {
            { "Suchen...", EX_SUCHEN, 1, 0 },
            { "Kopien pruefen", EX_PRUEFEN, 1, 0 },
            { "Auswahl mit Win95OS Sicherheit pruefen", EX_VIRENSCAN, 1, 0 },
        }},
        { .title = "?", .item_count = 1, .items = {
            { "Ueber Explorer", EX_UEBER, 1, 0 },
        }}
    }
};

#define EXPLORER_DAT_PFAD "C:\\WIN95OS\\SYSTEM\\EXPLORER.DAT"
static int explorer_pruefen_geladen = 0;

static void explorer_pruefen_speichern(void) {
    struct config_datei cfg;
    config_laden(EXPLORER_DAT_PFAD, &cfg);
    config_setzen_zahl(&cfg, "KOPIEN_PRUEFEN", vfs_kopie_pruefen);
    config_speichern(EXPLORER_DAT_PFAD, &cfg);
}

static void explorer_pruefen_laden(void) {
    if (explorer_pruefen_geladen) return;
    struct config_datei cfg;
    if (config_laden(EXPLORER_DAT_PFAD, &cfg) != 0) return;   /* C: evtl. noch nicht da -> spaeter nochmal */
    explorer_pruefen_geladen = 1;
    vfs_kopie_pruefen = config_wert_zahl(&cfg, "KOPIEN_PRUEFEN", 0) ? 1 : 0;
    explorer_menu.menus[2].items[1].checked = vfs_kopie_pruefen;
}

static void explorer_menu_click(int win_id, int item_id) {
    extern void programm_about_open(void);

    struct explorer_instanz* ist = instanz_von_id(win_id);
    if (!ist) return;

    switch (item_id) {
        case EX_SCHLIESSEN:
            wm_destroy_window(win_id);
            ist->in_use = 0; eintraege_frei(ist);
            ist->win_id = -1;
            break;
        case EX_AKTUALISIEREN:
            explorer_load_dir(ist);
            wm_mark_dirty();
            break;
        case EX_ALLES:
            ex_alles_markieren(ist);
            wm_mark_dirty();
            break;
        case EX_UEBER:
            programm_about_open();
            break;

        case EX_NEU_ORDNER:
            dialog_ziel = ist;
            programm_eingabe_open("Neuer Ordner", "Name des Ordners:",
                                  "NEU", neuer_ordner_angelegt, 0);
            break;

        case EX_NEU_DATEI:
            dialog_ziel = ist;
            programm_eingabe_open("Neue Datei", "Name der Datei:",
                                  "NEU.TXT", neue_datei_angelegt, 0);
            break;

        case EX_SUCHEN:
            dateisuche_open();
            break;

        case EX_VIRENSCAN:
            explorer_auswahl_virenscan(ist);
            break;

        case EX_PRUEFEN:
            vfs_kopie_pruefen = !vfs_kopie_pruefen;
            explorer_menu.menus[2].items[1].checked = vfs_kopie_pruefen;
            explorer_pruefen_speichern();
            wm_mark_dirty();
            break;

        default:
            break;
    }
}

void explorer_open_bei(const char* start_pfad) {
    extern void programm_hinweis_open(const char*, const char*,
                                      const char*, const char*);

    int slot = -1;
    for (int i = 0; i < EXPLORER_MAX_FENSTER; i++) {
        if (!instanzen[i].in_use) { slot = i; break; }
    }
    if (slot < 0) {
        programm_hinweis_open("Explorer",
                              "Es sind bereits die maximal",
                              "moeglichen 4 Explorer-Fenster",
                              "geoeffnet.");
        return;
    }

    explorer_pruefen_laden();
    struct explorer_instanz* ist = &instanzen[slot];
    strcpy(ist->pfad, start_pfad);
    explorer_load_dir(ist);

    /* Fenstertitel "Explorer - <Pfad>" — von Hand zusammengesetzt,
     * kein sprintf() in diesem Freestanding-Kernel. Sonderfall
     * Arbeitsplatz-Sentinel: "Arbeitsplatz" statt des rohen,
     * nicht fuer Menschen gedachten Sentinel-Strings. */
    char titel[80];
    int pos = 0;
    if (strcmp(start_pfad, EXPLORER_ARBEITSPLATZ_PFAD) == 0) {
        const char* t = "Arbeitsplatz";
        int i = 0;
        while (t[i] && pos < (int)sizeof(titel) - 1) titel[pos++] = t[i++];
        titel[pos] = 0;
    } else {
        const char* praefix = "Explorer - ";
        int i = 0;
        while (praefix[i] && pos < (int)sizeof(titel) - 1) titel[pos++] = praefix[i++];
        i = 0;
        while (start_pfad[i] && pos < (int)sizeof(titel) - 1) titel[pos++] = start_pfad[i++];
        titel[pos] = 0;
    }

    /* Neue Fenster leicht versetzt, wie das kaskadierende Original —
     * sonst liegen mehrere Explorer-Fenster exakt uebereinander. */
    int32_t off = slot * 20;

    /* 18 Pixel hoeher wegen der Menueleiste */
    ist->win_id = wm_create_window(titel, 60 + off, 40 + off, 420, 358, 0);
    if (ist->win_id >= 0) {
        ist->in_use = 1;
        wm_set_menubar(ist->win_id, &explorer_menu,
                       explorer_menu_click);
        wm_set_paint_callback(ist->win_id, explorer_paint);
        wm_set_event_callback(ist->win_id, explorer_event);
    }
}

void explorer_open(void) {
    /* "Arbeitsplatz"-Ansicht (Laufwerksliste), nicht mehr direkt C:\ —
     * wie bei Windows zeigt der allgemeine Explorer-Einstieg erst die
     * Laufwerke, "Dokumente" (explorer_open_bei() mit einem konkreten
     * Pfad) bleibt davon unberuehrt. */
    explorer_open_bei(EXPLORER_ARBEITSPLATZ_PFAD);
}
